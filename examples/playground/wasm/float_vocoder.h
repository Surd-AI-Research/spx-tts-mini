#pragma once
#include "float_stack.h"

namespace spxfloat {
// One utterance, with 192 acoustic features and 3 prosody values per frame.
Vec vocoder(const Model& m, const Vec& acoustic, const Vec& prosody);
} // namespace spxfloat
