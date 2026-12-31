#pragma once
#include "float_weights.h"

namespace spxfloat {
void norm(const Model& m, const std::string& path, Vec& x, int channels);
Vec stack(const Model& m, const std::string& path, Vec x, int layers);
Vec residual(const Model& m, const std::string& path, const Vec& x, int width, int out);
} // namespace spxfloat
