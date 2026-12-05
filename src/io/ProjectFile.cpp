#include "io/ProjectFile.h"

#include "core/Parallel.h"
#include "io/FrameExport.h"
#include "io/ProjectThumbnail.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QColor>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>
#include <QtEndian>

#include <algorithm>
#include <set>
#include <tuple>
#include <array>
#include <cmath>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>

namespace mothion::io {

namespace {

constexpr qint64 kApplicationId = 0x4D4F5448; // 'MOTH'
constexpr qsizetype kTileBytes = qsizetype(doc::kTilePixels) * qsizetype(sizeof(doc::Pixel));

const char *const kSchema[] = {
    // First, so that its page comes right after the schema's (ProjectThumbnail.h).
    "create table thumbnail (png blob not null)",
    "create table document (width integer not null, height integer not null,"
    " fps_numerator integer not null, fps_denominator integer not null, frame_count integer not null,"
    " paper_color integer not null, next_cel_id integer not null, next_drawing_id integer not null,"
    " next_layer_id integer not null, saved_by text)",
    "create table cels (id integer primary key, position integer not null, name text not null,"
    " visible integer not null, locked integer not null, opacity real not null, blend text not null)",
    "create table drawings (id integer primary key, cel integer not null references cels(id), name text not null)",
    "create table layers (id integer primary key, drawing integer not null references drawings(id),"
    " position integer not null, name text not null, visible integer not null, locked integer not null,"
    " opacity real not null, blend text not null, kind text not null, perspective text not null)",
    "create table exposures (cel integer not null references cels(id), start integer not null,"
    " length integer not null, drawing integer not null references drawings(id))",
    "create table tiles (layer integer not null references layers(id), x integer not null,"
    " y integer not null, pixels blob not null, primary key (layer, x, y))",
    // Format 5: the audio track, the sound file whole.
    "create table audio (name text not null, format text not null, offset integer not null,"
    " volume real not null, muted integer not null, duration real not null, data blob not null,"
    " scrub integer not null default 1)",
    // Format 7: the compositing network, as JSON.
    "create table compositing (graph text not null)",
    // Format 8: the camera, as JSON.
    "create table camera (data text not null)",
    // Format 9: the layers' masks: which layers have one, and its tiles (packed like the layers' own).
    "create table masks (layer integer primary key references layers(id))",
    "create table masktiles (layer integer not null references masks(layer), x integer not null,"
    " y integer not null, pixels blob not null, primary key (layer, x, y))",
    // Format 10: the timeline's markers.
    "create table markers (frame integer primary key, name text not null)",
    // Format 11: the motion of the cels (the keys of their pose), as JSON.
    "create table cel_motion (cel integer primary key references cels(id), data text not null)",
    // Format 12: where a cel rendered from a Blender scene comes from.
    "create table blender_links (cel integer primary key references cels(id), path text not null,"
    " scene text not null, start integer not null, percent integer not null)",
    // Format 13: the layers clipped to the one below.
    "create table clipped_layers (layer integer primary key references layers(id))",
    // Format 14: the cels that are trajectories.
    "create table trajectory_cels (cel integer primary key references cels(id))",
    // Format 15: the trajectory a trajectory follows.
    "create table trajectory_parents (cel integer primary key references cels(id), parent integer not null)",
    // Format 16: the strokes of the vector layers (layers of kind 'vector'), as JSON.
    "create table vector_strokes (layer integer primary key references layers(id), data text not null)",
    // Format 17: the frames that play (the Timeline's From and To); a null last frame is the end of the scene.
    "create table play_range (first integer not null, last integer)",
    // Format 18: the axes of the brushes' symmetry, once placed.
    "create table symmetry (x real not null, y real not null, angle real not null)",
    // Format 19: the cels that are mouth charts (the lip sync).
    "create table mouth_charts (cel integer primary key references cels(id))",
    // Format 20: the deformation cels: their kind and their bones with their rest, as JSON (their poses are the keys of
    // their motion's Deform channel).
    "create table deformer_cels (cel integer primary key references cels(id), kind text not null, data text not null)",
    // ... and the cels carried by one of their parts (a bone or a node), not bent.
    "create table deformer_parts (cel integer primary key references cels(id), part integer not null)",
    // Format 21: the time layers of the cels (one layer in every drawing of its cel): which there are, in order, and what
    // each follows of its own. Its pixels are with the first drawing that has it, in `layers`...
    "create table time_layers (layer integer primary key references layers(id), cel integer not null references cels(id),"
    " position integer not null, parent integer, part integer not null)",
    // ... and where it is in each other drawing of the cel.
    "create table time_layer_places (layer integer not null references time_layers(layer),"
    " drawing integer not null references drawings(id), position integer not null, primary key (layer, drawing))",
    // Format 24: the trajectory a cel turns with.
    "create table turning_cels (cel integer primary key references cels(id), trajectory integer not null)",
    // Format 26: the 3D layers (time layers of the kind "model"): the id of each one's cel, the settings of the nodes of
    // its models as JSON, the keys of their pose, and their files (names and bytes, whole), in order. (Formats 22 to 25
    // had 3D model cels instead: "model_cels" and "added_models", read as cels with a 3D layer.)
    "create table model_layers (layer integer primary key references time_layers(layer), cel_id integer not null, "
    "joints text not null, motion text not null)",
    "create table model_layer_files (layer integer not null references model_layers(layer), position integer not null, "
    "file_name text not null, model blob not null, primary key (layer, position))",
    // Format 27: the layers shown in one color, and which (ARGB).
    "create table tinted_layers (layer integer primary key references layers(id), color integer not null)",
    // Format 28: the number shown for the first frame.
    "create table frame_numbering (first integer not null)",
};

// Stored by name, so reordering the enum cannot change old files.
constexpr std::array<std::pair<doc::BlendMode, const char *>, 28> kBlendNames{{
    {doc::BlendMode::Normal, "normal"},
    {doc::BlendMode::Multiply, "multiply"},
    {doc::BlendMode::Screen, "screen"},
    {doc::BlendMode::Overlay, "overlay"},
    {doc::BlendMode::Add, "add"},
    {doc::BlendMode::Darken, "darken"},
    {doc::BlendMode::Lighten, "lighten"},
    {doc::BlendMode::ColorDodge, "colordodge"},
    {doc::BlendMode::ColorBurn, "colorburn"},
    {doc::BlendMode::HardLight, "hardlight"},
    {doc::BlendMode::SoftLight, "softlight"},
    {doc::BlendMode::Difference, "difference"},
    {doc::BlendMode::Exclusion, "exclusion"},
    {doc::BlendMode::LinearBurn, "linearburn"},
    {doc::BlendMode::Subtract, "subtract"},
    {doc::BlendMode::Divide, "divide"},
    {doc::BlendMode::LinearLight, "linearlight"},
    {doc::BlendMode::VividLight, "vividlight"},
    {doc::BlendMode::PinLight, "pinlight"},
    {doc::BlendMode::HardMix, "hardmix"},
    {doc::BlendMode::LighterColor, "lightercolor"},
    {doc::BlendMode::DarkerColor, "darkercolor"},
    {doc::BlendMode::Hue, "hue"},
    {doc::BlendMode::Saturation, "saturation"},
    {doc::BlendMode::Color, "color"},
    {doc::BlendMode::Luminosity, "luminosity"},
    {doc::BlendMode::GlowDodge, "glowdodge"},
    {doc::BlendMode::AddGlow, "addglow"},
}};

QString blendName(doc::BlendMode blend)
{
    for (const auto &[mode, name] : kBlendNames)
        if (mode == blend)
            return QString::fromLatin1(name);
    return QStringLiteral("normal");
}

doc::BlendMode blendFromName(const QString &text)
{
    for (const auto &[mode, name] : kBlendNames)
        if (text == QLatin1String(name))
            return mode;
    return doc::BlendMode::Normal; // a mode from a newer version: the closest we have
}

// A vector layer's strokes as JSON: one object per stroke, its points as arrays of the numbers of a
// brush::BrushInput (x, y, pressure, velocity, tilt, hasTilt, penAngle, inOut, sizeScale, flowScale,
// direction, corner, tipAngle; an older file's points have no tipAngle: 0). `corner` is 0, or 1 plus twice the corner's
// handles held in it (BrushInput::heldHandles): an older reader sees a corner. A 14th number, 1, marks an anchor put by
// hand (BrushInput::keptAnchor); it is left out when 0.
QString strokesToJson(const std::vector<doc::VectorStroke> &strokes)
{
    QJsonArray all;
    for (const doc::VectorStroke &st : strokes) {
        QJsonArray points;
        for (const brush::BrushInput &in : st.points) {
            QJsonArray point{in.x, in.y, in.pressure, in.velocity, in.tilt, in.hasTilt ? 1 : 0, in.penAngle,
                             in.inOut, in.sizeScale, in.flowScale, in.direction, in.corner ? 1 + 2 * (in.heldHandles & 3) : 0,
                             in.tipAngle};
            if (in.keptAnchor)
                point.append(1);
            points.append(point);
        }
        QJsonObject object{
            {QStringLiteral("brush"), QString::fromStdString(st.brush)},
            {QStringLiteral("size"), st.size},
            {QStringLiteral("opacity"), st.opacity},
            {QStringLiteral("color"), double(st.color)},
            {QStringLiteral("secondary"), double(st.secondaryColor)},
            {QStringLiteral("seed"), double(st.seed)},
            {QStringLiteral("erase"), st.erase},
            {QStringLiteral("cornerTips"), st.cornerTips},
            {QStringLiteral("startAfter"), st.startCorrectedAfter},
            {QStringLiteral("points"), points},
        };
        if (st.closed)
            object.insert(QStringLiteral("closed"), true);
        if (!st.groups.empty()) { // the layers merged into this one, whose erasers stay to their own
            QJsonArray groups;
            for (std::uint32_t g : st.groups)
                groups.append(double(g));
            object.insert(QStringLiteral("groups"), groups);
        }
        if (st.fill) { // a shape of colour: its outlines (where each after the first starts)
            object.insert(QStringLiteral("fill"), true);
            QJsonArray outlines;
            for (int start : st.outlines)
                outlines.append(start);
            object.insert(QStringLiteral("outlines"), outlines);
        }
        all.append(object);
    }
    return QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact));
}

