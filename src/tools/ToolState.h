#pragma once

#include "core/PressureCurve.h"
#include "core/document/Ids.h"
#include "tools/BrushDefinition.h"

#include <QColor>
#include <QObject>
#include <QString>

#include <array>
#include <functional>

namespace mothion::tools {

// The tools in the tool palette. Not to be confused with mothion::InputTool,
// which is the *physical* end of the pen (tip / eraser / mouse).
// The brush categories (Pencil, Pen, Brush, Watercolor, Airbrush, Decoration) are tools of their own, as in Clip Studio:
// each has its sub tools, its size and opacity, and its brush. New ids go at the end (settings are indexed by id).
enum class ToolId { Brush, Eraser, Hand, Zoom, Move, RectSelect, LassoSelect, Puppet, Eyedropper, Fill, Transform, Blend, Liquify, Shape,
                    Pencil, Pen, Watercolor, Airbrush, Decoration, VectorPoint };
inline constexpr int kToolCount = 20;
// The brush categories, in the order of the tool palette.
inline constexpr ToolId kBrushTools[] = {ToolId::Pencil, ToolId::Pen, ToolId::Brush, ToolId::Watercolor, ToolId::Airbrush,
                                         ToolId::Decoration};

// Puppet warp options (see puppet::PuppetRig).
struct PuppetSettings
{
    int density = 1;      // mesh: 0 coarse, 1 normal, 2 fine
    int expand = 3;       // px of mesh around the drawing
    bool showMesh = true; // draw the mesh over the canvas
    // Local mode: no pins to place, everything is held; a drag moves the
    // point under the pen and bends what lies within `radius` of it.
    bool local = false;
    double radius = 80.0; // document px
    // With a selection, mesh all of it, empty parts too, not just what is drawn in it (and what that closes in).
    bool wholeSelection = false;

    bool operator==(const PuppetSettings &) const = default;
};

// What the Correct line tool (ToolId::VectorPoint, as Clip Studio's Correct line > Control point) does to the control
// points of a vector layer's strokes (see canvas::VectorPointTool): moves them (a click on the line adds one, Alt+click
// takes one away), changes the line's width at them, makes them corners or smooth, cuts the line, or chooses many of
// them at once with a lasso.
struct VectorPointSettings
{
    enum class Mode { Move, Width, Corner, Cut, Lasso, LassoInside }; // LassoInside: the strokes it touches only with their points inside
    Mode mode = Mode::Move;

    bool operator==(const VectorPointSettings &) const = default;
};

// Symmetry (as FireAlpaca's): while on, what the brushes and the eraser draw is drawn again round the axes, which
// the document keeps (doc::Document::symmetryAxes(): a center and an angle on the page; see canvas::Symmetry.h):
//  - Bilateral: mirrored left and right of the axis; Vertical: above and below it; Both: the two, four copies;
//  - Rotate: `count` copies turned round the center; RotateMirror: the same, each mirrored too (a kaleidoscope);
//  - Tile: the page cut into `tiles` x `tiles` cells, what is drawn in one drawn in all; HalfDrop: the same, every
//    other column half a cell down.
struct SymmetrySettings
{
    enum class Kind { Bilateral, Vertical, Both, Rotate, RotateMirror, Tile, HalfDrop };
    bool on = false;
    Kind kind = Kind::Bilateral;
    int count = 4; // Rotate, RotateMirror: 2..kMaxCount
    int tiles = 2; // Tile, HalfDrop: 2..4 (HalfDrop: 2 or 4)
    static constexpr int kMaxCount = 12;

    bool operator==(const SymmetrySettings &) const = default;
};

// What the eraser does on a vector layer (as Clip Studio's vector eraser): Off, it erases like a brush (the eraser's
// strokes are kept with the layer); otherwise it takes away strokes, or parts of them.
struct VectorEraserSettings
{
    enum class Mode { Off, Part, ToIntersection, WholeLine };
    Mode mode = Mode::Off;

    bool operator==(const VectorEraserSettings &) const = default;
};

// What the rectangle and lasso selections take on a vector layer: Area, the area drawn, the lines cut along its outline;
// Enclosed, the whole of every line wholly inside it; Touched, the whole of every line it takes in or crosses.
struct VectorSelectSettings
{
    enum class Mode { Area, Enclosed, Touched };
    Mode mode = Mode::Area;

