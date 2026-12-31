#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32S3
#include "driver/usb_serial_jtag.h"
#else
#include "driver/uart.h"
#endif
#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_partition.h"
#include <cmath>
#include <string_view>
#include "model.hpp"
#include "embedded_speech.h"

extern const char phones_start[] asm("_binary_phones_txt_start");
extern const char phones_end[] asm("_binary_phones_txt_end");

namespace {
constexpr unsigned kRate = 24000;
constexpr unsigned kDmaFrames = 128;
constexpr unsigned kDmaBuffers = 4;
constexpr unsigned kDmaTimeUs = 1000000 * kDmaFrames / kRate;
constexpr char kTag[] = "spx";
i2s_chan_handle_t tx;
esp_codec_dev_handle_t speaker;
int speaker_volume;
QueueHandle_t playback_queue;
StreamBufferHandle_t audio_pipe;
TaskHandle_t synthesis_task;
std::atomic<uint32_t> first_dma_end_us;
std::atomic<uint32_t> dma_audio_frames;
std::atomic<uint32_t> dma_first_frame;
std::atomic<uint32_t> dma_last_frame;
std::atomic<uint32_t> play_not_before_us;
bool playback_ok;
std::atomic<uint32_t> stopped{0};
bool monitor_stop = false;
int next_command = -1;

#include "board.hpp"

// Only a complete 'p' packet hands serial input to the speaker.
// The producer hands it over with the first PCM queue entry and gets it
// back after finish_playback. Keep any non-stop byte for the command loop.
void poll_stop() {
    if (!monitor_stop || stopped.load(std::memory_order_relaxed) || next_command >= 0) return;
    uint8_t c;
    if (serial_read(&c, 1, 0) != 1) return;
    if (c == '!') stopped.store(1, std::memory_order_release);
    else next_command = c;
}

using Pcm = std::vector<int16_t>;
bool dma_sent(i2s_chan_handle_t, i2s_event_data_t *event, void *) {
    struct Descriptor {
        void *data = nullptr;
        unsigned frames = 0;
    };
    static std::array<Descriptor, kDmaBuffers> descriptors{};
    static uint32_t cursor = 0;
    const auto descriptor = std::find_if(descriptors.begin(), descriptors.end(), [&](const auto& entry) {
        return entry.data == event->dma_buf || !entry.data;
    });
    if (descriptor == descriptors.end()) return false;
    descriptor->data = event->dma_buf;

    // The callback reports the previous contents of this DMA descriptor as sent.
    if (descriptor->frames) {
        if (!first_dma_end_us.load(std::memory_order_relaxed)) {
            dma_first_frame.store(cursor, std::memory_order_relaxed);
            first_dma_end_us.store(static_cast<uint32_t>(esp_timer_get_time()), std::memory_order_relaxed);
        }
        dma_last_frame.store(cursor + descriptor->frames, std::memory_order_relaxed);
        dma_audio_frames.fetch_add(descriptor->frames, std::memory_order_release);
    }
    cursor += kDmaFrames;

    // Reuse the descriptor for future output. The driver clears it before this callback.
    BaseType_t woken = pdFALSE;
    int16_t mono[kDmaFrames];
    descriptor->frames = xStreamBufferReceiveFromISR(audio_pipe, mono, sizeof(mono), &woken) / sizeof(*mono);
    auto *stereo = static_cast<int16_t *>(event->dma_buf);
    // On stop, keep draining the pipe for accounting but leave the DMA
    // descriptor silent (auto_clear_before_cb is enabled).
    if (!stopped.load(std::memory_order_relaxed)) {
        for (size_t i = 0; i < descriptor->frames; ++i) stereo[2 * i] = stereo[2 * i + 1] = mono[i];
    }
    return woken == pdTRUE;
}

esp_err_t open_audio() {
    i2c_master_bus_config_t control{};
    control.i2c_port = I2C_NUM_0;
    control.sda_io_num = sda;
    control.scl_io_num = scl;
    control.clk_source = I2C_CLK_SRC_DEFAULT;
    control.glitch_ignore_cnt = 7;
    control.flags.enable_internal_pullup = true;
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&control, &bus), kTag, "Codec I2C bus");
    ESP_RETURN_ON_ERROR(i2c_master_probe(bus, ES8311_CODEC_DEFAULT_ADDR >> 1, 100), kTag, "ES8311 probe");

    Amplifier amp;
    ESP_RETURN_ON_ERROR(amp.prepare(bus), kTag, "Prepare amplifier");

    i2s_chan_config_t channels = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channels.dma_desc_num = kDmaBuffers;
    channels.dma_frame_num = kDmaFrames;
    channels.auto_clear_before_cb = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&channels, &tx, nullptr), kTag, "Allocate speaker DMA");
    i2s_std_config_t config{};
    config.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kRate);
    config.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    config.gpio_cfg = {.mclk = mclk, .bclk = bclk, .ws = ws, .dout = dout, .din = I2S_GPIO_UNUSED, .invert_flags = {}};
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(tx, &config), kTag, "Set speaker I2S format");
    i2s_event_callbacks_t callbacks{};
    callbacks.on_sent = dma_sent;
    ESP_RETURN_ON_ERROR(i2s_channel_register_event_callback(tx, &callbacks, nullptr), kTag, "Track speaker output");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(tx), kTag, "Enable speaker DMA");

    audio_codec_i2s_cfg_t data{};
    data.port = I2S_NUM_0;
    data.tx_handle = tx;
    audio_codec_i2c_cfg_t i2c{};
    i2c.port = I2C_NUM_0;
    i2c.addr = ES8311_CODEC_DEFAULT_ADDR;
    i2c.bus_handle = bus;
    es8311_codec_cfg_t chip{};
    chip.ctrl_if = audio_codec_new_i2c_ctrl(&i2c);
    chip.gpio_if = audio_codec_new_gpio();
    chip.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;
    chip.pa_pin = -1;
    chip.use_mclk = true;
    chip.hw_gain.pa_voltage = 5;
    chip.hw_gain.codec_dac_voltage = 3.3f;
    esp_codec_dev_cfg_t dev{};
    dev.dev_type = ESP_CODEC_DEV_TYPE_OUT;
    dev.codec_if = es8311_codec_new(&chip);
    dev.data_if = audio_codec_new_i2s_data(&data);
    ESP_RETURN_ON_FALSE(dev.codec_if && dev.data_if, ESP_FAIL, kTag, "Speaker codec interfaces");
    auto out = esp_codec_dev_new(&dev);
    esp_codec_dev_sample_info_t format{};
    format.bits_per_sample = 16;
    format.channel = 2;
    format.sample_rate = kRate;
    constexpr int volume = 100;
    ESP_RETURN_ON_FALSE(out && esp_codec_dev_open(out, &format) == ESP_CODEC_DEV_OK &&
        esp_codec_dev_set_out_vol(out, volume) == ESP_CODEC_DEV_OK &&
        esp_codec_dev_set_out_mute(out, false) == ESP_CODEC_DEV_OK, ESP_FAIL, kTag, "Open speaker codec");
    speaker = out;
    speaker_volume = volume;
    int gain = -1, mute = -1;
    esp_codec_dev_read_reg(out, 0x32, &gain);
    esp_codec_dev_read_reg(out, 0x31, &mute);
    std::printf("SPX_SPEAKER volume=%d dac_gain=%d dac_control=%d\n", volume, gain, mute);
    return amp.enable();
}

