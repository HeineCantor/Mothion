#include "canvas/VectorRender.h"

#include "canvas/DabStamper.h"
#include "canvas/StrokeSession.h"
#include "core/brush/DabGenerator.h"
#include "tools/ToolState.h"

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <numbers>

namespace mothion::canvas {

doc::VectorStroke transformedStroke(const doc::VectorStroke &stroke, const QTransform &transform)
{
    doc::VectorStroke out = stroke;
    const double scale = std::sqrt(std::abs(transform.determinant()));
    out.size = stroke.size * scale;
    for (brush::BrushInput &in : out.points) {
        const QPointF at = transform.map(QPointF(in.x, in.y));
        in.x = at.x();
        in.y = at.y();
        // The direction of travel goes through the linear part: it turns with a rotation and is mirrored by a flip.
        const double angle = in.direction * std::numbers::pi / 180.0;
        const double c = std::cos(angle), s = std::sin(angle);
        in.direction = std::atan2(transform.m12() * c + transform.m22() * s, transform.m11() * c + transform.m21() * s)
                       * 180.0 / std::numbers::pi;
    }
    return out;
}

SplitStroke splitStrokeByMask(const doc::VectorStroke &stroke, const SelectionMask &mask, const QPainterPath &outline)
{
    SplitStroke out;
    if (stroke.points.empty())
        return out;
    auto in = [&](const brush::BrushInput &p) {
        return mask.at(int(std::floor(p.x)), int(std::floor(p.y))) >= 128;
    };
    if (stroke.fill) {
        if (outline.isEmpty()) { // not cut: it goes with the selection only when it lies wholly in it
            (std::all_of(stroke.points.begin(), stroke.points.end(), in) ? out.inside : out.outside).push_back(stroke);
            return out;
        }
        const QPainterPath shape = fillPath(stroke);
        const QPainterPath inside = shape.intersected(outline), outside = shape.subtracted(outline);
        if (!inside.isEmpty())
            out.inside.push_back(outside.isEmpty() ? stroke : fillShaped(stroke, inside));
        if (!outside.isEmpty())
            out.outside.push_back(inside.isEmpty() ? stroke : fillShaped(stroke, outside));
        return out;
    }
    std::vector<brush::BrushInput> run;
    bool runIn = in(stroke.points.front());
    std::vector<std::pair<bool, std::vector<brush::BrushInput>>> runs; // inside or not, and its points
    auto flush = [&] {
        if (run.empty())
            return;
        runs.emplace_back(runIn, std::move(run));
        run.clear();
    };
    run.push_back(stroke.points.front());
    for (std::size_t i = 1; i < stroke.points.size(); ++i) {
        const brush::BrushInput &a = stroke.points[i - 1], &b = stroke.points[i];
        const bool bIn = in(b);
        if (bIn != runIn) {
            // Where the segment crosses the outline: `lo` is still on a's side, `hi` on b's.
            double lo = 0.0, hi = 1.0;
            for (int step = 0; step < 12; ++step) {
                const double mid = (lo + hi) / 2.0;
                if (in(brush::DabGenerator::interpolate(a, b, mid)) == runIn)
                    lo = mid;
                else
                    hi = mid;
            }
            run.push_back(brush::DabGenerator::interpolate(a, b, lo));
            const brush::BrushInput start = brush::DabGenerator::interpolate(a, b, hi);
            flush();
            runIn = bIn;
            run.push_back(start);
        }
        run.push_back(b);
    }
    flush();
    // A loop that is cut: the run that ends it goes on into the one that starts it (they meet at the joint). Whole on
    // one side, it stays a loop.
    const bool cut = runs.size() > 1;
    if (stroke.closed && cut && runs.front().first == runs.back().first) {
        std::vector<brush::BrushInput> &last = runs.back().second;
        last.insert(last.end(), runs.front().second.begin() + 1, runs.front().second.end());
        runs.erase(runs.begin());
    }
    for (auto &[inside, points] : runs) {
        doc::VectorStroke piece = stroke;
        piece.closed = stroke.closed && !cut;
        piece.points = std::move(points);
        (inside ? out.inside : out.outside).push_back(std::move(piece));
    }
    return out;
}

std::vector<std::vector<QPointF>> fillOutlines(const doc::VectorStroke &fill)
{
    std::vector<std::vector<QPointF>> out;
    std::size_t next = 0; // index into fill.outlines
    for (std::size_t i = 0; i < fill.points.size(); ++i) {
        if (out.empty() || (next < fill.outlines.size() && int(i) == fill.outlines[next])) {
            if (!out.empty())
                ++next;
            out.emplace_back();
        }
        out.back().emplace_back(fill.points[i].x, fill.points[i].y);
    }
    return out;
}

doc::VectorStroke makeFill(const std::vector<std::vector<QPointF>> &outlines, std::uint32_t color, double opacity)
{
    doc::VectorStroke fill;
    fill.fill = true;
    fill.size = 0;
    fill.color = color;
    fill.opacity = opacity;
    for (const std::vector<QPointF> &outline : outlines) {
        if (outline.size() < 3)
            continue;
        if (!fill.points.empty())
            fill.outlines.push_back(int(fill.points.size()));
        for (const QPointF &p : outline) {
            brush::BrushInput in;
            in.x = p.x();
            in.y = p.y();
            fill.points.push_back(in);
        }
    }
    return fill;
}

QPainterPath fillPath(const doc::VectorStroke &fill)
{
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    for (const std::vector<QPointF> &outline : fillOutlines(fill)) {
        if (outline.size() < 3)
            continue;
        path.addPolygon(QPolygonF(QList<QPointF>(outline.begin(), outline.end())));
        path.closeSubpath();
    }
    return path;
}

doc::VectorStroke fillShaped(const doc::VectorStroke &like, const QPainterPath &path)
{
    std::vector<std::vector<QPointF>> outlines;
    for (const QPolygonF &polygon : path.toSubpathPolygons()) {
        std::vector<QPointF> outline(polygon.begin(), polygon.end());
        if (outline.size() > 1 && outline.front() == outline.back())
            outline.pop_back(); // closed again when drawn
        outlines.push_back(std::move(outline));
    }
    return makeFill(outlines, like.color, like.opacity);
}

namespace {

// `source` (premultiplied, `stride` pixels a row) over what `target` has in `box` (source over, as a stroke's dabs go).
// Returns the area changed, empty if the source had nothing in it.
QRect overImage(doc::TiledImage &target, const QRect &box, const doc::Pixel *source, int stride)
{
    std::vector<doc::Pixel> pixels(std::size_t(box.width()) * std::size_t(box.height()));
    target.read(box.x(), box.y(), box.width(), box.height(), pixels.data(), box.width());
    bool any = false;
    for (int y = 0; y < box.height(); ++y) {
        const doc::Pixel *src = source + std::size_t(y) * std::size_t(stride);
        doc::Pixel *dst = pixels.data() + std::size_t(y) * std::size_t(box.width());
        for (int x = 0; x < box.width(); ++x) {
            const doc::Pixel s = src[x];
            const std::uint32_t a = s >> 24;
            if (a == 0)
                continue;
            any = true;
            const doc::Pixel d = dst[x];
            const std::uint32_t keep = 255 - a;
            auto channel = [&](int shift) {
                return std::min<std::uint32_t>(255, ((s >> shift) & 0xFF) + (((d >> shift) & 0xFF) * keep + 127) / 255);
            };
            dst[x] = channel(24) << 24 | channel(16) << 16 | channel(8) << 8 | channel(0);
        }
    }
    if (!any)
        return {};
    target.write(box.x(), box.y(), box.width(), box.height(), pixels.data(), box.width());
    return box;
}

// A fill painted over `target`, antialiased, within `clip` (empty: no limit). Returns the area painted.
QRect drawFill(doc::TiledImage &target, const doc::VectorStroke &fill, const QRect &clip)
{
    const QPainterPath path = fillPath(fill);
    QRect box = path.boundingRect().toAlignedRect().adjusted(-1, -1, 1, 1);
    if (!clip.isEmpty())
        box &= clip;
    if (box.isEmpty())
        return {};
    QImage shape(box.size(), QImage::Format_ARGB32_Premultiplied);
    shape.fill(Qt::transparent);
    {
        QPainter painter(&shape);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(-box.topLeft());
        QColor color = QColor::fromRgba(fill.color);
        color.setAlphaF(float(color.alphaF() * std::clamp(fill.opacity, 0.0, 1.0)));
        painter.fillPath(path, color);
    }
    return overImage(target, box, reinterpret_cast<const doc::Pixel *>(shape.constBits()), shape.bytesPerLine() / 4);
}

} // namespace

namespace {

// `strokes` from `begin` to `end`, those in a group (at this `depth` of the lists) drawn apart and then laid over `target`.
QRect drawRun(doc::TiledImage &target, const std::vector<doc::VectorStroke> &strokes, std::size_t begin, std::size_t end,
              std::size_t depth, const tools::ToolState &state, const QRect &clip,
              std::map<std::string, tools::BrushDefinitionPtr> &brushes)
{
    QRect painted;
    for (std::size_t at = begin; at < end;) {
        const doc::VectorStroke &s = strokes[at];
        if (s.groups.size() > depth) {
            std::size_t last = at + 1;
            while (last < end && strokes[last].groups.size() > depth && strokes[last].groups[depth] == s.groups[depth])
                ++last;
            doc::TiledImage apart;
            const QRect box = drawRun(apart, strokes, at, last, depth + 1, state, clip, brushes);
            at = last;
            if (box.isEmpty())
                continue;
            std::vector<doc::Pixel> pixels(std::size_t(box.width()) * std::size_t(box.height()));
            apart.read(box.x(), box.y(), box.width(), box.height(), pixels.data(), box.width());
            // (an eraser in the group may have taken all it drew: then there is nothing to lay)
            painted |= overImage(target, box, pixels.data(), box.width());
            continue;
        }
        ++at;
        if (s.points.empty())
            continue;
        if (s.fill) {
            painted |= drawFill(target, s, clip);
            continue;
        }
        tools::BrushDefinitionPtr &definition = brushes[s.brush];
        if (!definition)
            definition = state.findBrush(QString::fromStdString(s.brush));
        brush::BrushStyle style = definition->style;
        style.size = s.size / 2.0;
        // As when it was drawn: the start rises live or once the stroke is done, not both.
        if (s.startCorrectedAfter)
            style.startTaper = 0.0;
        else
            style.startCorrection = 0;
        if (s.closed) { // a loop has no start or end to taper
            style.startTaper = 0.0;
            style.startCorrection = 0;
            style.inOut.in = style.inOut.out = false;
        }
        style.mix.on = false;
        style.waterEdge.on = false;
        auto stamper = std::make_shared<DabStamper>(QColor::fromRgba(s.color), style.hardness, definition->tips,
                                                    style.verticalThickness);
        stamper->setSecondaryColor(QColor::fromRgba(s.secondaryColor));
        StrokeSession session(target, std::move(stamper), s.opacity, s.erase, clip);
        session.setDeferred(true); // (no mixing, no water edge: nothing reads the target while it is drawn)
        painted |= session.paintStroke(style, s.seed, s.points, s.cornerTips);
    }
    return painted;
}

} // namespace

QRect drawStrokes(doc::TiledImage &target, const std::vector<doc::VectorStroke> &strokes, const tools::ToolState &state,
                  const QRect &clip)
{
    std::map<std::string, tools::BrushDefinitionPtr> brushes; // looked up once each
    return drawRun(target, strokes, 0, strokes.size(), 0, state, clip, brushes);
}

} // namespace mothion::canvas
