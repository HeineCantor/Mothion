// Tests for the UI layer: the main window, settings, shortcuts, import and export.

#include "ui/TweenDialog.h"
#include "ui/panels/timeline/TimelineView.h"
#include "canvas/CanvasView.h"
#include "ui/Theme.h"
#include "test_common.h"
#include "canvas/VectorRender.h"
#include "ui/panels/LayersPanel.h"
#include "ui/ImportSequenceDialog.h"

class TestUiWindow : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_settingsDir;

private slots:
    // With the focus on the timeline Space plays, unless the pointer is over the canvas: then it is the canvas's, to pan.
    void spaceOverTheCanvasPansNotPlays()
    {
        ui::MainWindow window;
        window.resize(1200, 800);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *timeline = window.findChild<ui::TimelineView *>();
        auto *canvas = window.findChild<canvas::CanvasView *>();
        auto *play = window.findChild<QToolButton *>(QStringLiteral("playPause"));
        QVERIFY(timeline && canvas && play);

        timeline->setFocus();
        canvas->setAttribute(Qt::WA_UnderMouse, false);
        QTest::keyClick(timeline, Qt::Key_Space);
        QVERIFY(play->isChecked());
        QTest::keyClick(timeline, Qt::Key_Space);
        QVERIFY(!play->isChecked());

        timeline->setFocus();
        canvas->setAttribute(Qt::WA_UnderMouse, true);
        QTest::keyClick(timeline, Qt::Key_Space);
        QVERIFY(!play->isChecked());
        QVERIFY(canvas->hasFocus());
        canvas->setAttribute(Qt::WA_UnderMouse, false);
    }

    // Paste takes the last copy. Layers copied once do not take Ctrl+V from strokes cut on the canvas afterwards, with
    // the Layers panel's row in focus (it replaced the layer with the copied ones); and layers copied after the strokes do.
    void pasteTakesTheLastCopy()
    {
        ui::MainWindow window;
        window.resize(1400, 900);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *controller = window.findChild<document::DocumentController *>();
        auto *state = window.findChild<tools::ToolState *>();
        auto *view = window.findChild<canvas::CanvasView *>();
        auto *layers = window.findChild<ui::LayersPanel *>();
        auto *tree = layers ? layers->findChild<QTreeWidget *>() : nullptr;
        QVERIFY(controller && state && view && layers && tree);
        auto act = [&](const QString &text) {
            for (QAction *a : window.findChildren<QAction *>())
                if (a->text().remove('&') == text) {
                    a->trigger();
                    return true;
                }
            return false;
        };
        doc::Document &d = controller->documentForCommands();
        controller->execute(doc::makeNewDrawing(d, controller->currentCel(), 0, 1, "Line").command);
        auto line = [](double y) {
            doc::VectorStroke l;
            l.size = 20;
            l.color = 0xFFC81E1E;
            for (int i = 0; i < 40; ++i) {
                brush::BrushInput in;
                in.x = 100 + i * 4;
                in.y = y;
                in.pressure = 1;
                l.points.push_back(in);
            }
            return l;
        };
        QVERIFY(controller->addLayer(true, doc::LayerKind::Vector));
        const doc::LayerId from = controller->currentLayer();
        QVERIFY(controller->addLayer(true, doc::LayerKind::Vector));
        const doc::LayerId other = controller->currentLayer();
        QVERIFY(controller->addLayer(true, doc::LayerKind::Vector));
        const doc::LayerId to = controller->currentLayer();
        auto layer = [&](doc::LayerId id) {
            return d.layer(controller->currentCel(), controller->currentDrawingId(), id);
        };
        auto fill = [&](doc::LayerId id, std::vector<doc::VectorStroke> strokes) {
            layer(id)->strokes = std::move(strokes);
            mothion::canvas::drawStrokes(layer(id)->image, layer(id)->strokes, *state, {});
        };
        fill(from, {line(120), line(200), line(280)});
        fill(other, {line(400)});
        fill(to, {line(500), line(560)});

        // 1. Layers copied before, then strokes cut: Ctrl+V pastes the strokes, with the row of the layer in focus.
        controller->setCurrentLayer(other);
        QCoreApplication::processEvents();
        tree->setFocus();
        layers->copyLayers();
        QVERIFY(controller->hasCopiedLayers());
        controller->setCurrentLayer(from);
        controller->selectStrokes({0, 1}, *state);
        view->setFocus();
        QVERIFY(act("Cut"));
        QVERIFY(!controller->hasCopiedLayers()); // the last copy is the strokes
        QCOMPARE(layer(from)->strokes.size(), std::size_t(1));
        controller->setCurrentLayer(to);
        tree->setFocus();
        QVERIFY(layers->hasRowFocus());
        const std::size_t layersBefore = controller->currentDrawing()->layers.size();
        QVERIFY(act("Paste"));
        QCoreApplication::processEvents();
        QTest::keyClick(view, Qt::Key_Return);
        QCoreApplication::processEvents();
        QCOMPARE(controller->currentDrawing()->layers.size(), layersBefore);
        QVERIFY(layer(to));
        QCOMPARE(layer(to)->strokes.size(), std::size_t(4)); // its own two, and the two pasted

        // 2. Strokes cut before, then layers copied: Ctrl+V pastes the layers, not the strokes.
        controller->setCurrentLayer(from);
        controller->selectStrokes({0}, *state);
        view->setFocus();
        QVERIFY(act("Cut"));
        controller->setCurrentLayer(other);
        QCoreApplication::processEvents();
        tree->setFocus();
        layers->copyLayers();
        QVERIFY(controller->hasCopiedLayers());
        controller->setCurrentLayer(to);
        tree->setFocus();
        const std::size_t strokesTo = layer(to)->strokes.size();
        QVERIFY(act("Paste"));
        QCoreApplication::processEvents();
        QCOMPARE(controller->currentDrawing()->layers.size(), layersBefore); // the layer made way for the copied one
        QVERIFY(!layer(to));
        Q_UNUSED(strokesTo);
    }

    // Closing the window with the theme's style sheet on: the panels are restyled as they are taken apart, and must not
    // reach what is already gone.
    void aShownThemedWindowIsTakenApart()
    {
        ui::applyDarkTheme(*qApp);
        for (int i = 0; i < 3; ++i) {
            ui::MainWindow window;
            window.resize(1200, 800);
            window.show();
            QVERIFY(QTest::qWaitForWindowExposed(&window));
            QCoreApplication::processEvents();
        }
        qApp->setStyleSheet(QString());
    }

    // The vector eraser's mode is remembered: a new window has the one last set, and changing it changes what is kept.
    void theVectorEraserModeIsRemembered()
    {
        tools::Preferences &prefs = tools::Preferences::instance();
        const int before = prefs.vectorEraserMode();
        prefs.setVectorEraserMode(2); // up to the intersection, from an earlier session
        {
            ui::MainWindow window;
            auto *state = window.findChild<tools::ToolState *>();
            QVERIFY(state);
            QCOMPARE(state->vectorEraser().mode, tools::VectorEraserSettings::Mode::ToIntersection);
            state->setVectorEraser({tools::VectorEraserSettings::Mode::WholeLine});
            QCOMPARE(prefs.vectorEraserMode(), 3); // kept as it changes
        }
        {
            ui::MainWindow again; // the next start
            QCOMPARE(again.findChild<tools::ToolState *>()->vectorEraser().mode,
                     tools::VectorEraserSettings::Mode::WholeLine);
        }
        prefs.setVectorEraserMode(before);
    }

    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true); // keep the user's brushes out
        // And the user's settings (recent projects...): a folder of their own.
        QCoreApplication::setOrganizationName(QStringLiteral("MothionTest"));
        QCoreApplication::setApplicationName(QStringLiteral("MothionTest"));
        QVERIFY(m_settingsDir.isValid());
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_settingsDir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    }


    // Opening a project swaps the whole document under every panel and the
    // canvas (another size, other layers); the window then shows its name.
    void mainWindowOpensAProject()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("shot 12.moth"));
        doc::Document saved(640, 360);
        saved.insertCel(0, std::make_unique<doc::Cel>(saved.allocateCelId(), doc::CelProperties{"BG"}));
        doc::Cel &ink =
            saved.insertCel(1, std::make_unique<doc::Cel>(saved.allocateCelId(), doc::CelProperties{"Ink"}));
        doc::Drawing &drawing = ink.addDrawing({saved.allocateDrawingId(), "1", {{saved.allocateLayerId(), {"Line"}, {}}}});
        drawing.layers.front().image.setPixel(5, 5, 0xff000000);
        ink.timing().setExposure(0, 12, drawing.id);
        QString error;
        QVERIFY2(io::saveProject(saved, path, &error), qPrintable(error));

        ui::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(window.openFile(path));
        QVERIFY(window.windowTitle().startsWith(QStringLiteral("shot 12")));
        QVERIFY(!window.isWindowModified());
        QTest::qWait(50); // let the panels repaint against the new document
    }


    // File > Open recent lists the projects opened or saved, the latest first; picking one opens it,
    // and one that is gone drops off the list.
    void openRecentListsLatestFirst()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto make = [&](const QString &name) {
            doc::Document project(64, 64);
            const QString path = dir.filePath(name + QStringLiteral(".") + QLatin1String(io::kProjectSuffix));
            QString error;
            [&] { QVERIFY2(io::saveProject(project, path, &error), qPrintable(error)); }();
            return path;
        };
        const QString a = make(QStringLiteral("alpha")), b = make(QStringLiteral("beta")),
                      c = make(QStringLiteral("gamma"));
        QSettings().remove(QStringLiteral("recent/projects"));

        ui::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QMenu *recent = nullptr;
        for (QMenu *menu : window.findChildren<QMenu *>())
            if (menu->title() == QStringLiteral("Open recent"))
                recent = menu;
        QVERIFY(recent);
        auto names = [&] {
            emit recent->aboutToShow();
            QStringList out;
            for (QAction *action : recent->actions())
                if (!action->isSeparator() && action->isEnabled())
                    out << action->text();
            return out;
        };
        QVERIFY(window.openFile(a));
        QVERIFY(window.openFile(b));
        QVERIFY(window.openFile(c));
        QCOMPARE(names().mid(0, 3), (QStringList{QStringLiteral("gamma.moth"), QStringLiteral("beta.moth"),
                                                 QStringLiteral("alpha.moth")}));

        QVERIFY(window.openFile(a)); // opened again: back to the top
        QCOMPARE(names().first(), QStringLiteral("alpha.moth"));

        // Picking an entry opens it.
        QAction *beta = nullptr;
        for (QAction *action : recent->actions())
            if (action->text() == QStringLiteral("beta.moth"))
                beta = action;
        QVERIFY(beta);
        beta->trigger();
        QVERIFY(window.windowTitle().startsWith(QStringLiteral("beta")));
        QCOMPARE(names().first(), QStringLiteral("beta.moth"));

        // A file that is gone is no longer offered.
        QVERIFY(QFile::remove(c));
        QVERIFY(!names().contains(QStringLiteral("gamma.moth")));
    }


    // Counting from another number (room made before the first frame): the frames of the dialogs are the timeline's, the
    // ones they answer with are still counted from 0.
    void dialogsCountFramesAsTheTimelineDoes()
    {
        QSettings().setValue(QStringLiteral("export/range"), 1);
        ui::ExportDialog frames(30, 144, QStringLiteral("walk"));
        frames.setFirstNumber(-23); // 24 frames before the 1st
        frames.setPlayRange(24, 143); // the scene: from the frame numbered 1
        QCOMPARE(frames.firstFrame(), 24); // the whole scene begins where the scene does
        QCOMPARE(frames.lastFrame(), 143);
        int counted = 0; // the boxes of From and To (the quality one is no frame)
        for (auto *box : frames.findChildren<QSpinBox *>())
            if (box->minimum() == -23) {
                ++counted;
                QVERIFY(box->value() == 1 || box->value() == 120);
            }
        QCOMPARE(counted, 2);
        ui::VideoExportDialog video(144, false, QStringLiteral("scene"));
        video.setFirstNumber(-23);
        video.setPlayRange(24, 143);
        QCOMPARE(video.firstFrame(), 24);
        QCOMPARE(video.lastFrame(), 143);
        ui::ImportSequenceDialog sequence(10, 30, 144);
        sequence.setFirstNumber(-23);
        QCOMPARE(sequence.startFrame(), 30);
    }

    // The export dialogs offer the Timeline's From and To, and choose them when they are not the whole scene (the frames
    // dialog keeps a remembered current frame).
    void exportDialogsOfferTheTimelineRange()
    {
        QSettings().setValue(QStringLiteral("export/range"), 1); // the whole scene, last time
        ui::ExportDialog frames(4, 120, QStringLiteral("walk"));
        frames.setPlayRange(9, 47);
        QCOMPARE(frames.firstFrame(), 9);
        QCOMPARE(frames.lastFrame(), 47);
        ui::ExportDialog whole(4, 120, QStringLiteral("walk"));
        whole.setPlayRange(0, 119);
        QCOMPARE(whole.firstFrame(), 0);
        QCOMPARE(whole.lastFrame(), 119);
        QSettings().setValue(QStringLiteral("export/range"), 0); // the current frame, last time
        ui::ExportDialog current(4, 120, QStringLiteral("walk"));
        current.setPlayRange(9, 47);
        QCOMPARE(current.firstFrame(), 4);
        QCOMPARE(current.lastFrame(), 4);

        ui::VideoExportDialog video(120, false, QStringLiteral("scene"));
        QCOMPARE(video.lastFrame(), 119);
        video.setPlayRange(9, 47);
        QCOMPARE(video.firstFrame(), 9);
        QCOMPARE(video.lastFrame(), 47);
        ui::VideoExportDialog videoWhole(120, false, QStringLiteral("scene"));
        videoWhole.setPlayRange(0, 119);
        QCOMPARE(videoWhole.firstFrame(), 0);
        QCOMPARE(videoWhole.lastFrame(), 119);
    }

    // The file name follows the chosen format; whatever the remembered
    // choices, the frames asked for stay within what the dialog offers.
    void exportDialogKeepsNameAndFormatInStep()
    {
        ui::ExportDialog dialog(4, 24, QStringLiteral("walk"));
        auto *format = dialog.findChild<QComboBox *>();
        QVERIFY(format);
        for (int i : {1, 0, 1}) {
            format->setCurrentIndex(i);
            QCOMPARE(io::formatForFile(dialog.path()), std::optional(dialog.options().format));
        }
        QCOMPARE(QFileInfo(dialog.path()).completeBaseName(), QStringLiteral("walk"));
        QVERIFY(dialog.firstFrame() >= 0 && dialog.firstFrame() <= dialog.lastFrame());
        QVERIFY(!dialog.options().transparent); // JPEG selected: never transparent
    }


    // Tween frames: the dialog proposes the current frame and the next pose, shows the picture between them, and
    // refuses a pair that cannot be tweened; the menu has the command.
    void tweenDialogProposesThePosesAndShowsTheWay()
    {
        document::DocumentController controller;
        const doc::CelId cel = controller.currentCel();
        doc::Document &d = controller.documentForCommands();
        doc::NewDrawing first = doc::makeNewDrawing(d, cel, 0, 2, "ink");
        const doc::DrawingId a = first.id;
        controller.execute(std::move(first.command));
        doc::NewDrawing second = doc::makeNewDrawing(d, cel, 6, 1, "ink");
        const doc::DrawingId b = second.id;
        controller.execute(std::move(second.command));
        auto bar = [&](doc::DrawingId id, int x, int y) {
            for (int j = 0; j < 80; ++j)
                for (int i = 0; i < 12; ++i)
                    d.cel(cel)->drawing(id)->layers[0].image.setPixel(x + i, y + j, 0xff000000);
        };
        bar(a, 300, 300);
        bar(b, 340, 300);
        controller.setCurrentFrame(0);

        QCOMPARE(ui::TweenDialog::nextPose(*controller.document().cel(cel), 0), std::optional<int>(6));
        QCOMPARE(ui::TweenDialog::nextPose(*controller.document().cel(cel), 1), std::optional<int>(6)); // inside the hold
        QVERIFY(!ui::TweenDialog::nextPose(*controller.document().cel(cel), 6)); // nothing after the last pose
        QVERIFY(!ui::TweenDialog::nextPose(*controller.document().cel(cel), 3)); // an empty frame

        ui::TweenDialog dialog(&controller);
        dialog.show();
        QCOMPARE(dialog.cel(), cel);
        QCOMPARE(dialog.from(), 0);
        QCOMPARE(dialog.to(), 6);
        QCOMPARE(dialog.frameCount(), 5);
        QVERIFY(dialog.okButton()->isEnabled());
        QTRY_VERIFY(!dialog.preview()->pixmap().isNull()); // made apart: it comes a moment after
        // At the start of the way the picture is the first pose, at the end the second: the bar is on the left, then on the right.
        auto darkSide = [&](int percent) {
            dialog.previewSlider()->setValue(percent);
            const bool settled = QTest::qWaitFor([&] { return !dialog.previewBusy(); }, 5000);
            Q_UNUSED(settled)
            const QImage shot = dialog.preview()->pixmap().toImage();
            long left = 0, right = 0;
            for (int y = 0; y < shot.height(); ++y)
                for (int x = 0; x < shot.width(); ++x)
                    if (qGray(shot.pixel(x, y)) < 100)
                        (x < shot.width() / 2 ? left : right) += 1;
            return std::pair{left, right};
        };
        const auto atStart = darkSide(0), atEnd = darkSide(100);
        QVERIFY(atStart.first + atStart.second > 100 && atEnd.first + atEnd.second > 100);
        QVERIFY(atStart.first > atEnd.first); // the bar has moved to the right
        QVERIFY(atEnd.second > atStart.second);

        // The slider can be dragged all the way and back without holding anything up: one picture is made at a time,
        // and what was asked meanwhile is made once, at the last place.
        for (int i = 0; i <= 100; i += 5)
            dialog.previewSlider()->setValue(i);
        QVERIFY(dialog.previewBusy() || !dialog.preview()->pixmap().isNull());
        QTRY_VERIFY(!dialog.previewBusy());

        // A pair with no frame between, or the same pose twice: refused, with a note.
        dialog.toBox()->setValue(dialog.fromBox()->value() + 1);
        QVERIFY(!dialog.okButton()->isEnabled());
        QCOMPARE(dialog.frameCount(), 0);
        dialog.toBox()->setValue(2); // frame 2 shows the same drawing as frame 1 (a hold)
        QVERIFY(!dialog.okButton()->isEnabled());
        dialog.toBox()->setValue(4); // an empty frame
        QVERIFY(!dialog.okButton()->isEnabled());
        dialog.toBox()->setValue(7);
        QVERIFY(dialog.okButton()->isEnabled());

        // The easing is remembered.
        auto *ease = dialog.findChild<QComboBox *>();
        QVERIFY(ease);
        ease->setCurrentIndex(3);
        dialog.accept();
        ui::TweenDialog again(&controller);
        QCOMPARE(again.ease(), document::TweenEase::EaseInOut);
    }

    void animationMenuHasTweenFrames()
    {
        ui::MainWindow window;
        bool found = false;
        for (QAction *action : window.findChildren<QAction *>())
            found = found || action->text() == QStringLiteral("Tween frames…");
        QVERIFY(found);
    }

    // The scene's length is the user's to change, and one undo step.
    void sceneLengthIsChangedFromTheController()
    {
        document::DocumentController controller;
        const int before = controller.sceneLength();
        controller.setSceneLength(before + 30);
        QCOMPARE(controller.sceneLength(), before + 30);
        QVERIFY(controller.document().frameCount() == before + 30);
        controller.undo();
        QCOMPARE(controller.sceneLength(), before);
        controller.setSceneLength(0); // at least one frame
        QCOMPARE(controller.sceneLength(), 1);
        controller.setSceneLength(1); // unchanged: no step
        QVERIFY(controller.usedFrames() >= 0);

        ui::MainWindow window;
        bool found = false;
        for (QAction *action : window.findChildren<QAction *>())
            found = found || action->text() == QStringLiteral("Scene length…");
        QVERIFY(found);
    }

    // "Apply compositing" is offered when the project has a network, and is the user's choice.
    void exportDialogOffersTheCompositingOnlyWhenThereIsOne()
    {
        auto compositingBox = [](ui::ExportDialog &dialog) -> QCheckBox * {
            for (QCheckBox *box : dialog.findChildren<QCheckBox *>())
                if (box->text() == QStringLiteral("Apply compositing"))
                    return box;
            return nullptr;
        };
        ui::ExportDialog without(0, 10, QStringLiteral("x"), false);
        QVERIFY(compositingBox(without));
        QVERIFY(!compositingBox(without)->isEnabled());
        QVERIFY(!without.options().compositing);

        ui::ExportDialog with(0, 10, QStringLiteral("x"), true);
        QCheckBox *box = compositingBox(with);
        QVERIFY(box && box->isEnabled());
        box->setChecked(true);
        QVERIFY(with.options().compositing);
        box->setChecked(false);
        QVERIFY(!with.options().compositing);
    }


    // A number field with focus keeps Ctrl+Z for the document, not for its text.
    void undoWorksFromANumberField()
    {
        ui::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *controller = window.findChild<document::DocumentController *>();
        QVERIFY(controller);
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::green);
        controller->importImage(image, QStringLiteral("pic"));
        QVERIFY(controller->canUndo());

        QSpinBox *spin = window.findChild<ui::ToolPropertiesPanel *>()->findChild<QSpinBox *>();
        QVERIFY(spin);
        window.activateWindow();
        spin->setFocus();
        QTRY_VERIFY(spin->hasFocus());
        QTest::keyClick(spin, Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(!controller->canUndo());
        QVERIFY(controller->canRedo());
        QTest::keyClick(spin, Qt::Key_Y, Qt::ControlModifier);
        QVERIFY(controller->canUndo());
    }


    // Tab held right after picking a brush from the list pans at the first
    // touch; in a number field it still moves to the next field.
    void panKeysReachTheCanvasFromPanels()
    {
        ui::MainWindow window;
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *canvas = window.findChild<canvas::CanvasView *>();
        QListWidget *brushes = window.findChild<ui::SubToolPanel *>()->findChild<QListWidget *>();
        QVERIFY(canvas && brushes);
        brushes->setFocus();
        QTRY_VERIFY(brushes->hasFocus());

        QTest::keyPress(brushes, Qt::Key_Tab);
        QVERIFY(canvas->hasFocus());
        QCOMPARE(canvas->cursor().shape(), Qt::OpenHandCursor);
        QTest::keyRelease(canvas, Qt::Key_Tab);
        QVERIFY(canvas->cursor().shape() != Qt::OpenHandCursor);

        QSpinBox *spin = window.findChild<ui::ToolPropertiesPanel *>()->findChild<QSpinBox *>();
        spin->setFocus();
        QTRY_VERIFY(spin->hasFocus());
        QTest::keyClick(spin, Qt::Key_Tab);
        QVERIFY(!canvas->hasFocus());
    }


    // The splash is drawn sharp on HiDPI screens and finds the logo in the resources.
    void splashShowsTheLogo()
    {
        const QPixmap splash = ui::splashPixmap(QStringLiteral("1.2.3"), 2.0);
        QCOMPARE(splash.deviceIndependentSize().toSize(), QSize(600, 340));
        QCOMPARE(splash.size(), QSize(1200, 680));
        const QImage image = splash.toImage();
        const QColor background = image.pixelColor(4, image.height() / 2);
        QVERIFY(image.pixelColor(2 * (24 + 140), 2 * 170) != background); // the logo's body
    }


    // Holding Tab turns the pen into the hand, like Space; Tab stays on the
    // canvas instead of moving the focus to the next widget.
    void holdingTabPans()
    {
        tools::ToolState state;
        document::DocumentController controller;
        QWidget window;
        auto *canvas = new canvas::CanvasView(&state, &controller, &window);
        auto *other = new QLineEdit(&window); // something Tab could move the focus to
        other->move(0, 400);
        window.resize(400, 450);
        canvas->resize(400, 380);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        canvas->setFocus();
        QTRY_VERIFY(canvas->hasFocus());
        const Qt::CursorShape drawing = canvas->cursor().shape();
        QVERIFY(drawing != Qt::OpenHandCursor);

        QTest::keyPress(canvas, Qt::Key_Tab);
        QVERIFY(canvas->hasFocus());
        QCOMPARE(canvas->cursor().shape(), Qt::OpenHandCursor);
        QTest::keyRelease(canvas, Qt::Key_Tab);
        QCOMPARE(canvas->cursor().shape(), drawing);

        // Released elsewhere: the hand does not stick.
        QTest::keyPress(canvas, Qt::Key_Tab);
        other->setFocus();
        QTRY_VERIFY(!canvas->hasFocus());
        QCOMPARE(canvas->cursor().shape(), drawing);
    }


    // After a click on a panel (say, a brush in the sub tool list), touching
    // the canvas with the pen brings the keys back to it.
    void penPressTakesTheFocus()
    {
        tools::ToolState state;
        document::DocumentController controller;
        QWidget window;
        auto *canvas = new canvas::CanvasView(&state, &controller, &window);
        auto *panel = new QLineEdit(&window);
        panel->move(0, 400);
        window.resize(400, 450);
        canvas->resize(400, 380);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        panel->setFocus();
        QTRY_VERIFY(panel->hasFocus());

        static const QPointingDevice pen(QStringLiteral("test pen"), 1, QInputDevice::DeviceType::Stylus,
                                         QPointingDevice::PointerType::Pen,
                                         QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        const QPointF at(200, 190);
        QTabletEvent press(QEvent::TabletPress, &pen, at, canvas->mapToGlobal(at), 0.5, 0, 0, 0, 0, 0, Qt::NoModifier,
                           Qt::LeftButton, Qt::LeftButton);
        QApplication::sendEvent(canvas, &press);
        QTabletEvent release(QEvent::TabletRelease, &pen, at, canvas->mapToGlobal(at), 0, 0, 0, 0, 0, 0,
                             Qt::NoModifier, Qt::LeftButton, Qt::NoButton);
        QApplication::sendEvent(canvas, &release);
        QTRY_VERIFY(canvas->hasFocus());

        QTest::keyPress(canvas, Qt::Key_Tab);
        QCOMPARE(canvas->cursor().shape(), Qt::OpenHandCursor);
        QTest::keyRelease(canvas, Qt::Key_Tab);
    }


    // The Rich Presence speaks Discord's socket protocol: a handshake with the application id, then
    // SET_ACTIVITY with the frame and the start time, again when the frame changes (not too often); a
    // ping is answered; and it keeps looking for Discord when it is not there yet.
    void discordPresenceTalksToDiscord()
    {
        const QString name = QStringLiteral("mothion-test-discord-%1").arg(QCoreApplication::applicationPid());
        QLocalServer::removeServer(name);
        document::DocumentController controller;
        ui::DiscordPresence presence(&controller, QStringLiteral("123456789"), nullptr,
                                     QStringList{QStringLiteral("mothion-test-nobody-here"), name});
        presence.setMinimumUpdateInterval(60);
        presence.setRetryInterval(40);
        presence.start();
        QVERIFY(!presence.isConnected()); // Discord is not running yet

        // Discord starts later.
        QLocalServer server;
        QVERIFY(server.listen(name));
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
        QLocalSocket *client = server.nextPendingConnection();
        QByteArray received;
        struct Message
        {
            quint32 opcode;
            QJsonObject json;
            QByteArray raw;
        };
        auto next = [&]() -> Message {
            auto have = [&] {
                client->waitForReadyRead(0);
                received += client->readAll();
                return received.size() >= 8 && quint32(received.size()) >= 8 + qFromLittleEndian<quint32>(received.constData() + 4);
            };
            if (!QTest::qWaitFor(have, 3000))
                return {quint32(-1), {}, {}};
            const quint32 opcode = qFromLittleEndian<quint32>(received.constData());
            const quint32 length = qFromLittleEndian<quint32>(received.constData() + 4);
            const QByteArray raw = received.mid(8, int(length));
            received.remove(0, 8 + int(length));
            return {opcode, QJsonDocument::fromJson(raw).object(), raw};
        };
        auto send = [&](quint32 opcode, const QByteArray &json) {
            QByteArray message(8, '\0');
            qToLittleEndian<quint32>(opcode, message.data());
            qToLittleEndian<quint32>(quint32(json.size()), message.data() + 4);
            client->write(message + json);
            client->flush();
        };

        const Message hello = next();
        QCOMPARE(hello.opcode, quint32(0));
        QCOMPARE(hello.json.value(QStringLiteral("client_id")).toString(), QStringLiteral("123456789"));
        QCOMPARE(hello.json.value(QStringLiteral("v")).toInt(), 1);
        QVERIFY(!presence.isConnected()); // not until Discord says it is ready
        send(1, R"({"cmd":"DISPATCH","evt":"READY","data":{}})");
        QTRY_VERIFY(presence.isConnected());

        const Message first = next();
        QCOMPARE(first.opcode, quint32(1));
        QCOMPARE(first.json.value(QStringLiteral("cmd")).toString(), QStringLiteral("SET_ACTIVITY"));
        QVERIFY(!first.json.value(QStringLiteral("nonce")).toString().isEmpty());
        const QJsonObject args = first.json.value(QStringLiteral("args")).toObject();
        QCOMPARE(args.value(QStringLiteral("pid")).toInteger(), qint64(QCoreApplication::applicationPid()));
        const QJsonObject activity = args.value(QStringLiteral("activity")).toObject();
        QVERIFY(activity.value(QStringLiteral("state")).toString().startsWith(QStringLiteral("Frame 1 / ")));
        const qint64 start = activity.value(QStringLiteral("timestamps")).toObject().value(QStringLiteral("start")).toInteger();
        QVERIFY(std::abs(start - QDateTime::currentSecsSinceEpoch()) < 30);

        // The frame changes: sent again (the timer keeps the original start).
        controller.setCurrentFrame(4);
        controller.setCurrentFrame(5);
        // Frame 5 may go out at once when the minimum interval has already passed (a slow machine), and then frame 6
        // after it; what matters is that frame 6 is the last, with the same start every time.
        QJsonObject again;
        for (int i = 0; i < 3; ++i) {
            const Message second = next();
            QVERIFY(second.opcode == 1);
            again = second.json.value(QStringLiteral("args")).toObject().value(QStringLiteral("activity")).toObject();
            QCOMPARE(again.value(QStringLiteral("timestamps")).toObject().value(QStringLiteral("start")).toInteger(), start);
            if (again.value(QStringLiteral("state")).toString().startsWith(QStringLiteral("Frame 6 / ")))
                break;
            QVERIFY(again.value(QStringLiteral("state")).toString().startsWith(QStringLiteral("Frame 5 / ")));
        }
        QVERIFY(again.value(QStringLiteral("state")).toString().startsWith(QStringLiteral("Frame 6 / ")));

        // Ping: the same payload comes back as pong.
        send(3, QByteArrayLiteral("hello"));
        const Message pong = next();
        QCOMPARE(pong.opcode, quint32(4));
        QCOMPARE(pong.raw, QByteArrayLiteral("hello"));

        // Discord goes away: it is not connected, and finds it again when it is back.
        client->disconnectFromServer();
        QTRY_VERIFY(!presence.isConnected());
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
        QVERIFY(server.nextPendingConnection());
    }


    // Without an application id the presence does nothing at all.
    void discordPresenceNeedsAnApplicationId()
    {
        document::DocumentController controller;
        ui::DiscordPresence presence(&controller, QString(), nullptr, QStringList{QStringLiteral("mothion-test-nobody-here")});
        presence.start();
        controller.setCurrentFrame(3);
        QVERIFY(!presence.isConnected());
    }


    // The keyboard focus follows the pointer onto the canvas, the timeline and the layer rows, but not out of a
    // field being typed in.
    void focusFollowsThePointer()
    {
        ui::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *canvas = window.findChild<canvas::CanvasView *>();
        auto *timeline = window.findChild<ui::TimelineView *>();
        auto enter = [](QWidget *w) {
            QEnterEvent event(QPointF(5, 5), QPointF(5, 5), w->mapToGlobal(QPointF(5, 5)));
            QApplication::sendEvent(w, &event);
        };
        timeline->setFocus();
        QVERIFY(timeline->hasFocus());
        enter(canvas);
        QVERIFY(canvas->hasFocus());
        enter(timeline);
        QVERIFY(timeline->hasFocus());

        QLineEdit field(&window); // a field being typed in keeps the focus
        field.show();
        field.setFocus();
        QVERIFY(field.hasFocus());
        enter(canvas);
        QVERIFY(field.hasFocus());
    }


    // The preferences keep their values (clamped), say when they change, and go back to the defaults.
    void preferencesChangeAndReset()
    {
        tools::Preferences &prefs = tools::Preferences::instance();
        prefs.resetAll();
        QCOMPARE(prefs.zoomFactor(), 1.25);
        QCOMPARE(prefs.rotateStep(), 15);
        QVERIFY(prefs.discordEnabled() && prefs.brushOutline());
        QSignalSpy changed(&prefs, &tools::Preferences::changed);
        prefs.setZoomStepPercent(50);
        QCOMPARE(prefs.zoomFactor(), 1.5);
        prefs.setZoomStepPercent(50); // the same: nothing to say
        QCOMPARE(changed.count(), 1);
        prefs.setRotateStep(500);
        QCOMPARE(prefs.rotateStep(), 90); // clamped
        prefs.setRecentLimit(0);
        QCOMPARE(prefs.recentLimit(), 1);
        prefs.resetAll();
        QCOMPARE(prefs.zoomFactor(), 1.25);
        QCOMPARE(prefs.recentLimit(), 10);
    }


    // The Discord presence can be switched off (disconnected, quiet) and on again.
    void discordPresenceCanBeDisabled()
    {
        document::DocumentController controller;
        ui::DiscordPresence presence(&controller, QStringLiteral("123"), nullptr, QStringList{});
        QVERIFY(presence.isEnabled());
        presence.setEnabled(false);
        QVERIFY(!presence.isEnabled() && !presence.isConnected());
        presence.start(); // nothing while it is off
        presence.setEnabled(true);
        QVERIFY(presence.isEnabled());
    }


    // File > Settings (and nowhere else) opens the window; what is set in it applies at once.
    void settingsWindowAppliesAtOnce()
    {
        tools::Preferences &prefs = tools::Preferences::instance();
        prefs.resetAll();
        ui::MainWindow window;
        QAction *settings = nullptr;
        for (QAction *a : window.menuBar()->actions())
            if (a->menu() && a->menu()->title().contains(QStringLiteral("File")))
                for (QAction *item : a->menu()->actions())
                    if (item->text().startsWith(QStringLiteral("Settings")))
                        settings = item;
        QVERIFY(settings);
        QVERIFY(settings->shortcuts().isEmpty()); // no key: only from the menu

        ui::SettingsDialog dialog;
        auto *discord = dialog.findChild<QCheckBox *>(QStringLiteral("discord"));
        auto *zoom = dialog.findChild<QSpinBox *>(QStringLiteral("zoomStep"));
        auto *outline = dialog.findChild<QCheckBox *>(QStringLiteral("brushOutline"));
        auto *commands = dialog.findChild<QTreeWidget *>(QStringLiteral("commands"));
        QVERIFY(discord && zoom && outline && commands);
        QVERIFY(discord->isChecked());
        discord->setChecked(false);
        QVERIFY(!prefs.discordEnabled());
        zoom->setValue(40);
        QCOMPARE(prefs.zoomStepPercent(), 40);
        outline->setChecked(false);
        QVERIFY(!prefs.brushOutline());

        int rows = 0; // every command is listed, under its group
        for (int i = 0; i < commands->topLevelItemCount(); ++i)
            rows += commands->topLevelItem(i)->childCount();
        QCOMPARE(rows, int(ui::Shortcuts::instance().commands().size()));
        prefs.resetAll();
    }


    // A key given to one command is taken off the one that had it.
    void assigningAShortcutTakesItFromTheOther()
    {
        ui::Shortcuts &keys = ui::Shortcuts::instance();
        keys.resetAll();
        keys.assign(QStringLiteral("tool.eraser"), QKeySequence(Qt::Key_B)); // the brush's
        QCOMPARE(keys.key(QStringLiteral("tool.eraser")), QKeySequence(Qt::Key_B));
        QVERIFY(keys.keys(QStringLiteral("tool.brush")).isEmpty()); // lost it
        QVERIFY(keys.isCustom(QStringLiteral("tool.brush")));
        keys.resetAll();
        QCOMPARE(keys.key(QStringLiteral("tool.brush")), QKeySequence(Qt::Key_B));
        QCOMPARE(keys.key(QStringLiteral("tool.eraser")), QKeySequence(Qt::Key_E));
    }


    // The default keys of the standard commands are the usual ones, not the platform's dedicated keys for
    // them (a "New" or "Paste" key some keyboards have), which would only clutter the list of shortcuts.
    void standardShortcutsHaveNoDedicatedKeys()
    {
        const Qt::Key dedicated[] = {Qt::Key_New, Qt::Key_Open, Qt::Key_Save, Qt::Key_Undo, Qt::Key_Redo,
                                     Qt::Key_Cut, Qt::Key_Copy, Qt::Key_Paste, Qt::Key_Exit};
        for (const char *id : {"file.new", "file.open", "file.save", "edit.undo", "edit.redo", "edit.cut", "edit.copy",
                               "edit.paste", "file.quit"}) {
            const QList<QKeySequence> keys = ui::Shortcuts::instance().command(QLatin1String(id))->defaults;
            QVERIFY2(!keys.isEmpty(), id);
            for (const QKeySequence &k : keys)
                for (Qt::Key bad : dedicated)
                    QVERIFY2(k[0].key() != bad, id);
        }
    }


    // File > New follows the new-project preferences; the undo history keeps as many steps as chosen; a mouse
    // draws with the chosen pressure.
    void projectUndoAndMousePreferencesApply()
    {
        tools::Preferences &prefs = tools::Preferences::instance();
        prefs.resetAll();
        document::DocumentController controller;
        QCOMPARE(controller.document().width(), 1920);
        prefs.setNewSize(640, 360);
        prefs.setNewFrameRate(12);
        prefs.setNewFrames(30);
        prefs.setPaperColor(QColor(10, 20, 30));
        controller.newDocument();
        QCOMPARE(controller.document().width(), 640);
        QCOMPARE(controller.document().height(), 360);
        QCOMPARE(controller.document().frameCount(), 30);
        QCOMPARE(controller.document().frameRate().fps(), 12.0);
        QCOMPARE(QColor::fromRgba(controller.document().paperColor()), QColor(10, 20, 30));

        prefs.setUndoSteps(10);
        for (int i = 0; i < 14; ++i)
            controller.addCel();
        int undone = 0;
        while (controller.canUndo()) {
            controller.undo();
            ++undone;
        }
        QCOMPARE(undone, 10);

        prefs.setMousePressurePercent(50);
        const QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), QPointF(5, 5), Qt::LeftButton, Qt::LeftButton,
                                Qt::NoModifier);
        const auto sample = input::toPenSample(press);
        QVERIFY(sample);
        QCOMPARE(sample->pressure, 0.5f);
        prefs.resetAll();
    }


    // File > New asks for the page: a preset or a custom size, the frame rate, the length and the paper; it comes up with
    // what it was last accepted with.
    void newProjectDialogAsksForThePage()
    {
        tools::Preferences &prefs = tools::Preferences::instance();
        prefs.resetAll();
        QSettings().remove(QStringLiteral("newProject")); // the first time: the new-project settings
        {
            ui::NewProjectDialog dialog;
            QCOMPARE(dialog.pageWidth(), 1920);
            QCOMPARE(dialog.pageHeight(), 1080);
            QCOMPARE(dialog.frameRate(), 24);
            QCOMPARE(dialog.frames(), 120);
            auto *preset = dialog.findChild<QComboBox *>(QStringLiteral("preset"));
            auto *width = dialog.findChild<QSpinBox *>(QStringLiteral("width"));
            auto *height = dialog.findChild<QSpinBox *>(QStringLiteral("height"));
            QVERIFY(preset && width && height);
            QCOMPARE(preset->currentIndex(), 0); // Full HD

            // A preset sets the size; editing the size by hand makes it Custom, and back to a preset's when it matches.
            const auto presets = ui::NewProjectDialog::presets();
            int vertical = -1;
            for (int i = 0; i < presets.size(); ++i)
                if (presets[i].width == 1080 && presets[i].height == 1920)
                    vertical = i;
            QVERIFY(vertical >= 0);
            preset->setCurrentIndex(vertical);
            emit preset->activated(vertical);
            QCOMPARE(dialog.pageWidth(), 1080);
            QCOMPARE(dialog.pageHeight(), 1920);
            width->setValue(1000);
            QCOMPARE(preset->currentIndex(), int(presets.size()) - 1); // Custom
            width->setValue(1080);
            QCOMPARE(preset->currentIndex(), vertical);

            // A custom size, the other settings, and the page turned the other way.
            width->setValue(777);
            height->setValue(555);
            dialog.findChild<QSpinBox *>(QStringLiteral("fps"))->setValue(12);
            dialog.findChild<QSpinBox *>(QStringLiteral("frames"))->setValue(36);
            QTest::mouseClick(dialog.findChild<QToolButton *>(QStringLiteral("swap")), Qt::LeftButton);
            QCOMPARE(dialog.pageWidth(), 555);
            QCOMPARE(dialog.pageHeight(), 777);
            dialog.accept();
        }
        {
            ui::NewProjectDialog again; // it remembers
            QCOMPARE(again.pageWidth(), 555);
            QCOMPARE(again.pageHeight(), 777);
            QCOMPARE(again.frameRate(), 12);
            QCOMPARE(again.frames(), 36);
        }
        {
            // A paper with no color: the box gives a paper with alpha 0, and is remembered.
            ui::NewProjectDialog dialog;
            auto *none = dialog.findChild<QCheckBox *>(QStringLiteral("transparent"));
            QVERIFY(none && !none->isChecked());
            QCOMPARE(dialog.paper().alpha(), 255);
            none->setChecked(true);
            QCOMPARE(dialog.paper().alpha(), 0);
            QVERIFY(!dialog.findChild<QPushButton *>(QStringLiteral("paper"))->isEnabled()); // nothing to choose
            dialog.accept();
            ui::NewProjectDialog again;
            QVERIFY(again.findChild<QCheckBox *>(QStringLiteral("transparent"))->isChecked());
            QCOMPARE(again.paper().alpha(), 0);
        }
        // The controller makes the document from them; the settings for the one at start-up are not touched.
        document::DocumentController controller;
        controller.newDocument(555, 777, 12, 36, QColor(10, 20, 30));
        QCOMPARE(controller.document().width(), 555);
        QCOMPARE(controller.document().height(), 777);
        QCOMPARE(controller.document().frameCount(), 36);
        QCOMPARE(controller.document().frameRate().fps(), 12.0);
        QCOMPARE(QColor::fromRgba(controller.document().paperColor()), QColor(10, 20, 30));
        QCOMPARE(controller.document().celCount(), 1);
        QCOMPARE(prefs.newWidth(), 1920);
        // A see-through paper: the frame the canvas shows has no alpha there.
        controller.newDocument(40, 30, 24, 12, QColor(255, 255, 255, 0));
        QCOMPARE(qAlpha(controller.document().paperColor()), 0);
        canvas::FrameRenderer renderer;
        renderer.renderAll(controller.document(), 0);
        QCOMPARE(qAlpha(renderer.image().pixel(5, 5)), 0);
        QSettings().remove(QStringLiteral("newProject"));
    }


    // The video dialog offers H.264, VP9 and ProRes 4444; the last two keep transparency and can leave the paper out;
    // the file's suffix follows the format; the audio goes with it when the project has some.
    void videoDialogOffersFormatsWithTransparency()
    {
        QSettings().remove(QStringLiteral("videoExport"));
        ui::VideoExportDialog dialog(24, false, QStringLiteral("scene"));
        auto *format = dialog.findChild<QComboBox *>(QStringLiteral("format"));
        auto *without = dialog.findChild<QCheckBox *>(QStringLiteral("withoutPaper"));
        QVERIFY(format && without);
        QCOMPARE(format->count(), 3);
        QVERIFY(dialog.options().codec == io::VideoCodec::H264);
        QVERIFY(!without->isEnabled()); // no alpha in H.264
        QVERIFY(dialog.path().endsWith(QStringLiteral(".mp4")));

        format->setCurrentIndex(1); // WebM
        QVERIFY(without->isEnabled());
        QVERIFY(dialog.path().endsWith(QStringLiteral(".webm")));
        without->setChecked(true);
        QVERIFY(dialog.options().codec == io::VideoCodec::Vp9);
        QVERIFY(dialog.options().withoutPaper);

        format->setCurrentIndex(2); // MOV
        QVERIFY(dialog.path().endsWith(QStringLiteral(".mov")));
        QVERIFY(dialog.options().codec == io::VideoCodec::ProRes4444);

        format->setCurrentIndex(0); // back: the option is not used with H.264, though the box stays ticked
        QVERIFY(!dialog.options().withoutPaper);
        QVERIFY(dialog.path().endsWith(QStringLiteral(".mp4")));

        // The audio: offered when the project has a track, ticked unless it is muted.
        auto *audio = dialog.findChild<QCheckBox *>(QStringLiteral("withAudio"));
        QVERIFY(audio);
        QVERIFY(!audio->isEnabled()); // no track
        QVERIFY(!dialog.options().audio);
        dialog.setAudio(true, false);
        QVERIFY(audio->isEnabled() && audio->isChecked());
        QVERIFY(dialog.options().audio);
        dialog.setAudio(true, true); // muted
        QVERIFY(audio->isEnabled() && !audio->isChecked());
        QVERIFY(!dialog.options().audio);
        QSettings().remove(QStringLiteral("videoExport"));
    }


    // An image sequence from files comes in as one new cel with a drawing for each image, in name order (2
    // before 10), `hold` frames each from the start frame; the scene grows to fit; one undo step; a file that
    // is no image is skipped.
    void imageSequenceImportsAsOneCel()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto write = [&](const char *name, QColor color) {
            QImage image(40, 30, QImage::Format_ARGB32);
            image.fill(color);
            const QString path = dir.filePath(QLatin1String(name));
            image.save(path); // read back below: a file that did not save would not be imported
            return path;
        };
        QStringList files;
        files << write("walk_10.png", Qt::blue) << write("walk_2.png", Qt::green) << write("walk_1.png", Qt::red);
        QFile bad(dir.filePath(QStringLiteral("walk_3.png"))); // named like an image, is not one
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("not an image");
        bad.close();
        files << bad.fileName();

        ui::MainWindow window;
        auto *controller = window.findChild<document::DocumentController *>();
        const int cels = controller->document().celCount();
        QCOMPARE(controller->document().frameCount(), 120);
        QCOMPARE(window.importSequenceFiles(files, QStringLiteral("walk"), 118, 2), 3);
        QCOMPARE(controller->document().celCount(), cels + 1);
        const doc::Cel &cel = *controller->document().cel(controller->currentCel());
        QCOMPARE(QString::fromStdString(cel.properties().name), QStringLiteral("walk"));
        QCOMPARE(cel.drawings().size(), std::size_t(3));
        auto colorAt = [&](int frame) {
            const doc::Drawing *d = cel.drawingAt(frame);
            return d ? QColor::fromRgba(d->layers.front().image.pixel(960, 540)) : QColor();
        };
        QCOMPARE(colorAt(118), QColor(Qt::red)); // walk_1, then walk_2, then walk_10 (not walk_10 first)
        QCOMPARE(colorAt(119), QColor(Qt::red)); // held for two frames
        QCOMPARE(colorAt(120), QColor(Qt::green));
        QCOMPARE(colorAt(122), QColor(Qt::blue));
        QVERIFY(!cel.drawingAt(124));
        QCOMPARE(controller->document().frameCount(), 124); // the scene grew to hold it
        QCOMPARE(controller->undoText(), QStringLiteral("Undo import image sequence"));
        controller->undo();
        QCOMPARE(controller->document().celCount(), cels);
    }


    // A folder's images, whole: the image files directly in it (not other files, not in subfolders).
    void sequenceFromAFolderTakesItsImages()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::red);
        for (const char *name : {"a_1.png", "a_2.png", "b.jpg"})
            image.save(dir.filePath(QLatin1String(name)));
        QFile text(dir.filePath(QStringLiteral("notes.txt")));
        QVERIFY(text.open(QIODevice::WriteOnly));
        text.close();
        QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("sub")));
        image.save(dir.filePath(QStringLiteral("sub/inner.png")));
        const QStringList files = ui::MainWindow::imageFilesIn(dir.path());
        QCOMPARE(files.size(), 3);
        for (const QString &f : files)
            QVERIFY(QFileInfo(f).isAbsolute() && !f.contains(QStringLiteral("sub")) && !f.endsWith(QStringLiteral(".txt")));
    }


    // The sequence's file dialog gets its "Use this folder" button next to Open: a non-native QFileDialog has
    // the button box it is added to.
    void nonNativeFileDialogHasAButtonBox()
    {
        QFileDialog dialog;
        dialog.setOption(QFileDialog::DontUseNativeDialog);
        dialog.setFileMode(QFileDialog::ExistingFiles);
        auto *buttons = dialog.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        QVERIFY(buttons->button(QDialogButtonBox::Open) || buttons->button(QDialogButtonBox::Save)
                || !buttons->buttons().isEmpty());
    }


    // The dialog says where the sequence ends and when the scene has to grow.
    void importSequenceDialogShowsTheEnd()
    {
        ui::ImportSequenceDialog dialog(10, 4, 24);
        auto *start = dialog.findChild<QSpinBox *>(QStringLiteral("start"));
        auto *hold = dialog.findChild<QSpinBox *>(QStringLiteral("hold"));
        auto *end = dialog.findChild<QLabel *>(QStringLiteral("end"));
        QVERIFY(start && hold && end);
        QCOMPARE(dialog.startFrame(), 4); // the current frame, counted from 1 in the box
        QCOMPARE(start->value(), 5);
        QCOMPARE(dialog.hold(), 1);
        QVERIFY(!end->text().contains(QStringLiteral("grows"))); // frames 5 to 14 fit in 24
        hold->setValue(3);
        QVERIFY(end->text().contains(QStringLiteral("grows from 24 to 34")));
    }


    // For a video: the frame rate chosen, each choice with how many pictures it makes, and the end following.
    void importVideoDialogOffersFrameRates()
    {
        ui::ImportSequenceDialog dialog(48, 0, 24);
        dialog.offerFrameRates(24.0, 30.0, 2.0);
        auto *scene = dialog.findChild<QRadioButton *>(QStringLiteral("sceneRate"));
        auto *every = dialog.findChild<QRadioButton *>(QStringLiteral("everyFrame"));
        auto *custom = dialog.findChild<QRadioButton *>(QStringLiteral("customRate"));
        auto *fps = dialog.findChild<QDoubleSpinBox *>(QStringLiteral("customFps"));
        auto *end = dialog.findChild<QLabel *>(QStringLiteral("end"));
        QVERIFY(scene && every && custom && fps && end);
        QVERIFY(scene->isChecked()); // the scene's by default: the video keeps its timing
        QCOMPARE(dialog.frameRate(), 24.0);
        QVERIFY(scene->text().contains(QStringLiteral("48 frame")));
        QVERIFY(every->text().contains(QStringLiteral("60 frame")));
        QVERIFY(end->text().contains(QStringLiteral("grows from 24 to 48")));
        every->setChecked(true);
        QCOMPARE(dialog.frameRate(), 0.0); // every frame, as it is
        QVERIFY(end->text().contains(QStringLiteral("grows from 24 to 60")));
        fps->setValue(12.0); // typing a rate chooses it
        QVERIFY(custom->isChecked());
        QCOMPARE(dialog.frameRate(), 12.0);
        QVERIFY(custom->text().contains(QStringLiteral("24 frame")));
        QVERIFY(!end->text().contains(QStringLiteral("grows")));
    }

    void largeImagesAreScaledToFit()
    {
        document::DocumentController controller;
        QImage image(3840, 1080, QImage::Format_ARGB32);
        image.fill(Qt::blue);
        controller.importImage(image, QStringLiteral("wide"));
        const doc::Cel &cel = controller.document().celAt(1);
        const doc::TiledImage &pixels = cel.drawing(cel.timing().drawingAt(0))->layers.front().image;
        // 3840×1080 → 1920×540, centered vertically.
        QCOMPARE(qAlpha(pixels.pixel(0, 540)), 255);
        QCOMPARE(qAlpha(pixels.pixel(0, 260)), 0);
        QCOMPARE(qAlpha(pixels.pixel(1919, 280)), 255);
    }

};

QTEST_MAIN(TestUiWindow)
#include "tst_ui_window.moc"
