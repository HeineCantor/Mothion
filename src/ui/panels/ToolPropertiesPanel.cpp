#include "ui/panels/ToolPropertiesPanel.h"

#include "canvas/Resample.h"
#include "document/DocumentController.h"
#include "tools/Preferences.h"
#include "ui/AdvancedToolSettings.h"
#include "ui/IconFactory.h"
#include "ui/panels/PressureCurveEditor.h"
#include "ui/panels/SliderField.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QAbstractButton>
#include <QIcon>
#include <QPixmap>
#include <QPainter>
#include <QButtonGroup>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace mothion::ui {

using tools::ToolId;
using tools::ToolState;

namespace {

// What each mode of a selection takes on a vector layer: the dashed outline over a line cut at it, a line inside it
// taken whole, a line crossing it taken whole.
QIcon vectorSelectIcon(int mode, const QColor &color)
{
    QPixmap pixmap(48, 48);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    QColor faded = color;
    faded.setAlphaF(0.3f);
    const QPen solid(color, 4.0, Qt::SolidLine, Qt::RoundCap), ghost(faded, 4.0, Qt::SolidLine, Qt::RoundCap);
    p.setPen(QPen(color, 2.0, Qt::DashLine));
    p.drawRect(QRectF(10, 10, 28, 28));
    switch (mode) {
    case 0: // the part of a line inside the outline
        p.setPen(ghost);
        p.drawLine(QPointF(3, 24), QPointF(45, 24));
        p.setPen(solid);
        p.drawLine(QPointF(12, 24), QPointF(36, 24));
        break;
    case 1: // a line inside it taken, one that crosses it not
        p.setPen(solid);
        p.drawLine(QPointF(16, 19), QPointF(32, 19));
        p.setPen(ghost);
        p.drawLine(QPointF(3, 30), QPointF(45, 30));
        break;
    default: // the whole of a line that crosses it
        p.setPen(solid);
        p.drawLine(QPointF(3, 24), QPointF(45, 24));
        break;
    }
    p.end();
    return QIcon(pixmap);
}

// What each mode of the vector eraser does, in a few strokes: the pixels of a brush, a gap in a line, a line cut up to
// the crossing, a line gone whole.
QIcon vectorEraserIcon(int mode, const QColor &color)
{
    QPixmap pixmap(48, 48); // twice the size shown: sharp on a dense screen
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    QPen solid(color, 4.0, Qt::SolidLine, Qt::RoundCap);
    QColor faded = color;
    faded.setAlphaF(0.3f);
    QPen ghost(faded, 4.0, Qt::DashLine, Qt::FlatCap);
    switch (mode) {
    case 0: // pixels: four squares, one of them cleared
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRect(QRectF(8, 8, 15, 15));
        p.drawRect(QRectF(25, 8, 15, 15));
        p.drawRect(QRectF(8, 25, 15, 15));
        p.setBrush(faded);
        p.drawRect(QRectF(25, 25, 15, 15));
        break;
    case 1: // a line with a gap, and the eraser's circle over it
        p.setPen(solid);
        p.drawLine(QPointF(6, 30), QPointF(16, 30));
        p.drawLine(QPointF(32, 30), QPointF(42, 30));
        p.setPen(QPen(color, 2.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(24, 30), 10, 10);
        break;
    case 2: // a cross, its left arm gone up to the crossing
        p.setPen(ghost);
        p.drawLine(QPointF(6, 24), QPointF(22, 24));
        p.setPen(solid);
        p.drawLine(QPointF(26, 24), QPointF(42, 24));
        p.drawLine(QPointF(24, 6), QPointF(24, 42));
        break;
    default: // a line crossed out
        p.setPen(ghost);
        p.drawLine(QPointF(6, 24), QPointF(42, 24));
        p.setPen(QPen(color, 3.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(14, 12), QPointF(34, 36));
        p.drawLine(QPointF(34, 12), QPointF(14, 36));
        break;
    }
    p.end();
    pixmap.setDevicePixelRatio(2.0);
    return QIcon(pixmap);
}

} // namespace

ToolPropertiesPanel::ToolPropertiesPanel(ToolState *state, QWidget *parent)
    : QWidget(parent)
    , m_state(state)
    , m_toolName(new QLabel(this))
    , m_brushControls(new QWidget(this))
    , m_size(new SliderField(tr("Size"), int(ToolState::kMinSize), int(ToolState::kMaxSize), QStringLiteral(" px"),
                             m_brushControls))
    , m_opacity(new SliderField(tr("Opacity"), 0, 100, QStringLiteral(" %"), m_brushControls))
    , m_smoothing(new SliderField(tr("Stabilizer"), 0, 95, QStringLiteral(" %"), m_brushControls))
    , m_useTilt(new QCheckBox(tr("Use pen tilt"), m_brushControls))
    , m_curveEditor(new PressureCurveEditor(m_brushControls))
    , m_puppetControls(new QWidget(this))
    , m_meshDensity(new QComboBox(m_puppetControls))
    , m_meshExpand(new QSpinBox(m_puppetControls))
    , m_showMesh(new QCheckBox(tr("Show mesh"), m_puppetControls))
    , m_meshSelection(new QCheckBox(tr("Mesh whole selection"), m_puppetControls))
    , m_puppetMode(new QComboBox(m_puppetControls))
    , m_puppetRadius(new SliderField(tr("Radius"), int(ToolState::kMinPuppetRadius),
                                     int(ToolState::kMaxPuppetRadius), QStringLiteral(" px"), m_puppetControls))
    , m_puppetHelp(new QLabel(m_puppetControls))
    , m_fillControls(new QWidget(this))
    , m_fillOpacity(new SliderField(tr("Opacity"), 0, 100, QStringLiteral(" %"), m_fillControls))
    , m_tolerance(new SliderField(tr("Tolerance"), 0, 100, QStringLiteral(" %"), m_fillControls))
    , m_fillExpand(new QSpinBox(m_fillControls))
    , m_fillSource(new QComboBox(m_fillControls))
    , m_effectControls(new QWidget(this))
    , m_effectSize(new SliderField(tr("Size"), int(ToolState::kMinSize), int(ToolState::kMaxSize),
                                   QStringLiteral(" px"), m_effectControls))
    , m_effectStrength(new SliderField(tr("Strength"), 1, 100, QStringLiteral(" %"), m_effectControls))
    , m_shapeControls(new QWidget(this))
    , m_shapeThickness(new SliderField(tr("Thickness"), int(ToolState::kMinSize), 500, QStringLiteral(" px"),
                                       m_shapeControls))
    , m_shapeOpacity(new SliderField(tr("Opacity"), 0, 100, QStringLiteral(" %"), m_shapeControls))
    , m_shapeStyle(new QComboBox(m_shapeControls))
    , m_shapeRadius(new SliderField(tr("Corner radius"), 0, 200, QStringLiteral(" px"), m_shapeControls))
    , m_footer(new QWidget(this))
    , m_transformHelp(new QLabel(tr("Drag a corner to scale (Shift keeps the proportions), a side to stretch,\n"
                                    "inside the box to move, outside it to rotate (Shift: 15° steps).\n"
                                    "Enter applies, Esc cancels."),
                                 this))
{
    m_toolName->setObjectName(QStringLiteral("PanelTitle"));
    auto *resetCurve = new QPushButton(tr("Linear curve"), m_brushControls);

    auto *brush = new QVBoxLayout(m_brushControls);
    brush->setContentsMargins(0, 0, 0, 0);
    brush->setSpacing(4);
    brush->addWidget(m_size);
    brush->addWidget(m_opacity);
    brush->addWidget(m_smoothing);
    // On a vector layer the eraser can take away strokes (as Clip Studio's vector eraser) instead of erasing like a
    // brush: four buttons side by side, one of them down.
    // Symmetry, for every brush and the eraser (the same for all; also on the bar above the canvas).
    m_symmetryControls = new QWidget(m_brushControls);
    m_symmetryOn = new QCheckBox(tr("Symmetry"), m_symmetryControls);
    m_symmetryOn->setObjectName(QStringLiteral("symmetryOn"));
    m_symmetryKind = new QComboBox(m_symmetryControls);
    m_symmetryKind->setObjectName(QStringLiteral("symmetryKind"));
    m_symmetryKind->addItem(tr("Bilateral"));
    m_symmetryKind->addItem(tr("Vertical"));
    m_symmetryKind->addItem(tr("Bilateral and vertical"));
    m_symmetryKind->addItem(tr("Rotate"));
    m_symmetryKind->addItem(tr("Rotate (mirror)"));
    m_symmetryKind->addItem(tr("Tile"));
    m_symmetryKind->addItem(tr("Half drop"));
    m_symmetryKind->setToolTip(tr("Drag the center or the knob of the axes on the canvas, or Ctrl+drag with a brush to "
                                  "bring the center there; double-click the center to put it back in the middle."));
    m_symmetryCount = new QSpinBox(m_symmetryControls);
    m_symmetryCount->setObjectName(QStringLiteral("symmetryCount"));
    m_symmetryCount->setRange(2, tools::SymmetrySettings::kMaxCount);
    m_symmetryCount->setToolTip(tr("How many times round the center"));
    m_symmetryTiles = new QComboBox(m_symmetryControls);
    m_symmetryTiles->setObjectName(QStringLiteral("symmetryTiles"));
    for (int n = 2; n <= 4; ++n)
        m_symmetryTiles->addItem(QStringLiteral("%1 × %1").arg(n), n);
    auto *symmetryRow = new QHBoxLayout(m_symmetryControls);
    symmetryRow->setContentsMargins(0, 0, 0, 0);
    symmetryRow->setSpacing(4);
    symmetryRow->addWidget(m_symmetryOn);
    symmetryRow->addWidget(m_symmetryKind, 1);
    symmetryRow->addWidget(m_symmetryCount);
    symmetryRow->addWidget(m_symmetryTiles);
    auto editSymmetry = [this](const std::function<void(tools::SymmetrySettings &)> &change) {
        tools::SymmetrySettings s = m_state->symmetry();
        change(s);
        m_state->setSymmetry(s);
    };
    connect(m_symmetryOn, &QCheckBox::toggled, this,
            [editSymmetry](bool on) { editSymmetry([on](tools::SymmetrySettings &s) { s.on = on; }); });
    connect(m_symmetryKind, &QComboBox::activated, this, [editSymmetry](int index) {
        editSymmetry([index](tools::SymmetrySettings &s) {
            s.kind = static_cast<tools::SymmetrySettings::Kind>(index);
            s.on = true; // a kind chosen is a kind wanted
        });
    });
    connect(m_symmetryCount, &QSpinBox::valueChanged, this,
            [editSymmetry](int n) { editSymmetry([n](tools::SymmetrySettings &s) { s.count = n; }); });
    connect(m_symmetryTiles, &QComboBox::activated, this, [this, editSymmetry](int index) {
        const int n = m_symmetryTiles->itemData(index).toInt();
        editSymmetry([n](tools::SymmetrySettings &s) { s.tiles = n; });
    });
    connect(m_state, &ToolState::symmetryChanged, this, &ToolPropertiesPanel::syncSymmetryFromState);
    brush->addWidget(m_symmetryControls);
    syncSymmetryFromState();

    m_vectorEraserControls = new QWidget(m_brushControls);
    m_vectorEraserModes = new QButtonGroup(this);
    m_vectorEraserModes->setExclusive(true);
    auto *modes = new QHBoxLayout(m_vectorEraserControls);
    modes->setContentsMargins(0, 0, 0, 0);
    modes->setSpacing(2);
    modes->addWidget(new QLabel(tr("Vector layer"), m_vectorEraserControls));
    const QString modeTips[] = {
        tr("Like a brush: it erases pixels, and the layer keeps the eraser's strokes"),
        tr("Touched part: it takes away what its circle covers of the strokes"),
        tr("Up to the intersection: from the touched place to the nearest crossing with another stroke"),
        tr("Whole line: the whole of every stroke it touches"),
    };
    for (int i = 0; i < 4; ++i) {
        auto *button = new QToolButton(m_vectorEraserControls);
        button->setObjectName(QStringLiteral("vectorEraserMode%1").arg(i));
        button->setCheckable(true);
        button->setAutoRaise(true);
        button->setIcon(vectorEraserIcon(i, palette().color(QPalette::ButtonText)));
        button->setIconSize(QSize(24, 24));
        button->setToolTip(modeTips[i]);
        m_vectorEraserModes->addButton(button, i);
        modes->addWidget(button);
    }
    modes->addStretch(1);
    connect(m_vectorEraserModes, &QButtonGroup::idClicked, this, [this](int i) {
        m_state->setVectorEraser({static_cast<tools::VectorEraserSettings::Mode>(i)});
    });
    connect(m_state, &ToolState::vectorEraserChanged, this, &ToolPropertiesPanel::syncVectorEraserFromState);
    brush->addWidget(m_vectorEraserControls);
    syncVectorEraserFromState();

    // The advanced options, folded away at the end: the pen's tilt and the pressure curve.
    m_useTilt->setToolTip(tr("Off: the pen's tilt changes nothing, whatever the brush's tilt dynamics say"));
    m_advancedToggle = new QToolButton(m_brushControls);
    m_advancedToggle->setObjectName(QStringLiteral("advancedOptions"));
    m_advancedToggle->setText(tr("Advanced options"));
    m_advancedToggle->setCheckable(true);
    m_advancedToggle->setAutoRaise(true);
    m_advancedToggle->setArrowType(Qt::RightArrow);
    m_advancedToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_advancedBody = new QWidget(m_brushControls);
    m_advancedBody->setObjectName(QStringLiteral("advancedOptionsBody"));
    m_advancedBody->setVisible(false);
    auto *advancedLayout = new QVBoxLayout(m_advancedBody);
    advancedLayout->setContentsMargins(0, 0, 0, 0);
    advancedLayout->setSpacing(4);
    advancedLayout->addWidget(m_useTilt);
    advancedLayout->addSpacing(6);
    advancedLayout->addWidget(new QLabel(tr("Pressure curve"), m_advancedBody));
    advancedLayout->addWidget(m_curveEditor, 1); // takes the panel's spare height
    advancedLayout->addWidget(resetCurve, 0, Qt::AlignRight);
    m_curveEditor->setParent(m_advancedBody);
    m_useTilt->setParent(m_advancedBody);
    resetCurve->setParent(m_advancedBody);
    brush->addSpacing(6);
    brush->addWidget(m_advancedToggle);
    brush->addWidget(m_advancedBody, 1);
    brush->addStretch(0);
    connect(m_advancedToggle, &QToolButton::toggled, this, [this](bool open) {
        m_advancedBody->setVisible(open);
        m_advancedToggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    });

    // Not in the panel's layout: the dock puts it under the panel.
    m_footer->hide();
    m_footer->installEventFilter(this); // shown once a dock takes it
    auto *advanced = new QToolButton(m_footer);
    advanced->setObjectName(QStringLiteral("advancedToolSettings"));
    advanced->setIcon(icon(IconId::Wrench));
    advanced->setIconSize(QSize(20, 20));
    advanced->setAutoRaise(true);
    advanced->setToolTip(tr("Advanced Tool Settings"));
    auto *footer = new QHBoxLayout(m_footer);
    footer->setContentsMargins(6, 2, 6, 4);
    footer->addStretch(1);
    footer->addWidget(advanced);
    connect(advanced, &QToolButton::clicked, this, &ToolPropertiesPanel::showAdvancedSettings);

    m_meshDensity->addItems({tr("Coarse"), tr("Normal"), tr("Fine")});
    m_meshExpand->setRange(0, 50);
    m_meshExpand->setSuffix(QStringLiteral(" px"));
    m_puppetMode->addItems({tr("Pins"), tr("Radius")});
    m_puppetMode->setToolTip(tr("Pins: place pins, drag one to bend around the others.\n"
                                "Radius: all is held, a drag bends what lies around the pen."));
    m_puppetRadius->setToolTip(tr("What a drag bends around the pen (mouse wheel over the canvas)"));
    m_puppetHelp->setWordWrap(true);
    m_puppetHelp->setEnabled(false); // dimmed, as a hint
    auto *puppet = new QFormLayout(m_puppetControls);
    puppet->setContentsMargins(0, 0, 0, 0);
    puppet->addRow(tr("Mode"), m_puppetMode);
    puppet->addRow(m_puppetRadius);
    puppet->addRow(tr("Mesh density"), m_meshDensity);
    puppet->addRow(tr("Mesh expansion"), m_meshExpand);
    m_meshSelection->setObjectName(QStringLiteral("puppetWholeSelection"));
    m_meshSelection->setToolTip(tr("With a selection, mesh all of it, empty parts too.\n"
                                   "Off, or with no selection: only what is drawn and what its outlines close in."));
    puppet->addRow(m_meshSelection);
    puppet->addRow(m_showMesh);
    puppet->addRow(m_puppetHelp);

    m_fillExpand->setRange(0, 20);
    m_fillExpand->setSuffix(QStringLiteral(" px"));
    m_fillExpand->setToolTip(tr("How far the fill grows under the lines around it"));
    m_fillSource->addItems({tr("All layers"), tr("This layer")});
    m_fillSource->setToolTip(tr("Where the lines that stop the fill are looked for"));
    m_tolerance->setToolTip(tr("How different a color may be from the clicked one and still be filled"));
    auto *fill = new QFormLayout(m_fillControls);
    fill->setContentsMargins(0, 0, 0, 0);
    fill->addRow(m_fillOpacity);
    fill->addRow(m_tolerance);
    fill->addRow(tr("Expand"), m_fillExpand);
    fill->addRow(tr("Refer to"), m_fillSource);

    auto *effect = new QVBoxLayout(m_effectControls);
    effect->setContentsMargins(0, 0, 0, 0);
    effect->setSpacing(4);
    effect->addWidget(m_effectSize);
    effect->addWidget(m_effectStrength);

    m_shapeStyle->addItems({tr("Outline"), tr("Fill"), tr("Outline and fill")});
    m_shapeStyle->setToolTip(tr("The outline and the fill are the main color; with both, the fill is the secondary color"));
    auto *shape = new QVBoxLayout(m_shapeControls);
    shape->setContentsMargins(0, 0, 0, 0);
    shape->setSpacing(4);
    shape->addWidget(m_shapeThickness);
    shape->addWidget(m_shapeOpacity);
    auto *shapeStyle = new QFormLayout;
    shapeStyle->setContentsMargins(0, 0, 0, 0);
    shapeStyle->addRow(tr("Style"), m_shapeStyle);
    shape->addLayout(shapeStyle);
    shape->addWidget(m_shapeRadius);
    auto *shapeHelp = new QLabel(tr("Shift: a square, a circle, a line in 15° steps.\nAlt: from the center.\nPolygon and curve: click the points; click the\nfirst point of a polygon, double-click or Enter to\nfinish, Backspace removes the last, Esc cancels."), m_shapeControls);
    shapeHelp->setEnabled(false); // dimmed, as a hint
    shape->addWidget(shapeHelp);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(4);
    layout->addWidget(m_toolName);
    layout->addWidget(m_brushControls, 1);
    layout->addWidget(m_puppetControls);
    layout->addWidget(m_fillControls);
    layout->addWidget(m_effectControls);
    layout->addWidget(m_shapeControls);
    // The filter of the transform (as in Krita's): bicubic by default, Lanczos3 for making a small picture bigger, nearest
    // neighbor for pixel art. The choice is kept (Preferences), and is taken up at once by a transform that is open.
    // Correct line: what a press on the control points of a vector stroke does, and how.
    m_vectorSelectControls = new QWidget(this);
    {
        m_vectorSelectModes = new QButtonGroup(this);
        m_vectorSelectModes->setExclusive(true);
        auto *row = new QHBoxLayout(m_vectorSelectControls);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(2);
        row->addWidget(new QLabel(tr("Vector layer"), m_vectorSelectControls));
        const QString tips[] = {
            tr("Area: what is inside the outline; lines are cut along it"),
            tr("Enclosed lines: the whole of every line wholly inside the outline"),
            tr("Touched lines: the whole of every line the outline takes in or crosses"),
        };
        for (int i = 0; i < 3; ++i) {
            auto *button = new QToolButton(m_vectorSelectControls);
            button->setObjectName(QStringLiteral("vectorSelectMode%1").arg(i));
            button->setCheckable(true);
            button->setAutoRaise(true);
            button->setIcon(vectorSelectIcon(i, palette().color(QPalette::ButtonText)));
            button->setIconSize(QSize(24, 24));
            button->setToolTip(tips[i]);
            m_vectorSelectModes->addButton(button, i);
            row->addWidget(button);
        }
        row->addStretch(1);
        connect(m_vectorSelectModes, &QButtonGroup::idClicked, this, [this](int i) {
            m_state->setVectorSelect({static_cast<tools::VectorSelectSettings::Mode>(i)});
        });
        auto sync = [this] {
            if (QAbstractButton *button = m_vectorSelectModes->button(int(m_state->vectorSelect().mode)))
                button->setChecked(true);
        };
        connect(m_state, &ToolState::vectorSelectChanged, this, sync);
        sync();
    }
    layout->addWidget(m_vectorSelectControls);

    m_vectorPointControls = new QWidget(this);
    m_vectorPointMode = new QComboBox(m_vectorPointControls);
    m_vectorPointMode->setObjectName(QStringLiteral("vectorPointMode"));
    m_vectorPointMode->addItem(tr("Move control points"));
    m_vectorPointMode->addItem(tr("Line width"));
    m_vectorPointMode->addItem(tr("Corner"));
    m_vectorPointMode->addItem(tr("Cut line"));
    m_vectorPointMode->addItem(tr("Lasso control points"));
    m_vectorPointMode->addItem(tr("Lasso points inside"));
    auto *vectorPointHelp = new QLabel(m_vectorPointControls);
    vectorPointHelp->setWordWrap(true);
    vectorPointHelp->setForegroundRole(QPalette::PlaceholderText);
    auto updateVectorPointHelp = [this, vectorPointHelp] {
        const QString help[] = {
            tr("Click a stroke of a vector layer to show its control points (Shift+click a stroke: one more). Drag a "
               "point to bend the line; Shift+click chooses the points from the one clicked last (on another stroke: one more), Ctrl+click one more, "
               "Ctrl+A all of them, to move together. Click the line to add a point, Alt+click a point to take it "
               "away. Drop an end on an end of another chosen stroke to join the two. The chosen points show Bezier "
               "handles: drag one to bend the line on its side (Alt: the other side stays); drop it on its point to "
               "make a corner, Alt+drag from a point to pull its handles out again."),
            tr("Drag a control point up to make the line wider round it, down to make it thinner (Shift+click, Ctrl+click "
               "and Ctrl+A choose more points)."),
            tr("Click a control point to make it a corner (square), or smooth again (round)."),
            tr("Click the line of a chosen stroke to cut it in two there."),
            tr("Drag a loop round control points of the chosen strokes to choose them (Shift: choose more, Alt: take "
               "them away), then move them or change their width in the other processes. A stroke not chosen that the loop "
               "touches is chosen with all its points. Click a stroke to choose it (Shift+click: one more)."),
            tr("As the lasso, but a stroke not chosen that the loop touches is chosen only with its control points inside "
               "the loop (Shift: choose more, Alt: take them away). Click a stroke to choose it (Shift+click: one more)."),
        };
        vectorPointHelp->setText(help[std::clamp(m_vectorPointMode->currentIndex(), 0, 5)]);
    };
    auto *vectorPointForm = new QFormLayout(m_vectorPointControls);
    vectorPointForm->setContentsMargins(0, 0, 0, 0);
    vectorPointForm->addRow(tr("Process"), m_vectorPointMode);
    vectorPointForm->addRow(vectorPointHelp);
    layout->addWidget(m_vectorPointControls);
    connect(m_vectorPointMode, &QComboBox::activated, this, [this](int index) {
        m_state->setVectorPoints({static_cast<tools::VectorPointSettings::Mode>(index)});
    });
    auto syncVectorPoints = [this, updateVectorPointHelp] {
        const QSignalBlocker block(m_vectorPointMode);
        m_vectorPointMode->setCurrentIndex(int(m_state->vectorPoints().mode));
        updateVectorPointHelp();
    };
    connect(m_state, &ToolState::vectorPointsChanged, this, syncVectorPoints);
    syncVectorPoints();

    m_transformControls = new QWidget(this);
    m_transformFilter = new QComboBox(m_transformControls);
    m_transformFilter->setObjectName(QStringLiteral("transformFilter"));
    m_transformFilter->setToolTip(tr("How the pixels are read when they are scaled or turned.\n"
                                     "Bicubic is sharp; Lanczos3 the sharpest, for making a picture bigger; Bilinear is "
                                     "soft; Nearest neighbor keeps hard edges (pixel art)."));
    for (int i = 0; i < canvas::kResampleFilters; ++i)
        m_transformFilter->addItem(canvas::filterName(canvas::ResampleFilter(i)));
    m_transformFilter->setCurrentIndex(tools::Preferences::instance().transformFilter());
    auto *transformForm = new QFormLayout(m_transformControls);
    transformForm->setContentsMargins(0, 0, 0, 0);
    transformForm->addRow(tr("Filter"), m_transformFilter);
    layout->addWidget(m_transformControls);
    connect(m_transformFilter, &QComboBox::activated, this,
            [](int index) { tools::Preferences::instance().setTransformFilter(index); });
    connect(&tools::Preferences::instance(), &tools::Preferences::changed, m_transformFilter, [this] {
        const QSignalBlocker block(m_transformFilter);
        m_transformFilter->setCurrentIndex(tools::Preferences::instance().transformFilter());
    });
    m_transformHelp->setWordWrap(true);
    m_transformHelp->setEnabled(false); // dimmed, as a hint
    layout->addWidget(m_transformHelp);

    connect(m_state, &ToolState::keyframeModeChanged, this, [this] { syncFromState(); });

    // Where the current cel is on the current frame, as numbers (the box on the canvas does the same by hand).
    m_animateControls = new QWidget(this);
    m_animateCel = new QLabel(m_animateControls);
    m_animateCel->setWordWrap(true);
    auto pose = [this](const QString &name, double min, double max, int decimals, const QString &suffix) {
        auto *box = new QDoubleSpinBox(m_animateControls);
        box->setObjectName(name);
        box->setRange(min, max);
        box->setDecimals(decimals);
        box->setSuffix(suffix);
        box->setKeyboardTracking(false);
        return box;
    };
    m_poseX = pose(QStringLiteral("poseX"), -20000, 20000, 1, tr(" px"));
    m_poseY = pose(QStringLiteral("poseY"), -20000, 20000, 1, tr(" px"));
    m_poseRotation = pose(QStringLiteral("poseRotation"), -36000, 36000, 1, QStringLiteral("°"));
    m_poseScale = pose(QStringLiteral("poseScale"), 1, 5000, 1, QStringLiteral(" %"));
    m_poseOpacity = pose(QStringLiteral("poseOpacity"), 0, 100, 0, QStringLiteral(" %"));
    m_poseEasing = new QComboBox(m_animateControls);
    m_poseEasing->setObjectName(QStringLiteral("poseEasing"));
    m_poseEasing->addItem(tr("Ease in and out"), int(doc::Easing::Kind::Bezier));
    m_poseEasing->addItem(tr("Linear"), int(doc::Easing::Kind::Linear));
    m_poseEasing->addItem(tr("Hold"), int(doc::Easing::Kind::Hold));
    m_poseEasing->addItem(tr("Ease in"), 100);
    m_poseEasing->addItem(tr("Ease out"), 101);
    m_poseEasing->setToolTip(tr("How the cel goes from this key to the next"));
    m_poseKey = new QPushButton(tr("Key here"), m_animateControls);
    m_poseKey->setObjectName(QStringLiteral("poseKey"));
    m_poseKey->setToolTip(tr("A key at this frame, at the pose the cel has"));
    m_poseDelete = new QPushButton(tr("Delete key"), m_animateControls);
    m_poseDelete->setObjectName(QStringLiteral("poseDelete"));
    auto *animateForm = new QFormLayout(m_animateControls);
    animateForm->setContentsMargins(0, 0, 0, 0);
    animateForm->addRow(m_animateCel);
    animateForm->addRow(tr("X"), m_poseX);
    animateForm->addRow(tr("Y"), m_poseY);
    animateForm->addRow(tr("Rotation"), m_poseRotation);
    animateForm->addRow(tr("Scale"), m_poseScale);
    animateForm->addRow(tr("Opacity"), m_poseOpacity);
    animateForm->addRow(tr("To the next key"), m_poseEasing);
    auto *keyRow = new QHBoxLayout;
    keyRow->addWidget(m_poseKey);
    keyRow->addWidget(m_poseDelete);
    animateForm->addRow(keyRow);
    auto *animateHelp = new QLabel(tr("Drag the box to move the cel, a corner to scale it, the handle above to turn it "
                                      "(Shift: 15° steps). Where the pen is let go there is a key. The cross is the pivot."),
                                   m_animateControls);
    animateHelp->setWordWrap(true);
    animateHelp->setEnabled(false); // dimmed, as a hint
    animateForm->addRow(animateHelp);
    layout->addWidget(m_animateControls);
    layout->addStretch(0);

    connect(m_size, &SliderField::valueEdited, this,
            [this](int v) { m_state->setSize(m_state->activeTool(), v); });
    connect(m_opacity, &SliderField::valueEdited, this,
            [this](int v) { m_state->setOpacity(m_state->activeTool(), v / 100.0); });
    connect(m_smoothing, &SliderField::valueEdited, this,
            [this](int v) { m_state->setSmoothing(v / 100.0); });
    connect(m_useTilt, &QCheckBox::toggled, m_state, &ToolState::setUseTilt);
    connect(m_curveEditor, &PressureCurveEditor::curveEdited, m_state, &ToolState::setPressureCurve);
    connect(resetCurve, &QPushButton::clicked, this, [this] { m_state->setPressureCurve(PressureCurve()); });

    auto editPuppet = [this](auto change) {
        tools::PuppetSettings s = m_state->puppetSettings();
        change(s);
        m_state->setPuppetSettings(s);
    };
    connect(m_meshDensity, &QComboBox::currentIndexChanged, this,
            [editPuppet](int i) { editPuppet([i](tools::PuppetSettings &s) { s.density = i; }); });
    connect(m_meshExpand, &QSpinBox::valueChanged, this,
            [editPuppet](int v) { editPuppet([v](tools::PuppetSettings &s) { s.expand = v; }); });
    connect(m_puppetMode, &QComboBox::currentIndexChanged, this,
            [editPuppet](int i) { editPuppet([i](tools::PuppetSettings &s) { s.local = i == 1; }); });
    connect(m_puppetRadius, &SliderField::valueEdited, this,
            [editPuppet](int v) { editPuppet([v](tools::PuppetSettings &s) { s.radius = v; }); });
    connect(m_showMesh, &QCheckBox::toggled, this,
            [editPuppet](bool on) { editPuppet([on](tools::PuppetSettings &s) { s.showMesh = on; }); });
    connect(m_meshSelection, &QCheckBox::toggled, this,
            [editPuppet](bool on) { editPuppet([on](tools::PuppetSettings &s) { s.wholeSelection = on; }); });

    auto editFill = [this](auto change) {
        tools::FillSettings s = m_state->fillSettings();
        change(s);
        m_state->setFillSettings(s);
    };
    connect(m_fillOpacity, &SliderField::valueEdited, this,
            [this](int v) { m_state->setOpacity(ToolId::Fill, v / 100.0); });
    // The tolerance is shown in % of the 0..255 channel range.
    connect(m_tolerance, &SliderField::valueEdited, this, [editFill](int v) {
        editFill([v](tools::FillSettings &s) { s.tolerance = int(std::lround(v * 2.55)); });
    });
    connect(m_fillExpand, &QSpinBox::valueChanged, this,
            [editFill](int v) { editFill([v](tools::FillSettings &s) { s.expand = v; }); });
    connect(m_fillSource, &QComboBox::currentIndexChanged, this,
            [editFill](int i) { editFill([i](tools::FillSettings &s) { s.allLayers = i == 0; }); });
    connect(m_effectSize, &SliderField::valueEdited, this,
            [this](int v) { m_state->setSize(m_state->activeTool(), v); });
    connect(m_effectStrength, &SliderField::valueEdited, this,
            [this](int v) { m_state->setOpacity(m_state->activeTool(), v / 100.0); });
    connect(m_state, &ToolState::toolSettingsChanged, this, &ToolPropertiesPanel::syncEffectFromState);
    connect(m_shapeThickness, &SliderField::valueEdited, this, [this](int v) { m_state->setSize(ToolId::Shape, v); });
    connect(m_shapeOpacity, &SliderField::valueEdited, this,
            [this](int v) { m_state->setOpacity(ToolId::Shape, v / 100.0); });
    connect(m_shapeStyle, &QComboBox::currentIndexChanged, this, [this](int i) {
        tools::ShapeSettings s = m_state->shapeSettings();
        s.style = static_cast<tools::ShapeSettings::Style>(i);
        m_state->setShapeSettings(s);
    });
    connect(m_shapeRadius, &SliderField::valueEdited, this, [this](int v) {
        tools::ShapeSettings s = m_state->shapeSettings();
        s.cornerRadius = v;
        m_state->setShapeSettings(s);
    });
    connect(m_state, &ToolState::toolSettingsChanged, this, &ToolPropertiesPanel::syncShapeFromState);
    connect(m_state, &ToolState::shapeSettingsChanged, this, &ToolPropertiesPanel::syncShapeFromState);
    syncShapeFromState();

    connect(m_state, &ToolState::fillSettingsChanged, this, &ToolPropertiesPanel::syncFillFromState);
    connect(m_state, &ToolState::toolSettingsChanged, this, &ToolPropertiesPanel::syncFillFromState);
    syncFillFromState();

    connect(m_state, &ToolState::activeToolChanged, this, &ToolPropertiesPanel::syncFromState);
    connect(m_state, &ToolState::toolSettingsChanged, this, &ToolPropertiesPanel::syncFromState);
    connect(m_state, &ToolState::smoothingChanged, this, &ToolPropertiesPanel::syncFromState);
    connect(m_state, &ToolState::useTiltChanged, this, &ToolPropertiesPanel::syncFromState);
    connect(m_state, &ToolState::puppetSettingsChanged, this, &ToolPropertiesPanel::syncPuppetFromState);
    connect(m_state, &ToolState::pressureCurveChanged, this,
            [this] { m_curveEditor->setCurve(m_state->pressureCurve()); });
    syncFromState();
    syncPuppetFromState();
    m_curveEditor->setCurve(m_state->pressureCurve());
}

void ToolPropertiesPanel::syncFromState()
{
    const ToolId tool = m_state->activeTool();
    const bool paint = ToolState::isPaintTool(tool);
    const bool puppet = tool == ToolId::Puppet;
    const bool fill = tool == ToolId::Fill;
    m_toolName->setText(ToolState::displayName(tool));
    const bool transform = tool == ToolId::Transform;
    const bool effect = tool == ToolId::Blend || tool == ToolId::Liquify;
    const bool shape = tool == ToolId::Shape;
    const bool vectorPoints = tool == ToolId::VectorPoint;
    const bool movesCel = m_state->movesTheCel();
    const bool brush = !puppet && !fill && !transform && !effect && !shape && !vectorPoints && !movesCel;
    m_brushControls->setVisible(brush);
    if (m_footer->parentWidget() != this) // in a dock: shown with the brush options
        m_footer->setVisible(brush);
    m_effectControls->setVisible(effect);
    m_shapeControls->setVisible(shape);
    if (m_vectorEraserControls)
        m_vectorEraserControls->setVisible(tool == ToolId::Eraser);
    syncEffectFromState();
    m_transformHelp->setVisible(transform);
    m_transformControls->setVisible(transform);
    m_vectorSelectControls->setVisible(tool == ToolId::RectSelect || tool == ToolId::LassoSelect);
    m_vectorPointControls->setVisible(vectorPoints);
    m_animateControls->setVisible(movesCel);
    m_transformHelp->setVisible(transform && !movesCel);
    m_puppetControls->setVisible(puppet);
    m_fillControls->setVisible(fill);
    m_size->setEnabled(paint);
    m_opacity->setEnabled(paint);

    const tools::BrushSettings s = m_state->settings(tool);
    m_size->setValue(int(std::lround(s.size)));
    m_opacity->setValue(int(std::lround(s.opacity * 100)));
    m_smoothing->setValue(int(std::lround(m_state->smoothing() * 100)));
    const QSignalBlocker block(m_useTilt);
    m_useTilt->setChecked(m_state->usesTilt());
}

bool ToolPropertiesPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_footer && event->type() == QEvent::ParentChange)
        syncFromState();
    return QWidget::eventFilter(watched, event);
}

