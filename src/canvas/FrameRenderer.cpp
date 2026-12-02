#include "canvas/FrameRenderer.h"

#include "canvas/BlendDraw.h"
#include "canvas/TileQt.h"
#include "canvas/ModelRenderer.h"
#include "core/deform/Field.h"
#include "core/deform/DeformRaster.h"
#include "canvas/VectorRender.h"
#include "canvas/VectorWarp.h"
#include "core/document/Blend.h"
#include "tools/ToolState.h"

#include <QPainter>
#include <QPainterPath>
#include <QPointer>

#include <QLineF>

#include <algorithm>
#include <optional>
#include <utility>

namespace mothion::canvas {

namespace {

bool shows(const doc::Layer &layer, bool guides)
{
    if (!layer.properties.visible || layer.properties.opacity <= 0.0f)
        return false;
    return layer.kind == doc::LayerKind::Perspective ? guides : !layer.image.isEmpty();
}

// A tile of a layer as it shows: through the layer's mask, where it has pixels. The mask is black and white: a pixel of
// it that is white (or not there) lets the layer through, a black one does not, a gray one lets that much through.
// Without a mask over the tile the tile's own memory is wrapped, not copied.
QImage maskedTile(const doc::Layer &layer, const doc::TileCoord &coord, const doc::Tile &tile)
{
    const doc::TilePtr mask = layer.mask ? layer.mask->tile(coord) : nullptr;
    if (!mask)
        return tileImage(tile);
    QImage out(doc::kTileSize, doc::kTileSize, QImage::Format_ARGB32_Premultiplied);
    auto *dst = reinterpret_cast<doc::Pixel *>(out.bits());
    for (int i = 0; i < doc::kTilePixels; ++i) {
        const doc::Pixel s = tile.pixels[std::size_t(i)];
        const doc::Pixel m = mask->pixels[std::size_t(i)];
        // The mask's pixel is premultiplied: its gray is (r, g, b) as they are, and what is not covered is white.
        const unsigned gray = (77u * ((m >> 16) & 0xff) + 150u * ((m >> 8) & 0xff) + 29u * (m & 0xff)) >> 8;
        const unsigned show = std::min(255u, 255u - (m >> 24) + gray);
        dst[i] = (((((s >> 24) * show + 127) / 255) << 24) | ((((s >> 16) & 0xff) * show + 127) / 255) << 16 |
                  ((((s >> 8) & 0xff) * show + 127) / 255) << 8 | ((s & 0xff) * show + 127) / 255);
    }
    return out;
}

// The tile as the layer shows it: through its mask, and in its color when the layer is tinted (the opacity of each pixel
// kept, whatever it was drawn in).
QImage layerTile(const doc::Layer &layer, const doc::TileCoord &coord, const doc::Tile &tile)
{
    QImage image = maskedTile(layer, coord, tile);
    if (!layer.properties.tinted || layer.kind == doc::LayerKind::Perspective)
        return image;
    const std::uint32_t tint = layer.properties.tint;
    const unsigned r = (tint >> 16) & 0xff, g = (tint >> 8) & 0xff, b = tint & 0xff;
    QImage out(doc::kTileSize, doc::kTileSize, QImage::Format_ARGB32_Premultiplied);
    auto *dst = reinterpret_cast<doc::Pixel *>(out.bits());
    const auto *src = reinterpret_cast<const doc::Pixel *>(image.constBits());
    for (int i = 0; i < doc::kTilePixels; ++i) {
        const unsigned a = src[i] >> 24;
        dst[i] = (a << 24) | (((r * a + 127) / 255) << 16) | (((g * a + 127) / 255) << 8) | ((b * a + 127) / 255);
    }
    return out;
}

// The modes QPainter lacks: the layer's tiles go over `target` pixel by pixel, inside `limit` (the target's pixel
// (0, 0) is the document's `origin`). The painter on the target is not touched.
void blendLayer(QImage &target, const QPoint &origin, const QRect &limit, const doc::Layer &layer,
                const std::vector<doc::TileCoord> &tiles, double opacity, doc::BlendMode blend)
{
    for (const doc::TileCoord &c : tiles) {
        const doc::TilePtr tile = layer.image.tile(c);
        if (!tile)
            continue;
        const QPoint corner = tileRect(c).topLeft() - origin;
        const QRect r = QRect(corner, tileRect(c).size()) & limit & target.rect();
        if (r.isEmpty())
            continue;
        const QImage pixels = layerTile(layer, c, *tile);
        for (int y = r.top(); y <= r.bottom(); ++y) {
            auto *dst = reinterpret_cast<doc::Pixel *>(target.scanLine(y)) + r.left();
            const auto *src = reinterpret_cast<const doc::Pixel *>(pixels.constScanLine(y - corner.y())) +
                              (r.left() - corner.x());
            doc::blendSpan(dst, src, r.width(), blend, float(opacity));
        }
    }
}

// An image (premultiplied, at `at` in `target`) over the target with a software blend mode, inside `limit`.
void blendImage(QImage &target, const QPoint &at, const QRect &limit, const QImage &image, double opacity,
                doc::BlendMode blend)
{
    const QRect r = QRect(at, image.size()) & limit & target.rect();
    for (int y = r.top(); y <= r.bottom(); ++y) {
        auto *dst = reinterpret_cast<doc::Pixel *>(target.scanLine(y)) + r.left();
        const auto *src = reinterpret_cast<const doc::Pixel *>(image.constScanLine(y - at.y())) + (r.left() - at.x());
        doc::blendSpan(dst, src, r.width(), blend, float(opacity));
    }
}

// The layer a clipped layer is clipped to: the first raster layer below it that is not clipped itself. -1 if the layer is
// not clipped or there is none (it then shows as any other).
int clipBase(const doc::Drawing &drawing, std::size_t index)
{
    if (!drawing.layers[index].properties.clipped)
        return -1;
    for (std::size_t below = index; below-- > 0;) {
        const doc::Layer &layer = drawing.layers[below];
        if (layer.kind != doc::LayerKind::Perspective && !layer.properties.clipped)
            return int(below);
    }
    return -1;
}

// The layer as it shows over the tiles (its pixels through its mask), alone on transparency, in `bounds`.
QImage layerImage(const doc::Layer &layer, const QRect &bounds, const std::vector<doc::TileCoord> &tiles)
{
    QImage image(bounds.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.translate(-bounds.topLeft());
    for (const doc::TileCoord &c : tiles)
        if (const doc::TilePtr tile = layer.image.tile(c))
            p.drawImage(tileRect(c).topLeft(), layerTile(layer, c, *tile));
    return image;
}

// Draws the layer (its tiles among `tiles`, or its grid) with its opacity and blend mode (clipped to `clipTo` when
// there is one). The painter paints on `target`, whose pixel (0, 0) is the
// document's `origin`; only `limit` (in target pixels) may change.
void drawLayer(QPainter &p, QImage &target, const QPoint &origin, const QRect &limit, const doc::Layer &layer,
               const std::vector<doc::TileCoord> &tiles, double opacity, doc::BlendMode blend,
               const doc::Layer *clipTo = nullptr)
{
    if (clipTo && layer.kind != doc::LayerKind::Perspective) {
        // Clipped: what the layer has over the pixels of the layer it is clipped to (their opacity), nothing else; then
        // that goes over the others with the layer's own opacity and blend mode.
        QRect bounds;
        for (const doc::TileCoord &c : tiles)
            bounds |= tileRect(c);
        if (bounds.isEmpty())
            return;
        QImage clipped = layerImage(layer, bounds, tiles);
        const QImage mask = layerImage(*clipTo, bounds, tiles);
        QPainter cp(&clipped);
        cp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        cp.drawImage(0, 0, mask);
        cp.end();
        if (doc::needsSoftwareBlend(blend)) {
            blendImage(target, bounds.topLeft() - origin, limit, clipped, opacity, blend);
        } else {
            p.setOpacity(opacity);
            p.setCompositionMode(compositionFor(blend));
            p.drawImage(bounds.topLeft(), clipped);
        }
        return;
    }
    if (layer.kind != doc::LayerKind::Perspective && doc::needsSoftwareBlend(blend)) {
        blendLayer(target, origin, limit, layer, tiles, opacity, blend);
        return;
    }
    p.setOpacity(opacity);
    p.setCompositionMode(compositionFor(blend));
    if (layer.kind == doc::LayerKind::Perspective) {
        paintPerspective(p, layer.properties.perspective);
        return;
    }
    for (const doc::TileCoord &c : tiles)
        if (const doc::TilePtr tile = layer.image.tile(c))
            p.drawImage(tileRect(c).topLeft(), layerTile(layer, c, *tile));
}

double lineWidth(const perspective::Grid &grid)
{
    return std::max(1.0, grid.frameWidth / 960.0); // 2 px on an HD sheet
}

// What the painter can still draw on, in its own coordinates: its clip, or
// else its whole device.
QRectF paintable(const QPainter &p)
{
    QRectF area;
    if (const QPaintDevice *device = p.device())
        area = p.transform().inverted().mapRect(QRectF(0, 0, device->width(), device->height()));
    if (p.hasClipping())
        area = area.isNull() ? p.clipBoundingRect() : area & p.clipBoundingRect();
    return area;
}

// The part of a→b inside `r` (Liang–Barsky), as the fractions [t0, t1] of
// it; nothing if it misses.
std::optional<std::pair<double, double>> clipped(const QPointF &a, const QPointF &b, const QRectF &r)
{
    double t0 = 0.0, t1 = 1.0;
    const QPointF d = b - a;
    const double p[4] = {-d.x(), d.x(), -d.y(), d.y()};
    const double q[4] = {a.x() - r.left(), r.right() - a.x(), a.y() - r.top(), r.bottom() - a.y()};
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0.0) {
            if (q[i] < 0.0)
                return std::nullopt;
            continue;
        }
        const double t = q[i] / p[i];
        if (p[i] < 0.0)
            t0 = std::max(t0, t);
        else
            t1 = std::min(t1, t);
        if (t0 > t1)
            return std::nullopt;
    }
    return std::pair{t0, t1};
}

} // namespace

