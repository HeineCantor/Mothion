#include "core/rig3d/Ik.h"

#include <algorithm>
#include <cmath>

namespace mothion::rig3d {

namespace {

// The turn of the part a node is of, as the pose places it.
Quat placedTurn(const Model &model, const Pose &pose, int node)
{
    const std::size_t part = std::size_t(model.partOf(node));
    return part < pose.placements.size() ? pose.placements[part].rotation : Quat{};
}

Quat parentTurn(const Model &model, const Pose &pose, int node)
{
    const int parent = model.nodes[std::size_t(node)].parent;
    return parent >= 0 ? nodeTurn(model, pose, parent) : placedTurn(model, pose, node);
}

Quat slerp(const Quat &a, Quat b, double t)
{
    double d = dot(a, b);
    if (d < 0) {
        b = {-b.w, -b.x, -b.y, -b.z};
        d = -d;
    }
    if (d > 0.9995)
        return Quat{a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}.normalized();
    const double theta = std::acos(std::clamp(d, -1.0, 1.0));
    const double sa = std::sin((1 - t) * theta) / std::sin(theta), sb = std::sin(t * theta) / std::sin(theta);
    return Quat{a.w * sa + b.w * sb, a.x * sa + b.x * sb, a.y * sa + b.y * sb, a.z * sa + b.z * sb}.normalized();
}

// The local turn of `node` once it is turned by `world` (a turn in the model's space round its start), brought within
// its limits, softly first: within the soft zone of a limit a turn toward it goes only part of the way.
Quat limitedTurn(const Model &model, const Rig &rig, const Pose &pose, int node, const Quat &world)
{
    const Quat parent = parentTurn(model, pose, node);
    const Quat current = pose.rotations[std::size_t(node)];
    const Quat wanted = (parent.conjugate() * world * parent * current).normalized();
    const NodeLimit &limit = rig.limits[std::size_t(node)];
    Quat out = limit.clamp(wanted);
    const double zone = rig.settings[std::size_t(node)].softZone * kPi / 180.0;
    if (zone > 0) {
        const double before = limit.margin(current), after = limit.margin(out);
        if (after < before && after < zone) {
            out = slerp(current, out, std::max(0.1, after / zone));
            out = limit.clamp(out);
        }
    }
    return out;
}

bool isBone(const Model &model, int node)
{
    return model.isJoint(node);
}

} // namespace

Rig Rig::make(const Model &model, const std::vector<JointSettings> &settings)
{
    Rig rig;
    rig.settings = settings;
    rig.settings.resize(model.nodes.size());
    rig.limits.resize(model.nodes.size());
    for (std::size_t n = 0; n < model.nodes.size(); ++n)
        rig.limits[n] = {model.nodes[n].rotation, limitFrame(model, int(n)), JointLimit(rig.settings[n])};
    if (model.parts.empty()) {
        Vec3 center;
        rig.scales.resize(1);
        restBounds(model, center, rig.scales[0]);
    } else {
        for (const Part &part : model.parts)
            rig.scales.push_back(part.boundsRadius);
    }
    return rig;
}

double Rig::scaleFor(const Model &model, const Pose &pose, int node) const
{
    const std::size_t part = std::size_t(model.partOf(node));
    const double size = part < scales.size() ? scales[part] : 1.0;
    return part < pose.placements.size() ? size * std::abs(pose.placements[part].scale) : size;
}

Quat nodeTurn(const Model &model, const Pose &pose, int node)
{
    // (The global matrix's rotation; a node's scale is taken as uniform.)
    std::vector<int> up;
    for (int n = node; n >= 0; n = model.nodes[std::size_t(n)].parent)
        up.push_back(n);
    Quat q = placedTurn(model, pose, node);
    for (auto it = up.rbegin(); it != up.rend(); ++it)
        q = q * pose.rotations[std::size_t(*it)];
    return q;
}

std::vector<int> ikChain(const Model &model, const Rig &rig, int node)
{
    std::vector<int> chain;
    if (node < 0 || node >= int(model.nodes.size()))
        return chain;
    for (int n = model.nodes[std::size_t(node)].parent; n >= 0; n = model.nodes[std::size_t(n)].parent) {
        if (rig.settings[std::size_t(n)].anchor || !isBone(model, n))
            break;
        chain.push_back(n);
    }
    return chain;
}

std::vector<int> limbChain(const Model &model, const Rig &rig, int node)
{
    const std::vector<int> whole = ikChain(model, rig, node);
    const std::vector<int> joints = model.joints();
    auto bone = [&](int n) { return std::binary_search(joints.begin(), joints.end(), n); };
    auto forks = [&](int n) {
        int limbs = 0;
        for (int c : model.nodes[std::size_t(n)].children) {
            const auto &below = model.nodes[std::size_t(c)].children;
            limbs += bone(c) && std::any_of(below.begin(), below.end(), bone);
        }
        return limbs > 1;
    };
    std::vector<int> chain;
    for (int n : whole) {
        if (!chain.empty() && forks(n))
            break;
        chain.push_back(n);
    }
    return chain;
}

std::vector<int> gripChain(const Model &model, const Rig &rig, int node)
{
    std::vector<int> chain;
    if (node < 0 || node >= int(model.nodes.size()) || rig.settings[std::size_t(node)].anchor || !isBone(model, node))
        return chain;
    chain.push_back(node);
    const std::vector<int> joints = model.joints();
    auto bone = [&](int n) { return std::binary_search(joints.begin(), joints.end(), n); };
    for (int n : ikChain(model, rig, node)) {
        int limbs = 0;
        for (int c : model.nodes[std::size_t(n)].children) {
            const auto &below = model.nodes[std::size_t(c)].children;
            limbs += bone(c) && std::any_of(below.begin(), below.end(), bone);
        }
        if (limbs > 1)
            break;
        chain.push_back(n);
    }
    return chain;
}

Vec3 nodePosition(const Model &model, const Pose &pose, int node)
{
    return globalMatrices(model, pose)[std::size_t(node)].translationPart();
}

bool solveIk(const Model &model, const Rig &rig, Pose &pose, int node, const Vec3 &target, const IkOptions &options)
{
    const std::vector<int> chain = options.grip   ? gripChain(model, rig, node)
                                   : options.limb ? limbChain(model, rig, node)
                                                  : ikChain(model, rig, node);
    if (node < 0 || node >= int(model.nodes.size()))
        return false;
    const double scale = rig.scaleFor(model, pose, node);
    const double tolerance = options.tolerance * scale;
    const double tiny = 1e-4 * scale; // CSP's 1e-4 on lengths, for a model of size 1
    // What is brought to the target.
    auto tipIn = [&](const std::vector<Mat4> &g) {
        return options.grip ? g[std::size_t(node)].point(*options.grip) : g[std::size_t(node)].translationPart();
    };
    auto tip = [&] { return tipIn(globalMatrices(model, pose)); };
    auto reached = [&] { return length(tip() - target) <= tolerance; };
    if (chain.empty())
        return reached();
    for (int it = 0; it < options.iterations; ++it) {
        if (reached())
            return true;
        for (int j : chain) {
            const std::vector<Mat4> g = globalMatrices(model, pose);
            const Vec3 p = g[std::size_t(j)].translationPart();
            const Vec3 a = tipIn(g) - p, b = target - p;
            if (length(a) * length(b) < tiny * tiny)
                continue;
            const Vec3 axis = cross(a, b);
            if (length(axis) < tiny * tiny)
                continue; // already pointing there (or straight away: no one way to turn)
            const Vec3 n = normalized(axis);
            double theta = std::acos(std::clamp(dot(a, b) / (length(a) * length(b)), -1.0, 1.0));
            theta *= 1 - std::clamp(rig.settings[std::size_t(j)].stiffness, 0.0, 0.99);
            const Quat before = pose.rotations[std::size_t(j)];
            const Quat after = limitedTurn(model, rig, pose, j, Quat::axisAngle(n, theta));
            if (rig.limits[std::size_t(j)].limit.isFree()) {
                pose.rotations[std::size_t(j)] = after;
                continue;
            }
            // What is left of the turn once limited: taken back if it moves the node the wrong way.
            pose.rotations[std::size_t(j)] = after;
            const Vec3 moved = tip() - p;
            const Vec3 done = cross(a, moved);
            if (length(done) > tiny * tiny && dot(normalized(done), n) < 0.1)
                pose.rotations[std::size_t(j)] = before;
        }
    }
    return reached();
}

void aimAt(const Model &model, const Rig &rig, Pose &pose, int node, const Vec3 &target, int rounds,
           const std::optional<Vec3> &grip)
{
    if (node < 0 || node >= int(model.nodes.size()))
        return;
    // The parent, then the bones above it that follow, while each does.
    std::vector<int> bones;
    for (int n = grip ? node : model.nodes[std::size_t(node)].parent; n >= 0; n = model.nodes[std::size_t(n)].parent) {
        if (!isBone(model, n) || (!bones.empty() && !rig.settings[std::size_t(n)].follow))
            break;
        bones.push_back(n);
    }
    // From the top down: each takes 1/n of the angle still left (n: the bones still to turn, itself included), so the
    // parent, last, takes all that is left and the node points at the target.
    std::reverse(bones.begin(), bones.end());
    const double tiny = 1e-4 * rig.scaleFor(model, pose, node);
    for (int round = 0; round < std::max(1, rounds); ++round)
        for (std::size_t i = 0; i < bones.size(); ++i) {
            const int j = bones[i];
            const std::vector<Mat4> g = globalMatrices(model, pose);
            const Vec3 p = g[std::size_t(j)].translationPart();
            const Vec3 tip = grip ? g[std::size_t(node)].point(*grip) : g[std::size_t(node)].translationPart();
            const Vec3 a = tip - p, b = target - p;
            const Vec3 axis = cross(a, b);
            if (length(a) * length(b) < tiny * tiny || length(axis) < tiny * tiny)
                continue;
            const double theta = std::acos(std::clamp(dot(a, b) / (length(a) * length(b)), -1.0, 1.0));
            const double share = theta / double(bones.size() - i);
            pose.rotations[std::size_t(j)] = limitedTurn(model, rig, pose, j, Quat::axisAngle(normalized(axis), share));
        }
}

void twistNode(const Model &model, const Rig &rig, Pose &pose, int node, double radians)
{
    if (node < 0 || node >= int(model.nodes.size()))
        return;
    const NodeLimit &limit = rig.limits[std::size_t(node)];
    // Round the bone's own axis: the limit frame's x, in the node's space.
    const Vec3 axis = limit.frame.rotate({1, 0, 0});
    const Quat turned = (pose.rotations[std::size_t(node)] * Quat::axisAngle(axis, radians)).normalized();
    pose.rotations[std::size_t(node)] = limit.clamp(turned);
}

void rotateNode(const Model &model, const Rig &rig, Pose &pose, int node, const Vec3 &axis, double radians)
{
    if (node < 0 || node >= int(model.nodes.size()))
        return;
    pose.rotations[std::size_t(node)] = limitedTurn(model, rig, pose, node, Quat::axisAngle(axis, radians));
}

} // namespace mothion::rig3d