void ToolPropertiesPanel::showAdvancedSettings()
{
    if (!m_advanced)
        m_advanced = new AdvancedToolSettings(m_state, this);
    m_advanced->show();
    m_advanced->raise();
    m_advanced->activateWindow();
}

void ToolPropertiesPanel::syncPuppetFromState()
{
    const tools::PuppetSettings s = m_state->puppetSettings();
    const QSignalBlocker b1(m_meshDensity), b2(m_meshExpand), b3(m_showMesh), b4(m_puppetMode), b5(m_meshSelection);
    m_puppetMode->setCurrentIndex(s.local ? 1 : 0);
    m_puppetRadius->setValue(int(std::lround(s.radius)));
    m_puppetRadius->setEnabled(s.local);
    // One sentence a line; the label wraps them to the panel's width.
    m_puppetHelp->setText(s.local ? tr("Drag the drawing to bend it: what lies within the radius follows, the rest stays.\n"
                                       "Shift+click picks more points to move together.\n"
                                       "The mouse wheel or + and − change the radius.\n"
                                       "Enter applies, Esc cancels.")
                                  : tr("Click the drawing to add pins, drag a pin to deform.\n"
                                       "Shift+click selects more pins to move together.\n"
                                       "Alt+click removes a pin, Delete the selected ones.\n"
                                       "Enter applies, Esc cancels."));
    m_meshDensity->setCurrentIndex(s.density);
    m_meshExpand->setValue(s.expand);
    m_meshSelection->setChecked(s.wholeSelection);
    m_showMesh->setChecked(s.showMesh);
}

