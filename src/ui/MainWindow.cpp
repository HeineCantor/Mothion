#include "ui/MainWindow.h"

#include "canvas/CanvasView.h"
#include "canvas/FrameRenderer.h"
#include "diagnostics/CrashHandler.h"
#include "io/Autosave.h"
#include "document/DocumentController.h"
#include "input/ProximityFilter.h"
#include "io/FrameExport.h"
#include "io/ProjectFile.h"
#include "tools/BrushLibrary.h"
#include "tools/SubToolMemory.h"
#include "tools/ColorSetLibrary.h"
#include "tools/ToolState.h"
#include "audio/AudioPlayer.h"
#include "ui/AutoplayWindow.h"
#include "ui/ModelDialogs.h"
#include "ui/panels/timeline/TimelinePlayer.h"
#include "ui/compositing/CompositingWindow.h"
#include "tools/Preferences.h"
#include "core/Parallel.h"
#include "ui/DiscordPresence.h"
#include "io/BlenderAddOn.h"
#include "ui/BlenderLiveLink.h"
#include "ui/BlenderSessionDialog.h"
#include "ui/ImportSequenceDialog.h"
#include "ui/BackupDialog.h"
#include "ui/NewProjectDialog.h"
#include "ui/DockLayout.h"
#include "io/VideoExport.h"
#include "io/VideoImport.h"
#include "ui/ExportDialog.h"
#include "ui/TweenDialog.h"
#include "ui/HueSaturationDialog.h"
#include "ui/panels/MouthChartPanel.h"
#include "ui/VideoExportDialog.h"
#include "ui/IconFactory.h"
#include "ui/PanelDock.h"
#include "ui/SelectionBar.h"
#include "ui/PuppetBar.h"
#include "ui/ShapeBar.h"
#include "ui/SettingsDialog.h"
#include "ui/Shortcuts.h"
#include "ui/TransformBar.h"
#include "ui/Theme.h"
#include "ui/panels/BrushSizePanel.h"
#include "ui/panels/BrushSlidersPanel.h"
#include "ui/panels/ColorSetPanel.h"
#include "ui/panels/ColorWheelPanel.h"
#include "ui/panels/LayersPanel.h"
#include "ui/panels/NavigatorPanel.h"
#include "ui/panels/PressureCurveEditor.h"
#include "ui/panels/SubToolPanel.h"
#include "ui/panels/ToolPalettePanel.h"
#include "ui/panels/ToolPropertiesPanel.h"
#include "ui/panels/timeline/TimelinePanel.h"
#include "ui/panels/timeline/TimelineView.h"

#include <QAbstractSpinBox>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QTreeWidget>
#include <QCloseEvent>
#include <QDialog>
#include <QDataStream>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QKeyEvent>
#include <QDesktopServices>
#include <QUrl>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QThread>
#include <QSettings>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTextEdit>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace mothion::ui {