void paintPerspective(QPainter &p, const perspective::Grid &grid)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor color = QColor::fromRgba(grid.color);
    const double width = lineWidth(grid);
    // Only the lines' parts that can show are drawn: an update of a few
    // pixels does not stroke the whole grid, nor dash the whole horizon.
    const QRectF area = paintable(p).adjusted(-4.0 * width, -4.0 * width, 4.0 * width, 4.0 * width);
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::FlatCap));
    for (const perspective::Segment &s : perspective::gridSegments(grid)) {
        const QPointF a(s.a.x, s.a.y), b(s.b.x, s.b.y);
        if (const auto t = clipped(a, b, area))
            p.drawLine(a + (b - a) * t->first, a + (b - a) * t->second);
    }
    if (grid.horizon && grid.fisheye > 0.0) {
        // A curve: one path, so the dashes run on along it.
        QPainterPath path;
        std::optional<QPointF> end;
        for (const perspective::Segment &s : perspective::horizonSegments(grid, grid.frameWidth * 4.0)) {
            const QPointF a(s.a.x, s.a.y), b(s.b.x, s.b.y);
            if (!clipped(a, b, area)) {
                end.reset();
                continue;
            }
            if (!end || *end != a)
                path.moveTo(a);
            path.lineTo(b);
            end = b;
        }
        p.setPen(QPen(color, width * 1.5, Qt::DashLine, Qt::FlatCap));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    } else if (grid.horizon)
        if (const auto h = perspective::horizonLine(grid, grid.frameWidth * 4.0)) {
            const QPointF a(h->a.x, h->a.y), b(h->b.x, h->b.y);
            if (const auto t = clipped(a, b, area)) {
                QPen pen(color, width * 1.5, Qt::DashLine, Qt::FlatCap);
                // The dashes where they would be on the whole line (offset in pen widths).
                pen.setDashOffset(t->first * QLineF(a, b).length() / pen.widthF());
                p.setPen(pen);
                p.drawLine(a + (b - a) * t->first, a + (b - a) * t->second);
            }
        }
    p.restore();
}

