#include "canvas/ModelGizmo.h"

#include "canvas/ViewTransform.h"
#include "document/DocumentController.h"

#include <QApplication>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace mothion::canvas {

namespace {

constexpr double kOrbitDegreesPerPixel = 0.4;
constexpr double kTwistStep = rig3d::kPi / 180.0; // a degree each step of the pointer
// The 3D gizmo, in view pixels: its arrows, its rings, how near the pointer takes one, and where the rest of it is.
constexpr double kArrow = 80, kRing = 55, kNear = 6;
constexpr double kArrowFrom = 14;     // the arrows leave the joint itself to be dragged
constexpr double kOnJoint = 5;        // as near as this a joint wins over a handle across it
constexpr double kDiamondBelow = 18;  // a model's diamond, below its origin
const QPointF kScaleAt{62, 62};
const QRectF kTag{-96, 54, 48, 18};
constexpr int kRingPoints = 64;

QPointF toQ(const rig3d::Vec3 &v)
{
    return {v.x, v.y};
}

double toSegment(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const double l = QPointF::dotProduct(ab, ab);
    const double t = l > 0 ? std::clamp(QPointF::dotProduct(p - a, ab) / l, 0.0, 1.0) : 0.0;
    return QLineF(p, a + ab * t).length();
}

const QColor kAxisColors[3] = {QColor(230, 60, 60), QColor(60, 190, 80), QColor(70, 120, 240)};

// A pelvis: a fork right under the skeleton's root.
bool isPelvis(const rig3d::Model &model, int node)
{
    const int parent = model.nodes[std::size_t(node)].parent;
    if (parent < 0 || !model.isJoint(parent))
        return false;
    const int above = model.nodes[std::size_t(parent)].parent;
    return !(above >= 0 && model.isJoint(above)) && model.nodes[std::size_t(node)].children.size() > 1;
}

// Brings `node` (whose parent is a bone), or the point `grip` it carries, from where `start` has it to `target`, in `pose`, which is `start` still: by IK
// of its limb (rig3d::limbChain()), not of the back and the hips with it.
void reach(const rig3d::Model &model, const rig3d::Rig &rig, const rig3d::Pose &start, rig3d::Pose &pose, int node,
           const rig3d::Vec3 &target, const std::optional<rig3d::Vec3> &grip = std::nullopt)
{
    auto tip = [&](const rig3d::Pose &p) {
        const rig3d::Mat4 g = rig3d::globalMatrices(model, p)[std::size_t(node)];
        return grip ? g.point(*grip) : g.translationPart();
    };
    const rig3d::Vec3 move = target - tip(start);
    const int parent = model.nodes[std::size_t(node)].parent;
    // The pelvis (a fork right under the skeleton's root) is moved itself, and the body with it: turning the root to
    // bring it there would swing everything round.
    if (!grip && isPelvis(model, node)) {
        const rig3d::Mat4 g = rig3d::globalMatrices(model, start)[std::size_t(parent)];
        pose.translations[std::size_t(node)] += g.linear().inverse() * move;
        return;
    }
    rig3d::IkOptions limb;
    limb.limb = true;
    limb.grip = grip;
    auto away = [&](const rig3d::Pose &p) { return rig3d::length(tip(p) - target); };
    // A straight chain pulled along itself has no way to bend that CCD can find: it stays where it was. Only then it is
    // tried again from a little aside (across the view), and kept if it comes nearer; a drag that CCD follows, if not all
    // the way, keeps CCD's own pose, which changes smoothly as the pointer goes.
    if (rig3d::solveIk(model, rig, pose, node, target, limb) || away(pose) <= 0.99 * rig3d::length(move))
        return;
    const rig3d::Vec3 side = rig3d::normalized(rig3d::cross(move, start.camera.eye() - (target - move)));
    rig3d::Pose bent = start;
    rig3d::solveIk(model, rig, bent, node, target + side * (0.25 * rig3d::length(move)), limb);
    rig3d::solveIk(model, rig, bent, node, target, limb);
    if (away(bent) < away(pose) - 1e-3 * rig.scaleFor(model, bent, node))
        pose = std::move(bent);
}

} // namespace

ModelGizmo::ModelGizmo(document::DocumentController *document)
    : m_document(document)
{
}

const doc::Cel *ModelGizmo::cel() const
{
    if (m_document->cameraSelected())
        return nullptr;
    const doc::Cel *c = m_document->document().cel(m_document->currentModelCel());
    return c && !c->model().isEmpty() ? c : nullptr;
}

const doc::Cel *ModelGizmo::host(const doc::Layer **layer) const
{
    const doc::Cel *host = m_document->document().cel(m_document->currentCel());
    const doc::Drawing *drawing = host ? host->drawingAt(m_document->currentFrame()) : nullptr;
    const doc::Layer *found = drawing ? drawing->layer(m_document->currentLayer()) : nullptr;
    if (layer)
        *layer = found;
    return found ? host : nullptr;
}

bool ModelGizmo::shown() const
{
    const doc::Layer *layer = nullptr;
    const doc::Cel *h = cel() ? host(&layer) : nullptr;
    return h && h->properties().visible && layer->properties.visible;
}

bool ModelGizmo::editable() const
{
    const doc::Layer *layer = nullptr;
    const doc::Cel *h = shown() ? host(&layer) : nullptr;
    return h && !h->properties().locked && !layer->properties.locked;
}