// Damaged strokes are skipped; missing values keep the defaults.
std::vector<doc::VectorStroke> strokesFromJson(const QString &text)
{
    std::vector<doc::VectorStroke> strokes;
    for (const QJsonValue &value : QJsonDocument::fromJson(text.toUtf8()).array()) {
        const QJsonObject o = value.toObject();
        if (o.isEmpty())
            continue;
        doc::VectorStroke st;
        st.brush = o.value(QStringLiteral("brush")).toString().toStdString();
        st.size = o.value(QStringLiteral("size")).toDouble(st.size);
        st.opacity = std::clamp(o.value(QStringLiteral("opacity")).toDouble(st.opacity), 0.0, 1.0);
        st.color = std::uint32_t(o.value(QStringLiteral("color")).toDouble(st.color));
        st.secondaryColor = std::uint32_t(o.value(QStringLiteral("secondary")).toDouble(st.secondaryColor));
        st.seed = std::uint32_t(o.value(QStringLiteral("seed")).toDouble(0.0));
        st.erase = o.value(QStringLiteral("erase")).toBool(false);
        st.cornerTips = o.value(QStringLiteral("cornerTips")).toBool(true);
        st.startCorrectedAfter = o.value(QStringLiteral("startAfter")).toBool(false);
        st.closed = o.value(QStringLiteral("closed")).toBool(false);
        st.fill = o.value(QStringLiteral("fill")).toBool(false);
        for (const QJsonValue &g : o.value(QStringLiteral("groups")).toArray())
            st.groups.push_back(std::uint32_t(g.toDouble()));
        for (const QJsonValue &start : o.value(QStringLiteral("outlines")).toArray())
            st.outlines.push_back(start.toInt());
        for (const QJsonValue &pv : o.value(QStringLiteral("points")).toArray()) {
            const QJsonArray a = pv.toArray();
            if (a.size() < 12)
                continue;
            brush::BrushInput in;
            in.x = a[0].toDouble();
            in.y = a[1].toDouble();
            in.pressure = a[2].toDouble(1.0);
            in.velocity = a[3].toDouble();
            in.tilt = a[4].toDouble(1.0);
            in.hasTilt = a[5].toInt(1) != 0;
            in.penAngle = a[6].toDouble();
            in.inOut = a[7].toDouble(1.0);
            in.sizeScale = a[8].toDouble(1.0);
            in.flowScale = a[9].toDouble(1.0);
            in.direction = a[10].toDouble();
            in.corner = a[11].toInt() != 0;
            in.heldHandles = in.corner ? std::uint8_t((a[11].toInt() >> 1) & 3) : 0;
            in.tipAngle = a.size() > 12 ? a[12].toDouble() : 0.0;
            in.keptAnchor = a.size() > 13 && a[13].toInt() != 0;
            st.points.push_back(in);
        }
        // Outline starts that do not fit the points left (a damaged file) are let go.
        std::vector<int> starts;
        for (int start : st.outlines)
            if (start > (starts.empty() ? 0 : starts.back()) && start < int(st.points.size()))
                starts.push_back(start);
        st.outlines = std::move(starts);
        strokes.push_back(std::move(st));
    }
    return strokes;
}

// A perspective layer's grid as JSON, names as in perspective::Grid (the
// orientation as its quaternion, the position as x, y, z).
QString gridToJson(const perspective::Grid &g)
{
    const QJsonObject o{
        {QStringLiteral("orientation"),
         QJsonArray{g.orientation.w, g.orientation.x, g.orientation.y, g.orientation.z}},
        {QStringLiteral("position"), QJsonArray{g.position.x, g.position.y, g.position.z}},
        {QStringLiteral("fov"), g.fov},
        {QStringLiteral("fisheye"), g.fisheye},
        {QStringLiteral("frameWidth"), g.frameWidth},
        {QStringLiteral("originX"), g.originX},
        {QStringLiteral("originY"), g.originY},
        {QStringLiteral("cell"), g.cell},
        {QStringLiteral("cells"), g.cells},
        {QStringLiteral("color"), QColor::fromRgba(g.color).name(QColor::HexArgb)},
        {QStringLiteral("horizon"), g.horizon},
    };
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

// Missing or damaged values keep the defaults. The first perspective layers
// had turn / tilt / roll angles and their center on the camera's axis.
perspective::Grid gridFromJson(const QString &text)
{
    const QJsonObject o = QJsonDocument::fromJson(text.toUtf8()).object();
    perspective::Grid g;
    auto number = [&o](const char *key, double &value) {
        if (o.value(QLatin1String(key)).isDouble())
            value = o.value(QLatin1String(key)).toDouble();
    };
    if (const QJsonArray q = o.value(QStringLiteral("orientation")).toArray(); q.size() == 4) {
        g.orientation =
            perspective::normalized({q[0].toDouble(1.0), q[1].toDouble(), q[2].toDouble(), q[3].toDouble()});
    } else if (o.contains(QStringLiteral("tilt"))) {
        double turn = 30.0, tilt = 60.0, roll = 0.0;
        number("turn", turn);
        number("tilt", tilt);
        number("roll", roll);
        g.orientation = perspective::fromAngles(turn, tilt, roll);
    }
    if (const QJsonArray p = o.value(QStringLiteral("position")).toArray(); p.size() == 3)
        g.position = {p[0].toDouble(), p[1].toDouble(), p[2].toDouble()};
    number("fov", g.fov);
    number("fisheye", g.fisheye);
    number("frameWidth", g.frameWidth);
    number("centerX", g.originX); // the first ones
    number("centerY", g.originY);
    number("originX", g.originX);
    number("originY", g.originY);
    number("cell", g.cell);
    g.cells = std::max(1, o.value(QStringLiteral("cells")).toInt(g.cells));
    if (const QColor color = QColor::fromString(o.value(QStringLiteral("color")).toString()); color.isValid())
        g.color = color.rgba();
    g.horizon = o.value(QStringLiteral("horizon")).toBool(g.horizon);
    return g;
}

// Ids are uint64 in the model, signed 64-bit integers in SQLite.
QVariant idValue(std::uint64_t id) { return QVariant(qlonglong(id)); }
std::uint64_t idFrom(const QVariant &v) { return std::uint64_t(v.toLongLong()); }

// Format 4: each byte of a tile, rows of 64 pixels of 4 bytes, minus what the PNG Paeth predictor guesses it
// is from the byte before it (a pixel to the left), the one above and the one above that.
constexpr int kTileRowBytes = doc::kTileSize * int(sizeof(doc::Pixel));

inline int paeth(int a, int b, int c)
{
    const int p = a + b - c;
    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}

void filterPaeth(const unsigned char *raw, unsigned char *out)
{
    for (int y = 0; y < doc::kTileSize; ++y) {
        const unsigned char *row = raw + y * kTileRowBytes;
        const unsigned char *up = y ? row - kTileRowBytes : nullptr;
        unsigned char *o = out + y * kTileRowBytes;
        for (int x = 0; x < kTileRowBytes; ++x) {
            const int a = x >= 4 ? row[x - 4] : 0;
            const int b = up ? up[x] : 0;
            const int c = (up && x >= 4) ? up[x - 4] : 0;
            o[x] = static_cast<unsigned char>(row[x] - paeth(a, b, c));
        }
    }
}

void unfilterPaeth(const unsigned char *filtered, unsigned char *raw)
{
    for (int y = 0; y < doc::kTileSize; ++y) {
        const unsigned char *f = filtered + y * kTileRowBytes;
        unsigned char *row = raw + y * kTileRowBytes;
        const unsigned char *up = y ? row - kTileRowBytes : nullptr;
        for (int x = 0; x < kTileRowBytes; ++x) {
            const int a = x >= 4 ? row[x - 4] : 0;
            const int b = up ? up[x] : 0;
            const int c = (up && x >= 4) ? up[x - 4] : 0;
            row[x] = static_cast<unsigned char>(f[x] + paeth(a, b, c));
        }
    }
}

QByteArray packTile(const doc::Tile &tile)
{
    QByteArray raw(kTileBytes, Qt::Uninitialized);
    qToLittleEndian<doc::Pixel>(tile.pixels.data(), doc::kTilePixels, raw.data());
    QByteArray filtered(kTileBytes, Qt::Uninitialized);
    filterPaeth(reinterpret_cast<const unsigned char *>(raw.constData()),
                reinterpret_cast<unsigned char *>(filtered.data()));
    return qCompress(filtered);
}

// `filtered`: from a format 4 file (3 and older stored the pixels as they are).
std::shared_ptr<doc::Tile> unpackTile(const QByteArray &blob, bool filtered)
{
    QByteArray raw = qUncompress(blob);
    if (raw.size() != kTileBytes)
        return nullptr;
    if (filtered) {
        QByteArray plain(kTileBytes, Qt::Uninitialized);
        unfilterPaeth(reinterpret_cast<const unsigned char *>(raw.constData()),
                      reinterpret_cast<unsigned char *>(plain.data()));
        raw = std::move(plain);
    }
    auto tile = std::make_shared<doc::Tile>();
    qFromLittleEndian<doc::Pixel>(raw.constData(), doc::kTilePixels, tile->pixels.data());
    return tile;
}

// A named connection that is removed when the scope ends (after every
// QSqlDatabase and QSqlQuery using it is gone).
class Connection
{
public:
    Connection()
        : m_name(QStringLiteral("mothion-project-") + QUuid::createUuid().toString(QUuid::WithoutBraces))
    {
    }
    ~Connection() { QSqlDatabase::removeDatabase(m_name); }
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

    const QString &name() const { return m_name; }

private:
    QString m_name;
};

QString sqlError(const QSqlQuery &q) { return q.lastError().text(); }

// The preview for file managers (ProjectThumbnail.h): the first frame that
// shows something, scaled down, the Mothion icon in its bottom-right corner,
// after the magic. Smaller until it fits one page; empty if it never does.
QByteArray thumbnailBlob(const doc::Document &d)
{
    int frame = -1;
    for (int i = 0; i < d.celCount(); ++i)
        if (!d.celAt(i).timing().isEmpty()) {
            const int start = d.celAt(i).timing().exposures().front().start;
            frame = frame < 0 ? start : std::min(frame, start);
        }
    const QImage full = renderFrame(d, std::max(frame, 0), false).convertToFormat(QImage::Format_RGB32);
    const QImage icon(QStringLiteral(":/icon/mothion.png"));
    for (int side = kThumbnailSize; side >= 64; side = side * 3 / 4) {
        QImage image = full.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (!icon.isNull()) {
            const int badge = std::max(16, std::min(image.width(), image.height()) * 3 / 10);
            const int margin = std::max(2, badge / 12);
            QPainter p(&image);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(QRect(image.width() - badge - margin, image.height() - badge - margin, badge, badge), icon);
        }
        QByteArray blob(kThumbnailMagic, qsizetype(kThumbnailMagicSize));
        QBuffer buffer(&blob);
        buffer.open(QIODevice::Append);
        image.save(&buffer, "PNG", 0); // quality 0: the smallest PNG
        if (std::size_t(blob.size()) <= kThumbnailMaxBytes)
            return blob;
    }
    return {};
}

// The compositing network as JSON text.
QString graphToJson(const doc::GraphData &graph, const doc::GraphView &view)
{
    QJsonArray nodes, links;
    for (const doc::GraphNodeData &n : graph.nodes) {
        QJsonObject params;
        for (const auto &[key, value] : n.params)
            params[QString::fromStdString(key)] = value;
        QJsonObject node{{"id", n.id}, {"type", QString::fromStdString(n.type)}, {"x", n.x}, {"y", n.y},
                         {"params", params}};
        if (!n.data.empty())
            node["data"] = QString::fromStdString(n.data);
        nodes.append(node);
    }
    for (const doc::GraphLinkData &l : graph.links)
        links.append(QJsonArray{l.from, l.fromPort, l.to, l.toPort});
    QJsonObject root{{"next", graph.nextId}, {"nodes", nodes}, {"links", links}};
    if (view.valid)
        root["view"] = QJsonArray{view.zoom, view.x, view.y};
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

// The camera as JSON text: whether it is on, and its keys (frame, centre, zoom, rotation, and the easing to the
// next key: "h" held, "l" straight, or the four numbers of a Bezier).
QString cameraToJson(const doc::Camera &camera)
{
    QJsonArray keys;
    for (const doc::CameraKey &k : camera.keys()) {
        QJsonObject key{{"f", k.frame}, {"x", k.pose.centerX}, {"y", k.pose.centerY}, {"z", k.pose.zoom},
                        {"r", k.pose.rotation}};
        switch (k.easing.kind) {
        case doc::Easing::Kind::Hold: key["e"] = QStringLiteral("h"); break;
        case doc::Easing::Kind::Linear: key["e"] = QStringLiteral("l"); break;
        case doc::Easing::Kind::Bezier: key["e"] = QJsonArray{k.easing.x1, k.easing.y1, k.easing.x2, k.easing.y2}; break;
        }
        keys.append(key);
    }
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"visible", camera.visible}, {"keys", keys}})
                                 .toJson(QJsonDocument::Compact));
}

