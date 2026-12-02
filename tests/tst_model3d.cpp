// 3D layers: made from a glTF file, drawn, saved, and posed on the canvas.
#include "canvas/CanvasView.h"
#include "canvas/FrameRenderer.h"
#include "canvas/ModelRenderer.h"
#include "core/document/commands/CelCommands.h"
#include "core/document/commands/LayerCommands.h"
#include "core/rig3d/Ik.h"
#include "io/BlenderModel.h"
#include "ui/panels/LayersPanel.h"
#include <QToolButton>
#include "ui/panels/timeline/TimelineView.h"
#include "document/DocumentController.h"
#include "io/ProjectFile.h"
#include "rig3d_fixture.h"
#include "tools/ToolState.h"

#include <QFile>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>

using namespace mothion;

namespace {

QString writeArm(const QTemporaryDir &dir, bool targets = false)
{
    const QString path = dir.filePath(QStringLiteral("arm.gltf"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return {};
    const std::vector<std::uint8_t> bytes = rig3d_fixture::armGltf(targets);
    file.write(reinterpret_cast<const char *>(bytes.data()), qint64(bytes.size()));
    return path;
}

// The paper of the tests: a dark grey (the model's default material is white).
const QColor kPaper(40, 40, 40);

bool isPaper(QRgb pixel)
{
    return (pixel & 0xffffff) == (kPaper.rgb() & 0xffffff);
}

// A 3D layer of the file(s) in the current cel; the id of its cel, kNoId if it could not be made.
doc::CelId addModel(document::DocumentController &controller, const QStringList &paths, QString *error = nullptr)
{
    return controller.addModelLayer(paths, error) ? controller.currentModelCel() : doc::kNoId;
}

// How many pixels of the image are not the paper.
int inked(const QImage &image)
{
    int n = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (!isPaper(image.pixel(x, y)))
                ++n;
    return n;
}

} // namespace

class TestModel3d : public QObject
{
    Q_OBJECT

private slots:
    void madeFromAFile()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        const int cels = controller.document().celCount();
        const doc::CelId host = controller.currentCel();
        QString error;
        QVERIFY(addModel(controller, {writeArm(dir)}) != doc::kNoId);
        controller.undo();
        controller.addLayer(true); // a frame with a layer to be above
        if (!controller.document().cel(host)->drawingAt(0))
            controller.insertFrame(host, 0, false);
        QVERIFY(controller.document().cel(host)->drawingAt(0));
        const std::size_t layers = controller.document().cel(host)->drawingAt(0)->layers.size();
        const doc::CelId id = addModel(controller, {writeArm(dir)}, &error);
        QVERIFY(id != doc::kNoId);
        // In the cel there was, not a cel of its own.
        QCOMPARE(controller.document().celCount(), cels);
        QCOMPARE(controller.currentCel(), host);
        const doc::Drawing *drawing = controller.document().cel(host)->drawingAt(0);
        QCOMPARE(drawing->layers.size(), layers + 1);
        const doc::Layer *layer = drawing->layer(controller.currentLayer());
        QVERIFY(layer && layer->kind == doc::LayerKind::Model && layer->time);
        QCOMPARE(layer->properties.name, std::string("arm"));
        const doc::Cel *cel = controller.document().cel(id);
        QVERIFY(cel && cel->properties().model3d);
        QCOMPARE(controller.document().indexOf(id), -1);
        QCOMPARE(cel->model().model()->nodes.size(), std::size_t(5));
        QCOMPARE(cel->model().joints.size(), std::size_t(5));
        QCOMPARE(cel->deformer().rest.size(),
                 std::size_t(rig3d::kCameraNumbers + 5 * rig3d::kNodeNumbers + rig3d::kPlacementNumbers));
        QVERIFY(doc::hasChannel(cel->properties(), doc::Channel::Deform));
        QVERIFY(!doc::hasChannel(cel->properties(), doc::Channel::Position));
        // Nothing is painted on it.
        QString reason;
        QVERIFY(!controller.beginPaint(false, &reason));
        QVERIFY(!reason.isEmpty());
        controller.undo();
        QVERIFY(!controller.document().cel(id));
        QCOMPARE(controller.document().cel(host)->drawingAt(0)->layers.size(), layers);
        controller.redo();
        QVERIFY(controller.document().cel(id));
        controller.undo();
        // A file that is no model: refused, and why.
        const QString junk = dir.filePath(QStringLiteral("junk.glb"));
        QFile file(junk);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not a model");
        file.close();
        error.clear();
        QCOMPARE(addModel(controller, {junk}, &error), doc::kNoId);
        QVERIFY(!error.isEmpty());
        QCOMPARE(controller.document().cel(host)->drawingAt(0)->layers.size(), layers);
    }

    void drawnOnTheFrame()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        controller.newDocument(320, 240, 24, 10, kPaper);
        canvas::FrameRenderer empty;
        empty.renderAll(controller.document(), 0);
        const int before = inked(empty.image());
        QVERIFY(addModel(controller, {writeArm(dir)}) != doc::kNoId);
        canvas::FrameRenderer renderer;
        renderer.renderAll(controller.document(), 0);
        const int after = inked(renderer.image());
        QVERIFY2(after > before + 200, qPrintable(QString("%1 → %2").arg(before).arg(after)));
        // The arm stands in the middle, upright (the camera frames it from the front).
        QVERIFY(!isPaper(renderer.image().pixel(160, 120)));
        QVERIFY(isPaper(renderer.image().pixel(20, 120)));
        // Hidden: not drawn.
        doc::CelProperties p = controller.document().cel(controller.currentCel())->properties();
        p.visible = false;
        controller.execute(doc::makeSetCelProperties(controller.document(), controller.currentCel(), p));
        renderer.renderAll(controller.document(), 0);
        QCOMPARE(inked(renderer.image()), before);
    }