    bool operator==(const VectorSelectSettings &) const = default;
};

// Paint bucket options.
struct FillSettings
{
    // Bucket: the area around the click. Lasso: the inside of an outline
    // drawn freehand.
    enum class Mode { Bucket, Lasso };
    Mode mode = Mode::Bucket;
    int tolerance = 10;    // 0..255: how far a color may be from the clicked one
    int expand = 2;        // px the fill grows under the lines around it
    bool allLayers = true; // the area is found in everything shown, else in this layer

    bool operator==(const FillSettings &) const = default;
};

// Blend tool: what the brush does to the pixels under it.
struct BlendSettings
{
    enum class Mode { Smudge, Blur };
    Mode mode = Mode::Smudge;

    bool operator==(const BlendSettings &) const = default;
};

// Liquify tool: how the brush moves the pixels under it.
struct LiquifySettings
{
    enum class Mode { Push, Expand, Shrink };
    Mode mode = Mode::Push;

    bool operator==(const LiquifySettings &) const = default;
};

// Shape tool: what a drag (or a series of clicks) draws, outlined, filled, or both.
// The outline is drawn in the main color with the tool's size as its
// thickness; the fill is the main color, or the secondary one under an outline.
struct ShapeSettings
{
    // A polygon and a curve are made by clicking their points one after the other.
    enum class Kind { Line, Rectangle, RoundedRectangle, Ellipse, Polygon, Curve };
    enum class Style { Outline, Filled, OutlineAndFill };
    Kind kind = Kind::Rectangle;
    Style style = Style::Outline; // an open shape (line, curve) is always an outline
    int cornerRadius = 16;        // px, of a rounded rectangle

    static bool isOpen(Kind kind) { return kind == Kind::Line || kind == Kind::Curve; }
    static bool isMultiPoint(Kind kind) { return kind == Kind::Polygon || kind == Kind::Curve; }

    bool operator==(const ShapeSettings &) const = default;
};

// Onion skin: the current layer's drawings of the frames around the
// current one, tinted and see-through over the canvas.
struct OnionSkinSettings
{
    bool enabled = false;
    int before = 2; // frames back
    int after = 2;  // frames on
    QColor beforeColor = QColor(230, 60, 60);
    QColor afterColor = QColor(40, 130, 230);
    double opacity = 0.35; // of the nearest ones; farther ones fade

    bool operator==(const OnionSkinSettings &) const = default;
};

struct BrushSettings
{
    double size = 12.0;   // diameter in document pixels at full pressure
    double opacity = 1.0; // 0..1, applied to the whole stroke
};

// Shared "what will the pen do" state.
//
// Panels edit it, the canvas reads it; neither knows about the other.
// This is the only coupling point between the tool UI and the canvas.
class ToolState : public QObject
{
    Q_OBJECT

public:
    explicit ToolState(QObject *parent = nullptr);

    static constexpr double kMinSize = 1.0;   // brush diameter limits, document px
    static constexpr double kMaxSize = 2000.0;

    // One of the brush categories (kBrushTools).
    static bool isBrushTool(ToolId tool)
    {
        return tool == ToolId::Brush || tool == ToolId::Pencil || tool == ToolId::Pen || tool == ToolId::Watercolor
               || tool == ToolId::Airbrush || tool == ToolId::Decoration;
    }
    static bool isPaintTool(ToolId tool) { return isBrushTool(tool) || tool == ToolId::Eraser; }
    // Tools that change the pixels of a layer (the selection tools, the eyedropper, the hand and the zoom do not).
    static bool editsPixels(ToolId tool)
    {
        return tool != ToolId::Hand && tool != ToolId::Zoom && tool != ToolId::RectSelect &&
               tool != ToolId::LassoSelect && tool != ToolId::Eyedropper;
    }
    // Tools that work on every layer chosen together (those of a chosen cel or frame too), not on one alone: they are not
    // stopped by a cel or a frame being chosen instead of a layer.
    static bool worksOnChosenLayers(ToolId tool)
    {
        return tool == ToolId::Move || tool == ToolId::Transform || tool == ToolId::Puppet;
    }
    // Tools with a size of their own in the settings: the paint tools, the effect brushes and the shape tool.
    // The size controls (presets, [ ] and the slider) work on all of them.
    static bool hasSize(ToolId tool)
    {
        return isPaintTool(tool) || tool == ToolId::Blend || tool == ToolId::Liquify || tool == ToolId::Shape;
    }
    static QString displayName(ToolId tool);

    ToolId activeTool() const { return m_activeTool; }
    void setActiveTool(ToolId tool);
    // The tool active before the current one.
    ToolId previousTool() const { return m_previousTool; }
    // The brush category the pen paints with: the active one, or the one used last (while erasing with the transparent
    // color or measuring the brush outline under another tool).
    ToolId brushTool() const { return m_brushTool; }
    // Selects `tool`, or, if it is already active, goes back to the previous
    // tool (the eraser shortcut: E to erase, E again to draw on).
    void toggleTool(ToolId tool);