namespace {

// Keyboard focus follows the pointer over the canvas, the timeline and the layer rows: their keys (copy and paste,
// arrows, Delete...) act where the pointer is, not where the last click was. A field being typed in keeps it.
class FocusFollowsPointer : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() != QEvent::Enter)
            return false;
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget || !widget->isActiveWindow() || widget->hasFocus() || QApplication::activePopupWidget())
            return false;
        QWidget *current = QApplication::focusWidget();
        const bool typing = qobject_cast<QLineEdit *>(current) || qobject_cast<QAbstractSpinBox *>(current)
                            || qobject_cast<QTextEdit *>(current) || qobject_cast<QPlainTextEdit *>(current);
        if (!typing)
            widget->setFocus(Qt::MouseFocusReason);
        return false;
    }
};

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_toolState(new tools::ToolState(this))
    , m_brushes(new tools::BrushLibrary(this))
    , m_colorSets(new tools::ColorSetLibrary({}, this))
    , m_document(new document::DocumentController(this))
    , m_canvas(new canvas::CanvasView(m_toolState, m_document, this))
{
    canvas::FrameRenderer::setDefaultBrushes(m_toolState); // the exports and the playback draw as the canvas does
    // The strokes of vector layers name their brush: the library knows them (the ones imported too).
    m_toolState->setBrushResolver([library = m_brushes](const QString &name) -> tools::BrushDefinitionPtr {
        auto find = [&](tools::ToolId tool) -> tools::BrushDefinitionPtr {
            for (const tools::BrushPreset &preset : library->presets(tool))
                if (preset.brush && preset.brush->name == name)
                    return preset.brush;
            return nullptr;
        };
        for (const tools::ToolId tool : tools::kBrushTools)
            if (auto found = find(tool))
                return found;
        return find(tools::ToolId::Eraser);
        return nullptr;
    });
    // The vector eraser's mode is kept from one session to the next: as it was last set, and kept as it changes.
    m_toolState->setVectorEraser(
        {static_cast<tools::VectorEraserSettings::Mode>(tools::Preferences::instance().vectorEraserMode())});
    m_toolState->setVectorSelect(
        {static_cast<tools::VectorSelectSettings::Mode>(tools::Preferences::instance().vectorSelectMode())});
    connect(m_toolState, &tools::ToolState::vectorSelectChanged, this, [this] {
        tools::Preferences::instance().setVectorSelectMode(int(m_toolState->vectorSelect().mode));
    });
    connect(m_toolState, &tools::ToolState::vectorEraserChanged, this, [this] {
        tools::Preferences::instance().setVectorEraserMode(int(m_toolState->vectorEraser().mode));
    });
    // So are the symmetry's kind and copies (not whether it is on).
    {
        const tools::Preferences &p = tools::Preferences::instance();
        tools::SymmetrySettings symmetry;
        symmetry.kind = static_cast<tools::SymmetrySettings::Kind>(p.symmetryKind());
        symmetry.count = p.symmetryCount();
        symmetry.tiles = p.symmetryTiles();
        m_toolState->setSymmetry(symmetry);
    }
    connect(m_toolState, &tools::ToolState::symmetryChanged, this, [this] {
        const tools::SymmetrySettings s = m_toolState->symmetry();
        tools::Preferences::instance().setSymmetryShape(int(s.kind), s.count, s.tiles);
    });
    m_audioPlayer = new audio::AudioPlayer(m_document, this);
    // If the program dies, a copy of the project is tried (the stroke being drawn is not in it).
    diagnostics::setEmergencySave([this](const QString &path) {
        return io::saveProject(m_document->document(), path, nullptr);
    });
    connect(this, &QObject::destroyed, [] { diagnostics::setEmergencySave({}); });
    setWindowTitle(QStringLiteral("Mothion"));
    resize(1400, 900);

    // A copy of the project with unsaved work, now and then (see autosaveTick()).
    m_autosaveTimer = new QTimer(this);
    m_lastInput.start();
    connect(m_autosaveTimer, &QTimer::timeout, this, &MainWindow::autosaveTick);
    connect(m_document, &document::DocumentController::historyChanged, this, [this] { m_autosaveDirty = true; });
    // Paste takes the last copy: layers copied now replace what the canvas copied before.
    connect(m_document, &document::DocumentController::layersCopied, this, [this] {
        QGuiApplication::clipboard()->clear();
        m_vectorCopy.clear();
    });
    connect(&tools::Preferences::instance(), &tools::Preferences::changed, this, &MainWindow::applyAutosaveInterval);
    applyAutosaveInterval();

    auto *properties = new ToolPropertiesPanel(m_toolState, this);
    properties->setDocument(m_document); // for the keyframe options of Transform and Move
    WorkspacePanels panels;
    panels.tools = new ToolPalettePanel(m_toolState, this);
    // What each paint sub tool is set to is kept from one session to the next.
    auto *subToolMemory = new tools::SubToolMemory(m_toolState, m_brushes, tools::SubToolMemory::defaultFile(), this);
    panels.subTools = new SubToolPanel(m_toolState, m_brushes, subToolMemory, this);
    panels.toolProperties = properties;
    panels.toolPropertiesFooter = properties->footer();
    panels.brushSliders = new BrushSlidersPanel(m_toolState, this);
    panels.brushSize = new BrushSizePanel(m_toolState, this);
    panels.colorWheel = new ColorWheelPanel(m_toolState, this);
    panels.colorSet = new ColorSetPanel(m_toolState, m_colorSets, this);
    panels.navigator = new NavigatorPanel(m_canvas, this);
    panels.layers = new LayersPanel(m_document, this);
    panels.timeline = new TimelinePanel(m_document, m_toolState, m_audioPlayer, this);
    panels.mouthChart = new MouthChartPanel(m_document, this);
    connect(static_cast<TimelinePanel *>(panels.timeline)->player(), &TimelinePlayer::playingChanged, m_canvas,
            &canvas::CanvasView::setPlaying); // played, the cels are shown moved by their keys

    // Pen proximity only reaches the QApplication; the filter forwards it to the canvas.
    auto *proximity = new input::ProximityFilter(this);
    connect(proximity, &input::ProximityFilter::proximityChanged, m_canvas,
            &canvas::CanvasView::setPenProximity);
    // Live marker on the pressure curve while the tip touches.
    connect(m_canvas, &canvas::CanvasView::sampleReceived, properties->curveEditor(),
            [editor = properties->curveEditor()](const PenSample &s) {
                editor->showInputPressure(s.tipDown() ? s.pressure : -1.0f);
            });

    createCommandBar();
    createCanvasArea();
    {
        auto *follow = new FocusFollowsPointer(this);
        for (QWidget *w : {static_cast<QWidget *>(m_canvas), static_cast<QWidget *>(static_cast<TimelinePanel *>(panels.timeline)->view()),
                           static_cast<QWidget *>(panels.layers->findChild<QTreeWidget *>())})
            if (w)
                w->installEventFilter(follow);
    }
    m_dockLayout = new DockLayout(this, panels);
    createMenus();
    statusBar()->showMessage(tr("Ready"));
    connect(m_document, &document::DocumentController::commandRefused, this,
            [this](const QString &reason) { statusBar()->showMessage(reason, 4000); });
    connect(m_canvas, &canvas::CanvasView::statusMessage, this,
            [this](const QString &text) { statusBar()->showMessage(text, 4000); });
    // A joint of a 3D model double clicked: its settings.
    connect(m_canvas, &canvas::CanvasView::modelJointEditRequested, this, [this](doc::CelId celId, int node) {
        const doc::Cel *cel = m_document->document().cel(celId);
        if (!cel || cel->model().isEmpty() || node < 0 || node >= int(cel->model().model()->nodes.size()))
            return;
        const rig3d::JointSettings current =
            std::size_t(node) < cel->model().joints.size() ? cel->model().joints[std::size_t(node)] : rig3d::JointSettings{};
        ModelJointDialog dialog(QString::fromStdString(cel->model().model()->nodes[std::size_t(node)].name), current, this);
        if (dialog.exec() == QDialog::Accepted)
            m_document->setModelJoint(celId, node, dialog.settings());
    });
    {
        TimelineView *timeline = static_cast<TimelinePanel *>(panels.timeline)->view();
        connect(timeline, &TimelineView::audioImportRequested, this, &MainWindow::importAudio);
        connect(timeline, &TimelineView::frameScrubbed, m_audioPlayer, &audio::AudioPlayer::scrub);
        connect(timeline, &TimelineView::scrubbingChanged, m_canvas, &canvas::CanvasView::setScrubbing);
        connect(timeline, &TimelineView::audioFailed, this, [this](const QString &reason) {
            statusBar()->showMessage(tr("The audio cannot be read: %1").arg(reason), 8000);
        });
    }
    static_cast<LayersPanel *>(panels.layers)->setToolState(m_toolState);
    connect(static_cast<LayersPanel *>(panels.layers), &LayersPanel::statusMessage, this,
            [this](const QString &text) { statusBar()->showMessage(text, 4000); });
    auto *selectionBar = new SelectionBar(m_canvas, m_document, m_toolState);
    connect(selectionBar, &SelectionBar::statusMessage, this,
            [this](const QString &text) { statusBar()->showMessage(text, 4000); });
    new TransformBar(m_canvas);
    new ShapeBar(m_canvas);
    new PuppetBar(m_canvas);
    // Rich Presence: Discord shows "Mothion", the time and the frame (nothing without an application id).
    auto *discord = new DiscordPresence(m_document, DiscordPresence::defaultApplicationId(), this);
    connect(&tools::Preferences::instance(), &tools::Preferences::changed, discord,
            [discord] { discord->setEnabled(tools::Preferences::instance().discordEnabled()); });
    // Blender, live: the Blenders that connect through the add-on, and the cels made from their scenes (see BlenderLiveLink).
    m_blenderServer = new io::BlenderLinkServer(this);
    m_blenderServer->listen();
    m_blenderLive = new BlenderLiveLink(m_document, m_blenderServer, &m_blenderCache, this);
    m_blenderCancel = new QPushButton(tr("Stop Blender"), this);
    m_blenderCancel->setFlat(true);
    m_blenderCancel->setFocusPolicy(Qt::NoFocus);
    m_blenderCancel->hide();
    statusBar()->addPermanentWidget(m_blenderCancel);
    m_blenderState = new QLabel(this);
    statusBar()->addPermanentWidget(m_blenderState);
    connect(m_blenderCancel, &QPushButton::clicked, m_blenderLive, &BlenderLiveLink::cancel);
    // The animation playing, on the timeline or in the autoplay window: what plays is not changed under it (see the link).
    m_blenderLive->setPlayingProbe([this] {
        const auto *timeline = findChild<TimelinePanel *>();
        return (timeline && timeline->player() && timeline->player()->isPlaying()) || (m_autoplay && m_autoplay->isPlaying());
    });
    auto showBlenders = [this] {
        const QList<io::BlenderSession> sessions = m_blenderServer->sessions();
        m_blenderState->setText(sessions.isEmpty() ? QString()
                                                    : tr("Blender: %1").arg(sessions.size() == 1 ? sessions.first().scene
                                                                                                 : tr("%n scene(s)", nullptr, int(sessions.size()))));
        QStringList files;
        for (const io::BlenderSession &s : sessions)
            files << QStringLiteral("%1 (%2)").arg(s.file.isEmpty() ? tr("not saved") : s.file, s.scene);
        m_blenderState->setToolTip(files.join(QLatin1Char('\n')));
    };
    for (auto signal : {&io::BlenderLinkServer::sessionConnected, &io::BlenderLinkServer::sessionUpdated,
                        &io::BlenderLinkServer::sessionClosed})
        connect(m_blenderServer, signal, this, showBlenders);
    connect(m_blenderLive, &BlenderLiveLink::status, this, [this](const QString &text) {
        m_blenderCancel->show();
        statusBar()->showMessage(text); // stays until another message comes
    });
    connect(m_blenderLive, &BlenderLiveLink::finished, this, [this](bool ok, const QString &error, int frames, bool update) {
        if (!m_blenderLive->isBusy())
            m_blenderCancel->hide();
        if (ok)
            statusBar()->showMessage(update ? tr("Blender scene updated: %n frame(s)", nullptr, frames)
                                            : tr("Blender scene imported: %n frame(s)", nullptr, frames),
                                     6000);
        else if (error.isEmpty())
            statusBar()->showMessage(tr("Blender stopped (%n frame(s) made)", nullptr, frames), 6000);
        else if (update) // an update nobody asked for just now: no window in the way
            statusBar()->showMessage(tr("Blender scene not updated: %1").arg(error.section(QLatin1Char('\n'), 0, 0)), 10000);
        else
            QMessageBox::warning(this, tr("Import from Blender"), error);
    });
    auto *viewInfo = new QLabel(this);
    statusBar()->addPermanentWidget(viewInfo);
    connect(m_canvas, &canvas::CanvasView::viewChanged, viewInfo, [viewInfo](double zoom, double rot) {
        viewInfo->setText(tr("Zoom %1%  ·  Rotation %2°").arg(qRound(zoom * 100)).arg(qRound(rot)));
    });

    connect(m_document, &document::DocumentController::historyChanged, this, &MainWindow::updateTitle);
    updateTitle();

    m_dockLayout->restore();
}

MainWindow::~MainWindow()
{
    // The children go in the order they were made, and these were made first: but the panels and the canvas read them to
    // the last (a panel restyled as it is taken apart asks for its size again). To the end of the line, so they go last.
    for (QObject *kept : std::initializer_list<QObject *>{m_toolState, m_brushes, m_colorSets, m_document}) {
        kept->setParent(nullptr);
        kept->setParent(this);
    }
}