    void openGlAndCpuAgree()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        controller.newDocument(200, 200, 24, 10, Qt::white);
        const doc::Cel *cel = controller.document().cel(addModel(controller, {writeArm(dir)}));
        QVERIFY(cel);
        const QImage first = canvas::renderModel(cel->model(), cel->deformer().rest, QSize(200, 200));
        const bool gl = canvas::modelRendererUsedOpenGL();
        qputenv("MOTHION_SOFTWARE_3D", "1");
        const QImage cpu = canvas::renderModel(cel->model(), cel->deformer().rest, QSize(200, 200));
        qunsetenv("MOTHION_SOFTWARE_3D");
        QVERIFY(!canvas::modelRendererUsedOpenGL());
        if (!gl)
            QSKIP("No OpenGL here: only the CPU's picture was made");
        // The same coverage, but for the edges.
        int differ = 0, covered = 0;
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 200; ++x) {
                const bool a = qAlpha(first.pixel(x, y)) > 128, b = qAlpha(cpu.pixel(x, y)) > 128;
                covered += a;
                differ += a != b;
            }
        QVERIFY(covered > 100);
        QVERIFY2(differ < covered / 10, qPrintable(QString("%1 of %2").arg(differ).arg(covered)));
    }

    void savedAndOpened()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        controller.setSceneLength(20);
        const doc::CelId id = addModel(controller, {writeArm(dir, true)});
        rig3d::JointSettings s;
        s.anchor = true;
        s.stiffness = 0.25;
        s.limitTwist = true;
        s.twistMin = -12;
        s.twistMax = 30;
        s.limitBend[1] = true;
        s.bendMin[1] = -5;
        s.bendMax[1] = 60;
        s.rectangle = true;
        s.softZone = 7;
        QVERIFY(controller.setModelJoint(id, 1, s));
        const doc::Cel *cel = controller.document().cel(id);
        rig3d::Pose pose = rig3d::Pose::fromNumbers(*cel->model().model(), cel->deformer().rest);
        pose.rotations[2] = rig3d::Quat::axisAngle({0, 0, 1}, 0.5);
        pose.morphs[0] = 0.75;
        QVERIFY(controller.setDeformKey(id, 4, pose.toNumbers()));

        const QString path = dir.filePath(QStringLiteral("model.moth"));
        QString error;
        QVERIFY2(io::saveProject(controller.document(), path, &error), qPrintable(error));
        std::unique_ptr<doc::Document> loaded = io::loadProject(path, &error);
        QVERIFY2(loaded, qPrintable(error));
        const doc::Cel *back = loaded->cel(id);
        QVERIFY(back && back->properties().model3d);
        QCOMPARE(back->model().sources()[0]->bytes, cel->model().sources()[0]->bytes);
        QCOMPARE(back->model().sources()[0]->fileName, std::string("arm.gltf"));
        QVERIFY(back->model().joints[1] == s);
        QVERIFY(back->model().joints[2] == rig3d::JointSettings{});
        QCOMPARE(back->deformer().rest, cel->deformer().rest);
        QCOMPARE(loaded->deformPoseAt(*back, 4), controller.document().deformPoseAt(*cel, 4));
        const doc::Cel *host = loaded->cel(controller.currentCel());
        QVERIFY(host && host->timeLayers().size() == 1 && host->timeLayers()[0].model->id() == id);
    }

    // Formats up to 25 had 3D model cels: read as a cel with a 3D layer, which has the keys of the pose.
    void modelCelsOfOlderFilesBecomeLayers()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        controller.setSceneLength(12);
        const doc::CelId id = controller.currentCel();
        const QString path = dir.filePath(QStringLiteral("old.moth"));
        QString error;
        QVERIFY2(io::saveProject(controller.document(), path, &error), qPrintable(error));
        const std::vector<std::uint8_t> bytes = rig3d_fixture::armGltf(false);
        // A key of the pose as a file before format 25 had it: with no placement.
        const rig3d::Model model = *doc::makeModelSource("arm.gltf", bytes)->model;
        rig3d::Pose pose = rig3d::Pose::rest(model);
        pose.rotations[2] = rig3d::Quat::axisAngle({0, 0, 1}, 0.5);
        std::vector<double> numbers = pose.toNumbers();
        numbers.resize(numbers.size() - rig3d::kPlacementNumbers);
        QStringList list;
        for (double v : numbers)
            list << QString::number(v, 'g', 17);
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("downgrade"));
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("delete from exposures")));
            QVERIFY(q.exec(QStringLiteral("create table model_cels (cel integer primary key, file_name text, model blob, joints text)")));
            q.prepare(QStringLiteral("insert into model_cels values (?, 'arm.gltf', ?, '[]')"));
            q.addBindValue(qlonglong(id));
            q.addBindValue(QByteArray(reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size())));
            QVERIFY(q.exec());
            QVERIFY(q.exec(QStringLiteral("pragma user_version = 22")));
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("downgrade"));
        std::unique_ptr<doc::Document> loaded = io::loadProject(path, &error);
        QVERIFY2(loaded, qPrintable(error));
        const doc::Cel *host = loaded->cel(id);
        QVERIFY(host && !host->properties().model3d);
        QCOMPARE(host->timeLayers().size(), std::size_t(1));
        const doc::Cel *layer = host->timeLayers()[0].model.get();
        QVERIFY(layer && !layer->model().isEmpty());
        // In every frame of the scene.
        QVERIFY(host->drawingAt(0) && host->drawingAt(11));
        QVERIFY(host->drawingAt(0)->layer(host->timeLayers()[0].id)->kind == doc::LayerKind::Model);
        QVERIFY(loaded->nextCelId() > layer->id());
    }

    void copiedAndPasted()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        const doc::CelId id = addModel(controller, {writeArm(dir)});
        rig3d::JointSettings s;
        s.anchor = true;
        QVERIFY(controller.setModelJoint(id, 1, s));
        const doc::CelId host = controller.currentCel();
        controller.copyCel(host);
        QVERIFY(controller.setModelJoint(id, 2, s)); // after the copy: not the copy's
        const doc::CelId pasted = controller.pasteCel();
        QVERIFY(pasted != doc::kNoId && pasted != host);
        const doc::Cel *copy = controller.document().cel(pasted);
        QCOMPARE(copy->timeLayers().size(), std::size_t(1));
        const doc::Cel *model = copy->timeLayers()[0].model.get();
        QVERIFY(model && model->id() != id);
        QVERIFY(model->model().joints[1].anchor && !model->model().joints[2].anchor);
        QCOMPARE(model->deformer().rest, controller.document().cel(id)->deformer().rest);
        QCOMPARE(model->model().sources(), controller.document().cel(id)->model().sources()); // the files shared
    }

    void jointSettingsAreAnUndoStep()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        const doc::CelId id = addModel(controller, {writeArm(dir)});
        rig3d::JointSettings s;
        s.follow = true;
        QVERIFY(controller.setModelJoint(id, 2, s));
        QVERIFY(!controller.setModelJoint(id, 2, s)); // nothing changes
        QVERIFY(controller.document().cel(id)->model().joints[2].follow);
        controller.undo();
        QVERIFY(!controller.document().cel(id)->model().joints[2].follow);
        QVERIFY(!controller.setModelJoint(id, 99, s));
    }

    void posedOnTheCanvas()
    {
        QTemporaryDir dir;
        tools::ToolState state;
        document::DocumentController controller;
        controller.newDocument(800, 600, 24, 20, Qt::white);
        const doc::CelId id = addModel(controller, {writeArm(dir)});
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(900, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setActiveTool(tools::ToolId::Brush); // whatever the tool
        canvas::ModelGizmo &gizmo = canvas.modelGizmo();
        QVERIFY(gizmo.editable());
        const QTransform toView = canvas.view().documentToView();
        auto at = [&](const QPointF &docPoint) { return toView.map(docPoint).toPoint(); };
        auto drag = [&](QPointF from, QPointF to, Qt::KeyboardModifiers modifiers = {}) {
            QTest::mousePress(&canvas, Qt::LeftButton, modifiers, at(from));
            for (int k = 1; k <= 6; ++k)
                QTest::mouseMove(&canvas, at(from + (to - from) * k / 6.0));
            QTest::mouseRelease(&canvas, Qt::LeftButton, modifiers, at(to));
        };
        auto tipNow = [&] { return *gizmo.jointPoint(3); };
        const rig3d::Model &model = *controller.document().cel(id)->model().model();

        // Each part of the surface is its bone's.
        for (int bone : {0, 1, 2})
            QCOMPARE(gizmo.boneAt(gizmo.bonePoint(bone).value()), bone);
        QCOMPARE(gizmo.boneAt(QPointF(60, 60)), -1);

        // A drag on the forearm near its end: IK, a key on the frame, what was taken where the pointer went.
        controller.setCurrentFrame(3);
        const QPointF tip = tipNow() + (*gizmo.jointPoint(2) - tipNow()) * 0.1;
        const QPointF end = tipNow();
        const QPointF root = *gizmo.jointPoint(0);
        const QPointF target = root + (tip - root) * 0.6 + QPointF((tip - root).y() * -0.4, 0);
        drag(tip, target);
        const doc::Cel *cel = controller.document().cel(id);
        QVERIFY(cel->motion().keyAt(doc::Channel::Deform, 3));
        QCOMPARE(gizmo.boneAt(target), 2);
        QVERIFY(QLineF(tipNow(), target).length() < QLineF(tip, end).length() + 12);
        controller.undo();
        QVERIFY(!controller.document().cel(id)->motion().hasKeys(doc::Channel::Deform));
        QVERIFY(QLineF(tipNow(), end).length() < 0.5);

        // Shift+drag on the forearm: it alone turns, pointing what was taken at the pointer.
        const QPointF lower = *gizmo.jointPoint(2);
        const QPointF aside = lower + QPointF(QLineF(lower, tip).length(), 0);
        QCOMPARE(gizmo.boneAt(tip), 2);
        drag(tip, aside, Qt::ShiftModifier);
        rig3d::Pose pose = rig3d::Pose::fromNumbers(model, controller.document().deformPoseAt(*controller.document().cel(id), 3));
        QVERIFY(std::abs(rig3d::dot(pose.rotations[1], model.nodes[1].rotation)) > 1 - 1e-12); // the upper arm stays
        QVERIFY(std::abs(rig3d::dot(pose.rotations[2], model.nodes[2].rotation)) < 0.99);      // the forearm turned
        const QPointF now = tipNow();
        QVERIFY(std::abs(now.y() - lower.y()) < 20 && now.x() > lower.x());
        QCOMPARE(gizmo.boneAt(aside), 2);

        // Ctrl+drag on a bone: it twists round itself (its joint stays where it is).
        const QPointF upper = *gizmo.jointPoint(1);
        const rig3d::Quat before = pose.rotations[1];
        const QPointF onUpper = gizmo.bonePoint(1).value();
        drag(onUpper, onUpper + QPointF(40, 30), Qt::ControlModifier);
        pose = rig3d::Pose::fromNumbers(model, controller.document().deformPoseAt(*controller.document().cel(id), 3));
        QVERIFY(std::abs(rig3d::dot(pose.rotations[1], before)) < 1 - 1e-6);
        QVERIFY(QLineF(*gizmo.jointPoint(1), upper).length() < 0.5);

        // A drag on nothing: the camera turns round the model.
        const double yaw = pose.camera.yaw;
        drag(QPointF(60, 60), QPointF(160, 60));
        pose = rig3d::Pose::fromNumbers(model, controller.document().deformPoseAt(*controller.document().cel(id), 3));
        QVERIFY(std::abs(pose.camera.yaw - yaw) > 10);
        // ... but not with the tools that move cels: their own drag.
        state.setActiveTool(tools::ToolId::Transform);
        QVERIFY(!gizmo.press(QPointF(60, 60), canvas.view()));
    }

    void severalModelsInOneCel()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        controller.newDocument(320, 240, 24, 10, kPaper);
        const QString arm = writeArm(dir);
        const doc::CelId id = addModel(controller, {arm});
        auto cel = [&] { return controller.document().cel(id); };
        canvas::FrameRenderer renderer;
        rig3d::Pose pose = rig3d::Pose::fromNumbers(*cel()->model().model(), cel()->deformer().rest);
        pose.rotations[2] = rig3d::Quat::axisAngle({0, 0, 1}, 0.5);
        pose.camera.distance *= 2; // room for a second one
        QVERIFY(controller.setDeformKey(id, 2, pose.toNumbers()));
        renderer.renderAll(controller.document(), 2);
        const int one = inked(renderer.image());
        rig3d::JointSettings s;
        s.anchor = true;
        QVERIFY(controller.setModelJoint(id, 1, s));

        QString error;
        QVERIFY2(controller.addModels(id, {writeArm(dir, true)}, &error), qPrintable(error));
        const rig3d::Model &two = *cel()->model().model();
        QCOMPARE(two.partCount(), 2);
        QCOMPARE(two.nodes.size(), std::size_t(10));
        QCOMPARE(two.joints().size(), std::size_t(8));
        QCOMPARE(two.morphs.size(), std::size_t(1));
        QVERIFY(cel()->model().joints[1].anchor && !cel()->model().joints[6].anchor);
        // The key keeps what it posed and the camera; the new model stands beside the first.
        rig3d::Pose now = rig3d::Pose::fromNumbers(two, controller.document().deformPoseAt(*cel(), 2));
        QVERIFY(std::abs(rig3d::dot(now.rotations[2], pose.rotations[2])) > 1 - 1e-12);
        QCOMPARE(now.camera.distance, pose.camera.distance);
        QVERIFY(now.placements[1].translation.x > 0.2);
        renderer.renderAll(controller.document(), 2);
        QVERIFY2(inked(renderer.image()) > one * 3 / 2, qPrintable(QString("%1 → %2").arg(one).arg(inked(renderer.image()))));

        // Saved and opened: both models, where they stand.
        now.placements[1].scale = 0.5;
        now.morphs[0] = 0.25;
        QVERIFY(controller.setDeformKey(id, 2, now.toNumbers()));
        const QString path = dir.filePath(QStringLiteral("two.moth"));
        QVERIFY2(io::saveProject(controller.document(), path, &error), qPrintable(error));
        std::unique_ptr<doc::Document> loaded = io::loadProject(path, &error);
        QVERIFY2(loaded, qPrintable(error));
        const doc::Cel *back = loaded->cel(id);
        QCOMPARE(back->model().sources().size(), std::size_t(2));
        QVERIFY(back->model().joints[1].anchor);
        QCOMPARE(back->deformer().rest, cel()->deformer().rest);
        QCOMPARE(loaded->deformPoseAt(*back, 2), controller.document().deformPoseAt(*cel(), 2));

        // The first taken out: the second keeps its pose and place.
        QVERIFY(controller.removeModel(id, 0));
        QCOMPARE(cel()->model().sources().size(), std::size_t(1));
        const rig3d::Pose left = rig3d::Pose::fromNumbers(*cel()->model().model(), controller.document().deformPoseAt(*cel(), 2));
        QCOMPARE(left.placements[0].scale, 0.5);
        QCOMPARE(left.placements[0].translation.x, now.placements[1].translation.x);
        QCOMPARE(left.morphs[0], 0.25);
        QVERIFY(!controller.removeModel(id, 0)); // the last one stays
        controller.undo();
        QCOMPARE(cel()->model().sources().size(), std::size_t(2));
        QCOMPARE(controller.document().deformPoseAt(*cel(), 2), now.toNumbers());

        // A file that is no model changes nothing.
        QVERIFY(!controller.addModels(id, {dir.filePath(QStringLiteral("missing.glb"))}, &error));
        QCOMPARE(cel()->model().sources().size(), std::size_t(2));
        // Several files at once into a new layer.
        const doc::CelId pair = addModel(controller, {arm, arm});
        QVERIFY(pair != doc::kNoId && pair != id);
        QCOMPARE(controller.document().cel(pair)->model().model()->partCount(), 2);
    }

    void gizmoHandles()
    {
        QTemporaryDir dir;
        tools::ToolState state;
        document::DocumentController controller;
        controller.newDocument(800, 600, 24, 20, Qt::white);
        const doc::CelId id = addModel(controller, {writeArm(dir)});
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(900, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setActiveTool(tools::ToolId::Brush);
        canvas::ModelGizmo &gizmo = canvas.modelGizmo();
        using Handle = canvas::ModelGizmo::Handle;
        const QTransform toView = canvas.view().documentToView();
        auto at = [&](const QPointF &docPoint) { return toView.map(docPoint).toPoint(); };
        auto drag = [&](QPoint from, QPoint to) {
            QTest::mousePress(&canvas, Qt::LeftButton, {}, from);
            for (int k = 1; k <= 12; ++k)
                QTest::mouseMove(&canvas, from + (to - from) * k / 12);
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, to);
        };
        auto cel = [&] { return controller.document().cel(id); };
        auto posed = [&] {
            return rig3d::Pose::fromNumbers(*cel()->model().model(), controller.document().deformPoseAt(*cel(), 0));
        };
        auto handle = [&](Handle h, int axis) { return at(gizmo.handlePoint(h, axis, canvas.view()).value()); };
        QVERIFY(!gizmo.handlePoint(Handle::Arrow, 0, canvas.view())); // nothing chosen

        // The diamond chooses the model; dragged, the model moves.
        const QPoint diamond = at(*gizmo.partPoint(0, canvas.view()));
        drag(diamond, diamond + QPoint(60, 0));
        QCOMPARE(gizmo.chosenPart(), 0);
        QVERIFY(posed().placements[0].translation.x > 0.05);
        controller.undo();
        QCOMPARE(posed().placements[0].translation.x, 0.0);

        // Its arrows (x and y face the camera) move it along one axis only.
        const QPoint x = handle(Handle::Arrow, 0);
        drag(x, x + QPoint(50, 20));
        QVERIFY(posed().placements[0].translation.x > 0.05);
        QVERIFY(std::abs(posed().placements[0].translation.y) < 1e-9);
        controller.undo();

        // The ring across the view turns it round z, counterclockwise with the pointer.
        const QPoint ring = handle(Handle::Ring, 2);
        const QPointF tipY = toView.map(gizmo.handlePoint(Handle::Arrow, 1, canvas.view()).value());
        const QPointF center = tipY + QPointF(0, 80);
        const QPointF arm = QPointF(ring) - center;
        const double quarter = rig3d::kPi / 4;
        const QPointF turned(arm.x() * std::cos(quarter) + arm.y() * std::sin(quarter),
                             -arm.x() * std::sin(quarter) + arm.y() * std::cos(quarter));
        drag(ring, (center + turned).toPoint());
        const rig3d::Quat q = posed().placements[0].rotation;
        QVERIFY2(std::abs(2 * std::atan2(q.z, q.w) - quarter) < 0.1, qPrintable(QString::number(2 * std::atan2(q.z, q.w))));
        controller.undo();

        // The square scales it.
        const QPoint square = handle(Handle::Scale, 0);
        drag(square, (center + (QPointF(square) - center) * 1.5).toPoint());
        QVERIFY(std::abs(posed().placements[0].scale - 1.5) < 0.1);
        controller.undo();

        // The tag says which axes, and changes them.
        QVERIFY(!gizmo.worldAxes());
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, handle(Handle::Space, 0));
        QVERIFY(gizmo.worldAxes());

        // A joint: its arrow moves it by IK along the world's x.
        auto on = [&](int bone) { return at(gizmo.bonePoint(bone).value()); };
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, on(2));
        QCOMPARE(gizmo.chosenJoint(), 2);
        QCOMPARE(gizmo.chosenPart(), -1);
        QVERIFY(!gizmo.handlePoint(Handle::Scale, 0, canvas.view()));
        const QPointF before = *gizmo.jointPoint(2);
        const QPoint down = handle(Handle::Arrow, 1);
        drag(down, down + QPoint(0, 60));
        const QPointF after = *gizmo.jointPoint(2);
        QVERIFY(after.y() > before.y() + 20);
        QVERIFY(std::abs(posed().placements[0].translation.y) < 1e-9); // the bones moved, not the model
        controller.undo();

        // Out of sight while a joint is dragged by itself, there while one of its handles is.
        const QPoint joint = on(2);
        QTest::mousePress(&canvas, Qt::LeftButton, {}, joint);
        QVERIFY(gizmo.gizmoShown()); // not yet moved
        QTest::mouseMove(&canvas, joint + QPoint(40, 30));
        QVERIFY(!gizmo.gizmoShown());
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, joint + QPoint(40, 30));
        QVERIFY(gizmo.gizmoShown());
        const QPoint grip = handle(Handle::Arrow, 0);
        QTest::mousePress(&canvas, Qt::LeftButton, {}, grip);
        QTest::mouseMove(&canvas, grip + QPoint(30, 0));
        QVERIFY(gizmo.gizmoShown());
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, grip + QPoint(30, 0));
        controller.undo();
        controller.undo();

        // A ring of a joint turns that bone alone.
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, on(1));
        QCOMPARE(gizmo.chosenJoint(), 1);
        const rig3d::Pose rest = posed();
        const QPoint bend = handle(Handle::Ring, 2);
        drag(bend, bend + QPoint(30, 30));
        QVERIFY(std::abs(rig3d::dot(posed().rotations[1], rest.rotations[1])) < 1 - 1e-4);
        QCOMPARE(posed().rotations[2], rest.rotations[2]);

        // A click on nothing lets go, even one that shakes a little (a pen's), and leaves no key.
        const bool keys = cel()->motion().hasKeys(doc::Channel::Deform);
        const doc::CelMotion motion = cel()->motion();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, QPoint(20, 20));
        QTest::mouseMove(&canvas, QPoint(22, 21));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, QPoint(22, 21));
        QCOMPARE(gizmo.chosenJoint(), -1);
        QVERIFY(!gizmo.handlePoint(Handle::Arrow, 0, canvas.view()));
        QCOMPARE(cel()->motion().hasKeys(doc::Channel::Deform), keys);
        QVERIFY(cel()->motion() == motion);
        // The same with a tool that moves cels, whose press it is.
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, on(2));
        QCOMPARE(gizmo.chosenJoint(), 2);
        state.setActiveTool(tools::ToolId::Move);
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(20, 20));
        QCOMPARE(gizmo.chosenJoint(), -1);
    }

    // The row of a 3D layer's pose keys in the timeline: clicked, the cel stays current (the keys' cel is not one of
    // the document's), and its layer is the one chosen.
    void poseRowInTheTimeline()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        controller.setSceneLength(30);
        const doc::CelId id = addModel(controller, {writeArm(dir)});
        const doc::CelId host = controller.currentCel();
        QVERIFY(controller.setDeformKey(id, 2, controller.document().cel(id)->deformer().rest));
        ui::TimelineView view(&controller);
        view.resize(700, 200);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCOMPARE(view.rowCount(), 3); // the cel, the 3D layer, its pose
        for (int y = 30; y < 150; y += 8)
            for (int x : {60, 330}) {
                QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, QPoint(x, y));
                QCOMPARE(controller.currentCel(), host);
            }
        controller.setCurrentCel(id);
        QCOMPARE(controller.currentCel(), host);
        QCOMPARE(controller.currentModelCel(), id);
    }

    // Posing or turning the camera on a frame with no key makes one: Undo takes back that drag, and nothing before it.
    void undoOnAFrameWithNoKey()
    {
        QTemporaryDir dir;
        tools::ToolState state;
        document::DocumentController controller;
        controller.newDocument(800, 600, 24, 20, Qt::white);
        const doc::CelId id = addModel(controller, {writeArm(dir)});
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(900, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setActiveTool(tools::ToolId::Brush);
        auto drag = [&](QPoint from, QPoint to, Qt::KeyboardModifiers modifiers = {}) {
            QTest::mousePress(&canvas, Qt::LeftButton, modifiers, from);
            for (int k = 1; k <= 6; ++k)
                QTest::mouseMove(&canvas, from + (to - from) * k / 6);
            QTest::mouseRelease(&canvas, Qt::LeftButton, modifiers, to);
        };
        auto cel = [&] { return controller.document().cel(id); };
        drag({100, 100}, {200, 110}); // orbit: the first key
        const std::vector<double> first = controller.document().deformPoseAt(*cel(), 0);
        controller.setCurrentFrame(5);
        drag({100, 300}, {100, 220}, Qt::ControlModifier); // dolly
        const std::vector<double> near = controller.document().deformPoseAt(*cel(), 5);
        drag({100, 100}, {160, 100}); // and orbit
        QCOMPARE(cel()->motion().keys(doc::Channel::Deform).size(), std::size_t(2));
        QVERIFY(!cel()->motion().hasTemporary());
        controller.undo();
        QCOMPARE(controller.document().deformPoseAt(*cel(), 5), near);
        controller.undo();
        QVERIFY(cel());
        QCOMPARE(cel()->motion().keys(doc::Channel::Deform).size(), std::size_t(1));
        QCOMPARE(controller.document().deformPoseAt(*cel(), 5), first);
    }

    // The .blend scenes go through a Blender: here a stand-in, to see what is asked of it and what is made of its answer.
    void blendSceneThroughBlender()
    {
#ifdef Q_OS_WIN
        QSKIP("The stand-in for Blender is a shell script");
#endif
        QTemporaryDir dir;
        const QString blender = dir.filePath(QStringLiteral("blender"));
        auto standIn = [&](const QByteArray &body) {
            QFile file(blender);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("#!/bin/sh\nfor last; do :; done\n" + body);
            file.close();
            file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        };
        const QString arm = writeArm(dir), out = dir.filePath(QStringLiteral("out.glb"));
        const QString blend = dir.filePath(QStringLiteral("hero.blend"));
        QFile scene(blend);
        QVERIFY(scene.open(QIODevice::WriteOnly));
        scene.close();
        QString error;
        QStringList warnings;
        standIn("echo 'MOTHION WARNING: half a mesh'\ncp '" + arm.toUtf8() + "' \"$last\"\n");
        QVERIFY2(io::exportBlendModel(blender, blend, out, &error, &warnings), qPrintable(error));
        QCOMPARE(warnings, QStringList{QStringLiteral("hero.blend: half a mesh")});
        document::DocumentController controller;
        QVERIFY(addModel(controller, {out}) != doc::kNoId);
        QFile::remove(out);
        standIn("echo 'MOTHION ERROR: no visible mesh'\nexit 1\n");
        QVERIFY(!io::exportBlendModel(blender, blend, out, &error, &warnings));
        QCOMPARE(error, QStringLiteral("no visible mesh"));
        // Cancelled: no error to tell.
        standIn("exec sleep 30\n");
        QVERIFY(!io::exportBlendModel(blender, blend, out, &error, &warnings, [] { return true; }));
        QVERIFY(error.isEmpty());
    }

    // A 3D layer hides, shows and goes up and down in the stack like any layer: what is drawn follows at once.
    void hidingAndOrderingA3dLayer()
    {
        QTemporaryDir dir;
        document::DocumentController controller;
        controller.newDocument(320, 240, 24, 10, kPaper);
        const doc::CelId id = addModel(controller, {writeArm(dir)});
        const doc::CelId host = controller.currentCel();
        const doc::LayerId model = controller.currentLayer();
        const doc::Drawing *drawing = controller.document().cel(host)->drawingAt(0);
        // A red sheet over the middle of the page, in a layer of its own, above the model.
        std::vector<doc::Pixel> red(300 * 220, 0xffff0000u);
        doc::TiledImage sheet;
        sheet.write(10, 10, 300, 220, red.data(), 300);
        auto add = std::make_unique<doc::AddLayerCommand>(const_cast<doc::Document &>(controller.document()), host, drawing->id, int(drawing->layers.size()),
                                                          doc::LayerProperties{"sheet"}, sheet, doc::LayerKind::Raster);
        const doc::LayerId sheetId = add->layerId();
        QVERIFY(controller.execute(std::move(add)));
        canvas::FrameRenderer renderer;
        auto middle = [&] {
            renderer.renderAll(controller.document(), 0);
            return renderer.image().pixel(160, 120) & 0xffffff;
        };
        const QRgb redOnly = 0xff0000;
        QCOMPARE(int(middle()), int(redOnly)); // the sheet is above
        auto layers = [&] { return controller.document().cel(host)->drawingAt(0); };
        // Moved above the sheet: the model is what shows in the middle.
        QVERIFY(controller.execute(std::make_unique<doc::MoveLayerCommand>(host, layers()->id, model,
                                                                           layers()->indexOf(sheetId) + 1)));
        QVERIFY(middle() != redOnly);
        // Hidden: the sheet again. Shown: the model.
        doc::LayerProperties hidden = layers()->layer(model)->properties;
        hidden.visible = false;
        QVERIFY(controller.execute(doc::makeSetLayerProperties(controller.document(), host, layers()->id, model, hidden)));
        QVERIFY(!layers()->layer(model)->properties.visible);
        QCOMPARE(int(middle()), int(redOnly));
        hidden.visible = true;
        QVERIFY(controller.execute(doc::makeSetLayerProperties(controller.document(), host, layers()->id, model, hidden)));
        QVERIFY(middle() != redOnly);
        // And back under the sheet.
        QVERIFY(controller.execute(std::make_unique<doc::MoveLayerCommand>(host, layers()->id, model, 0)));
        QCOMPARE(int(middle()), int(redOnly));
        QVERIFY(controller.document().cel(id));

        // Two 3D layers (neither has pixels of its own): their order shows too.
        const doc::CelId second = addModel(controller, {writeArm(dir, true)});
        QVERIFY(second != doc::kNoId && second != id);
        const doc::LayerId secondLayer = controller.currentLayer();
        rig3d::Pose far = rig3d::Pose::fromNumbers(*controller.document().cel(second)->model().model(),
                                                   controller.document().cel(second)->deformer().rest);
        far.placements[0].scale = 0.2; // a small one, in front of the other when it is above it
        QVERIFY(controller.setDeformKey(second, 0, far.toNumbers()));
        // Over the sheet: both of them.
        QVERIFY(controller.execute(std::make_unique<doc::MoveLayerCommand>(host, layers()->id, model,
                                                                           layers()->indexOf(sheetId) + 1)));
        QVERIFY(controller.execute(std::make_unique<doc::MoveLayerCommand>(host, layers()->id, secondLayer,
                                                                           layers()->indexOf(model) + 1)));
        renderer.renderAll(controller.document(), 0);
        const QImage above = renderer.image();
        QVERIFY(controller.execute(std::make_unique<doc::MoveLayerCommand>(host, layers()->id, secondLayer,
                                                                           layers()->indexOf(model))));
        renderer.renderAll(controller.document(), 0);
        QVERIFY(renderer.image() != above);

        // The Layers panel's own buttons do it too, for the layer chosen.
        ui::LayersPanel panel(&controller);
        controller.chooseTimeLayer(host, secondLayer);
        auto button = [&](const QString &tip) {
            for (QToolButton *b : panel.findChildren<QToolButton *>())
                if (b->toolTip() == tip)
                    return b;
            return static_cast<QToolButton *>(nullptr);
        };
        QToolButton *up = button(QStringLiteral("Move the selected layers up"));
        QVERIFY(up && up->isEnabled());
        const int before = layers()->indexOf(secondLayer);
        up->click();
        QCOMPARE(layers()->indexOf(secondLayer), before + 1);
        renderer.renderAll(controller.document(), 0);
        QCOMPARE(renderer.image(), above);
    }

    void doubleClickAsksForSettings()
    {
        QTemporaryDir dir;
        tools::ToolState state;
        document::DocumentController controller;
        controller.newDocument(800, 600, 24, 20, Qt::white);
        QVERIFY(addModel(controller, {writeArm(dir)}) != doc::kNoId);
        canvas::CanvasView canvas(&state, &controller);
        canvas.resize(900, 700);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        state.setRigMode(true);
        QSignalSpy asked(&canvas, &canvas::CanvasView::modelJointEditRequested);
        const QPoint joint = canvas.view().documentToView().map(*canvas.modelGizmo().jointPoint(2)).toPoint();
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, joint);
        QCOMPARE(canvas.modelGizmo().chosenJoint(), 2);
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, joint);
        QCOMPARE(asked.count(), 1);
        QCOMPARE(asked.front().at(1).toInt(), 2);
        // In rig mode a joint is chosen, not moved: no key.
        QVERIFY(!controller.document().cel(controller.currentModelCel())->motion().hasKeys(doc::Channel::Deform));
    }
};

QTEST_MAIN(TestModel3d)
#include "tst_model3d.moc"