doc::Camera cameraFromJson(const QString &text)
{
    doc::Camera camera;
    const QJsonObject root = QJsonDocument::fromJson(text.toUtf8()).object();
    camera.visible = root.value("visible").toBool(true);
    for (const QJsonValue &value : root.value("keys").toArray()) {
        const QJsonObject o = value.toObject();
        doc::CameraPose pose;
        pose.centerX = o.value("x").toDouble();
        pose.centerY = o.value("y").toDouble();
        pose.zoom = o.value("z").toDouble(1.0);
        if (!(pose.zoom > 0))
            pose.zoom = 1.0; // a zoom of nothing would be no picture
        pose.rotation = o.value("r").toDouble();
        doc::Easing easing = doc::Easing::linear();
        const QJsonValue e = o.value("e");
        if (e.isString() && e.toString() == QLatin1String("h")) {
            easing = doc::Easing::hold();
        } else if (e.isArray() && e.toArray().size() == 4) {
            const QJsonArray a = e.toArray();
            easing = doc::Easing::bezier(a[0].toDouble(), a[1].toDouble(), a[2].toDouble(), a[3].toDouble());
        }
        camera.setKey(o.value("f").toInt(), pose, easing);
    }
    return camera;
}

// A cel's motion as JSON text: the pivot and, for each channel (p position, r rotation, s scale, o opacity, d a deformation's
// pose), its keys (frame, the values of the channel, and the easing to the next key as the camera's has it).
const char *channelName(doc::Channel c)
{
    switch (c) {
    case doc::Channel::Position: return "p";
    case doc::Channel::Rotation: return "r";
    case doc::Channel::Scale: return "s";
    case doc::Channel::Opacity: return "o";
    case doc::Channel::Deform: return "d";
    }
    return "p";
}

doc::Easing easingFromJson(const QJsonValue &e)
{
    if (e.isString() && e.toString() == QLatin1String("h"))
        return doc::Easing::hold();
    if (e.isArray() && e.toArray().size() == 4) {
        const QJsonArray a = e.toArray();
        return doc::Easing::bezier(a[0].toDouble(), a[1].toDouble(), a[2].toDouble(), a[3].toDouble());
    }
    return doc::Easing::linear();
}

// A deformation cel's kind, stored by name.
const char *deformerKindName(doc::DeformerKind kind)
{
    switch (kind) {
    case doc::DeformerKind::None: break;
    case doc::DeformerKind::Bones: return "bones";
    case doc::DeformerKind::Curve: return "curve";
    case doc::DeformerKind::Envelope: return "envelope";
    }
    return "";
}

doc::DeformerKind deformerKindFrom(const QString &name)
{
    for (doc::DeformerKind k : {doc::DeformerKind::Bones, doc::DeformerKind::Curve, doc::DeformerKind::Envelope})
        if (name == QLatin1String(deformerKindName(k)))
            return k;
    return doc::DeformerKind::None;
}

// A deformer's bones (p the parent, r the radius, f the fade, s for a node that begins a curve of its own) and its rest
// pose, as JSON text.
QString deformerToJson(const doc::Deformer &deformer)
{
    QJsonArray bones, rest;
    for (const doc::Bone &b : deformer.bones) {
        QJsonObject o{{"p", b.parent}, {"r", b.radius}, {"f", b.fade}};
        if (b.starts)
            o["s"] = true;
        bones.append(o);
    }
    for (double v : deformer.rest)
        rest.append(v);
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"bones", bones}, {"rest", rest}}).toJson(QJsonDocument::Compact));
}

// Read back; a parent that is not a bone before its child makes it a root, and the rest has its numbers for each part (as
// many as a part of `kind` has).
doc::Deformer deformerFromJson(const QString &text, doc::DeformerKind kind)
{
    doc::Deformer deformer;
    const QJsonObject root = QJsonDocument::fromJson(text.toUtf8()).object();
    for (const QJsonValue &value : root.value("bones").toArray()) {
        const QJsonObject o = value.toObject();
        doc::Bone bone;
        bone.parent = o.value("p").toInt(-1);
        if (bone.parent >= int(deformer.bones.size()))
            bone.parent = -1;
        bone.radius = std::max(0.0, o.value("r").toDouble(bone.radius));
        bone.fade = std::max(0.0, o.value("f").toDouble(bone.fade));
        bone.starts = o.value("s").toBool(false);
        deformer.bones.push_back(bone);
    }
    for (const QJsonValue &v : root.value("rest").toArray())
        deformer.rest.push_back(std::isfinite(v.toDouble()) ? v.toDouble() : 0.0);
    deformer.rest.resize(deformer.bones.size() * std::size_t(doc::partParams(kind)), 0.0);
    return deformer;
}