int ModelGizmo::chosenJoint() const
{
    const doc::Cel *c = cel();
    return c && c->id() == m_chosenCel && m_chosen >= 0 && m_chosen < int(c->model().model()->nodes.size()) ? m_chosen : -1;
}

QTransform ModelGizmo::toDocument() const
{
    const doc::Cel *h = host();
    if (!h)
        return {};
    const doc::Document &d = m_document->document();
    const int frame = m_document->currentFrame();
    // What the layer follows of its own first, then what its cel does.
    doc::Matrix2x3 own;
    if (const doc::TimeLayer *time = h->timeLayer(m_document->currentLayer()); time && time->parent != doc::kNoId)
        own = d.followMatrix(doc::Document::timeLayerAsCel(*h, *time), frame);
    const doc::CelPose pose = h->motion().isEmpty() ? doc::CelPose{} : h->motion().poseAt(frame);
    const doc::Matrix2x3 m = own.then(pose.matrix(h->motion().pivotX, h->motion().pivotY)).then(d.followMatrix(*h, frame));
    return QTransform(m.a, m.b, m.c, m.d, m.e, m.f);
}

rig3d::Pose ModelGizmo::currentPose() const
{
    const doc::Cel *c = cel();
    if (m_drag)
        return m_drag->pose;
    return rig3d::Pose::fromNumbers(*c->model().model(), m_document->document().deformPoseAt(*c, m_document->currentFrame()));
}

rig3d::Projection ModelGizmo::projection(const rig3d::Pose &pose) const
{
    const doc::Document &d = m_document->document();
    return rig3d::projectionOf(*cel()->model().model(), pose.camera, d.width(), d.height());
}

QPointF ModelGizmo::onPage(const QPointF &docPos) const
{
    return toDocument().inverted().map(docPos);
}

std::vector<std::optional<QPointF>> ModelGizmo::jointPoints(const rig3d::Pose &pose) const
{
    const rig3d::Model &model = *cel()->model().model();
    const std::vector<rig3d::Mat4> g = rig3d::globalMatrices(model, pose);
    const rig3d::Projection p = projection(pose);
    const QTransform toDoc = toDocument();
    std::vector<std::optional<QPointF>> out(model.nodes.size());
    for (int n : model.joints()) {
        const rig3d::Vec3 page = p.toPage(g[std::size_t(n)].translationPart());
        if (page.z > -1 && page.z < 1) // in front of the camera
            out[std::size_t(n)] = toDoc.map(toQ(page));
    }
    return out;
}

std::optional<QPointF> ModelGizmo::jointPoint(int node) const
{
    if (!cel() || node < 0)
        return std::nullopt;
    const auto points = jointPoints(currentPose());
    return std::size_t(node) < points.size() ? points[std::size_t(node)] : std::nullopt;
}

const rig3d::Surface &ModelGizmo::surface() const
{
    const doc::Cel *c = cel();
    const rig3d::Pose pose = currentPose();
    std::vector<double> numbers = pose.toNumbers();
    if (m_shown.cel != c->id() || !(m_shown.rig == c->model()) || m_shown.pose != numbers) {
        m_shown.cel = c->id();
        m_shown.rig = c->model();
        m_shown.pose = std::move(numbers);
        m_shown.surface = rig3d::surfaceOf(*c->model().model(), pose);
    }
    return m_shown.surface;
}

std::optional<rig3d::SurfaceHit> ModelGizmo::hitAt(const QPointF &docPos) const
{
    if (!cel())
        return std::nullopt;
    // The ray from the camera's eye through the pointer.
    const rig3d::Pose pose = currentPose();
    const QPointF page = onPage(docPos);
    const rig3d::Vec3 eye = pose.camera.eye();
    const rig3d::Vec3 through = projection(pose).fromPage(page.x(), page.y(), pose.camera.target);
    return rig3d::hit(surface(), eye, through - eye);
}

int ModelGizmo::boneAt(const QPointF &docPos) const
{
    const std::optional<rig3d::SurfaceHit> found = hitAt(docPos);
    return found ? found->bone : -1;
}

std::optional<QPointF> ModelGizmo::bonePoint(int node) const
{
    if (!cel())
        return std::nullopt;
    const rig3d::Surface &s = surface();
    const rig3d::Projection p = projection(currentPose());
    const QTransform toDoc = toDocument();
    // The middle of one of its triangles that nothing is in front of: one half way along them, for being in the thick.
    std::vector<QPointF> found;
    for (std::size_t i = 0; i < s.triangles.size(); ++i)
        if (s.bones[i] == node) {
            rig3d::Vec3 middle;
            for (std::uint32_t v : s.triangles[i])
                middle += s.vertices[v] / 3.0;
            const QPointF at = toDoc.map(toQ(p.toPage(middle)));
            if (boneAt(at) == node)
                found.push_back(at);
        }
    if (found.empty())
        return std::nullopt;
    return found[found.size() / 2];
}

