// Included in the speaker's anonymous namespace after read_request().
// The synthesis task owns this single volatile slot. A command is accepted
// only after playback has drained, so no DMA task can retain a weight view.
static_assert(std::size(kVoices) == 4);
constexpr unsigned kBlock = 16384;
constexpr unsigned kWeightBytes = kVoices[0].bytes;
static_assert(kVoices[1].bytes == kWeightBytes && kVoices[2].bytes == kWeightBytes &&
              kVoices[3].bytes == kWeightBytes);
const char* resident[2]{};
char* slot = nullptr;
std::optional<BoardModel> active;

template<class... Args>
bool response(const char* format, Args... args) {
    char buffer[320];
    const int count = std::snprintf(buffer, sizeof(buffer), format, args...);
    return count > 0 && static_cast<unsigned>(count) < sizeof(buffer) &&
           usb_serial_jtag_write_bytes(buffer, count, pdMS_TO_TICKS(1000)) == count;
}

void choose_resident(unsigned index) {
    active.reset();
    std::memcpy(slot, resident[index], kWeightBytes);
    std::memset(slot + kWeightBytes, 0, 64);
    active.emplace(kVoices[index], slot);
}

void select_voice() {
    char name[5]{};
    for (int i = 0; i < (name[0] == 'T' ? 4 : 3); ++i) {
        const int c = read_request(pdMS_TO_TICKS(500));
        if (c < 0) break;
        name[i] = static_cast<char>(c);
    }
    unsigned index = 0;
    while (index < std::size(kVoices) && std::strcmp(name, kVoices[index].name)) ++index;
    if (index == std::size(kVoices) || (index >= 2 && &active->voice != &kVoices[index])) {
        response("SPX_VOICE_ERROR voice not loaded\n");
        return;
    }
    const auto t0 = esp_timer_get_time();
    if (&active->voice != &kVoices[index]) choose_resident(index);
    response("SPX_VOICE voice=%s switch_us=%lld\n", active->voice.name,
             static_cast<long long>(esp_timer_get_time() - t0));
}

// USB Serial/JTAG returns arbitrary partial reads, including splits across
// the ring buffer wrap. Bound each block by elapsed time, not read count.
bool read_frame(void* dst, unsigned count) {
    auto* bytes = static_cast<uint8_t*>(dst);
    const TickType_t start = xTaskGetTickCount();
    constexpr TickType_t limit = pdMS_TO_TICKS(2000);
    while (count) {
        const TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= limit) return false;
        const int n = usb_serial_jtag_read_bytes(bytes, count, limit - elapsed);
        if (n <= 0) return false;
        bytes += n;
        count -= static_cast<unsigned>(n);
    }
    return true;
}

bool transfer(const VoiceSpec& spec) {
    unsigned offset = 0;
    unsigned retries = 0;
    while (offset < spec.bytes) {
        uint32_t frame[2]{};
        const unsigned count = std::min(kBlock, spec.bytes - offset);
        if (!read_frame(frame, sizeof(frame)) || frame[0] != offset ||
            !read_frame(slot + offset, count)) return false;
        const auto* bytes = reinterpret_cast<const uint8_t*>(slot + offset);
        if (esp_rom_crc32_le(0, bytes, count) != frame[1]) {
            if (++retries > 2 || !response("RETRY\n")) return false;
            continue;
        }
        retries = 0;
        offset += count;
        if (!response("OK\n")) return false;
    }
    return esp_rom_crc32_le(0, reinterpret_cast<const uint8_t*>(slot), spec.bytes) == spec.crc;
}

void upload_voice() {
    const int index = read_request(pdMS_TO_TICKS(500)) - '0';
    const int speed = read_request(pdMS_TO_TICKS(500)) - '0';
    if ((index != 2 && index != 3) || (speed != 1 && speed != 2 && speed != 4)) {
        response("SPX_VOICE_ERROR invalid transfer\n");
        return;
    }
    const auto& spec = kVoices[index];
    if (&active->voice != &spec) {
        // Same framing as the P4 bridge. Native USB ignores the line rate.
        if (!response("SPX_UPLOAD voice=%s bytes=%u block=%u baud=%u\n",
                      spec.name, spec.bytes, kBlock, speed * 1000000u)) return;
        const unsigned fallback = &active->voice == &kVoices[1] ? 1 : 0;
        active.reset();
        if (!transfer(spec)) {
            response("ABORT\n");
            // Drain the final partial block, never parse weight data as text.
            uint8_t discard[256];
            const TickType_t start = xTaskGetTickCount();
            while (xTaskGetTickCount() - start < pdMS_TO_TICKS(120) &&
                   usb_serial_jtag_read_bytes(discard, sizeof(discard), pdMS_TO_TICKS(20)) > 0) {}
            choose_resident(fallback);
            response("SPX_VOICE_ERROR upload failed\n");
            return;
        }
        std::memset(slot + spec.bytes, 0, 64);
        active.emplace(spec, slot);
    }
    response("SPX_LOADED voice=%s bytes=%u crc=%08lx\n", spec.name, spec.bytes,
             static_cast<unsigned long>(spec.crc));
}

void ready(const BoardModel& model, bool audio) {
    response("SPX_READY cpu_mhz=%d psram=%zu audio=%d volume=%d cache_bytes=%zu free_psram=%zu "
             "voice=%s voices=K01,E06,E01,TW02 w8a8=1 prosody=1 upload=1 stop=1 cached=K01,E06%s "
             "min_psram=%zu largest_psram=%zu\n",
             CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, esp_psram_get_size(), int(audio), speaker_volume,
             model.stream_cache_bytes(), heap_caps_get_free_size(MALLOC_CAP_SPIRAM), model.voice.name,
             &model.voice == &kVoices[2] ? ",E01" : &model.voice == &kVoices[3] ? ",TW02" : "",
             heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
             heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

void load_voices() {
    // Keep both read-only blobs mapped in flash, but cache one model in PSRAM.
    // Reserve one weight slot before any variable-sized frontend allocation.
    slot = static_cast<char*>(heap_caps_aligned_alloc(16, kWeightBytes + 64, MALLOC_CAP_SPIRAM));
    ESP_ERROR_CHECK(slot ? ESP_OK : ESP_ERR_NO_MEM);
    esp_partition_mmap_handle_t maps[2]{};
    for (unsigned n = 0; n < 2; ++n) {
        const auto& spec = kVoices[n];
        const auto* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, spec.name);
        ESP_ERROR_CHECK(part && part->size >= spec.bytes ? ESP_OK : ESP_ERR_INVALID_SIZE);
        const void* ptr = nullptr;
        ESP_ERROR_CHECK(esp_partition_mmap(part, 0, spec.bytes, ESP_PARTITION_MMAP_DATA, &ptr, &maps[n]));
        resident[n] = static_cast<const char*>(ptr);
        const auto crc = esp_rom_crc32_le(0, static_cast<const uint8_t*>(ptr), spec.bytes);
        std::printf("SPX_WEIGHTS voice=%s bytes=%u crc32=%08lx\n", spec.name, spec.bytes, static_cast<unsigned long>(crc));
        ESP_ERROR_CHECK(crc == spec.crc ? ESP_OK : ESP_FAIL);
    }
    // Keep the voice state off the main task stack during recursive clause splits.
    choose_resident(0);
}
