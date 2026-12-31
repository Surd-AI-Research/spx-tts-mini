#include "float_vocoder.h"
#include "tv.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>

namespace spxfloat {
namespace {
// The reference synthesizer draws one CPU torch.randn stream per utterance.
// Each 16-value block pairs the first eight uniforms with the last eight.
Vec excitation(int samples) {
    static_assert(TV_HOP % 16 == 0);
    std::mt19937 generator(0);
    Vec noise(samples);
    for (int base = 0; base < samples; base += 16) {
        float u[16];
        for (auto& x : u) x = (generator() & 0xffffffu) * 0x1p-24f;
        for (int j = 0; j < 8; ++j) {
            const float radius = std::sqrt(-2.f * std::log(1.f - u[j]));
            const float angle = 6.283185307179586f * u[j + 8];
            noise[base + j] = radius * std::cos(angle);
            noise[base + j + 8] = radius * std::sin(angle);
        }
    }
    return noise;
}
} // namespace

Vec vocoder(const Model& m, const Vec& acoustic, const Vec& prosody) {
    if (acoustic.empty() || acoustic.size() % 192 || acoustic.size() > 3000 * 192 ||
        prosody.size() != acoustic.size() / 192 * 3)
        throw std::invalid_argument("Invalid vocoder input");
    const int frames = static_cast<int>(acoustic.size() / 192);
    auto envelope = [&](const std::string& path, int width, int out) {
        Vec values = m.linear(path, acoustic, 192, out);
        const Vec delta = residual(m, path + "_residual", acoustic, width, out);
        for (size_t i = 0; i < values.size(); ++i) values[i] += delta[i];
        return values;
    };
    const Vec harmonic = envelope("vocoder.harmonic", 384, 98);
    const Vec noise = envelope("vocoder.noise", 160, 36);
    Vec f0(frames);
    for (int t = 0; t < frames; ++t)
        f0[t] = std::clamp(200.f * std::exp(prosody[3 * t]), 50.f, 600.f);

    const Vec source = excitation(frames * TV_HOP);
    Vec wave(frames * TV_HOP);
    tv_vocoder(harmonic.data(), noise.data(), f0.data(), source.data(), frames, wave.data());
    return wave;
}
} // namespace spxfloat
