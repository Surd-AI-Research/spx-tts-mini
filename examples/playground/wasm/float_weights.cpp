#include "float_weights.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace spxfloat {
namespace {
constexpr int tile = 16;
constexpr int parameters = 4997297;

void require(bool ok) {
    if (!ok) throw std::runtime_error("Invalid SPX tensor or dimensions");
}

// Only accept the compact header layout used by the released Mini checkpoints.
struct Header {
    std::string_view text;
    void consume(std::string_view prefix) {
        require(text.substr(0, prefix.size()) == prefix);
        text.remove_prefix(prefix.size());
    }
    bool next(char c) {
        if (text.empty() || text.front() != c) return false;
        text.remove_prefix(1);
        return true;
    }
    std::string word() {
        consume("\"");
        const auto end = text.find('"');
        require(end > 0 && end < 128);
        std::string key(text.substr(0, end));
        text.remove_prefix(end + 1);
        return key;
    }
    int number() {
        int n = 0;
        auto digits = text.find_first_not_of("0123456789");
        require(digits > 0 && digits <= 8);
        for (char c : text.substr(0, digits)) n = n * 10 + (c - '0');
        text.remove_prefix(digits);
        return n;
    }
};

struct Tensor {
    const unsigned char *bytes;
    int count, rows, columns;
    std::string type;
};

using Table = std::unordered_map<std::string, Tensor>;
Table parse(const unsigned char *data, int size) {
    require(data && size >= 10);
    uint64_t bytes;
    std::memcpy(&bytes, data, 8);
    require(bytes <= 65536 && bytes < uint64_t(size - 8));
    Header h{{reinterpret_cast<const char *>(data + 8), size_t(bytes)}};
    const auto *payload = data + 8 + bytes;
    Table table;
    h.consume("{");
    int offset = 0;
    do {
        std::string name = h.word();
        if (name == "__metadata__") {
            h.consume(":{");
            do { h.word(); h.consume(":"); h.word(); } while (h.next(','));
            h.consume("}");
            continue;
        }
        h.consume(":{\"dtype\":");
        const std::string type = h.word();
        h.consume(",\"shape\":[");
        const int rows = h.number();
        int columns = 0, count = rows, rank = 1;
        require(rows > 0 && rows <= parameters);
        while (h.next(',')) {
            const int dim = h.number();
            require(dim > 0 && count <= parameters / dim && ++rank <= 3);
            columns = rank == 2 ? dim : 0;
            count *= dim;
        }
        h.consume("],\"data_offsets\":[");
        require(h.number() == offset);
        h.consume(",");
        int end = h.number();
        h.consume("]}");
        int width = type == "F32" ? 4 : type == "F16" ? 2 : type == "I8" ? 1 : 0;
        require(width && end - offset == count * width && size_t(end) <= size - 8 - bytes);
        require(table.emplace(name, Tensor{payload + offset, count, rows, columns, type}).second);
        offset = end;
    } while (h.next(','));
    h.consume("}");
    require(offset == size - 8 - int(bytes) && h.text.find_first_not_of(' ') == std::string_view::npos);
    return table;
}

// FP16 occurs only in positive per-group quantization scales.
float scale16(const unsigned char *bytes) {
    int bits = bytes[0] | (int(bytes[1]) << 8);
    require(bits < 0x7c00);
    int e = bits >> 10;
    return e ? std::ldexp(float(1024 + (bits & 1023)), e - 25) : std::ldexp(float(bits), -24);
}

// Activation codes use the reduced unsigned range of PyTorch dynamic Linear.
float quantize(const Vec &input, Vec &codes) {
    auto limits = std::minmax_element(input.begin(), input.end());
    float lo = std::min(*limits.first, 0.f), hi = std::max(*limits.second, 0.f);
    float scale = float((double(hi) - lo) / 127.0);
    if (!(scale > 0)) scale = 0.1f;
    float inverse = 1.f / scale;
    float zero = std::clamp(std::nearbyint(-lo / scale), 0.f, 127.f);
    codes.resize(input.size());
    for (size_t i = 0; i < input.size(); ++i)
        codes[i] = std::clamp(std::nearbyint(input[i] * inverse), -zero, 127.f - zero);
    return scale;
}

// A small output tile keeps the three accumulators in SIMD registers.
// Integer code products also accumulate exactly here: 640 * 127 * 128 < 2^24.
template<int N>
void multiply(const float *input, const float *packed, const float *bias,
              const float *scales, float activation, int in, int out, float *dest) {
    for (int col = 0; col < out; col += tile) {
        using Quad = float __attribute__((vector_size(16)));
        Quad sums[N][tile / 4] = {};
        for (int k = 0; k < in; ++k, packed += tile) {
            Quad weights[tile / 4];
            std::memcpy(weights, packed, sizeof(weights));
            for (int r = 0; r < N; ++r) {
                const float x = input[r * in + k];
                for (int j = 0; j < tile / 4; ++j) sums[r][j] += x * weights[j];
            }
        }
        for (int r = 0; r < N; ++r) {
            for (int j = 0; j < std::min(tile, out - col); ++j) {
                const float sum = sums[r][j / 4][j % 4];
                const int c = col + j;
                dest[r * out + c] = bias[c] + (scales ? sum * activation * scales[c] : sum);
            }
        }
    }
}
} // namespace