void ModelGizmo::paintPart(QPainter &painter, const ViewTransform &view, int bone, const QColor &fill) const
{
    const rig3d::Surface &s = surface();
    const rig3d::Pose pose = currentPose();
    const rig3d::Projection p = projection(pose);
    const QTransform toView = toDocument() * view.documentToView();
    const rig3d::Vec3 eye = pose.camera.eye();
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    for (std::size_t i = 0; i < s.triangles.size(); ++i) {
        if (s.bones[i] != bone)
            continue;
        const rig3d::Vec3 &a = s.vertices[s.triangles[i][0]], &b = s.vertices[s.triangles[i][1]],
                          &c = s.vertices[s.triangles[i][2]];
        if (rig3d::dot(rig3d::cross(b - a, c - a), eye - a) <= 0) // the far side
            continue;
        const QPointF corners[3] = {toView.map(toQ(p.toPage(a))), toView.map(toQ(p.toPage(b))), toView.map(toQ(p.toPage(c)))};
        // All the same way round, or two overlapping would cancel out.
        const QPointF u = corners[1] - corners[0], v = corners[2] - corners[0];
        const bool turned = u.x() * v.y() - u.y() * v.x() < 0;
        path.moveTo(corners[0]);
        path.lineTo(corners[turned ? 2 : 1]);
        path.lineTo(corners[turned ? 1 : 2]);
        path.closeSubpath();
    }
    painter.fillPath(path, fill);
}

int ModelGizmo::jointAt(const QPointF &docPos, const ViewTransform &view) const
{
    if (!cel())
        return -1;
    const QPointF at = view.documentToView().map(docPos);
    const auto points = jointPoints(currentPose());
    int best = -1;
    double bestDistance = kGrab;
    for (std::size_t n = 0; n < points.size(); ++n)
        if (points[n]) {
            const double d = QLineF(at, view.documentToView().map(*points[n])).length();
            if (d <= bestDistance) {
                bestDistance = d;
                best = int(n);
            }
        }
    return best;
}

bool ModelGizmo::gizmoShown() const
{
    // Out of the way while the model is dragged by itself (a joint, a diamond, the camera): it comes back when the drag
    // ends. A drag of one of its own handles keeps it.
    const bool own = m_drag && (m_drag->kind == Drag::Kind::MoveAxis || m_drag->kind == Drag::Kind::TurnAxis
                                || m_drag->kind == Drag::Kind::Scale);
    return !m_drag || !m_drag->moved || own;
}

int ModelGizmo::chosenPart() const
{
    const doc::Cel *c = cel();
    return c && c->id() == m_chosenCel && m_part >= 0 && m_part < c->model().model()->partCount() ? m_part : -1;
}

std::vector<QPointF> ModelGizmo::partPoints(const rig3d::Pose &pose, const ViewTransform &view) const
{
    const rig3d::Projection p = projection(pose);
    const QTransform toView = toDocument() * view.documentToView();
    std::vector<QPointF> out;
    for (const rig3d::Placement &placement : pose.placements)
        out.push_back(toView.map(toQ(p.toPage(placement.translation))) + QPointF(0, kDiamondBelow));
    return out;
}

int ModelGizmo::partAt(const QPointF &docPos, const ViewTransform &view) const
{
    if (!cel() || m_rig)
        return -1;
    const QPointF at = view.documentToView().map(docPos);
    const std::vector<QPointF> points = partPoints(currentPose(), view);
    for (std::size_t i = 0; i < points.size(); ++i)
        if (QLineF(at, points[i]).length() <= kGrab)
            return int(i);
    return -1;
}

std::optional<ModelGizmo::Shape> ModelGizmo::shape(const rig3d::Pose &pose, const ViewTransform &view) const
{
    const doc::Cel *c = cel();
    const int joint = chosenJoint(), part = joint >= 0 ? -1 : chosenPart();
    if (!c || m_rig || !editable() || (joint < 0 && part < 0))
        return std::nullopt;
    const rig3d::Model &model = *c->model().model();
    // While a handle is dragged the gizmo keeps the axes it had.
    Shape s;
    rig3d::Quat frame;
    if (joint >= 0) {
        s.pivot = rig3d::nodePosition(model, pose, joint);
        frame = rig3d::nodeTurn(model, pose, joint) * rig3d::limitFrame(model, joint);
    } else {
        s.pivot = pose.placements[std::size_t(part)].translation;
        frame = pose.placements[std::size_t(part)].rotation;
    }
    if (m_world)
        frame = {};
    for (int axis = 0; axis < 3; ++axis)
        s.axes[std::size_t(axis)] =
            rig3d::normalized(frame.rotate({axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0}));
    const rig3d::Projection p = projection(pose);
    const QTransform toView = toDocument() * view.documentToView();
    auto map = [&](const rig3d::Vec3 &v) { return toView.map(toQ(p.toPage(v))); };
    const rig3d::Vec3 at = p.toPage(s.pivot);
    if (at.z <= -1 || at.z >= 1) // behind the camera
        return std::nullopt;
    s.center = map(s.pivot);
    // How long a pixel of the view is at the pivot, across the view.
    const rig3d::Mat4 camera = pose.camera.view();
    const rig3d::Vec3 right{camera(0, 0), camera(0, 1), camera(0, 2)};
    const double step = std::max(pose.camera.distance * 0.01, 1e-9);
    const double pixels = QLineF(s.center, map(s.pivot + right * step)).length();
    if (pixels < 1e-9)
        return std::nullopt;
    const double unit = step / pixels;
    s.length = unit * kArrow;
    const rig3d::Vec3 toEye = pose.camera.eye() - s.pivot;
    for (int axis = 0; axis < 3; ++axis) {
        const std::size_t a = std::size_t(axis);
        const QPointF tip = map(s.pivot + s.axes[a] * s.length);
        if (QLineF(s.center, tip).length() > 2 * kArrowFrom)
            s.tips[a] = tip;
        // The ring in the plane across the axis.
        const rig3d::Vec3 u = s.axes[std::size_t((axis + 1) % 3)], v = s.axes[std::size_t((axis + 2) % 3)];
        for (int i = 0; i <= kRingPoints; ++i) {
            const double t = 2 * rig3d::kPi * i / kRingPoints;
            const rig3d::Vec3 offset = (u * std::cos(t) + v * std::sin(t)) * (unit * kRing);
            s.rings[a].push_back(map(s.pivot + offset));
            s.behind[a].push_back(rig3d::dot(offset, toEye) < -1e-9 * unit * kRing * rig3d::length(toEye));
        }
    }
    if (part >= 0)
        s.scale = s.center + kScaleAt;
    s.tag = kTag.translated(s.center);
    return s;
}