    BrushSettings settings(ToolId tool) const { return m_settings[index(tool)]; }
    void setSize(ToolId tool, double size);
    void setOpacity(ToolId tool, double opacity);

    // The brush a paint tool draws with (never null; round by default).
    BrushDefinitionPtr brush(ToolId tool) const { return m_brushes[index(tool)]; }
    void setBrush(ToolId tool, BrushDefinitionPtr brush);
    // Finds a brush by the name its definition has, for the strokes of vector layers that are drawn again: the
    // library of brushes lends its presets.
    using BrushResolver = std::function<BrushDefinitionPtr(const QString &name)>;
    void setBrushResolver(BrushResolver resolver) { m_resolver = std::move(resolver); }
    // The brush named `name`: one a tool holds now, else what the resolver knows, else the round brush (never null).
    BrushDefinitionPtr findBrush(const QString &name) const;

    // Two colors that keep their places, the main and the secondary, and one of them selected: the selected
    // color is the one the tools paint with and the wheel, the hex field and the eyedropper edit; the
    // other one is what a two-color brush uses besides it.
    QColor color() const { return m_secondarySelected ? m_secondaryColor : m_color; } // the selected one
    void setColor(const QColor &color);                                             // ... edited
    QColor mainColor() const { return m_color; }
    QColor secondaryColor() const { return m_secondaryColor; }
    void setSecondaryColor(const QColor &color);
    QColor inactiveColor() const { return m_secondarySelected ? m_color : m_secondaryColor; }
    bool secondarySelected() const { return m_secondarySelected; }
    void selectSecondary(bool secondary); // also leaves the transparent color
    void switchColor() { selectSecondary(!m_secondarySelected); } // X

    // The transparent "color", under the other two: while it is selected the
    // brush erases, with its own tip, size and opacity. It cannot be edited;
    // choosing any color (wheel, hex, eyedropper, swap) selects that one again.
    bool transparentSelected() const { return m_transparentSelected; }
    void setTransparentSelected(bool on);

    const PressureCurve &pressureCurve() const { return m_pressureCurve; }
    void setPressureCurve(const PressureCurve &curve);

    // 0 = raw input, towards 1 = heavier smoothing (more lag).
    double smoothing() const { return m_smoothing; }
    void setSmoothing(double amount);

    // The current cel has keyframes of motion (doc::CelMotion): the Transform and Move tools then do not move its pixels,
    // they move the cel as a whole, as a piece (the key on the frame, or a pose that goes with the frame). Without keys
    // they work on the pixels, as ever. Not a setting of the person's: the canvas keeps it up to date.
    bool keyframeMode() const { return m_keyframeMode; }
    void setKeyframeMode(bool on);
    // Trajectory mode: the path of the trajectory of the current cel (its own, or the one it follows) is shown on the canvas, and
    // its keys are dragged along it. It excludes drawing: the pen does not paint (brush, eraser, fill, shape...) while it is
    // on and a path is shown. A choice of the person's, for the session.
    bool trajectoryMode() const { return m_trajectoryMode; }
    void setTrajectoryMode(bool on);
    // Rig mode: the bones of a Bones deformation cel are shown at rest on the canvas, to be made and placed; off, they are
    // posed on each frame and animated (see canvas::BoneGizmo). A choice of the person's, for the session.
    bool rigMode() const { return m_rigMode; }
    void setRigMode(bool on);
    // The tool and the mode say that the cel is the one moved (not its pixels).
    bool movesTheCel() const { return m_keyframeMode && (m_activeTool == ToolId::Transform || m_activeTool == ToolId::Move); }

    // Off: the pen's tilt is ignored (dynamics and pen direction), for pens
    // that report it badly or brushes that react to it too much.
    bool usesTilt() const { return m_useTilt; }
    void setUseTilt(bool use);

    // On: a brush's start correction is applied when the pen lifts, over its
    // first points (the stroke is drawn again), as Clip Studio does; off:
    // the start tapers live, by distance (BrushStyle::startTaper).
    bool correctsStartAfterStroke() const { return m_correctStartAfterStroke; }
    void setCorrectStartAfterStroke(bool on);

    // Sharp angles: where the stroke turns sharply it keeps a pointed corner
    // (the stabilizer and the correction after the stroke do not round it,
    // and the outer side gets a mitered point).
    bool sharpCorners() const { return m_sharpCorners; }
    void setSharpCorners(bool on);

