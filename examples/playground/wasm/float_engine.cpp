#include "float_engine.h"
#include "float_vocoder.h"
#include "voice.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace spxfloat {
namespace {
std::unique_ptr<Model> model;
bool busy = false;

// Vowel IDs from spx_tts/tiny_voca/text.py, packed low bit first.
bool vowel(int id) {
    constexpr uint32_t bits[] = {
        0x0u, 0xfffff800u, 0x26ba7fffu, 0x8f204861u, 0x7057e916u,
        0x4e0fdeafu, 0x9a9ff9d5u, 0xe757389bu, 0xeff7f3f4u, 0xc9d69bddu,
        0x36b11d9au, 0x9f2dff85u, 0x1f47a6u
    };
    return (bits[id / 32] >> (id % 32)) & 1u;
}

void add(Vec& x, const Vec& y) {
    for (size_t i = 0; i < x.size(); ++i) x[i] += y[i];
}

Vec encode(const Model& m, const int* ids, const int* stress, int count) {
    const auto& token = m.get("tokens.weight", 407 * 192);
    const auto& tone = m.get("stress.weight", 8 * 192);
    const auto& voice = m.get("voices.weight", 192);
    const auto& langs = m.get("languages.weight", 3 * 192);
    Vec x(count * 192);
    int lang = 0;
    for (int i = 0; i < count; ++i) {
        if (ids[i] >= 405) lang = ids[i] - 404;
        for (int c = 0; c < 192; ++c) {
            x[192*i+c] = token[192*ids[i]+c] + tone[192*stress[i]+c] +
                         voice[c] + langs[192*(ids[i] ? lang : 0)+c];
        }
    }
    x = stack(m, "encoder", std::move(x), 4);
    add(x, residual(m, "text_residual", x, 384, 192));
    return x;
}

Vec duration_layer(const Model& m, const Vec& x, int in, const std::string& index) {
    const auto& weight = m.get("duration.conv" + index + ".weight", 128 * in * 3);
    const auto& bias = m.get("duration.conv" + index + ".bias", 128);
    const int n = int(x.size()) / in;
    Vec y(n * 128);
    // Transpose the three convolution taps for contiguous SIMD output lanes.
    Vec packed(weight.size());
    for (int o = 0; o < 128; ++o)
        for (int i = 0; i < in * 3; ++i)
            packed[i*128+o] = weight[o*in*3+i];
    for (int t = 0; t < n; ++t) {
        float* row = y.data() + 128*t;
        std::copy(bias.begin(), bias.end(), row);
        for (int c = 0; c < in; ++c) {
            for (int k = 0; k < 3; ++k) {
                int p = t + k - 1;
                if (p < 0 || p >= n) continue;
                float v = x[p*in+c];
                const float* w = packed.data() + (c*3+k)*128;
                for (int o = 0; o < 128; ++o) row[o] += v*w[o];
            }
        }
    }
    for (float& v : y) v *= 0.5f * (1.f + std::erf(v * 0.7071067812f));
    norm(m, "duration.norm" + index, y, 128);
    return y;
}

Vec expand(const Model& m, const Vec& x, const int* ids, int count,
           float speed, std::vector<int>& owner) {
    auto h = duration_layer(m, x, 192, "1");
    h = duration_layer(m, h, 128, "2");
    const auto prediction = m.linear("duration.out", h, 128, 2);
    Vec features;
    for (int i = 0; i < count; ++i) {
        const int id = ids[i];
        if (id >= 405 || !(id == 4 || id >= 17 || prediction[2*i+1] > 0)) continue;
        float length = std::expm1(std::clamp(prediction[2*i], 0.f, std::log1p(400.f))) / speed;
        if (!std::isfinite(length)) throw std::runtime_error("invalid duration");
        int d = std::max(1, int(std::nearbyint(length)));
        if (owner.size() + d > 3000) return {};
        float duration = std::log1p(float(d)) * .25f;
        for (int j = 0; j < d; ++j) {
            float r = (j + .5f) / d;
            features.insert(features.end(), {r, 1-r, duration});
            owner.push_back(i);
        }
    }
    if (owner.empty()) throw std::runtime_error("empty utterance");
    auto frames = m.linear("frame_position", features, 3, 192);
    const auto& speaker = m.get("frame_voices.weight", 192);
    for (size_t t = 0; t < owner.size(); ++t)
        for (int c = 0; c < 192; ++c)
            frames[t*192+c] = x[owner[t]*192+c] + frames[t*192+c] + speaker[c];
    return frames;
}

int render(const Model& m, const int* ids, const int* stress, int count,
           float speed, int pitch, int intonation) {
    std::vector<int> owner;
    auto frames = expand(m, encode(m, ids, stress, count), ids, count, speed, owner);
    if (frames.empty()) return -2;
    auto h = stack(m, "prosody_stack", std::move(frames), 2);
    add(h, residual(m, "prosody_residual", h, 256, 192));
    auto prosody = m.linear("prosody_head", h, 192, 3);
    int voiced = 0;
    float mean = 0;
    for (size_t t = 0; t < owner.size(); ++t) {
        float* p = prosody.data() + 3*t;
        if (vowel(ids[owner[t]])) p[1] = std::max(p[1], 2.f);
        if (p[1] > 0) {
            mean += p[0];
            ++voiced;
        }
    }
    mean /= std::max(voiced, 1);
    Vec condition(prosody.size());
    for (size_t i = 0; i < prosody.size(); i += 3) {
        if (intonation != 100) prosody[i] = mean + (prosody[i]-mean)*(intonation/100.f);
        condition[i] = std::clamp(prosody[i], -2.f, 1.5f);
        condition[i+1] = float(prosody[i+1] > 0);
        condition[i+2] = std::clamp(prosody[i+2], -4.5f, 3.f);
        // Pitch shift affects the oscillator only.
        prosody[i] += pitch * std::log(2.f) / 12.f;
    }
    add(h, m.linear("prosody_projection", condition, 3, 192));
    auto acoustic = stack(m, "acoustic_stack", std::move(h), 5);
    auto wave = vocoder(m, acoustic, prosody);
    float peak = 0;
    double energy = 0;
    for (float v : wave) {
        peak = std::max(peak, std::abs(v));
        energy += double(v) * v;
    }
    if (peak <= .001f || !std::isfinite(energy)) return -1;
    float gain = std::min(.91 / peak, .082 / std::sqrt(energy / wave.size()));
    std::vector<int16_t> pcm(wave.size());
    for (size_t i = 0; i < wave.size(); ++i)
        pcm[i] = int16_t(std::lround(wave[i]*gain*32767.f));
    spx_pcm(pcm.data(), int(pcm.size()));
    return 0;
}
} // namespace
} // namespace spxfloat