ModelGizmo::Handle ModelGizmo::handleAt(const Shape &s, const QPointF &at, int &axis) const
{
    axis = -1;
    if (s.tag.contains(at))
        return Handle::Space;
    if (s.scale && QLineF(at, *s.scale).length() <= kGrab)
        return Handle::Scale;
    double best = kNear;
    Handle handle = Handle::None;
    for (int a = 0; a < 3; ++a)
        if (const auto &tip = s.tips[std::size_t(a)]) {
            const QLineF whole(s.center, *tip);
            const QPointF from = whole.pointAt(kArrowFrom / whole.length());
            const double d = toSegment(at, from, *tip);
            if (d <= best) {
                best = d;
                axis = a;
                handle = Handle::Arrow;
            }
        }
    if (handle != Handle::None)
        return handle;
    for (int a = 0; a < 3; ++a) {
        const auto &ring = s.rings[std::size_t(a)];
        for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
            const double d = toSegment(at, ring[i], ring[i + 1]);
            if (d <= best) {
                best = d;
                axis = a;
                handle = Handle::Ring;
            }
        }
    }
    return handle;
}

std::optional<QPointF> ModelGizmo::partPoint(int part, const ViewTransform &view) const
{
    if (!cel() || part < 0)
        return std::nullopt;
    const std::vector<QPointF> points = partPoints(currentPose(), view);
    if (std::size_t(part) >= points.size())
        return std::nullopt;
    return view.documentToView().inverted().map(points[std::size_t(part)]);
}

std::optional<QPointF> ModelGizmo::handlePoint(Handle handle, int axis, const ViewTransform &view) const
{
    if (!cel())
        return std::nullopt;
    const std::optional<Shape> s = shape(currentPose(), view);
    if (!s || axis < 0 || axis > 2)
        return std::nullopt;
    std::optional<QPointF> at;
    if (handle == Handle::Arrow) {
        at = s->tips[std::size_t(axis)];
    } else if (handle == Handle::Scale) {
        at = s->scale;
    } else if (handle == Handle::Space) {
        at = s->tag.center();
    } else if (handle == Handle::Ring) {
        // A point of the ring that takes that ring and no other handle.
        for (const QPointF &p : s->rings[std::size_t(axis)]) {
            int found = -1;
            if (handleAt(*s, p, found) == Handle::Ring && found == axis) {
                at = p;
                break;
            }
        }
    }
    if (!at)
        return std::nullopt;
    return view.documentToView().inverted().map(*at);
}

