#pragma once
#include <string>
#include <unordered_map>
#include <vector>

namespace spxfloat {
using Vec = std::vector<float>;

struct Model {
    Model(const unsigned char *data, int size, bool int8);
    const Vec &get(const std::string &key, int count) const;
    Vec linear(const std::string &path, const Vec &input, int in, int out) const;

private:
    struct Matrix {
        int in, out;
        Vec packed, scales;
    };
    std::unordered_map<std::string, Vec> values;
    std::unordered_map<std::string, Matrix> matrices;
};
} // namespace spxfloat