void MainWindow::createCommandBar()
{
    // The keys of every command come from Shortcuts, by id.
    Shortcuts &keymap = Shortcuts::instance();
    auto make = [this, &keymap](IconId id, const QString &text, const QString &command, auto slot) {
        auto *a = new QAction(icon(id), text, this);
        keymap.bind(a, command);
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    m_fileActions << make(IconId::New, tr("New…"), QStringLiteral("file.new"), &MainWindow::newDocument)
                  << make(IconId::Open, tr("Open…"), QStringLiteral("file.open"), &MainWindow::open)
                  << make(IconId::Save, tr("Save"), QStringLiteral("file.save"), &MainWindow::save);
    m_saveAsAction = new QAction(tr("Save as…"), this);
    keymap.bind(m_saveAsAction, QStringLiteral("file.saveAs"));
    connect(m_saveAsAction, &QAction::triggered, this, &MainWindow::saveAs);

    // Undo/redo run on the document's History; labels ("Undo stroke") and
    // enabled state follow DocumentController::historyChanged. An edit left
    // open on the canvas (puppet warp, transform) goes back through its own
    // steps first.
    QAction *undo = new QAction(icon(IconId::Undo), tr("Undo"), this);
    QAction *redo = new QAction(icon(IconId::Redo), tr("Redo"), this);
    // Also from floating panels, which are windows of their own.
    keymap.bind(undo, QStringLiteral("edit.undo"), Qt::ApplicationShortcut);
    keymap.bind(redo, QStringLiteral("edit.redo"), Qt::ApplicationShortcut);
    connect(undo, &QAction::triggered, this, [this] {
        if (!m_canvas->undoInEdit())
            m_document->undo();
    });
    connect(redo, &QAction::triggered, this, [this] {
        if (!m_canvas->redoInEdit())
            m_document->redo();
    });
    auto syncHistory = [this, undo, redo] {
        const bool inEditUndo = m_canvas->canUndoInEdit(), inEditRedo = m_canvas->canRedoInEdit();
        undo->setEnabled(inEditUndo || m_document->canUndo());
        undo->setText(inEditUndo ? tr("Undo step") : m_document->undoText());
        redo->setEnabled(inEditRedo || m_document->canRedo());
        redo->setText(inEditRedo ? tr("Redo step") : m_document->redoText());
    };
    connect(m_document, &document::DocumentController::historyChanged, this, syncHistory);
    connect(m_canvas, &canvas::CanvasView::editStepsChanged, this, syncHistory);
    syncHistory();
    m_editActions << undo << redo;
    qApp->installEventFilter(this);

    auto *bar = new QToolBar(tr("Commands"), this);
    bar->setObjectName(QStringLiteral("toolbar.commands")); // needed by saveState()
    bar->setMovable(false);
    bar->setIconSize(QSize(20, 20));
    bar->addActions(m_fileActions);
    addToolBar(Qt::TopToolBarArea, bar);
}

void MainWindow::createCanvasArea()
{
    // View commands: on the canvas bar and in the View menu.
    auto view = [this](IconId id, const QString &text, const QString &command, auto slot) {
        auto *a = new QAction(icon(id), text, this);
        Shortcuts::instance().bind(a, command);
        connect(a, &QAction::triggered, m_canvas, slot);
        return a;
    };
    m_zoomActions << view(IconId::ZoomOut, tr("Zoom out"), QStringLiteral("view.zoomOut"), &canvas::CanvasView::zoomOut)
                  << view(IconId::Zoom, tr("Zoom in"), QStringLiteral("view.zoomIn"), &canvas::CanvasView::zoomIn)
                  << view(IconId::ZoomFit, tr("Fit to window"), QStringLiteral("view.fit"),
                          &canvas::CanvasView::fitToView)
                  << view(IconId::ZoomActual, tr("Actual size"), QStringLiteral("view.actualSize"),
                          &canvas::CanvasView::actualSize);
    m_rotateActions << view(IconId::RotateLeft, tr("Rotate left"), QStringLiteral("view.rotateLeft"),
                            &canvas::CanvasView::rotateLeft)
                    << view(IconId::RotateRight, tr("Rotate right"), QStringLiteral("view.rotateRight"),
                            &canvas::CanvasView::rotateRight)
                    << view(IconId::RotateReset, tr("Reset rotation"), QStringLiteral("view.rotateReset"),
                            &canvas::CanvasView::resetRotation);

    // Clear: enabled only when the current drawing has pixels and may be changed.
    m_clearAction = new QAction(icon(IconId::Clear), tr("Clear layer"), this);
    m_clearAction->setToolTip(tr("Clear layer: erase the current layer's drawing on this frame"));
    connect(m_clearAction, &QAction::triggered, this, [this] {
        QString reason;
        if (!m_document->clearCurrentLayer(&reason))
            statusBar()->showMessage(reason, 4000);
    });
    auto syncClear = [this] { m_clearAction->setEnabled(m_document->canClearCurrentLayer()); };
    using document::DocumentController;
    connect(m_document, &DocumentController::structureChanged, this, syncClear);
    connect(m_document, &DocumentController::currentCelChanged, this, syncClear);
    connect(m_document, &DocumentController::currentLayerChanged, this, syncClear);
    connect(m_document, &DocumentController::currentFrameChanged, this, syncClear);
    connect(m_document, &DocumentController::pixelsChanged, this, syncClear);
    connect(m_document, &DocumentController::historyChanged, this, syncClear);
    syncClear();

    // The bar sits right above the canvas, inside the central area (not a
    // movable QMainWindow toolbar): it belongs to the canvas, not the window.
    auto *bar = new QToolBar(tr("Canvas"), this);
    bar->setObjectName(QStringLiteral("toolbar.canvas"));
    bar->setIconSize(QSize(18, 18));
    bar->addActions(m_editActions);
    bar->addSeparator();
    bar->addAction(m_clearAction);
    bar->addSeparator();
    bar->addActions(m_zoomActions);
    bar->addSeparator();
    bar->addActions(m_rotateActions);

    // Snapping the pen to the axes of a perspective layer, on the right of the bar: the on/off button.
    // The layer it snaps to is chosen in the Layers panel (its "Snap to" button).
    auto *spacer = new QWidget(bar);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(spacer);
    auto *snapAction = new QAction(icon(IconId::Snap), tr("Snap to perspective"), this);
    snapAction->setCheckable(true);
    snapAction->setToolTip(tr("Snap strokes to an axis of the perspective layer chosen in the Layers panel: "
                              "the one nearest the direction drawn"));
    bar->addAction(snapAction);
    connect(snapAction, &QAction::toggled, m_toolState, &tools::ToolState::setPerspectiveSnap);
    connect(m_toolState, &tools::ToolState::perspectiveSnapChanged, this, [this, snapAction] {
        const QSignalBlocker block(snapAction);
        snapAction->setChecked(m_toolState->perspectiveSnap());
    });
    // Symmetry, beside it: on and off (its kind is chosen in the brushes' properties).
    auto *symmetryAction = new QAction(icon(IconId::Symmetry), tr("Symmetry"), this);
    symmetryAction->setObjectName(QStringLiteral("symmetryAction"));
    symmetryAction->setCheckable(true);
    symmetryAction->setToolTip(tr("Symmetry: what the brushes draw is drawn again round the axes shown on the canvas "
                                  "(drag their center or knob, or Ctrl+drag with a brush; double-click the center to "
                                  "put it back). The kind is chosen in the brush's properties."));
    bar->addAction(symmetryAction);
    connect(symmetryAction, &QAction::toggled, this, [this](bool on) {
        tools::SymmetrySettings s = m_toolState->symmetry();
        s.on = on;
        m_toolState->setSymmetry(s);
    });
    connect(m_toolState, &tools::ToolState::symmetryChanged, this, [this, symmetryAction] {
        const QSignalBlocker block(symmetryAction);
        symmetryAction->setChecked(m_toolState->symmetry().on);
    });

    auto *area = new QWidget(this);
    auto *layout = new QVBoxLayout(area);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(bar);
    layout->addWidget(m_canvas, 1);
    setCentralWidget(area);
}

void MainWindow::createMenus()
{
    QMenu *file = menuBar()->addMenu(tr("&File"));
    file->addActions(m_fileActions);
    m_recentMenu = new QMenu(tr("Open recent"), this);
    file->insertMenu(m_fileActions[2], m_recentMenu); // between Open and Save
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::fillRecentMenu);
    file->addAction(m_saveAsAction);
    file->addSeparator();
    file->addAction(tr("Open backup…"), this, &MainWindow::openBackup);
    file->addSeparator();
    file->addAction(tr("Import image…"), this, &MainWindow::importImage);
    file->addAction(tr("Import image sequence…"), this, &MainWindow::chooseSequence);
    file->addAction(tr("Import video as frames…"), this, &MainWindow::importVideo);
    file->addAction(tr("Import from Blender…"), this, &MainWindow::chooseBlenderScene);
    file->addAction(tr("Refresh from Blender"), this, &MainWindow::refreshFromBlender);
    file->addAction(tr("Import audio…"), this, &MainWindow::importAudio);
    file->addAction(tr("Import brush (.sut)…"), this, &MainWindow::importBrush);
    file->addSeparator();
    Shortcuts &keymap = Shortcuts::instance();
    keymap.bind(file->addAction(tr("Export frames…"), this, &MainWindow::exportFrames), QStringLiteral("file.export"));
    file->addAction(tr("Export video…"), this, &MainWindow::exportVideo);
    file->addSeparator();
    file->addAction(tr("Settings…"), this, &MainWindow::openSettings); // only from here: no key
    file->addSeparator();
    keymap.bind(file->addAction(tr("Quit"), this, &QWidget::close), QStringLiteral("file.quit"));

    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    edit->addActions(m_editActions);
    edit->addSeparator();
    edit->addAction(m_clearAction);
    edit->addSeparator();
    keymap.bind(edit->addAction(tr("Select all"), this,
                                [this] {
                                    if (!m_canvas->selectAllInTool()) // Correct line: the anchors of its stroke
                                        m_document->selectAll();
                                }),
                QStringLiteral("edit.selectAll"));
    keymap.bind(edit->addAction(tr("Deselect"), m_document, &document::DocumentController::clearSelection),
                QStringLiteral("edit.deselect"));
    keymap.bind(edit->addAction(tr("Invert selection"), m_document, &document::DocumentController::invertSelection),
                QStringLiteral("edit.invertSelection"));
    edit->addSeparator();
    keymap.bind(edit->addAction(tr("Cut"), this, [this] { copyPixels(true); }), QStringLiteral("edit.cut"));
    keymap.bind(edit->addAction(tr("Copy"), this, [this] { copyPixels(false); }), QStringLiteral("edit.copy"));
    keymap.bind(edit->addAction(tr("Paste"), this, &MainWindow::pastePixels), QStringLiteral("edit.paste"));
    edit->addSeparator();
    keymap.bind(edit->addAction(icon(IconId::Transform), tr("Transform"), this,
                                [this] { m_toolState->setActiveTool(tools::ToolId::Transform); }),
                QStringLiteral("edit.transform"));
    edit->addSeparator();
    QMenu *color = edit->addMenu(tr("Color"));
    color->setObjectName(QStringLiteral("colorMenu"));
    keymap.bind(color->addAction(tr("Hue/Saturation/Value…"), this, &MainWindow::adjustHueSaturation),
                QStringLiteral("edit.hueSaturation"));

    m_viewMenu = menuBar()->addMenu(tr("&View"));
    m_viewMenu->addActions(m_zoomActions);
    m_viewMenu->addSeparator();
    m_viewMenu->addActions(m_rotateActions);
    m_viewMenu->addSeparator();
    // What is drawn out of the scene's frame (the canvas has no end): as inside, fainter, or hidden.
    {
        QMenu *outside = m_viewMenu->addMenu(tr("Outside the scene"));
        auto *choices = new QActionGroup(outside);
        for (const int percent : {100, 75, 50, 25, 0}) {
            QAction *choice = outside->addAction(percent == 100 ? tr("Shown")
                                                 : percent == 0 ? tr("Hidden")
                                                                : tr("%1% opacity").arg(percent));
            choice->setCheckable(true);
            choice->setData(percent);
            choices->addAction(choice);
            connect(choice, &QAction::triggered, this,
                    [percent] { tools::Preferences::instance().setOutsideScenePercent(percent); });
        }
        auto sync = [choices] {
            for (QAction *choice : choices->actions())
                choice->setChecked(choice->data().toInt() == tools::Preferences::instance().outsideScenePercent());
        };
        sync();
        connect(&tools::Preferences::instance(), &tools::Preferences::changed, choices, sync);
    }
    m_viewMenu->addSeparator();
    QAction *debug = m_viewMenu->addAction(tr("Input debug overlay"));
    debug->setCheckable(true);
    keymap.bind(debug, QStringLiteral("view.debugOverlay"), Qt::ApplicationShortcut); // also from a floating panel
    connect(debug, &QAction::toggled, m_canvas, &canvas::CanvasView::setDebugOverlayVisible);

    QMenu *animation = menuBar()->addMenu(tr("&Animation"));
    animation->addAction(tr("Autoplay"), this, [this] {
        if (!m_autoplay) {
            m_autoplay = new AutoplayWindow(m_document, m_audioPlayer, this);
            m_autoplay->setAttribute(Qt::WA_DeleteOnClose); // closed: made again, playing, next time
        }
        m_autoplay->show();
        m_autoplay->raise();
        m_autoplay->activateWindow();
    });
    // A spacing chart (a mark for each frame, drawn in order on a vector layer) becomes a trajectory; its path is then shown.
    animation->addAction(tr("Trajectory from spacing marks"), this, [this] {
        QString reason;
        if (m_document->trajectoryFromMarks(&reason))
            m_toolState->setTrajectoryMode(true);
        else
            statusBar()->showMessage(reason, 5000);
    })->setToolTip(tr("Each stroke of the current vector layer, in the order drawn, is one frame: a trajectory with a key "
                      "for each, from the current frame"));
    animation->addSeparator();
    // One frame back or on along the timeline, from anywhere in the window
    // (text and number fields keep their keys); stops at the ends.
    auto step = [this](int by) {
        m_document->setCurrentFrame(
            std::clamp(m_document->currentFrame() + by, 0, m_document->document().frameCount() - 1));
        m_audioPlayer->scrub(m_document->currentFrame()); // the sound of the slot stepped to
    };
    keymap.bind(animation->addAction(tr("Previous time slot"), this, [step] { step(-1); }),
                QStringLiteral("anim.previousSlot"));
    keymap.bind(animation->addAction(tr("Next time slot"), this, [step] { step(+1); }),
                QStringLiteral("anim.nextSlot"));
    // Over holds and empty slots, to where the current cel's frames start.
    keymap.bind(animation->addAction(tr("Previous frame"), this, [this] { m_document->stepToFrame(-1); }),
                QStringLiteral("anim.previousFrame"));
    keymap.bind(animation->addAction(tr("Next frame"), this, [this] { m_document->stepToFrame(+1); }),
                QStringLiteral("anim.nextFrame"));
    animation->addSeparator();
    // Markers: names on the timeline to find one's way in a long scene.
    keymap.bind(animation->addAction(tr("Add or remove marker"), m_document, &document::DocumentController::toggleMarker),
                QStringLiteral("anim.toggleMarker"));
    keymap.bind(animation->addAction(tr("Previous marker"), this, [this] { m_document->goToMarker(-1); }),
                QStringLiteral("anim.previousMarker"));
    keymap.bind(animation->addAction(tr("Next marker"), this, [this] { m_document->goToMarker(+1); }),
                QStringLiteral("anim.nextMarker"));
    animation->addSeparator();
    // The hold of the frame at the current point, one frame longer or shorter;
    // the frames after it move along.
    animation->addAction(tr("Tween frames…"), this, &MainWindow::tweenFrames);
    animation->addAction(tr("Scene length…"), this, &MainWindow::sceneLength);
    animation->addSeparator();
    QAction *longer = animation->addAction(tr("Lengthen frame"), this, [this] { m_document->changeCurrentHold(+1); });
    keymap.bind(longer, QStringLiteral("anim.lengthen"));
    QAction *shorter = animation->addAction(tr("Shorten frame"), this, [this] { m_document->changeCurrentHold(-1); });
    keymap.bind(shorter, QStringLiteral("anim.shorten"));

    QMenu *window = menuBar()->addMenu(tr("&Window"));
    for (PanelDock *dock : m_dockLayout->docks())
        window->addAction(dock->toggleViewAction());
    window->addSeparator();
    window->addAction(tr("Compositing"), this, [this] {
        if (!m_compositing) {
            m_compositing = new CompositingWindow(m_document, this);
            m_compositing->showMaximized(); // full screen by default; it can be restored smaller
        } else {
            m_compositing->show();
        }
        m_compositing->refresh();
        m_compositing->raise();
        m_compositing->activateWindow();
    });
    window->addAction(tr("Reset default layout"), m_dockLayout, &DockLayout::resetToDefault);

    // For a bug report: where the log and the crash reports are.
    QMenu *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("Open the logs folder"), this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(diagnostics::logDirectory()));
    });
    help->addAction(tr("Open the crash reports folder"), this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(diagnostics::crashDirectory()));
    });
}

