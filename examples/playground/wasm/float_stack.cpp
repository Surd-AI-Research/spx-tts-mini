// Single-utterance inference for the SPX TTS Mini transformer stacks.
#include "float_stack.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#ifdef __wasm_simd128__
#include <wasm_simd128.h>
#endif

namespace spxfloat {
namespace {
constexpr int channels = 192, heads = 4, width = channels / heads, hidden = 640;
constexpr int kernel = 7;

struct Rotary {
    Vec cs, sn;
    explicit Rotary(int n) : cs(n * width / 2), sn(cs.size()) {
        for (int d = 0; d < width; d += 2) {
            const float inverse = 1.f / std::pow(10000.f, float(d) / width);
            for (int t = 0; t < n; ++t) {
                cs[(t * width + d) / 2] = std::cos(t * inverse);
                sn[(t * width + d) / 2] = std::sin(t * inverse);
            }
        }
    }

    void apply(float* x, int t) const {
        for (int d = 0; d < width; d += 2) {
            int i = (t * width + d) / 2;
            float a = x[d], b = x[d + 1];
            x[d] = a * cs[i] - b * sn[i];
            x[d + 1] = a * sn[i] + b * cs[i];
        }
    }
};

inline float dot(const float* a, const float* b) {
#ifdef __wasm_simd128__
    v128_t sum = wasm_f32x4_splat(0.f);
    for (int d = 0; d < width; d += 4) {
        auto p = wasm_f32x4_mul(wasm_v128_load(a + d), wasm_v128_load(b + d));
        sum = wasm_f32x4_add(sum, p);
    }
    return (wasm_f32x4_extract_lane(sum, 0) + wasm_f32x4_extract_lane(sum, 1)) +
           (wasm_f32x4_extract_lane(sum, 2) + wasm_f32x4_extract_lane(sum, 3));
#else
    float sum = 0;
    for (int d = 0; d < width; ++d) sum += a[d] * b[d];
    return sum;
#endif
}

// Materialize one head and one row of scores at a time, even for long passages.
Vec attention(const Vec& qkv, const Rotary& table, int n) {
    Vec y(n * channels);
    Vec q(n * width), k(q.size()), v(q.size()), score(n);
    const float scale = 1.f / std::sqrt(float(width));
    for (int h = 0; h < heads; ++h) {
        for (int t = 0; t < n; ++t) {
            const float* p = qkv.data() + t * 3 * channels + h * width;
            std::copy_n(p, width, q.data() + t * width);
            std::copy_n(p + channels, width, k.data() + t * width);
            std::copy_n(p + 2 * channels, width, v.data() + t * width);
            table.apply(q.data() + t * width, t);
            table.apply(k.data() + t * width, t);
        }
        for (int t = 0; t < n; ++t) {
            const float* qt = q.data() + t * width;
            for (int j = 0; j < n; ++j)
                score[j] = scale * dot(qt, k.data() + j * width);
            float peak = *std::max_element(score.begin(), score.end());
            float sum = 0;
            for (float& a : score) {
                a = std::exp(a - peak);
                sum += a;
            }
            float* dst = y.data() + t * channels + h * width;
            const float inv = 1.f / sum;
            for (int j = 0; j < n; ++j) {
                const float* src = v.data() + j * width;
                const float p = score[j] * inv;
                for (int d = 0; d < width; ++d) dst[d] += p * src[d];
            }
        }
    }
    return y;
}

Vec depthwise(const Model& m, const std::string& path, const Vec& x, int n) {
    const auto& b = m.get(path + ".bias", channels);
    const auto& w = m.get(path + ".weight", channels * kernel);
    Vec y(x.size());
    for (int i = 0; i < n; ++i)
        std::copy_n(b.data(), channels, y.data() + i * channels);
    for (int tap = 0; tap < kernel; ++tap) {
        float weights[channels];
        for (int c = 0; c < channels; ++c) weights[c] = w[c * kernel + tap];
        const int offset = tap - kernel / 2;
        for (int i = std::max(0, -offset); i < std::min(n, n - offset); ++i) {
            const float* src = x.data() + (i + offset) * channels;
            float* dst = y.data() + i * channels;
            for (int c = 0; c < channels; ++c) dst[c] += src[c] * weights[c];
        }
    }
    return y;
}

void add(Vec& x, const Vec& update) {
    for (size_t i = 0; i < x.size(); ++i) x[i] += update[i];
}
} // namespace

void norm(const Model& m, const std::string& path, Vec& x, int c) {
    if (c <= 0 || x.size() % c) throw std::invalid_argument("Invalid layer norm shape");
    const auto& w = m.get(path + ".weight", c);
    const auto& b = m.get(path + ".bias", c);
    for (size_t off = 0; off < x.size(); off += c) {
        float* row = x.data() + off;
        double sum = 0, squares = 0;
        for (int j = 0; j < c; ++j) {
            sum += row[j];
            squares += double(row[j]) * row[j];
        }
        const double mean = sum / c;
        const float inv = 1.f / std::sqrt(float(squares / c - mean * mean) + 1e-5f);
        for (int j = 0; j < c; ++j)
            row[j] = (row[j] - float(mean)) * inv * w[j] + b[j];
    }
}

Vec stack(const Model& m, const std::string& path, Vec x, int layers) {
    if (x.empty() || x.size() % channels) throw std::invalid_argument("Invalid stack input");
    const int n = int(x.size() / channels);
    Rotary table(n);
    for (int i = 0; i < layers; ++i) {
        const std::string name = path + ".blocks." + std::to_string(i);
        Vec y = x;
        norm(m, name + ".norm1", y, channels);
        y = m.linear(name + ".attention.qkv", y, channels, 3 * channels);
        y = attention(y, table, n);
        add(x, m.linear(name + ".attention.out", y, channels, channels));
        y = x;
        norm(m, name + ".norm2", y, channels);
        y = depthwise(m, name + ".depthwise", y, n);
        y = m.linear(name + ".expand", y, channels, hidden);
        for (float& v : y) v = .5f * v * (1.f + std::erf(v * .7071067811865475f));
        add(x, m.linear(name + ".project", y, hidden, channels));
    }
    norm(m, path + ".norm", x, channels);
    return x;
}

Vec residual(const Model& m, const std::string& path, const Vec& x, int size, int out) {
    Vec y = m.linear(path + ".expand", x, channels, size);
    for (float& v : y) v = v / (1.f + std::exp(-v));
    return m.linear(path + ".project", y, size, out);
}
} // namespace spxfloat