bool ModelGizmo::press(const QPointF &docPos, const ViewTransform &view, Qt::KeyboardModifiers modifiers)
{
    const doc::Cel *c = cel();
    if (!c || !editable() || m_drag)
        return false;
    m_view = &view;
    const rig3d::Model &model = *c->model().model();
    const QPointF at = view.documentToView().map(docPos);
    // In rig mode the dots are what is pointed at; else the gizmo, then a model's diamond, then the surface.
    const std::optional<Shape> gizmo = shape(currentPose(), view);
    int axis = -1;
    const Handle handle = gizmo ? handleAt(*gizmo, at, axis) : Handle::None;
    if (handle == Handle::Space) {
        m_world = !m_world;
        m_lastClickJoint = -1;
        return true;
    }
    std::optional<rig3d::SurfaceHit> found;
    int joint = -1;
    if (m_rig) {
        joint = jointAt(docPos, view);
    } else if (handle == Handle::None && partAt(docPos, view) < 0) {
        found = hitAt(docPos);
        joint = found ? found->bone : -1;
    }
    Drag drag;
    drag.startPage = drag.nowPage = onPage(docPos);
    drag.startView = drag.lastView = at;
    if (handle != Handle::None) {
        m_lastClickJoint = -1;
        drag.node = chosenJoint();
        drag.part = drag.node >= 0 ? -1 : chosenPart();
        drag.pivot = gizmo->pivot;
        drag.center = gizmo->center;
        drag.length = gizmo->length;
        if (handle == Handle::Arrow) {
            drag.kind = Drag::Kind::MoveAxis;
            drag.axis = gizmo->axes[std::size_t(axis)];
            drag.along = *gizmo->tips[std::size_t(axis)] - gizmo->center;
        } else if (handle == Handle::Ring) {
            drag.kind = Drag::Kind::TurnAxis;
            drag.axis = gizmo->axes[std::size_t(axis)];
            drag.angle = std::atan2(at.y() - gizmo->center.y(), at.x() - gizmo->center.x());
            // Round an axis that comes toward the eye a turn goes counterclockwise on screen (y down: the angle falls),
            // unless the view or the cel mirrors what is shown.
            const QTransform toView = toDocument() * view.documentToView();
            const bool toward = rig3d::dot(drag.axis, currentPose().camera.eye() - drag.pivot) >= 0;
            drag.sign = (toward ? -1.0 : 1.0) * (toView.determinant() < 0 ? -1.0 : 1.0);
        } else {
            drag.kind = Drag::Kind::Scale;
        }
    } else if (joint >= 0) {
        m_chosenCel = c->id();
        m_chosen = joint;
        m_part = -1;
        // A second click on the same joint, soon after a click (not a drag): its settings.
        const bool twice = m_lastClickJoint == joint && m_lastClick.isValid()
                           && m_lastClick.elapsed() <= QApplication::doubleClickInterval();
        m_lastClickJoint = -1;
        if (twice && m_editJoint) {
            m_editJoint(c->id(), joint);
            return true;
        }
        if (m_rig) { // nothing moves in rig mode: a press is a click
            m_lastClick.start();
            m_lastClickJoint = joint;
            return true; // in rig mode a joint is chosen, not moved
        }
        drag.node = joint;
        const int parent = model.nodes[std::size_t(joint)].parent;
        if (modifiers & Qt::ControlModifier) {
            drag.kind = Drag::Kind::Twist;
        } else if (parent < 0 || !model.isJoint(parent) || isPelvis(model, joint)) {
            drag.kind = Drag::Kind::Translate; // a root or a pelvis: the body moves
        } else {
            drag.kind = modifiers & Qt::ShiftModifier ? Drag::Kind::Aim : Drag::Kind::Ik;
        }
        drag.gripped = found->point; // (out of rig mode: a bone is taken by its surface)
    } else if (const int part = partAt(docPos, view); part >= 0) {
        m_lastClickJoint = -1;
        m_chosenCel = c->id();
        m_chosen = -1;
        m_part = part;
        drag.kind = Drag::Kind::Place;
        drag.part = part;
    } else {
        m_lastClickJoint = -1;
        if (m_rig || !m_orbitOnEmpty) {
            if (m_chosen >= 0 || m_part >= 0) {
                m_chosen = m_part = -1; // a press on nothing lets go of what was chosen
                if (m_repaint)
                    m_repaint();
            }
            return false; // the press goes to the tool
        }
        drag.kind = modifiers & Qt::AltModifier ? Drag::Kind::Pan
                    : modifiers & Qt::ControlModifier ? Drag::Kind::Dolly
                                                      : Drag::Kind::Orbit;
    }
    drag.before = c->motion();
    const int frame = m_document->currentFrame();
    if (!c->motion().hasKeys(doc::Channel::Deform))
        m_document->beginFirstKey(c->id(), frame);
    drag.startPose = drag.pose = rig3d::Pose::fromNumbers(model, m_document->document().deformPoseAt(*c, frame));
    if (drag.node >= 0 && handle == Handle::None) {
        const rig3d::Mat4 g = rig3d::globalMatrices(model, drag.startPose)[std::size_t(drag.node)];
        drag.grip = g.affineInverse().point(drag.gripped);
    }
    m_drag = std::move(drag);
    return true;
}