namespace {

// Our own copies also say where the pixels were, to paste them in place.
const QString kPixelsMime = QStringLiteral("application/x-mothion-pixels");

} // namespace

void MainWindow::copyPixels(bool cut)
{
    // With the Layers panel's rows in focus, Ctrl+C and Ctrl+X take layers.
    if (auto *layers = findChild<LayersPanel *>(); layers && layers->hasRowFocus()) {
        if (cut)
            layers->cutLayers();
        else
            layers->copyLayers();
        return;
    }
    QString reason;
    QPoint origin;
    const QImage image = m_document->copyPixels(&origin, &reason);
    if (image.isNull()) {
        statusBar()->showMessage(reason, 4000);
        return;
    }
    auto *mime = new QMimeData;
    mime->setImageData(image);
    QByteArray ours;
    QDataStream out(&ours, QIODevice::WriteOnly);
    out << origin << image;
    mime->setData(kPixelsMime, ours);
    QGuiApplication::clipboard()->setMimeData(mime);
    m_vectorCopy = m_document->copiedStrokes().empty() ? QByteArray() : ours; // pasting that copy on a vector layer: strokes
    if (!cut)
        return;
    const bool erased = m_document->hasSelection() ? m_document->eraseSelection(&reason)
                                                   : m_document->clearCurrentLayer(&reason);
    if (!erased)
        statusBar()->showMessage(tr("Copied, not cut: %1").arg(reason), 4000);
}

void MainWindow::adjustHueSaturation()
{
    if (m_hueSaturation) { // open already
        m_hueSaturation->raise();
        m_hueSaturation->activateWindow();
        return;
    }
    QString reason;
    if (!m_document->beginColorAdjust(&reason)) {
        statusBar()->showMessage(reason.isEmpty() ? tr("The current layer cannot be changed now") : reason, 4000);
        return;
    }
    // Not modal (the window behind would be dimmed, its colors not seen as they are): what interrupts the change on
    // the canvas (another frame, a stroke, an undo) closes it.
    auto *dialog = new HueSaturationDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_hueSaturation = dialog;
    connect(dialog, &HueSaturationDialog::changed, m_document, &document::DocumentController::previewColorAdjust);
    connect(dialog, &QDialog::finished, this,
            [this](int result) { m_document->finishColorAdjust(result == QDialog::Accepted); });
    connect(m_document, &document::DocumentController::colorAdjustFinished, dialog, [dialog] {
        if (dialog->isVisible())
            dialog->reject();
    });
    dialog->show();
}