QRect drawingBounds(const doc::Drawing &drawing, bool guides)
{
    QRect bounds;
    for (const doc::Layer &layer : drawing.layers) {
        if (!shows(layer, guides))
            continue;
        if (layer.kind == doc::LayerKind::Perspective) {
            // Its lines, within reason around the plane (the horizon has no end).
            const perspective::Grid &g = layer.properties.perspective;
            QRectF lines;
            for (const perspective::Segment &s : perspective::gridSegments(g))
                lines |= QRectF(QPointF(s.a.x, s.a.y), QPointF(s.b.x, s.b.y)).normalized();
            if (g.horizon)
                for (const perspective::Segment &h : perspective::horizonSegments(g, g.frameWidth * 4.0))
                    lines |= QRectF(QPointF(h.a.x, h.a.y), QPointF(h.b.x, h.b.y)).normalized();
            const double reach = g.frameWidth * 4.0, pad = lineWidth(g) * 2.0;
            const QRectF limit(g.originX - reach, g.originY - reach, 2.0 * reach, 2.0 * reach);
            bounds |= lines.adjusted(-pad, -pad, pad, pad).intersected(limit).toAlignedRect();
            continue;
        }
        for (const doc::TileCoord &c : layer.image.tileCoords())
            bounds |= tileRect(c);
    }
    return bounds;
}