Model::Model(const unsigned char *data, int size, bool int8) {
    auto tensors = parse(data, size);
    require(tensors.size() == (int8 ? 277u : 201u));
    int total = 0;
    for (const auto &[key, w] : tensors) {
        if (key.size() >= 6 && key.compare(key.size() - 6, 6, ".scale") == 0) continue;
        require(w.count <= parameters - total);
        total += w.count;
        Vec &v = values[key];
        v.resize(w.count);
        const std::string path = key.substr(0, key.find_last_of('.'));
        const bool linear = w.columns && tensors.count(path + ".bias");
        const bool dynamic = int8 && linear && key.find("acoustic_stack.") == 0;
        Vec scales;
        if (w.type == "F32") {
            require(!dynamic);
            std::memcpy(v.data(), w.bytes, v.size() * sizeof(float));
        } else {
            require(int8 && w.type == "I8");
            const auto &s = tensors.at(key + ".scale");
            const int group = dynamic ? w.columns : 64;
            require(s.count == (w.count + group - 1) / group);
            scales.resize(s.count);
            if (dynamic) {
                require(s.type == "F32");
                std::memcpy(scales.data(), s.bytes, scales.size() * sizeof(float));
            } else {
                require(s.type == "F16");
                for (int i = 0; i < s.count; ++i) scales[i] = scale16(s.bytes + 2 * i);
            }
            for (int i = 0; i < w.count; ++i)
                v[i] = static_cast<int8_t>(w.bytes[i]) * scales[i / group];
        }
        if (!linear) continue;
        Matrix &m = matrices[path];
        m.in = w.columns;
        m.out = w.rows;
        require(m.in <= 640 && m.out <= 640);
        if (dynamic) m.scales = std::move(scales);
        m.packed.resize((m.out + tile - 1) / tile * tile * m.in);
        for (int r = 0; r < m.out; ++r) {
            for (int k = 0; k < m.in; ++k) {
                int j = r * m.in + k;
                m.packed[((r / tile) * m.in + k) * tile + r % tile] =
                    dynamic ? float(static_cast<int8_t>(w.bytes[j])) : v[j];
            }
        }
    }
    require(total == parameters && values.size() == 201);
}

const Vec &Model::get(const std::string &key, int count) const {
    const auto &v = values.at(key);
    require(v.size() == size_t(count));
    return v;
}

Vec Model::linear(const std::string &path, const Vec &input, int in, int out) const {
    const auto &m = matrices.at(path);
    require(in == m.in && out == m.out && !input.empty() && input.size() % in == 0);
    const auto &bias = get(path + ".bias", out);
    Vec codes;
    const float *scales = m.scales.empty() ? nullptr : m.scales.data();
    float scale = scales ? quantize(input, codes) : 1.f;
    const auto *x = scales ? codes.data() : input.data();
    int rows = int(input.size() / in);
    Vec result(rows * out);
    auto *p = result.data();
    for (; rows >= 3; rows -= 3, x += 3 * in, p += 3 * out)
        multiply<3>(x, m.packed.data(), bias.data(), scales, scale, in, out, p);
    for (; rows; --rows, x += in, p += out)
        multiply<1>(x, m.packed.data(), bias.data(), scales, scale, in, out, p);
    return result;
}
} // namespace spxfloat