extern "C" int spx_float_load(const unsigned char* data, int size, int int8) {
    using namespace spxfloat;
    if (busy) return -1;
    model.reset();
    if (!data) return size == 0 ? 0 : -1;
    if (size <= 0 || (int8 != 0 && int8 != 1)) return -1;
    try {
        model = std::make_unique<Model>(data, size, int8 != 0);
        return 0;
    } catch (...) {
        return -1;
    }
}

extern "C" int spx_float_speak(const int* ids, const int* stress, int count,
                               double voice_speed, int tempo, int pitch, int intonation) {
    using namespace spxfloat;
    const double speed = voice_speed * tempo / 100.;
    if (!model || busy || !ids || !stress || count < 1 || count > 512 ||
        !std::isfinite(speed) || speed < .25 || speed > 4 ||
        tempo < 75 || tempo > 130 || pitch < -5 || pitch > 5 ||
        intonation < 57 || intonation > 150) return -1;
    for (int i = 0; i < count; ++i)
        if (ids[i] < 0 || ids[i] >= 407 || stress[i] < 0 || stress[i] >= 8) return -1;
    busy = true;
    int status;
    try {
        status = render(*model, ids, stress, count, float(speed), pitch, intonation);
    } catch (...) {
        status = -1;
    }
    busy = false;
    return status;
}
