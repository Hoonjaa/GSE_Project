#pragma once
#include <array>
#include <vector>

using JointMatrix = std::array<float, 16>; // OpenGL/glTF column-major order.
using JointPalette = std::vector<JointMatrix>;

struct SkinInfluence
{
    std::array<float, 4> joints{};
    std::array<float, 4> weights{};
};
