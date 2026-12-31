#pragma once

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "tv.h"

struct SpeechControls {
    int tempo = 100, pitch = 0, intonation = 100;
    bool valid() const {
        return tempo >= 75 && tempo <= 130 && pitch >= -5 && pitch <= 5 &&
               intonation >= 60 && intonation <= 150;
    }
    void apply(tv_options& opts) const {
        if (!valid()) throw std::invalid_argument("invalid speech controls");
        opts.tempo_percent = tempo;
        opts.pitch_semitones = pitch;
        opts.intonation_percent = intonation;
    }
};

struct Phones {
    std::vector<unsigned> ids, stress;
};

// Use the Mandarin rate for any clause containing a Mandarin language token.
inline tv_options stream_options(const tv_model& model, const Phones& phones, bool first_clause,
                                 float zh_speed = 0.94f, float en_speed = 0.81f) {
    tv_options options{};
    const auto zh = static_cast<unsigned>(model.zh_token);
    const bool has_zh = std::find(phones.ids.begin(), phones.ids.end(), zh) != phones.ids.end();
    options.speed = has_zh ? zh_speed : en_speed;
    options.max_frames = 420;
#ifdef CONFIG_IDF_TARGET_ESP32P4
    options.acoustic_lookahead = 8;
    options.stream_block_samples = 1024;
    options.stream_prefetch_frames = 24;
#else
    options.acoustic_lookahead = 1;
    options.stream_block_samples = 2048;
    options.stream_prefetch_frames = 64;
#endif
    options.acoustic_past = 128;
#ifdef ESP_PLATFORM
    // Artificial splits need no sentence pause. Limit *non-speech* frames
    // on each side, including when a clause is retried after TV_TOO_LONG.
    // When resuming in English inside a bilingual phrase the previous
    // clause already supplied the pause. Retain a single onset frame.
    const bool resume_english = !first_clause && has_zh && phones.ids.size() > 2 &&
                                static_cast<int>(phones.ids[1]) == model.en_token;
    options.initial_bos_max_frames = resume_english ? 1 : 3;
    const auto last = phones.ids.size() > 2 ? phones.ids[phones.ids.size() - 2] : 0;
    const bool sentence = last == 6 || last == 7 || last == 8;  // . ? !
    options.trailing_max_frames = last == static_cast<unsigned>(model.comma_token) ? 18 :
                                  sentence ? 32 : 3;
#else
    // Keep the desktop CLI's original pauses and clause boundaries.
    options.initial_bos_max_frames = first_clause ? 3 : 0;
#endif
    return options;
}

// Prefer a word boundary in the middle third. Restore the active language
// marker on the right so each half can be synthesized independently.
inline std::pair<Phones, Phones> split_clause(const tv_model& model, const Phones& phones) {
    const size_t count = phones.ids.size();
    if (count < 8) throw std::runtime_error("cannot split overlong phoneme sequence");
    const size_t middle = count / 2;
    size_t split = middle, best_distance = count;
    for (size_t i = std::max<size_t>(3, count / 3); i <= 2 * count / 3 && i + 3 < count; ++i) {
        const size_t distance = i > middle ? i - middle : middle - i;
        if (static_cast<int>(phones.ids[i]) == model.space_token && distance < best_distance) {
            split = i;
            best_distance = distance;
        }
    }

#ifdef ESP_PLATFORM
    // On device, keep nearby punctuation on the left for shorter pauses.
    size_t punct_distance = count;
    for (size_t i = std::max<size_t>(3, count / 3); i <= 2 * count / 3 && i + 3 < count; ++i) {
        const auto id = phones.ids[i];
        const size_t distance = i > middle ? i - middle : middle - i;
        if ((static_cast<int>(id) == model.comma_token || (id >= 6 && id <= 8)) && distance < punct_distance) {
            split = i + 1;
            punct_distance = distance;
        }
    }
    const size_t next = split + (static_cast<int>(phones.ids[split]) == model.space_token);
    const int first = phones.ids[next];
    const bool restore_language = first != model.zh_token && first != model.en_token;
#else
    const size_t next = split + (best_distance != count);
    const bool restore_language = true;
#endif
    Phones left{{phones.ids.begin(), phones.ids.begin() + split},
                {phones.stress.begin(), phones.stress.begin() + split}};
    left.ids.push_back(phones.ids.back());
    left.stress.push_back(phones.stress.back());
    Phones right{{phones.ids.front()}, {phones.stress.front()}};
    for (size_t i = split; restore_language && i-- > 1;) {
        const int token = phones.ids[i];
        if (token == model.zh_token || token == model.en_token) {
            right.ids.push_back(token);
            right.stress.push_back(0);
            break;
        }
    }
    right.ids.insert(right.ids.end(), phones.ids.begin() + next, phones.ids.end());
    right.stress.insert(right.stress.end(), phones.stress.begin() + next, phones.stress.end());
    return {std::move(left), std::move(right)};
}