void play(void *) {
    size_t submitted = 0;
    bool ok = true;
    while (true) {
        Pcm *raw = nullptr;
        const TickType_t wait_ticks = submitted && monitor_stop ? 1 : portMAX_DELAY;
        const auto got = xQueueReceive(playback_queue, &raw, wait_ticks);
        poll_stop();
        if (got != pdTRUE) continue;
        if (!raw) {
            const auto deadline = esp_timer_get_time() + 1000000;
            while (dma_audio_frames.load(std::memory_order_acquire) < submitted &&
                   esp_timer_get_time() < deadline) {
                poll_stop();
                vTaskDelay(1);
            }
            playback_ok = ok && submitted && dma_audio_frames.load(std::memory_order_acquire) == submitted;
            if (!playback_ok && !stopped.load()) std::puts("SPX_AUDIO_ERROR DMA did not send the complete utterance");
            submitted = 0;
            ok = true;
            xTaskNotifyGive(synthesis_task);
            continue;
        }
        std::unique_ptr<Pcm> pcm(raw);
        if (stopped.load()) continue;
        if (!submitted) {
            int32_t wait;
            while ((wait = static_cast<int32_t>(play_not_before_us.load(std::memory_order_acquire) -
                           static_cast<uint32_t>(esp_timer_get_time()))) > 0) {
                vTaskDelay(monitor_stop ? 1 : std::max<TickType_t>(1, pdMS_TO_TICKS(wait / 1000)));
                poll_stop();
                if (stopped.load()) break;
            }
            if (stopped.load()) continue;
            std::puts("SPX_PLAYING stream");
        }
        for (size_t offset = 0; ok && offset < pcm->size();) {
            poll_stop();
            if (stopped.load()) break;
            const auto bytes = std::min<size_t>(pcm->size() - offset, 4 * kDmaFrames) * sizeof(int16_t);
            const auto sent = xStreamBufferSend(audio_pipe, pcm->data() + offset, bytes, pdMS_TO_TICKS(1000));
            const auto frames = sent / sizeof(int16_t);
            ok = frames != 0;
            offset += frames;
            submitted += frames;
        }
    }
}

