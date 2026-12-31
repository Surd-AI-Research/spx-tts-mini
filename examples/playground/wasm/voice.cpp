#include "voice.h"
#include "stream.hpp"
#include "tv_kernels.h"

#include <array>
#include <cmath>

namespace {
tv_model model{};
bool loaded = false;
bool busy = false;

void emit(void *, const float *samples, int count) {
    std::array<int16_t, 2048> pcm;
    while (count > 0) {
        const int n = std::min(count, static_cast<int>(pcm.size()));
        for (int i = 0; i < n; ++i) {
            const float scaled = std::clamp(samples[i], -1.0f, 1.0f) * 32767.0f;
            pcm[i] = static_cast<int16_t>(std::lround(scaled));
        }
        spx_pcm(pcm.data(), n);
        samples += n;
        count -= n;
    }
}

int render(const Phones &phones, bool first, float speed, const SpeechControls &controls) {
    auto options = stream_options(model, phones, first, speed, speed);
    controls.apply(options);
    options.on_audio = emit;
    const std::vector<int32_t> ids(phones.ids.begin(), phones.ids.end());
    const std::vector<int32_t> stress(phones.stress.begin(), phones.stress.end());
    tv_result result{};
    const int rc = tv_synthesize(&model, ids.data(), stress.data(),
                                 static_cast<int>(ids.size()), 0, &options, &result);
    tv_free(result.durations);
    if (rc != TV_TOO_LONG) return rc;
    // Use the desktop splitter, including its language marker restoration.
    if (ids.size() < 8) return rc;
    auto [left, right] = split_clause(model, phones);
    const int status = render(left, first, speed, controls);
    return status ? status : render(right, false, speed, controls);
}
}  // namespace

extern "C" int spx_load(const unsigned char *data, int size) {
    if (busy) return -1;
    if (loaded) tv_model_free(&model);
    loaded = false;
    if (!data) return size == 0 ? 0 : -1;
    if (size <= 0) return -1;
    if (tv_model_init(&model, data, static_cast<size_t>(size))) {
        tv_model_free(&model);
        return -1;
    }
    loaded = true;
    return 0;
}

extern "C" int spx_speak(const int *ids, const int *stress, int count, double voice_speed,
                         int tempo, int pitch, int intonation) {
    const SpeechControls controls{tempo, pitch, intonation};
    const float speed = static_cast<float>(voice_speed);
    if (!loaded || busy || !ids || !stress || count < 1 || count > 512 ||
        !controls.valid() || !std::isfinite(speed) || speed <= 0.0f) return -1;
    for (int i = 0; i < count; ++i) {
        if (ids[i] < 0 || ids[i] >= model.vocab_count ||
            stress[i] < 0 || stress[i] >= model.stress_count) return -1;
    }
    busy = true;
    int status;
    try {
        Phones phones;
        phones.ids.assign(ids, ids + count);
        phones.stress.assign(stress, stress + count);
        status = render(phones, true, speed, controls);
    } catch (...) {
        status = -1;
    }
    busy = false;
    return status;
}