QImage composeDrawing(const doc::Drawing &drawing, const QRect &area, bool guides)
{
    QImage image(area.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    if (area.isEmpty())
        return image;
    QPainter p(&image);
    p.translate(-area.topLeft());
    const std::vector<doc::TileCoord> tiles = tilesIn(area);
    for (std::size_t i = 0; i < drawing.layers.size(); ++i) {
        const doc::Layer &layer = drawing.layers[i];
        if (!shows(layer, guides))
            continue;
        const doc::Layer *base = nullptr; // what it is clipped to
        if (const int b = clipBase(drawing, i); b >= 0) {
            base = &drawing.layers[std::size_t(b)];
            if (!base->properties.visible)
                continue; // a hidden layer hides what is clipped to it
        }
        drawLayer(p, image, area.topLeft(), image.rect(), layer, tiles, layer.properties.opacity, layer.properties.blend,
                  base);
    }
    return image;
}

QRect visibleBounds(const doc::Drawing &drawing, bool guides)
{
    const QRect tiles = drawingBounds(drawing, guides);
    if (tiles.isEmpty())
        return {};
    const QImage image = composeDrawing(drawing, tiles, guides);
    int left = image.width(), top = image.height(), right = -1, bottom = -1;
    for (int y = 0; y < image.height(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(line[x]) == 0)
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    return right < left ? QRect() : QRect(QPoint(left, top), QPoint(right, bottom)).translated(tiles.topLeft());
}

namespace {
// `image` bent by `field`: its pixels through a grid that the field moves.
doc::TiledImage bentImage(const doc::TiledImage &image, const deform::Field &field)
{
    const std::vector<doc::TileCoord> coords = image.tileCoords();
    if (coords.empty())
        return {};
    int x0 = coords.front().x, y0 = coords.front().y, x1 = x0, y1 = y0;
    for (const doc::TileCoord &c : coords) {
        x0 = std::min(x0, c.x), y0 = std::min(y0, c.y);
        x1 = std::max(x1, c.x), y1 = std::max(y1, c.y);
    }
    const int x = x0 * doc::kTileSize, y = y0 * doc::kTileSize;
    puppet::RasterImage source(x, y, (x1 - x0 + 1) * doc::kTileSize, (y1 - y0 + 1) * doc::kTileSize);
    image.read(x, y, source.width, source.height, source.pixels.data(), source.width);
    const puppet::RasterImage warped = deform::warpImage(source, [&field](deform::Vec2 p) { return field.map(p); });
    doc::TiledImage out;
    if (!warped.isEmpty())
        out.write(warped.x, warped.y, warped.width, warped.height, warped.pixels.data(), warped.width);
    return out;
}

// Whether two images hold the very same tiles.
bool sameTiles(const doc::TiledImage &a, const doc::TiledImage &b)
{
    if (a.tileCount() != b.tileCount())
        return false;
    for (const doc::TileCoord &c : a.tileCoords())
        if (a.tile(c) != b.tile(c))
            return false;
    return true;
}
} // namespace

namespace {
QPointer<const tools::ToolState> &defaultBrushes()
{
    static QPointer<const tools::ToolState> brushes;
    return brushes;
}
} // namespace

void FrameRenderer::setDefaultBrushes(const tools::ToolState *brushes)
{
    defaultBrushes() = brushes;
}

const FrameRenderer::Deformed *FrameRenderer::deformed(const doc::Document &doc, const doc::Cel &cel,
                                                       const doc::Drawing &drawing, int frame) const
{
    if (cel.id() == m_asDrawn || cel.id() == m_undeformed)
        return nullptr;
    const doc::Cel *deformer = doc.followedDeformer(cel);
    if (!deformer || deformer->deformer().isEmpty())
        return nullptr;
    const std::vector<double> pose = doc.deformPoseAt(*deformer, frame);
    Bent &bent = m_deformed[cel.id()];
    // The drawing as drawn: kept while its layers are the same (only the pose changes as the bones are turned).
    bool sameDrawing = bent.guides == m_guides && !bent.layers.empty() && bent.layers.size() == drawing.layers.size();
    for (std::size_t i = 0; sameDrawing && i < drawing.layers.size(); ++i) {
        const doc::Layer &l = drawing.layers[i];
        const Bent::Source &k = bent.layers[i];
        sameDrawing = k.properties == l.properties && k.kind == l.kind && sameTiles(k.image, l.image)
                      && k.mask.has_value() == l.mask.has_value() && (!l.mask || sameTiles(*k.mask, *l.mask));
    }
    if (sameDrawing && bent.pose == pose && bent.deformer == deformer->deformer())
        return bent.result.image.isNull() ? nullptr : &bent.result;
    if (!sameDrawing) {
        bent.layers.clear();
        for (const doc::Layer &l : drawing.layers)
            bent.layers.push_back({l.properties, l.kind, l.image, l.mask});
        bent.guides = m_guides;
        const QRect bounds = drawingBounds(drawing, m_guides);
        bent.source = bounds.isEmpty() ? puppet::RasterImage()
                                       : puppet::RasterImage(bounds.x(), bounds.y(), bounds.width(), bounds.height());
        if (!bounds.isEmpty()) {
            const QImage content = composeDrawing(drawing, bounds, m_guides);
            for (int y = 0; y < bounds.height(); ++y) {
                const auto *row = reinterpret_cast<const std::uint32_t *>(content.constScanLine(y));
                std::copy(row, row + bounds.width(), bent.source.pixels.begin() + std::ptrdiff_t(y) * bounds.width());
            }
        }
    }
    bent.deformer = deformer->deformer();
    bent.pose = pose;
    Deformed &out = bent.result;
    out = Deformed{};
    const std::unique_ptr<deform::Field> field = deform::makeField(deformer->properties().deformer, deformer->deformer(), pose);
    if (!field || field->isIdentity() || bent.source.isEmpty())
        return nullptr;
    const tools::ToolState *brushes = m_brushes ? m_brushes : defaultBrushes().data();
    const bool strokes = brushes && std::any_of(drawing.layers.begin(), drawing.layers.end(), [this](const doc::Layer &l) {
                             return l.kind == doc::LayerKind::Vector && !l.strokes.empty() && shows(l, m_guides);
                         });
    if (strokes) {
        // Layer by layer: the strokes drawn again bent, the pixels of the others bent; then composed as they are.
        doc::Drawing shaped = drawing;
        for (doc::Layer &l : shaped.layers) {
            if (!shows(l, m_guides) || l.kind == doc::LayerKind::Perspective)
                continue;
            if (l.kind == doc::LayerKind::Vector) {
                l.image = doc::TiledImage();
                drawStrokes(l.image, warpedStrokes(l.strokes, *field), *brushes, {});
            } else {
                l.image = bentImage(l.image, *field);
            }
            if (l.mask)
                l.mask = bentImage(*l.mask, *field);
        }
        const QRect rect = drawingBounds(shaped, m_guides);
        if (rect.isEmpty())
            return nullptr;
        out.rect = rect;
        out.image = composeDrawing(shaped, rect, m_guides);
        return &out;
    }
    const puppet::RasterImage warped = deform::warpImage(bent.source, [&field](deform::Vec2 p) { return field->map(p); });
    if (warped.isEmpty())
        return nullptr;
    out.rect = QRect(warped.x, warped.y, warped.width, warped.height);
    out.image = QImage(warped.width, warped.height, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < warped.height; ++y)
        std::copy(warped.pixels.begin() + std::ptrdiff_t(y) * warped.width,
                  warped.pixels.begin() + std::ptrdiff_t(y + 1) * warped.width,
                  reinterpret_cast<std::uint32_t *>(out.image.scanLine(y)));
    return &out;
}

void FrameRenderer::renderAll(const doc::Document &doc, int frame)
{
    const QRect page(0, 0, doc.width(), doc.height());
    if (m_area != page || m_step != 1) {
        m_area = page;
        m_step = 1;
        m_image = QImage(page.size(), QImage::Format_ARGB32_Premultiplied);
    }
    render(doc, frame, m_area);
}

namespace {

// `r` grown out to whole steps.
QRect onSteps(const QRect &r, int step)
{
    if (step <= 1 || r.isEmpty())
        return r;
    auto down = [step](int v) { return v >= 0 ? v / step * step : -((-v + step - 1) / step) * step; };
    const int left = down(r.left()), top = down(r.top());
    const int right = down(r.right()) + step, bottom = down(r.bottom()) + step;
    return QRect(QPoint(left, top), QPoint(right - 1, bottom - 1));
}

} // namespace

void FrameRenderer::setArea(const doc::Document &doc, int frame, const QRect &wanted, int step, bool keep)
{
    step = std::max(1, step);
    const QRect area = onSteps(wanted, step);
    if (area == m_area && step == m_step) {
        if (!keep)
            render(doc, frame, area);
        return;
    }
    QImage image(area.size() / step, QImage::Format_ARGB32_Premultiplied);
    QRect kept;
    if (keep && step == m_step && !m_image.isNull()) {
        kept = area & m_area;
        if (!kept.isEmpty()) {
            QPainter p(&image);
            p.setCompositionMode(QPainter::CompositionMode_Source);
            p.drawImage((kept.topLeft() - area.topLeft()) / step, m_image,
                        QRect((kept.topLeft() - m_area.topLeft()) / step, kept.size() / step));
        }
    }
    m_image = std::move(image);
    m_area = area;
    m_step = step;
    if (kept.isEmpty()) {
        render(doc, frame, area);
        return;
    }
    // What was not there before: the bands above, below, left and right of what is kept.
    render(doc, frame, QRect(QPoint(area.left(), area.top()), QPoint(area.right(), kept.top() - 1)));
    render(doc, frame, QRect(QPoint(area.left(), kept.bottom() + 1), QPoint(area.right(), area.bottom())));
    render(doc, frame, QRect(QPoint(area.left(), kept.top()), QPoint(kept.left() - 1, kept.bottom())));
    render(doc, frame, QRect(QPoint(kept.right() + 1, kept.top()), QPoint(area.right(), kept.bottom())));
}

void FrameRenderer::render(const doc::Document &doc, int frame, const QRect &rect)
{
    const QRect area = onSteps(rect & m_area, m_step);
    if (area.isEmpty())
        return;
    if (m_step == 1) {
        compose(m_image, m_area.topLeft(), doc, frame, area);
        return;
    }
    // Zoomed out: drawn a pixel for a pixel a piece at a time, each piece made smaller into the image; a piece with nothing
    // drawn on it is only the paper.
    const QRect content = contentBounds(doc, frame);
    const int piece = std::max(1024, m_step * 64);
    QImage full;
    QPainter out(&m_image);
    out.setCompositionMode(QPainter::CompositionMode_Source);
    out.setRenderHint(QPainter::SmoothPixmapTransform);
    for (int y = area.top(); y <= area.bottom(); y += piece) {
        for (int x = area.left(); x <= area.right(); x += piece) {
            const QRect part = QRect(x, y, piece, piece) & area;
            if (!part.intersects(content)) {
                out.fillRect(QRectF(QPointF(part.topLeft() - m_area.topLeft()) / m_step, QSizeF(part.size()) / m_step),
                             m_paper ? QColor::fromRgba(doc.paperColor()) : QColor(Qt::transparent));
                continue;
            }
            if (full.size() != part.size())
                full = QImage(part.size(), QImage::Format_ARGB32_Premultiplied);
            compose(full, part.topLeft(), doc, frame, part);
            out.drawImage(QRectF(QPointF(part.topLeft() - m_area.topLeft()) / m_step, QSizeF(part.size()) / m_step), full);
        }
    }
}

const doc::Drawing *FrameRenderer::drawingOf(const doc::Document &doc, const doc::Cel &cel, int frame) const
{
    const doc::Drawing *drawing = cel.drawingAt(frame);
    if (m_shownDrawing != doc::kNoId && cel.id() == m_shownCel)
        if (const doc::Drawing *shown = cel.drawing(m_shownDrawing))
            drawing = shown;
    return drawing ? timeMoved(doc, cel, *drawing, frame) : nullptr;
}

const doc::Drawing *FrameRenderer::timeMoved(const doc::Document &doc, const doc::Cel &cel, const doc::Drawing &drawing,
                                             int frame) const
{
    const bool models = std::any_of(cel.timeLayers().begin(), cel.timeLayers().end(),
                                    [](const doc::TimeLayer &t) { return t.model != nullptr; });
    if (cel.timeLayers().empty() || (cel.id() == m_asDrawn && !models))
        return &drawing;
    std::vector<Moved::How> hows;
    for (const doc::TimeLayer &t : cel.timeLayers()) {
        if ((t.parent == doc::kNoId && !t.model) || !drawing.layer(t.id))
            continue;
        const doc::Cel own = doc::Document::timeLayerAsCel(cel, t);
        const bool still = cel.id() == m_asDrawn; // shown as drawn: not moved (a 3D layer is still drawn)
        Moved::How how;
        how.layer = t.id;
        how.matrix = still ? doc::Matrix2x3{} : doc.followMatrix(own, frame);
        if (t.model && !t.model->model().isEmpty()) {
            how.rig = t.model->model();
            how.modelPose = doc.deformPoseAt(*t.model, frame);
            how.modelCel = t.model->id();
        }
        const doc::Cel *deformer = still || cel.id() == m_undeformed ? nullptr : doc.followedDeformer(own);
        if (deformer && !deformer->deformer().isEmpty()) {
            how.kind = deformer->properties().deformer;
            how.deformer = deformer->deformer();
            how.pose = doc.deformPoseAt(*deformer, frame);
        }
        if (!how.matrix.isIdentity() || how.kind != doc::DeformerKind::None || how.modelCel != doc::kNoId)
            hows.push_back(std::move(how));
    }
    if (hows.empty())
        return &drawing;
    Moved &moved = m_moved[cel.id()];
    bool same = moved.drawing == drawing.id && moved.hows == hows && moved.brushes == (m_brushes != nullptr)
                && moved.sources.size() == drawing.layers.size() && moved.order.size() == drawing.layers.size();
    for (std::size_t i = 0; same && i < drawing.layers.size(); ++i) {
        const doc::Layer &l = drawing.layers[i];
        // (Layers of no pixels, a 3D layer's, would not tell their order or their settings from the tiles.)
        same = moved.order[i] == l.id && moved.properties[i] == l.properties && sameTiles(moved.sources[i], l.image) && moved.masks[i].has_value() == l.mask.has_value()
               && (!l.mask || sameTiles(*moved.masks[i], *l.mask));
    }
    if (same)
        return &moved.result;
    moved.drawing = drawing.id;
    moved.hows = hows;
    moved.brushes = m_brushes != nullptr;
    moved.sources.clear();
    moved.masks.clear();
    moved.order.clear();
    moved.properties.clear();
    for (const doc::Layer &l : drawing.layers) {
        moved.order.push_back(l.id);
        moved.properties.push_back(l.properties);
        moved.sources.push_back(l.image);
        moved.masks.push_back(l.mask);
    }
    moved.result = drawing;
    for (const Moved::How &how : hows) {
        doc::Layer *layer = moved.result.layer(how.layer);
        if (!layer)
            continue;
        if (how.modelCel != doc::kNoId) { // a 3D layer: its models drawn on the page
            layer->image = doc::TiledImage();
            if (const doc::Cel *own = doc.cel(how.modelCel))
                if (const Deformed *shot = modelImage(doc, *own, frame))
                    layer->image.write(shot->rect.x(), shot->rect.y(), shot->rect.width(), shot->rect.height(),
                                       reinterpret_cast<const doc::Pixel *>(shot->image.constBits()),
                                       shot->image.bytesPerLine() / 4);
            if (how.matrix.isIdentity() && how.kind == doc::DeformerKind::None)
                continue;
        }
        const std::unique_ptr<deform::Field> field =
            how.kind == doc::DeformerKind::None ? nullptr : deform::makeField(how.kind, how.deformer, how.pose);
        const doc::Matrix2x3 m = how.matrix;
        // Bent by its deformer, then moved by its trajectory (as a cel is).
        auto map = [&](deform::Vec2 p) {
            if (field)
                p = field->map(p);
            double x = 0, y = 0;
            m.map(p.x, p.y, x, y);
            return deform::Vec2{x, y};
        };
        auto warp = [&](const doc::TiledImage &image) {
            const std::vector<doc::TileCoord> coords = image.tileCoords();
            if (coords.empty())
                return doc::TiledImage();
            int x0 = coords.front().x, y0 = coords.front().y, x1 = x0, y1 = y0;
            for (const doc::TileCoord &c : coords) {
                x0 = std::min(x0, c.x), y0 = std::min(y0, c.y);
                x1 = std::max(x1, c.x), y1 = std::max(y1, c.y);
            }
            const int x = x0 * doc::kTileSize, y = y0 * doc::kTileSize;
            puppet::RasterImage source(x, y, (x1 - x0 + 1) * doc::kTileSize, (y1 - y0 + 1) * doc::kTileSize);
            image.read(x, y, source.width, source.height, source.pixels.data(), source.width);
            const puppet::RasterImage warped = deform::warpImage(source, map);
            doc::TiledImage out;
            if (!warped.isEmpty())
                out.write(warped.x, warped.y, warped.width, warped.height, warped.pixels.data(), warped.width);
            return out;
        };
        if (layer->kind == doc::LayerKind::Vector && m_brushes && !layer->strokes.empty()) {
            // Stroke by stroke: the lines drawn again where they went, as wide as the move makes them.
            const deform::Field::Linear turn{m.a, m.c, m.b, m.d};
            const PointMap strokeMap = [&](puppet::Vec2 p, deform::Field::Linear &linear) {
                deform::Field::Linear bend;
                if (field)
                    bend = field->linearAt(p);
                linear = {turn.a * bend.a + turn.b * bend.c, turn.a * bend.b + turn.b * bend.d,
                          turn.c * bend.a + turn.d * bend.c, turn.c * bend.b + turn.d * bend.d};
                return map(p);
            };
            layer->image = doc::TiledImage();
            drawStrokes(layer->image, warpedStrokes(layer->strokes, strokeMap), *m_brushes, {});
        } else if (layer->kind != doc::LayerKind::Perspective) {
            layer->image = warp(layer->image);
        }
        if (layer->mask)
            layer->mask = warp(*layer->mask);
    }
    return &moved.result;
}

const FrameRenderer::Deformed *FrameRenderer::modelImage(const doc::Document &doc, const doc::Cel &cel, int frame) const
{
    if (!cel.properties().model3d || cel.model().isEmpty())
        return nullptr;
    const std::vector<double> pose = doc.deformPoseAt(cel, frame);
    const QSize size(doc.width(), doc.height());
    ModelShot &shot = m_models[cel.id()];
    if (shot.rig == cel.model() && shot.pose == pose && shot.size == size)
        return shot.empty ? nullptr : &shot.result;
    shot.rig = cel.model();
    shot.pose = pose;
    shot.size = size;
    const QImage page = renderModel(cel.model(), pose, size);
    // Only what it covers: the rows and columns with something drawn.
    int left = page.width(), right = -1, top = page.height(), bottom = -1;
    for (int y = 0; y < page.height(); ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(page.constScanLine(y));
        for (int x = 0; x < page.width(); ++x)
            if (qAlpha(row[x]) != 0) {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
    }
    shot.empty = right < 0;
    if (shot.empty) {
        shot.result = {};
        return nullptr;
    }
    const QRect covered(QPoint(left, top), QPoint(right, bottom));
    shot.result = {page.copy(covered), covered};
    return &shot.result;
}

QRect FrameRenderer::contentBounds(const doc::Document &doc, int frame) const
{
    QRect bounds;
    for (int i = 0; i < doc.celCount(); ++i) {
        const doc::Cel &cel = doc.celAt(i);
        if ((m_only != doc::kNoId && cel.id() != m_only) || cel.properties().drawsNothing() || !cel.properties().visible)
            continue;
        const doc::Drawing *drawing = drawingOf(doc, cel, frame);
        if (!drawing)
            continue;
        const Deformed *bent = deformed(doc, cel, *drawing, frame);
        const QRect own = bent ? bent->rect : drawingBounds(*drawing, m_guides);
        if (own.isEmpty())
            continue;
        const bool animated = !cel.motion().isEmpty() && cel.id() != m_asDrawn;
        const doc::CelPose pose = animated ? cel.motion().poseAt(frame) : doc::CelPose{};
        const doc::Matrix2x3 follow = cel.id() != m_asDrawn ? doc.followMatrix(cel, frame) : doc::Matrix2x3{};
        const doc::Matrix2x3 m = pose.matrix(cel.motion().pivotX, cel.motion().pivotY).then(follow);
        bounds |= QTransform(m.a, m.b, m.c, m.d, m.e, m.f).mapRect(QRectF(own)).toAlignedRect().adjusted(-3, -3, 3, 3);
    }
    return bounds;
}

void FrameRenderer::compose(QImage &target, const QPoint &origin, const doc::Document &doc, int frame,
                            const QRect &rect) const
{
    const QRect area = rect & QRect(origin, target.size());
    if (area.isEmpty())
        return;

    QPainter p(&target);
    p.translate(-origin);
    p.setClipRect(area);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(area, m_paper ? QColor::fromRgba(doc.paperColor()) : QColor(Qt::transparent));
    const QRect limit = area.translated(-origin); // in the target's pixels

    for (int i = 0; i < doc.celCount(); ++i) {
        const doc::Cel &cel = doc.celAt(i);
        if (m_only != doc::kNoId && cel.id() != m_only)
            continue;
        if (cel.properties().drawsNothing())
            continue; // not drawn: it only moves or bends what follows it
        const doc::CelProperties &props = cel.properties();
        const doc::Drawing *drawing = drawingOf(doc, cel, frame);
        // What the animation does to the cel on this frame (nothing for a cel with no keys, or one shown as drawn).
        const bool animated = !cel.motion().isEmpty() && cel.id() != m_asDrawn;
        const doc::CelPose pose = animated ? cel.motion().poseAt(frame) : doc::CelPose{};
        // On top of its own pose, what the trajectory it follows does (shown as drawn, it is not moved by it either).
        const doc::Matrix2x3 follow = cel.id() != m_asDrawn ? doc.followMatrix(cel, frame) : doc::Matrix2x3{};
        const float opacity = props.opacity * float(pose.opacity);
        if (!props.visible || opacity <= 0.0f || !drawing)
            continue;
        const doc::Layer *only = nullptr; // the one layer shown, if there is just one
        int shown = 0;
        if (drawing)
            for (const doc::Layer &layer : drawing->layers)
                if (shows(layer, m_guides)) {
                    only = &layer;
                    ++shown;
                }
        if (shown == 0)
            continue;
        const Deformed *bent = deformed(doc, cel, *drawing, frame);
        if (bent || (animated && !pose.movesNothing()) || !follow.isIdentity()) {
            // Moved as one piece: what its layers show together (bent by its deformation cel), read through the pose into
            // this area.
            const doc::Matrix2x3 m = pose.matrix(cel.motion().pivotX, cel.motion().pivotY).then(follow);
            const QTransform forward(m.a, m.b, m.c, m.d, m.e, m.f);
            bool invertible = false;
            const QTransform back = forward.inverted(&invertible);
            if (!invertible)
                continue;
            const QRect source = back.mapRect(QRectF(area)).toAlignedRect().adjusted(-3, -3, 3, 3)
                                 & (bent ? bent->rect : drawingBounds(*drawing, m_guides));
            if (source.isEmpty())
                continue;
            // Only where it lands (not all of the area: the canvas has no end, and a piece is often small on it).
            const QRect dest = forward.mapRect(QRectF(source)).toAlignedRect().adjusted(-2, -2, 2, 2) & area;
            if (dest.isEmpty())
                continue;
            const QImage content = bent ? bent->image.copy(source.translated(-bent->rect.topLeft()))
                                        : composeDrawing(*drawing, source, m_guides);
            QImage moved;
            const QTransform toArea = forward * QTransform::fromTranslate(-dest.x(), -dest.y());
            if (m_filter == ResampleFilter::Bilinear || m_filter == ResampleFilter::Nearest) {
                moved = QImage(dest.size(), QImage::Format_ARGB32_Premultiplied);
                moved.fill(Qt::transparent);
                QPainter mp(&moved);
                mp.setRenderHint(QPainter::SmoothPixmapTransform, m_filter != ResampleFilter::Nearest);
                mp.setTransform(toArea);
                mp.drawImage(source.topLeft(), content);
            } else {
                moved = resampleTransformed(content, QTransform::fromTranslate(source.x(), source.y()) * toArea,
                                            dest.size(), m_filter);
            }
            if (doc::needsSoftwareBlend(props.blend)) {
                blendImage(target, dest.topLeft() - origin, limit, moved, opacity, props.blend);
            } else {
                p.setOpacity(opacity);
                p.setCompositionMode(compositionFor(props.blend));
                p.drawImage(dest.topLeft(), moved);
            }
            continue;
        }
        // Only where the drawing has pixels: what is not there leaves what is below as it is.
        const QRect cover = area & drawingBounds(*drawing, m_guides);
        if (cover.isEmpty())
            continue;
        if (shown == 1 && only->properties.blend == doc::BlendMode::Normal && !only->properties.clipped) {
            // A lone normal layer over transparency is itself: no folder needed.
            drawLayer(p, target, origin, limit, *only, tilesIn(cover), opacity * only->properties.opacity, props.blend);
            continue;
        }
        if (doc::needsSoftwareBlend(props.blend)) {
            blendImage(target, cover.topLeft() - origin, limit, composeDrawing(*drawing, cover, m_guides), opacity,
                       props.blend);
            continue;
        }
        p.setOpacity(opacity);
        p.setCompositionMode(compositionFor(props.blend));
        p.drawImage(cover.topLeft(), composeDrawing(*drawing, cover, m_guides));
    }
}

} // namespace mothion::canvas