void begin_playback() {
    stopped.store(0, std::memory_order_release);
    monitor_stop = false;
    first_dma_end_us.store(0, std::memory_order_relaxed);
    dma_audio_frames.store(0, std::memory_order_relaxed);
    play_not_before_us.store(static_cast<uint32_t>(esp_timer_get_time()), std::memory_order_relaxed);
}

void enqueue_audio(std::unique_ptr<Pcm> pcm) {
    auto *buffer = pcm.release();
    xQueueSend(playback_queue, &buffer, portMAX_DELAY);
}

bool finish_playback() {
    enqueue_audio(nullptr);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    return playback_ok;
}

uint32_t output_gap_frames() {
    if (!dma_audio_frames.load(std::memory_order_acquire)) return 0;
    return dma_last_frame.load(std::memory_order_relaxed) - dma_first_frame.load(std::memory_order_relaxed)
           - dma_audio_frames.load(std::memory_order_relaxed);
}

int read_request(TickType_t timeout = portMAX_DELAY) {
    if (next_command >= 0) {
        const int c = next_command;
        next_command = -1;
        return c;
    }
    uint8_t input = 0;
    const int count = serial_read(&input, 1, timeout);
    return count == 1 ? input : -1;
}

#include "voice_upload.hpp"

void set_volume(bool audio) {
    int level = 0;
    for (int i = 0; i < 3; ++i) {
        const int digit = read_request(pdMS_TO_TICKS(250));
        if (digit < '0' || digit > '9') return;
        level = level * 10 + digit - '0';
    }
    if (!audio || level > 100 || esp_codec_dev_set_out_vol(speaker, level) != ESP_CODEC_DEV_OK) {
        std::puts("SPX_AUDIO_ERROR volume");
        return;
    }
    speaker_volume = level;
    std::printf("SPX_VOLUME %d\n", speaker_volume);
}