void ModelGizmo::apply(Drag &drag)
{
    const doc::Cel *c = cel();
    if (!c)
        return;
    const rig3d::Model &model = *c->model().model();
    const rig3d::Rig rig = rig3d::Rig::make(model, c->model().joints);
    const QPointF delta = drag.lastView - drag.startView;
    switch (drag.kind) {
    case Drag::Kind::Orbit: {
        drag.pose = drag.startPose;
        drag.pose.camera.yaw = drag.startPose.camera.yaw - delta.x() * kOrbitDegreesPerPixel;
        drag.pose.camera.pitch = std::clamp(drag.startPose.camera.pitch + delta.y() * kOrbitDegreesPerPixel, -89.0, 89.0);
        break;
    }
    case Drag::Kind::Dolly: {
        drag.pose = drag.startPose;
        drag.pose.camera.distance = drag.startPose.camera.distance * std::exp(delta.y() * 0.01);
        break;
    }
    case Drag::Kind::Pan: {
        // The point looked at goes the other way of the pointer, in the plane across the view through it.
        drag.pose = drag.startPose;
        const rig3d::Projection p = projection(drag.startPose);
        const rig3d::Vec3 a = p.fromPage(drag.startPage.x(), drag.startPage.y(), drag.startPose.camera.target);
        const rig3d::Vec3 b = p.fromPage(drag.nowPage.x(), drag.nowPage.y(), drag.startPose.camera.target);
        drag.pose.camera.target = drag.startPose.camera.target - (b - a);
        break;
    }
    case Drag::Kind::Translate: {
        drag.pose = drag.startPose;
        const rig3d::Projection p = projection(drag.startPose);
        const std::vector<rig3d::Mat4> g = rig3d::globalMatrices(model, drag.startPose);
        const rig3d::Vec3 at = drag.grip ? drag.gripped : g[std::size_t(drag.node)].translationPart();
        const rig3d::Vec3 move = p.fromPage(drag.nowPage.x(), drag.nowPage.y(), at)
                                 - p.fromPage(drag.startPage.x(), drag.startPage.y(), at);
        // Into the parent's space (the node's place is told there).
        const int parent = model.nodes[std::size_t(drag.node)].parent;
        const rig3d::Mat4 above = parent >= 0 ? g[std::size_t(parent)]
                                              : drag.startPose.placements[std::size_t(model.partOf(drag.node))].matrix();
        const rig3d::Vec3 local = above.linear().inverse() * move;
        drag.pose.translations[std::size_t(drag.node)] = drag.startPose.translations[std::size_t(drag.node)] + local;
        break;
    }
    case Drag::Kind::Aim:
    case Drag::Kind::Ik: {
        // From the pose the drag began with each time: where the pointer is says where the bones are, whatever way it went.
        drag.pose = drag.startPose;
        const rig3d::Projection p = projection(drag.startPose);
        // The point taken goes as far as the pointer went, at its depth.
        const rig3d::Vec3 target = drag.gripped
                                   + (p.fromPage(drag.nowPage.x(), drag.nowPage.y(), drag.gripped)
                                      - p.fromPage(drag.startPage.x(), drag.startPage.y(), drag.gripped));
        if (drag.kind == Drag::Kind::Ik)
            reach(model, rig, drag.startPose, drag.pose, drag.node, target, drag.grip);
        else
            rig3d::aimAt(model, rig, drag.pose, drag.node, target, 2, drag.grip);
        break;
    }
    case Drag::Kind::Twist:
        break; // turned step by step in move()
    case Drag::Kind::Place: {
        drag.pose = drag.startPose;
        const rig3d::Projection p = projection(drag.startPose);
        rig3d::Vec3 &place = drag.pose.placements[std::size_t(drag.part)].translation;
        place += p.fromPage(drag.nowPage.x(), drag.nowPage.y(), place) - p.fromPage(drag.startPage.x(), drag.startPage.y(), place);
        break;
    }
    case Drag::Kind::MoveAxis: {
        drag.pose = drag.startPose;
        // As far along the axis as the pointer went along its arrow.
        const double l = QPointF::dotProduct(drag.along, drag.along);
        const double t = l > 0 ? QPointF::dotProduct(delta, drag.along) / l * drag.length : 0.0;
        const rig3d::Vec3 move = drag.axis * t;
        if (drag.node < 0) {
            drag.pose.placements[std::size_t(drag.part)].translation += move;
            break;
        }
        const int parent = model.nodes[std::size_t(drag.node)].parent;
        if (parent < 0 || !model.isJoint(parent)) {
            const std::vector<rig3d::Mat4> g = rig3d::globalMatrices(model, drag.startPose);
            const rig3d::Mat4 above = parent >= 0 ? g[std::size_t(parent)]
                                                  : drag.startPose.placements[std::size_t(model.partOf(drag.node))].matrix();
            drag.pose.translations[std::size_t(drag.node)] += above.linear().inverse() * move;
            break;
        }
        reach(model, rig, drag.startPose, drag.pose, drag.node, drag.pivot + move);
        break;
    }
    case Drag::Kind::TurnAxis: {
        drag.pose = drag.startPose;
        const double angle = drag.turned * drag.sign;
        if (drag.node >= 0) {
            rig3d::rotateNode(model, rig, drag.pose, drag.node, drag.axis, angle);
        } else {
            rig3d::Quat &turn = drag.pose.placements[std::size_t(drag.part)].rotation;
            turn = (rig3d::Quat::axisAngle(drag.axis, angle) * turn).normalized();
        }
        break;
    }
    case Drag::Kind::Scale: {
        drag.pose = drag.startPose;
        const double from = QLineF(drag.center, drag.startView).length();
        const double now = QLineF(drag.center, drag.lastView).length();
        if (from > 1e-6)
            drag.pose.placements[std::size_t(drag.part)].scale *= std::max(0.01, now / from);
        break;
    }
    }
    publish(drag.pose);
}

void ModelGizmo::publish(const rig3d::Pose &pose)
{
    const doc::Cel *c = cel();
    if (!c || !m_drag)
        return;
    // Each turn on the same side of the sphere of quaternions as it began: the keys in between go the short way.
    rig3d::Pose kept = pose;
    for (std::size_t n = 0; n < kept.rotations.size() && n < m_drag->startPose.rotations.size(); ++n)
        if (rig3d::dot(kept.rotations[n], m_drag->startPose.rotations[n]) < 0) {
            const rig3d::Quat q = kept.rotations[n];
            kept.rotations[n] = {-q.w, -q.x, -q.y, -q.z};
        }
    for (std::size_t i = 0; i < kept.placements.size() && i < m_drag->startPose.placements.size(); ++i)
        if (rig3d::Quat &q = kept.placements[i].rotation; rig3d::dot(q, m_drag->startPose.placements[i].rotation) < 0)
            q = {-q.w, -q.x, -q.y, -q.z};
    doc::CelPose p;
    p.deform = kept.toNumbers();
    m_document->previewCelPose(c->id(), m_document->currentFrame(), p, {doc::Channel::Deform});
}

// A ring's turn goes on as far as the pointer goes round, past a whole turn too.
void ModelGizmo::follow(Drag &drag, const QPointF &viewPos)
{
    drag.lastView = viewPos;
    if (drag.kind != Drag::Kind::TurnAxis)
        return;
    const double angle = std::atan2(viewPos.y() - drag.center.y(), viewPos.x() - drag.center.x());
    drag.turned += rig3d::wrapAngle(angle - drag.angle);
    drag.angle = angle;
}

