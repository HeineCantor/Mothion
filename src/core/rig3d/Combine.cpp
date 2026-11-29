#include "core/rig3d/Model.h"

#include "core/rig3d/Pose.h"

#include <algorithm>
#include <limits>

namespace mothion::rig3d {

Model combineModels(const std::vector<const Model *> &models)
{
    Model out;
    constexpr double inf = std::numeric_limits<double>::infinity();
    Vec3 lo{inf, inf, inf}, hi{-inf, -inf, -inf};
    double right = 0; // where the models placed so far end, along x
    for (const Model *m : models) {
        const int node = int(out.nodes.size()), mesh = int(out.meshes.size()), skin = int(out.skins.size());
        const int material = int(out.materials.size()), image = int(out.images.size());
        auto shifted = [](int index, int by) { return index >= 0 ? index + by : index; };

        Part part;
        part.firstNode = node;
        part.nodeCount = int(m->nodes.size());
        part.firstMorph = int(out.morphs.size());
        part.morphCount = int(m->morphs.size());
        restBounds(*m, part.boundsCenter, part.boundsRadius);
        for (int j : m->joints())
            part.joints.push_back(j + node);

        for (Node n : m->nodes) {
            n.parent = shifted(n.parent, node);
            for (int &c : n.children)
                c += node;
            n.mesh = shifted(n.mesh, mesh);
            n.skin = shifted(n.skin, skin);
            out.nodes.push_back(std::move(n));
        }
        for (int n : m->order)
            out.order.push_back(n + node);
        for (Skin s : m->skins) {
            for (int &j : s.joints)
                j += node;
            out.skins.push_back(std::move(s));
        }
        for (Mesh me : m->meshes) {
            for (Primitive &p : me.primitives)
                p.material = shifted(p.material, material);
            out.meshes.push_back(std::move(me));
        }
        for (Material ma : m->materials) {
            ma.texture = shifted(ma.texture, image);
            out.materials.push_back(std::move(ma));
        }
        out.images.insert(out.images.end(), m->images.begin(), m->images.end());
        for (MorphSlot slot : m->morphs) {
            slot.mesh += mesh;
            out.morphs.push_back(std::move(slot));
        }

        // Its half sizes (a model made by hand has none worked out: its radius all round).
        const double r = part.boundsRadius;
        const Vec3 half = m->boundsRadius > 0 ? m->boundsHalf : Vec3{r, r, r};
        if (!out.parts.empty())
            part.rest.translation.x = right + 0.2 * half.x - (part.boundsCenter.x - half.x);
        const Vec3 center = part.boundsCenter + part.rest.translation;
        right = center.x + half.x;
        const Vec3 a = center - half, b = center + half;
        lo = {std::min(lo.x, a.x), std::min(lo.y, a.y), std::min(lo.z, a.z)};
        hi = {std::max(hi.x, b.x), std::max(hi.y, b.y), std::max(hi.z, b.z)};
        out.parts.push_back(std::move(part));
    }
    if (lo.x <= hi.x) {
        out.boundsCenter = (lo + hi) * 0.5;
        out.boundsHalf = (hi - lo) * 0.5;
        out.boundsRadius = std::max(1e-6, length(out.boundsHalf));
    }
    return out;
}

} // namespace mothion::rig3d