void ToolPropertiesPanel::syncEffectFromState()
{
    const tools::BrushSettings s = m_state->settings(m_state->activeTool());
    const QSignalBlocker b1(m_effectSize), b2(m_effectStrength);
    m_effectSize->setValue(int(std::lround(s.size)));
    m_effectStrength->setValue(int(std::lround(s.opacity * 100)));
}

void ToolPropertiesPanel::syncVectorEraserFromState()
{
    if (QAbstractButton *button = m_vectorEraserModes->button(int(m_state->vectorEraser().mode)))
        button->setChecked(true);
}

void ToolPropertiesPanel::syncSymmetryFromState()
{
    using Kind = tools::SymmetrySettings::Kind;
    const tools::SymmetrySettings s = m_state->symmetry();
    const QSignalBlocker b1(m_symmetryOn), b2(m_symmetryKind), b3(m_symmetryCount), b4(m_symmetryTiles);
    m_symmetryOn->setChecked(s.on);
    m_symmetryKind->setCurrentIndex(int(s.kind));
    m_symmetryCount->setValue(s.count);
    m_symmetryTiles->setCurrentIndex(m_symmetryTiles->findData(s.tiles));
    m_symmetryCount->setVisible(s.kind == Kind::Rotate || s.kind == Kind::RotateMirror);
    m_symmetryTiles->setVisible(s.kind == Kind::Tile || s.kind == Kind::HalfDrop);
}

