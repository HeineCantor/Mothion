// Tests for the UI layer: the drawing tools: shapes, effect brushes, perspective, straight lines.

#include "test_common.h"
#include "canvas/VectorErase.h"
#include "canvas/VectorEraseTool.h"
#include "canvas/VectorPointTool.h"
#include "canvas/VectorPoints.h"
#include "canvas/VectorRender.h"

class TestUiDrawing : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_settingsDir;

private slots:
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


    // The eyedropper picks the color shown; Alt does the same with the brush,
    // without painting.
    void eyedropperPicksTheShownColor()
    {
        tools::ToolState state;
        document::DocumentController controller;
        QImage image(200, 200, QImage::Format_ARGB32);
        image.fill(QColor(200, 40, 30));
        controller.importImage(image, QStringLiteral("red")); // centered: 860..1059, 440..639
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(400, 300);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        const QPoint onRed = canvas.view().documentToView().map(QPointF(960, 540)).toPoint();
        const QPoint onPaper = canvas.view().documentToView().map(QPointF(100, 100)).toPoint();

        state.setActiveTool(tools::ToolId::Eyedropper);
        QTest::mousePress(&canvas, Qt::LeftButton, {}, onRed);
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, onRed);
        QCOMPARE(state.color(), QColor(200, 40, 30));

        state.setActiveTool(tools::ToolId::Brush);
        state.setColor(Qt::blue);
        QTest::keyPress(&canvas, Qt::Key_Alt);
        QTest::mousePress(&canvas, Qt::LeftButton, Qt::AltModifier, onRed);
        QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::AltModifier, onRed); // a click: the color under it
        QTest::keyRelease(&canvas, Qt::Key_Alt);
        QCOMPARE(state.color(), QColor(200, 40, 30));
        QCOMPARE(controller.undoText(), QStringLiteral("Undo import image")); // no stroke
    }

    // Alt and the pen dragged sideways turn the frames over (a frame for each 20 pixels), without painting or picking
    // a color; a click that does not move still picks.
    void altAndADragFlipTheFrames()
    {
        tools::ToolState state;
        document::DocumentController controller;
        controller.setSceneLength(30);
        QImage image(200, 200, QImage::Format_ARGB32);
        image.fill(QColor(200, 40, 30));
        controller.importImage(image, QStringLiteral("red"));
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 300);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setActiveTool(tools::ToolId::Brush);
        state.setColor(Qt::blue);
        const QString undoBefore = controller.undoText();
        controller.setCurrentFrame(10);
        const QPoint start(200, 150);

        QTest::keyPress(&canvas, Qt::Key_Alt);
        QTest::mousePress(&canvas, Qt::LeftButton, Qt::AltModifier, start);
        QTest::mouseMove(&canvas, start + QPoint(4, 0)); // not far enough to be a drag
        QCOMPARE(controller.currentFrame(), 10);
        QTest::mouseMove(&canvas, start + QPoint(25, 0));
        QCOMPARE(controller.currentFrame(), 11);
        QTest::mouseMove(&canvas, start + QPoint(65, 3));
        QCOMPARE(controller.currentFrame(), 13);
        QTest::mouseMove(&canvas, start + QPoint(-45, 0)); // and back, past where it began
        QCOMPARE(controller.currentFrame(), 8);
        QTest::mouseMove(&canvas, start + QPoint(-400, 0)); // the first frame is the end of the way
        QCOMPARE(controller.currentFrame(), 0);
        QTest::mouseMove(&canvas, start + QPoint(2000, 0)); // and the last
        QCOMPARE(controller.currentFrame(), 29);
        QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::AltModifier, start + QPoint(2000, 0));
        QTest::keyRelease(&canvas, Qt::Key_Alt);
        QCOMPARE(controller.currentFrame(), 29); // it stays where the drag ended
        QCOMPARE(state.color(), QColor(Qt::blue));    // no color was picked
        QCOMPARE(controller.undoText(), undoBefore);  // and nothing was painted
    }


    // A mask holds what is hidden, in black, and is white (nothing there) where the layer shows: on it the eraser hides
    // (paints black) and the brush puts the layer back (takes the black away), whatever the color selected.
    void onAMaskTheEraserHidesAndTheBrushShows()
    {
        tools::ToolState state;
        document::DocumentController controller;
        QImage red(300, 300, QImage::Format_ARGB32);
        red.fill(Qt::red);
        controller.importImage(red, QStringLiteral("x")); // centered on the 1920x1080 page
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        QVERIFY(controller.createLayerMask());
        const doc::Layer &layer = controller.currentDrawing()->layers.front();
        QVERIFY(layer.mask && layer.mask->isEmpty()); // starts white: everything shows

        const QTransform toView = canvas.view().documentToView();
        const QPoint start = toView.map(QPointF(900, 540)).toPoint();
        auto stroke = [&](tools::ToolId tool) {
            state.setActiveTool(tool);
            QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
            for (int i = 1; i <= 20; ++i)
                QTest::mouseMove(&canvas, start + QPoint(i * 2, 0));
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(40, 0));
        };
        const QPoint inside = toView.inverted().map(QPointF(start + QPoint(20, 0))).toPoint(); // on the stroke
        state.setColor(Qt::white); // the color does not matter

        stroke(tools::ToolId::Brush); // the brush on a mask with nothing hidden: nothing to take away
        QVERIFY(!layer.mask || layer.mask->pixel(inside.x(), inside.y()) == 0);

        stroke(tools::ToolId::Eraser); // the eraser hides
        const doc::Pixel hidden = layer.mask->pixel(inside.x(), inside.y());
        QVERIFY2((hidden >> 24) > 200 && (hidden & 0xffffff) == 0, "black");

        state.setColor(Qt::black);
        stroke(tools::ToolId::Brush); // the brush shows it again
        QVERIFY((layer.mask->pixel(inside.x(), inside.y()) >> 24) < 40);
        QCOMPARE(layer.image.pixel(inside.x(), inside.y()), doc::Pixel(0xffff0000)); // the layer itself is untouched
    }


    // Erasing the selection, or what is out of it, with the mask being drawn on hides it: the layer is not touched.
    void erasingTheSelectionOnAMaskHides()
    {
        document::DocumentController controller;
        QImage red(300, 300, QImage::Format_ARGB32);
        red.fill(Qt::red);
        controller.importImage(red, QStringLiteral("x")); // centered on the 1920x1080 page
        QVERIFY(controller.createLayerMask());
        const doc::Layer &layer = controller.currentDrawing()->layers.front();
        QPainterPath box;
        box.addRect(900, 500, 50, 50);
        controller.setSelection(box);
        QVERIFY(controller.eraseSelection());
        QCOMPARE(layer.image.pixel(920, 520), doc::Pixel(0xffff0000));
        QCOMPARE(layer.mask->pixel(920, 520), doc::Pixel(0xff000000));
        QCOMPARE(layer.mask->pixel(960, 520), doc::Pixel(0));
        controller.undo();
        QCOMPARE(layer.mask->pixel(920, 520), doc::Pixel(0));
        QVERIFY(controller.eraseOutsideSelection());
        QCOMPARE(layer.image.pixel(960, 520), doc::Pixel(0xffff0000));
        QCOMPARE(layer.mask->pixel(960, 520), doc::Pixel(0xff000000));
        QCOMPARE(layer.mask->pixel(920, 520), doc::Pixel(0));
    }

    // The vector button of the Layers panel adds a vector layer, with a name of its own.
    void theVectorButtonAddsAVectorLayer()
    {
        document::DocumentController controller;
        ui::LayersPanel panel(&controller);
        panel.resize(320, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 1, "Line").command);
        QCoreApplication::processEvents();
        auto *add = panel.findChild<QToolButton *>(QStringLiteral("addVector"));
        QVERIFY(add && add->isEnabled());
        add->click();
        add->click();
        QCoreApplication::processEvents();
        const doc::Drawing &drawing = *controller.currentDrawing();
        QCOMPARE(drawing.layers.size(), std::size_t(3));
        QVERIFY(drawing.layers[1].kind == doc::LayerKind::Vector && drawing.layers[2].kind == doc::LayerKind::Vector);
        QCOMPARE(drawing.layers[1].properties.name, std::string("Vector 1"));
        QCOMPARE(drawing.layers[2].properties.name, std::string("Vector 2"));
    }


    // The brush on a vector layer paints its pixels and keeps the stroke (its points and how to draw them again), both
    // in one undo step; the eraser keeps its strokes too, marked as erasing. The tools that work on pixels are refused.
    // The canvas has no end: the size of the project is only the frame of the scene. A stroke goes on past the page, on a
    // cel moved by its keys too (where its own pixels lie out of the page while it is shown inside); the fill of an
    // area that does not close stops where the canvas is seen.
    void theCanvasHasNoEnd()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        const int W = d.width();
        auto pixel = [&](int x, int y) {
            return controller.currentDrawing()->layer(controller.currentLayer())->image.pixel(x, y);
        };
        const QTransform toView = canvas.view().documentToView();
        const QRectF seen = canvas.view().viewToDocument().mapRect(QRectF(canvas.rect()));
        QVERIFY(seen.right() > W + 20); // some of the canvas out of the page is seen
        auto stroke = [&](const QPointF &from, const QPointF &to) {
            state.setActiveTool(tools::ToolId::Brush);
            QTest::mousePress(&canvas, Qt::LeftButton, {}, toView.map(from).toPoint());
            for (int i = 1; i <= 20; ++i)
                QTest::mouseMove(&canvas, toView.map(from + (to - from) * i / 20.0).toPoint());
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, toView.map(to).toPoint());
        };
        state.setSize(tools::ToolId::Brush, 20);
        const double outX = (W + seen.right()) / 2;
        stroke(QPointF(W - 100, 300), QPointF(seen.right() - 4, 300));
        QVERIFY(qAlpha(pixel(int(outX), 300)) > 100); // past the page

        // Moved 300 to the left by its keys: drawn on the page's right edge, its own pixels are 300 further right.
        doc::CelPose left;
        left.x = -300;
        QVERIFY(controller.setCelKey(controller.currentCel(), 0, left));
        QCoreApplication::processEvents();
        stroke(QPointF(W - 100, 600), QPointF(seen.right() - 4, 600));
        QVERIFY(qAlpha(pixel(int(outX) + 300, 600)) > 100);
        QVERIFY(controller.clearCelMotion(controller.currentCel()));

        // A fill out of the page, on an area that does not close: as far as the canvas is seen, not further.
        state.setActiveTool(tools::ToolId::Fill);
        tools::FillSettings fill = state.fillSettings();
        fill.allLayers = false;
        state.setFillSettings(fill);
        const QPoint click = toView.map(QPointF(outX, 900)).toPoint();
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, click);
        QVERIFY(qAlpha(pixel(int(outX), 900)) > 200);
        QVERIFY(qAlpha(pixel(100, 1000)) > 200);                    // the page too
        QCOMPARE(qAlpha(pixel(int(seen.right()) + 300, 900)), 0);   // not past what is seen
    }

    void aStrokeOnAVectorLayerIsKept()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };
        QVERIFY(layer().kind == doc::LayerKind::Vector);
        QCOMPARE(layer().properties.name, std::string("Vector 1"));
        QVERIFY(layer().strokes.empty() && layer().image.isEmpty());

        state.setColor(QColor(10, 120, 200));
        const QTransform toView = canvas.view().documentToView();
        const QPoint start = toView.map(QPointF(900, 540)).toPoint();
        auto stroke = [&](tools::ToolId tool) {
            state.setActiveTool(tool);
            QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
            for (int i = 1; i <= 20; ++i)
                QTest::mouseMove(&canvas, start + QPoint(i * 2, i));
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(40, 20));
        };
        stroke(tools::ToolId::Brush);
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const doc::VectorStroke &kept = layer().strokes.front();
        QVERIFY(kept.points.size() >= 10);
        QVERIFY(!kept.erase);
        QCOMPARE(QColor::fromRgba(kept.color), QColor(10, 120, 200));
        QCOMPARE(kept.size, state.settings(tools::ToolId::Brush).size);
        QVERIFY(!kept.brush.empty());
        QVERIFY(!layer().image.isEmpty()); // the pixels are there too, to be shown
        const doc::TileCoord tile = layer().image.tileCoords().front();

        stroke(tools::ToolId::Eraser);
        QCOMPARE(layer().strokes.size(), std::size_t(2));
        QVERIFY(layer().strokes.back().erase);

        controller.undo(); // the eraser stroke and the pixels it took, together
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        controller.undo();
        QVERIFY(layer().strokes.empty() && layer().image.isEmpty());
        controller.redo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QVERIFY(layer().image.tile(tile));

        // Not the tools that read or move the pixels: they would leave the strokes behind.
        QString reason;
        QVERIFY(!controller.beginPaint(true, &reason));
        QVERIFY(reason.contains(QStringLiteral("vector")));
        QCOMPARE(layer().strokes.size(), std::size_t(1));
    }


    // The strokes of a vector layer drawn again make the layer's pixels (that is what keeps them sharp), and
    // a transform scales them: the points and the brush size follow it, the pixels are made anew (a thin line stays as
    // thin as the size says, not stretched), and undo gives the strokes and the pixels back together.
    void aVectorLayerIsDrawnAgainWhenTransformed()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setColor(QColor(200, 30, 30));
        state.setActiveTool(tools::ToolId::Brush);
        const QTransform toView = canvas.view().documentToView();
        const QPoint start = toView.map(QPointF(900, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 30; ++i)
            QTest::mouseMove(&canvas, start + QPoint(i * 2, i % 7));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 2));
        QCOMPARE(layer().strokes.size(), std::size_t(1));

        // Drawn again from the strokes, the pixels are what the pen made.
        const QRect page(0, 0, d.width(), d.height());
        doc::TiledImage again;
        canvas::drawStrokes(again, layer().strokes, state, page);
        auto tiles = layer().image.tileCoords();
        QVERIFY(!tiles.empty());
        int worst = 0;
        for (const doc::TileCoord &c : tiles)
            for (int y = 0; y < doc::kTileSize; ++y)
                for (int x = 0; x < doc::kTileSize; ++x) {
                    const int px = c.x * doc::kTileSize + x, py = c.y * doc::kTileSize + y;
                    worst = std::max(worst, std::abs(int(doc::alphaOf(layer().image.pixel(px, py)))
                                                     - int(doc::alphaOf(again.pixel(px, py)))));
                }
        QVERIFY2(worst <= 2, qPrintable(QStringLiteral("alpha differs by %1").arg(worst)));

        // Scaled to twice the size, from the top left.
        const std::vector<doc::VectorStroke> original = layer().strokes;
        const doc::TiledImage originalImage = layer().image;
        state.setActiveTool(tools::ToolId::Transform);
        canvas::TransformTool tool(&controller, &state, [](const QString &) {}, [] {});
        tool.setDeferredRendering(false);
        tool.activated();
        const QRect box = tool.box();
        QVERIFY(!box.isEmpty());
        const QPointF corner(box.x() + box.width(), box.y() + box.height());
        tool.press(corner, Qt::NoModifier);
        tool.move(corner + QPointF(box.width(), box.height()), Qt::NoModifier);
        tool.release(corner + QPointF(box.width(), box.height()), Qt::NoModifier);
        tool.commit();
        QCoreApplication::processEvents();

        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const doc::VectorStroke &scaled = layer().strokes.front();
        QCOMPARE(scaled.points.size(), original.front().points.size());
        QVERIFY(std::abs(scaled.size - 2.0 * original.front().size) < 1e-6);
        const brush::BrushInput &was = original.front().points[5], &now = scaled.points[5];
        QVERIFY(std::abs(now.x - (box.x() + 2.0 * (was.x - box.x()))) < 1e-6);
        QVERIFY(std::abs(now.y - (box.y() + 2.0 * (was.y - box.y()))) < 1e-6);
        // The pixels are the new strokes drawn: the same as drawing them again.
        doc::TiledImage fresh;
        canvas::drawStrokes(fresh, layer().strokes, state, page);
        QCOMPARE(layer().image.pixel(int(now.x), int(now.y)), fresh.pixel(int(now.x), int(now.y)));
        QVERIFY(qAlpha(layer().image.pixel(int(now.x), int(now.y))) > 200);

        controller.undo(); // the strokes and the pixels, together
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QCOMPARE(layer().strokes.front().size, original.front().size);
        QCOMPARE(layer().strokes.front().points[5].x, was.x);
        QCOMPARE(layer().image.tileCoords().size(), originalImage.tileCoords().size());
        controller.redo();
        QVERIFY(std::abs(layer().strokes.front().size - 2.0 * original.front().size) < 1e-6);
    }

    // The Move tool and "clear layer" work on a vector layer too: the strokes go with the pixels, or are cleared.
    void aVectorLayerMovesAndClears()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setColor(QColor(200, 30, 30));
        state.setActiveTool(tools::ToolId::Brush);
        const QTransform toView = canvas.view().documentToView();
        const QPoint start = toView.map(QPointF(900, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 30; ++i)
            QTest::mouseMove(&canvas, start + QPoint(i * 2, i % 7));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 2));
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const std::vector<doc::VectorStroke> original = layer().strokes;
        const doc::TiledImage originalImage = layer().image;

        // Moved 40 px to the right and 25 down.
        {
            canvas::MoveTool move(&controller, [](const QString &) {});
            move.press(QPointF(100, 100), Qt::NoModifier);
            QVERIFY(move.isActive());
            move.move(QPointF(140, 125), Qt::NoModifier);
            move.release(QPointF(140, 125), Qt::NoModifier);
        }
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QCOMPARE(layer().strokes.front().points[5].x, original.front().points[5].x + 40.0);
        QCOMPARE(layer().strokes.front().points[5].y, original.front().points[5].y + 25.0);
        QCOMPARE(layer().strokes.front().size, original.front().size);
        controller.undo();
        QCOMPARE(layer().strokes.front().points[5].x, original.front().points[5].x);
        QCOMPARE(layer().image.tileCoords().size(), originalImage.tileCoords().size());
        controller.redo();
        QCOMPARE(layer().strokes.front().points[5].x, original.front().points[5].x + 40.0);

        // With a selection only the part of the strokes inside it moves: they are cut along the outline.
        {
            const double midX = layer().strokes.front().points[15].x;
            const double minX = layer().strokes.front().points.front().x;
            const double y0 = layer().strokes.front().points.front().y;
            QPainterPath area;
            area.addRect(0, 0, midX, d.height());
            controller.setSelection(area);
            canvas::MoveTool selected(&controller, [](const QString &) {});
            selected.press(QPointF(minX, y0), Qt::NoModifier);
            QVERIFY(selected.isActive());
            selected.move(QPointF(minX, y0 + 80), Qt::NoModifier);
            selected.release(QPointF(minX, y0 + 80), Qt::NoModifier);
            int down = 0, still = 0;
            for (const doc::VectorStroke &piece : layer().strokes)
                for (const brush::BrushInput &in : piece.points) {
                    if (in.x < midX - 3 && std::abs(in.y - (y0 + 80)) < 30)
                        ++down;
                    else if (in.x > midX + 3)
                        ++still;
                }
            QVERIFY(layer().strokes.size() >= 2);
            QVERIFY(down > 0);
            QVERIFY(still > 0);
            controller.undo();
            QCOMPARE(layer().strokes.size(), std::size_t(1));
            controller.clearSelection();
        }

        // Copying what is under a selection makes a vector layer with the strokes (cut along the outline).
        QString why;
        QPainterPath left; // the left half of the stroke
        const double midX = layer().strokes.front().points[15].x;
        left.addRect(0, 0, midX, d.height());
        controller.setSelection(left);
        QVERIFY(controller.copySelectionToLayer(&why));
        QCOMPARE(controller.currentDrawing()->layers.size(), std::size_t(3));
        QCOMPARE(layer().kind, doc::LayerKind::Vector);
        QVERIFY(!layer().strokes.empty());
        for (const doc::VectorStroke &piece : layer().strokes)
            for (const brush::BrushInput &in : piece.points)
                QVERIFY(in.x <= midX + 0.5);
        QVERIFY(!layer().image.isEmpty());
        controller.undo(); // the copy layer
        QCOMPARE(controller.currentDrawing()->layers.size(), std::size_t(2));
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        // Cut: the source keeps only the part outside, the new layer has the rest.
        QVERIFY(controller.cutSelectionToLayer(&why));
        QCOMPARE(controller.currentDrawing()->layers.size(), std::size_t(3));
        const doc::Layer &cutLayer = layer();
        QCOMPARE(cutLayer.kind, doc::LayerKind::Vector);
        const doc::Layer &source = controller.currentDrawing()->layers[1];
        QVERIFY(!source.strokes.empty());
        for (const doc::VectorStroke &piece : source.strokes)
            for (const brush::BrushInput &in : piece.points)
                QVERIFY(in.x >= midX - 0.5);
        controller.undo();
        QCOMPARE(controller.currentDrawing()->layers.size(), std::size_t(2));
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QCOMPARE(layer().strokes.front().points.size(), original.front().points.size());
        controller.clearSelection();

        // Clearing the layer takes its strokes too, and undo brings them back.
        QVERIFY(controller.canClearCurrentLayer());
        QVERIFY(controller.clearCurrentLayer());
        QVERIFY(layer().strokes.empty());
        QVERIFY(layer().image.isEmpty());
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QVERIFY(!layer().image.isEmpty());
    }


    // The vector eraser: the touched part, up to the crossing with another stroke, or the whole line.
    void theVectorEraserTakesAwayStrokesOrParts()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        // A horizontal line, and a vertical one across its middle.
        state.setActiveTool(tools::ToolId::Brush);
        const QPoint start = canvas.view().documentToView().map(QPointF(900, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 60; ++i)
            QTest::mouseMove(&canvas, start + QPoint(i, 0));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 0));
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start + QPoint(30, -30));
        for (int i = 1; i <= 60; ++i)
            QTest::mouseMove(&canvas, start + QPoint(30, -30 + i));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(30, 30));
        QCOMPARE(layer().strokes.size(), std::size_t(2));
        const double lineY = layer().strokes[0].points.front().y;
        const double crossX = layer().strokes[1].points.front().x;
        const double startX = layer().strokes[0].points.front().x;
        const QPointF touch(startX + (crossX - startX) / 2.0, lineY); // on the line, left of the crossing

        state.setSize(tools::ToolId::Eraser, 10);
        auto erase = [&](tools::VectorEraserSettings::Mode mode) {
            state.setVectorEraser({mode});
            canvas::VectorEraseTool tool(&controller, &state, [](const QString &) {});
            tool.press(touch, Qt::NoModifier);
            QVERIFY(tool.isActive());
            tool.move(touch + QPointF(2, 0), Qt::NoModifier);
            tool.release(touch + QPointF(2, 0), Qt::NoModifier);
        };

        erase(tools::VectorEraserSettings::Mode::Part);
        QCOMPARE(layer().strokes.size(), std::size_t(3)); // the line in two pieces, and the vertical one
        for (const doc::VectorStroke &piece : layer().strokes)
            for (const brush::BrushInput &in : piece.points)
                QVERIFY(std::abs(in.x - touch.x()) > 4.0 || std::abs(in.y - lineY) > 4.0);
        QVERIFY(qAlpha(layer().image.pixel(int(touch.x()), int(lineY))) == 0);
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(2));
        QVERIFY(qAlpha(layer().image.pixel(int(touch.x()), int(lineY))) > 100);

        erase(tools::VectorEraserSettings::Mode::ToIntersection);
        QCOMPARE(layer().strokes.size(), std::size_t(2)); // what is left of the line, and the vertical one
        for (const brush::BrushInput &in : layer().strokes[0].points)
            QVERIFY(in.x >= crossX - 1.0); // from the crossing on
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(2));
        QCOMPARE(layer().strokes[0].points.front().x, startX);

        erase(tools::VectorEraserSettings::Mode::WholeLine);
        QCOMPARE(layer().strokes.size(), std::size_t(1)); // the vertical one stays
        QCOMPARE(layer().strokes[0].points.front().x, crossX);
        controller.undo();
        controller.redo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));
    }

    // The anchors chosen show their Bezier handles, and each run of them the handle of the anchor next to each end, towards
    // it; a handle dragged bends the line on its side, one undo step; dropped on its anchor it goes into it (a corner, the
    // handle not shown), and Alt+drag from the anchor pulls the handles out again (smooth); Alt+click still takes it away.
    void correctLineShowsBezierHandles()
    {
        tools::ToolState state;
        document::DocumentController controller;
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        doc::VectorStroke wave; // a wave of several turns: a curve to each (a cubic follows about half a turn of it)
        for (int i = 0; i <= 400; ++i) {
            brush::BrushInput in;
            in.x = 100 + 2.0 * i;
            in.y = 300 + 40 * std::sin(i / 12.0);
            in.pressure = 1;
            wave.points.push_back(in);
        }
        d.layer(controller.currentCel(), controller.currentDrawingId(), controller.currentLayer())->strokes.push_back(wave);
        auto strokes = [&]() -> const std::vector<doc::VectorStroke> & {
            return controller.currentDrawing()->layer(controller.currentLayer())->strokes;
        };
        state.setActiveTool(tools::ToolId::VectorPoint);
        state.setVectorPoints({tools::VectorPointSettings::Mode::Move});
        canvas::VectorPointTool tool(&controller, &state, [](const QString &) {});
        auto click = [&](const QPointF &at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            tool.press(at, modifiers);
            if (tool.isActive())
                tool.release(at, modifiers);
        };
        click(QPointF(wave.points[10].x, wave.points[10].y));
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0}));
        const int n = int(tool.anchorsOf(0).size());
        QVERIFY2(n >= 5, qPrintable(QString::number(n)));
        using H = canvas::VectorPointTool::HandleRef;
        QVERIFY(tool.shownHandles().empty()); // no anchor chosen: none

        // A lone anchor: its two handles, and one on each anchor beside it, towards it.
        click(*tool.anchorPoint(0, 2));
        QCOMPARE(tool.shownHandles(), (std::vector<H>{{0, 1, true}, {0, 2, false}, {0, 2, true}, {0, 3, false}}));
        // A run (2 to 3): the handles of both, and of 1 and 4 towards it.
        click(*tool.anchorPoint(0, 3), Qt::ShiftModifier);
        QCOMPARE(tool.chosenAnchors(), (std::set<int>{2, 3}));
        QCOMPARE(tool.shownHandles(),
                 (std::vector<H>{{0, 1, true}, {0, 2, false}, {0, 2, true}, {0, 3, false}, {0, 3, true}, {0, 4, false}}));
        // At the end of the line: only the ones that have a run.
        click(*tool.anchorPoint(0, 0));
        QCOMPARE(tool.shownHandles(), (std::vector<H>{{0, 0, true}, {0, 1, false}}));
        // Other modes show none.
        state.setVectorPoints({tools::VectorPointSettings::Mode::Width});
        QVERIFY(tool.shownHandles().empty());
        state.setVectorPoints({tools::VectorPointSettings::Mode::Move});

        // A handle dragged: the line bends on its side, the anchors stay; one undo step.
        click(*tool.anchorPoint(0, 2));
        const std::vector<doc::VectorStroke> before = strokes();
        const std::vector<int> anchors = tool.anchorsOf(0);
        const QPointF grip = *tool.handlePoint({0, 2, true});
        tool.press(grip, Qt::NoModifier);
        QVERIFY(tool.isActive());
        tool.move(grip + QPointF(0, 40), Qt::NoModifier);
        QCOMPARE(*tool.handlePoint({0, 2, true}), grip + QPointF(0, 40)); // under the pen while dragged
        tool.release(grip + QPointF(0, 40), Qt::NoModifier);
        QCOMPARE(*tool.handlePoint({0, 2, true}), grip + QPointF(0, 40)); // where it was let go, not where a fit finds it
        const doc::VectorStroke &bent = strokes()[0];
        const std::vector<int> now = tool.anchorsOf(0); // (the run grew: points put in, the anchors after it moved along)
        QCOMPARE(now.size(), anchors.size());
        for (int k : {0, 1, 2, 3, n - 1}) // the anchors stay where they were
            QCOMPARE(*tool.anchorPoint(0, k), QPointF(before[0].points[std::size_t(anchors[std::size_t(k)])].x,
                                                      before[0].points[std::size_t(anchors[std::size_t(k)])].y));
        double furthest = 0;
        for (int i = now[2]; i <= now[3]; ++i)
            furthest = std::max(furthest, bent.points[std::size_t(i)].y - before[0].points[std::size_t(anchors[2])].y);
        QVERIFY(furthest > 3.0);
        controller.undo();
        QCOMPARE(strokes(), before);

        // Dropped on its anchor: into it, the anchor a corner, the handle no longer shown (the other side stays).
        const QPointF anchor2 = *tool.anchorPoint(0, 2);
        const QPointF inHandle = *tool.handlePoint({0, 2, false});
        tool.press(grip, Qt::NoModifier);
        tool.move(anchor2 + QPointF(2, 1), Qt::NoModifier); // near enough: it snaps in
        QCOMPARE(*tool.handlePoint({0, 2, true}), anchor2);
        tool.release(anchor2 + QPointF(2, 1), Qt::NoModifier);
        QVERIFY(strokes()[0].points[std::size_t(anchors[2])].corner);
        const std::vector<H> shown = tool.shownHandles();
        QVERIFY(std::find(shown.begin(), shown.end(), H{0, 2, true}) == shown.end());
        QVERIFY(std::find(shown.begin(), shown.end(), H{0, 2, false}) != shown.end());
        QVERIFY(QLineF(*tool.handlePoint({0, 2, false}), inHandle).length() < 2.0); // the other side as it was
        const std::vector<doc::VectorStroke> cornered = strokes();

        // Alt+drag from the anchor: the handles out of it, opposite each other, the anchor smooth again.
        tool.press(anchor2, Qt::AltModifier);
        QVERIFY(tool.isActive());
        tool.move(anchor2 + QPointF(8, 0), Qt::AltModifier); // (the anchors beside it are 20 px away)
        tool.release(anchor2 + QPointF(8, 0), Qt::AltModifier);
        QVERIFY(!strokes()[0].points[std::size_t(anchors[2])].corner);
        QCOMPARE(int(tool.anchorsOf(0).size()), n); // not taken away
        const QPointF out = *tool.handlePoint({0, 2, true}), in = *tool.handlePoint({0, 2, false});
        QVERIFY2(QLineF(out, anchor2 + QPointF(8, 0)).length() < 2.0, qPrintable(QStringLiteral("%1,%2").arg(out.x()).arg(out.y())));
        QVERIFY2(QLineF(in, anchor2 - QPointF(8, 0)).length() < 2.0, qPrintable(QStringLiteral("%1,%2").arg(in.x()).arg(in.y())));
        controller.undo();
        QCOMPARE(strokes(), cornered);
        controller.undo();
        QCOMPARE(strokes(), before);

        // Alt+click, no drag: the anchor goes.
        click(*tool.anchorPoint(0, 2));
        click(*tool.anchorPoint(0, 2), Qt::AltModifier);
        QCOMPARE(int(tool.anchorsOf(0).size()), n - 1);
        controller.undo();
        QCOMPARE(strokes(), before);
    }

    // Correct line with several strokes chosen (Shift+click on a stroke: one more, or taken away): their anchors all
    // show and move together; an end dragged onto an end of another stroke chosen makes the two one, as one undo step,
    // without thinning where they meet; dropped elsewhere, the end is only moved.
    void correctLineChoosesSeveralStrokesAndMergesThem()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto strokes = [&]() -> const std::vector<doc::VectorStroke> & {
            return controller.currentDrawing()->layer(controller.currentLayer())->strokes;
        };
        auto layerImage = [&]() -> const doc::TiledImage & {
            return controller.currentDrawing()->layer(controller.currentLayer())->image;
        };
        state.setActiveTool(tools::ToolId::Brush);
        const QTransform toView = canvas.view().documentToView();
        auto line = [&](QPointF from, QPointF to) {
            const QPoint a = toView.map(from).toPoint(), b = toView.map(to).toPoint();
            QTest::mousePress(&canvas, Qt::LeftButton, {}, a);
            for (int i = 1; i <= 30; ++i)
                QTest::mouseMove(&canvas, a + (b - a) * i / 30);
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, b);
        };
        line({800, 540}, {900, 540});
        line({1000, 540}, {1100, 540});
        line({800, 700}, {900, 700}); // a third, not chosen
        QCOMPARE(strokes().size(), std::size_t(3));
        // The pen's pressure let fall at the ends, as a pen put down and lifted does (the mouse draws at full pressure).
        for (std::size_t s : {0u, 1u}) {
            doc::VectorStroke &stroke = d.layer(controller.currentCel(), controller.currentDrawingId(),
                                                controller.currentLayer())->strokes[s];
            const std::size_t n = stroke.points.size();
            for (std::size_t i = 0; i < n; ++i)
                stroke.points[i].pressure = 0.15 + 0.85 * std::sin(std::numbers::pi * double(i) / double(n - 1));
        }
        const std::vector<doc::VectorStroke> drawn = strokes();
        const QPointF firstEnd(drawn[0].points.back().x, drawn[0].points.back().y);
        const QPointF secondStart(drawn[1].points.front().x, drawn[1].points.front().y);

        state.setActiveTool(tools::ToolId::VectorPoint);
        state.setVectorPoints({tools::VectorPointSettings::Mode::Move});
        canvas::VectorPointTool tool(&controller, &state, [](const QString &) {});
        tool.setViewZoom(canvas.view().zoom());
        auto click = [&](const QPointF &at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            tool.press(at, modifiers);
            if (tool.isActive())
                tool.release(at, modifiers);
        };
        const QPointF onFirst(850, drawn[0].points[drawn[0].points.size() / 2].y);
        const QPointF onSecond(1050, drawn[1].points[drawn[1].points.size() / 2].y);
        click(onFirst);
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0}));
        click(onSecond, Qt::ShiftModifier);
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        QCOMPARE(tool.chosenStroke(), 1);
        click(QPointF(850, drawn[2].points.front().y), Qt::ShiftModifier);
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1, 2}));
        click(QPointF(850, drawn[2].points.front().y), Qt::ShiftModifier); // taken away again
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        QCOMPARE(strokes(), drawn); // choosing changes nothing

        // Anchors of both chosen: they move together, as one step.
        QVERIFY(tool.chooseAllAnchors());
        QCOMPARE(int(tool.chosenAnchorRefs().size()), int(tool.anchorsOf(0).size() + tool.anchorsOf(1).size()));
        const QPointF grip = *tool.anchorPoint(0, 0);
        tool.press(grip, Qt::NoModifier);
        tool.move(grip + QPointF(0, -30), Qt::NoModifier);
        tool.release(grip + QPointF(0, -30), Qt::NoModifier);
        QCOMPARE(strokes()[0].points.front().y, drawn[0].points.front().y - 30);
        QCOMPARE(strokes()[1].points.back().y, drawn[1].points.back().y - 30);
        QCOMPARE(strokes()[2], drawn[2]);
        controller.undo();
        QCOMPARE(strokes(), drawn);
        // Shift+click on a point of the other stroke: one more, those chosen on the first stay; a range on it from there.
        {
            using Ref = canvas::VectorPointTool::AnchorRef;
            click(QPointF(500, 300)); // nothing there: nothing chosen
            click(onFirst, Qt::ShiftModifier);
            click(onSecond, Qt::ShiftModifier);
            QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
            click(*tool.anchorPoint(0, 1));
            QCOMPARE(tool.chosenAnchorRefs(), std::set<Ref>({{0, 1}}));
            click(*tool.anchorPoint(1, 0), Qt::ShiftModifier);
            QCOMPARE(tool.chosenAnchorRefs(), std::set<Ref>({{0, 1}, {1, 0}}));
            const int lastOfSecond = int(tool.anchorsOf(1).size()) - 1;
            QVERIFY(lastOfSecond >= 1);
            click(*tool.anchorPoint(1, lastOfSecond), Qt::ShiftModifier);
            std::set<Ref> range{{0, 1}};
            for (int k = 0; k <= lastOfSecond; ++k)
                range.insert({1, k});
            QCOMPARE(tool.chosenAnchorRefs(), range);
            const QPointF grip = *tool.anchorPoint(0, 1);
            tool.press(grip, Qt::NoModifier);
            tool.move(grip + QPointF(0, -30), Qt::NoModifier);
            tool.release(grip + QPointF(0, -30), Qt::NoModifier);
            QVERIFY(strokes()[0] != drawn[0]);
            QVERIFY(strokes()[1] != drawn[1]);
            controller.undo();
            QCOMPARE(strokes(), drawn);
        }

        // Lasso: a loop round anchors of the strokes chosen chooses them (Shift more, Alt fewer); the others move them.
        state.setVectorPoints({tools::VectorPointSettings::Mode::Lasso});
        auto lasso = [&](const QRectF &box, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            const QPointF corners[] = {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft(), box.topLeft()};
            tool.press(corners[0], modifiers);
            QVERIFY(tool.isActive());
            for (int c = 1; c < 5; ++c)
                for (int i = 1; i <= 10; ++i)
                    tool.move(corners[c - 1] + (corners[c] - corners[c - 1]) * i / 10, modifiers);
            QVERIFY(tool.lassoPoints().size() > 4);
            tool.release(corners[4], modifiers);
            QVERIFY(!tool.isActive());
        };
        auto inside = [&](const QRectF &box) {
            std::set<canvas::VectorPointTool::AnchorRef> out;
            for (int s : {0, 1})
                for (int k = 0; k < int(tool.anchorsOf(s).size()); ++k)
                    if (box.contains(*tool.anchorPoint(s, k)))
                        out.insert({s, k});
            return out;
        };
        const QRectF leftHalf(790, 500, 70, 80), rightLine(990, 500, 120, 80);
        QVERIFY(!inside(leftHalf).empty() && !inside(rightLine).empty());
        lasso(leftHalf);
        QCOMPARE(tool.chosenAnchorRefs(), inside(leftHalf));
        QVERIFY(int(tool.chosenAnchorRefs().size()) < int(tool.anchorsOf(0).size())); // not the whole line
        lasso(rightLine, Qt::ShiftModifier);
        std::set<canvas::VectorPointTool::AnchorRef> both = inside(leftHalf);
        both.merge(inside(rightLine));
        QCOMPARE(tool.chosenAnchorRefs(), both);
        lasso(rightLine, Qt::AltModifier);
        QCOMPARE(tool.chosenAnchorRefs(), inside(leftHalf));
        // Each choice is an undo step: back to the points chosen before, and on again.
        QCOMPARE(controller.undoText(), QStringLiteral("Undo selection"));
        controller.undo();
        QCOMPARE(tool.chosenAnchorRefs(), both);
        controller.undo();
        QCOMPARE(tool.chosenAnchorRefs(), inside(leftHalf));
        controller.redo();
        controller.redo();
        QCOMPARE(tool.chosenAnchorRefs(), inside(leftHalf));
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        QCOMPARE(strokes(), drawn); // choosing changes nothing
        click(QPointF(850, drawn[2].points.front().y), Qt::ShiftModifier); // a click still chooses a stroke
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1, 2}));
        click(QPointF(850, drawn[2].points.front().y), Qt::ShiftModifier);
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        state.setVectorPoints({tools::VectorPointSettings::Mode::Move});
        const QPointF held = *tool.anchorPoint(0, 0);
        tool.press(held, Qt::NoModifier);
        tool.move(held + QPointF(0, -20), Qt::NoModifier);
        tool.release(held + QPointF(0, -20), Qt::NoModifier);
        QCOMPARE(strokes()[0].points.front().y, drawn[0].points.front().y - 20);
        QCOMPARE(strokes()[0].points.back().y, drawn[0].points.back().y); // outside the loop: stays
        QCOMPARE(strokes()[1], drawn[1]);
        controller.undo();
        QCOMPARE(strokes(), drawn);
        // A stroke not chosen that the loop touches, even in part: chosen with all its anchors.
        state.setVectorPoints({tools::VectorPointSettings::Mode::Lasso});
        lasso(QRectF(780, 680, 70, 40)); // half of the third (not chosen)
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1, 2}));
        controller.undo(); // the stroke taken by the loop is no longer chosen
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        controller.redo();
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1, 2}));
        std::set<canvas::VectorPointTool::AnchorRef> all;
        for (int k = 0; k < int(tool.anchorsOf(2).size()); ++k)
            all.insert({2, k});
        QCOMPARE(tool.chosenAnchorRefs(), all);
        click(QPointF(850, drawn[2].points.front().y), Qt::ShiftModifier);
        lasso(QRectF(840, 690, 20, 20)); // only crossing it, no point inside... or a few: chosen all the same
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1, 2}));
        QCOMPARE(tool.chosenAnchorRefs(), all);
        click(QPointF(850, drawn[2].points.front().y), Qt::ShiftModifier);
        lasso(QRectF(780, 720, 140, 40)); // near it, not on it: not chosen
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        QVERIFY(tool.chosenAnchorRefs().empty());
        QCOMPARE(strokes(), drawn);
        // Lasso points inside: a stroke the loop touches is chosen with only its anchors inside the loop.
        state.setVectorPoints({tools::VectorPointSettings::Mode::LassoInside});
        lasso(QRectF(780, 680, 70, 40));
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1, 2}));
        QVERIFY(!tool.chosenAnchorRefs().empty());
        QVERIFY(tool.chosenAnchorRefs().size() < all.size());
        for (const canvas::VectorPointTool::AnchorRef &a : tool.chosenAnchorRefs()) {
            QCOMPARE(a.stroke, 2);
            QVERIFY(QRectF(780, 680, 70, 40).contains(*tool.anchorPoint(2, a.k)));
        }
        click(QPointF(850, drawn[2].points.front().y), Qt::ShiftModifier);
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        state.setVectorPoints({tools::VectorPointSettings::Mode::Lasso});
        // A stroke of the eraser (or a shape of colour) is no line to correct: the loop does not take it, as a click does not.
        doc::VectorStroke &third = d.layer(controller.currentCel(), controller.currentDrawingId(),
                                           controller.currentLayer())->strokes[2];
        third.erase = true;
        lasso(QRectF(780, 680, 70, 40));
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        third.erase = false;
        third.fill = true;
        lasso(QRectF(780, 680, 70, 40));
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0, 1}));
        third.fill = false;
        state.setVectorPoints({tools::VectorPointSettings::Mode::Move});

        // An end dropped away from any end: only moved.
        const int last = int(tool.anchorsOf(0).size()) - 1;
        QCOMPARE(*tool.anchorPoint(0, last), firstEnd);
        tool.press(firstEnd, Qt::NoModifier);
        tool.move(firstEnd + QPointF(30, 60), Qt::NoModifier);
        tool.release(firstEnd + QPointF(30, 60), Qt::NoModifier);
        QCOMPARE(strokes().size(), std::size_t(3));
        QCOMPARE(QPointF(strokes()[0].points.back().x, strokes()[0].points.back().y), firstEnd + QPointF(30, 60));
        controller.undo();
        QCOMPARE(strokes(), drawn);

        // Dropped on the start of the other one: the two made one.
        tool.press(firstEnd, Qt::NoModifier);
        tool.move((firstEnd + secondStart) / 2, Qt::NoModifier);
        canvas.repaint();
        tool.move(secondStart + QPointF(1, 1), Qt::NoModifier);
        QVERIFY(strokes().size() == 3); // not yet
        tool.release(secondStart + QPointF(1, 1), Qt::NoModifier);
        QCOMPARE(strokes().size(), std::size_t(2));
        const doc::VectorStroke &merged = strokes()[0];
        QCOMPARE(merged.points.front().x, drawn[0].points.front().x);
        QCOMPARE(merged.points.back().x, drawn[1].points.back().x);
        QCOMPARE(strokes()[1], drawn[2]);
        QCOMPARE(tool.chosenStrokes(), std::vector<int>({0}));
        // No thinning where they met: on the gap and the last pixels of each line the pressure stays about what the
        // lines had a little before their ends (it fell to 0.15 at them).
        double lowest = 1.0;
        for (const brush::BrushInput &in : merged.points)
            if (in.x > firstEnd.x() - 8 && in.x < secondStart.x() + 8)
                lowest = std::min(lowest, in.pressure);
        QVERIFY2(lowest > 0.8, qPrintable(QString::number(lowest)));
        const QPoint middle = ((firstEnd + secondStart) / 2).toPoint();
        QVERIFY(qAlpha(layerImage().pixel(middle.x(), middle.y())) > 0); // the gap drawn

        controller.undo(); // one step
        QCOMPARE(strokes(), drawn);
        QCOMPARE(qAlpha(layerImage().pixel(middle.x(), middle.y())), 0);
    }


    // Correct line: Shift+click chooses the anchors from the one clicked last to this one, Ctrl+click one more or takes
    // it away, Ctrl+A (Select all, with the tool) every anchor of the stroke chosen.
    void correctLineChoosesRangesAndAllAnchors()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();

        state.setActiveTool(tools::ToolId::Brush); // a zigzag: an anchor at each turn
        const QPoint start = canvas.view().documentToView().map(QPointF(800, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 240; ++i) // (each turn sharp: a curve cannot go round it, an anchor is there)
            QTest::mouseMove(&canvas, start + QPoint(i, (i / 20) % 2 ? 20 - i % 20 : i % 20));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(240, 0));
        QCOMPARE(controller.currentDrawing()->layer(controller.currentLayer())->strokes.size(), std::size_t(1));

        state.setActiveTool(tools::ToolId::VectorPoint);
        canvas::VectorPointTool points(&controller, &state, [](const QString &) {});
        points.setViewZoom(canvas.view().zoom());
        auto click = [&](const QPointF &at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            points.press(at, modifiers);
            if (points.isActive())
                points.release(at, modifiers);
        };
        QVERIFY(!points.chooseAllAnchors()); // no stroke chosen yet
        const doc::VectorStroke &stroke = controller.currentDrawing()->layer(controller.currentLayer())->strokes[0];
        const brush::BrushInput &first = stroke.points.front();
        click(QPointF(first.x, first.y));
        QCOMPARE(points.chosenStroke(), 0);
        const int count = int(points.anchors().size());
        QVERIFY2(count >= 5, qPrintable(QString::number(count)));

        click(*points.anchorPoint(1));
        QCOMPARE(points.chosenAnchors(), std::set<int>({1}));
        click(*points.anchorPoint(3), Qt::ShiftModifier);
        QCOMPARE(points.chosenAnchors(), std::set<int>({1, 2, 3}));
        click(*points.anchorPoint(0), Qt::ShiftModifier); // from the same anchor, the other way
        QCOMPARE(points.chosenAnchors(), std::set<int>({0, 1}));
        click(*points.anchorPoint(4), Qt::ControlModifier);
        QCOMPARE(points.chosenAnchors(), std::set<int>({0, 1, 4}));
        click(*points.anchorPoint(1), Qt::ControlModifier); // taken away
        QCOMPARE(points.chosenAnchors(), std::set<int>({0, 4}));
        click(*points.anchorPoint(2), Qt::ShiftModifier); // from the anchor Ctrl+clicked last
        QCOMPARE(points.chosenAnchors(), std::set<int>({1, 2}));

        QVERIFY(points.chooseAllAnchors());
        QCOMPARE(int(points.chosenAnchors().size()), count);

        // Through the canvas: Select all with the tool chooses the anchors, not an area of the page.
        const QPoint onFirst = canvas.view().documentToView().map(QPointF(first.x, first.y)).toPoint();
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, onFirst);
        QVERIFY(canvas.selectAllInTool());
        QVERIFY(!controller.hasSelection());
        state.setActiveTool(tools::ToolId::Brush);
        QVERIFY(!canvas.selectAllInTool());
    }


    // Correct line: a click chooses a stroke of the vector layer; on its line a press adds a control point and the
    // drag bends the line (the pixels drawn again), Alt+click takes the point away, the width and the corner change
    // at a point, and a click cuts the line. Each change is one undo step.
    // Correct line: an end dropped on the other end of its line closes it; Cut opens the loop again; one step each, and
    // the loop is saved with the project.
    void correctLineClosesALineAndCutsItOpen()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto strokes = [&]() -> const std::vector<doc::VectorStroke> & {
            return controller.currentDrawing()->layer(controller.currentLayer())->strokes;
        };
        state.setActiveTool(tools::ToolId::Brush);
        const QTransform toView = canvas.view().documentToView();
        const std::vector<QPointF> corners{{900, 540}, {1100, 540}, {1100, 700}, {900, 700}, {900, 580}};
        QTest::mousePress(&canvas, Qt::LeftButton, {}, toView.map(corners.front()).toPoint());
        for (std::size_t c = 1; c < corners.size(); ++c)
            for (int i = 1; i <= 20; ++i)
                QTest::mouseMove(&canvas, toView.map(corners[c - 1] + (corners[c] - corners[c - 1]) * i / 20.0).toPoint());
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, toView.map(corners.back()).toPoint());
        QCOMPARE(strokes().size(), std::size_t(1));
        const std::vector<doc::VectorStroke> drawn = strokes();

        state.setActiveTool(tools::ToolId::VectorPoint);
        state.setVectorPoints({tools::VectorPointSettings::Mode::Move});
        canvas::VectorPointTool tool(&controller, &state, [](const QString &) {});
        tool.setViewZoom(canvas.view().zoom());
        auto drag = [&](const QPointF &from, const QPointF &to) {
            tool.press(from, Qt::NoModifier);
            if (tool.isActive()) {
                tool.move((from + to) / 2, Qt::NoModifier);
                tool.move(to, Qt::NoModifier);
                tool.release(to, Qt::NoModifier);
            }
        };
        drag(QPointF(1000, drawn[0].points.front().y), QPointF(1000, drawn[0].points.front().y)); // chosen
        QCOMPARE(tool.chosenStroke(), 0);
        const int last = int(tool.anchors().size()) - 1;
        const QPointF end = *tool.anchorPoint(last), start = *tool.anchorPoint(0);
        drag(end, start);
        QCOMPARE(strokes().size(), std::size_t(1));
        QVERIFY(strokes()[0].closed);
        QCOMPARE(strokes()[0].points.front().x, strokes()[0].points.back().x);
        const std::vector<doc::VectorStroke> loop = strokes();
        controller.undo();
        QCOMPARE(strokes(), drawn);
        controller.redo();
        QCOMPARE(strokes(), loop);

        // The joint's node dragged: the loop goes with it.
        const QPointF joint = *tool.anchorPoint(0);
        drag(joint, joint + QPointF(-20, -20));
        QVERIFY(strokes()[0].closed);
        QCOMPARE(strokes()[0].points.front().x, strokes()[0].points.back().x);
        QCOMPARE(strokes()[0].points.front().y, strokes()[0].points.back().y);
        controller.undo();
        QCOMPARE(strokes(), loop);

        QTemporaryDir dir;
        QString error;
        QVERIFY2(io::saveProject(controller.document(), dir.filePath("loop.moth"), &error), qPrintable(error));
        const auto loaded = io::loadProject(dir.filePath("loop.moth"), &error);
        QVERIFY2(loaded, qPrintable(error));
        QCOMPARE(loaded->layer(controller.currentCel(), controller.currentDrawingId(), controller.currentLayer())->strokes,
                 strokes());

        // Cut: a click on the loop opens it there, still one stroke.
        state.setVectorPoints({tools::VectorPointSettings::Mode::Cut});
        canvas::VectorPointTool cut(&controller, &state, [](const QString &) {});
        cut.setViewZoom(canvas.view().zoom());
        const QPointF side(1100, 620);
        cut.press(side, Qt::NoModifier); // chosen
        cut.release(side, Qt::NoModifier);
        cut.press(side, Qt::NoModifier); // cut
        if (cut.isActive())
            cut.release(side, Qt::NoModifier);
        QCOMPARE(strokes().size(), std::size_t(1));
        QVERIFY(!strokes()[0].closed);
        QVERIFY(std::abs(strokes()[0].points.front().x - 1100) < 8 && std::abs(strokes()[0].points.front().y - 620) < 8); // (snapped to a point)
        controller.undo();
        QCOMPARE(strokes(), loop);
    }

    void correctLineChangesTheControlPointsOfAStroke()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setActiveTool(tools::ToolId::Brush);
        const QPoint start = canvas.view().documentToView().map(QPointF(900, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 60; ++i)
            QTest::mouseMove(&canvas, start + QPoint(i, 0));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 0));
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const doc::VectorStroke drawn = layer().strokes[0];
        const double lineY = drawn.points.front().y;
        const QPointF middle((drawn.points.front().x + drawn.points.back().x) / 2.0, lineY);
        const QPointF raised = middle + QPointF(0, -40);

        state.setActiveTool(tools::ToolId::VectorPoint);
        canvas::VectorPointTool tool(&controller, &state, [](const QString &) {});
        tool.setViewZoom(canvas.view().zoom());
        auto click = [&](const QPointF &at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            tool.press(at, modifiers);
            if (tool.isActive())
                tool.release(at, modifiers);
        };

        // A click away from it chooses nothing; on it, the stroke, with its ends among its anchors.
        click(middle + QPointF(0, 200));
        QCOMPARE(tool.chosenStroke(), -1);
        click(middle);
        QCOMPARE(tool.chosenStroke(), 0);
        QVERIFY(tool.anchors().size() >= 2);
        QCOMPARE(tool.anchors().front(), 0);
        QCOMPARE(tool.anchors().back(), int(drawn.points.size()) - 1);
        QCOMPARE(layer().strokes[0], drawn); // choosing changes nothing

        // A press on the line adds a point there, the drag takes the line up with it.
        tool.press(middle, Qt::NoModifier);
        QVERIFY(tool.isActive());
        tool.move(raised, Qt::NoModifier);
        tool.release(raised, Qt::NoModifier);
        QVERIFY(!tool.isActive());
        double highest = lineY;
        for (const brush::BrushInput &in : layer().strokes[0].points)
            highest = std::min(highest, in.y);
        QVERIFY(std::abs(highest - raised.y()) < 1.0);
        QCOMPARE(layer().strokes[0].points.front().y, lineY); // the ends stay
        QCOMPARE(layer().strokes[0].points.back().y, lineY);
        QVERIFY(qAlpha(layer().image.pixel(int(raised.x()), int(raised.y()))) > 100); // drawn again where it went
        QCOMPARE(qAlpha(layer().image.pixel(int(middle.x()), int(middle.y()))), 0);
        controller.undo();
        QCOMPARE(layer().strokes[0], drawn);
        QVERIFY(qAlpha(layer().image.pixel(int(middle.x()), int(middle.y()))) > 100);
        controller.redo();
        QVERIFY(qAlpha(layer().image.pixel(int(raised.x()), int(raised.y()))) > 100);

        // The point added is an anchor of the stroke still: Alt+click takes it away, and the line is straight again.
        const std::vector<int> anchors = tool.anchors();
        int top = -1;
        for (int k = 0; k < int(anchors.size()); ++k)
            if (tool.anchorPoint(k) && QLineF(*tool.anchorPoint(k), raised).length() < 1.0)
                top = k;
        QVERIFY(top > 0);
        click(raised, Qt::AltModifier);
        for (const brush::BrushInput &in : layer().strokes[0].points)
            QVERIFY(std::abs(in.y - lineY) < 0.5);
        controller.undo();

        // Wider round a point dragged up in Line width mode: in the stroke's points, and in the pixels drawn.
        auto thickness = [&] {
            int n = 0;
            for (int y = int(raised.y()) - 60; y <= int(raised.y()) + 60; ++y)
                n += qAlpha(layer().image.pixel(int(raised.x()), y)) > 128 ? 1 : 0;
            return n;
        };
        const int thin = thickness();
        QVERIFY(thin > 0);
        state.setVectorPoints({tools::VectorPointSettings::Mode::Width});
        tool.press(raised, Qt::NoModifier);
        QVERIFY(tool.isActive());
        tool.move(raised + QPointF(0, -80 / canvas.view().zoom()), Qt::NoModifier); // 80 px up on screen: twice
        tool.release(raised + QPointF(0, -80 / canvas.view().zoom()), Qt::NoModifier);
        double widest = 0;
        for (const brush::BrushInput &in : layer().strokes[0].points)
            widest = std::max(widest, in.sizeScale);
        QVERIFY(std::abs(widest - 2.0) < 1e-6);
        QVERIFY2(thickness() >= thin * 3 / 2, qPrintable(QStringLiteral("%1 -> %2").arg(thin).arg(thickness())));
        controller.undo();

        // A corner, and smooth again.
        state.setVectorPoints({tools::VectorPointSettings::Mode::Corner});
        click(raised);
        int topIndex = -1; // (the anchors are found again after an undo: the one at the top, wherever it is in the list)
        for (int k = 0; k < int(tool.anchors().size()); ++k)
            if (QLineF(*tool.anchorPoint(k), raised).length() < 1.0)
                topIndex = tool.anchors()[std::size_t(k)];
        QVERIFY(topIndex >= 0);
        QVERIFY(layer().strokes[0].points[std::size_t(topIndex)].corner);
        controller.undo();
        QVERIFY(!layer().strokes[0].points[std::size_t(topIndex)].corner);

        // Cut where the line is clicked: two strokes, which meet there.
        state.setVectorPoints({tools::VectorPointSettings::Mode::Cut});
        const doc::VectorStroke bent = layer().strokes[0];
        const brush::BrushInput &at = bent.points[bent.points.size() / 4];
        click(QPointF(at.x, at.y));
        QCOMPARE(layer().strokes.size(), std::size_t(2));
        const brush::BrushInput &end = layer().strokes[0].points.back();
        const brush::BrushInput &begin = layer().strokes[1].points.front();
        QCOMPARE(QPointF(end.x, end.y), QPointF(begin.x, begin.y));
        QCOMPARE(layer().strokes[0].points.size() + layer().strokes[1].points.size(), bent.points.size() + 1);
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QCOMPARE(layer().strokes[0], bent);

        // The same through the canvas, with the tool chosen: a click chooses the stroke, a drag on its line bends it.
        state.setVectorPoints({tools::VectorPointSettings::Mode::Move});
        while (controller.undoText() == QStringLiteral("Undo selection")) // the points chosen meanwhile
            controller.undo();
        controller.undo(); // the line straight again
        QCOMPARE(layer().strokes[0], drawn);
        const QTransform toView = canvas.view().documentToView();
        const QPoint onLine = toView.map(middle).toPoint();
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, onLine);
        QTest::mousePress(&canvas, Qt::LeftButton, {}, onLine);
        for (int i = 1; i <= 10; ++i) {
            QTest::mouseMove(&canvas, onLine + QPoint(0, -2 * i));
            canvas.repaint(); // the canvas drawn while the drag goes on (the tool's overlay with it)
        }
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, onLine + QPoint(0, -20));
        double canvasHighest = lineY;
        for (const brush::BrushInput &in : layer().strokes[0].points)
            canvasHighest = std::min(canvasHighest, in.y);
        QVERIFY(canvasHighest < lineY - 10.0 / canvas.view().zoom());

        // Line width through the canvas: the point raised a moment ago dragged up.
        state.setVectorPoints({tools::VectorPointSettings::Mode::Width});
        double topY = lineY;
        QPointF topPoint;
        for (const brush::BrushInput &in : layer().strokes[0].points)
            if (in.y < topY) {
                topY = in.y;
                topPoint = QPointF(in.x, in.y);
            }
        const QPoint grip = toView.map(topPoint).toPoint();
        QTest::mouseMove(&canvas, grip);
        QTest::mousePress(&canvas, Qt::LeftButton, {}, grip);
        for (int i = 1; i <= 20; ++i) {
            QTest::mouseMove(&canvas, grip + QPoint(0, -4 * i));
            canvas.repaint();
        }
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, grip + QPoint(0, -80));
        double canvasWidest = 0;
        for (const brush::BrushInput &in : layer().strokes[0].points)
            canvasWidest = std::max(canvasWidest, in.sizeScale);
        QVERIFY2(canvasWidest > 1.9, qPrintable(QString::number(canvasWidest)));
    }

    // The fill goes round the symmetry's axes too, in one undo step: the bucket fills the area each copy of the click
    // falls in (found as the drawing has it there), the lasso the copies of its outline.
    void symmetryFillsRoundTheAxes()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        // Two boxes either side of the upright axis (the page's middle, x 960), the right one wider.
        QImage boxes(400, 200, QImage::Format_ARGB32); // at 760..1159, 440..639
        boxes.fill(Qt::transparent);
        {
            QPainter p(&boxes);
            p.setPen(QPen(Qt::black, 4));
            p.drawRect(20, 20, 140, 160);  // 780..920
            p.drawRect(220, 20, 170, 160); // 980..1150
        }
        controller.importImage(boxes, QStringLiteral("boxes"));
        QCoreApplication::processEvents();
        auto pixel = [&](int x, int y) { return controller.currentDrawing()->layers.front().image.pixel(x, y); };
        tools::SymmetrySettings symmetry;
        symmetry.on = true;
        state.setSymmetry(symmetry);
        state.setActiveTool(tools::ToolId::Fill);
        state.setColor(QColor(255, 0, 0));
        const QTransform toView = canvas.view().documentToView();

        QTest::mouseClick(&canvas, Qt::LeftButton, {}, toView.map(QPointF(850, 540)).toPoint());
        QCOMPARE(pixel(850, 540), doc::Pixel(0xffff0000u));
        QCOMPARE(pixel(1070, 540), doc::Pixel(0xffff0000u)); // the copy: in the right box
        QCOMPARE(pixel(1140, 540), doc::Pixel(0xffff0000u)); // all of it, though it is wider
        QCOMPARE(qAlpha(pixel(950, 540)), 0);                // between them: no
        QCOMPARE(qAlpha(pixel(700, 540)), 0);
        controller.undo(); // one step
        QCOMPARE(qAlpha(pixel(850, 540)), 0);
        QCOMPARE(qAlpha(pixel(1070, 540)), 0);

        // Off: only the box clicked.
        symmetry.on = false;
        state.setSymmetry(symmetry);
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, toView.map(QPointF(850, 540)).toPoint());
        QCOMPARE(pixel(850, 540), doc::Pixel(0xffff0000u));
        QCOMPARE(qAlpha(pixel(1070, 540)), 0);
        controller.undo();

        // The lasso: its outline and the outline's copy.
        symmetry.on = true;
        state.setSymmetry(symmetry);
        tools::FillSettings lasso = state.fillSettings();
        lasso.mode = tools::FillSettings::Mode::Lasso;
        state.setFillSettings(lasso);
        const QPointF corners[] = {{300, 200}, {400, 200}, {400, 300}, {300, 300}};
        QTest::mousePress(&canvas, Qt::LeftButton, {}, toView.map(corners[0]).toPoint());
        for (const QPointF &c : corners)
            for (int k = 1; k <= 5; ++k)
                QTest::mouseMove(&canvas, toView.map(c).toPoint() + QPoint(k % 2, 0));
        QTest::mouseMove(&canvas, toView.map(corners[0]).toPoint());
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, toView.map(corners[0]).toPoint());
        QVERIFY(qAlpha(pixel(350, 250)) > 0);
        QVERIFY(qAlpha(pixel(1920 - 350, 250)) > 0); // mirrored
        QCOMPARE(qAlpha(pixel(960, 250)), 0);
        controller.undo();
        QCOMPARE(qAlpha(pixel(1920 - 350, 250)), 0);
    }


    // With the symmetry on, a stroke is drawn again round the axes, in the same undo step: mirrored on a raster layer;
    // on a vector layer each copy is a stroke of its own.
    void symmetryDrawsTheStrokeRoundTheAxes()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setActiveTool(tools::ToolId::Brush);
        state.setSize(tools::ToolId::Brush, 12);
        tools::SymmetrySettings symmetry;
        symmetry.on = true;
        state.setSymmetry(symmetry);
        QCOMPARE(controller.symmetryCenter(), QPointF(960, 540)); // the middle of the page until placed
        const QTransform toView = canvas.view().documentToView();
        auto draw = [&](QPointF from, QPointF to) {
            const QPoint a = toView.map(from).toPoint(), b = toView.map(to).toPoint();
            QTest::mousePress(&canvas, Qt::LeftButton, {}, a);
            for (int i = 1; i <= 20; ++i)
                QTest::mouseMove(&canvas, a + (b - a) * i / 20);
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, b);
        };
        draw(QPointF(700, 400), QPointF(780, 400));
        auto inked = [&](double x, double y) {
            int most = 0;
            for (int dy = -8; dy <= 8; ++dy)
                most = std::max(most, qAlpha(layer().image.pixel(int(x), int(y) + dy)));
            return most > 100;
        };
        QVERIFY(inked(740, 400));
        QVERIFY(inked(1920 - 740, 400)); // mirrored across the upright axis
        QVERIFY(!inked(1920 - 740, 680));
        controller.undo();
        QVERIFY(!inked(740, 400));
        QVERIFY(!inked(1920 - 740, 400)); // the copy goes with it

        // Four copies turned round the center, each a stroke on a vector layer.
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        symmetry.kind = tools::SymmetrySettings::Kind::Rotate;
        symmetry.count = 4;
        state.setSymmetry(symmetry);
        draw(QPointF(940, 300), QPointF(980, 300)); // 240 above the center
        QCOMPARE(layer().strokes.size(), std::size_t(4));
        QVERIFY(inked(960, 300) && inked(960, 780) && inked(1200, 540 - 8) && inked(720, 540 - 8));
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(0));
    }

    // The axes are on the page: on a cel its pose moves, the copy is where the page's mirror puts it (the stroke's points
    // are kept in the cel's own place).
    void symmetryGoesByThePageOnAPosedCel()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        doc::CelPose pose;
        pose.x = 150; // the cel moved 150 to the right
        QVERIFY(controller.setCelKey(controller.currentCel(), 0, pose));
        QCoreApplication::processEvents();
        state.setActiveTool(tools::ToolId::Brush);
        tools::SymmetrySettings symmetry;
        symmetry.on = true;
        state.setSymmetry(symmetry);
        const QTransform toView = canvas.view().documentToView();
        const QPoint a = toView.map(QPointF(700, 400)).toPoint(), b = toView.map(QPointF(780, 400)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, a);
        for (int i = 1; i <= 20; ++i)
            QTest::mouseMove(&canvas, a + (b - a) * i / 20);
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, b);
        const doc::Layer &layer = *controller.currentDrawing()->layer(controller.currentLayer());
        QCOMPARE(layer.strokes.size(), std::size_t(2));
        // In the cel: the stroke 150 to the left of where it was drawn, its copy 150 to the left of the page's mirror.
        for (const brush::BrushInput &in : layer.strokes[0].points)
            QVERIFY(in.x > 540 && in.x < 640);
        for (const brush::BrushInput &in : layer.strokes[1].points)
            QVERIFY2(in.x > 980 && in.x < 1080, qPrintable(QString::number(in.x)));
    }

    // The axes on the canvas: the center dragged, the knob turning them (0 is up), Ctrl+drag with a brush bringing
    // the center to the pen (and drawing nothing), a double click on the center putting them back.
    void symmetryAxesAreMovedOnTheCanvas()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QCoreApplication::processEvents();
        state.setActiveTool(tools::ToolId::Brush);
        tools::SymmetrySettings symmetry;
        state.setSymmetry(symmetry);
        const QTransform toView = canvas.view().documentToView();
        const QPoint center = toView.map(QPointF(960, 540)).toPoint();
        QCOMPARE(canvas.symmetryGizmo().handleAt(QPointF(960, 540), canvas.view()), canvas::SymmetryGizmo::Handle::None);
        symmetry.on = true;
        state.setSymmetry(symmetry);
        QCOMPARE(canvas.symmetryGizmo().handleAt(QPointF(960, 540), canvas.view()), canvas::SymmetryGizmo::Handle::Center);

        QTest::mousePress(&canvas, Qt::LeftButton, {}, center);
        QTest::mouseMove(&canvas, center + QPoint(40, 0));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, center + QPoint(40, 0));
        const double moved = 40 / canvas.view().zoom();
        QVERIFY(std::abs(controller.symmetryCenter().x() - (960 + moved)) < 1.0);
        QVERIFY(controller.currentDrawing()->layers.front().image.isEmpty()); // nothing drawn

        // The knob: dragged to the right of the center, the first axis points right.
        const QPointF knob = *canvas.symmetryGizmo().handlePoint(canvas::SymmetryGizmo::Handle::Turn, canvas.view());
        const QPoint knobAt = toView.map(knob).toPoint();
        const QPoint right = toView.map(controller.symmetryCenter() + QPointF(200, 0)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, knobAt);
        QTest::mouseMove(&canvas, right);
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, right);
        QVERIFY(std::abs(controller.symmetryAngle() - 90.0) < 1.0);

        // Ctrl+drag with the brush: the center comes to the pen, and no stroke is made.
        const QPoint elsewhere = toView.map(QPointF(400, 300)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, Qt::ControlModifier, elsewhere);
        QTest::mouseMove(&canvas, elsewhere + QPoint(10, 0));
        QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::ControlModifier, elsewhere + QPoint(10, 0));
        const QPointF brought = canvas.view().mapToDocument(QPointF(elsewhere + QPoint(10, 0)));
        QVERIFY(QLineF(controller.symmetryCenter(), brought).length() < 0.01);
        QVERIFY(controller.currentDrawing()->layers.front().image.isEmpty());

        // A double click on the center: back in the middle, upright.
        const QPoint now = toView.map(controller.symmetryCenter()).toPoint();
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, now);
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, now);
        QCOMPARE(controller.symmetryCenter(), QPointF(960, 540));
        QCOMPARE(controller.symmetryAngle(), 0.0);
        QVERIFY(!controller.document().symmetryAxes().placed);
    }

    // While a control point is dragged only the stroke is drawn again, between the pixels of the strokes under and
    // over it: what comes out is what drawing all the strokes again gives, with an erasing stroke over it too.
    void correctLineDrawsTheLayerAsTheStrokesDo()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        // Three strokes across one another: a vertical one, a horizontal one (the one corrected), a diagonal one.
        state.setActiveTool(tools::ToolId::Brush);
        state.setSize(tools::ToolId::Brush, 12);
        const QPoint c = canvas.view().documentToView().map(QPointF(960, 540)).toPoint();
        auto draw = [&](QPoint from, QPoint step) {
            QTest::mousePress(&canvas, Qt::LeftButton, {}, from);
            for (int i = 1; i <= 40; ++i)
                QTest::mouseMove(&canvas, from + step * i);
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, from + step * 40);
        };
        draw(c + QPoint(0, -40), QPoint(0, 2));
        draw(c + QPoint(-40, 0), QPoint(2, 0));
        draw(c + QPoint(-30, -30), QPoint(1, 2));
        QCOMPARE(layer().strokes.size(), std::size_t(3));

        auto drawnAgain = [&] {
            doc::TiledImage fresh;
            canvas::drawStrokes(fresh, layer().strokes, state, QRect());
            return fresh;
        };
        auto same = [&](const doc::TiledImage &a, const doc::TiledImage &b) {
            const QRect area = canvas.view().viewToDocument().mapRect(QRectF(c - QPoint(80, 80), QSize(160, 160))).toAlignedRect();
            int differ = 0;
            for (int y = area.top(); y <= area.bottom(); ++y)
                for (int x = area.left(); x <= area.right(); ++x) {
                    const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                    if (std::abs(qAlpha(p) - qAlpha(q)) > 1 || std::abs(qRed(p) - qRed(q)) > 1)
                        ++differ;
                }
            return differ;
        };

        state.setActiveTool(tools::ToolId::VectorPoint);
        canvas::VectorPointTool tool(&controller, &state, [](const QString &) {});
        tool.setViewZoom(canvas.view().zoom());
        const doc::VectorStroke &line = layer().strokes[1];
        const QPointF middle(line.points[line.points.size() / 2].x, line.points[line.points.size() / 2].y);
        auto drag = [&](QPointF to) {
            tool.press(middle, Qt::NoModifier); // chooses the topmost stroke there: the diagonal one passes elsewhere
            if (!tool.isActive()) {
                tool.press(middle, Qt::NoModifier);
            }
            QVERIFY(tool.isActive());
            for (int i = 1; i <= 5; ++i)
                tool.move(middle + (to - middle) * (i / 5.0), Qt::NoModifier);
            tool.release(to, Qt::NoModifier);
        };
        drag(middle + QPointF(0, 60));
        QCOMPARE(tool.chosenStroke(), 1);
        QVERIFY(layer().strokes[1].points[line.points.size() / 2].y > middle.y() + 50);
        QCOMPARE(same(layer().image, drawnAgain()), 0);
        controller.undo();

        // The diagonal one an eraser's stroke: drawn again after the stroke, not laid over it.
        doc::Layer *editable = d.layer(controller.currentCel(), controller.currentDrawing()->id, controller.currentLayer());
        editable->strokes[2].erase = true;
        editable->image = drawnAgain();
        drag(middle + QPointF(0, 60));
        QCOMPARE(same(layer().image, drawnAgain()), 0);
    }

    // What lies out of the canvas is moved with the rest by the Transform tool, not cut off.
    void transformKeepsWhatLiesOutOfTheCanvas()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.currentDrawing());
        doc::Layer *layer = d.layer(controller.currentCel(), controller.currentDrawing()->id, controller.currentLayer());
        QVERIFY(layer);
        // A block half out of the page to the left, and one wholly outside.
        std::vector<doc::Pixel> block(60 * 40, 0xFFC81E1E);
        layer->image.write(-30, 100, 60, 40, block.data(), 60);
        layer->image.write(-200, 300, 60, 40, block.data(), 60);

        state.setActiveTool(tools::ToolId::Transform);
        canvas::TransformTool tool(&controller, &state, [](const QString &) {}, [] {});
        tool.setDeferredRendering(false);
        tool.activated();
        QVERIFY(tool.hasPendingEdit());
        const QRect box = tool.box();
        QVERIFY(box.left() <= -200); // the box takes in what is out of the canvas
        const QPointF inside(box.center());
        tool.press(inside, Qt::NoModifier);
        tool.move(inside + QPointF(10, 20), Qt::NoModifier);
        tool.release(inside + QPointF(10, 20), Qt::NoModifier);
        tool.commit();
        QCoreApplication::processEvents();

        layer = d.layer(controller.currentCel(), controller.currentDrawing()->id, controller.currentLayer());
        QVERIFY(qAlpha(layer->image.pixel(-30 + 10 + 5, 100 + 20 + 5)) > 200);  // the part that was out
        QVERIFY(qAlpha(layer->image.pixel(-200 + 10 + 5, 300 + 20 + 5)) > 200); // what was wholly out
        QVERIFY(qAlpha(layer->image.pixel(10 + 5, 100 + 20 + 5)) > 200);        // the part that was in
        QCOMPARE(qAlpha(layer->image.pixel(-30 + 5, 100 + 5)), 0);              // not left behind
    }

    // A paste floats in the Transform tool: pasted over the layer it was copied from, it moves alone, and what lay under
    // it stays. One undo step; Esc drops the paste and brings back the selection there was.
    void aPasteFloatsAndMovesAloneOnTheSameLayer()
    {
        tools::ToolState state;
        document::DocumentController controller;
        QImage image(60, 40, QImage::Format_ARGB32);
        image.fill(Qt::red);
        controller.importImage(image, QStringLiteral("block")); // at 930..989, 520..559
        QPainterPath copied;
        copied.addRect(930, 520, 60, 40);
        controller.setSelection(copied);
        QPoint origin;
        const QImage taken = controller.copyPixels(&origin);
        QVERIFY(!taken.isNull());
        controller.clearSelection();
        auto pixel = [&](int x, int y) {
            const doc::Layer *layer = controller.document().layer(controller.currentCel(), controller.currentDrawing()->id,
                                                                  controller.currentLayer());
            return qAlpha(layer->image.pixel(x, y));
        };

        canvas::TransformTool tool(&controller, &state, [](const QString &) {}, [] {});
        tool.setDeferredRendering(false);
        QString reason;
        QVERIFY(controller.beginFloatingPaste(taken, origin, nullptr, &reason));
        tool.activated(); // the paste comes up in the box, in place
        QVERIFY(tool.hasPendingEdit());
        QCOMPARE(tool.box(), QRect(origin, taken.size()));
        QCOMPARE(pixel(950, 540), 255);
        const QPointF inside(950, 540);
        tool.press(inside, Qt::NoModifier);
        tool.move(inside + QPointF(100, 0), Qt::NoModifier);
        tool.release(inside + QPointF(100, 0), Qt::NoModifier);
        tool.commit();
        QCOMPARE(pixel(950, 540), 255);  // what was there stays
        QCOMPARE(pixel(1050, 540), 255); // and the paste went on its own
        QCOMPARE(pixel(1100, 540), 0);
        QVERIFY(controller.undoText().contains(QStringLiteral("paste"), Qt::CaseInsensitive));
        controller.undo(); // one step takes the paste away
        QCOMPARE(pixel(950, 540), 255);
        QCOMPARE(pixel(1050, 540), 0);

        // Dropped with Esc: nothing is pasted, and there is no selection left.
        QVERIFY(controller.beginFloatingPaste(taken, origin, nullptr, &reason));
        tool.activated();
        QVERIFY(tool.hasPendingEdit());
        QVERIFY(controller.hasSelection());
        QVERIFY(tool.keyPress(Qt::Key_Escape));
        QVERIFY(!tool.hasPendingEdit());
        QVERIFY(!controller.hasSelection());
        QCOMPARE(pixel(950, 540), 255);
    }

    // A spacing chart drawn on a vector layer (one mark for each frame, in order) makes a trajectory with a position key on each
    // frame from the current one, at the middle of its mark; it is one undo step and the trajectory is chosen.
    void aSpacingChartMakesATrajectory()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QString reason;
        QVERIFY(!controller.trajectoryFromMarks(&reason)); // a raster layer
        QVERIFY(!reason.isEmpty());
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        QVERIFY(!controller.trajectoryFromMarks(&reason)); // no marks yet

        state.setActiveTool(tools::ToolId::Brush);
        const QTransform toView = canvas.view().documentToView();
        // The path the chart is drawn along comes first: a long stroke, which is no mark.
        {
            const QPoint from = toView.map(QPointF(700, 650)).toPoint();
            QTest::mousePress(&canvas, Qt::LeftButton, {}, from);
            for (int i = 1; i <= 40; ++i)
                QTest::mouseMove(&canvas, from + QPoint(i * 3, -(i % 9)));
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, from + QPoint(120, -3));
        }
        QCOMPARE(controller.currentDrawing()->layer(controller.currentLayer())->strokes.size(), std::size_t(1));
        QVERIFY(!controller.trajectoryFromMarks(&reason)); // the path alone is not enough: no marks
        const QPointF marks[] = {{800, 600}, {830, 560}, {880, 540}, {950, 530}, {1040, 540}};
        for (const QPointF &mark : marks) { // a short dash for each
            const QPoint at = toView.map(mark).toPoint();
            QTest::mousePress(&canvas, Qt::LeftButton, {}, at);
            QTest::mouseMove(&canvas, at + QPoint(1, 0));
            QTest::mouseMove(&canvas, at + QPoint(2, 0));
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, at + QPoint(2, 0));
        }
        QCOMPARE(controller.currentDrawing()->layer(controller.currentLayer())->strokes.size(), std::size_t(6)); // the path and 5 marks
        const doc::CelId drawn = controller.currentCel();
        const int cels = controller.document().celCount();
        controller.setCurrentFrame(3);
        QVERIFY2(controller.trajectoryFromMarks(&reason), qPrintable(reason));
        QCOMPARE(controller.document().celCount(), cels + 1);
        const doc::CelId made = controller.currentCel();
        QVERIFY(made != drawn);
        const doc::Cel *cel = controller.document().cel(made);
        QVERIFY(cel->properties().trajectory);
        const std::vector<int> frames = cel->motion().keyFrames();
        QCOMPARE(frames, std::vector<int>({3, 4, 5, 6, 7})); // one frame for each mark, from the current one
        for (int i = 0; i < 5; ++i) { // the pivot (the middle of the page) goes to each mark (the view is zoomed out: a pixel is several of the page)
            const doc::CelPose pose = cel->motion().poseAt(3 + i);
            QVERIFY(qAbs(cel->motion().pivotX + pose.x - marks[i].x()) < 24);
            QVERIFY(qAbs(cel->motion().pivotY + pose.y - marks[i].y()) < 24);
        }
        controller.undo(); // one step
        QCOMPARE(controller.document().celCount(), cels);
    }

    // With the path drawn too, the marks go in the order they come along it, from where it was begun, not in the order drawn.
    void theMarksFollowThePathWhateverTheOrderDrawn()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        state.setActiveTool(tools::ToolId::Brush);
        const QTransform toView = canvas.view().documentToView();
        // The path, left to right and bending (a bow), then the marks scrambled.
        auto dragTo = [&](const std::vector<QPointF> &docPoints) {
            QTest::mousePress(&canvas, Qt::LeftButton, {}, toView.map(docPoints.front()).toPoint());
            for (const QPointF &p : docPoints)
                QTest::mouseMove(&canvas, toView.map(p).toPoint());
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, toView.map(docPoints.back()).toPoint());
        };
        std::vector<QPointF> bow;
        for (int i = 0; i <= 40; ++i)
            bow.emplace_back(500 + i * 25.0, 700 - 200 * std::sin(i * M_PI / 40));
        dragTo(bow);
        const int order[] = {3, 0, 4, 2, 1}; // the marks, in this order of the path, drawn
        for (int k : order) {
            const QPointF at = bow[std::size_t(4 + k * 8)];
            dragTo({at, at + QPointF(10, 0)});
        }
        QString reason;
        QVERIFY2(controller.trajectoryFromMarks(&reason), qPrintable(reason));
        const doc::Cel *cel = controller.document().cel(controller.currentCel());
        const std::vector<int> frames = cel->motion().keyFrames();
        QCOMPARE(int(frames.size()), 5);
        double last = -1e9;
        for (int f : frames) { // left to right: the way the path was drawn
            const doc::CelPose pose = cel->motion().poseAt(f);
            QVERIFY(cel->motion().pivotX + pose.x > last);
            last = cel->motion().pivotX + pose.x;
        }
    }

    // A mark that crosses the path is the point where it crosses, not its middle: ticks hanging below a straight path put
    // the trajectory on the path; a mark that does not reach it keeps its middle.
    void aMarkCrossingThePathIsWhereItCrosses_data()
    {
        QTest::addColumn<bool>("posed");
        QTest::newRow("in place") << false;
        QTest::newRow("cel moved by a key") << true; // the strokes kept in the cel's place, the trajectory where they show
    }

    void aMarkCrossingThePathIsWhereItCrosses()
    {
        QFETCH(bool, posed);
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        const QPointF moved = posed ? QPointF(-80, 40) : QPointF();
        if (posed) {
            doc::CelPose pose;
            pose.x = moved.x();
            pose.y = moved.y();
            QVERIFY(controller.setCelKey(controller.currentCel(), 0, pose));
        }
        QCoreApplication::processEvents();
        state.setActiveTool(tools::ToolId::Brush);
        const QTransform toView = canvas.view().documentToView();
        auto dragTo = [&](const std::vector<QPointF> &docPoints) {
            QTest::mousePress(&canvas, Qt::LeftButton, {}, toView.map(docPoints.front()).toPoint());
            for (const QPointF &p : docPoints)
                QTest::mouseMove(&canvas, toView.map(p).toPoint());
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, toView.map(docPoints.back()).toPoint());
        };
        std::vector<QPointF> line; // a straight path across
        for (int i = 0; i <= 40; ++i)
            line.emplace_back(500 + i * 25.0, 600);
        dragTo(line);
        const double xs[] = {600, 800, 1000, 1200};
        for (double x : xs) // ticks from just above the path to well below it: their middles are far under it
            dragTo({{x, 580}, {x, 640}, {x, 700}});
        dragTo({{1400, 680}, {1400, 700}, {1400, 720}}); // one that does not reach it
        const doc::Layer &layer = *controller.currentDrawing()->layer(controller.currentLayer());
        QCOMPARE(layer.strokes.size(), std::size_t(6));
        const double pathY = layer.strokes.front().points.front().y + moved.y(); // where it shows
        QString reason;
        QVERIFY2(controller.trajectoryFromMarks(&reason), qPrintable(reason));
        const doc::Cel *cel = controller.document().cel(controller.currentCel());
        const std::vector<int> frames = cel->motion().keyFrames();
        QCOMPARE(int(frames.size()), 5);
        for (int k = 0; k < 4; ++k) {
            const doc::CelPose pose = cel->motion().poseAt(frames[std::size_t(k)]);
            const double y = cel->motion().pivotY + pose.y;
            QVERIFY2(qAbs(y - pathY) < 12, qPrintable(QString::number(y)));
            QVERIFY(qAbs(cel->motion().pivotX + pose.x - xs[k]) < 24); // under the pen
        }
        const doc::CelPose last = cel->motion().poseAt(frames.back());
        QVERIFY(cel->motion().pivotY + last.y > pathY + 60); // its middle
    }

    // On a vector layer a paste is the copied strokes, floating the same way; pixels are refused there.
    void aPasteOfStrokesFloatsOnAVectorLayer()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };
        state.setColor(QColor(200, 30, 30));
        state.setActiveTool(tools::ToolId::Brush);
        const QTransform toView = canvas.view().documentToView();
        const QPoint start = toView.map(QPointF(900, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 30; ++i)
            QTest::mouseMove(&canvas, start + QPoint(i * 2, 0));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 0));
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const double y0 = layer().strokes.front().points.front().y;

        QPoint origin;
        QString reason;
        const QImage taken = controller.copyPixels(&origin);
        QVERIFY(!taken.isNull());
        QCOMPARE(controller.copiedStrokes().size(), std::size_t(1));
        const std::vector<doc::VectorStroke> copied = controller.copiedStrokes();
        QVERIFY(!controller.beginFloatingPaste(taken, origin, nullptr, &reason)); // pixels on a vector layer

        state.setActiveTool(tools::ToolId::Brush);
        QVERIFY(controller.beginFloatingPaste(taken, origin, &copied, &reason));
        QCOMPARE(state.activeTool(), tools::ToolId::Transform); // the canvas takes the paste up in the Transform tool
        QCoreApplication::processEvents();
        // Dragged down 60 px, by the middle of its box.
        const QPoint mid = toView.map(QPointF(origin) + QPointF(taken.width() / 2.0, taken.height() / 2.0)).toPoint();
        const QPoint down = toView.map(QPointF(origin) + QPointF(taken.width() / 2.0, taken.height() / 2.0 + 60)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, mid);
        QTest::mouseMove(&canvas, (mid + down) / 2);
        QTest::mouseMove(&canvas, down);
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, down);
        QTest::keyClick(&canvas, Qt::Key_Return); // applied
        QCoreApplication::processEvents();
        QCOMPARE(layer().strokes.size(), std::size_t(2)); // the original, and the paste moved
        std::set<int> rows;
        for (const auto &s : layer().strokes)
            rows.insert(int(std::lround(s.points.front().y)));
        QVERIFY(rows.count(int(std::lround(y0))) == 1); // the original has not moved
        QCOMPARE(int(rows.size()), 2);
        QVERIFY(std::abs(*rows.rbegin() - y0) > 40);
        controller.undo(); // the paste is one step
        QCOMPARE(layer().strokes.size(), std::size_t(1));
    }


    // A vector layer drawn again keeps what lies out of the canvas too (as a raster layer does): the strokes are drawn
    // beyond the page, so rasterizing the layer afterwards does not cut them.
    void aVectorLayerKeepsWhatLiesOutOfTheCanvasWhenDrawnAgain()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        doc::Layer *layer = d.layer(controller.currentCel(), controller.currentDrawing()->id, controller.currentLayer());
        const int W = d.width();
        // A thick line across the right edge of the page: from inside it to well out of it.
        doc::VectorStroke line;
        line.size = 30;
        line.color = 0xFFC81E1E;
        for (int i = 0; i <= 40; ++i) {
            brush::BrushInput in;
            in.x = W - 300 + i * 10.0; // up to W + 100
            in.y = 400;
            line.points.push_back(in);
        }
        layer->strokes = {line};
        canvas::drawStrokes(layer->image, layer->strokes, state, canvas::workArea(QRect(0, 0, W, d.height())));
        QVERIFY(qAlpha(layer->image.pixel(W + 50, 400)) > 200); // out of the page, as the layer is
        auto outside = [&] {
            layer = d.layer(controller.currentCel(), controller.currentDrawing()->id, controller.currentLayer());
            return qAlpha(layer->image.pixel(W + 50, 400));
        };

        state.setActiveTool(tools::ToolId::Transform);
        canvas::TransformTool tool(&controller, &state, [](const QString &) {}, [] {});
        tool.setDeferredRendering(false);
        tool.activated();
        QVERIFY(tool.hasPendingEdit());
        const QRect box = tool.box();
        const QPointF inside(box.center());
        tool.press(inside, Qt::NoModifier);
        tool.move(inside + QPointF(0, 60), Qt::NoModifier);
        tool.release(inside + QPointF(0, 60), Qt::NoModifier);
        tool.commit();
        QCoreApplication::processEvents();
        QVERIFY(qAlpha(controller.currentDrawing()->layer(controller.currentLayer())->image.pixel(W + 50, 460)) > 200);

        // Rasterized, nothing is lost.
        QString reason;
        QVERIFY(controller.rasterizeLayers({controller.currentLayer()}, &reason));
        layer = d.layer(controller.currentCel(), controller.currentDrawing()->id, controller.currentLayer());
        QCOMPARE(layer->kind, doc::LayerKind::Raster);
        QVERIFY(qAlpha(layer->image.pixel(W + 50, 460)) > 200);
        Q_UNUSED(outside);
    }

    // Move and the puppet warp keep what lies out of the canvas too.
    void moveAndPuppetKeepWhatLiesOutOfTheCanvas()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        auto layer = [&]() -> doc::Layer * {
            return d.layer(controller.currentCel(), controller.currentDrawing()->id, controller.currentLayer());
        };
        std::vector<doc::Pixel> block(60 * 40, 0xFFC81E1E);
        layer()->image.write(-30, 100, 60, 40, block.data(), 60);     // half out
        layer()->image.write(-200, 300, 60, 40, block.data(), 60);    // wholly out
        layer()->image.write(400, 100, 60, 40, block.data(), 60);     // in

        canvas::MoveTool move(&controller, [](const QString &) {});
        move.press(QPointF(100, 100), Qt::NoModifier);
        move.move(QPointF(110, 120), Qt::NoModifier);
        move.release(QPointF(110, 120), Qt::NoModifier);
        QVERIFY(qAlpha(layer()->image.pixel(-30 + 10 + 5, 100 + 20 + 5)) > 200);
        QVERIFY(qAlpha(layer()->image.pixel(-200 + 10 + 5, 300 + 20 + 5)) > 200);
        QVERIFY(qAlpha(layer()->image.pixel(400 + 10 + 5, 100 + 20 + 5)) > 200);
        controller.undo();

        // A pin dragged moves its own piece of the drawing: here one wholly out of the canvas, then one half out.
        for (const auto &[from, probe] : {std::pair{QPointF(-170, 320), QPoint(-200 + 10 + 30, 300 + 20 + 20)},
                                          std::pair{QPointF(-10, 120), QPoint(-30 + 10 + 5, 100 + 20 + 20)}}) {
            canvas::PuppetTool puppet(&controller, &state, [](const QString &) {}, [] {});
            puppet.press(from, Qt::NoModifier);
            QVERIFY(puppet.isActive());
            puppet.move(from + QPointF(10, 20), Qt::NoModifier);
            puppet.release(from + QPointF(10, 20), Qt::NoModifier);
            puppet.commit();
            QCoreApplication::processEvents();
            QVERIFY(qAlpha(layer()->image.pixel(probe.x(), probe.y())) > 100);
        }
        QVERIFY(qAlpha(layer()->image.pixel(-170 + 10, 320 + 20)) > 100);
    }

    // With a selection only the part of the strokes inside it is transformed: they are cut along the outline.
    void aTransformOfASelectionCutsTheStrokesOfAVectorLayer()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setColor(QColor(200, 30, 30));
        state.setActiveTool(tools::ToolId::Brush);
        const QPoint start = canvas.view().documentToView().map(QPointF(900, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 60; ++i)
            QTest::mouseMove(&canvas, start + QPoint(i, 0));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 0));
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const std::vector<doc::VectorStroke> original = layer().strokes;
        const double midX = original.front().points[30].x;
        const double lineY = original.front().points.front().y;

        QPainterPath left;
        left.addRect(0, 0, midX, d.height());
        controller.setSelection(left);
        state.setActiveTool(tools::ToolId::Transform);
        canvas::TransformTool tool(&controller, &state, [](const QString &) {}, [] {});
        tool.setDeferredRendering(false);
        tool.activated();
        QVERIFY(tool.hasPendingEdit()); // the box is open: a vector layer takes a selection now
        const QRect box = tool.box();
        QVERIFY(!box.isEmpty());
        const QPointF inside(box.center());
        tool.press(inside, Qt::NoModifier);
        tool.move(inside + QPointF(0, 100), Qt::NoModifier);
        tool.release(inside + QPointF(0, 100), Qt::NoModifier);
        tool.commit();
        QCoreApplication::processEvents();

        QVERIFY(layer().strokes.size() >= 2);
        int moved = 0, stayed = 0;
        for (const doc::VectorStroke &piece : layer().strokes)
            for (const brush::BrushInput &in : piece.points) {
                if (in.x < midX - 3 && std::abs(in.y - (lineY + 100)) < 1.0)
                    ++moved;
                else if (in.x > midX + 3 && std::abs(in.y - lineY) < 1.0)
                    ++stayed;
                else
                    QVERIFY2(std::abs(in.x - midX) <= 3.0, "a point is neither moved nor left where it was");
            }
        QVERIFY(moved > 0);
        QVERIFY(stayed > 0);
        QVERIFY(qAlpha(layer().image.pixel(int(midX - 100), int(lineY + 100))) > 100);
        QCOMPARE(qAlpha(layer().image.pixel(int(midX - 100), int(lineY))), 0);
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QCOMPARE(layer().strokes.front().points.size(), original.front().points.size());
    }

    // The puppet warp on a vector layer carries the strokes along with the mesh, and draws them again.
    void aPuppetWarpMovesTheStrokesOfAVectorLayer()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setColor(QColor(200, 30, 30));
        state.setActiveTool(tools::ToolId::Brush);
        const QPoint start = canvas.view().documentToView().map(QPointF(900, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 60; ++i)
            QTest::mouseMove(&canvas, start + QPoint(i, i / 6));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 10));
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const std::vector<doc::VectorStroke> original = layer().strokes;
        double firstX = 1e9;
        for (const brush::BrushInput &in : original.front().points)
            firstX = std::min(firstX, in.x);
        const brush::BrushInput &mid = original.front().points[30];

        // One pin on the line, dragged 100 px to the right and 60 down: the whole shape goes with it.
        canvas::PuppetTool tool(&controller, &state, [](const QString &) {}, [] {});
        tool.press(QPointF(mid.x, mid.y), Qt::NoModifier);
        QVERIFY(tool.isActive());
        tool.move(QPointF(mid.x + 100, mid.y + 60), Qt::NoModifier);
        tool.release(QPointF(mid.x + 100, mid.y + 60), Qt::NoModifier);
        tool.commit();
        QCoreApplication::processEvents();

        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QVERIFY(layer().strokes.front().points.size() >= original.front().points.size());
        double movedX = 1e9;
        for (const brush::BrushInput &in : layer().strokes.front().points)
            movedX = std::min(movedX, in.x);
        QVERIFY2(std::abs(movedX - (firstX + 100.0)) < 6.0, qPrintable(QString::number(movedX - firstX)));
        QVERIFY(qAlpha(layer().image.pixel(int(mid.x + 100), int(mid.y + 60))) > 100);
        QCOMPARE(qAlpha(layer().image.pixel(int(mid.x), int(mid.y))), 0);

        controller.undo(); // the strokes and the pixels, together
        QCOMPARE(layer().strokes.front().points.size(), original.front().points.size());
        QCOMPARE(layer().strokes.front().points[30].x, mid.x);
        QVERIFY(qAlpha(layer().image.pixel(int(mid.x), int(mid.y))) > 100);
    }

    // With a selection the puppet warp carries only the part of the strokes inside it.
    void aPuppetWarpOfASelectionCutsTheStrokesOfAVectorLayer()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setColor(QColor(200, 30, 30));
        state.setActiveTool(tools::ToolId::Brush);
        const QPoint start = canvas.view().documentToView().map(QPointF(900, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
        for (int i = 1; i <= 60; ++i)
            QTest::mouseMove(&canvas, start + QPoint(i, 0));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 0));
        const std::vector<doc::VectorStroke> original = layer().strokes;
        const double midX = original.front().points[30].x;
        const brush::BrushInput quarter = original.front().points[12];

        QPainterPath left;
        left.addRect(0, 0, midX, d.height());
        controller.setSelection(left);
        canvas::PuppetTool tool(&controller, &state, [](const QString &) {}, [] {});
        tool.press(QPointF(quarter.x, quarter.y), Qt::NoModifier);
        QVERIFY(tool.isActive());
        tool.move(QPointF(quarter.x, quarter.y + 120), Qt::NoModifier);
        tool.release(QPointF(quarter.x, quarter.y + 120), Qt::NoModifier);
        tool.commit();
        QCoreApplication::processEvents();

        QVERIFY(layer().strokes.size() >= 2);
        int away = 0, still = 0;
        for (const doc::VectorStroke &piece : layer().strokes)
            for (const brush::BrushInput &in : piece.points) {
                if (in.x > midX + 3) {
                    QVERIFY(std::abs(in.y - quarter.y) < 1.0); // the right part stays
                    ++still;
                } else if (in.y > quarter.y + 60) {
                    ++away;
                }
            }
        QVERIFY(still > 0);
        QVERIFY(away > 0);
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QCOMPARE(layer().strokes.front().points.size(), original.front().points.size());
    }

    // Dragging the vector eraser a long way gives what the whole path gives at once, and the pixels are those of the
    // strokes that are left (only the area that changed is drawn again, step by step).
    void theVectorEraserDraggedLongEqualsItsWholePath()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setColor(QColor(200, 30, 30));
        state.setActiveTool(tools::ToolId::Brush);
        state.setSize(tools::ToolId::Brush, 6);
        for (int row = 0; row < 12; ++row) { // twelve horizontal lines
            const QPoint from = canvas.view().documentToView().map(QPointF(900, 300 + row * 40)).toPoint();
            QTest::mousePress(&canvas, Qt::LeftButton, {}, from);
            for (int i = 1; i <= 40; ++i)
                QTest::mouseMove(&canvas, from + QPoint(i, 0));
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, from + QPoint(40, 0));
        }
        QCOMPARE(layer().strokes.size(), std::size_t(12));
        const std::vector<doc::VectorStroke> original = layer().strokes;
        const double x = original.front().points[20].x;

        // A vertical drag down through all of them, in many small moves.
        state.setSize(tools::ToolId::Eraser, 20);
        state.setVectorEraser({tools::VectorEraserSettings::Mode::Part});
        std::vector<QPointF> path;
        for (double y = 280; y <= 780; y += 4)
            path.push_back(QPointF(x, y));
        canvas::VectorEraseTool tool(&controller, &state, [](const QString &) {});
        tool.press(path.front(), Qt::NoModifier);
        for (const QPointF &p : path)
            tool.move(p, Qt::NoModifier);
        tool.release(path.back(), Qt::NoModifier);

        const canvas::VectorErasure whole = canvas::eraseFromStrokes(original, path, 10.0, canvas::VectorEraseMode::Part);
        QVERIFY(whole.changed);
        QCOMPARE(layer().strokes.size(), whole.strokes.size());
        QCOMPARE(layer().strokes.size(), std::size_t(24)); // every line cut in two
        for (std::size_t i = 0; i < whole.strokes.size(); ++i) {
            QCOMPARE(layer().strokes[i].points.size(), whole.strokes[i].points.size());
            QCOMPARE(layer().strokes[i].points.front().x, whole.strokes[i].points.front().x);
            QCOMPARE(layer().strokes[i].points.back().x, whole.strokes[i].points.back().x);
        }
        // The pixels are the strokes left, drawn again.
        doc::TiledImage again;
        canvas::drawStrokes(again, layer().strokes, state, QRect(0, 0, d.width(), d.height()));
        int worst = 0;
        for (int y = 280; y < 800; y += 3)
            for (int xx = int(x) - 60; xx < int(x) + 60; ++xx)
                worst = std::max(worst, std::abs(int(doc::alphaOf(layer().image.pixel(xx, y)))
                                                 - int(doc::alphaOf(again.pixel(xx, y)))));
        QVERIFY2(worst <= 2, qPrintable(QStringLiteral("alpha differs by %1").arg(worst)));
    }

    // Up to the intersection, erasing the six outer ends of a triangle of three crossing lines leaves its three sides,
    // in whatever order the ends are erased, however big the eraser: a circle that reaches over a vertex does not run
    // the erasing on past it.
    void theIntersectionEraserStopsAtTheNearestCrossing()
    {
        // Three long lines crossing in a small triangle (the shape of a drawn test: thick lines, a triangle in the middle).
        auto line = [](QPointF from, QPointF to) {
            doc::VectorStroke s;
            s.size = 17;
            for (int i = 0; i <= 40; ++i) {
                brush::BrushInput in;
                in.x = from.x() + (to.x() - from.x()) * i / 40.0;
                in.y = from.y() + (to.y() - from.y()) * i / 40.0;
                s.points.push_back(in);
            }
            return s;
        };
        const std::vector<doc::VectorStroke> strokes{line({927, 245}, {973, 877}), line({723, 878}, {1303, 391}),
                                                     line({691, 309}, {1358, 843})};
        auto P = [](const brush::BrushInput &in) { return QPointF(in.x, in.y); };
        auto crossingOf = [&](int a, int b) {
            QPointF at;
            for (std::size_t i = 0; i + 1 < 41; ++i)
                for (std::size_t j = 0; j + 1 < 41; ++j)
                    if (QLineF(P(strokes[a].points[i]), P(strokes[a].points[i + 1]))
                            .intersects(QLineF(P(strokes[b].points[j]), P(strokes[b].points[j + 1])), &at)
                        == QLineF::BoundedIntersection)
                        return at;
            return QPointF();
        };
        const QPointF vertices[3] = {crossingOf(0, 1), crossingOf(0, 2), crossingOf(1, 2)};
        // For each line, its two vertices, and the outer ends: the point `distance` out from a vertex, away from the other.
        struct End { int stroke; QPointF vertex, away; };
        std::vector<End> ends;
        double sides = 0;
        for (int s = 0; s < 3; ++s) {
            QPointF a, b;
            if (s == 0) { a = vertices[0]; b = vertices[1]; }
            else if (s == 1) { a = vertices[0]; b = vertices[2]; }
            else { a = vertices[1]; b = vertices[2]; }
            sides += QLineF(a, b).length();
            ends.push_back({s, a, a + (a - b)});
            ends.push_back({s, b, b + (b - a)});
        }
        int bad = 0;
        std::vector<int> order{0, 1, 2, 3, 4, 5};
        for (double radius : {8.0, 20.0, 40.0})
            for (double out : {6.0, 12.0, 25.0}) {
                std::sort(order.begin(), order.end());
                do {
                    canvas::VectorEraseState state(strokes);
                    for (int k : order) {
                        const End &e = ends[std::size_t(k)];
                        QLineF toward(e.vertex, e.away);
                        toward.setLength(out);
                        state.erase({toward.p2(), toward.p2()}, radius, canvas::VectorEraseMode::ToIntersection);
                    }
                    double total = 0;
                    const auto left = state.strokes();
                    for (const doc::VectorStroke &piece : left)
                        for (std::size_t i = 0; i + 1 < piece.points.size(); ++i)
                            total += QLineF(P(piece.points[i]), P(piece.points[i + 1])).length();
                    if (left.size() != 3 || std::abs(total - sides) > 4.0)
                        ++bad;
                } while (std::next_permutation(order.begin(), order.end()));
            }
        QCOMPARE(bad, 0);

        // The same dragging the eraser along each outer end, in toward the vertex and stopping short of it (the first
        // step erases the whole outer part, and the pen goes on over where it was: nothing beyond the crossing may go).
        // Each drag is a new erasing that starts from the strokes as they are then, as with the tool: a stroke cut by
        // an earlier drag ends exactly on a crossing, and the next drag must still find that crossing.
        for (double radius : {8.0, 20.0, 40.0})
            for (double stop : {8.0, 15.0, 30.0}) {
                std::sort(order.begin(), order.end());
                do {
                    std::vector<doc::VectorStroke> current = strokes;
                    for (int k : order) {
                        canvas::VectorEraseState state(current);
                        const End &e = ends[std::size_t(k)];
                        const double outer = QLineF(e.vertex, e.away).length();
                        QPointF last;
                        bool first = true;
                        for (double d = outer - 5; d >= stop; d -= 3) {
                            QLineF toward(e.vertex, e.away);
                            toward.setLength(d);
                            state.erase({first ? toward.p2() : last, toward.p2()}, radius,
                                        canvas::VectorEraseMode::ToIntersection, first);
                            first = false;
                            last = toward.p2();
                        }
                        current = state.strokes();
                    }
                    double total = 0;
                    for (const doc::VectorStroke &piece : current)
                        for (std::size_t i = 0; i + 1 < piece.points.size(); ++i)
                            total += QLineF(P(piece.points[i]), P(piece.points[i + 1])).length();
                    if (current.size() != 3 || std::abs(total - sides) > 6.0)
                        ++bad;
                } while (std::next_permutation(order.begin(), order.end()));
            }
        QCOMPARE(bad, 0);

        // An eraser far from every line takes nothing, however many moves it makes.
        canvas::VectorEraseState far(strokes);
        far.erase({QPointF(100, 100), QPointF(120, 100)}, 20.0, canvas::VectorEraseMode::ToIntersection);
        QVERIFY(!far.changed());
        QCOMPARE(far.strokes().size(), std::size_t(3));
        // Once a line is cut, the cut-off piece is not touched again from afar.
        canvas::VectorEraseState cut(strokes);
        QLineF out(ends[0].vertex, ends[0].away);
        out.setLength(30);
        cut.erase({out.p2(), out.p2()}, 10.0, canvas::VectorEraseMode::ToIntersection);
        QCOMPARE(cut.strokes().size(), std::size_t(3));
        cut.erase({QPointF(100, 100), QPointF(120, 100)}, 10.0, canvas::VectorEraseMode::ToIntersection);
        QCOMPARE(cut.strokes().size(), std::size_t(3));
    }

    // The same with the tool itself, one press and drag after the other: the three strokes of a triangle, the outer ends
    // erased one by one (up to the intersection) leave the three sides, whatever the order.
    void theIntersectionEraserAcrossSeparateDragsKeepsTheTriangle()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto line = [](QPointF from, QPointF to) {
            doc::VectorStroke s;
            s.size = 17;
            s.color = 0xFFC81E1E;
            for (int i = 0; i <= 40; ++i) {
                brush::BrushInput in;
                in.x = from.x() + (to.x() - from.x()) * i / 40.0;
                in.y = from.y() + (to.y() - from.y()) * i / 40.0;
                s.points.push_back(in);
            }
            return s;
        };
        const std::vector<doc::VectorStroke> strokes{line({927, 245}, {973, 877}), line({723, 878}, {1303, 391}),
                                                     line({691, 309}, {1358, 843})};
        doc::Layer *layer = d.layer(controller.currentCel(), controller.currentDrawing()->id, controller.currentLayer());
        auto P = [](const brush::BrushInput &in) { return QPointF(in.x, in.y); };
        auto crossingOf = [&](int a, int b) {
            QPointF at;
            for (std::size_t i = 0; i + 1 < 41; ++i)
                for (std::size_t j = 0; j + 1 < 41; ++j)
                    if (QLineF(P(strokes[a].points[i]), P(strokes[a].points[i + 1]))
                            .intersects(QLineF(P(strokes[b].points[j]), P(strokes[b].points[j + 1])), &at)
                        == QLineF::BoundedIntersection)
                        return at;
            return QPointF();
        };
        const QPointF v01 = crossingOf(0, 1), v02 = crossingOf(0, 2), v12 = crossingOf(1, 2);
        struct End { QPointF vertex, away; };
        // The three ends on the high side of each stroke, then the three on the low side.
        const std::vector<End> ends{{v01, v01 + (v01 - v02)}, {v12, v12 + (v12 - v01)}, {v12, v12 + (v12 - v02)},
                                    {v02, v02 + (v02 - v01)}, {v01, v01 + (v01 - v12)}, {v02, v02 + (v02 - v12)}};
        const double sides = QLineF(v01, v02).length() + QLineF(v01, v12).length() + QLineF(v02, v12).length();

        state.setSize(tools::ToolId::Eraser, 30);
        state.setVectorEraser({tools::VectorEraserSettings::Mode::ToIntersection});
        // A few orders, among them the one that showed it: the lower right end, the one left of it, then the right one.
        const std::vector<std::vector<int>> orders{{2, 0, 1}, {0, 1, 2}, {1, 2, 0}, {2, 1, 0}, {0, 2, 1}, {1, 0, 2}};
        for (const std::vector<int> &order : orders) {
            layer->strokes = strokes;
            layer->image = doc::TiledImage();
            canvas::drawStrokes(layer->image, strokes, state, QRect(0, 0, d.width(), d.height()));
            std::vector<int> all = order;
            for (int k : order)
                all.push_back(k + 3);
            for (int k : all) {
                const End &e = ends[std::size_t(k)];
                canvas::VectorEraseTool tool(&controller, &state, [](const QString &) {});
                QLineF toward(e.vertex, e.away);
                const double outer = toward.length();
                toward.setLength(outer - 5);
                tool.press(toward.p2(), Qt::NoModifier);
                for (double dist = outer - 5; dist >= 18; dist -= 6) {
                    toward.setLength(dist);
                    tool.move(toward.p2(), Qt::NoModifier);
                }
                tool.release(toward.p2(), Qt::NoModifier);
            }
            QCOMPARE(layer->strokes.size(), std::size_t(3));
            double total = 0;
            for (const doc::VectorStroke &piece : layer->strokes)
                for (std::size_t i = 0; i + 1 < piece.points.size(); ++i)
                    total += QLineF(P(piece.points[i]), P(piece.points[i + 1])).length();
            QVERIFY2(std::abs(total - sides) < 6.0, qPrintable(QStringLiteral("left %1, the sides are %2").arg(total).arg(sides)));
        }
    }

    // Erase and flip under a selection, and merging, work on vector layers: the strokes are cut, mirrored or joined.
    void aVectorLayerErasesFlipsAndMerges()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };
        auto stroke = [&](int y) {
            state.setActiveTool(tools::ToolId::Brush);
            const QPoint start = canvas.view().documentToView().map(QPointF(900, y)).toPoint();
            QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
            for (int i = 1; i <= 30; ++i)
                QTest::mouseMove(&canvas, start + QPoint(i * 2, 0));
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, start + QPoint(60, 0));
        };
        stroke(540);
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const std::vector<doc::VectorStroke> original = layer().strokes;
        const double midX = original.front().points[15].x;

        // Erase the left half: what is kept lies on the right.
        QPainterPath left;
        left.addRect(0, 0, midX, d.height());
        controller.setSelection(left);
        QString why;
        QVERIFY(controller.eraseSelection(&why));
        QVERIFY(!layer().strokes.empty());
        for (const doc::VectorStroke &piece : layer().strokes)
            for (const brush::BrushInput &in : piece.points)
                QVERIFY(in.x >= midX - 0.5);
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QCOMPARE(layer().strokes.front().points.size(), original.front().points.size());

        // Flip the left half upside down: its strokes go across the middle of the selection.
        QPainterPath box;
        box.addRect(0, 0, midX, 1000);
        controller.setSelection(box);
        QVERIFY(controller.flipSelectionVertically(&why));
        int flipped = 0;
        for (const doc::VectorStroke &piece : layer().strokes)
            for (const brush::BrushInput &in : piece.points)
                if (in.x < midX - 1) {
                    QVERIFY(std::abs(in.y - 460.0) < 1.0); // it was at 540 in a box 1000 high: now at 1000 - 540
                    ++flipped;
                }
        QVERIFY(flipped > 0);
        controller.undo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QCOMPARE(layer().strokes.front().points[3].y, original.front().points[3].y);
        controller.clearSelection();

        // Merging two vector layers joins their strokes in the lower one; a raster layer does not mix with them.
        const doc::LayerId lower = controller.currentLayer();
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        const doc::LayerId upper = controller.currentLayer();
        stroke(700);
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        QVERIFY(controller.canMergeLayers({lower, upper}));
        QVERIFY(controller.mergeLayers({lower, upper}, &why));
        QCOMPARE(controller.currentLayer(), lower);
        QCOMPARE(layer().strokes.size(), std::size_t(2));
        QCOMPARE(layer().kind, doc::LayerKind::Vector);
        controller.undo();
        QVERIFY(controller.currentDrawing()->layer(upper));
        QCOMPARE(controller.currentDrawing()->layer(lower)->strokes.size(), std::size_t(1));
        const doc::LayerId raster = controller.currentDrawing()->layers.front().id;
        QVERIFY(!controller.canMergeLayers({raster, lower}));
    }

    // The eraser's strokes of a vector layer take away from their own layer only, also once merged: they are kept in a group
    // of their own, and the layer drawn again is as it was shown. Merged again, the groups stay apart.
    void mergingVectorLayersKeepsEachLayersErasersToItself()
    {
        tools::ToolState state;
        document::DocumentController controller;
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 1, "Layer 1").command);
        auto line = [](double y, bool erase) {
            doc::VectorStroke s;
            s.size = 20;
            s.erase = erase;
            for (int i = 0; i < 40; ++i) {
                brush::BrushInput in;
                in.x = 100 + i * 4;
                in.y = y;
                in.pressure = 1;
                s.points.push_back(in);
            }
            return s;
        };
        auto vectorLayer = [&](std::vector<doc::VectorStroke> strokes) {
            controller.addLayer(true, doc::LayerKind::Vector);
            doc::Layer *layer = d.layer(controller.currentCel(), controller.currentDrawingId(), controller.currentLayer());
            canvas::drawStrokes(layer->image, strokes, state, {});
            layer->strokes = std::move(strokes);
            return layer->id;
        };
        auto layerOf = [&](doc::LayerId id) { return d.layer(controller.currentCel(), controller.currentDrawingId(), id); };
        const doc::LayerId low = vectorLayer({line(120, false)});
        const doc::LayerId over = vectorLayer({line(300, false), line(120, true)}); // its eraser goes over the line below
        const doc::LayerId apart = vectorLayer({line(500, false), line(500, true)});
        QString why;
        QVERIFY2(controller.mergeLayers({low, over}, &why), qPrintable(why));
        QVERIFY(layerOf(low)->strokes[0].groups.empty());
        QVERIFY(!layerOf(low)->strokes[2].groups.empty()); // the eraser: in the group of its layer
        // The eraser did not take away the line it went over, nor does it once drawn again.
        QCOMPARE(doc::alphaOf(layerOf(low)->image.pixel(180, 120)), 255);
        doc::TiledImage again;
        canvas::drawStrokes(again, layerOf(low)->strokes, state, {});
        QCOMPARE(doc::alphaOf(again.pixel(180, 120)), 255);
        QCOMPARE(doc::alphaOf(again.pixel(180, 300)), 255);
        // The layer above that, merged in turn: its own eraser in a group, the earlier one in the group still.
        QVERIFY2(controller.mergeLayers({low, apart}, &why), qPrintable(why));
        const doc::Layer *merged = layerOf(low);
        doc::TiledImage once;
        canvas::drawStrokes(once, merged->strokes, state, {});
        for (const double y : {120.0, 300.0, 500.0})
            QCOMPARE(doc::alphaOf(once.pixel(180, int(y))), doc::alphaOf(merged->image.pixel(180, int(y))));
        QCOMPARE(doc::alphaOf(once.pixel(180, 120)), 255);
        QCOMPARE(doc::alphaOf(once.pixel(180, 500)), 0); // erased by its own eraser
        // Undo brings the layers back.
        controller.undo();
        controller.undo();
        QVERIFY(layerOf(low) && layerOf(over) && layerOf(apart));
    }

    // On a cel with keys a paste goes in as it is (the Transform tool moves the cel): strokes too, as strokes.
    void strokesArePastedOnACelWithKeys()
    {
        tools::ToolState state;
        document::DocumentController controller;
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 1, "Layer 1").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        controller.setCelKey(controller.currentCel(), 0, doc::CelPose{});
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        QVERIFY(state.keyframeMode());
        doc::VectorStroke line;
        line.size = 20;
        for (int i = 0; i < 40; ++i) {
            brush::BrushInput in;
            in.x = 100 + i * 4;
            in.y = 120;
            in.pressure = 1;
            line.points.push_back(in);
        }
        const std::vector<doc::VectorStroke> strokes{line};
        QImage image(180, 30, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::black);
        QVERIFY(controller.beginFloatingPaste(image, QPoint(95, 105), &strokes));
        auto layer = [&] { return d.layer(controller.currentCel(), controller.currentDrawingId(), controller.currentLayer()); };
        QCOMPARE(layer()->strokes.size(), std::size_t(1));
        QCOMPARE(doc::alphaOf(layer()->image.pixel(180, 120)), 255);
        QCOMPARE(controller.selection().boundingRect(), QRectF(95, 105, 180, 30));
        controller.undo();
        QVERIFY(layer()->strokes.empty() && layer()->image.isEmpty());
        // Where it cannot go it says so.
        QSignalSpy said(&canvas, &canvas::CanvasView::statusMessage);
        controller.setLayerChosen(false);
        QVERIFY(controller.beginFloatingPaste(image, QPoint(95, 105), &strokes));
        QVERIFY(layer()->strokes.empty());
        QCOMPARE(said.size(), 1);
    }

    // A shape on a vector layer is kept as strokes (the outline); rasterizing the layer lets the others tools in.
    void aShapeOnAVectorLayerIsKeptAndRasterizeLetsGo()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(500, 400);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 4, "Line").command);
        QVERIFY(controller.addLayer(true, doc::LayerKind::Vector));
        QCoreApplication::processEvents();
        auto layer = [&]() -> const doc::Layer & { return *controller.currentDrawing()->layer(controller.currentLayer()); };

        state.setColor(QColor(30, 30, 200));
        tools::ShapeSettings shape = state.shapeSettings();
        shape.kind = tools::ShapeSettings::Kind::Rectangle;
        shape.style = tools::ShapeSettings::Style::Outline;
        state.setShapeSettings(shape);
        canvas::ShapeTool tool(&controller, &state, [](const QString &) {});
        tool.press(QPointF(800, 400), Qt::NoModifier);
        tool.move(QPointF(1000, 500), Qt::NoModifier);
        tool.release(QPointF(1000, 500), Qt::NoModifier);
        QCOMPARE(layer().strokes.size(), std::size_t(1));
        const doc::VectorStroke &stroke = layer().strokes.front();
        int corners = 0;
        for (const brush::BrushInput &in : stroke.points)
            corners += in.corner;
        QVERIFY(corners >= 4);
        QVERIFY(qAlpha(layer().image.pixel(900, 400)) > 200); // on the top edge
        QCOMPARE(qAlpha(layer().image.pixel(900, 450)), 0);   // not filled
        controller.undo();
        QVERIFY(layer().strokes.empty());
        QVERIFY(layer().image.isEmpty());
        controller.redo();
        QCOMPARE(layer().strokes.size(), std::size_t(1));

        QString reason;
        QVERIFY(controller.canRasterizeLayers({controller.currentLayer()}));
        QVERIFY(controller.rasterizeLayers({controller.currentLayer()}, &reason));
        QCOMPARE(layer().kind, doc::LayerKind::Raster);
        QVERIFY(layer().strokes.empty());
        QVERIFY(qAlpha(layer().image.pixel(900, 400)) > 200);
        QVERIFY(!controller.canRasterizeLayers({controller.currentLayer()}));
        controller.undo();
        QCOMPARE(layer().kind, doc::LayerKind::Vector);
        QCOMPARE(layer().strokes.size(), std::size_t(1));
    }

    // A stroke on an empty frame that leaves nothing (the selection is elsewhere) takes back the frame it made when it
    // ends: nothing may look at the image that went with it afterwards (the line start was read from it: a crash).
    void aStrokeThatPaintsNothingOnAnEmptyFrame()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(400, 300);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setActiveTool(tools::ToolId::Brush);
        QPainterPath elsewhere;
        elsewhere.addRect(0, 0, 10, 10);
        controller.setSelection(elsewhere); // the pen paints only inside it
        QVERIFY(!controller.currentDrawing());
        const QPoint p = canvas.view().documentToView().map(QPointF(960, 540)).toPoint();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, p);
        for (int i = 1; i <= 10; ++i)
            QTest::mouseMove(&canvas, p + QPoint(i * 6, i * 2));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, p + QPoint(60, 20));
        QCoreApplication::processEvents();
        QVERIFY(!controller.currentDrawing()); // the empty frame stays empty
    }


    // With a cel or a frame selected (or the camera), the pixel tools that work on one layer show the "not allowed"
    // cursor, not the brush; those that work on all the chosen layers (move, transform, puppet) do not, but on the camera.
    void cursorSaysNoWhenNothingCanBeDrawnOn()
    {
        tools::ToolState state;
        document::DocumentController controller;
        QImage image(20, 20, QImage::Format_ARGB32);
        image.fill(Qt::red);
        controller.importImage(image, QStringLiteral("red")); // the frame has a drawing
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(400, 300);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));

        state.setActiveTool(tools::ToolId::Brush);
        controller.setLayerChosen(true);
        QVERIFY(!controller.drawingBlocked());
        QVERIFY(canvas.cursor().shape() != Qt::ForbiddenCursor);

        controller.setLayerChosen(false); // a cel or a frame is selected
        QVERIFY(controller.drawingBlocked());
        QCOMPARE(canvas.cursor().shape(), Qt::ForbiddenCursor);
        state.setActiveTool(tools::ToolId::Fill);
        QCOMPARE(canvas.cursor().shape(), Qt::ForbiddenCursor);
        state.setActiveTool(tools::ToolId::Hand); // moving the view is always fine
        QVERIFY(canvas.cursor().shape() != Qt::ForbiddenCursor);
        state.setActiveTool(tools::ToolId::RectSelect);
        QVERIFY(canvas.cursor().shape() != Qt::ForbiddenCursor);
        // The tools that work on all the layers chosen (a cel's or a frame's) do work then.
        for (tools::ToolId tool : {tools::ToolId::Move, tools::ToolId::Transform, tools::ToolId::Puppet}) {
            state.setActiveTool(tool);
            QVERIFY(canvas.cursor().shape() != Qt::ForbiddenCursor);
        }
        controller.addCamera();
        controller.selectCamera(true); // not on the camera
        QVERIFY(controller.cameraSelected());
        QCOMPARE(canvas.cursor().shape(), Qt::ForbiddenCursor);
        controller.selectCamera(false);

        state.setActiveTool(tools::ToolId::Brush);
        controller.setLayerChosen(true);
        QVERIFY(canvas.cursor().shape() != Qt::ForbiddenCursor); // back to the brush

        // An empty frame is drawn on even so: drawing makes the drawing there.
        controller.setLayerChosen(false);
        controller.setCurrentFrame(controller.document().frameCount() + 10);
        QVERIFY(!controller.drawingBlocked());
    }


    // The perspective button adds a perspective layer: a grid that cannot be
    // drawn on, and that the panel has no controls for (it is set on the canvas).
    void perspectiveLayers()
    {
        document::DocumentController controller;
        ui::LayersPanel panel(&controller);
        panel.resize(320, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 1, "Line").command);
        QCoreApplication::processEvents();

        auto *add = panel.findChild<QToolButton *>(QStringLiteral("addPerspective"));
        QVERIFY(add && add->isEnabled());
        add->click();
        QCoreApplication::processEvents();
        const doc::Drawing &drawing = *controller.currentDrawing();
        const doc::Layer *grid = drawing.layer(controller.currentLayer());
        QVERIFY(grid && grid->kind == doc::LayerKind::Perspective);
        QCOMPARE(grid->properties.name, std::string("Perspective 1"));
        QCOMPARE(grid->properties.perspective.originX, d.width() / 2.0); // fit to the document
        QCOMPARE(grid->properties.perspective.position, perspective::Vec3());
        QVERIFY(!panel.findChild<QSlider *>(QStringLiteral("perspectiveTilt"))); // no controls in the panel

        // Not drawn on, nor worked on with the selection tools.
        QString reason;
        QVERIFY(!controller.beginPaint(true, &reason));
        QVERIFY(reason.contains(QStringLiteral("perspective")));
        controller.selectAll();
        QVERIFY(!controller.eraseSelection(&reason));
        QVERIFY(reason.contains(QStringLiteral("perspective")));
    }


    // The handles of a perspective layer on the canvas, whatever the tool: the
    // middle square moves the plane, the arrows move it along its axes, the
    // rings turn it around them, the corner sizes the cells, the button opens
    // the settings. Each drag is live and one undo step.
    void transparentColorErasesWithTheBrush()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(900, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setColor(Qt::red);
        state.setSize(tools::ToolId::Brush, 24.0);
        auto stroke = [&](double y) {
            const QTransform toView = canvas.view().documentToView();
            const QPoint a = toView.map(QPointF(100, y)).toPoint(), b = toView.map(QPointF(300, y)).toPoint();
            QTest::mousePress(&canvas, Qt::LeftButton, {}, a);
            QTest::mouseMove(&canvas, (a + b) / 2);
            QTest::mouseMove(&canvas, b);
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, b);
        };
        auto alpha = [&](int x, int y) {
            return qAlpha(controller.currentDrawing()->layers.front().image.pixel(x, y));
        };
        stroke(200);
        QVERIFY(alpha(200, 200) > 0);

        // The panel's bar selects it; the wheel's colors (and the swap) select the main color back.
        ui::ColorWheelPanel panel(&state);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto *swatches = panel.findChild<ui::ColorSwatchPair *>();
        QVERIFY(swatches);
        QVERIFY(!state.transparentSelected());
        QTest::mouseClick(swatches, Qt::LeftButton, {}, QPoint(swatches->width() / 2, swatches->height() - 4));
        QVERIFY(state.transparentSelected());

        // The brush now erases (its tip, its size), and stays erasing stroke after stroke.
        stroke(200);
        QCOMPARE(alpha(200, 200), 0);
        QCOMPARE(state.activeTool(), tools::ToolId::Brush);
        stroke(300);
        QVERIFY(controller.currentDrawing()->layers.front().image.pixel(200, 300) == 0);

        state.setColor(Qt::red); // choosing a color, even the same one
        QVERIFY(!state.transparentSelected());
        stroke(300);
        QVERIFY(alpha(200, 300) > 0);
        state.setTransparentSelected(true);
        state.switchColor();
        QVERIFY(!state.transparentSelected());
    }


    // The camera selected in the Layers panel is moved, zoomed and turned on the canvas with its frame and handles;
    // what is changed at the current frame is the camera's key there, and a drag is one undo step.
    void cameraGizmoMovesZoomsAndTurnsTheCamera()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(1000, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        using Handle = canvas::CameraGizmo::Handle;
        const canvas::CameraGizmo &gizmo = canvas.cameraGizmo();
        const double zoom = canvas.view().zoom();
        auto at = [&](Handle h) {
            const auto p = gizmo.handlePoint(h, canvas.view());
            return p ? canvas.view().documentToView().map(*p) : QPointF(-1000, -1000);
        };
        auto drag = [&](QPointF from, QPointF by) {
            QTest::mousePress(&canvas, Qt::LeftButton, {}, from.toPoint());
            QTest::mouseMove(&canvas, (from + by * 0.5).toPoint());
            QTest::mouseMove(&canvas, (from + by).toPoint());
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, (from + by).toPoint());
        };
        auto near = [](double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; };

        // No camera, or one that is not selected, has no handles.
        QCOMPARE(gizmo.handleAt(QPointF(100, 100), canvas.view()), Handle::None);
        controller.addCamera();
        QVERIFY(!gizmo.editable());
        QCOMPARE(gizmo.handleAt(QPointF(100, 100), canvas.view()), Handle::None);
        controller.selectCamera(true);
        QVERIFY(gizmo.editable());
        for (Handle h : {Handle::Move, Handle::Scale, Handle::Rotate}) {
            const auto p = gizmo.handlePoint(h, canvas.view());
            QVERIFY2(p, qPrintable(QStringLiteral("handle %1 shown").arg(int(h))));
            QCOMPARE(gizmo.handleAt(*p, canvas.view()), h);
        }
        const doc::CameraPose whole = controller.camera()->poseAt(0);
        const QString undoBefore = controller.undoText();

        // Inside the frame: the camera moves as far as the pen went (the brush is the tool: it draws nothing).
        QVERIFY(tools::ToolState::isPaintTool(state.activeTool()));
        drag(at(Handle::Move), QPointF(60, -30));
        QVERIFY(near(controller.camera()->poseAt(0).centerX, whole.centerX + 60.0 / zoom, 2.0 / zoom));
        QVERIFY(near(controller.camera()->poseAt(0).centerY, whole.centerY - 30.0 / zoom, 2.0 / zoom));
        QCOMPARE(controller.camera()->keys().size(), size_t(1)); // the key at frame 0 changed
        QCOMPARE(controller.undoText(), QStringLiteral("Undo camera"));
        QVERIFY(controller.document().celCount() == 0 || controller.currentDrawing() == nullptr
                || controller.currentDrawing()->layers.front().image.isEmpty());
        controller.undo(); // the whole drag at once
        QCOMPARE(controller.camera()->poseAt(0), whole);
        QCOMPARE(controller.undoText(), undoBefore);

        // At another frame, the same drag makes a key there; the first one stays.
        controller.setCurrentFrame(12);
        QVERIFY(controller.camera()->keyAt(12) == nullptr);
        drag(at(Handle::Move), QPointF(-80, 40));
        QCOMPARE(controller.camera()->keys().size(), size_t(2));
        QVERIFY(controller.camera()->keyAt(12));
        QVERIFY(near(controller.camera()->poseAt(12).centerX, whole.centerX - 80.0 / zoom, 2.0 / zoom));
        QCOMPARE(controller.camera()->poseAt(0), whole);
        controller.undo();
        QCOMPARE(controller.camera()->keys().size(), size_t(1));

        // A corner pulled out: the frame is bigger, the camera sees more, the zoom is less; pushed in, more.
        const QPointF center = at(Handle::Move);
        QPointF corner = at(Handle::Scale);
        QPointF out = (corner - center) * 0.5; // half as far again
        drag(corner, out);
        QVERIFY(near(controller.camera()->poseAt(12).zoom, 1.0 / 1.5, 0.03));
        QVERIFY(near(controller.camera()->poseAt(12).centerX, whole.centerX, 1.0)); // around its middle
        controller.undo();
        corner = at(Handle::Scale);
        drag(corner, (center - corner) * 0.5); // half way in
        QVERIFY(near(controller.camera()->poseAt(12).zoom, 2.0, 0.08));
        controller.undo();

        // The knob carried a quarter of a turn round the middle turns the camera that much, clockwise.
        const QPointF knob = at(Handle::Rotate);
        const QPointF arm = knob - center;
        const QPointF quarter(-arm.y(), arm.x()); // the arm a quarter turn on, clockwise on the screen (y down)
        drag(knob, quarter - arm);
        QVERIFY(near(controller.camera()->poseAt(12).rotation, 90.0, 3.0));
        controller.undo();
        // Round more than a turn: it goes on.
        QTest::mousePress(&canvas, Qt::LeftButton, {}, knob.toPoint());
        for (int i = 1; i <= 12; ++i) {
            const double a = i * 35.0 * 3.14159265358979 / 180.0; // 420 degrees in all
            const QPointF at2 = center + QPointF(arm.x() * std::cos(a) - arm.y() * std::sin(a),
                                                 arm.x() * std::sin(a) + arm.y() * std::cos(a));
            QTest::mouseMove(&canvas, at2.toPoint());
        }
        const double end = 420.0 * 3.14159265358979 / 180.0;
        const QPointF last = center + QPointF(arm.x() * std::cos(end) - arm.y() * std::sin(end),
                                              arm.x() * std::sin(end) + arm.y() * std::cos(end));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, last.toPoint());
        QVERIFY(near(controller.camera()->poseAt(12).rotation, 420.0, 4.0));
        controller.undo();

        // A press that moves nothing is no step.
        const QString text = controller.undoText();
        drag(at(Handle::Move), QPointF(0, 0));
        QCOMPARE(controller.undoText(), text);

        // Off: no handles, and the pen is the tool's again.
        controller.setCameraVisible(false);
        QVERIFY(!gizmo.editable());
        QCOMPARE(gizmo.handleAt(center, canvas.view()), Handle::None);
        controller.setCameraVisible(true);
        controller.selectCamera(false);
        QVERIFY(!gizmo.editable());
    }

    void perspectiveGizmo()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(1000, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        doc::Document &d = controller.documentForCommands();
        controller.execute(doc::makeNewDrawing(d, controller.currentCel(), 0, 1, "Line").command);
        using Handle = canvas::PerspectiveGizmo::Handle;
        const canvas::PerspectiveGizmo &gizmo = canvas.perspectiveGizmo();
        QVERIFY(!gizmo.target()); // a raster layer is current
        QVERIFY(controller.addLayer(false, doc::LayerKind::Perspective));
        QVERIFY(gizmo.target());
        const doc::Drawing &drawing = *controller.currentDrawing();
        const doc::LayerId id = controller.currentLayer();
        auto grid = [&] { return drawing.layer(id)->properties.perspective; };
        auto at = [&](Handle h) {
            const auto p = gizmo.handlePoint(h, canvas.view());
            return p ? canvas.view().documentToView().map(*p) : QPointF(-1000, -1000);
        };
        for (Handle h : {Handle::Move, Handle::AxisX, Handle::AxisY, Handle::AxisZ, Handle::RingX, Handle::RingY,
                         Handle::RingZ, Handle::Scale, Handle::Menu}) {
            const auto p = gizmo.handlePoint(h, canvas.view());
            QVERIFY2(p, qPrintable(QStringLiteral("handle %1 shown").arg(int(h))));
            QCOMPARE(gizmo.handleAt(*p, canvas.view()), h);
        }
        auto drag = [&](QPointF from, QPointF by) {
            QTest::mousePress(&canvas, Qt::LeftButton, {}, from.toPoint());
            QTest::mouseMove(&canvas, (from + by * 0.5).toPoint());
            QTest::mouseMove(&canvas, (from + by).toPoint());
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, (from + by).toPoint());
        };
        auto near = [](double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; };
        const double zoom = canvas.view().zoom();
        const QString undoBefore = controller.undoText();

        // The middle square: as far as the pointer went, on the sheet (the brush is the tool).
        QVERIFY(tools::ToolState::isPaintTool(state.activeTool()));
        drag(at(Handle::Move), QPointF(60, -30));
        QVERIFY(near(grid().position.x, 60.0 / zoom, 2.0 / zoom));
        QVERIFY(near(grid().position.y, -30.0 / zoom, 2.0 / zoom));
        QCOMPARE(grid().position.z, 0.0);
        QCOMPARE(controller.undoText(), QStringLiteral("Undo layer properties"));
        QVERIFY(drawing.layers.front().image.isEmpty()); // the brush drew nothing
        controller.undo();
        QCOMPARE(grid().position, perspective::Vec3());
        QCOMPARE(controller.undoText(), undoBefore);

        // The blue arrow: along the plane's normal, the orientation left alone.
        const perspective::Rotation orientation = grid().orientation;
        const QPointF blue = at(Handle::AxisZ) - at(Handle::Move);
        drag(at(Handle::AxisZ), blue / std::hypot(blue.x(), blue.y()) * 40.0);
        const perspective::Vec3 normal = perspective::axis(grid(), {0, 0, -1});
        QVERIFY(perspective::dot(grid().position, normal) > 1.0);
        const perspective::Vec3 rest = grid().position - normal * perspective::dot(grid().position, normal);
        QVERIFY(std::sqrt(perspective::dot(rest, rest)) < 1e-6); // only along it
        QCOMPARE(grid().orientation, orientation);
        controller.undo();

        // The blue ring: around the normal, which stays put; the grid's lines turn.
        const perspective::Vec3 xBefore = perspective::axis(grid(), {1, 0, 0});
        QPointF from = at(Handle::RingZ);
        drag(from, QPointF(25, 25));
        const perspective::Vec3 normalAfter = perspective::axis(grid(), {0, 0, -1});
        QVERIFY(perspective::dot(normalAfter, normal) > 1.0 - 1e-9);
        QVERIFY(perspective::dot(perspective::axis(grid(), {1, 0, 0}), xBefore) < 0.999);
        QCOMPARE(grid().position, perspective::Vec3());
        QCOMPARE(controller.undoText(), QStringLiteral("Undo layer properties"));
        controller.undo();
        QCOMPARE(grid().orientation, orientation);

        // The red ring: around the grid's x axis, which stays put.
        drag(at(Handle::RingX), QPointF(0, 30));
        QVERIFY(perspective::dot(perspective::axis(grid(), {1, 0, 0}), xBefore) > 1.0 - 1e-9);
        QVERIFY(perspective::dot(perspective::axis(grid(), {0, 0, -1}), normal) < 0.999);
        controller.undo();

        // The corner: away from the middle, bigger cells.
        const double cell = grid().cell;
        const QPointF out = at(Handle::Scale) - at(Handle::Move);
        drag(at(Handle::Scale), out * 0.5);
        QVERIFY(grid().cell > cell * 1.3);
        controller.undo();
        QCOMPARE(grid().cell, cell);

        // The settings menu: each choice an undo step.
        QMenu *menu = const_cast<canvas::PerspectiveGizmo &>(gizmo).createMenu(&canvas);
        auto find = [](QMenu *m, const QString &text) -> QAction * {
            for (QAction *a : m->actions())
                if (a->text() == text)
                    return a;
            return nullptr;
        };
        QMenu *cells = find(menu, QStringLiteral("Cells"))->menu();
        QAction *four = nullptr;
        for (QAction *a : cells->actions())
            if (a->data().toInt() == 4)
                four = a;
        QVERIFY(four);
        four->trigger();
        QCOMPARE(grid().cells, 4);
        find(menu, QStringLiteral("Show horizon"))->toggle();
        QVERIFY(!grid().horizon);
        drag(at(Handle::RingY), QPointF(30, 0));
        QVERIFY(!(grid().orientation == orientation));
        find(menu, QStringLiteral("Reset rotation"))->trigger();
        QCOMPARE(grid().orientation, perspective::Grid().orientation);
        delete menu;

        // Locked: shown, but no handle takes the pointer.
        doc::LayerProperties locked = drawing.layer(id)->properties;
        locked.locked = true;
        controller.execute(doc::makeSetLayerProperties(d, controller.currentCel(), drawing.id, id, locked));
        const auto middle = gizmo.handlePoint(Handle::Move, canvas.view());
        QVERIFY(middle);
        QCOMPARE(gizmo.handleAt(*middle, canvas.view()), Handle::None);
        const perspective::Vec3 position = grid().position;
        drag(at(Handle::Move), QPointF(50, 0));
        QCOMPARE(grid().position, position);

        // Another layer current: no handles.
        controller.setCurrentLayer(drawing.layers.front().id);
        QVERIFY(!gizmo.target());
        QCOMPARE(gizmo.handleAt(*middle, canvas.view()), Handle::None);
    }


    // Smudge drags the color under the pen along; Blur softens an edge; each is one undo step, and a
    // drag that is cancelled leaves the layer as it was.
    void blendToolSmudgesAndBlurs()
    {
        tools::ToolState state;
        document::DocumentController controller;
        QImage image(200, 100, QImage::Format_ARGB32);
        image.fill(Qt::red);
        controller.importImage(image, QStringLiteral("red")); // x 860..1059, y 490..589
        controller.clearSelection();
        const doc::Cel &cel = *controller.document().cel(controller.currentCel());
        auto pixel = [&](int x, int y) { return cel.drawingAt(0)->layers.front().image.pixel(x, y); };
        canvas::BlendTool tool(&controller, &state, [](const QString &) {});
        state.setSize(tools::ToolId::Blend, 60);
        state.setOpacity(tools::ToolId::Blend, 1.0);

        QCOMPARE(qAlpha(pixel(1075, 540)), 0);
        tool.press({1000, 540}, Qt::NoModifier);
        QVERIFY(tool.isActive());
        for (int x = 1000; x <= 1120; x += 10)
            tool.move({double(x), 540}, Qt::NoModifier);
        tool.release({1120, 540}, Qt::NoModifier);
        QVERIFY(!tool.isActive());
        QVERIFY(qAlpha(pixel(1075, 540)) > 60); // the red was pulled out past the edge
        QVERIFY(qRed(pixel(1075, 540)) > 0);
        QCOMPARE(controller.undoText(), QStringLiteral("Undo blend"));
        controller.undo();
        QCOMPARE(qAlpha(pixel(1075, 540)), 0);

        // Blur: the hard edge at x = 1059 softens on both sides.
        tools::BlendSettings blend;
        blend.mode = tools::BlendSettings::Mode::Blur;
        state.setBlendSettings(blend);
        QCOMPARE(qAlpha(pixel(1058, 540)), 255);
        QCOMPARE(qAlpha(pixel(1060, 540)), 0);
        tool.press({1059, 520}, Qt::NoModifier);
        for (int y = 520; y <= 560; y += 5)
            tool.move({1059, double(y)}, Qt::NoModifier);
        tool.release({1059, 560}, Qt::NoModifier);
        QVERIFY(qAlpha(pixel(1058, 540)) < 255);
        QVERIFY(qAlpha(pixel(1060, 540)) > 0);
        controller.undo();

        // Cancelled: nothing changes and nothing is left to undo.
        const bool couldUndo = controller.canUndo();
        tool.press({1000, 540}, Qt::NoModifier);
        tool.move({1100, 540}, Qt::NoModifier);
        tool.cancel();
        QVERIFY(!tool.isActive());
        QCOMPARE(qAlpha(pixel(1075, 540)), 0);
        QCOMPARE(controller.canUndo(), couldUndo);
    }


    // Liquify pushes the pixels along with the pen, and expands what is under it; the selection protects the rest.
    void liquifyToolMovesPixels()
    {
        tools::ToolState state;
        document::DocumentController controller;
        QImage bar(100, 10, QImage::Format_ARGB32);
        bar.fill(Qt::green);
        controller.importImage(bar, QStringLiteral("bar")); // x 910..1009, y 535..544
        controller.clearSelection();
        const doc::Cel &cel = *controller.document().cel(controller.currentCel());
        auto pixel = [&](int x, int y) { return cel.drawingAt(0)->layers.front().image.pixel(x, y); };
        canvas::LiquifyTool tool(&controller, &state, [](const QString &) {});
        state.setSize(tools::ToolId::Liquify, 80);
        state.setOpacity(tools::ToolId::Liquify, 1.0);

        QCOMPARE(qAlpha(pixel(915, 540)), 255);
        tool.press({905, 540}, Qt::NoModifier);
        for (int x = 905; x <= 960; x += 5)
            tool.move({double(x), 540}, Qt::NoModifier);
        tool.release({960, 540}, Qt::NoModifier);
        QVERIFY(qAlpha(pixel(915, 540)) < 128); // the left end of the bar was swept to the right
        QCOMPARE(controller.undoText(), QStringLiteral("Undo liquify"));
        controller.undo();
        QCOMPARE(qAlpha(pixel(915, 540)), 255);

        // Held by a selection, what lies outside does not move.
        QPainterPath area;
        area.addRect(900, 500, 30, 80); // x 900..929
        controller.setSelection(area);
        tool.press({905, 540}, Qt::NoModifier);
        for (int x = 905; x <= 960; x += 5)
            tool.move({double(x), 540}, Qt::NoModifier);
        tool.release({960, 540}, Qt::NoModifier);
        QCOMPARE(qAlpha(pixel(950, 540)), 255);
        controller.clearSelection();

        // Expand: a small square swells under the pen (in a document of its own).
        document::DocumentController other;
        QImage dot(20, 20, QImage::Format_ARGB32);
        dot.fill(Qt::red);
        other.importImage(dot, QStringLiteral("dot")); // x 950..969, y 530..549
        other.clearSelection();
        const doc::Cel &otherCel = *other.document().cel(other.currentCel());
        auto dotPixel = [&](int x, int y) { return otherCel.drawingAt(0)->layers.front().image.pixel(x, y); };
        canvas::LiquifyTool expand(&other, &state, [](const QString &) {});
        tools::LiquifySettings liquify;
        liquify.mode = tools::LiquifySettings::Mode::Expand;
        state.setLiquifySettings(liquify);
        QCOMPARE(qAlpha(dotPixel(972, 540)), 0);
        expand.press({960, 540}, Qt::NoModifier);
        for (int i = 0; i < 6; ++i) {
            expand.move({980, 540}, Qt::NoModifier);
            expand.move({960, 540}, Qt::NoModifier);
        }
        expand.release({960, 540}, Qt::NoModifier);
        QVERIFY(qAlpha(dotPixel(972, 540)) > 0);
    }


    // The blend and liquify tools have their sub tools, and picking one sets the mode.
    void blendAndLiquifyHaveSubTools()
    {
        tools::ToolState state;
        const auto blend = tools::builtInPresets(tools::ToolId::Blend);
        QCOMPARE(blend.size(), 2);
        tools::applyPreset(state, blend[1]);
        QCOMPARE(state.blendSettings().mode, tools::BlendSettings::Mode::Blur);
        const auto liquify = tools::builtInPresets(tools::ToolId::Liquify);
        QCOMPARE(liquify.size(), 3);
        tools::applyPreset(state, liquify[2]);
        QCOMPARE(state.liquifySettings().mode, tools::LiquifySettings::Mode::Shrink);
        QCOMPARE(state.settings(tools::ToolId::Blend).opacity, 0.6); // a mode keeps size and strength
    }


    // The shape tool draws a rectangle, an ellipse or a line as one undo step; the selection holds it,
    // a click draws nothing.
    void shapeToolDrawsShapes()
    {
        tools::ToolState state;
        document::DocumentController controller;
        controller.clearSelection();
        const doc::Cel &cel = *controller.document().cel(controller.currentCel());
        auto alphaAt = [&](int x, int y) {
            return cel.drawingAt(0) ? qAlpha(cel.drawingAt(0)->layers.front().image.pixel(x, y)) : 0;
        };
        canvas::ShapeTool tool(&controller, &state, [](const QString &) {});
        state.setColor(Qt::red);
        state.setSize(tools::ToolId::Shape, 4);

        // A click only.
        tool.press({100, 100}, Qt::NoModifier);
        tool.release({100, 100}, Qt::NoModifier);
        QVERIFY(!controller.canUndo());

        // An outlined rectangle: the edge is drawn, the inside is not.
        tool.press({100, 100}, Qt::NoModifier);
        QVERIFY(tool.isActive());
        tool.move({200, 160}, Qt::NoModifier);
        tool.release({200, 160}, Qt::NoModifier);
        QVERIFY(!tool.isActive());
        QCOMPARE(alphaAt(150, 100), 255);
        QCOMPARE(alphaAt(100, 130), 255);
        QCOMPARE(alphaAt(150, 130), 0);
        QCOMPARE(controller.undoText(), QStringLiteral("Undo shape"));
        controller.undo();
        QCOMPARE(alphaAt(150, 100), 0);

        // Filled, at half opacity, inside a selection that holds back the right part.
        tools::ShapeSettings shape = state.shapeSettings();
        shape.style = tools::ShapeSettings::Style::Filled;
        state.setShapeSettings(shape);
        state.setOpacity(tools::ToolId::Shape, 0.5);
        QPainterPath area;
        area.addRect(0, 0, 150, 1080);
        controller.setSelection(area);
        tool.press({100, 100}, Qt::NoModifier);
        tool.release({200, 160}, Qt::NoModifier);
        QVERIFY(qAbs(alphaAt(120, 130) - 128) <= 1);
        QCOMPARE(alphaAt(180, 130), 0);
        controller.undo();
        controller.clearSelection();

        // Shift makes a circle, Alt grows it from the center.
        shape.kind = tools::ShapeSettings::Kind::Ellipse;
        state.setShapeSettings(shape);
        state.setOpacity(tools::ToolId::Shape, 1.0);
        tool.press({300, 300}, Qt::AltModifier | Qt::ShiftModifier);
        tool.release({340, 310}, Qt::AltModifier | Qt::ShiftModifier);
        QCOMPARE(alphaAt(300, 300), 255); // the center
        QCOMPARE(alphaAt(300, 262), 255); // 40 up: a circle, not a 10 px high ellipse
        QCOMPARE(alphaAt(300, 350), 0);   // beyond the radius
    }


    // A polygon is made of clicks: the first point closes it, Enter or a double click finish it, Esc drops it.
    void shapeToolPolygonAndCurveTakeClicks()
    {
        tools::ToolState state;
        document::DocumentController controller;
        controller.clearSelection();
        const doc::Cel &cel = *controller.document().cel(controller.currentCel());
        auto alphaAt = [&](int x, int y) {
            return cel.drawingAt(0) ? qAlpha(cel.drawingAt(0)->layers.front().image.pixel(x, y)) : 0;
        };
        canvas::ShapeTool tool(&controller, &state, [](const QString &) {});
        state.setSize(tools::ToolId::Shape, 4);
        tools::ShapeSettings shape;
        shape.kind = tools::ShapeSettings::Kind::Polygon;
        shape.style = tools::ShapeSettings::Style::Filled;
        state.setShapeSettings(shape);

        auto click = [&](double x, double y) {
            tool.press({x, y}, Qt::NoModifier);
            QVERIFY(!tool.isActive()); // no drag: the canvas does not hold the tool
            tool.release({x, y}, Qt::NoModifier);
        };
        click(100, 100);
        QVERIFY(tool.hasPendingEdit());
        click(200, 100);
        click(200, 200);
        QVERIFY(!controller.canUndo()); // nothing drawn yet
        click(100, 100);                // back on the first point: done
        QVERIFY(!tool.hasPendingEdit());
        QCOMPARE(alphaAt(180, 110), 255); // inside the triangle
        QCOMPARE(alphaAt(110, 190), 0);   // the other half of the square
        QCOMPARE(controller.undoText(), QStringLiteral("Undo shape"));
        controller.undo();

        // Esc drops it; two points are too few for a polygon.
        click(100, 100);
        click(200, 100);
        QVERIFY(tool.keyPress(Qt::Key_Escape));
        QVERIFY(!tool.hasPendingEdit());
        click(100, 100);
        click(200, 100);
        tool.commit();
        QVERIFY(!controller.canUndo());

        // A curve goes through its points and is finished by Enter; Backspace takes a point back.
        shape.kind = tools::ShapeSettings::Kind::Curve;
        state.setShapeSettings(shape);
        click(100, 300);
        click(150, 250);
        click(200, 300);
        click(250, 350);
        QVERIFY(tool.keyPress(Qt::Key_Backspace));
        QVERIFY(tool.keyPress(Qt::Key_Return));
        QCOMPARE(alphaAt(150, 250), 255);
        QCOMPARE(alphaAt(200, 300), 255);
        QCOMPARE(alphaAt(250, 350), 0); // the removed point
        QVERIFY(!tool.keyPress(Qt::Key_Return)); // nothing in progress
    }


    void shapeToolRoundedRectangleRoundsItsCorners()
    {
        tools::ToolState state;
        document::DocumentController controller;
        controller.clearSelection();
        const doc::Cel &cel = *controller.document().cel(controller.currentCel());
        canvas::ShapeTool tool(&controller, &state, [](const QString &) {});
        tools::ShapeSettings shape;
        shape.kind = tools::ShapeSettings::Kind::RoundedRectangle;
        shape.style = tools::ShapeSettings::Style::Filled;
        shape.cornerRadius = 30;
        state.setShapeSettings(shape);
        tool.press({100, 100}, Qt::NoModifier);
        tool.release({300, 200}, Qt::NoModifier);
        const auto &image = cel.drawingAt(0)->layers.front().image;
        QCOMPARE(qAlpha(image.pixel(200, 150)), 255);
        QCOMPARE(qAlpha(image.pixel(101, 101)), 0); // the corner is cut off
        QCOMPARE(qAlpha(image.pixel(200, 101)), 255);
    }


    void shapeGeometryConstrains()
    {
        using Kind = tools::ShapeSettings::Kind;
        const QPointF a(10, 10);
        const auto square = canvas::shapeGeometry(Kind::Rectangle, a, {50, 30}, Qt::ShiftModifier);
        QCOMPARE(square.box, QRectF(10, 10, 40, 40));
        const auto centered = canvas::shapeGeometry(Kind::Rectangle, a, {20, 15}, Qt::AltModifier);
        QCOMPARE(centered.box, QRectF(0, 5, 20, 10));
        const auto flat = canvas::shapeGeometry(Kind::Line, a, {50, 14}, Qt::ShiftModifier); // ~5.7°: snaps to 0°
        QVERIFY(qAbs(flat.line.p2().y() - 10) < 1e-6);
        QVERIFY(qAbs(flat.line.length() - QLineF(a, QPointF(50, 14)).length()) < 1e-6);
    }


    void shapeHasSubTools()
    {
        tools::ToolState state;
        const auto presets = tools::builtInPresets(tools::ToolId::Shape);
        QCOMPARE(presets.size(), 6);
        tools::applyPreset(state, presets[3]);
        QCOMPARE(state.shapeSettings().kind, tools::ShapeSettings::Kind::Ellipse);
        tools::applyPreset(state, presets[5]);
        QCOMPARE(state.shapeSettings().kind, tools::ShapeSettings::Kind::Curve);
        QCOMPARE(state.settings(tools::ToolId::Shape).size, 4.0); // a kind keeps the thickness
    }


    // The snap picks the axis closest to the direction of the pen, once it has moved far enough, and
    // puts the pen on that axis's line through the start.
    void perspectiveSnapChoosesTheNearestAxis()
    {
        const perspective::Grid grid = perspective::defaultGrid(1920, 1080);
        const QPointF start(900, 500);
        const auto dirs = canvas::PerspectiveSnap::directions(grid, start);
        for (int axis = 0; axis < 3; ++axis) {
            if (!dirs[std::size_t(axis)])
                continue;
            const QPointF u = *dirs[std::size_t(axis)];
            const double a = 5 * std::numbers::pi / 180; // a little off the axis
            const QPointF off(u.x() * std::cos(a) - u.y() * std::sin(a), u.x() * std::sin(a) + u.y() * std::cos(a));
            canvas::PerspectiveSnap snap;
            snap.begin(grid, start, 10.0);
            QVERIFY(!snap.update(start + off * 5)); // not far enough: not decided yet
            QVERIFY(!snap.decided());
            QVERIFY(snap.update(start + off * 100));
            // (two axes can share a direction: the one found must be as close as this)
            const QPointF onLine = snap.snapped(start + off * 100);
            const QPointF along = *dirs[std::size_t(snap.axis())];
            const QPointF w = onLine - start;
            QVERIFY(std::abs(w.x() * along.y() - w.y() * along.x()) < 1e-6); // on the line through the start
            QVERIFY(std::hypot(w.x(), w.y()) > 90 && std::hypot(w.x(), w.y()) < 101);
            // Kept: turning the pen another way afterwards does not change the axis.
            const int chosen = snap.axis();
            snap.update(start + QPointF(-off.y(), off.x()) * 100);
            QCOMPARE(snap.axis(), chosen);
        }
    }


    // Shift held: a straight line from where the last stroke ended to the pen, drawn when the pen touches;
    // letting go of Shift drops it; until a touch nothing is drawn.
    void heldShiftPlacesAStraightLineFromTheLastPoint()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(900, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setColor(Qt::red);
        state.setSize(tools::ToolId::Brush, 10.0);
        auto alphaAt = [&](const QPointF &docPoint) {
            for (const doc::Layer &l : controller.currentDrawing()->layers)
                if (l.id == controller.currentLayer())
                    return qAlpha(l.image.pixel(int(docPoint.x()), int(docPoint.y())));
            return -1;
        };
        const QTransform toView = canvas.view().documentToView();
        auto view = [&](const QPointF &p) { return toView.map(p).toPoint(); };
        auto tap = [&](const QPointF &p) {
            QTest::mousePress(&canvas, Qt::LeftButton, {}, view(p));
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, view(p));
        };
        const QPointF last(100, 100), target(300, 160);

        // Nothing drawn yet: Shift has no point to start from, the touch is an ordinary dot.
        QTest::keyPress(&canvas, Qt::Key_Shift);
        QTest::mouseMove(&canvas, view(target));
        tap(last);
        QTest::keyRelease(&canvas, Qt::Key_Shift);
        QVERIFY(alphaAt(last) > 0);
        QCOMPARE(alphaAt((last + target) / 2.0), 0);

        // Held: the line shows (draws nothing) until the touch places it, one undo step.
        QTest::keyPress(&canvas, Qt::Key_Shift);
        QTest::mouseMove(&canvas, view(target));
        QCOMPARE(alphaAt((last + target) / 2.0), 0);
        tap(target);
        QVERIFY(alphaAt((last + target) / 2.0) > 0);
        QVERIFY(alphaAt(QPointF(target.x() - 2, target.y() - 0.7)) > 0);
        QCOMPARE(alphaAt(QPointF(200, 100)), 0); // only the line

        // Still held: the next line starts where this one ended.
        const QPointF third(300, 300);
        tap(third);
        QVERIFY(alphaAt(QPointF(300, 230)) > 0);
        QTest::keyRelease(&canvas, Qt::Key_Shift);
        controller.undo();
        controller.undo(); // the two lines
        QCOMPARE(alphaAt((last + target) / 2.0), 0);
        QVERIFY(alphaAt(last) > 0);

        // Let go of Shift: the touch is an ordinary dot again.
        QTest::keyPress(&canvas, Qt::Key_Shift);
        QTest::keyRelease(&canvas, Qt::Key_Shift);
        tap(QPointF(400, 400));
        QCOMPARE(alphaAt(QPointF(250, 250)), 0);
        QVERIFY(alphaAt(QPointF(400, 400)) > 0);
    }


    // Through a fisheye the axis's line is a curve: the pen is put on it, and it starts where the stroke did.
    void perspectiveSnapFollowsTheCurveOfAFisheye()
    {
        perspective::Grid grid = perspective::defaultGrid(800, 600);
        grid.fisheye = 0.8;
        const QPointF start(300, 250);
        const auto dirs = canvas::PerspectiveSnap::directions(grid, start);
        QVERIFY(dirs[0] && dirs[1] && dirs[2]);
        canvas::PerspectiveSnap snap;
        snap.begin(grid, start, 6.0);
        QVERIFY(snap.update(start + *dirs[0] * 40.0));
        QCOMPARE(snap.axis(), 0);
        const QPointF origin = snap.snapped(start);
        QVERIFY(QLineF(origin, start).length() < 1e-6);
        // Whatever the pen does, the point stays in the plane of the start's ray and the axis.
        const perspective::Vec3 ray = perspective::unprojectDirection(grid, {start.x(), start.y()});
        const perspective::Vec3 along = perspective::axis(grid, {1, 0, 0});
        const perspective::Vec3 n = perspective::cross(ray, along);
        const double length = std::sqrt(perspective::dot(n, n));
        for (const QPointF pen : {QPointF(420, 330), QPointF(150, 100), QPointF(500, 200)}) {
            const QPointF on = snap.snapped(pen);
            const perspective::Vec3 d = perspective::unprojectDirection(grid, {on.x(), on.y()});
            QVERIFY(std::abs(perspective::dot(d, n)) / length < 1e-6);
        }
        QVERIFY(snap.guide(QPointF(420, 330)).size() > 2); // a curve, not two points
    }


    // A stroke made with the snap on follows an axis of the chosen perspective layer instead of the pen.
    void perspectiveSnapBendsTheStroke()
    {
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(900, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setColor(Qt::red);
        state.setSize(tools::ToolId::Brush, 12.0);
        auto stroke = [&](const QPointF &from, const QPointF &to) {
            const QTransform toView = canvas.view().documentToView();
            const QPoint a = toView.map(from).toPoint(), b = toView.map(to).toPoint();
            QTest::mousePress(&canvas, Qt::LeftButton, {}, a);
            for (int i = 1; i <= 8; ++i)
                QTest::mouseMove(&canvas, a + (b - a) * i / 8);
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, b);
        };
        stroke({100, 100}, {120, 100}); // makes the drawing, and its layer
        const doc::LayerId raster = controller.currentLayer();
        QVERIFY(controller.addLayer(true, doc::LayerKind::Perspective));
        const doc::LayerId gridLayer = controller.currentLayer();
        controller.setCurrentLayer(raster);
        QVERIFY(controller.perspectiveLayerById(gridLayer));
        const doc::Layer *drawn = nullptr;
        for (const doc::Layer &l : controller.currentDrawing()->layers)
            if (l.id == raster)
                drawn = &l;
        QVERIFY(drawn);
        auto alpha = [&](const QPointF &p) { return qAlpha(drawn->image.pixel(int(p.x()), int(p.y()))); };

        const perspective::Grid grid = controller.perspectiveLayerById(gridLayer)->grid;
        const QPointF start(900, 500);
        const auto dirs = canvas::PerspectiveSnap::directions(grid, start);
        QVERIFY(dirs[0]);
        const QPointF u = *dirs[0];
        const double a = 6 * std::numbers::pi / 180;
        const QPointF off(u.x() * std::cos(a) - u.y() * std::sin(a), u.x() * std::sin(a) + u.y() * std::cos(a));
        const QPointF end = start + off * 200;

        // Without snapping: along the pen.
        stroke(start, end);
        QVERIFY(alpha(start + off * 150) > 0);
        controller.undo();
        QCOMPARE(alpha(start + off * 150), 0);

        // With it: along the axis; where the pen went is left clear.
        state.setPerspectiveSnap(true);
        state.setPerspectiveSnapLayer(gridLayer);
        stroke(start, end);
        QVERIFY(alpha(start + u * 150) > 0);
        QCOMPARE(alpha(start + off * 150), 0); // 16 px off the axis
        QVERIFY(alpha(start + u * 5) > 0);     // and from the start
    }


    // Lines of the grid partly behind the eye are cut at the near limit; the cut point used to round to just
    // behind it and the whole line was lost (seen with a 120° lens).
    void perspectiveGridKeepsLinesCutByTheNearLimit()
    {
        for (double tilt : {45.0, 60.0, 75.0})
            for (double turn = 0; turn < 360; turn += 15) {
                perspective::Grid grid = perspective::defaultGrid(1920, 1080);
                grid.fov = 120.0;
                grid.orientation = perspective::fromAngles(turn, tilt, 0.0);
                const auto segments = perspective::gridSegments(grid);
                // A line is kept when any part of it is in front of the eye: count them the slow way.
                int expected = 0;
                const int n = grid.cells;
                const double f = perspective::focalLength(grid), extent = n * grid.cell;
                auto in_front = [&](double x0, double y0, double x1, double y1) {
                    for (int s = 0; s <= 2000; ++s) {
                        const double t = s / 2000.0;
                        if (perspective::project(grid, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t))
                            return true;
                    }
                    return false;
                };
                for (int i = -n; i <= n; ++i) {
                    expected += in_front(i * grid.cell, -extent, i * grid.cell, extent);
                    expected += in_front(-extent, i * grid.cell, extent, i * grid.cell);
                }
                (void)f;
                QCOMPARE(int(segments.size()), expected);
            }
    }


    // The next axis, in order, and the stroke in progress drawn again on it: the A key. The guide (an outline
    // and a letter) is in the color of the axis the stroke is on.
    void perspectiveSnapAxisCanBeCycledMidStroke()
    {
        const perspective::Grid grid = perspective::defaultGrid(1920, 1080);
        canvas::PerspectiveSnap snap;
        snap.begin(grid, QPointF(900, 500), 10.0);
        QCOMPARE(snap.cycle(), 0); // undecided: the first
        QCOMPARE(snap.axis(), 0);
        QCOMPARE(snap.cycle(), 1);
        QCOMPARE(snap.cycle(), 2);
        QCOMPARE(snap.cycle(), 0);
        QVERIFY(canvas::PerspectiveSnap::axisColor(0) != canvas::PerspectiveSnap::axisColor(1));
        QCOMPARE(canvas::PerspectiveSnap::axisLetter(2), QChar('Z'));

        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(900, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setColor(Qt::black);
        state.setSize(tools::ToolId::Brush, 12.0);
        auto toView = [&](const QPointF &p) { return canvas.view().documentToView().map(p).toPoint(); };
        auto drag = [&](const QPointF &from, const QPointF &to, int steps) {
            const QPoint a = toView(from), b = toView(to);
            for (int i = 1; i <= steps; ++i)
                QTest::mouseMove(&canvas, a + (b - a) * i / steps);
        };
        QTest::mousePress(&canvas, Qt::LeftButton, {}, toView({100, 100}));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, toView({120, 100}));
        const doc::LayerId raster = controller.currentLayer();
        QVERIFY(controller.addLayer(true, doc::LayerKind::Perspective));
        const doc::LayerId gridLayer = controller.currentLayer();
        controller.setCurrentLayer(raster);
        const perspective::Grid g = controller.perspectiveLayerById(gridLayer)->grid;
        state.setPerspectiveSnap(true);
        state.setPerspectiveSnapLayer(gridLayer);
        const doc::Layer *drawn = nullptr;
        for (const doc::Layer &l : controller.currentDrawing()->layers)
            if (l.id == raster)
                drawn = &l;
        QVERIFY(drawn);
        auto alpha = [&](const QPointF &p) { return qAlpha(drawn->image.pixel(int(p.x()), int(p.y()))); };
        // Pixels of the guide in the color of an axis (the grabbed canvas, the sign of the color is enough).
        auto guidePixels = [&](int axis) {
            const QImage shot = canvas.grab().toImage();
            const QColor c = canvas::PerspectiveSnap::axisColor(axis);
            int n = 0;
            for (int y = 0; y < shot.height(); ++y)
                for (int x = 0; x < shot.width(); ++x) {
                    const QColor p = shot.pixelColor(x, y);
                    n += std::abs(p.red() - c.red()) + std::abs(p.green() - c.green()) + std::abs(p.blue() - c.blue()) < 40;
                }
            return n;
        };

        const QPointF start(900, 500);
        const auto dirs = canvas::PerspectiveSnap::directions(g, start);
        QVERIFY(dirs[0] && dirs[1]);
        const QPointF u0 = *dirs[0], u1 = *dirs[1];
        QVERIFY(std::abs(u0.x() * u1.y() - u0.y() * u1.x()) > 0.3); // the axes are well apart here
        const double a = 4 * std::numbers::pi / 180;
        const QPointF off(u0.x() * std::cos(a) - u0.y() * std::sin(a), u0.x() * std::sin(a) + u0.y() * std::cos(a));

        QTest::mousePress(&canvas, Qt::LeftButton, {}, toView(start));
        drag(start, start + off * 120, 8);
        QVERIFY(alpha(start + u0 * 60) > 0); // on the first axis
        QVERIFY(guidePixels(0) > 20);        // in its color
        QCOMPARE(guidePixels(1), 0);

        QTest::keyClick(&canvas, Qt::Key_A); // the next axis
        QCOMPARE(alpha(start + u0 * 60), 0);  // what was drawn on the first is gone
        QVERIFY(guidePixels(1) > 20);
        QCOMPARE(guidePixels(0), 0);
        drag(start + off * 120, start + off * 200, 4);
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, toView(start + off * 200));
        // The stroke ends along the second axis, from the start (either way along it).
        bool inked = false;
        for (double t = -200; t <= 200; t += 5)
            inked = inked || alpha(start + u1 * t) > 0;
        QVERIFY(inked);
        QCOMPARE(alpha(start + u0 * 60), 0);
        QCOMPARE(guidePixels(1), 0); // the guide is gone with the stroke
    }


    // A perspective layer is found by its id, in any frame.
    void perspectiveLayersAreFoundById()
    {
        document::DocumentController controller;
        QImage image(10, 10, QImage::Format_ARGB32);
        image.fill(Qt::red);
        controller.importImage(image, QStringLiteral("x"));
        const doc::LayerId raster = controller.currentLayer();
        QVERIFY(!controller.perspectiveLayerById(doc::kNoId));
        QVERIFY(!controller.perspectiveLayerById(raster)); // a layer of pixels is not one
        QVERIFY(controller.addLayer(true, doc::LayerKind::Perspective));
        const doc::LayerId grid = controller.currentLayer();
        const auto found = controller.perspectiveLayerById(grid);
        QVERIFY(found);
        QCOMPARE(found->ref.layer, grid);
        controller.setCurrentFrame(5); // wherever the timeline is
        QVERIFY(controller.perspectiveLayerById(grid));
        QVERIFY(!controller.perspectiveLayerById(99999));
    }


    // A polygon in progress has a bar with OK and Cancel under its points; OK waits for enough points.
    void shapeBarFinishesOrDrops()
    {
        ui::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *controller = window.findChild<document::DocumentController *>();
        auto *state = window.findChild<tools::ToolState *>();
        auto *canvas = window.findChild<canvas::CanvasView *>();
        auto *bar = window.findChild<ui::ShapeBar *>();
        QVERIFY(bar);
        controller->clearSelection();
        state->setActiveTool(tools::ToolId::Shape);
        tools::ShapeSettings shape;
        shape.kind = tools::ShapeSettings::Kind::Polygon;
        shape.style = tools::ShapeSettings::Style::Filled;
        state->setShapeSettings(shape);
        QVERIFY(!bar->isVisible());

        auto at = [&](QPointF doc) { return canvas->view().documentToView().map(doc).toPoint(); };
        auto click = [&](QPointF doc) {
            QTest::mouseClick(canvas, Qt::LeftButton, {}, at(doc));
            QCoreApplication::processEvents();
        };
        auto *ok = bar->findChild<QToolButton *>(QStringLiteral("ok"));
        auto *cancel = bar->findChild<QToolButton *>(QStringLiteral("cancel"));
        QVERIFY(ok && cancel);
        click({900, 500});
        QVERIFY(bar->isVisible());
        QVERIFY(!ok->isEnabled()); // one point
        click({1000, 500});
        click({1000, 600});
        QVERIFY(ok->isEnabled());
        const QRect points = canvas->view().documentToView().mapRect(canvas->shapeBounds()).toAlignedRect();
        QVERIFY(bar->geometry().top() >= points.bottom() || bar->geometry().bottom() <= points.top());

        QTest::mouseClick(cancel, Qt::LeftButton);
        QVERIFY(!bar->isVisible());
        QVERIFY(!controller->canUndo());

        click({900, 500});
        click({1000, 500});
        click({1000, 600});
        QTest::mouseClick(ok, Qt::LeftButton);
        QVERIFY(!bar->isVisible());
        QCOMPARE(controller->undoText(), QStringLiteral("Undo shape"));
        const doc::Cel &cel = *controller->document().cel(controller->currentCel());
        QCOMPARE(qAlpha(cel.drawingAt(0)->layers.front().image.pixel(980, 510)), 255);
    }


    // With a drawing tool and the outline on, the canvas shows no system pointer (the brush's outline is the
    // pointer); with the outline off, or another tool, it does.
    void paintToolsHideTheSystemPointer()
    {
        tools::Preferences &prefs = tools::Preferences::instance();
        prefs.resetAll();
        tools::ToolState state;
        document::DocumentController controller;
        canvas::CanvasView canvas(&state, &controller);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setActiveTool(tools::ToolId::Brush);
        QCOMPARE(canvas.cursor().shape(), Qt::BitmapCursor);
        QVERIFY(canvas.cursor().pixmap().hasAlphaChannel());
        QCOMPARE(qAlpha(canvas.cursor().pixmap().toImage().pixel(4, 4)), 0); // transparent
        state.setActiveTool(tools::ToolId::Eraser);
        QCOMPARE(canvas.cursor().shape(), Qt::BitmapCursor);
        state.setActiveTool(tools::ToolId::Fill);
        QVERIFY(canvas.cursor().shape() != Qt::BitmapCursor || !canvas.cursor().pixmap().isNull());
        // The zoom tool has a magnifying glass of its own (not the arrows of a horizontal resize).
        state.setActiveTool(tools::ToolId::Zoom);
        QCOMPARE(canvas.cursor().shape(), Qt::BitmapCursor);
        QVERIFY(!canvas.cursor().pixmap().isNull());
        QCOMPARE(canvas.cursor().hotSpot(), QPoint(13, 13));
        // Something else changed the cursor of the window (a dock separator, a panel): the pen or mouse seen on the
        // canvas puts the canvas' own back, without waiting for the next enter.
        QWindow *handle = canvas.window()->windowHandle();
        QVERIFY(handle);
        state.setActiveTool(tools::ToolId::Brush);
        handle->setCursor(Qt::SplitHCursor);
        QTest::mouseMove(&canvas, QPoint(50, 50));
        QCOMPARE(handle->cursor().shape(), Qt::BitmapCursor);
        handle->setCursor(Qt::ArrowCursor);
        QTest::mouseMove(&canvas, QPoint(60, 60));
        QCOMPARE(handle->cursor().shape(), Qt::BitmapCursor);
        prefs.setBrushOutline(false);
        state.setActiveTool(tools::ToolId::Brush);
        QCOMPARE(canvas.cursor().shape(), Qt::CrossCursor); // the pointer is back
        prefs.setBrushOutline(true);
        QCOMPARE(canvas.cursor().shape(), Qt::BitmapCursor);
        prefs.resetAll();
    }

};

QTEST_MAIN(TestUiDrawing)
#include "tst_ui_drawing.moc"