int hex_digit(int ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

// ASCII framing keeps a damaged request from being decoded as another console command.
bool read_text_packet(std::vector<uint8_t>& packet) {
    constexpr size_t max_bytes = 4096;
    const auto deadline = esp_timer_get_time() + 5'000'000;
    int high = -1;
    bool valid = true;
    while (esp_timer_get_time() < deadline) {
        const int ch = read_request(pdMS_TO_TICKS(350));
        if (ch == '\n') return valid && high < 0;
        if (ch < 0) return false;
        const int digit = hex_digit(ch);
        if (digit < 0 || packet.size() >= max_bytes) valid = false;
        if (!valid) continue;
        if (high < 0) {
            high = digit;
        } else {
            packet.push_back(static_cast<uint8_t>(high * 16 + digit));
            high = -1;
        }
    }
    return false;
}

struct TextStreamOptions {
    int startup_samples;
    uint32_t startup_guard_us = 0;
};

#if CONFIG_IDF_TARGET_ESP32S3
constexpr TextStreamOptions kStream{2048, 16000};
#else
constexpr TextStreamOptions kStream{1024, 110000};
#endif

struct StreamOutput {
    bool play;
    std::unique_ptr<Pcm> pending;
    size_t first_limit;
    size_t samples = 0;
    int64_t first_pcm = 0;
    int64_t trace_start = 0;
    int64_t first_audible_sample = -1;
    int64_t queue_us = 0, wait_us = 0, front_us = 0;
    uint32_t crc = 0;
    uint32_t startup_guard_us = 0;
    bool started_playback = false;
    bool more_clauses = false;
    bool following_segment = false;
    size_t next_phones = 0;
    int first_frames = 0;
    SpeechControls control{};
    tv_pitch_stats stats{};
};

void flush_stream(StreamOutput& out) {
    if (stopped.load() || !out.pending || out.pending->empty()) return;
    out.crc = esp_rom_crc32_le(out.crc, reinterpret_cast<const uint8_t *>(out.pending->data()),
                              out.pending->size() * sizeof(int16_t));
    if (!out.started_playback && out.play && out.startup_guard_us) {
        const auto now = esp_timer_get_time();
        int64_t begin = now + out.startup_guard_us;
#if CONFIG_IDF_TARGET_ESP32S3
        // A short first clause may end before the next encoder pass
        // can deliver audio. Reserve time only for the actual deficit.
        if (out.more_clauses) {
            const int frames = std::clamp(out.first_frames, 60, 164);
            const int64_t budget =
                !out.next_phones ? 550000 + 2100 * (164 - frames) :
                // Two very short clauses can exhaust the audio queue before
                // the next sentence finishes frontend and prosody processing.
                out.next_phones <= 16 ? (out.following_segment ? 715000 : 480000) :
                out.next_phones <= 35 ? 635000 - 1350 * (frames - 80) :
                out.next_phones <= 44 ? 752000 - 2400 * (frames - 80) :
                980000 - 4600 * (frames - 80);
            // Lower rates expand the next clause and may require a
            // duration pass and a recursive split before the next PCM.
            const int64_t slow_guard = std::max(0, 100 - out.control.tempo) * 6000;
            begin = std::max(begin, out.trace_start + budget + slow_guard);
        }
#endif
        play_not_before_us.store(static_cast<uint32_t>(begin), std::memory_order_release);
    }
    out.started_playback = true;
    if (out.play) {
        const auto started = esp_timer_get_time();
        enqueue_audio(std::move(out.pending));
        out.queue_us += esp_timer_get_time() - started;
    } else {
        out.pending.reset();
    }
}

void on_pcm(void *user, const float *pcm, int n) {
    auto& out = *static_cast<StreamOutput *>(user);
    if (!out.started_playback) poll_stop();
    if (stopped.load()) return;
    if (!out.first_pcm) out.first_pcm = esp_timer_get_time();
    if (!out.pending) out.pending = std::make_unique<Pcm>();
    out.pending->reserve(out.pending->size() + n);
    for (int i = 0; i < n; ++i) {
        const auto sample = std::lround(std::clamp(pcm[i], -1.0f, 1.0f) * 32767.f);
        if (out.first_audible_sample < 0 && std::abs(sample) >= 230)
            out.first_audible_sample = out.samples + i;
        out.pending->push_back(sample);
    }
#if CONFIG_IDF_TARGET_ESP32S3
    std::printf("SPX_STREAM_CHUNK ready_us=%lld offset=%zu samples=%d\n",
                static_cast<long long>(esp_timer_get_time() - out.trace_start), out.samples, n);
#else
    // Do not stall every 1024-sample block on the 115200-baud debug console.
    if (out.samples == 0) {
        std::printf("SPX_STREAM_CHUNK ready_us=%lld offset=0 samples=%d\n",
                    static_cast<long long>(esp_timer_get_time() - out.trace_start), n);
    }
#endif
    out.samples += n;
    if (out.started_playback || out.pending->size() >= out.first_limit) flush_stream(out);
}

void push_streamed_clause(BoardModel& model, const Phones& phones, StreamOutput& out) {
    if (stopped.load()) return;
    try {
        model.stream_clause(phones, on_pcm, &out, out.samples == 0, out.samples ? nullptr : &out.first_frames,
                            out.control, out.stats);
    } catch (const BoardModel::ClauseTooLong&) {
        auto [left, right] = model.split_clause(phones);
        if (!out.samples) {
            out.more_clauses = true;
            out.next_phones = right.ids.size();
        }
        push_streamed_clause(model, left, out);
        push_streamed_clause(model, right, out);
    }
}

template<class Produce>
void run_streamed_clauses(BoardModel& model, bool audio, const TextStreamOptions& options, Produce&& produce) {
    begin_playback();
    const auto start = esp_timer_get_time();
    StreamOutput out{.play = audio, .pending = nullptr, .first_limit = static_cast<size_t>(options.startup_samples),
                     .trace_start = start, .startup_guard_us = options.startup_guard_us};
    size_t count = 0;
    bool ok = true;
    try {
        auto consume = [&](const auto& phones) {
            push_streamed_clause(model, Phones{{phones.ids.begin(), phones.ids.end()},
                                               {phones.stress.begin(), phones.stress.end()}}, out);
            std::printf("SPX_STREAM_CLAUSE index=%zu ready_us=%lld samples=%zu\n", count++,
                        static_cast<long long>(esp_timer_get_time() - start), out.samples);
        };
        produce(consume, out);
        flush_stream(out);
        if (!stopped.load() && !out.samples) throw std::runtime_error("no speech");
    } catch (const std::exception& error) {
        if (!stopped.load()) std::printf("SPX_ERROR %s\n", error.what());
        ok = false;
    }
    const auto elapsed = esp_timer_get_time() - start;
    if (audio && out.started_playback) {
        if (options.startup_guard_us)
            play_not_before_us.store(static_cast<uint32_t>(esp_timer_get_time()), std::memory_order_release);
        ok = finish_playback() && ok && dma_audio_frames.load(std::memory_order_acquire) == out.samples;
    }
    monitor_stop = false;
    if (stopped.load(std::memory_order_acquire)) {
        std::puts("SPX_STOPPED stream");
        return;
    }
    const auto dma_end = first_dma_end_us.load(std::memory_order_relaxed);
    const int play = dma_end ? static_cast<int>(dma_end - static_cast<uint32_t>(start)) - kDmaTimeUs : -1;
    const auto audible = play >= 0 && out.first_audible_sample >= 0
        ? play + out.first_audible_sample * 1000000 / kRate : -1;
    const float mean = out.stats.count ? out.stats.sum / out.stats.count : 0.f;
    const float variance = out.stats.count ?
        std::max(0.f, out.stats.sum2 / out.stats.count - mean * mean) : 0.f;
    const int f0_mhz = out.stats.count ? std::lround(200000.f * std::exp(mean)) : 0;
    const int range_cents = std::lround(std::sqrt(variance) * (1200.f / 0.69314718056f));
    char result[512];
    const int length = std::snprintf(result, sizeof(result),
                "SPX_RESULT stream ok=%d samples=%zu model_samples=%zu ttft_us=%lld play_us=%d "
                "generation_us=%lld dma_samples=%lu gap_samples=%lu audible_us=%lld clauses=%zu pcm_crc=%08lx total_us=%lld front_us=%lld queue_us=%lld wait_us=%lld "
                "tempo=%d pitch=%d intonation=%d f0_mhz=%d spread_cents=%d voice=%s\n",
                ok, out.samples, out.samples, static_cast<long long>(out.first_pcm ? out.first_pcm - start : 0),
                play, static_cast<long long>(elapsed - out.queue_us - out.wait_us - out.front_us),
                static_cast<unsigned long>(dma_audio_frames.load(std::memory_order_relaxed)),
                static_cast<unsigned long>(output_gap_frames()), static_cast<long long>(audible), count,
                static_cast<unsigned long>(out.crc),(long long)elapsed,(long long)out.front_us,(long long)out.queue_us,(long long)out.wait_us,
                out.control.tempo, out.control.pitch, out.control.intonation, f0_mhz, range_cents, model.voice.name);
    // Send the terminal status record through the driver's blocking TX queue.
    if (length > 0 && static_cast<size_t>(length) < sizeof(result))
        serial_write(result, length);
}

void play_input_stream(BoardModel& model, bool audio, const TextStreamOptions& options, bool single = false, bool controlled = false) {
    run_streamed_clauses(model, audio, options, [&](auto&& consume, StreamOutput& out) {
        std::string pending;
        size_t chars = 0, packets = 0, segments = 0;
        bool speech = false;
        auto emit = [&](bool more = false) {
            if (!speech || stopped.load()) return;
            const auto t = esp_timer_get_time();
            model.mixed = std::any_of(pending.begin(), pending.end(), [](unsigned char c) {
                return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            });
            std::vector<spx_tts::TextClause> prepared;
            try {
                prepared = spx_tts::prepare_text(
                    pending, {phones_start, size_t(phones_end - phones_start)}, true);
            } catch (const std::runtime_error& e) {
                // A closing quote can be its own fragment after a sentence boundary.
                // An entirely empty request is still rejected by run_streamed_clauses.
                if (std::string_view(e.what()) != "no readable text") throw;
            }
            pending.clear(); chars = 0; speech = false;
            const auto cost = esp_timer_get_time() - t;
            out.front_us += cost;
            std::printf("SPX_FRONTEND device front_us=%lld clauses=%zu segment=%zu mixed=%d\n",
                        static_cast<long long>(cost), prepared.size(), ++segments, model.mixed);
            if (!out.started_playback && !prepared.empty()) {
                out.more_clauses = more || prepared.size() > 1;
                out.following_segment = more || prepared.size() > 2;
                out.next_phones = prepared.size() > 1 ? prepared[1].phones.ids.size() : 0;
            }
            for (const auto& item : prepared) consume(item.phones);
        };
        while (true) {
            if (single && packets) { emit(); break; }
            if (packets) {
                const auto wait = esp_timer_get_time();
                const int cmd = read_request(pdMS_TO_TICKS(60000));
                out.wait_us += esp_timer_get_time() - wait;
                if (cmd == '.') { emit(); break; }
                if (cmd < 0) throw std::runtime_error("stream timeout");
                if (cmd != '+') throw std::runtime_error("invalid stream command");
            }
            std::vector<uint8_t> data;
            const size_t header = controlled ? 3 : 0;
            if (!read_text_packet(data) || data.size() <= 4 + header || data.size() > (single ? 1284 : 516) + header)
                throw std::runtime_error("invalid stream length");
            const size_t n = data.size() - 4;
            uint32_t expected;
            std::memcpy(&expected, data.data() + n, 4);
            if (esp_rom_crc32_le(0, data.data(), n) != expected)
                throw std::runtime_error("stream checksum");
            // The three control bytes and the text travel together under one
            // checksum. They are local to the utterance, including all splits.
            if (controlled) {
                out.control = {data[0], static_cast<int>(data[1]) - 12, data[2]};
                if (!out.control.valid()) throw std::runtime_error("invalid speech controls");
                monitor_stop = single && audio;
                poll_stop();
            }
            ++packets;
            if (!single) std::printf("SPX_CREDIT packet=%zu\n", packets);
            for (size_t i = header; i < n && !stopped.load();) {
                const unsigned c = data[i];
                const size_t bytes = c < 128 ? 1 : c >= 0xc2 && c <= 0xdf ? 2 :
                    c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
                if (!bytes || i + bytes > n) throw std::runtime_error("invalid UTF-8");
                for (size_t j = 1; j < bytes; ++j)
                    if ((data[i + j] & 0xc0) != 0x80) throw std::runtime_error("invalid UTF-8");
                if ((c == 0xe0 && data[i + 1] < 0xa0) || (c == 0xed && data[i + 1] >= 0xa0) ||
                    (c == 0xf0 && data[i + 1] < 0x90) || (c == 0xf4 && data[i + 1] >= 0x90))
                    throw std::runtime_error("invalid UTF-8");
                std::string_view ch(reinterpret_cast<const char*>(data.data() + i), bytes);
                i += bytes;
                const bool end = ch == "。" || ch == "！" || ch == "？" || ch == "!" || ch == "?" ||
                    ch == "；" || ch == ";" || ch == "\n";
                const bool pause = ch == "，" || ch == "、" || ch == "：";
                if (!speech && (end || pause || c <= 32)) continue;
                pending.append(ch);
                ++chars;
                speech = true;
                // A one-packet request is bounded. Normalize complete fields
                // first so a space or byte budget cannot bisect dates/prices.
                if (end || (pause && chars >= (segments ? 24 : 6)) ||
                    (!single && ((chars >= 48 && c == 32) || chars >= 80)))
                    emit(!single || i < n);
            }
        }
    });
}

} // namespace