void ToolPropertiesPanel::syncShapeFromState()
{
    const tools::ShapeSettings s = m_state->shapeSettings();
    const tools::BrushSettings b = m_state->settings(ToolId::Shape);
    const QSignalBlocker b1(m_shapeThickness), b2(m_shapeOpacity), b3(m_shapeStyle), b4(m_shapeRadius);
    m_shapeThickness->setValue(int(std::lround(b.size)));
    m_shapeOpacity->setValue(int(std::lround(b.opacity * 100)));
    m_shapeStyle->setCurrentIndex(int(s.style));
    m_shapeStyle->setEnabled(!tools::ShapeSettings::isOpen(s.kind)); // a line or a curve has no inside
    m_shapeRadius->setValue(s.cornerRadius);
    m_shapeRadius->setEnabled(s.kind == tools::ShapeSettings::Kind::RoundedRectangle);
}

void ToolPropertiesPanel::syncFillFromState()
{
    const tools::FillSettings s = m_state->fillSettings();
    const QSignalBlocker b1(m_fillExpand), b2(m_fillSource);
    m_fillOpacity->setValue(int(std::lround(m_state->settings(ToolId::Fill).opacity * 100)));
    m_tolerance->setValue(int(std::lround(s.tolerance / 2.55)));
    m_fillExpand->setValue(s.expand);
    m_fillSource->setCurrentIndex(s.allLayers ? 0 : 1);
    const bool bucket = s.mode == tools::FillSettings::Mode::Bucket; // the lasso has only its outline
    m_tolerance->setEnabled(bucket);
    m_fillExpand->setEnabled(bucket);
    m_fillSource->setEnabled(bucket);
}

} // namespace mothion::ui