void MainWindow::pastePixels()
{
    if (auto *layers = findChild<LayersPanel *>(); layers && layers->hasRowFocus() && m_document->hasCopiedLayers()) {
        layers->pasteLayers(false);
        return;
    }
    const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
    QImage image;
    std::optional<QPoint> origin;
    if (mime && mime->hasFormat(kPixelsMime)) {
        QDataStream in(mime->data(kPixelsMime));
        QPoint at;
        in >> at >> image;
        if (in.status() == QDataStream::Ok)
            origin = at;
    }
    if (image.isNull() && mime && mime->hasImage())
        image = qvariant_cast<QImage>(mime->imageData()); // from another app: centered
    // The paste floats in the Transform tool, so it can be moved at once (it would otherwise land on the pixels it was
    // copied from). A copy of a vector layer's strokes goes onto a vector layer as strokes.
    const bool strokes = mime && !m_vectorCopy.isEmpty() && mime->hasFormat(kPixelsMime)
                         && mime->data(kPixelsMime) == m_vectorCopy && m_document->currentLayerIsVector();
    QString reason;
    if (!m_document->beginFloatingPaste(image, origin, strokes ? &m_document->copiedStrokes() : nullptr, &reason))
        statusBar()->showMessage(reason.isEmpty() ? tr("Nothing to paste") : reason, 4000);
}

void MainWindow::importImage()
{
    QStringList patterns;
    for (const QByteArray &format : QImageReader::supportedImageFormats())
        patterns << QStringLiteral("*.") + QString::fromLatin1(format);
    const QString file = QFileDialog::getOpenFileName(this, tr("Import image"), QString(),
                                                      tr("Images (%1)").arg(patterns.join(QLatin1Char(' '))));
    if (file.isEmpty())
        return;
    QImageReader reader(file);
    reader.setAutoTransform(true); // photos: apply their EXIF orientation
    const QImage image = reader.read();
    if (image.isNull()) {
        QMessageBox::warning(this, tr("Import image"),
                             tr("Cannot read %1: %2").arg(QFileInfo(file).fileName(), reader.errorString()));
        return;
    }
    m_document->importImage(image, QFileInfo(file).completeBaseName());
    statusBar()->showMessage(tr("Image imported: %1").arg(QFileInfo(file).fileName()), 4000);
}

namespace {

QStringList imagePatterns()
{
    QStringList patterns;
    for (const QByteArray &format : QImageReader::supportedImageFormats())
        patterns << QStringLiteral("*.") + QString::fromLatin1(format);
    return patterns;
}

// A name for the cel of a sequence: the first file's, without the number that counts the frames
// ("walk_001" -> "walk").
QString sequenceName(const QString &firstFile)
{
    QString name = QFileInfo(firstFile).completeBaseName();
    while (!name.isEmpty() && (name.back().isDigit() || name.back() == QLatin1Char('_') || name.back() == QLatin1Char('-')
                               || name.back() == QLatin1Char('.') || name.back() == QLatin1Char(' ')))
        name.chop(1);
    return name.isEmpty() ? QFileInfo(firstFile).completeBaseName() : name;
}

// Name order with numbers as numbers (frame2 before frame10), without case. Written out rather than left to
// QCollator, whose numeric mode depends on the locale (in the "C" one it does nothing).
bool naturalLess(const QString &a, const QString &b)
{
    qsizetype i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i].isDigit() && b[j].isDigit()) {
            qsizetype ie = i, je = j;
            while (ie < a.size() && a[ie].isDigit())
                ++ie;
            while (je < b.size() && b[je].isDigit())
                ++je;
            QStringView x = QStringView(a).mid(i, ie - i), y = QStringView(b).mid(j, je - j);
            while (x.size() > 1 && x.front() == QLatin1Char('0'))
                x = x.mid(1);
            while (y.size() > 1 && y.front() == QLatin1Char('0'))
                y = y.mid(1);
            if (x.size() != y.size()) // more digits, a bigger number
                return x.size() < y.size();
            if (const int c = x.compare(y))
                return c < 0;
            i = ie;
            j = je;
        } else {
            const QChar x = a[i].toCaseFolded(), y = b[j].toCaseFolded();
            if (x != y)
                return x < y;
            ++i;
            ++j;
        }
    }
    return (a.size() - i) < (b.size() - j); // the shorter one first
}

} // namespace

