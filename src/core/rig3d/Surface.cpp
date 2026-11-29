#include "core/rig3d/Surface.h"

#include "core/rig3d/Skinning.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace mothion::rig3d {

namespace {

// For each node, the bone its part of the surface is taken as: itself, but for the bones of a palm, taken as their hand.
// A palm bone is one named "palm" or "metacarpal" (not the thumb's, whose metacarpal bends like a finger) hung, through
// other such bones or not, from one named "hand" or "wrist".
std::vector<int> takenAs(const Model &model)
{
    auto named = [&](int n, std::initializer_list<const char *> words) {
        std::string name = model.nodes[std::size_t(n)].name;
        for (char &c : name)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        return std::any_of(words.begin(), words.end(), [&](const char *w) { return name.find(w) != std::string::npos; });
    };
    auto palm = [&](int n) { return named(n, {"palm", "metacarpal"}) && !named(n, {"thumb"}); };
    std::vector<int> out(model.nodes.size());
    for (std::size_t n = 0; n < out.size(); ++n) {
        out[n] = int(n);
        if (!palm(int(n)))
            continue;
        int up = model.nodes[n].parent;
        while (up >= 0 && palm(up) && !named(up, {"hand", "wrist"}))
            up = model.nodes[std::size_t(up)].parent;
        if (up >= 0 && named(up, {"hand", "wrist"}) && model.isJoint(up))
            out[n] = up;
    }
    return out;
}

} // namespace

Surface surfaceOf(const Model &model, const Pose &pose)
{
    Surface out;
    const std::vector<int> joints = model.joints();
    const std::vector<int> as = takenAs(model);
    auto isBone = [&](int n) { return std::binary_search(joints.begin(), joints.end(), n); };
    // The nodes that carry each mesh, in the order posedMeshes() goes through them.
    std::vector<int> carriers;
    for (int n : model.order)
        if (const int mesh = model.nodes[std::size_t(n)].mesh; mesh >= 0)
            carriers.insert(carriers.end(), model.meshes[std::size_t(mesh)].primitives.size(), n);
    const std::vector<PosedPrimitive> posed = posedMeshes(model, pose);
    for (std::size_t i = 0; i < posed.size() && i < carriers.size(); ++i) {
        const Node &node = model.nodes[std::size_t(carriers[i])];
        const Primitive &prim = model.meshes[std::size_t(posed[i].mesh)].primitives[std::size_t(posed[i].primitive)];
        const std::uint32_t base = std::uint32_t(out.vertices.size());
        const std::size_t count = posed[i].positions.size() / 3;
        for (std::size_t v = 0; v < count; ++v)
            out.vertices.push_back({posed[i].positions[v * 3], posed[i].positions[v * 3 + 1], posed[i].positions[v * 3 + 2]});
        const Skin *skin = node.skin >= 0 && prim.weights.offsets.size() == count + 1 ? &model.skins[std::size_t(node.skin)]
                                                                                      : nullptr;
        int carried = carriers[i];
        while (carried >= 0 && !isBone(carried))
            carried = model.nodes[std::size_t(carried)].parent;
        std::vector<std::pair<int, float>> held; // the weight on the triangle of each bone
        for (std::size_t t = 0; t + 2 < prim.indices.size(); t += 3) {
            const std::array<std::uint32_t, 3> corners{prim.indices[t], prim.indices[t + 1], prim.indices[t + 2]};
            int bone = carried >= 0 ? as[std::size_t(carried)] : -1;
            if (skin) {
                held.clear();
                for (std::uint32_t v : corners)
                    for (std::uint32_t k = prim.weights.offsets[v]; k < prim.weights.offsets[v + 1]; ++k) {
                        const std::size_t j = prim.weights.joint[k];
                        if (j >= skin->joints.size())
                            continue;
                        const int taken = as[std::size_t(skin->joints[j])];
                        auto it = std::find_if(held.begin(), held.end(), [taken](const auto &h) { return h.first == taken; });
                        if (it == held.end())
                            it = held.insert(held.end(), {taken, 0.0f});
                        it->second += prim.weights.weight[k];
                    }
                const auto most = std::max_element(held.begin(), held.end(),
                                                   [](const auto &a, const auto &b) { return a.second < b.second; });
                bone = most != held.end() ? most->first : -1;
            }
            out.triangles.push_back({base + corners[0], base + corners[1], base + corners[2]});
            out.bones.push_back(bone);
        }
    }
    return out;
}

std::optional<SurfaceHit> hit(const Surface &s, const Vec3 &origin, const Vec3 &direction)
{
    std::optional<SurfaceHit> best;
    for (std::size_t i = 0; i < s.triangles.size(); ++i) {
        if (s.bones[i] < 0)
            continue;
        // Möller–Trumbore.
        const Vec3 &a = s.vertices[s.triangles[i][0]];
        const Vec3 e1 = s.vertices[s.triangles[i][1]] - a, e2 = s.vertices[s.triangles[i][2]] - a;
        const Vec3 p = cross(direction, e2);
        const double det = dot(e1, p);
        if (std::abs(det) < 1e-18)
            continue;
        const Vec3 from = origin - a;
        const double u = dot(from, p) / det;
        if (u < 0 || u > 1)
            continue;
        const Vec3 q = cross(from, e1);
        const double v = dot(direction, q) / det;
        if (v < 0 || u + v > 1)
            continue;
        const double t = dot(e2, q) / det;
        if (t > 0 && (!best || t < best->distance))
            best = SurfaceHit{s.bones[i], origin + direction * t, t};
    }
    return best;
}

} // namespace mothion::rig3d