namespace mothion::ui {

void ToolPropertiesPanel::setDocument(document::DocumentController *document)
{
    if (m_document == document)
        return;
    m_document = document;
    using document::DocumentController;
    connect(m_document, &DocumentController::motionChanged, this, &ToolPropertiesPanel::syncAnimateFromDocument);
    connect(m_document, &DocumentController::currentFrameChanged, this, &ToolPropertiesPanel::syncAnimateFromDocument);
    connect(m_document, &DocumentController::currentCelChanged, this, &ToolPropertiesPanel::syncAnimateFromDocument);
    connect(m_document, &DocumentController::documentReplaced, this, &ToolPropertiesPanel::syncAnimateFromDocument);
    // A field edited is the pose of the cel on this frame: a key is made there (or changed).
    auto edit = [this](QDoubleSpinBox *box, doc::Channel channel, auto change) {
        connect(box, &QDoubleSpinBox::valueChanged, this, [this, channel, change](double value) {
            if (!m_document)
                return;
            const doc::CelId cel = m_document->currentCel();
            doc::CelPose pose = m_document->celPoseAt(cel, m_document->currentFrame());
            change(pose, value);
            m_document->setCelPose(cel, m_document->currentFrame(), pose, channel);
        });
    };
    edit(m_poseX, doc::Channel::Position, [](doc::CelPose &p, double v) { p.x = v; });
    edit(m_poseY, doc::Channel::Position, [](doc::CelPose &p, double v) { p.y = v; });
    edit(m_poseRotation, doc::Channel::Rotation, [](doc::CelPose &p, double v) { p.rotation = v; });
    edit(m_poseScale, doc::Channel::Scale, [](doc::CelPose &p, double v) {
        p.scaleX = (p.scaleX < 0 ? -1 : 1) * v / 100.0; // a turned-over piece stays turned over
        p.scaleY = (p.scaleY < 0 ? -1 : 1) * v / 100.0;
    });
    edit(m_poseOpacity, doc::Channel::Opacity, [](doc::CelPose &p, double v) { p.opacity = v / 100.0; });
    connect(m_poseEasing, &QComboBox::activated, this, [this](int index) {
        if (!m_document)
            return;
        const int code = m_poseEasing->itemData(index).toInt();
        const doc::Easing easing = code == int(doc::Easing::Kind::Linear) ? doc::Easing::linear()
                                   : code == int(doc::Easing::Kind::Hold) ? doc::Easing::hold()
                                   : code == 100                         ? doc::Easing::easeIn()
                                   : code == 101                         ? doc::Easing::easeOut()
                                                                         : doc::Easing::easeInOut();
        m_document->setCelKeyEasing(m_document->currentCel(), m_document->currentFrame(), easing);
    });
    connect(m_poseKey, &QPushButton::clicked, this, [this] {
        if (m_document)
            m_document->setCelKey(m_document->currentCel(), m_document->currentFrame(),
                                  m_document->celPoseAt(m_document->currentCel(), m_document->currentFrame()));
    });
    connect(m_poseDelete, &QPushButton::clicked, this, [this] {
        if (m_document)
            m_document->removeCelKey(m_document->currentCel(), m_document->currentFrame());
    });
    syncAnimateFromDocument();
}

void ToolPropertiesPanel::syncAnimateFromDocument()
{
    if (!m_document)
        return;
    const doc::CelId id = m_document->currentCel();
    const doc::Cel *cel = m_document->document().cel(id);
    const int frame = m_document->currentFrame();
    const doc::CelPose pose = m_document->celPoseAt(id, frame);
    const doc::CelMotion *motion = m_document->celMotion(id);
    // The key of the frame: the first one of any channel (the curve shown is theirs, set for all of them together).
    const doc::CelKey *key = nullptr;
    if (motion)
        for (doc::Channel ch : doc::kChannels)
            if (!key)
                key = motion->keyAt(ch, frame);
    m_animateCel->setText(cel ? tr("Cel “%1”, frame %2%3")
                                    .arg(QString::fromStdString(cel->properties().name))
                                    .arg(m_document->document().frameNumber(frame))
                                    .arg(key ? tr(" (a key)")
                                          : motion && motion->hasTemporaryAt(frame)
                                              ? tr(" (not a key: it goes when you leave the frame, unless you press Cel key)")
                                          : motion && !motion->isEmpty() ? tr(" (between keys)")
                                                                         : tr(" (no keys yet)"))
                              : QString());
    const QSignalBlocker a(m_poseX), b(m_poseY), c(m_poseRotation), d(m_poseScale), e(m_poseOpacity);
    m_poseX->setValue(pose.x);
    m_poseY->setValue(pose.y);
    m_poseRotation->setValue(pose.rotation);
    m_poseScale->setValue(std::abs(pose.scaleX) * 100.0);
    m_poseOpacity->setValue(pose.opacity * 100.0);
    m_poseKey->setEnabled(cel && (!key || (motion && motion->hasTemporaryAt(frame))));
    m_poseDelete->setEnabled(key != nullptr);
    m_poseEasing->setEnabled(key != nullptr);
    if (key) {
        const QSignalBlocker f(m_poseEasing);
        const doc::Easing &easing = key->easing;
        const int code = easing.kind == doc::Easing::Kind::Linear ? int(doc::Easing::Kind::Linear)
                         : easing.kind == doc::Easing::Kind::Hold ? int(doc::Easing::Kind::Hold)
                         : easing == doc::Easing::easeIn()        ? 100
                         : easing == doc::Easing::easeOut()       ? 101
                                                                  : int(doc::Easing::Kind::Bezier);
        m_poseEasing->setCurrentIndex(std::max(0, m_poseEasing->findData(code)));
    }
}

} // namespace mothion::ui
