#pragma once

#include "core/rig3d/Pose.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

// The surface of a posed model, to point at: each triangle belongs to the bone that holds it most.
namespace mothion::rig3d {

struct Surface
{
    std::vector<Vec3> vertices;                          // in the model's space
    std::vector<std::array<std::uint32_t, 3>> triangles; // of the vertices
    std::vector<int> bones;                              // for each triangle: its bone (a node), -1 for none
};

// A skinned triangle belongs to the bone with the most weight on its corners (the bones of a palm counting as their
// hand, which is what one means to take there); one of a mesh no skin bends, to the node
// that carries it, or the nearest above it that is a bone.
Surface surfaceOf(const Model &model, const Pose &pose);

struct SurfaceHit
{
    int bone = -1;
    Vec3 point;
    double distance = 0; // along the ray, in lengths of its direction
};

// The nearest triangle of a bone that the ray from `origin` toward `direction` goes through, from either side.
std::optional<SurfaceHit> hit(const Surface &surface, const Vec3 &origin, const Vec3 &direction);

} // namespace mothion::rig3d