extern "C" int spx_speaker_stopped(void) {
    return stopped.load(std::memory_order_acquire) != 0;
}

extern "C" void app_main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    request_io_init();
    const auto load_started = esp_timer_get_time();
    load_voices();
    synthesis_task = xTaskGetCurrentTaskHandle();
    std::printf("SPX_ENGINE W8A8\n");
    audio_pipe = xStreamBufferCreate(kDmaFrames * 24 * sizeof(int16_t), 1);
    bool audio = audio_pipe && open_audio() == ESP_OK;
    if (audio) {
        playback_queue = xQueueCreate(buffered_chunks, sizeof(Pcm *));
        constexpr int playback_core = 0;
        audio = playback_queue && xTaskCreatePinnedToCore(play, "spx_speaker", 4096, nullptr, 6, nullptr, playback_core) == pdPASS;
    }
    (void)spx_tts::prepare_text("你好。", {phones_start, size_t(phones_end - phones_start)}, true);

    std::printf("SPX_WEIGHT_MODE psram startup_us=%lld\n",
                static_cast<long long>(esp_timer_get_time() - load_started));
    ready(*active, audio);
    for (;;) {
        switch (read_request()) {
        case '?': ready(*active, audio); break;
        case 'u': upload_voice(); break;
        case 'v': select_voice(); break;
        case 'a': set_volume(audio); break;
        case 's':
            play_input_stream(*active, audio, kStream);
            break;
        case 'p':
            play_input_stream(*active, audio, kStream, true, true);
            break;
        case 'q':
            play_input_stream(*active, audio, kStream, true);
            break;
        }
    }
}
