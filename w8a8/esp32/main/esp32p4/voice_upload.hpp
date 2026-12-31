// Included inside the speaker's anonymous namespace, after read_request().
// The two flash voices stay resident. USB transfers fill separate volatile
// slots. Accept only a known size and compiled-in CRC, never a flash address.
static_assert(std::size(kVoices) == 4);
std::optional<BoardModel> active;
constexpr unsigned kResident = 2;
constexpr unsigned kBlock = 16384;
const char* blobs[std::size(kVoices)]{};

bool read_frame(void* dst, unsigned count) {
    return uart_read_bytes(UART_NUM_0, dst, count, pdMS_TO_TICKS(2000)) == int(count);
}

void reply_frame(const char* msg) {
    uart_write_bytes(UART_NUM_0, msg, std::strlen(msg));
}

void upload_voice() {
    const int index = read_request(pdMS_TO_TICKS(500)) - '0';
    const int speed = read_request(pdMS_TO_TICKS(500)) - '0';
    if ((index != 2 && index != 3) || (speed != 1 && speed != 2 && speed != 4)) {
        std::puts("SPX_VOICE_ERROR invalid transfer");
        return;
    }
    const auto& spec = kVoices[index];
    if (blobs[index]) {
        std::printf("SPX_LOADED voice=%s bytes=%u crc=%08lx\n", spec.name, spec.bytes,
                    static_cast<unsigned long>(spec.crc));
        return;
    }
    const unsigned baud = speed * 1000000u;
    auto *cache = static_cast<uint8_t*>(heap_caps_aligned_alloc(16, spec.bytes + 64, MALLOC_CAP_SPIRAM));
    if (!cache) {
        std::puts("SPX_VOICE_ERROR insufficient memory");
        return;
    }
    std::printf("SPX_UPLOAD voice=%s bytes=%u block=%u baud=%u\n", spec.name, spec.bytes, kBlock, baud);
    uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(150));
    bool ok = uart_set_baudrate(UART_NUM_0, baud) == ESP_OK;
    unsigned offset = 0;
    unsigned retries = 0;
    while (ok && offset < spec.bytes) {
        // One little-endian offset and CRC per block. Stop-and-wait limits
        // in-flight bytes even on UART adapters with no flow control.
        uint32_t frame[2]{};
        const unsigned size = std::min(kBlock, spec.bytes - offset);
        if (!read_frame(frame, sizeof(frame)) || frame[0] != offset ||
            !read_frame(cache + offset, size)) {
            ok = false;
            break;
        }
        if (esp_rom_crc32_le(0, cache + offset, size) != frame[1]) {
            if (++retries > 2) { ok = false; break; }
            reply_frame("RETRY\n");
            continue;
        }
        offset += size;
        retries = 0;
        reply_frame("OK\n");
    }
    if (!ok) reply_frame("ABORT\n");
    uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(150));
    vTaskDelay(pdMS_TO_TICKS(100));
    uart_flush_input(UART_NUM_0);
    uart_set_baudrate(UART_NUM_0, 115200);
    if (!ok || esp_rom_crc32_le(0, cache, spec.bytes) != spec.crc) {
        heap_caps_free(cache);
        std::puts("SPX_VOICE_ERROR upload failed");
        return;
    }
    std::memset(cache + spec.bytes, 0, 64);
    blobs[index] = reinterpret_cast<const char*>(cache);
    std::printf("SPX_LOADED voice=%s bytes=%u crc=%08lx\n", spec.name, spec.bytes,
                static_cast<unsigned long>(spec.crc));
}

void ready(const BoardModel& model, bool audio) {
    std::printf("SPX_READY cpu_mhz=%d psram=%zu audio=%d volume=%d cache_bytes=%zu free_psram=%zu "
                "voice=%s voices=K01,E06,E01,TW02 w8a8=1 prosody=1 upload=1 stop=1 cached=K01,E06%s%s\n",
                CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, esp_psram_get_size(), audio, speaker_volume,
                model.stream_cache_bytes(), heap_caps_get_free_size(MALLOC_CAP_SPIRAM), model.voice.name,
                blobs[2] ? ",E01" : "", blobs[3] ? ",TW02" : "");
}

void select_voice() {
    char name[5]{};
    for (int i = 0; i < (name[0] == 'T' ? 4 : 3); ++i) {
        const int c = read_request(pdMS_TO_TICKS(500));
        if (c < 0) break;
        name[i] = static_cast<char>(c);
    }
    unsigned index = 0;
    while (index < std::size(kVoices) && std::strcmp(name, kVoices[index].name) != 0) ++index;
    if (index >= std::size(kVoices) || !blobs[index]) {
        std::puts("SPX_VOICE_ERROR unknown voice");
        return;
    }
    const auto t0 = esp_timer_get_time();
    // This loop is serial. The previous request has drained its DMA
    // queue before switching the active voice.
    if (&active->voice != &kVoices[index]) {
        active.emplace(kVoices[index], blobs[index]);
    }
    std::printf("SPX_VOICE voice=%s switch_us=%lld\n", active->voice.name,
                static_cast<long long>(esp_timer_get_time() - t0));
}

void load_voices() {
    // This P4 has 32 MiB of PSRAM. Populate both immutable voice buffers once.
    // Each partition is mapped separately and unmapped before loading the next one.
    for (size_t n = 0; n < kResident; ++n) {
        const auto& spec = kVoices[n];
        const auto* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, spec.name);
        ESP_ERROR_CHECK(part && part->size >= spec.bytes ? ESP_OK : ESP_ERR_INVALID_SIZE);
        auto* cache = static_cast<char*>(heap_caps_aligned_alloc(16, spec.bytes + 64, MALLOC_CAP_SPIRAM));
        ESP_ERROR_CHECK(cache ? ESP_OK : ESP_ERR_NO_MEM);
        const void* ptr = nullptr;
        esp_partition_mmap_handle_t mapping{};
        ESP_ERROR_CHECK(esp_partition_mmap(part, 0, spec.bytes, ESP_PARTITION_MMAP_DATA, &ptr, &mapping));
        std::memcpy(cache, ptr, spec.bytes);
        std::memset(cache + spec.bytes, 0, 64);
        esp_partition_munmap(mapping);
        const auto crc = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t*>(cache), spec.bytes);
        std::printf("SPX_WEIGHTS voice=%s bytes=%u crc32=%08lx\n", spec.name, spec.bytes, static_cast<unsigned long>(crc));
        ESP_ERROR_CHECK(crc == spec.crc ? ESP_OK : ESP_FAIL);
        blobs[n] = cache;
    }
    // Keep the voice state off the main task stack during recursive clause splits.
    active.emplace(kVoices[0], blobs[0]);
}
