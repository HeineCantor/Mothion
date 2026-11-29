#pragma once

#include "canvas/DragThrottle.h"
#include "core/document/Document.h"
#include "core/rig3d/Ik.h"

#include <QElapsedTimer>
#include <QPointF>
#include <QRectF>
#include <QTransform>

#include <array>
#include <functional>
#include <optional>
#include <vector>

class QPainter;

namespace mothion::document {
class DocumentController;
}

namespace mothion::canvas {

class ViewTransform;

// The bones of a 3D layer on the canvas (see doc::LayerKind::Model), while it is the current layer, whatever the
// tool: each joint a dot where the camera of the frame's pose sees it, a line to its parent's. They are posed by
// dragging, and what a drag changes goes into the cel's Deform key on the frame by the rules of its keys (CelMotion), the
// first key coming from the first drag; one undo step:
//  - a joint dragged: inverse kinematics, the chain from it up to the root (or an anchor) solved by CCD within the
//    bones' limits (rig3d::solveIk); a root's joint: the model moves;
//  - Shift+drag on a joint: its parent turns to point it at the pointer (in the plane across the view through the joint),
//    and the bones above that follow (rig3d::JointSettings::follow) take a share of the turn;
//  - Ctrl+drag on a joint: its bone twists round itself, a degree each step of the pointer (one way or the other as it
//    goes right/down or left/up);
//  - a drag on nothing (with a tool that does not move cels: not Transform or Move): the camera turns round the model;
//    Alt+drag: it moves across the view; Ctrl+drag: it comes nearer or goes away.
// A click chooses a joint; a double click on one asks for its settings (setEditJoint()). In rig mode the chosen joint
// shows its limit frame: the bone's own axis (red) and the two its bends go toward (green, blue).
//
// Each model of the cel also has a diamond below its origin: dragged, the model moves across the view; clicked, it is
// chosen. Out of rig mode what is chosen, a joint or a model, has a 3D gizmo:
//  - an arrow for each axis: the joint moves along it by IK of its limb (rig3d::limbChain(); a root's joint, a pelvis
//    and a model simply move);
//  - a ring round each axis: the bone (within its limits), or the model, turns round it;
//  - for a model, a square: it scales as the pointer goes away from the gizmo's middle or comes toward it.
// The axes are the bone's own (those of its limit frame) or the model's, or the world's: the "Local"/"World" tag by the
// gizmo says which and a click on it changes. A click on nothing lets go of what is chosen.
class ModelGizmo
{
public:
    enum class Handle { None, Arrow, Ring, Scale, Space };

    explicit ModelGizmo(document::DocumentController *document);
    void setRepaint(std::function<void()> repaint)
    {
        m_repaint = repaint;
        m_throttle.setDrawnLater(std::move(repaint));
    }
    // What a double click on a joint does: (cel, node).
    void setEditJoint(std::function<void(doc::CelId, int)> edit) { m_editJoint = std::move(edit); }
    void setRigMode(bool on) { m_rig = on; }
    // Whether a drag on nothing turns the camera (false while a tool that moves cels is at work).
    void setOrbitOnEmpty(bool on) { m_orbitOnEmpty = on; }

    bool shown() const;
    bool editable() const;
    bool isDragging() const { return m_drag.has_value(); }

    // The joint (a node of the model) under `docPos`, within kGrab on screen; -1 for none.
    int jointAt(const QPointF &docPos, const ViewTransform &view) const;
    // The model (its place among the cel's) whose diamond is under `docPos`; -1 for none.
    int partAt(const QPointF &docPos, const ViewTransform &view) const;
    bool press(const QPointF &docPos, const ViewTransform &view, Qt::KeyboardModifiers modifiers = {});
    void move(const QPointF &docPos, Qt::KeyboardModifiers modifiers = {});
    void release(const QPointF &docPos);
    void cancel();
    bool hover(const QPointF &docPos, const ViewTransform &view);