// The settings of a model's nodes (see rig3d::JointSettings) as JSON: an array with an object for each node, holding only
// what differs from the default (a anchor, f follow, k stiffness, t twist [min, max], b0 / b1 a bend [min, max] (each
// there only when limited), r rectangle, s soft zone).
QString jointsToJson(const std::vector<mothion::rig3d::JointSettings> &joints)
{
    QJsonArray out;
    const mothion::rig3d::JointSettings plain;
    for (const auto &j : joints) {
        QJsonObject o;
        if (j.anchor)
            o["a"] = true;
        if (j.follow)
            o["f"] = true;
        if (j.stiffness != plain.stiffness)
            o["k"] = j.stiffness;
        if (j.limitTwist)
            o["t"] = QJsonArray{j.twistMin, j.twistMax};
        for (int a = 0; a < 2; ++a)
            if (j.limitBend[a])
                o[a == 0 ? "b0" : "b1"] = QJsonArray{j.bendMin[a], j.bendMax[a]};
        if (j.rectangle)
            o["r"] = true;
        if (j.softZone != plain.softZone)
            o["s"] = j.softZone;
        out.append(o);
    }
    return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

std::vector<mothion::rig3d::JointSettings> jointsFromJson(const QString &text, std::size_t count)
{
    std::vector<mothion::rig3d::JointSettings> joints(count);
    const QJsonArray a = QJsonDocument::fromJson(text.toUtf8()).array();
    auto number = [](const QJsonValue &v, double fallback) {
        return v.isDouble() && std::isfinite(v.toDouble()) ? v.toDouble() : fallback;
    };
    for (qsizetype i = 0; i < a.size() && std::size_t(i) < count; ++i) {
        const QJsonObject o = a[i].toObject();
        auto &j = joints[std::size_t(i)];
        j.anchor = o.value("a").toBool();
        j.follow = o.value("f").toBool();
        j.stiffness = std::clamp(number(o.value("k"), 0.0), 0.0, 0.99);
        if (o.contains("t")) {
            j.limitTwist = true;
            j.twistMin = number(o.value("t").toArray().at(0), j.twistMin);
            j.twistMax = number(o.value("t").toArray().at(1), j.twistMax);
        }
        for (int b = 0; b < 2; ++b)
            if (const QJsonValue v = o.value(b == 0 ? "b0" : "b1"); v.isArray()) {
                j.limitBend[b] = true;
                j.bendMin[b] = number(v.toArray().at(0), j.bendMin[b]);
                j.bendMax[b] = number(v.toArray().at(1), j.bendMax[b]);
            }
        j.rectangle = o.value("r").toBool();
        j.softZone = std::max(0.0, number(o.value("s"), 0.0));
    }
    return joints;
}

QString motionToJson(const doc::CelMotion &motion)
{
    QJsonObject channels;
    for (doc::Channel c : doc::kChannels) {
        QJsonArray keys;
        for (const doc::CelKey &k : motion.keys(c)) {
            QJsonObject key{{"f", k.frame}};
            switch (c) {
            case doc::Channel::Position: key["x"] = k.pose.x; key["y"] = k.pose.y; break;
            case doc::Channel::Rotation: key["r"] = k.pose.rotation; break;
            case doc::Channel::Scale: key["sx"] = k.pose.scaleX; key["sy"] = k.pose.scaleY; break;
            case doc::Channel::Opacity: key["o"] = k.pose.opacity; break;
            case doc::Channel::Deform: {
                QJsonArray numbers;
                for (double v : k.pose.deform)
                    numbers.append(v);
                key["d"] = numbers;
                break;
            }
            }
            switch (k.easing.kind) {
            case doc::Easing::Kind::Hold: key["e"] = QStringLiteral("h"); break;
            case doc::Easing::Kind::Linear: key["e"] = QStringLiteral("l"); break;
            case doc::Easing::Kind::Bezier: key["e"] = QJsonArray{k.easing.x1, k.easing.y1, k.easing.x2, k.easing.y2}; break;
            }
            keys.append(key);
        }
        if (!keys.isEmpty())
            channels[channelName(c)] = keys;
    }
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"px", motion.pivotX}, {"py", motion.pivotY}, {"ch", channels}})
                                 .toJson(QJsonDocument::Compact));
}

doc::CelMotion motionFromJson(const QString &text)
{
    doc::CelMotion motion;
    const QJsonObject root = QJsonDocument::fromJson(text.toUtf8()).object();
    motion.pivotX = root.value("px").toDouble();
    motion.pivotY = root.value("py").toDouble();
    auto poseOf = [](const QJsonObject &o) {
        doc::CelPose pose;
        pose.x = o.value("x").toDouble();
        pose.y = o.value("y").toDouble();
        pose.scaleX = o.value("sx").toDouble(1.0);
        pose.scaleY = o.value("sy").toDouble(1.0);
        if (pose.scaleX == 0)
            pose.scaleX = 1.0; // a scale of nothing would leave no piece to move
        if (pose.scaleY == 0)
            pose.scaleY = 1.0;
        pose.rotation = o.value("r").toDouble();
        pose.opacity = std::clamp(o.value("o").toDouble(1.0), 0.0, 1.0);
        for (const QJsonValue &v : o.value("d").toArray())
            pose.deform.push_back(std::isfinite(v.toDouble()) ? v.toDouble() : 0.0);
        return pose;
    };
    const QJsonObject channels = root.value("ch").toObject();
    for (doc::Channel c : doc::kChannels)
        for (const QJsonValue &value : channels.value(channelName(c)).toArray()) {
            const QJsonObject o = value.toObject();
            motion.setKey(c, o.value("f").toInt(), poseOf(o), easingFromJson(o.value("e")));
        }
    // The first form of the format 11 had whole-pose keys: each one is a key of every channel.
    for (const QJsonValue &value : root.value("keys").toArray()) {
        const QJsonObject o = value.toObject();
        for (doc::Channel c : doc::kChannels)
            if (c != doc::Channel::Deform) // there were no deformation cels then
                motion.setKey(c, o.value("f").toInt(), poseOf(o), easingFromJson(o.value("e")));
    }
    return motion;
}

doc::GraphView viewFromJson(const QString &text)
{
    doc::GraphView view;
    const QJsonArray a = QJsonDocument::fromJson(text.toUtf8()).object().value("view").toArray();
    if (a.size() == 3 && a[0].toDouble() > 0) {
        view.valid = true;
        view.zoom = a[0].toDouble();
        view.x = a[1].toDouble();
        view.y = a[2].toDouble();
    }
    return view;
}

doc::GraphData graphFromJson(const QString &text)
{
    doc::GraphData graph;
    const QJsonObject root = QJsonDocument::fromJson(text.toUtf8()).object();
    graph.nextId = std::max(1, root.value("next").toInt(1));
    for (const QJsonValue &value : root.value("nodes").toArray()) {
        const QJsonObject o = value.toObject();
        doc::GraphNodeData n;
        n.id = o.value("id").toInt();
        n.type = o.value("type").toString().toStdString();
        n.x = o.value("x").toDouble();
        n.y = o.value("y").toDouble();
        n.data = o.value("data").toString().toStdString();
        const QJsonObject params = o.value("params").toObject();
        for (auto it = params.begin(); it != params.end(); ++it)
            n.params.emplace_back(it.key().toStdString(), it.value().toInt());
        if (n.id > 0 && !n.type.empty()) {
            graph.nextId = std::max(graph.nextId, n.id + 1);
            graph.nodes.push_back(std::move(n));
        }
    }
    for (const QJsonValue &value : root.value("links").toArray()) {
        const QJsonArray a = value.toArray();
        if (a.size() == 4)
            graph.links.push_back({a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt()});
    }
    return graph;
}