void ModelGizmo::move(const QPointF &docPos, Qt::KeyboardModifiers)
{
    if (!m_drag)
        return;
    const QPointF view = m_view ? m_view->documentToView().map(docPos) : docPos;
    m_drag->nowPage = onPage(docPos);
    // On nothing, a pen or a mouse that shakes a little still clicks: the camera waits for a real drag.
    const bool camera = m_drag->kind == Drag::Kind::Orbit || m_drag->kind == Drag::Kind::Pan
                        || m_drag->kind == Drag::Kind::Dolly;
    const double slack = camera ? QApplication::startDragDistance() : 0.5;
    m_drag->moved = m_drag->moved || QLineF(view, m_drag->startView).length() > slack;
    if (camera && !m_drag->moved)
        return;
    if (m_drag->kind == Drag::Kind::Twist) {
        // CSP's twist: a step one way or the other for each move of the pointer, by the sign of how far it went right
        // and down together.
        const QPointF step = view - m_drag->lastView;
        const double sum = step.x() + step.y();
        m_drag->lastView = view;
        if (sum == 0)
            return;
        if (const doc::Cel *c = cel()) {
            const rig3d::Model &model = *c->model().model();
            rig3d::twistNode(model, rig3d::Rig::make(model, c->model().joints), m_drag->pose, m_drag->node,
                             sum > 0 ? kTwistStep : -kTwistStep);
            publish(m_drag->pose);
        }
        return;
    }
    follow(*m_drag, view);
    m_throttle.request([this] {
        if (m_drag)
            apply(*m_drag);
    });
}

void ModelGizmo::release(const QPointF &docPos)
{
    if (!m_drag)
        return;
    m_throttle.cancel();
    if (m_drag->kind != Drag::Kind::Twist) {
        m_drag->nowPage = onPage(docPos);
        if (m_view)
            follow(*m_drag, m_view->documentToView().map(docPos));
        if (m_drag->moved)
            apply(*m_drag);
    }
    Drag drag = std::move(*m_drag);
    m_drag.reset();
    if (!drag.moved
        && (drag.kind == Drag::Kind::Orbit || drag.kind == Drag::Kind::Pan || drag.kind == Drag::Kind::Dolly)) {
        m_chosen = -1; // a click on nothing
        m_part = -1;
    }
    const bool onJoint = drag.kind == Drag::Kind::Aim || drag.kind == Drag::Kind::Translate || drag.kind == Drag::Kind::Ik
                         || drag.kind == Drag::Kind::Twist;
    if (!drag.moved && onJoint) { // a click: the first of a double click, maybe
        m_lastClick.start();
        m_lastClickJoint = drag.node;
    }
    if (const doc::Cel *c = cel()) {
        if (drag.moved || drag.kind == Drag::Kind::Twist)
            m_document->finishCelPose(c->id(), drag.before);
        else
            m_document->cancelCelPose(c->id(), drag.before); // a click: no key of it
    }
}

void ModelGizmo::cancel()
{
    if (!m_drag)
        return;
    m_throttle.cancel();
    const Drag drag = std::move(*m_drag);
    m_drag.reset();
    if (const doc::Cel *c = cel())
        m_document->cancelCelPose(c->id(), drag.before);
}

bool ModelGizmo::hover(const QPointF &docPos, const ViewTransform &view)
{
    int joint = -1, axis = -1, part = -1;
    Handle handle = Handle::None;
    if (editable()) {
        const QPointF at = view.documentToView().map(docPos);
        if (m_rig) {
            joint = jointAt(docPos, view);
        } else {
            if (const std::optional<Shape> s = shape(currentPose(), view))
                handle = handleAt(*s, at, axis);
            if (handle == Handle::None)
                part = partAt(docPos, view);
            if (handle == Handle::None && part < 0)
                joint = boneAt(docPos);
        }
    }
    if (joint == m_hovered && handle == m_hoveredHandle && axis == m_hoveredAxis && part == m_hoveredPart)
        return false;
    m_hovered = joint;
    m_hoveredHandle = handle;
    m_hoveredAxis = axis;
    m_hoveredPart = part;
    return true;
}

