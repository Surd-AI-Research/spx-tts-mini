#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "esp_heap_caps.h"
#include <string_view>
#include "voice.h"
#include "stream.hpp"
#include "tv.h"
#include "tv_kernels.h"

class BoardModel {
public:
    class ClauseTooLong : public std::runtime_error {
    public:
        explicit ClauseTooLong(int frames)
            : std::runtime_error("predicted " + std::to_string(frames) + " acoustic frames") {}
    };

    BoardModel(const VoiceSpec& spec, const char *weights) : voice(spec), packed(weights, spec.bytes) { load(packed.data()); }
    ~BoardModel() { tv_model_free(&model); }
    BoardModel(const BoardModel&) = delete;
    BoardModel& operator=(const BoardModel&) = delete;

    const VoiceSpec& voice;
    bool mixed = false;
    std::pair<Phones, Phones> split_clause(const Phones& phones) const {
        return ::split_clause(model, phones);
    }

    size_t stream_cache_bytes() const { return voice.bytes; }

    void stream_clause(const Phones& phones, tv_audio_fn on_audio, void* user, bool first_clause, int* frame_count,
                       const SpeechControls& control, tv_pitch_stats& stats) {
        auto options = stream_options(model, phones, first_clause, voice.zh, voice.en);
        options.mixed = mixed;
        options.clause_frames = frame_count;
        control.apply(options);
        options.pitch_stats = &stats;
        options.on_audio = on_audio;
        options.audio_user = user;
        const auto result = synthesize(phones, options);
        tv_free(result.durations);
    }

private:
    void load(const char* data) {
        tv_model_free(&model);
        if (tv_model_init(&model, data, packed.size()))
            throw std::runtime_error(std::string("W8A8 model: ") + model.error);
    }

    tv_result synthesize(const Phones& phones, const tv_options& options) {
        if (phones.ids.empty() || phones.ids.size() != phones.stress.size() || phones.ids.size() > 512)
            throw std::invalid_argument("invalid cached phone sequence");
        const std::vector<int32_t> ids(phones.ids.begin(), phones.ids.end());
        const std::vector<int32_t> stress(phones.stress.begin(), phones.stress.end());
        tv_result result{};
        tv_profile_reset();
        const int status = tv_synthesize(&model, ids.data(), stress.data(), ids.size(), 0, &options, &result);
        if (status == TV_TOO_LONG) throw ClauseTooLong(result.n_frames);
        if (status) throw std::runtime_error("W8A8 synthesis failed: " + std::to_string(status) +
                                             " frames=" + std::to_string(result.n_frames));
        return result;
    }

    std::string_view packed;
    tv_model model{};

};