    static constexpr double kMinPuppetRadius = 5.0;
    static constexpr double kMaxPuppetRadius = 1000.0;
    PuppetSettings puppetSettings() const { return m_puppet; }
    void setPuppetSettings(const PuppetSettings &settings);

    FillSettings fillSettings() const { return m_fill; }
    void setFillSettings(const FillSettings &settings);

    BlendSettings blendSettings() const { return m_blend; }
    void setBlendSettings(const BlendSettings &settings);
    LiquifySettings liquifySettings() const { return m_liquify; }
    void setLiquifySettings(const LiquifySettings &settings);

    // Snapping the pen to the axes of a perspective layer: while on, a stroke follows one of the
    // three axes of the layer snapped to (see canvas::PerspectiveSnap). There is none, or exactly one
    // (kNoId: none); the Layers panel's "Snap to" sets it.
    bool perspectiveSnap() const { return m_perspectiveSnap; }
    void setPerspectiveSnap(bool on);
    doc::LayerId perspectiveSnapLayer() const { return m_snapLayer; }
    void setPerspectiveSnapLayer(doc::LayerId layer);

    VectorEraserSettings vectorEraser() const { return m_vectorEraser; }
    void setVectorEraser(const VectorEraserSettings &settings);
    VectorSelectSettings vectorSelect() const { return m_vectorSelect; }
    void setVectorSelect(const VectorSelectSettings &settings);
    SymmetrySettings symmetry() const { return m_symmetry; }
    void setSymmetry(const SymmetrySettings &settings);
    VectorPointSettings vectorPoints() const { return m_vectorPoints; }
    void setVectorPoints(const VectorPointSettings &settings);

    ShapeSettings shapeSettings() const { return m_shape; }
    void setShapeSettings(const ShapeSettings &settings);

    static constexpr int kMaxOnionFrames = 10;
    OnionSkinSettings onionSkin() const { return m_onion; }
    void setOnionSkin(const OnionSkinSettings &settings);

signals:
    void activeToolChanged(mothion::tools::ToolId tool);
    void toolSettingsChanged(mothion::tools::ToolId tool);
    void colorChanged(const QColor &color);          // the selected color changed, or another got selected
    void secondaryColorChanged(const QColor &color); // the color in the secondary place changed
    void selectedColorChanged(bool secondary);       // which of the two is selected
    void transparentSelectedChanged(bool on);
    void pressureCurveChanged();
    void smoothingChanged(double amount);
    void useTiltChanged(bool use);
    void keyframeModeChanged(bool on);
    void trajectoryModeChanged(bool on);
    void rigModeChanged(bool on);
    void correctStartAfterStrokeChanged(bool on);
    void sharpCornersChanged(bool on);
    void puppetSettingsChanged();
    void fillSettingsChanged();
    void perspectiveSnapChanged();
    void blendSettingsChanged();
    void liquifySettingsChanged();
    void shapeSettingsChanged();
    void vectorEraserChanged();
    void vectorSelectChanged();
    void vectorPointsChanged();
    void symmetryChanged();
    void onionSkinChanged();

private:
    static std::size_t index(ToolId tool) { return static_cast<std::size_t>(tool); }

    ToolId m_activeTool = ToolId::Brush;
    ToolId m_previousTool = ToolId::Brush;
    ToolId m_brushTool = ToolId::Brush;
    std::array<BrushSettings, kToolCount> m_settings;
    std::array<BrushDefinitionPtr, kToolCount> m_brushes;
    BrushResolver m_resolver;
    QColor m_color = QColor(0x20, 0x20, 0x24);
    QColor m_secondaryColor = Qt::white;
    bool m_secondarySelected = false;
    bool m_transparentSelected = false;
    PressureCurve m_pressureCurve;
    double m_smoothing = 0.3;
    bool m_useTilt = true;
    bool m_keyframeMode = false;
    bool m_trajectoryMode = false;
    bool m_rigMode = false;
    bool m_correctStartAfterStroke = false;
    bool m_sharpCorners = false;
    PuppetSettings m_puppet;
    FillSettings m_fill;
    bool m_perspectiveSnap = false;
    doc::LayerId m_snapLayer = doc::kNoId;
    BlendSettings m_blend;
    LiquifySettings m_liquify;
    ShapeSettings m_shape;
    VectorEraserSettings m_vectorEraser;
    VectorSelectSettings m_vectorSelect;
    VectorPointSettings m_vectorPoints;
    SymmetrySettings m_symmetry;
    OnionSkinSettings m_onion;
};

} // namespace mothion::tools