    int chosenJoint() const;
    void setChosenJoint(int node) { m_chosen = node; }
    int chosenPart() const;
    bool worldAxes() const { return m_world; }
    // Whether the gizmo of what is chosen is drawn now (not while a joint, a model or the camera is dragged).
    bool gizmoShown() const;
    // Where a part's diamond is, and a handle of the gizmo (an arrow's tip, a point of a ring, the square, the tag), in
    // the document as shown; for tests.
    std::optional<QPointF> partPoint(int part, const ViewTransform &view) const;
    std::optional<QPointF> handlePoint(Handle handle, int axis, const ViewTransform &view) const;
    // Where a joint is on the page as shown; for tests.
    std::optional<QPointF> jointPoint(int node) const;

    void paint(QPainter &painter, const ViewTransform &view) const;

    static constexpr double kGrab = 8.0;

private:
    // The cel of the current 3D layer; nullptr when the current layer is none.
    const doc::Cel *cel() const;
    // The cel that layer is in, and the layer as the frame has it; nullptr on a frame that does not show it.
    const doc::Cel *host(const doc::Layer **layer = nullptr) const;
    // The page as the model is drawn on it to the document as shown: the cel's own pose and what it follows.
    QTransform toDocument() const;
    // The pose on the current frame (or the one the drag is making).
    rig3d::Pose currentPose() const;
    rig3d::Projection projection(const rig3d::Pose &pose) const;
    QPointF onPage(const QPointF &docPos) const;
    // The joints in the document as shown, by node (those that are no joint: nothing).
    std::vector<std::optional<QPointF>> jointPoints(const rig3d::Pose &pose) const;

    // The gizmo of what is chosen, as it shows (positions in view pixels).
    struct Shape
    {
        rig3d::Vec3 pivot;
        std::array<rig3d::Vec3, 3> axes;
        double length = 0; // of an arrow, in the model's space
        QPointF center;
        std::array<std::optional<QPointF>, 3> tips; // none for an axis that points at the eye
        std::array<std::vector<QPointF>, 3> rings;
        std::array<std::vector<bool>, 3> behind;    // which points of a ring are on its far side
        std::optional<QPointF> scale;               // a model's
        QRectF tag;
    };
    std::optional<Shape> shape(const rig3d::Pose &pose, const ViewTransform &view) const;
    Handle handleAt(const Shape &shape, const QPointF &viewPos, int &axis) const;
    std::vector<QPointF> partPoints(const rig3d::Pose &pose, const ViewTransform &view) const; // (view pixels)

    struct Drag
    {
        enum class Kind { Aim, Translate, Ik, Twist, Orbit, Pan, Dolly, Place, MoveAxis, TurnAxis, Scale } kind = Kind::Aim;
        int node = -1;
        int part = -1;                // the model dragged, when it is no joint
        rig3d::Vec3 pivot, axis;      // a handle of the gizmo: where the gizmo was and its axis
        QPointF center, along;        // its middle and its arrow, in view pixels
        double length = 0;            // the arrow's, in the model's space
        double turned = 0, angle = 0; // a ring's: how far round so far (radians) and the pointer's last angle
        double sign = 1;              // which way round the screen turns the model
        QPointF startPage, nowPage;   // on the page as the model is drawn
        QPointF lastView;             // the pointer, in view pixels (the twist's steps)
        QPointF startView;
        bool moved = false;
        doc::CelMotion before;        // the motion when the drag began
        rig3d::Pose startPose;
        rig3d::Pose pose;             // as the drag makes it
        double twistSteps = 0;
    };
    void apply(Drag &drag);
    void publish(const rig3d::Pose &pose);
    void follow(Drag &drag, const QPointF &viewPos);

    document::DocumentController *m_document;
    bool m_world = false;
    int m_part = -1;
    Handle m_hoveredHandle = Handle::None;
    int m_hoveredAxis = -1;
    int m_hoveredPart = -1;
    bool m_rig = false;
    bool m_orbitOnEmpty = true;
    int m_chosen = -1;
    int m_hovered = -1;
    doc::CelId m_chosenCel = doc::kNoId;
    std::optional<Drag> m_drag;
    DragThrottle m_throttle;
    std::function<void()> m_repaint;
    std::function<void(doc::CelId, int)> m_editJoint;
    QElapsedTimer m_lastClick;
    int m_lastClickJoint = -1;
    const ViewTransform *m_view = nullptr; // the view of the last press (the twist's steps are in its pixels)
};

} // namespace mothion::canvas