void ModelGizmo::paint(QPainter &painter, const ViewTransform &view) const
{
    const doc::Cel *c = cel();
    if (!c || !shown())
        return;
    const rig3d::Model &model = *c->model().model();
    const rig3d::Pose pose = currentPose();
    const auto points = jointPoints(pose);
    painter.save();
    painter.setWorldTransform(QTransform());
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor accent = m_rig ? QColor(64, 196, 120) : QColor(255, 150, 60);
    const QColor ink = editable() ? accent : accent.darker(160);
    const int chosen = chosenJoint();
    // Out of rig mode: the parts of the surface under the pointer and chosen (not while dragged).
    if (!m_rig && !(m_drag && m_drag->moved)) {
        QColor fill = ink;
        if (chosen >= 0) {
            fill.setAlpha(90);
            paintPart(painter, view, chosen, fill);
        }
        if (m_hovered >= 0 && m_hovered != chosen) {
            fill.setAlpha(60);
            paintPart(painter, view, m_hovered, fill);
        }
    }
    // The bones, in rig mode: from each joint to its parent's.
    for (std::size_t n = 0; n < points.size(); ++n) {
        const int parent = model.nodes[n].parent;
        if (!m_rig || !points[n] || parent < 0 || !points[std::size_t(parent)])
            continue;
        const QPointF a = view.documentToView().map(*points[std::size_t(parent)]), b = view.documentToView().map(*points[n]);
        painter.setPen(QPen(Qt::white, 3.0));
        painter.drawLine(a, b);
        painter.setPen(QPen(ink, 1.5));
        painter.drawLine(a, b);
    }
    // The chosen joint's limit frame, in rig mode.
    if (m_rig && chosen >= 0 && points[std::size_t(chosen)]) {
        const std::vector<rig3d::Mat4> g = rig3d::globalMatrices(model, pose);
        const rig3d::Projection p = projection(pose);
        const rig3d::Quat frame = rig3d::limitFrame(model, chosen);
        rig3d::Vec3 center;
        double radius = 1;
        rig3d::restBounds(model, center, radius);
        const rig3d::Vec3 origin = g[std::size_t(chosen)].translationPart();
        const QTransform toDoc = toDocument();
        for (int axis = 0; axis < 3; ++axis) {
            const rig3d::Vec3 local = frame.rotate({axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0});
            const rig3d::Vec3 tip = origin + rig3d::normalized(g[std::size_t(chosen)].vector(local)) * (radius * 0.12);
            painter.setPen(QPen(kAxisColors[axis], 2.0));
            const QTransform toView = toDoc * view.documentToView();
            painter.drawLine(toView.map(toQ(p.toPage(origin))), toView.map(toQ(p.toPage(tip))));
        }
    }
    for (std::size_t n = 0; n < points.size(); ++n) {
        if (!m_rig || !points[n])
            continue;
        const bool hot = int(n) == m_hovered || int(n) == chosen;
        const bool anchored = n < c->model().joints.size() && c->model().joints[n].anchor;
        painter.setPen(QPen(ink, 1.6));
        painter.setBrush(hot ? ink : QColor(Qt::white));
        const QPointF at = view.documentToView().map(*points[n]);
        if (anchored)
            painter.drawRect(QRectF(at - QPointF(4, 4), QSizeF(8, 8)));
        else
            painter.drawEllipse(at, hot ? 5.0 : 4.0, hot ? 5.0 : 4.0);
    }
    if (chosen >= 0 && points[std::size_t(chosen)]) {
        const QPointF at = view.documentToView().map(*points[std::size_t(chosen)]) + QPointF(8, -8);
        painter.setPen(QPen(Qt::black));
        painter.drawText(at + QPointF(1, 1), QString::fromStdString(model.nodes[std::size_t(chosen)].name));
        painter.setPen(QPen(Qt::white));
        painter.drawText(at, QString::fromStdString(model.nodes[std::size_t(chosen)].name));
    }
    if (!m_rig) {
        // The diamond of each model, with its file's name when there are several.
        const std::vector<QPointF> places = partPoints(pose, view);
        for (std::size_t i = 0; i < places.size(); ++i) {
            const bool hot = int(i) == m_hoveredPart || int(i) == chosenPart();
            const double r = hot ? 6.5 : 5.5;
            const QPointF at = places[i];
            const QPointF diamond[4] = {at + QPointF(0, -r), at + QPointF(r, 0), at + QPointF(0, r), at + QPointF(-r, 0)};
            painter.setPen(QPen(ink, 1.6));
            painter.setBrush(hot ? ink : QColor(Qt::white));
            painter.drawPolygon(diamond, 4);
            if (hot && c->model().sources().size() > 1 && i < c->model().sources().size()) {
                const QString name = QString::fromStdString(c->model().sources()[i]->fileName);
                painter.setPen(QPen(Qt::black));
                painter.drawText(at + QPointF(10, 5), name);
                painter.setPen(QPen(Qt::white));
                painter.drawText(at + QPointF(9, 4), name);
            }
        }
    }
    if (const std::optional<Shape> s = gizmoShown() ? shape(pose, view) : std::nullopt) {
        auto color = [this](Handle handle, int axis) {
            const bool hot = m_hoveredHandle == handle && m_hoveredAxis == axis;
            return hot ? QColor(255, 220, 40) : kAxisColors[axis];
        };
        painter.setBrush(Qt::NoBrush);
        for (int axis = 0; axis < 3; ++axis) {
            const auto &ring = s->rings[std::size_t(axis)];
            for (std::size_t i = 0; i + 1 < ring.size(); ++i) {
                QColor shade = color(Handle::Ring, axis);
                if (s->behind[std::size_t(axis)][i])
                    shade.setAlpha(80); // its far side
                painter.setPen(QPen(shade, 2.0));
                painter.drawLine(ring[i], ring[i + 1]);
            }
        }
        for (int axis = 0; axis < 3; ++axis)
            if (const auto &tip = s->tips[std::size_t(axis)]) {
                const QLineF whole(s->center, *tip);
                painter.setPen(QPen(color(Handle::Arrow, axis), 2.5));
                painter.drawLine(whole.pointAt(kArrowFrom / whole.length()), *tip);
                const QPointF along = (*tip - s->center) / whole.length(), across(-along.y(), along.x());
                const QPointF head[3] = {*tip + along * 7, *tip + across * 5 - along * 3, *tip - across * 5 - along * 3};
                painter.setBrush(color(Handle::Arrow, axis));
                painter.setPen(Qt::NoPen);
                painter.drawPolygon(head, 3);
            }
        if (s->scale) {
            painter.setPen(QPen(Qt::black, 1.2));
            painter.setBrush(m_hoveredHandle == Handle::Scale ? QColor(255, 220, 40) : QColor(Qt::white));
            painter.drawRect(QRectF(*s->scale - QPointF(5, 5), QSizeF(10, 10)));
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 160));
        painter.drawRoundedRect(s->tag, 4, 4);
        painter.setPen(m_hoveredHandle == Handle::Space ? QColor(255, 220, 40) : QColor(Qt::white));
        painter.drawText(s->tag, Qt::AlignCenter, m_world ? QObject::tr("World") : QObject::tr("Local"));
    }
    painter.restore();
}

} // namespace mothion::canvas