int MainWindow::importSequenceFiles(QStringList files, const QString &name, int startFrame, int hold, bool scaleUp)
{
    // In name order, numbers as numbers (frame2 before frame10).
    std::stable_sort(files.begin(), files.end(), [](const QString &a, const QString &b) {
        return naturalLess(QFileInfo(a).fileName(), QFileInfo(b).fileName());
    });
    // Reading and adding take a while for a long sequence: a progress bar (shown only if it does), which
    // keeps the window answering, and a Cancel while nothing has been added yet.
    const int total = int(files.size());
    QProgressDialog progress(tr("Reading images…"), tr("Cancel"), 0, 2 * total, this);
    progress.setWindowTitle(tr("Import image sequence"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);
    // Read on all the cores (decoding is the slow part); each image is also made ready for the document
    // there: in its pixel format, and scaled down to fit. This thread keeps the progress and the window.
    const int fitWidth = m_document->document().width(), fitHeight = m_document->document().height();
    std::vector<QImage> loaded;
    loaded.resize(std::size_t(total));
    std::atomic<int> done{0};
    std::atomic<bool> cancelled{false};
    std::thread readers([&] {
        parallelFor(total, [&](int i) {
            QImageReader reader(files[i]);
            reader.setAutoTransform(true);
            QImage image = reader.read();
            if (!image.isNull()) {
                image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                if (image.width() > fitWidth || image.height() > fitHeight
                    || (scaleUp && image.width() < fitWidth && image.height() < fitHeight))
                    image = image.scaled(fitWidth, fitHeight, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
            loaded[std::size_t(i)] = std::move(image);
            ++done;
        }, &cancelled);
    });
    while (done.load() < total && !cancelled.load()) {
        progress.setValue(done.load());
        if (progress.wasCanceled())
            cancelled = true;
        QCoreApplication::processEvents();
        QThread::msleep(10);
    }
    readers.join();
    if (cancelled.load())
        return 0;
    QList<QImage> images;
    QStringList unreadable;
    for (int i = 0; i < total; ++i) {
        if (loaded[std::size_t(i)].isNull())
            unreadable << QFileInfo(files[i]).fileName();
        else
            images << loaded[std::size_t(i)];
    }
    progress.setLabelText(tr("Adding frames…"));
    progress.setCancelButton(nullptr); // the document is being changed: no way back from here
    progress.setValue(total);
    if (!unreadable.isEmpty())
        statusBar()->showMessage(tr("Skipped, cannot be read: %1").arg(unreadable.join(QStringLiteral(", "))), 6000);
    const int imported = m_document->importImageSequence(
        images, name.isEmpty() ? tr("Sequence") : name, startFrame, hold,
        [&progress, total](int added) { progress.setValue(total + added); });
    progress.setValue(2 * total);
    if (imported > 0 && unreadable.isEmpty())
        statusBar()->showMessage(tr("%n image(s) imported", nullptr, imported), 4000);
    return imported;
}

bool MainWindow::blenderImportRunning() const
{
    return m_blenderLive && m_blenderLive->isBusy();
}

bool MainWindow::startBlenderImport(int sessionId, int startFrame)
{
    if (blenderImportRunning()) {
        statusBar()->showMessage(tr("A Blender scene is already being brought in"), 4000);
        return false;
    }
    m_blenderCancel->show();
    const bool started = m_blenderLive->import(sessionId, startFrame, m_document->currentFrame());
    if (!m_blenderLive->isBusy())
        m_blenderCancel->hide();
    return started;
}

void MainWindow::chooseBlenderScene()
{
    BlenderSessionDialog dialog(m_blenderServer, m_document->currentFrame(), this);
    dialog.setFirstNumber(m_document->document().firstFrameNumber());
    if (dialog.exec() != QDialog::Accepted || dialog.sessionId() == 0)
        return;
    startBlenderImport(dialog.sessionId(), dialog.startFrame());
}

void MainWindow::refreshFromBlender()
{
    const doc::CelId cel = m_document->currentCel();
    const doc::Cel *c = m_document->document().cel(cel);
    if (!c || !c->blenderLink()) {
        statusBar()->showMessage(tr("The current cel does not come from a Blender scene"), 5000);
        return;
    }
    if (!m_blenderLive->update(cel))
        statusBar()->showMessage(tr("The Blender that has this scene open is not connected"), 6000);
}

void MainWindow::importSequence(QStringList files, const QString &name)
{
    if (files.isEmpty()) {
        QMessageBox::information(this, tr("Import image sequence"), tr("There are no images to import."));
        return;
    }
    ImportSequenceDialog dialog(int(files.size()), m_document->currentFrame(), m_document->document().frameCount(),
                                this);
    dialog.setFirstNumber(m_document->document().firstFrameNumber());
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (importSequenceFiles(files, name, dialog.startFrame(), dialog.hold()) == 0)
        QMessageBox::warning(this, tr("Import image sequence"), tr("None of the files could be read as an image."));
}

void MainWindow::importVideo()
{
    const QString title = tr("Import video as frames");
    if (io::findFfmpeg().isEmpty()) {
        QMessageBox::warning(this, title, tr("ffmpeg was not found: it reads the video. Install it, or put it next to "
                                             "Mothion."));
        return;
    }
    const QString file = QFileDialog::getOpenFileName(
        this, title, QString(), tr("Videos (%1);;All files (*)").arg(io::videoPatterns().join(QLatin1Char(' '))));
    if (file.isEmpty())
        return;
    QString error;
    const io::VideoInfo info = io::probeVideo(file, &error);
    if (!error.isEmpty()) {
        QMessageBox::warning(this, title, tr("Cannot read %1: %2").arg(QFileInfo(file).fileName(), error));
        return;
    }
    // The frame rate (and so how many pictures), where it starts and the frames per picture.
    const double sceneFps = m_document->document().frameRate().fps();
    ImportSequenceDialog dialog(io::videoFrameCount(info, sceneFps), m_document->currentFrame(),
                                m_document->document().frameCount(), this);
    dialog.setFirstNumber(m_document->document().firstFrameNumber());
    dialog.setWindowTitle(title);
    dialog.offerFrameRates(sceneFps, info.fps, info.duration);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QTemporaryDir folder; // the pictures, until they are in the document
    if (!folder.isValid()) {
        QMessageBox::warning(this, title, tr("Cannot make a temporary folder for the pictures"));
        return;
    }
    QProgressDialog progress(tr("Taking the frames out of the video…"), tr("Cancel"), 0, 1000, this);
    progress.setWindowTitle(title);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(300);
    const QStringList frames = io::extractVideoFrames(file, folder.path(), dialog.frameRate(), [&](double done, double total) {
        if (total > 0)
            progress.setValue(int(1000 * done / total));
        QCoreApplication::processEvents();
        return !progress.wasCanceled();
    }, &error);
    progress.reset();
    if (frames.isEmpty()) {
        if (!error.isEmpty())
            QMessageBox::warning(this, title, tr("Cannot read %1: %2").arg(QFileInfo(file).fileName(), error));
        return;
    }
    // At their own size, made smaller only if bigger than the page; each picture a frame of its own.
    if (importSequenceFiles(frames, QFileInfo(file).completeBaseName(), dialog.startFrame(), dialog.hold()) == 0)
        QMessageBox::warning(this, title, tr("None of the video's frames could be read."));
}

QStringList MainWindow::imageFilesIn(const QString &folder)
{
    QStringList files;
    for (const QFileInfo &info : QDir(folder).entryInfoList(imagePatterns(), QDir::Files | QDir::Readable))
        files << info.absoluteFilePath();
    return files;
}

void MainWindow::chooseSequence()
{
    // One dialog for both: select the images (Ctrl or Shift for several), or go into a folder and take it whole.
    QFileDialog dialog(this, tr("Import image sequence"));
    dialog.setOption(QFileDialog::DontUseNativeDialog); // the extra button is not possible in a native one
    dialog.setFileMode(QFileDialog::ExistingFiles);
    dialog.setNameFilter(tr("Images (%1)").arg(imagePatterns().join(QLatin1Char(' '))));
    bool wholeFolder = false;
    if (auto *buttons = dialog.findChild<QDialogButtonBox *>()) {
        auto *folder = buttons->addButton(tr("Use this folder"), QDialogButtonBox::ActionRole);
        folder->setToolTip(tr("Import every image of the folder shown"));
        connect(folder, &QPushButton::clicked, &dialog, [&dialog, &wholeFolder] {
            wholeFolder = true;
            static_cast<QDialog &>(dialog).done(QDialog::Accepted);
        });
    }
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (wholeFolder) {
        const QDir folder = dialog.directory();
        importSequence(imageFilesIn(folder.absolutePath()), folder.dirName());
        return;
    }
    const QStringList files = dialog.selectedFiles();
    if (!files.isEmpty())
        importSequence(files, sequenceName(files.first()));
}

void MainWindow::importAudio()
{
    const QString file = QFileDialog::getOpenFileName(
        this, tr("Import audio"), QString(),
        tr("Audio (*.mp3 *.wav *.ogg *.oga *.flac *.m4a *.aac *.opus *.wma);;All files (*)"));
    if (file.isEmpty())
        return;
    QString reason;
    if (!m_document->importAudio(file, &reason)) {
        QMessageBox::warning(this, tr("Import audio"), reason);
        return;
    }
    statusBar()->showMessage(tr("Audio imported: %1").arg(QFileInfo(file).fileName()), 4000);
}

void MainWindow::importBrush()
{
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Import brush"), QString(),
                                                            tr("Clip Studio Paint sub tools (*.sut)"));
    for (const QString &file : files) {
        QString error;
        QStringList warnings;
        // Into the brush category shown (the one used last when another tool is active).
        if (!m_brushes->importSut(file, m_toolState->brushTool(), &error, &warnings)) {
            QMessageBox::warning(this, tr("Import brush"), error);
            continue;
        }
        if (warnings.isEmpty())
            statusBar()->showMessage(tr("Brush imported into %1: %2")
                                         .arg(tools::ToolState::displayName(m_toolState->brushTool()),
                                              QFileInfo(file).completeBaseName()),
                                     4000);
        else
            QMessageBox::information(this, tr("Import brush"),
                                     tr("%1 imported. Not reproduced yet:\n• %2")
                                         .arg(QFileInfo(file).completeBaseName(),
                                              warnings.join(QStringLiteral("\n• "))));
    }
}

// --- project files ---------------------------------------------------------------

namespace {

const QString kProjectDirKey = QStringLiteral("paths/projects");

QString projectFilter()
{
    return MainWindow::tr("Mothion projects (*.%1)").arg(QLatin1String(io::kProjectSuffix));
}

// Opening: projects saved under the old name too.
QString openProjectFilter()
{
    return MainWindow::tr("Mothion projects (*.%1 *.%2)")
        .arg(QLatin1String(io::kProjectSuffix), QLatin1String(io::kOldProjectSuffix));
}

QString projectDirectory()
{
    return QSettings().value(kProjectDirKey).toString();
}

void rememberProjectDirectory(const QString &file)
{
    QSettings().setValue(kProjectDirKey, QFileInfo(file).absolutePath());
}

const QString kRecentFilesKey = QStringLiteral("recent/projects");

// Most recent first.
QStringList recentFiles()
{
    return QSettings().value(kRecentFilesKey).toStringList();
}

void setRecentFiles(const QStringList &files)
{
    QSettings().setValue(kRecentFilesKey, files);
}

// `path` goes to the top of the list (or is taken off it).
void rememberRecentFile(const QString &path)
{
    QStringList files = recentFiles();
    files.removeAll(path);
    files.prepend(path);
    while (files.size() > tools::Preferences::instance().recentLimit())
        files.removeLast();
    setRecentFiles(files);
}

void forgetRecentFile(const QString &path)
{
    QStringList files = recentFiles();
    files.removeAll(path);
    setRecentFiles(files);
}

} // namespace

void MainWindow::openSettings()
{
    SettingsDialog dialog(this);
    connect(&dialog, &SettingsDialog::recentListCleared, this, [] { setRecentFiles({}); });
    dialog.exec();
}

void MainWindow::newDocument()
{
    NewProjectDialog dialog(this); // the size and the rest, asked before the work in progress is put away
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (!maybeSave())
        return;
    discardAutosave();
    m_document->newDocument(dialog.pageWidth(), dialog.pageHeight(), dialog.frameRate(), dialog.frames(),
                            dialog.paper());
    m_filePath.clear();
    updateTitle();
}

void MainWindow::open()
{
    if (!maybeSave())
        return;
    const QString file =
        QFileDialog::getOpenFileName(this, tr("Open project"), projectDirectory(), openProjectFilter());
    if (!file.isEmpty())
        openFile(file);
}

void MainWindow::openRecent(const QString &path)
{
    if (!maybeSave())
        return;
    if (!openFile(path))
        forgetRecentFile(path); // gone or unreadable: no use keeping it
}

void MainWindow::fillRecentMenu()
{
    m_recentMenu->clear();
    QStringList files = recentFiles();
    const qsizetype before = files.size();
    files.removeIf([](const QString &file) { return !QFileInfo::exists(file); });
    if (files.size() != before)
        setRecentFiles(files);
    while (files.size() > tools::Preferences::instance().recentLimit()) // the limit was lowered
        files.removeLast();
    for (const QString &file : std::as_const(files)) {
        QAction *action = m_recentMenu->addAction(QFileInfo(file).fileName());
        action->setToolTip(QDir::toNativeSeparators(file));
        action->setStatusTip(QDir::toNativeSeparators(file));
        connect(action, &QAction::triggered, this, [this, file] { openRecent(file); });
    }
    if (files.isEmpty()) {
        m_recentMenu->addAction(tr("No recent projects"))->setEnabled(false);
        return;
    }
    m_recentMenu->addSeparator();
    m_recentMenu->addAction(tr("Clear list"), this, [] { setRecentFiles({}); });
}

bool MainWindow::openFile(const QString &path)
{
    QString error;
    std::unique_ptr<doc::Document> loaded = io::loadProject(path, &error);
    if (!loaded) {
        QMessageBox::warning(this, tr("Open project"), error);
        return false;
    }
    discardAutosave(); // what the project was before
    m_document->replaceDocument(std::move(loaded));
    m_filePath = QFileInfo(path).absoluteFilePath();
    m_autosaveDirty = false;
    diagnostics::setProjectPath(m_filePath);
    diagnostics::note(QStringLiteral("Opened %1").arg(m_filePath));
    rememberProjectDirectory(m_filePath);
    rememberRecentFile(m_filePath);
    updateTitle();
    statusBar()->showMessage(tr("Opened %1").arg(QFileInfo(path).fileName()), 4000);
    return true;
}

void MainWindow::applyAutosaveInterval()
{
    const int minutes = tools::Preferences::instance().autosaveMinutes();
    if (minutes <= 0) {
        m_autosaveTimer->stop();
        return;
    }
    m_autosaveTimer->start(minutes * 60 * 1000);
}

void MainWindow::autosaveTick()
{
    if (!m_autosaveDirty || !m_document->isModified())
        return;
    // Not in the middle of a stroke, nor while the pen or the keys are busy: a copy of a big project takes a moment.
    // After a minute of waiting it is made anyway.
    constexpr int kPauseMs = 1500, kMaxWaits = 60;
    if ((m_document->isPainting() || m_lastInput.elapsed() < kPauseMs) && m_autosaveWaits < kMaxWaits) {
        ++m_autosaveWaits;
        QTimer::singleShot(1000, this, &MainWindow::autosaveTick);
        return;
    }
    m_autosaveWaits = 0;
    autosaveNow();
}

bool MainWindow::autosaveNow()
{
    if (!m_autosaveDirty || !m_document->isModified() || m_document->isPainting())
        return false;
    QString error;
    if (!io::autosave::write(m_document->document(), m_filePath, &error)) {
        diagnostics::note(QStringLiteral("Autosave failed: %1").arg(error));
        return false;
    }
    m_autosaveDirty = false;
    diagnostics::note(QStringLiteral("Autosaved %1").arg(m_filePath.isEmpty() ? QStringLiteral("(untitled)") : m_filePath));
    return true;
}

// The copy of the project in the window, if the project is one that was worked on: a pristine untitled project
// leaves alone the copy of an earlier run, which may still be waiting to be recovered.
void MainWindow::discardAutosave()
{
    if (!m_filePath.isEmpty() || m_document->isModified())
        io::autosave::retire(m_filePath);
    m_autosaveDirty = false;
}

void MainWindow::checkRecovery()
{
    io::autosave::prune(); // the copies over the limits (too many, too old) go
    QList<io::autosave::Entry> entries = io::autosave::all();
    std::reverse(entries.begin(), entries.end()); // the latest first
    for (const io::autosave::Entry &entry : std::as_const(entries)) {
        if (io::autosave::isStale(entry)) {
            io::autosave::retire(entry.projectPath);
            continue;
        }
        QString text = tr("Mothion found unsaved work on “%1”, kept at %2.")
                           .arg(entry.name, QLocale().toString(entry.when, QLocale::ShortFormat));
        if (const QFileInfo project(entry.projectPath); !entry.projectPath.isEmpty() && project.exists())
            text += tr("\nThe project file was last saved at %1.")
                        .arg(QLocale().toString(project.lastModified(), QLocale::ShortFormat));
        text += tr("\n\nRecover it? You can then save it over the project, or elsewhere. The last copies stay in "
                   "File > Open backup for a week, whatever you choose.");
        QMessageBox box(QMessageBox::Question, tr("Recover unsaved work"), text, QMessageBox::NoButton, this);
        QPushButton *recover = box.addButton(tr("Recover"), QMessageBox::AcceptRole);
        QPushButton *discard = box.addButton(tr("Discard"), QMessageBox::DestructiveRole);
        box.addButton(tr("Later"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() == discard) {
            io::autosave::retire(entry.projectPath);
        } else if (box.clickedButton() == recover) {
            QString error;
            std::unique_ptr<doc::Document> loaded = io::loadProject(entry.file, &error);
            if (!loaded) {
                QMessageBox::warning(this, tr("Recover unsaved work"), error);
                continue;
            }
            m_document->replaceDocument(std::move(loaded));
            m_filePath = entry.projectPath;
            diagnostics::setProjectPath(m_filePath);
            diagnostics::note(QStringLiteral("Recovered the autosave of %1").arg(entry.name));
            m_document->markUnsaved(); // it is not what the project's file holds
            m_autosaveDirty = true;    // the copy goes on being kept
            updateTitle();
            return; // one project fits the window; the others wait for the next start
        }
    }
}

bool MainWindow::openBackupCopy(const io::autosave::Entry &entry)
{
    QString error;
    std::unique_ptr<doc::Document> loaded = io::loadProject(entry.file, &error);
    if (!loaded) {
        QMessageBox::warning(this, tr("Open backup"), error);
        return false;
    }
    discardAutosave(); // the copies of what was in the window are kept as backups
    m_document->replaceDocument(std::move(loaded));
    m_filePath.clear(); // never over the project the copy came from: Save asks for a name
    diagnostics::setProjectPath(QString());
    diagnostics::note(QStringLiteral("Opened a backup of %1 made at %2")
                          .arg(entry.name, entry.when.toString(Qt::ISODate)));
    m_document->markUnsaved();
    m_autosaveDirty = true; // and it is kept like any work not saved
    updateTitle();
    return true;
}

void MainWindow::openBackup()
{
    BackupDialog dialog(io::autosave::backups(), this);
    if (dialog.exec() != QDialog::Accepted || dialog.selected().file.isEmpty())
        return;
    if (!maybeSave())
        return;
    openBackupCopy(dialog.selected());
}

void MainWindow::checkPreviousCrash()
{
    const diagnostics::PreviousCrash crash = diagnostics::takePreviousCrash();
    if (!crash.happened)
        return;
    QString text = (crash.hang ? tr("Mothion stopped responding the last time it ran, and was closed.")
                               : tr("Mothion closed unexpectedly the last time it ran."))
                   + tr("\n\nThe report is in:\n%1\n\nThe log is in:\n%2")
                       .arg(crash.report.isEmpty() ? diagnostics::crashDirectory() : crash.report, diagnostics::logDirectory());
    if (!crash.backup.isEmpty())
        text += tr("\n\nA copy of your project was saved:\n%1").arg(crash.backup);
    else if (!crash.hang)
        text += tr("\n\nNo copy of the project could be saved.");
    text += tr("\n\nIf you report the problem, please send the report and the log.");
    QMessageBox box(QMessageBox::Warning, crash.hang ? tr("Mothion stopped responding") : tr("Mothion crashed"), text, QMessageBox::Close, this);
    QPushButton *folder = box.addButton(tr("Open the folder"), QMessageBox::ActionRole);
    QPushButton *open = crash.backup.isEmpty() ? nullptr : box.addButton(tr("Open the copy"), QMessageBox::AcceptRole);
    box.exec();
    if (box.clickedButton() == folder)
        QDesktopServices::openUrl(QUrl::fromLocalFile(diagnostics::crashDirectory()));
    else if (open && box.clickedButton() == open)
        openFile(crash.backup);
}

bool MainWindow::save()
{
    return m_filePath.isEmpty() ? saveAs() : saveTo(m_filePath);
}

bool MainWindow::saveAs()
{
    const QString start = m_filePath.isEmpty()
        ? QDir(projectDirectory()).filePath(tr("Untitled") + QLatin1Char('.') + QLatin1String(io::kProjectSuffix))
        : m_filePath;
    QString file = QFileDialog::getSaveFileName(this, tr("Save project"), start, projectFilter());
    if (file.isEmpty())
        return false;
    if (QFileInfo(file).suffix() != QLatin1String(io::kProjectSuffix))
        file += QLatin1Char('.') + QLatin1String(io::kProjectSuffix);
    return saveTo(file);
}

bool MainWindow::saveTo(const QString &path)
{
    m_document->finishEdits(); // an open puppet warp goes into the file
    m_document->dropUnusedRoom(); // the frames the cursor went to, with nothing in them, are not part of the file
    QString error;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool saved = io::saveProject(m_document->document(), path, &error);
    QApplication::restoreOverrideCursor();
    if (!saved) {
        QMessageBox::critical(this, tr("Save project"), error);
        return false;
    }
    io::autosave::retire(m_filePath); // the copy of what it was before (a project saved for the first time: untitled)
    m_filePath = QFileInfo(path).absoluteFilePath();
    io::autosave::retire(m_filePath);
    m_autosaveDirty = false;
    diagnostics::setProjectPath(m_filePath);
    diagnostics::note(QStringLiteral("Saved %1").arg(m_filePath));
    rememberProjectDirectory(m_filePath);
    rememberRecentFile(m_filePath);
    m_document->markSaved();
    updateTitle();
    statusBar()->showMessage(tr("Saved %1").arg(QFileInfo(path).fileName()), 4000);
    return true;
}

bool MainWindow::maybeSave()
{
    m_document->finishEdits();
    if (!m_document->isModified())
        return true;
    const QString name = m_filePath.isEmpty() ? tr("Untitled") : QFileInfo(m_filePath).fileName();
    const auto answer = QMessageBox::warning(this, tr("Unsaved changes"),
                                             tr("Save the changes to %1 before closing it?").arg(name),
                                             QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
                                             QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save();
    return answer == QMessageBox::Discard;
}

void MainWindow::updateTitle()
{
    const QString name = m_filePath.isEmpty() ? tr("Untitled") : QFileInfo(m_filePath).completeBaseName();
    setWindowTitle(name + QStringLiteral("[*] — Mothion"));
    setWindowModified(m_document->isModified());
}

void MainWindow::exportFrames()
{
    if (m_compositing)
        m_compositing->commit(); // edits made a moment ago are in the project
    m_document->finishEdits();
    const doc::Document &d = m_document->document();
    const QString name = m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).completeBaseName();
    ExportDialog dialog(m_document->currentFrame(), d.frameCount(), name, !d.compositing().nodes.empty(), this);
    dialog.setFirstNumber(d.firstFrameNumber());
    dialog.setPlayRange(m_document->playRangeFirst(), m_document->playRangeLast());
    if (dialog.exec() != QDialog::Accepted)
        return;

    QString error;
    bool done = false;
    const QString file = dialog.path();
    if (!dialog.isSequence()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        done = io::exportFrame(d, dialog.firstFrame(), file, dialog.options(), &error);
        QApplication::restoreOverrideCursor();
    } else {
        const int total = dialog.lastFrame() - dialog.firstFrame() + 1;
        QProgressDialog progress(tr("Exporting frames…"), tr("Cancel"), 0, total, this);
        progress.setWindowModality(Qt::WindowModal);
        progress.setMinimumDuration(500);
        done = io::exportSequence(d, dialog.firstFrame(), dialog.lastFrame(), file, dialog.options(),
                                  [&progress](int count, int) {
                                      progress.setValue(count);
                                      return !progress.wasCanceled();
                                  },
                                  &error);
        done = done && !progress.wasCanceled();
        if (progress.wasCanceled() && error.isEmpty()) {
            statusBar()->showMessage(tr("Export cancelled"), 4000);
            return;
        }
    }
    if (!done) {
        QMessageBox::critical(this, tr("Export frames"), error);
        return;
    }
    statusBar()->showMessage(dialog.isSequence()
                                 ? tr("Exported %1 frames to %2").arg(dialog.lastFrame() - dialog.firstFrame() + 1)
                                       .arg(QFileInfo(file).absolutePath())
                                 : tr("Exported %1").arg(QFileInfo(file).fileName()),
                             4000);
}

void MainWindow::sceneLength()
{
    // The scene's length is from its From to its To (the Timeline's): changing it moves the To.
    const doc::Document &d = m_document->document();
    const double fps = d.frameRate().fps();
    const int start = m_document->playRangeFirst();
    const int length = m_document->playRangeLast() - start + 1;
    bool ok = false;
    const int frames = QInputDialog::getInt(
        this, tr("Scene length"), tr("Frames (at %1 fps, %2 s now):").arg(fps, 0, 'g', 5).arg(length / fps, 0, 'f', 1),
        length, 1, 100000, 1, &ok);
    if (!ok || frames == length)
        return;
    const int end = start + frames; // the frame after the last
    const int used = m_document->usedFrames();
    if (end < used &&
        QMessageBox::question(this, tr("Scene length"),
                              tr("Some frames are drawn past frame %1. They stay in the project, but the scene, the "
                                 "playback and the exports end at frame %1.").arg(end),
                              QMessageBox::Ok | QMessageBox::Cancel) != QMessageBox::Ok)
        return;
    m_document->setSceneLength(end);
    if (m_document->currentFrame() >= end)
        m_document->setCurrentFrame(end - 1);
    statusBar()->showMessage(tr("Scene length: %n frame(s)", "", frames), 6000);
}

void MainWindow::tweenFrames()
{
    m_document->finishEdits();
    TweenDialog dialog(m_document, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString reason;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const int made = m_document->tweenFrames(dialog.cel(), dialog.from(), dialog.to(), dialog.ease(), &reason);
    QApplication::restoreOverrideCursor();
    if (made == 0) {
        QMessageBox::warning(this, tr("Tween frames"), reason.isEmpty() ? tr("No frames were made.") : reason);
        return;
    }
    statusBar()->showMessage(tr("%n frame(s) made between frames %1 and %2", "", made).arg(m_document->document().frameNumber(dialog.from())).arg(m_document->document().frameNumber(dialog.to())),
                             6000);
}

void MainWindow::exportVideo()
{
    if (m_compositing)
        m_compositing->commit(); // edits made a moment ago are in the project
    m_document->finishEdits();
    const doc::Document &d = m_document->document();
    const QString name = m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).completeBaseName();
    VideoExportDialog dialog(d.frameCount(), !d.compositing().nodes.empty(), name, this);
    dialog.setFirstNumber(d.firstFrameNumber());
    dialog.setPlayRange(m_document->playRangeFirst(), m_document->playRangeLast());
    dialog.setAudio(d.audio().has_value(), d.audio() && d.audio()->muted);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const int total = dialog.lastFrame() - dialog.firstFrame() + 1;
    QProgressDialog progress(tr("Exporting video…"), tr("Cancel"), 0, total, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    QString error;
    const bool done = io::exportVideo(d, dialog.firstFrame(), dialog.lastFrame(), dialog.path(), dialog.options(),
                                      [&progress](int count, int) {
                                          progress.setValue(count);
                                          return !progress.wasCanceled();
                                      },
                                      &error);
    if (progress.wasCanceled()) {
        statusBar()->showMessage(tr("Export cancelled"), 4000);
        return;
    }
    if (!done) {
        QMessageBox::critical(this, tr("Export video"), error);
        return;
    }
    statusBar()->showMessage(tr("Exported %1 frames to %2").arg(total).arg(QFileInfo(dialog.path()).fileName()), 6000);
}

namespace {

// Where a typed space or tab belongs to the text, not to the canvas.
bool isTextEntry(const QWidget *widget)
{
    for (; widget; widget = widget->parentWidget())
        if (qobject_cast<const QLineEdit *>(widget) || qobject_cast<const QAbstractSpinBox *>(widget)
            || qobject_cast<const QTextEdit *>(widget) || qobject_cast<const QPlainTextEdit *>(widget))
            return true;
    return false;
}

// In this window or one of its panels (docked or floating), not in a dialog.
bool isPartOf(const QWidget *widget, const QWidget *window)
{
    for (; widget; widget = widget->parentWidget()) {
        if (widget == window)
            return true;
        // Windows of their own with their own keys (Space plays the autoplay).
        if (qobject_cast<const QDialog *>(widget) || qobject_cast<const AutoplayWindow *>(widget))
            return false;
    }
    return false;
}

} // namespace

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    switch (event->type()) { // the user is working: an autosave waits for a pause
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::TabletPress:
    case QEvent::TabletMove:
    case QEvent::KeyPress:
        m_lastInput.restart();
        break;
    default:
        break;
    }

    // The pan keys (Space, Tab) are for the canvas wherever the focus is,
    // unless typing: after picking a brush from a list, say, holding Tab
    // must pan at the first touch, not move the focus around the panel.
    if (event->type() == QEvent::KeyPress && watched != m_canvas && !QApplication::activePopupWidget()) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        auto *widget = qobject_cast<QWidget *>(watched);
        if ((key == Qt::Key_Space || key == Qt::Key_Tab) && widget && isPartOf(widget, this) && !isTextEntry(widget)) {
            m_canvas->setFocus(Qt::OtherFocusReason);
            QApplication::sendEvent(m_canvas, event);
            return true;
        }
    }

    // Space over the canvas pans, even with the focus still on the timeline (where it plays): the pointer decides, as
    // moving it over the canvas does not move the focus. Claimed here, it comes as a key press, taken above.
    if (event->type() == QEvent::ShortcutOverride && m_canvas->underMouse() && !QApplication::activePopupWidget()) {
        const auto *key = static_cast<QKeyEvent *>(event);
        auto *widget = qobject_cast<QWidget *>(watched);
        if (key->key() == Qt::Key_Space && key->modifiers() == Qt::NoModifier && widget && widget != m_canvas
            && isPartOf(widget, this) && !isTextEntry(widget)) {
            event->accept();
            return true;
        }
    }

    // A spin box claims Ctrl+Z for the text typed in it, so the document's
    // undo would not run while one has focus (after nudging a size, say).
    // Number fields have nothing worth undoing as text: leave them the keys.
    if (event->type() == QEvent::ShortcutOverride) {
        auto *widget = qobject_cast<QWidget *>(watched);
        const bool inSpinBox = widget && (qobject_cast<QAbstractSpinBox *>(widget)
                                          || qobject_cast<QAbstractSpinBox *>(widget->parentWidget()));
        if (inSpinBox) {
            const QKeySequence key(static_cast<QKeyEvent *>(event)->keyCombination());
            for (const QAction *action : std::as_const(m_editActions))
                if (action->shortcuts().contains(key))
                    return true; // not accepted: the shortcut runs instead
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (!maybeSave()) {
        event->ignore();
        return;
    }
    discardAutosave(); // closed on purpose: nothing to recover
    m_dockLayout->save();
    QMainWindow::closeEvent(event);
}

} // namespace mothion::ui