bool writeDocument(QSqlDatabase &db, const doc::Document &d, QString &failure)
{
    QSqlQuery q(db);
    auto run = [&](const QString &sql) {
        if (q.exec(sql))
            return true;
        failure = sqlError(q);
        return false;
    };
    // 64 KiB pages: the thumbnail fits in one, in one piece (ProjectThumbnail.h).
    if (!run(QStringLiteral("pragma page_size = 65536"))
        || !run(QStringLiteral("pragma application_id = %1").arg(kApplicationId))
        || !run(QStringLiteral("pragma user_version = %1").arg(kProjectFormatVersion)))
        return false;
    if (!db.transaction()) {
        failure = db.lastError().text();
        return false;
    }
    for (const char *statement : kSchema)
        if (!run(QString::fromLatin1(statement)))
            return false;

    // The thumbnail's row first, so it is written into the first table page.
    if (const QByteArray thumbnail = thumbnailBlob(d); !thumbnail.isEmpty()) {
        q.prepare(QStringLiteral("insert into thumbnail values (?)"));
        q.addBindValue(thumbnail);
        if (!q.exec()) {
            failure = sqlError(q);
            return false;
        }
    }

    q.prepare(QStringLiteral("insert into document values (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    for (const QVariant &v : {QVariant(d.width()), QVariant(d.height()), QVariant(d.frameRate().numerator),
                              QVariant(d.frameRate().denominator), QVariant(d.frameCount()),
                              QVariant(qlonglong(d.paperColor())), idValue(d.nextCelId()),
                              idValue(d.nextDrawingId()), idValue(d.nextLayerId()),
                              QVariant(QCoreApplication::applicationVersion())})
        q.addBindValue(v);
    if (!q.exec()) {
        failure = sqlError(q);
        return false;
    }

    QSqlQuery cel(db), drawing(db), layer(db), exposure(db), tile(db), mask(db), maskTile(db), clipped(db), trajectory(db), trajectoryParent(db), vectorStrokes(db), mouthChart(db), deformer(db), deformerPart(db), timeLayer(db), timePlace(db), modelLayer(db), modelFile(db), turning(db), tinted(db);
    turning.prepare(QStringLiteral("insert into turning_cels values (?, ?)"));
    timeLayer.prepare(QStringLiteral("insert into time_layers values (?, ?, ?, ?, ?)"));
    timePlace.prepare(QStringLiteral("insert into time_layer_places values (?, ?, ?)"));
    cel.prepare(QStringLiteral("insert into cels values (?, ?, ?, ?, ?, ?, ?)"));
    drawing.prepare(QStringLiteral("insert into drawings values (?, ?, ?)"));
    layer.prepare(QStringLiteral("insert into layers values (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    exposure.prepare(QStringLiteral("insert into exposures values (?, ?, ?, ?)"));
    tile.prepare(QStringLiteral("insert into tiles values (?, ?, ?, ?)"));
    mask.prepare(QStringLiteral("insert into masks values (?)"));
    maskTile.prepare(QStringLiteral("insert into masktiles values (?, ?, ?, ?)"));
    clipped.prepare(QStringLiteral("insert into clipped_layers values (?)"));
    tinted.prepare(QStringLiteral("insert into tinted_layers values (?, ?)"));
    trajectory.prepare(QStringLiteral("insert into trajectory_cels values (?)"));
    trajectoryParent.prepare(QStringLiteral("insert into trajectory_parents values (?, ?)"));
    mouthChart.prepare(QStringLiteral("insert into mouth_charts values (?)"));
    deformer.prepare(QStringLiteral("insert into deformer_cels values (?, ?, ?)"));
    deformerPart.prepare(QStringLiteral("insert into deformer_parts values (?, ?)"));
    modelLayer.prepare(QStringLiteral("insert into model_layers values (?, ?, ?, ?)"));
    modelFile.prepare(QStringLiteral("insert into model_layer_files values (?, ?, ?, ?)"));
    vectorStrokes.prepare(QStringLiteral("insert into vector_strokes values (?, ?)"));
    auto exec = [&](QSqlQuery &query, std::initializer_list<QVariant> values) {
        for (const QVariant &v : values)
            query.addBindValue(v);
        if (query.exec())
            return true;
        failure = sqlError(query);
        return false;
    };

    for (int i = 0; i < d.celCount(); ++i) {
        const doc::Cel &l = d.celAt(i);
        const doc::CelProperties &p = l.properties();
        if (!exec(cel, {idValue(l.id()), i, QString::fromStdString(p.name), p.visible, p.locked,
                          double(p.opacity), blendName(p.blend)}))
            return false;
        if (p.mouthChart && !exec(mouthChart, {idValue(l.id())}))
            return false;
        if (p.trajectory && !exec(trajectory, {idValue(l.id())}))
            return false;
        if (p.turnsWith != doc::kNoId && !exec(turning, {idValue(l.id()), idValue(p.turnsWith)}))
            return false;
        if (p.deformer != doc::DeformerKind::None
            && !exec(deformer, {idValue(l.id()), QString::fromLatin1(deformerKindName(p.deformer)), deformerToJson(l.deformer())}))
            return false;
        if (p.parent != doc::kNoId && !exec(trajectoryParent, {idValue(l.id()), idValue(p.parent)}))
            return false;
        if (p.parent != doc::kNoId && p.parentPart >= 0 && !exec(deformerPart, {idValue(l.id()), p.parentPart}))
            return false;
        std::set<doc::LayerId> timeWritten; // a time layer's pixels go once, with the first drawing that has it
        for (const auto &[id, dr] : l.drawings()) {
            if (!exec(drawing, {idValue(id), idValue(l.id()), QString::fromStdString(dr.name)}))
                return false;
            for (std::size_t position = 0; position < dr.layers.size(); ++position) {
                const doc::Layer &ly = dr.layers[position];
                if (const doc::TimeLayer *t = ly.time ? l.timeLayer(ly.id) : nullptr) {
                    if (timeWritten.count(ly.id)) {
                        if (!exec(timePlace, {idValue(ly.id), idValue(id), int(position)}))
                            return false;
                        continue;
                    }
                    timeWritten.insert(ly.id);
                    const int order = int(t - l.timeLayers().data());
                    if (!exec(timeLayer, {idValue(ly.id), idValue(l.id()), order,
                                          t->parent == doc::kNoId ? QVariant() : idValue(t->parent), t->parentPart}))
                        return false;
                    if (t->model) {
                        const doc::ModelRig &rig = t->model->model();
                        if (!exec(modelLayer, {idValue(ly.id), idValue(t->model->id()), jointsToJson(rig.joints),
                                               motionToJson(t->model->motion())}))
                            return false;
                        for (std::size_t k = 0; k < rig.sources().size(); ++k) {
                            const doc::ModelSource &source = *rig.sources()[k];
                            const QByteArray bytes(reinterpret_cast<const char *>(source.bytes.data()),
                                                   qsizetype(source.bytes.size()));
                            if (!exec(modelFile, {idValue(ly.id), int(k), QString::fromStdString(source.fileName), bytes}))
                                return false;
                        }
                    }
                }
                const doc::LayerProperties &lp = ly.properties;
                const bool perspective = ly.kind == doc::LayerKind::Perspective;
                if (!exec(layer, {idValue(ly.id), idValue(id), int(position), QString::fromStdString(lp.name),
                                  lp.visible, lp.locked, double(lp.opacity), blendName(lp.blend),
                                  perspective ? QStringLiteral("perspective")
                                  : ly.kind == doc::LayerKind::Vector ? QStringLiteral("vector")
                                  : ly.kind == doc::LayerKind::Model  ? QStringLiteral("model")
                                                                      : QStringLiteral("raster"),
                                  perspective ? gridToJson(lp.perspective) : QStringLiteral("")}))
                    return false;
                // The tiles are packed (the slow part: deflating them) on all the cores, a batch at a time,
                // and written in order.
                const std::vector<doc::TileCoord> coords = ly.image.tileCoords();
                std::vector<doc::TilePtr> tiles;
                tiles.reserve(coords.size());
                for (const doc::TileCoord &c : coords)
                    tiles.push_back(ly.image.tile(c));
                std::vector<QByteArray> packed(tiles.size());
                parallelFor(int(tiles.size()), [&](int k) {
                    if (tiles[std::size_t(k)])
                        packed[std::size_t(k)] = packTile(*tiles[std::size_t(k)]);
                });
                for (std::size_t n = 0; n < coords.size(); ++n)
                    if (tiles[n] && !exec(tile, {idValue(ly.id), coords[n].x, coords[n].y, packed[n]}))
                        return false;
                if (lp.clipped && !exec(clipped, {idValue(ly.id)}))
                    return false;
                if (lp.tinted && !exec(tinted, {idValue(ly.id), qlonglong(lp.tint)}))
                    return false;
                if (ly.kind == doc::LayerKind::Vector && !exec(vectorStrokes, {idValue(ly.id), strokesToJson(ly.strokes)}))
                    return false;
                if (ly.mask) { // its mask, the same way
                    if (!exec(mask, {idValue(ly.id)}))
                        return false;
                    for (const doc::TileCoord &c : ly.mask->tileCoords())
                        if (const doc::TilePtr t = ly.mask->tile(c);
                            t && !exec(maskTile, {idValue(ly.id), c.x, c.y, packTile(*t)}))
                            return false;
                }
            }
        }
        for (const doc::Exposure &e : l.timing().exposures())
            if (!exec(exposure, {idValue(l.id()), e.start, e.length, idValue(e.drawing)}))
                return false;
    }
    if (const auto &track = d.audio(); track && track->data) {
        QSqlQuery audio(db);
        audio.prepare(QStringLiteral("insert into audio values (?, ?, ?, ?, ?, ?, ?, ?)"));
        audio.addBindValue(QString::fromStdString(track->name));
        audio.addBindValue(QString::fromStdString(track->format));
        audio.addBindValue(track->offset);
        audio.addBindValue(double(track->volume));
        audio.addBindValue(track->muted);
        audio.addBindValue(track->duration);
        audio.addBindValue(QByteArray(reinterpret_cast<const char *>(track->data->data()), qsizetype(track->data->size())));
        audio.addBindValue(track->scrub);
        if (!audio.exec()) {
            failure = sqlError(audio);
            return false;
        }
    }
    for (int i = 0; i < d.celCount(); ++i) {
        const doc::Cel &celHere = d.celAt(i);
        if (celHere.motion().isEmpty() && !celHere.properties().trajectory)
            continue; // (a trajectory with no keys keeps where its circle stands)
        QSqlQuery motion(db);
        motion.prepare(QStringLiteral("insert into cel_motion values (?, ?)"));
        motion.addBindValue(qint64(celHere.id()));
        motion.addBindValue(motionToJson(celHere.motion()));
        if (!motion.exec()) {
            failure = sqlError(motion);
            return false;
        }
    }
    for (int i = 0; i < d.celCount(); ++i) {
        const doc::Cel &celHere = d.celAt(i);
        if (!celHere.blenderLink())
            continue;
        QSqlQuery link(db);
        link.prepare(QStringLiteral("insert into blender_links values (?, ?, ?, ?, ?)"));
        link.addBindValue(qint64(celHere.id()));
        link.addBindValue(QString::fromStdString(celHere.blenderLink()->path));
        link.addBindValue(QString::fromStdString(celHere.blenderLink()->scene));
        link.addBindValue(celHere.blenderLink()->startFrame);
        link.addBindValue(celHere.blenderLink()->percent);
        if (!link.exec()) {
            failure = sqlError(link);
            return false;
        }
    }
    for (const auto &[frame, name] : d.markers()) {
        QSqlQuery marker(db);
        marker.prepare(QStringLiteral("insert into markers values (?, ?)"));
        marker.addBindValue(frame);
        marker.addBindValue(QString::fromStdString(name));
        if (!marker.exec()) {
            failure = sqlError(marker);
            return false;
        }
    }
    if (d.camera()) {
        QSqlQuery camera(db);
        camera.prepare(QStringLiteral("insert into camera values (?)"));
        camera.addBindValue(cameraToJson(*d.camera()));
        if (!camera.exec()) {
            failure = sqlError(camera);
            return false;
        }
    }
    if (!d.compositing().nodes.empty() || d.compositingView().valid) {
        QSqlQuery graph(db);
        graph.prepare(QStringLiteral("insert into compositing values (?)"));
        graph.addBindValue(graphToJson(d.compositing(), d.compositingView()));
        if (!graph.exec()) {
            failure = sqlError(graph);
            return false;
        }
    }
    if (d.sceneStart() != 0) { // (a scene from the first frame is what a file without it has)
        QSqlQuery range(db);
        range.prepare(QStringLiteral("insert into play_range values (?, ?)"));
        range.addBindValue(d.sceneStart());
        range.addBindValue(QVariant()); // (the scene's end: the frame count)
        if (!range.exec()) {
            failure = sqlError(range);
            return false;
        }
    }
    if (d.firstFrameNumber() != 1) {
        QSqlQuery numbering(db);
        numbering.prepare(QStringLiteral("insert into frame_numbering values (?)"));
        numbering.addBindValue(d.firstFrameNumber());
        if (!numbering.exec()) {
            failure = sqlError(numbering);
            return false;
        }
    }
    if (const doc::Document::SymmetryAxes &axes = d.symmetryAxes(); axes.placed) {
        QSqlQuery symmetry(db);
        symmetry.prepare(QStringLiteral("insert into symmetry values (?, ?, ?)"));
        symmetry.addBindValue(axes.x);
        symmetry.addBindValue(axes.y);
        symmetry.addBindValue(axes.angle);
        if (!symmetry.exec()) {
            failure = sqlError(symmetry);
            return false;
        }
    }
    if (!db.commit()) {
        failure = db.lastError().text();
        return false;
    }
    return true;
}

std::unique_ptr<doc::Document> readDocument(QSqlDatabase &db, QString &failure)
{
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("pragma application_id")) || !q.next() || q.value(0).toLongLong() != kApplicationId) {
        failure = QObject::tr("This is not a Mothion project.");
        return nullptr;
    }
    if (!q.exec(QStringLiteral("pragma user_version")) || !q.next()) {
        failure = sqlError(q);
        return nullptr;
    }
    const int version = q.value(0).toInt();
    if (version > kProjectFormatVersion) {
        failure = QObject::tr("This project was saved by a newer version of Mothion (format %1).").arg(version);
        return nullptr;
    }
    const bool v1 = version < 2; // cels in "layers", tiles of drawings

    if (!q.exec(v1 ? QStringLiteral("select width, height, fps_numerator, fps_denominator, frame_count, paper_color,"
                                    " next_layer_id, next_drawing_id, 1 from document")
                   : QStringLiteral("select width, height, fps_numerator, fps_denominator, frame_count, paper_color,"
                                    " next_cel_id, next_drawing_id, next_layer_id from document"))
        || !q.next()) {
        failure = QObject::tr("The project has no document settings.");
        return nullptr;
    }
    const int width = q.value(0).toInt(), height = q.value(1).toInt();
    const doc::FrameRate rate{q.value(2).toInt(), q.value(3).toInt()};
    if (width <= 0 || height <= 0 || rate.numerator <= 0 || rate.denominator <= 0) {
        failure = QObject::tr("The project's canvas size or frame rate is not valid.");
        return nullptr;
    }
    auto d = std::make_unique<doc::Document>(width, height, rate);
    d->setFrameCount(q.value(4).toInt());
    d->setPaperColor(doc::Pixel(q.value(5).toLongLong()));
    const doc::CelId nextCel = idFrom(q.value(6));
    const doc::DrawingId nextDrawing = idFrom(q.value(7));
    const doc::LayerId nextLayer = idFrom(q.value(8));

    if (!q.exec(v1 ? QStringLiteral("select id, name, visible, locked, opacity, blend from layers order by position")
                   : QStringLiteral("select id, name, visible, locked, opacity, blend from cels order by position"))) {
        failure = sqlError(q);
        return nullptr;
    }
    while (q.next()) {
        doc::CelProperties p;
        p.name = q.value(1).toString().toStdString();
        p.visible = q.value(2).toBool();
        p.locked = q.value(3).toBool();
        p.opacity = std::clamp(q.value(4).toFloat(), 0.0f, 1.0f);
        p.blend = blendFromName(q.value(5).toString());
        d->insertCel(d->celCount(), std::make_unique<doc::Cel>(idFrom(q.value(0)), std::move(p)));
    }

    std::map<doc::DrawingId, doc::Drawing *> drawings;
    if (!q.exec(v1 ? QStringLiteral("select id, layer, name from drawings order by id")
                   : QStringLiteral("select id, cel, name from drawings order by id"))) {
        failure = sqlError(q);
        return nullptr;
    }
    while (q.next()) {
        doc::Cel *cel = d->cel(idFrom(q.value(1)));
        const doc::DrawingId id = idFrom(q.value(0));
        if (!cel || id == doc::kNoId || drawings.count(id))
            continue;
        drawings[id] = &cel->addDrawing({id, q.value(2).toString().toStdString(), {}});
    }

    // Tiles go to layers; a format 1 drawing gets one layer for its tiles,
    // with ids above every id the file uses (given out once all is read).
    std::map<doc::LayerId, doc::Layer *> layers;
    std::map<doc::DrawingId, doc::Layer *> v1Layers;
    if (v1) {
        for (auto &[id, drawing] : drawings)
            v1Layers[id] = &drawing->layers.emplace_back(doc::Layer{doc::kNoId, {"Layer 1"}, {}, doc::LayerKind::Raster, std::nullopt, {}});
    } else {
        const bool kinds = version >= 3; // before, all raster
        QString columns = QStringLiteral("id, drawing, name, visible, locked, opacity, blend");
        if (kinds)
            columns += QStringLiteral(", kind, perspective");
        if (!q.exec(QStringLiteral("select %1 from layers order by drawing, position").arg(columns))) {
            failure = sqlError(q);
            return nullptr;
        }
        while (q.next()) {
            const auto it = drawings.find(idFrom(q.value(1)));
            const doc::LayerId id = idFrom(q.value(0));
            if (it == drawings.end() || id == doc::kNoId || layers.count(id))
                continue;
            doc::LayerProperties p;
            p.name = q.value(2).toString().toStdString();
            p.visible = q.value(3).toBool();
            p.locked = q.value(4).toBool();
            p.opacity = std::clamp(q.value(5).toFloat(), 0.0f, 1.0f);
            p.blend = blendFromName(q.value(6).toString());
            doc::LayerKind kind = doc::LayerKind::Raster;
            if (kinds && q.value(7).toString() == QLatin1String("perspective")) {
                kind = doc::LayerKind::Perspective;
                p.perspective = gridFromJson(q.value(8).toString());
            } else if (kinds && q.value(7).toString() == QLatin1String("vector")) {
                kind = doc::LayerKind::Vector;
            } else if (kinds && q.value(7).toString() == QLatin1String("model")) {
                kind = doc::LayerKind::Model;
            }
            layers[id] = &it->second->layers.emplace_back(doc::Layer{id, std::move(p), {}, kind, std::nullopt, {}});
        }
        // Pointers into the layer vectors: taken again now that they are complete.
        layers.clear();
        for (auto &[id, drawing] : drawings)
            for (doc::Layer &layer : drawing->layers)
                layers[layer.id] = &layer;
    }

    if (!q.exec(v1 ? QStringLiteral("select drawing, x, y, pixels from tiles")
                   : QStringLiteral("select layer, x, y, pixels from tiles"))) {
        failure = sqlError(q);
        return nullptr;
    }
    // The tiles are unpacked (the slow part: inflating them) on all the cores, a batch of them at a time.
    struct PendingTile
    {
        doc::Layer *layer = nullptr;
        int x = 0, y = 0;
        QByteArray blob;
        std::shared_ptr<doc::Tile> tile;
    };
    const bool filtered = version >= 4;
    std::vector<PendingTile> batch;
    constexpr std::size_t kBatch = 2048;
    auto flush = [&]() {
        parallelFor(int(batch.size()), [&](int i) { batch[std::size_t(i)].tile = unpackTile(batch[std::size_t(i)].blob, filtered); });
        for (PendingTile &t : batch) {
            if (!t.tile) {
                failure = QObject::tr("The project's pixels are damaged.");
                return false;
            }
            t.layer->image.setTile({t.x, t.y}, std::move(t.tile));
        }
        batch.clear();
        return true;
    };
    while (q.next()) {
        doc::Layer *layer = nullptr;
        if (v1) {
            const auto it = v1Layers.find(idFrom(q.value(0)));
            layer = it == v1Layers.end() ? nullptr : it->second;
        } else {
            const auto it = layers.find(idFrom(q.value(0)));
            layer = it == layers.end() ? nullptr : it->second;
        }
        if (!layer)
            continue;
        batch.push_back({layer, q.value(1).toInt(), q.value(2).toInt(), q.value(3).toByteArray(), nullptr});
        if (batch.size() >= kBatch && !flush())
            return nullptr;
    }
    if (!flush())
        return nullptr;

    if (version >= 16 && q.exec(QStringLiteral("select layer, data from vector_strokes"))) {
        while (q.next())
            if (const auto it = layers.find(idFrom(q.value(0)));
                it != layers.end() && it->second->kind == doc::LayerKind::Vector)
                it->second->strokes = strokesFromJson(q.value(1).toString());
    }

    if (version >= 15 && q.exec(QStringLiteral("select cel, parent from trajectory_parents"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(idFrom(q.value(0)))) {
                doc::CelProperties properties = cel->properties();
                properties.parent = idFrom(q.value(1));
                cel->setProperties(std::move(properties));
            }
    }

    if (version >= 19 && q.exec(QStringLiteral("select cel from mouth_charts"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(idFrom(q.value(0)))) {
                doc::CelProperties properties = cel->properties();
                properties.mouthChart = true;
                cel->setProperties(std::move(properties));
            }
    }

    if (version >= 20 && q.exec(QStringLiteral("select cel, kind, data from deformer_cels"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(idFrom(q.value(0)))) {
                const doc::DeformerKind kind = deformerKindFrom(q.value(1).toString());
                if (kind == doc::DeformerKind::None)
                    continue; // a kind of a later version: left a plain cel
                doc::CelProperties properties = cel->properties();
                properties.deformer = kind;
                cel->setProperties(std::move(properties));
                cel->setDeformer(deformerFromJson(q.value(2).toString(), kind));
            }
    }

    // The files of 3D models: `table` has them in rows (file_name, model) for `owner`, in order.
    auto modelFiles = [&db](const QString &table, const QString &column, const QVariant &owner,
                            std::vector<std::shared_ptr<const doc::ModelSource>> &sources) {
        QSqlQuery files(db);
        files.prepare(QStringLiteral("select file_name, model from %1 where %2 = ? order by position").arg(table, column));
        files.addBindValue(owner);
        if (!files.exec())
            return;
        while (files.next()) {
            const QByteArray data = files.value(1).toByteArray();
            auto source = doc::makeModelSource(files.value(0).toString().toStdString(),
                                               std::vector<std::uint8_t>(data.begin(), data.end()));
            if (!source)
                break; // those before it are kept
            sources.push_back(std::move(source));
        }
    };
    // Formats 22 to 25 (and 21 on the branch they were made on): 3D model cels, made into cels with a 3D layer below.
    std::vector<std::pair<doc::CelId, doc::ModelRig>> modelCels;
    if (version >= 21 && version <= 25 && q.exec(QStringLiteral("select cel, file_name, model, joints from model_cels"))) {
        while (q.next()) {
            const QByteArray bytes = q.value(2).toByteArray();
            std::vector<std::shared_ptr<const doc::ModelSource>> sources{doc::makeModelSource(
                q.value(1).toString().toStdString(), std::vector<std::uint8_t>(bytes.begin(), bytes.end()))};
            if (version >= 25 && sources.front())
                modelFiles(QStringLiteral("added_models"), QStringLiteral("cel"), q.value(0), sources);
            doc::ModelRig rig;
            rig.setSources(std::move(sources));
            if (const auto *model = rig.model())
                rig.joints = jointsFromJson(q.value(3).toString(), model->nodes.size());
            modelCels.emplace_back(idFrom(q.value(0)), std::move(rig));
        }
    }

    // (A file of format 20 made before the table was may lack it.)
    if (version >= 20 && q.exec(QStringLiteral("select cel, part from deformer_parts"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(idFrom(q.value(0)))) {
                doc::CelProperties properties = cel->properties();
                properties.parentPart = std::max(-1, q.value(1).toInt());
                cel->setProperties(std::move(properties));
            }
    }

    if (version >= 14 && q.exec(QStringLiteral("select cel from trajectory_cels"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(doc::CelId(q.value(0).toLongLong()))) {
                doc::CelProperties properties = cel->properties();
                properties.trajectory = true;
                cel->setProperties(std::move(properties));
            }
    }

    if (version >= 24 && q.exec(QStringLiteral("select cel, trajectory from turning_cels"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(idFrom(q.value(0)))) {
                doc::CelProperties properties = cel->properties();
                properties.turnsWith = idFrom(q.value(1));
                cel->setProperties(std::move(properties));
            }
    }

    // (Format 23: it turned with the trajectory it followed.)
    if (version == 23 && q.exec(QStringLiteral("select cel from oriented_cels"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(idFrom(q.value(0))))
                if (const doc::Cel *trajectory = d->followedTrajectory(*cel)) {
                    doc::CelProperties properties = cel->properties();
                    properties.turnsWith = trajectory->id();
                    cel->setProperties(std::move(properties));
                }
    }

    if (version >= 13 && q.exec(QStringLiteral("select layer from clipped_layers"))) {
        while (q.next())
            if (const auto it = layers.find(idFrom(q.value(0))); it != layers.end())
                it->second->properties.clipped = true;
    }

    if (version >= 27 && q.exec(QStringLiteral("select layer, color from tinted_layers"))) {
        while (q.next())
            if (const auto it = layers.find(idFrom(q.value(0))); it != layers.end()) {
                it->second->properties.tinted = true;
                it->second->properties.tint = std::uint32_t(q.value(1).toLongLong());
            }
    }

    if (version >= 9) { // the masks
        if (!q.exec(QStringLiteral("select layer from masks"))) {
            failure = sqlError(q);
            return nullptr;
        }
        while (q.next()) {
            const auto it = layers.find(idFrom(q.value(0)));
            if (it != layers.end() && it->second->kind == doc::LayerKind::Raster)
                it->second->mask.emplace();
        }
        if (!q.exec(QStringLiteral("select layer, x, y, pixels from masktiles"))) {
            failure = sqlError(q);
            return nullptr;
        }
        while (q.next()) {
            const auto it = layers.find(idFrom(q.value(0)));
            if (it == layers.end() || !it->second->mask)
                continue;
            std::shared_ptr<doc::Tile> tile = unpackTile(q.value(3).toByteArray(), true);
            if (!tile) {
                failure = QObject::tr("The project's pixels are damaged.");
                return nullptr;
            }
            it->second->mask->setTile({q.value(1).toInt(), q.value(2).toInt()}, std::move(tile));
        }
    }

    if (!q.exec(v1 ? QStringLiteral("select layer, start, length, drawing from exposures order by layer, start")
                   : QStringLiteral("select cel, start, length, drawing from exposures order by cel, start"))) {
        failure = sqlError(q);
        return nullptr;
    }
    while (q.next()) {
        doc::Cel *cel = d->cel(idFrom(q.value(0)));
        const doc::DrawingId drawing = idFrom(q.value(3));
        const int start = q.value(1).toInt(), length = q.value(2).toInt();
        if (cel && cel->drawing(drawing) && start >= 0 && length >= 1)
            cel->timing().setExposure(start, length, drawing);
    }

    if (version >= 5 && q.exec(version >= 6 ? QStringLiteral("select name, format, offset, volume, muted, duration, data, scrub from audio")
                                            : QStringLiteral("select name, format, offset, volume, muted, duration, data, 1 from audio"))
        && q.next()) {
        doc::AudioTrack track;
        track.name = q.value(0).toString().toStdString();
        track.format = q.value(1).toString().toStdString();
        track.offset = q.value(2).toInt();
        track.volume = std::clamp(q.value(3).toFloat(), 0.0f, 1.0f);
        track.muted = q.value(4).toBool();
        track.duration = std::max(0.0, q.value(5).toDouble());
        const QByteArray bytes = q.value(6).toByteArray();
        track.data = std::make_shared<const std::vector<unsigned char>>(bytes.cbegin(), bytes.cend());
        track.scrub = q.value(7).toBool();
        d->setAudio(std::move(track));
    }

    std::set<doc::CelId> withMotion;
    if (version >= 11 && q.exec(QStringLiteral("select cel, data from cel_motion"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(doc::CelId(q.value(0).toLongLong()))) {
                cel->setMotion(motionFromJson(q.value(1).toString()));
                withMotion.insert(cel->id());
            }
    }

    // A trajectory with no keys was not in that table before: where its circle stands, the middle of the page as when it
    // is made.
    for (int i = 0; i < d->celCount(); ++i)
        if (doc::Cel &cel = d->celAt(i); cel.properties().trajectory && !withMotion.contains(cel.id())) {
            doc::CelMotion motion;
            motion.pivotX = d->width() / 2.0;
            motion.pivotY = d->height() / 2.0;
            cel.setMotion(std::move(motion));
        }

    if (version >= 12 && q.exec(QStringLiteral("select cel, path, scene, start, percent from blender_links"))) {
        while (q.next())
            if (doc::Cel *cel = d->cel(doc::CelId(q.value(0).toLongLong())))
                cel->setBlenderLink(doc::BlenderLink{q.value(1).toString().toStdString(), q.value(2).toString().toStdString(),
                                                     q.value(3).toInt(), std::clamp(q.value(4).toInt(), 1, 100)});
    }

    if (version >= 10 && q.exec(QStringLiteral("select frame, name from markers"))) {
        std::map<int, std::string> markers;
        while (q.next())
            if (q.value(0).toInt() >= 0)
                markers[q.value(0).toInt()] = q.value(1).toString().toStdString();
        d->setMarkers(std::move(markers));
    }

    // The scene's From and To. A file made before they were one with the scene's length may have a To of its own: then
    // it is where the scene ends.
    if (version >= 17 && q.exec(QStringLiteral("select first, last from play_range")) && q.next()) {
        if (!q.value(1).isNull())
            d->setFrameCount(std::max({q.value(1).toInt(), q.value(0).toInt(), 0}) + 1);
        d->setSceneStart(std::clamp(q.value(0).toInt(), 0, d->frameCount() - 1));
    }

    if (version >= 28 && q.exec(QStringLiteral("select first from frame_numbering")) && q.next())
        d->setFirstFrameNumber(q.value(0).toInt());

    if (version >= 18 && q.exec(QStringLiteral("select x, y, angle from symmetry")) && q.next())
        d->setSymmetryAxes({true, q.value(0).toDouble(), q.value(1).toDouble(), q.value(2).toDouble()});

    if (version >= 8 && q.exec(QStringLiteral("select data from camera")) && q.next())
        d->setCamera(cameraFromJson(q.value(0).toString()));

    if (version >= 7 && q.exec(QStringLiteral("select graph from compositing")) && q.next())
    {
        d->setCompositing(graphFromJson(q.value(0).toString()));
        d->setCompositingView(viewFromJson(q.value(0).toString()));
    }

    if (version >= 21 && q.exec(QStringLiteral("select layer, cel, parent, part from time_layers order by cel, position"))) {
        while (q.next()) {
            doc::Cel *cel = d->cel(idFrom(q.value(1)));
            const doc::LayerId id = idFrom(q.value(0));
            const auto it = layers.find(id);
            if (!cel || it == layers.end())
                continue;
            it->second->time = true;
            std::vector<doc::TimeLayer> times = cel->timeLayers();
            times.push_back({id, q.value(2).isNull() ? doc::kNoId : idFrom(q.value(2)), std::max(-1, q.value(3).toInt()), nullptr});
            cel->setTimeLayers(std::move(times));
        }
        // Its copies in the other drawings, each where it was (low places first, so that each lands where it was).
        std::vector<std::tuple<doc::LayerId, doc::DrawingId, int>> places;
        if (q.exec(QStringLiteral("select layer, drawing, position from time_layer_places order by drawing, position")))
            while (q.next())
                places.emplace_back(idFrom(q.value(0)), idFrom(q.value(1)), q.value(2).toInt());
        for (const auto &[id, drawingId, position] : places) {
            const auto layer = layers.find(id);
            const auto drawing = drawings.find(drawingId);
            if (layer == layers.end() || drawing == drawings.end() || drawing->second->layer(id))
                continue;
            doc::Layer copy = *layer->second;
            std::vector<doc::Layer> &stack = drawing->second->layers;
            stack.insert(stack.begin() + std::clamp(position, 0, int(stack.size())), std::move(copy));
            // (`layers` points into the drawings' vectors: those of the drawings grown are not used again here.)
        }
    }

    if (version >= 26 && q.exec(QStringLiteral("select layer, cel_id, joints, motion from model_layers"))) {
        while (q.next()) {
            const doc::LayerId id = idFrom(q.value(0));
            std::vector<std::shared_ptr<const doc::ModelSource>> sources;
            modelFiles(QStringLiteral("model_layer_files"), QStringLiteral("layer"), q.value(0), sources);
            for (int i = 0; i < d->celCount(); ++i) {
                doc::Cel &cel = d->celAt(i);
                std::vector<doc::TimeLayer> times = cel.timeLayers();
                for (doc::TimeLayer &t : times) {
                    if (t.id != id)
                        continue;
                    const doc::Layer *copy = layers.count(id) ? layers.at(id) : nullptr;
                    doc::CelProperties properties{copy ? copy->properties.name : std::string()};
                    properties.model3d = true;
                    t.model = std::make_shared<doc::Cel>(idFrom(q.value(1)), std::move(properties));
                    doc::ModelRig rig;
                    rig.setSources(sources);
                    if (const auto *model = rig.model())
                        rig.joints = jointsFromJson(q.value(2).toString(), model->nodes.size());
                    doc::Deformer rest;
                    rest.rest = doc::modelRestPose(rig);
                    t.model->setDeformer(std::move(rest));
                    t.model->setModel(std::move(rig));
                    t.model->setMotion(motionFromJson(q.value(3).toString()));
                    cel.setTimeLayers(times);
                    break;
                }
            }
        }
    }

    d->restoreIdCounters(nextCel, nextDrawing, nextLayer);
    // A 3D model cel of an older format: a cel of one drawing for the whole scene, with a 3D layer that has its models and
    // the keys of their pose. The cel keeps its other keys.
    for (auto &[celId, rig] : modelCels) {
        doc::Cel *cel = d->cel(celId);
        if (!cel)
            continue;
        doc::CelProperties properties{cel->properties().name};
        properties.model3d = true;
        auto model = std::make_shared<doc::Cel>(d->allocateCelId(), std::move(properties));
        doc::Deformer rest;
        rest.rest = doc::modelRestPose(rig);
        doc::CelMotion host = cel->motion(), pose;
        for (const doc::CelKey &key : cel->motion().keys(doc::Channel::Deform)) {
            doc::CelPose p = key.pose;
            // (A key from before format 25 does not say where the model stands: as at rest.)
            if (p.deform.size() < rest.rest.size())
                p.deform.insert(p.deform.end(), rest.rest.begin() + std::ptrdiff_t(p.deform.size()), rest.rest.end());
            pose.setKey(doc::Channel::Deform, key.frame, p, key.easing);
            host.removeKey(doc::Channel::Deform, key.frame);
        }
        model->setDeformer(std::move(rest));
        model->setModel(std::move(rig));
        model->setMotion(std::move(pose));
        cel->setMotion(std::move(host));
        doc::Layer layer{d->allocateLayerId(), {cel->properties().name}, {}, doc::LayerKind::Model, std::nullopt, {}};
        layer.time = true;
        const doc::LayerId layerId = layer.id;
        const doc::DrawingId drawing = d->allocateDrawingId();
        cel->addDrawing(doc::Drawing{drawing, "1", {std::move(layer)}});
        cel->timing().setExposure(0, d->frameCount(), drawing);
        std::vector<doc::TimeLayer> times = cel->timeLayers();
        times.push_back({layerId, doc::kNoId, -1, std::move(model)});
        cel->setTimeLayers(std::move(times));
    }
    for (auto &[id, layer] : v1Layers)
        layer->id = d->allocateLayerId();
    return d;
}

std::filesystem::path fsPath(const QString &path)
{
    return std::filesystem::path(path.toStdU16String());
}

} // namespace

bool saveProject(const doc::Document &document, const QString &path, QString *error)
{
    const QString temporary = path + QStringLiteral(".saving");
    QFile::remove(temporary);
    QString failure;
    {
        Connection connection;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection.name());
            db.setDatabaseName(temporary);
            if (!db.open())
                failure = db.lastError().text();
            else
                writeDocument(db, document, failure);
            db.close();
        }
    }
    if (failure.isEmpty()) {
        // Atomic on POSIX; on Windows a replacing MoveFileEx.
        std::error_code ec;
        std::filesystem::rename(fsPath(temporary), fsPath(path), ec);
        if (ec)
            failure = QString::fromStdString(ec.message());
    }
    if (!failure.isEmpty()) {
        QFile::remove(temporary);
        if (error)
            *error = QObject::tr("Cannot save %1: %2").arg(QFileInfo(path).fileName(), failure);
        return false;
    }
    return true;
}

std::unique_ptr<doc::Document> loadProject(const QString &path, QString *error)
{
    auto fail = [&](const QString &why) -> std::unique_ptr<doc::Document> {
        if (error)
            *error = QObject::tr("Cannot open %1: %2").arg(QFileInfo(path).fileName(), why);
        return nullptr;
    };
    if (!QFileInfo(path).isFile()) // SQLite would create it
        return fail(QObject::tr("the file does not exist."));

    std::unique_ptr<doc::Document> document;
    QString failure;
    {
        Connection connection;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection.name());
            db.setDatabaseName(path);
            db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
            if (!db.open())
                failure = db.lastError().text();
            else
                document = readDocument(db, failure);
            db.close();
        }
    }
    if (!document)
        return fail(failure);
    return document;
}

} // namespace mothion::io
