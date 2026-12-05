#include "ui/panels/timeline/TimelineView.h"

#include "ui/TrajectoryMenu.h"
#include "ui/ModelDialogs.h"
#include "ui/SpacingChartDialog.h"

#include "core/document/commands/CelCommands.h"
#include "core/document/commands/DrawingCommands.h"
#include "core/document/commands/TimingCommands.h"
#include "document/DocumentController.h"
#include "ui/IconFactory.h"
#include "ui/Shortcuts.h"
#include "ui/Theme.h"

#include <QSettings>
#include <QLineEdit>
#include <QMessageBox>
#include <QActionGroup>
#include <QApplication>
#include <QCursor>
#include <QPainterPath>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScopeGuard>
#include <QScrollBar>
#include <QWheelEvent>

#include <algorithm>
#include <utility>
#include <cmath>
#include <limits>

namespace mothion::ui {

using document::DocumentController;

namespace {

const QColor kRangeColor(0x3a, 0x9b, 0xdc);
const QColor kCursorColor(0xe0, 0x4a, 0x4a);
const QColor kSecondLine(0x60, 0x60, 0x68);

constexpr int kEdgeGrab = 4;          // pixels around a block's right edge that start a resize
constexpr int kExtraFrames = 24;      // shown past the last exposure, room to keep animating

constexpr int kAudioRowHeight = 44; // the waveform wants more than a cel's row
constexpr int kMinAudioFrames = 4;   // the block's width until the length of the sound is known

// How a key shows the way it goes, on each side: its right half the curve to the next key, its left half the curve
// that comes to it from the one before (none: pointed, as linear).
enum class KeyHalf { Pointed, Round, Square };

KeyHalf halfFor(const std::optional<doc::Easing> &easing)
{
    if (!easing)
        return KeyHalf::Pointed;
    switch (easing->kind) {
    case doc::Easing::Kind::Hold: return KeyHalf::Square;
    case doc::Easing::Kind::Bezier: return KeyHalf::Round;
    case doc::Easing::Kind::Linear: break;
    }
    return KeyHalf::Pointed;
}

// A key's mark at `c`, `r` out from it: pointed (linear), round (a curve), square (held), a half for each side.
QPainterPath keyShape(QPointF c, double r, KeyHalf left, KeyHalf right)
{
    const QRectF round(c.x() - r, c.y() - r, 2 * r, 2 * r);
    const double s = 0.75 * r; // a square half is a little narrower, or it would look bigger than the others
    QPainterPath path(QPointF(c.x(), c.y() - r));
    switch (right) {
    case KeyHalf::Pointed: path.lineTo(c.x() + r, c.y()); path.lineTo(c.x(), c.y() + r); break;
    case KeyHalf::Round: path.arcTo(round, 90, -180); break;
    case KeyHalf::Square:
        path.lineTo(c.x() + s, c.y() - r);
        path.lineTo(c.x() + s, c.y() + r);
        path.lineTo(c.x(), c.y() + r);
        break;
    }
    switch (left) {
    case KeyHalf::Pointed: path.lineTo(c.x() - r, c.y()); path.lineTo(c.x(), c.y() - r); break;
    case KeyHalf::Round: path.arcTo(round, 270, -180); break;
    case KeyHalf::Square:
        path.lineTo(c.x() - s, c.y() + r);
        path.lineTo(c.x() - s, c.y() - r);
        path.lineTo(c.x(), c.y() - r);
        break;
    }
    path.closeSubpath();
    return path;
}

// The way from the key at `from` to the next at `to`, at height `y`: a line, with a tick at each frame between them
// where the curve has got to by then (a spacing chart: close together where it goes slowly). A hold has none.
void paintSegment(QPainter &p, const TimelineMetrics &m, int from, int to, int y, const doc::Easing &easing,
                  const QColor &ink)
{
    if (easing.kind == doc::Easing::Kind::Hold || to <= from)
        return;
    const double x0 = m.frameX(from) + m.frameWidth / 2.0, x1 = m.frameX(to) + m.frameWidth / 2.0;
    p.setPen(QPen(ink, 1.5));
    p.drawLine(QPointF(x0, y), QPointF(x1, y));
    if (m.frameWidth < 4)
        return; // too close together to read: the shapes of the keys say it
    p.setPen(QPen(ink, 1.2, Qt::SolidLine, Qt::FlatCap));
    const int n = to - from;
    for (int k = 1; k < n; ++k) {
        const double x = x0 + (x1 - x0) * easing.apply(double(k) / n);
        p.drawLine(QPointF(x, y - 3.5), QPointF(x, y + 3.5));
    }
}

// The curve of a channel from its key at `frame` to the next one (none if it has no key there, or none after it).
std::optional<doc::Easing> outgoing(const doc::CelMotion &motion, doc::Channel channel, int frame, int *next = nullptr)
{
    const auto &keys = motion.keys(channel);
    for (std::size_t i = 0; i + 1 < keys.size(); ++i)
        if (keys[i].frame == frame) {
            if (next)
                *next = keys[i + 1].frame;
            return keys[i].easing;
        }
    return std::nullopt;
}

// The curve that comes to the channel's key at `frame` from the one before (none if it is not there, or is the first).
std::optional<doc::Easing> incoming(const doc::CelMotion &motion, doc::Channel channel, int frame)
{
    const auto &keys = motion.keys(channel);
    for (std::size_t i = 1; i < keys.size(); ++i)
        if (keys[i].frame == frame)
            return keys[i - 1].easing;
    return std::nullopt;
}

// Of the channels (one, or all of them): the curve they all have, if they have the same (else none).
template <typename Of>
std::optional<doc::Easing> sameCurve(std::optional<doc::Channel> only, Of of)
{
    std::optional<doc::Easing> found;
    for (doc::Channel c : doc::kChannels) {
        if (only && *only != c)
            continue;
        const std::optional<doc::Easing> e = of(c);
        if (!e)
            continue;
        if (found && !(*found == *e))
            return std::nullopt; // they differ
        found = e;
    }
    return found;
}

} // namespace

TimelineView::TimelineView(DocumentController *document, QWidget *parent)
    : QAbstractScrollArea(parent)
    , m_document(document)
    , m_shown(QSettings().value(QStringLiteral("timeline/shown"), int(ShowAll)).toInt() & ShowAll)
{
    setFocusPolicy(Qt::StrongFocus);
    connect(horizontalScrollBar(), &QScrollBar::sliderReleased, this, &TimelineView::updateScrollBars);
    viewport()->setMouseTracking(true); // resize cursor over block edges
    m_chosenNameWidth = std::max(TimelineMetrics::kNameWidth,
                                 QSettings().value(QStringLiteral("timeline/nameWidth"), TimelineMetrics::kNameWidth).toInt());
    m_metrics.headerWidth = m_chosenNameWidth;

    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        m_blocksNewer = false;
        m_keysNewer = false;
    });
    // The keys of a path chosen on the canvas are chosen here too (all the keys of their frames, as on the "Keyframes"
    // row), to scale them, copy them, delete them...
    connect(m_document, &DocumentController::pathKeysChosen, this,
            [this](doc::CelId cel, const std::vector<int> &frames, int clicked) {
                if (m_keyScale)
                    finishKeyScale(false);
                if (frames.empty()) {
                    clearKeySelection();
                } else {
                    m_chosenKeys.clear();
                    for (int frame : frames)
                        m_chosenKeys.push_back({cel, frame, std::nullopt});
                    m_selectedKey = std::make_pair(cel, clicked >= 0 ? clicked : frames.back());
                    m_selectedChannel.reset();
                }
                viewport()->update();
            });
    connect(m_document, &DocumentController::structureChanged, this, &TimelineView::onStructureChanged);
    connect(m_document, &DocumentController::frameSelectionCleared, this, [this] {
        m_selected.clear();
        viewport()->update();
    });
    connect(m_document, &DocumentController::documentReplaced, this, [this] { m_selected.clear(); });
    connect(m_document, &DocumentController::framesShifted, this, [this](int frames) {
        m_selected.clear(); // the frames selected are others now
        updateScrollBars(); // the room is in the range
        // What was in view stays in view: the frames made at the start are to the left of it.
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + frames * m_metrics.frameWidth);
    });
    connect(m_document, &DocumentController::currentFrameChanged, this, [this](int frame) {
        ensureFrameVisible(frame);
        viewport()->update();
    });
    connect(m_document, &DocumentController::currentCelChanged, viewport(), qOverload<>(&QWidget::update));
    connect(m_document, &DocumentController::currentLayerChanged, viewport(), qOverload<>(&QWidget::update)); // a time layer's row
    connect(m_document, &DocumentController::audioChanged, viewport(), qOverload<>(&QWidget::update));
    connect(m_document, &DocumentController::cameraChanged, this, [this] {
        updateScrollBars(); // the row appears with the camera
        viewport()->update();
    });
    connect(m_document, &DocumentController::cameraSelectionChanged, viewport(), qOverload<>(&QWidget::update));
    connect(m_document, &DocumentController::markersChanged, viewport(), qOverload<>(&QWidget::update));
    connect(m_document, &DocumentController::motionChanged, this, [this] { // a row of keys comes and goes
        updateScrollBars();
        viewport()->update();
    });
    connect(&m_analyzer, &audio::AudioAnalyzer::finished, this,
            [this](const void *key, const audio::Waveform &wave) {
                const auto &track = m_document->audioTrack();
                if (!track || !track->data || track->data.get() != key)
                    return; // the track has changed since
                m_wave = wave;
                m_waveKey = key;
                m_document->setAudioDuration(wave.duration);
                updateScrollBars();
                viewport()->update();
            });
    connect(&m_analyzer, &audio::AudioAnalyzer::failed, this, [this](const void *, const QString &reason) {
        m_wave = {};
        m_waveKey = nullptr;
        viewport()->update();
        emit audioFailed(reason);
    });
    syncAudio();
    updateScrollBars();
}

// --- model helpers ---------------------------------------------------------------

int TimelineView::channelRowCount(int celIndex) const
{
    int n = 0;
    for (doc::Channel c : doc::kChannels)
        n += m_document->document().celAt(celIndex).motion().hasKeys(c) ? 1 : 0;
    return n;
}

std::optional<doc::Channel> TimelineView::channelOfRow(int row) const
{
    const RowRef ref = rowRef(row);
    if (!ref.motion || ref.channel < 0)
        return std::nullopt;
    return doc::kChannels[ref.channel];
}

bool TimelineView::hasKeys(int celIndex) const
{
    return !m_document->document().celAt(celIndex).motion().isEmpty();
}

bool TimelineView::hasFollowers(int celIndex) const
{
    const doc::Document &d = m_document->document();
    const doc::CelId id = d.celAt(celIndex).id();
    for (int i = 0; i < d.celCount(); ++i)
        if (const doc::Cel *parent = d.trajectoryParent(d.celAt(i)); parent && parent->id() == id)
            return true;
    return false;
}

bool TimelineView::followsTrajectory(int celIndex) const
{
    const doc::Document &d = m_document->document();
    const doc::Cel &cel = d.celAt(celIndex);
    const doc::Cel *parent = d.cel(cel.properties().parent);
    return d.followedTrajectory(cel)
           || (parent && parent->id() != cel.id() && parent->properties().deformer != doc::DeformerKind::None
               && cel.properties().deformer == doc::DeformerKind::None);
}

std::vector<int> TimelineView::linkChain(int celIndex) const
{
    const doc::Document &d = m_document->document();
    const doc::Cel &cel = d.celAt(celIndex);
    std::vector<int> chain;
    if (m_foldedCel.count(cel.id()))
        return chain;
    // The deformer that bends it (or carries it by a part), then the trajectories it goes along.
    if (const doc::Cel *parent = d.cel(cel.properties().parent);
        parent && parent->id() != cel.id() && parent->properties().deformer != doc::DeformerKind::None
        && cel.properties().deformer == doc::DeformerKind::None)
        chain.push_back(d.indexOf(parent->id()));
    int guard = 0;
    for (const doc::Cel *t = d.followedTrajectory(cel); t && guard <= d.celCount(); t = d.trajectoryParent(*t), ++guard)
        chain.push_back(d.indexOf(t->id()));
    return chain;
}

bool TimelineView::isLinkRow(int row) const
{
    return rowRef(row).link >= 0;
}

std::vector<doc::LayerId> TimelineView::timeRows(int celIndex) const
{
    const doc::Cel &cel = m_document->document().celAt(celIndex);
    std::vector<doc::LayerId> rows;
    if (m_foldedCel.count(cel.id()) || cel.properties().drawsNothing())
        return rows;
    for (const doc::TimeLayer &t : cel.timeLayers())
        rows.push_back(t.id);
    return rows;
}

std::vector<int> TimelineView::timeLinkChain(int celIndex, doc::LayerId layer) const
{
    const doc::Document &d = m_document->document();
    const doc::Cel &cel = d.celAt(celIndex);
    const doc::TimeLayer *time = cel.timeLayer(layer);
    std::vector<int> chain;
    if (!time)
        return chain;
    if (time->model) // a 3D layer: the keys of its pose
        chain.push_back(d.rowIndexOf(time->model->id()));
    if (time->parent == doc::kNoId)
        return chain;
    const doc::Cel own = doc::Document::timeLayerAsCel(cel, *time);
    if (const doc::Cel *parent = d.cel(time->parent); parent && parent->properties().deformer != doc::DeformerKind::None)
        chain.push_back(d.indexOf(parent->id()));
    int guard = 0;
    for (const doc::Cel *t = d.followedTrajectory(own); t && guard <= d.celCount(); t = d.trajectoryParent(*t), ++guard)
        chain.push_back(d.indexOf(t->id()));
    return chain;
}

bool TimelineView::isTimeRow(int row) const
{
    const RowRef ref = rowRef(row);
    return ref.time != doc::kNoId && ref.link < 0;
}

std::vector<TimelineView::Placed> TimelineView::celOrder() const
{
    // Top first; a trajectory that follows another is shown inside it (under its own rows, indented) unless that one is folded.
    const doc::Document &d = m_document->document();
    std::vector<Placed> order;
    std::vector<bool> seen(d.celCount(), false);
    auto visit = [&](auto &&self, int i, int depth) -> void {
        seen[i] = true;
        order.push_back({i, depth});
        if (m_foldedCel.count(d.celAt(i).id()))
            return;
        for (int j = d.celCount() - 1; j >= 0; --j) {
            const doc::Cel *parent = d.trajectoryParent(d.celAt(j));
            if (!seen[j] && parent && parent->id() == d.celAt(i).id())
                self(self, j, depth + 1);
        }
    };
    for (int i = d.celCount() - 1; i >= 0; --i)
        if (!seen[i] && !d.trajectoryParent(d.celAt(i)) && showsCel(d.celAt(i)))
            visit(visit, i, 0);
    return order;
}

int TimelineView::depthOf(int celIndex) const
{
    for (const Placed &p : celOrder())
        if (p.celIndex == celIndex)
            return p.depth;
    return 0;
}

bool TimelineView::keyframesRowShown(int celIndex) const
{
    return hasKeys(celIndex) && !m_foldedCel.count(m_document->document().celAt(celIndex).id());
}

bool TimelineView::channelRowsShown(int celIndex) const
{
    return keyframesRowShown(celIndex) && m_channelsOpen.count(m_document->document().celAt(celIndex).id()) > 0;
}

QRect TimelineView::foldRect(int row) const
{
    // The arrow at the right end of a header: in the cel's (when it has keys) it folds "Keyframes" away under it, in the
    // "Keyframes" one the rows of the channels. The channels' own have none.
    const RowRef ref = rowRef(row);
    if (ref.motion && ref.channel >= 0)
        return {};
    if (ref.link >= 0 || ref.time != doc::kNoId)
        return {};
    if (!ref.motion && !hasKeys(ref.celIndex) && !hasFollowers(ref.celIndex) && !followsTrajectory(ref.celIndex))
        return {};
    const QRect r(0, m_metrics.rowY(row), m_metrics.headerWidth - 1, m_metrics.rowHeight);
    return QRect(r.right() - 18, r.top() + (r.height() - 14) / 2, 14, 14);
}

void TimelineView::toggleFold(doc::CelId cel, bool keyframesRow)
{
    std::set<doc::CelId> &set = keyframesRow ? m_channelsOpen : m_foldedCel;
    if (!set.erase(cel))
        set.insert(cel);
    updateScrollBars();
    viewport()->update();
}

int TimelineView::rowCount() const
{
    int rows = 0;
    for (const Placed &p : celOrder()) {
        ++rows;
        rows += int(linkChain(p.celIndex).size());
        for (const doc::LayerId time : timeRows(p.celIndex))
            rows += 1 + int(timeLinkChain(p.celIndex, time).size());
        if (keyframesRowShown(p.celIndex))
            rows += 1 + (channelRowsShown(p.celIndex) ? channelRowCount(p.celIndex) : 0); // the row of its keys, and one for each channel
    }
    return rows;
}

TimelineView::RowRef TimelineView::rowRef(int row) const
{
    const doc::Document &d = m_document->document();
    int at = 0;
    for (const Placed &placed : celOrder()) {
        const int i = placed.celIndex;
        if (at++ == row)
            return {i, false};
        const std::vector<int> chain = linkChain(i);
        for (std::size_t k = 0; k < chain.size(); ++k)
            if (at++ == row)
                return {chain[k], true, -1, chain[k], int(k), i};
        for (const doc::LayerId time : timeRows(i)) {
            if (at++ == row)
                return {i, true, -1, -1, 0, i, time};
            const std::vector<int> own = timeLinkChain(i, time);
            for (std::size_t k = 0; k < own.size(); ++k)
                if (at++ == row)
                    return {own[k], true, -1, own[k], int(k) + 1, i, time};
        }
        if (!keyframesRowShown(i))
            continue;
        if (at++ == row)
            return {i, true, -1};
        if (!channelRowsShown(i))
            continue;
        for (doc::Channel c : doc::kChannels)
            if (d.celAt(i).motion().hasKeys(c) && at++ == row)
                return {i, true, int(c)};
    }
    return {0, false};
}

bool TimelineView::isMotionRow(int row) const
{
    return rowRef(row).motion;
}

int TimelineView::celIndexForRow(int row) const
{
    return rowRef(row).celIndex;
}

int TimelineView::rowAt(int y) const
{
    if (y < m_metrics.rulerHeight)
        return -1;
    const int row = (y - m_metrics.rulerHeight + m_metrics.scrollY) / m_metrics.rowHeight;
    return row < rowCount() ? row : -1;
}

int TimelineView::frameAt(int x) const
{
    return std::clamp(m_metrics.frameAt(x), 0, displayedFrames() - 1);
}

int TimelineView::cursorFrameAt(int x) const
{
    // The cursor goes where it is put, before the first frame and past the last (see DocumentController::setCurrentFrame()).
    return m_metrics.frameAt(x);
}

int TimelineView::displayedFrames() const
{
    const doc::Document &d = m_document->document();
    int last = 0;
    for (int i = 0; i < d.celCount(); ++i)
        last = std::max(last, d.celAt(i).timing().lastFrame());
    if (m_resize)
        last = std::max(last, m_previewTiming.lastFrame());
    return std::max({d.frameCount(), last + kExtraFrames, m_document->currentFrame() + 1});
}

const doc::Timing &TimelineView::timingForPainting(int celIndex) const
{
    if (m_resize && m_resize->celIndex == celIndex)
        return m_previewTiming;
    if (const auto it = m_movePreview.find(celIndex); it != m_movePreview.end())
        return it->second;
    return m_document->document().celAt(celIndex).timing();
}

std::optional<TimelineView::Resize> TimelineView::edgeAt(const QPoint &pos) const
{
    const int row = rowAt(pos.y());
    if (row < 0 || pos.x() < m_metrics.headerWidth || isMotionRow(row))
        return std::nullopt;
    const int celIndex = celIndexForRow(row);
    for (const doc::Exposure &e : m_document->document().celAt(celIndex).timing().exposures()) {
        if (std::abs(pos.x() - m_metrics.frameX(e.end())) <= kEdgeGrab)
            return Resize{celIndex, e.start, e.length};
    }
    return std::nullopt;
}

int TimelineView::indentOf(int row) const
{
    const RowRef ref = rowRef(row);
    return depthOf(ref.owner >= 0 ? ref.owner : ref.celIndex) * kIndent;
}

QRect TimelineView::eyeRect(int row) const
{
    return QRect(12 + indentOf(row), m_metrics.rowY(row) + (m_metrics.rowHeight - 16) / 2, 16, 16);
}

QRect TimelineView::lockRect(int row) const
{
    return eyeRect(row).translated(18, 0);
}

QColor TimelineView::colorForCel(int slot)
{
    static const QColor colors[] = {QColor(0x4f, 0x8c, 0xd6), QColor(0xd0, 0x8a, 0x4a), QColor(0x5a, 0x9a, 0x6a),
                                    QColor(0xb0, 0x6a, 0xd0), QColor(0xc8, 0x5a, 0x6a), QColor(0x4a, 0xa8, 0xa8)};
    return colors[slot % int(std::size(colors))];
}

// --- scrolling --------------------------------------------------------------------

void TimelineView::setPlayRange(int first, int last)
{
    if (first == m_playFirst && last == m_playLast)
        return;
    m_playFirst = first;
    m_playLast = last;
    viewport()->update();
}

void TimelineView::setFrameWidth(int width)
{
    width = std::clamp(width, 6, 60);
    if (width == m_metrics.frameWidth)
        return;
    // Keep the current frame at the same screen position while zooming.
    const int frame = m_document->currentFrame();
    const int cursorX = m_metrics.frameX(frame);
    m_metrics.frameWidth = width;
    updateScrollBars();
    horizontalScrollBar()->setValue(m_metrics.headerWidth + frame * width - cursorX);
    viewport()->update();
    emit frameWidthChanged(width);
}

bool TimelineView::isSelected(doc::CelId cel, int start) const
{
    return std::find(m_selected.begin(), m_selected.end(), doc::ExposureRef{cel, start}) != m_selected.end();
}

void TimelineView::pruneSelection()
{
    const doc::Document &d = m_document->document();
    std::erase_if(m_selected, [&d](const doc::ExposureRef &ref) {
        const doc::Cel *cel = d.cel(ref.cel);
        const doc::Exposure *e = cel ? cel->timing().exposureAt(ref.start) : nullptr;
        return !e || e->start != ref.start;
    });
    publishFrames();
}

void TimelineView::publishFrames()
{
    std::vector<DocumentController::FrameRef> frames;
    if (m_selected.size() >= 2)
        for (const doc::ExposureRef &ref : m_selected) {
            const doc::Cel *cel = m_document->document().cel(ref.cel);
            const doc::Exposure *e = cel ? cel->timing().exposureAt(ref.start) : nullptr;
            if (!e || e->start != ref.start)
                continue;
            const DocumentController::FrameRef frame{ref.cel, e->drawing};
            if (std::find(frames.begin(), frames.end(), frame) == frames.end())
                frames.push_back(frame);
        }
    m_document->setFrameSelection(std::move(frames));
}

void TimelineView::setScrubbing(bool on)
{
    if (on == m_scrubbing)
        return;
    m_scrubbing = on;
    emit scrubbingChanged(on);
}

void TimelineView::onStructureChanged()
{
    // A drag of the blocks or of an edge is of the timing as it was (its cel may be gone, with an undo): dropped.
    m_resize.reset();
    m_frameDrag.reset();
    m_movePreview.clear();
    syncAudio();
    pruneSelection();
    updateScrollBars();
    viewport()->update();
}

void TimelineView::updateScrollBars()
{
    const QSize vp = viewport()->size();
    const int contentW = displayedFrames() * m_metrics.frameWidth;
    const int contentH = rowCount() * m_metrics.rowHeight + cameraHeight() + (hasAudio() ? kAudioRowHeight : 0);
    const int visibleW = std::max(0, vp.width() - m_metrics.headerWidth);
    const int visibleH = std::max(0, vp.height() - m_metrics.rulerHeight);

    // Free scrolling both ways with no end (before frame 1 too): the bar covers the animation, and a little more than
    // the position it is at, so the wheel and the arrow keys go on past the ends a step at a time while the thumb
    // stays easy to drag. The room is not changed while the thumb is held, and shrinks back when it lets go.
    const int natural = std::max(0, contentW - visibleW);
    if (!horizontalScrollBar()->isSliderDown()) {
        const int value = horizontalScrollBar()->value(), margin = 6 * m_metrics.frameWidth;
        m_roomLeft = std::max(margin, margin - value); // always a step past each end to go on with
        m_roomRight = std::max(margin, value + margin - natural);
    }
    horizontalScrollBar()->setRange(-m_roomLeft, natural + m_roomRight);
    horizontalScrollBar()->setPageStep(visibleW);
    horizontalScrollBar()->setSingleStep(m_metrics.frameWidth);
    verticalScrollBar()->setRange(0, std::max(0, contentH - visibleH));
    verticalScrollBar()->setPageStep(visibleH);
    verticalScrollBar()->setSingleStep(m_metrics.rowHeight);
}

void TimelineView::ensureFrameVisible(int frame)
{
    updateScrollBars(); // the frame may be past the previous range
    const int left = m_metrics.headerWidth;
    const int right = viewport()->width();
    const int x = m_metrics.frameX(frame);
    if (x < left)
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - (left - x));
    else if (x + m_metrics.frameWidth > right)
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + (x + m_metrics.frameWidth - right));
}

constexpr int kCellsLeft = 80; // of the cells, past the widest the names get

bool TimelineView::onNameEdge(const QPoint &pos) const
{
    return std::abs(pos.x() - m_metrics.headerWidth) <= 3;
}

void TimelineView::setNameWidth(int width)
{
    // Never so wide that no cells are left to see.
    const int widest = std::max(TimelineMetrics::kNameWidth, viewport()->width() - kCellsLeft);
    m_chosenNameWidth = std::clamp(width, TimelineMetrics::kNameWidth, widest);
    fitNameWidth();
}

void TimelineView::fitNameWidth()
{
    const int widest = std::max(TimelineMetrics::kNameWidth, viewport()->width() - kCellsLeft);
    const int width = std::min(m_chosenNameWidth, widest);
    if (width == m_metrics.headerWidth)
        return;
    m_metrics.headerWidth = width;
    updateScrollBars();
    viewport()->update();
}

void TimelineView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    fitNameWidth();
    updateScrollBars();
}

void TimelineView::scrollContentsBy(int, int)
{
    m_metrics.scrollX = horizontalScrollBar()->value();
    if (!horizontalScrollBar()->isSliderDown())
        updateScrollBars();
    m_metrics.scrollY = verticalScrollBar()->value();
    viewport()->update();
}

// --- painting ---------------------------------------------------------------------

void TimelineView::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    const QRect vp = viewport()->rect();
    p.fillRect(vp, palette().base());

    const TimelineMetrics &m = m_metrics;
    const QRect cells(m.headerWidth, m.rulerHeight, vp.width() - m.headerWidth, vp.height() - m.rulerHeight);
    const QRect ruler(m.headerWidth, 0, cells.width(), m.rulerHeight);
    const QRect headers(0, m.rulerHeight, m.headerWidth, cells.height());

    p.save();
    p.setClipRect(cells);
    paintCells(p);
    paintMarkerLines(p);
    p.restore();

    p.save();
    p.setClipRect(ruler);
    paintRuler(p);
    paintMarkerFlags(p);
    p.restore();

    p.save();
    p.setClipRect(headers);
    paintHeaders(p);
    p.restore();

    // Corner and separators.
    p.fillRect(QRect(0, 0, m.headerWidth, m.rulerHeight), palette().window());
    p.setPen(palette().dark().color());
    p.drawLine(m.headerWidth - 1, 0, m.headerWidth - 1, vp.height());
    p.drawLine(0, m.rulerHeight - 1, vp.width(), m.rulerHeight - 1);

    p.save();
    p.setClipRect(QRect(m.headerWidth, 0, cells.width(), vp.height()));
    paintCursor(p);
    p.restore();

    p.save();
    p.setClipRect(QRect(0, m.rulerHeight, vp.width(), vp.height() - m.rulerHeight));
    paintSelection(p);
    p.restore();

    if (m_keyScale)
        paintKeyScale(p);
}

void TimelineView::paintSelection(QPainter &p) const
{
    // The current cel's row (and the camera's, when it is selected) is outlined across the header and the cells.
    const TimelineMetrics &m = m_metrics;
    const doc::Document &d = m_document->document();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(ui::selectionOutlineColor(QApplication::palette()), 2.0));
    auto outline = [&](int top) {
        const QRectF bar(0, top, viewport()->width() - 1, m.rowHeight - 1);
        p.drawRect(bar.adjusted(1, 1, -1, -1));
    };
    const std::vector<doc::CelId> chosen = m_document->celSelection(); // the cels chosen together
    const bool timeChosen = m_document->timeLayerChosen(); // a time layer by itself: its row, not its cel's
    for (int row = 0; row < rowCount(); ++row) {
        if (m_document->cameraSelected())
            break;
        if (timeChosen) {
            if (isTimeRow(row) && d.celAt(celIndexForRow(row)).id() == m_document->currentCel()
                && rowRef(row).time == m_document->currentLayer())
                outline(m.rowY(row));
            continue;
        }
        if (!isMotionRow(row) && std::find(chosen.begin(), chosen.end(), d.celAt(celIndexForRow(row)).id()) != chosen.end())
            outline(m.rowY(row));
    }
    if (m_celDrag && m_celDrag->moving && m_celDrag->parentTarget != doc::kNoId) { // a trajectory to follow
        for (int row = 0; row < rowCount(); ++row)
            if (!isMotionRow(row) && d.celAt(celIndexForRow(row)).id() == m_celDrag->parentTarget) {
                p.setPen(QPen(kCursorColor, 3.0));
                p.drawRect(QRect(1, m.rowY(row) + 1, viewport()->width() - 3, m.rowHeight - 2));
            }
    } else if (m_celDrag && m_celDrag->moving) { // where the chosen cels would go
        const int y = celDropY(m_celDrag->insertAt);
        p.setPen(QPen(kCursorColor, 3.0));
        p.drawLine(0, y, viewport()->width(), y);
    }
    if (hasCamera() && m_document->cameraSelected())
        outline(cameraTop());
}

void TimelineView::paintCells(QPainter &p) const
{
    const TimelineMetrics &m = m_metrics;
    const doc::Document &d = m_document->document();
    const int bottom = viewport()->height();
    const int endX = viewport()->width(); // the grid has no end to the right
    const int fps = std::max(1, int(std::lround(d.frameRate().fps())));

    // Row backgrounds (the current cel's row is outlined: paintSelection()).
    for (int row = 0; row < rowCount(); ++row) {
        const QColor bg = row % 2 ? palette().alternateBase().color() : palette().base().color();
        p.fillRect(QRect(m.headerWidth, m.rowY(row), endX - m.headerWidth, m.rowHeight), bg);
    }
    if (hasAudio()) // the audio row, under the cels
        p.fillRect(QRect(m.headerWidth, audioTop(), endX - m.headerWidth, kAudioRowHeight), palette().alternateBase());
    // Before the first frame and past the scene length: dimmed.
    p.fillRect(QRect(m.frameX(d.frameCount()), m.rulerHeight, std::max(0, endX - m.frameX(d.frameCount())), bottom),
               QColor(0, 0, 0, 60));
    p.fillRect(QRect(m.headerWidth, m.rulerHeight, std::max(0, m.frameX(0) - m.headerWidth), bottom), QColor(0, 0, 0, 60));
    // Current frame column.
    p.fillRect(QRect(m.frameX(m_document->currentFrame()), m.rulerHeight, m.frameWidth, bottom),
               QColor(kCursorColor.red(), kCursorColor.green(), kCursorColor.blue(), 40));

    // Frame grid: thin line per frame, strong line every second.
    const int first = m.frameAt(m.headerWidth);
    const int last = m.frameAt(viewport()->width()) + 1;
    for (int f = first; f <= last; ++f) {
        p.setPen((f - m_playFirst) % fps == 0 ? kSecondLine : palette().mid().color());
        p.drawLine(m.frameX(f), m.rulerHeight, m.frameX(f), bottom);
    }

    // The play range: its two edges down the cells.
    if (m_playLast >= m_playFirst) {
        p.setPen(QPen(kRangeColor, 2.0));
        for (int x : {m.frameX(m_playFirst), m.frameX(m_playLast + 1)})
            if (x >= m.headerWidth)
                p.drawLine(x, m.rulerHeight, x, bottom);
    }

    // Exposures.
    for (int row = 0; row < rowCount(); ++row) {
        const int celIndex = celIndexForRow(row);
        if (isTimeRow(row)) {
            paintTimeRow(p, row);
            continue;
        }
        if (isMotionRow(row)) { // (a trajectory's or deformer's row inside a cel: its keys)
            paintMotionRow(p, celIndex, row);
            continue;
        }
        const doc::Cel &cel = d.celAt(celIndex);
        const bool dragging = m_frameDrag && m_frameDrag->moved;
        const int shift = dragging && !m_frameDrag->blocked ? m_frameDrag->offset : 0;
        for (const doc::Exposure &e : timingForPainting(celIndex).exposures()) {
            if (e.end() < first || e.start > last)
                continue;
            const doc::Drawing *drawing = cel.drawing(e.drawing);
            const QString name = drawing ? QString::fromStdString(drawing->name) : QStringLiteral("?");
            const bool selected = isSelected(cel.id(), e.start - shift);
            paintExposure(p, e, name, colorForCel(colorSlot(cel.id())), m.rowY(row), selected);
        }
        // A drop refused: the selected blocks still where they are, and
        // striped where the pen would put them.
        if (dragging && m_frameDrag->blocked)
            for (const doc::Exposure &e : cel.timing().exposures())
                if (isSelected(cel.id(), e.start))
                    paintBlockedExposure(p, {e.start + m_frameDrag->offset, e.length, e.drawing}, m.rowY(row));
    }
    paintCamera(p);
    paintAudio(p);
}

void TimelineView::paintExposure(QPainter &p, const doc::Exposure &e, const QString &name, const QColor &color,
                                 int y, bool selected) const
{
    const TimelineMetrics &m = m_metrics;
    const QRect block(m.frameX(e.start) + 1, y + 2, e.length * m.frameWidth - 2, m.rowHeight - 4);

    const QColor fill = selected ? color.darker(115) : color.darker(170);
    p.fillRect(block, fill);
    p.fillRect(QRect(block.left(), block.top(), 3, block.height()), color); // exposure start mark
    p.setPen(selected ? palette().highlightedText().color() : color.darker(120));
    p.setBrush(Qt::NoBrush); // an outline only
    p.drawRect(block.adjusted(0, 0, -1, -1));

    // Drawing name at the start of the block; the rest of the hold shows a line. In the color that reads on the
    // block's own (the theme's text color is dark in a light theme, on a dark block).
    p.setPen(fill.lightness() < 150 ? QColor(0xf2, 0xf2, 0xf5) : QColor(0x1e, 0x1e, 0x22));
    const QRect textRect = block.adjusted(5, 0, -2, 0);
    const QString shown = p.fontMetrics().elidedText(name, Qt::ElideRight, textRect.width());
    p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, shown);
    const int lineStart = textRect.left() + p.fontMetrics().horizontalAdvance(shown) + 4;
    if (lineStart < block.right() - 4) {
        p.setPen(color);
        const int cy = block.center().y();
        p.drawLine(lineStart, cy, block.right() - 4, cy);
    }
}

// --- camera -----------------------------------------------------------------------

bool TimelineView::hasCamera() const
{
    return (m_shown & ShowCamera) && m_document->camera().has_value();
}

void TimelineView::setShownKinds(int kinds)
{
    kinds &= ShowAll;
    if (kinds == m_shown)
        return;
    m_shown = kinds;
    QSettings().setValue(QStringLiteral("timeline/shown"), m_shown);
    updateScrollBars();
    viewport()->update();
    emit shownKindsChanged(m_shown);
}

bool TimelineView::showsCel(const doc::Cel &cel) const
{
    const doc::CelProperties &p = cel.properties();
    const int kind = p.trajectory ? ShowTrajectories : p.deformer != doc::DeformerKind::None ? ShowDeformers : ShowDrawings;
    return (m_shown & kind) != 0;
}

int TimelineView::cameraHeight() const
{
    return hasCamera() ? m_metrics.rowHeight : 0;
}

int TimelineView::cameraTop() const
{
    return m_metrics.rowY(rowCount());
}

QRect TimelineView::cameraEyeRect() const
{
    return QRect(12, cameraTop() + 3, 16, 16);
}

bool TimelineView::inCameraRow(int y) const
{
    return hasCamera() && y >= m_metrics.rulerHeight && y >= cameraTop() && y < cameraTop() + cameraHeight();
}

namespace {

QColor motionColor() { return QColor(240, 178, 61); }

} // namespace

int TimelineView::motionKeyAt(const QPoint &pos, int row) const
{
    if (!isMotionRow(row) || isTimeRow(row) || pos.x() < m_metrics.headerWidth)
        return -1;
    const doc::CelMotion &motion = m_document->document().celAt(celIndexForRow(row)).motion();
    std::vector<int> frames;
    if (const auto channel = channelOfRow(row)) {
        for (const doc::CelKey &key : motion.keys(*channel))
            frames.push_back(key.frame);
    } else {
        frames = motion.keyFrames();
    }
    int best = -1, nearest = 8;
    for (const int frame : frames) {
        const int distance = std::abs(pos.x() - (m_metrics.frameX(frame) + m_metrics.frameWidth / 2));
        if (distance < nearest) {
            nearest = distance;
            best = frame;
        }
    }
    return best;
}

void TimelineView::paintLinkHeader(QPainter &p, int row) const
{
    const TimelineMetrics &m = m_metrics;
    const RowRef ref = rowRef(row);
    const doc::Cel &trajectory = m_document->document().celAt(ref.link);
    const QRect r(0, m.rowY(row), m.headerWidth - 1, m.rowHeight);
    p.fillRect(r, palette().window());
    const int indent = (ref.depth + 1) * kIndent;
    p.fillRect(QRect(r.left() + 4 + indent, r.top() + 6, 4, r.height() - 12), colorForCel(colorSlot(trajectory.id())));
    const doc::DeformerKind kind = trajectory.properties().deformer;
    icon(trajectory.properties().model3d       ? IconId::NewModel3D
         : kind == doc::DeformerKind::Bones    ? IconId::Bones
         : kind == doc::DeformerKind::Curve    ? IconId::DeformCurve
         : kind == doc::DeformerKind::Envelope ? IconId::DeformEnvelope
                                               : IconId::Trajectory,
         IconTone::Plain)
        .paint(&p, QRect(r.left() + 12 + indent, r.top() + (r.height() - 14) / 2, 14, 14));
    QFont small = font();
    small.setPointSizeF(std::max(6.0, small.pointSizeF() - 1.0));
    small.setItalic(true);
    p.setFont(small);
    p.setPen(trajectory.properties().visible ? palette().placeholderText().color()
                                             : palette().color(QPalette::Disabled, QPalette::Text));
    p.drawText(r.adjusted(30 + indent, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
               trajectory.properties().model3d ? tr("3D pose") : QString::fromStdString(trajectory.properties().name));
    p.setFont(font());
    p.setPen(palette().mid().color());
    p.drawLine(r.bottomLeft(), r.bottomRight());
}

namespace {

// A time layer as it is in the drawing the cel shows on `frame` (or in any of them).
const doc::Layer *timeLayerOf(const doc::Cel &cel, doc::LayerId layer, int frame)
{
    if (const doc::Drawing *shown = cel.drawingAt(frame); shown && shown->layer(layer))
        return shown->layer(layer);
    for (const auto &[id, drawing] : cel.drawings())
        if (const doc::Layer *l = drawing.layer(layer))
            return l;
    return nullptr;
}

} // namespace

void TimelineView::paintTimeHeader(QPainter &p, int row) const
{
    const TimelineMetrics &m = m_metrics;
    const RowRef ref = rowRef(row);
    const doc::Cel &cel = m_document->document().celAt(ref.celIndex);
    const doc::Layer *layer = timeLayerOf(cel, ref.time, m_document->currentFrame());
    const QRect r(0, m.rowY(row), m.headerWidth - 1, m.rowHeight);
    const bool current = cel.id() == m_document->currentCel() && ref.time == m_document->currentLayer();
    p.fillRect(r, current ? palette().alternateBase() : palette().window());
    const int indent = indentOf(row) + kIndent;
    p.fillRect(QRect(r.left() + 4 + indent, r.top() + 6, 4, r.height() - 12), colorForCel(colorSlot(cel.id())));
    icon(IconId::TimeLayer, IconTone::Plain).paint(&p, QRect(r.left() + 12 + indent, r.top() + (r.height() - 14) / 2, 14, 14));
    QFont small = font();
    small.setPointSizeF(std::max(6.0, small.pointSizeF() - 1.0));
    small.setBold(current);
    p.setFont(small);
    p.setPen(layer && layer->properties.visible ? palette().text().color()
                                                : palette().color(QPalette::Disabled, QPalette::Text));
    p.drawText(r.adjusted(30 + indent, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
               layer ? QString::fromStdString(layer->properties.name) : QString());
    p.setFont(font());
    p.setPen(palette().mid().color());
    p.drawLine(r.bottomLeft(), r.bottomRight());
}

void TimelineView::paintTimeRow(QPainter &p, int row) const
{
    // A thin bar where the cel shows: the time layer is in every frame of it.
    const TimelineMetrics &m = m_metrics;
    const RowRef ref = rowRef(row);
    const doc::Cel &cel = m_document->document().celAt(ref.celIndex);
    QColor colour = colorForCel(colorSlot(cel.id()));
    colour.setAlphaF(0.55f);
    const int y = m.rowY(row) + m.rowHeight / 2 - 3;
    for (const doc::Exposure &e : timingForPainting(ref.celIndex).exposures()) {
        const int x0 = std::max(m.frameX(e.start), m.headerWidth), x1 = m.frameX(e.end() + 1);
        if (x1 > x0)
            p.fillRect(QRect(x0 + 1, y, x1 - x0 - 2, 6), colour);
    }
    p.setPen(palette().mid().color());
    p.drawLine(m.headerWidth, m.rowY(row) + m.rowHeight - 1, viewport()->width(), m.rowY(row) + m.rowHeight - 1);
}

void TimelineView::showTimeLayerMenu(const QPoint &globalPos, int row)
{
    const RowRef ref = rowRef(row);
    const doc::Cel &cel = m_document->document().celAt(ref.celIndex);
    const doc::CelId celId = cel.id();
    const doc::LayerId layer = ref.time;
    QMenu menu(this);
    addTimeLayerParentMenu(menu, m_document, cel, layer, this);
    if (const doc::TimeLayer *time = cel.timeLayer(layer); time && time->model) {
        menu.addSeparator();
        addModelLayerActions(menu, m_document, time->model->id(), this);
    }
    menu.addSeparator();
    menu.addAction(icon(IconId::Delete), tr("Delete time layer"), this,
                   [this, celId, layer] { m_document->removeTimeLayer(celId, layer); });
    menu.exec(globalPos);
}

void TimelineView::paintMotionHeader(QPainter &p, int celIndex, int row) const
{
    const TimelineMetrics &m = m_metrics;
    const doc::Cel &cel = m_document->document().celAt(celIndex);
    const QRect r(0, m.rowY(row), m.headerWidth - 1, m.rowHeight);
    p.fillRect(r, palette().window());
    const int indent = indentOf(row);
    p.fillRect(QRect(r.left() + 4 + indent, r.top() + 6, 4, r.height() - 12), motionColor());
    QFont small = font();
    small.setPointSizeF(std::max(6.0, small.pointSizeF() - 1.0));
    p.setFont(small);
    p.setPen(cel.properties().visible ? palette().placeholderText().color()
                                      : palette().color(QPalette::Disabled, QPalette::Text));
    const auto channel = channelOfRow(row);
    if (channel) {
        const QString name = *channel == doc::Channel::Position   ? tr("Position")
                             : *channel == doc::Channel::Rotation ? tr("Rotation")
                             : *channel == doc::Channel::Scale    ? tr("Scale")
                             : *channel == doc::Channel::Deform   ? tr("Deformation")
                                                                  : tr("Opacity");
        p.drawText(r.adjusted(40 + indent, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, name);
    } else {
        p.drawText(r.adjusted(28 + indent, 0, -22, 0), Qt::AlignVCenter | Qt::AlignLeft, tr("Keyframes"));
        paintFoldArrow(p, foldRect(row), !channelRowsShown(celIndex));
    }
    p.setFont(font());
    p.setPen(palette().mid().color());
    p.drawLine(r.bottomLeft(), r.bottomRight());
}

void TimelineView::paintFoldArrow(QPainter &p, const QRect &r, bool folded) const
{
    const QPointF c = r.center();
    QPolygonF triangle;
    if (folded) // pointing right: the keys are folded away
        triangle << QPointF(c.x() - 2.5, c.y() - 4) << QPointF(c.x() + 3.5, c.y()) << QPointF(c.x() - 2.5, c.y() + 4);
    else // pointing down: the keys are open
        triangle << QPointF(c.x() - 4, c.y() - 2.5) << QPointF(c.x() + 4, c.y() - 2.5) << QPointF(c.x(), c.y() + 3.5);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(palette().placeholderText().color());
    p.drawPolygon(triangle);
    p.restore();
}

void TimelineView::paintMotionRow(QPainter &p, int celIndex, int row) const
{
    const TimelineMetrics &m = m_metrics;
    const doc::Cel &cel = m_document->document().celAt(celIndex);
    const int y = m.rowY(row);
    const int midY = y + m.rowHeight / 2;
    const QColor ink = motionColor();
    const auto channel = channelOfRow(row);
    // A channel's row: its keys, joined where one goes to the next; the "Keyframes" row: a diamond where any has one.
    // The way to the next key: a line with the spacing of the curve on it (on "Keyframes", where the channels that go
    // from one key to the next all take the same curve).
    const doc::CelMotion &motion = cel.motion();
    const std::vector<int> frames = channel ? [&] {
        std::vector<int> f;
        for (const doc::CelKey &k : motion.keys(*channel))
            f.push_back(k.frame);
        return f;
    }() : motion.keyFrames();
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    for (std::size_t i = 0; i + 1 < frames.size(); ++i) {
        const int from = frames[i], to = frames[i + 1];
        const auto curve = sameCurve(channel, [&](doc::Channel c) -> std::optional<doc::Easing> {
            int next = -1;
            const auto e = outgoing(motion, c, from, &next);
            return e && next == to ? e : std::nullopt;
        });
        if (curve)
            paintSegment(p, m, from, to, midY, *curve, ink.darker(110));
    }
    p.restore();
    const int current = m_document->currentFrame();
    p.save(); // (the diamonds' brush must not stay on the painter: the rows drawn after this one would be filled with it)
    p.setRenderHint(QPainter::Antialiasing);
    for (const int keyFrame : frames) {
        int frame = keyFrame;
        const bool chosen = keyChosen(cel.id(), keyFrame, channel);
        const bool dragged = m_motionDrag
                             && ((m_motionDrag->cel == cel.id() && m_motionDrag->from == frame && m_motionDrag->channel == channel)
                                 || (m_chosenKeys.size() > 1 && chosen));
        if (dragged)
            frame += m_motionDrag->to - m_motionDrag->from; // the chosen ones go together
        const bool scaled = m_keyScale && chosen;
        if (scaled)
            frame = document::DocumentController::scaledKeyFrame(keyFrame, m_keyScale->pivot, m_keyScale->factor());
        // The key of a channel alone shows chosen on its channel's row and on the "Keyframes" one; a click on the latter
        // chooses the keys of the frame, on every row.
        const int cx = m.frameX(frame) + m.frameWidth / 2;
        const int r = keyFrame == current || dragged || chosen ? 7 : 5;
        if (scaled && !m_keyScale->fits)
            p.setOpacity(0.5); // where they would go, but they cannot
        const KeyHalf left = halfFor(sameCurve(channel, [&](doc::Channel c) { return incoming(motion, c, keyFrame); }));
        const KeyHalf right = halfFor(sameCurve(channel, [&](doc::Channel c) { return outgoing(motion, c, keyFrame); }));
        p.setPen(QPen(chosen || keyFrame == current ? Qt::white : ink.darker(170), chosen ? 2 : 1));
        p.setBrush(dragged || scaled ? ink.lighter(130) : ink);
        p.drawPath(keyShape(QPointF(cx, midY), r, left, right));
        p.setOpacity(1.0);
    }
    p.restore();
}

void TimelineView::showMotionMenu(const QPoint &globalPos, int celIndex, int frame, std::optional<doc::Channel> channel)
{
    const doc::Cel &cel = m_document->document().celAt(celIndex);
    const doc::CelId id = cel.id();
    const doc::CelMotion &motion = cel.motion();
    // The key the curve shown is of: the channel's, or the first of the channels that have one on the frame.
    const doc::CelKey *key = nullptr;
    for (doc::Channel c : doc::kChannels)
        if (!key && (!channel || *channel == c))
            key = motion.keyAt(c, frame);
    QMenu menu(this);
    // On one of several keys chosen together: the curve and Delete are of them all.
    const std::vector<document::DocumentController::CelKeyRef> chosen = chosenKeyRefs();
    const bool together = key && keyChosen(id, frame, channel) && chosen.size() > 1;
    if (key) {
        QMenu *easing = menu.addMenu(tr("To the next key"));
        auto add = [&](const QString &text, const doc::Easing &e) {
            QAction *action = easing->addAction(text, this, [this, id, frame, e, channel, together, chosen] {
                if (together)
                    m_document->setCelKeysEasing(chosen, e);
                else
                    m_document->setCelKeyEasing(id, frame, e, channel);
            });
            action->setCheckable(true);
            bool all = key->easing == e;
            if (together)
                all = std::all_of(chosen.begin(), chosen.end(), [this, &e](const auto &k) {
                    const doc::CelMotion *m = m_document->celMotion(k.cel);
                    const doc::CelKey *ck = m ? m->keyAt(k.channel, k.frame) : nullptr;
                    return ck && ck->easing == e;
                });
            action->setChecked(all);
        };
        add(tr("Linear"), doc::Easing::linear());
        add(tr("Hold"), doc::Easing::hold());
        add(tr("Ease in"), doc::Easing::easeIn());
        add(tr("Ease out"), doc::Easing::easeOut());
        add(tr("Ease in and out"), doc::Easing::easeInOut());
        if (together)
            menu.addAction(tr("Delete the chosen keyframes"), this, [this, chosen] {
                clearKeySelection();
                m_document->removeCelKeys(chosen);
            });
        else
            menu.addAction(channel ? tr("Delete keyframe") : tr("Delete keyframes"), this,
                           [this, id, frame, channel] { m_document->removeCelKey(id, frame, channel); });
    }
    // Two keyframes of this cel chosen: the ones between them drawn as a spacing chart.
    {
        std::set<int> ends;
        bool here = !chosen.empty();
        for (const auto &k : chosen) {
            here = here && k.cel == id;
            ends.insert(k.frame);
        }
        std::vector<doc::Channel> charted; // those with a key chosen on both
        if (here && ends.size() == 2)
            for (doc::Channel c : doc::kChannels)
                if (std::count_if(chosen.begin(), chosen.end(), [c](const auto &k) { return k.channel == c; }) == 2)
                    charted.push_back(c);
        if (!charted.empty()) {
            const int from = *ends.begin(), to = *ends.rbegin();
            menu.addAction(tr("Set spacing chart…"), this, [this, id, charted, from, to] {
                std::set<int> between; // the keyframes it will replace
                int block = from;
                if (const doc::CelMotion *m = m_document->celMotion(id)) {
                    block = m->spacingBlock(charted, from, to);
                    for (doc::Channel c : charted)
                        for (const doc::CelKey &k : m->keys(c))
                            if (k.frame > from && k.frame < to)
                                between.insert(k.frame);
                }
                SpacingChartDialog dialog(from, to, int(between.size()), block, m_document->document().firstFrameNumber(), this);
                if (dialog.exec() != QDialog::Accepted)
                    return;
                clearKeySelection();
                m_document->setSpacingChart(id, charted, from, to, dialog.shares());
            });
        }
    }
    if (channel) {
        if (!key)
            menu.addAction(tr("Add keyframe here"), this, [this, id, frame, channel] {
                m_document->setCelChannelKey(id, *channel, frame, m_document->celPoseAt(id, frame));
            });
    } else {
        // On the "Keyframes" row: all the channels that move, or one of the others.
        if (!motion.hasKeyAt(frame))
            menu.addAction(tr("Add keyframe here"), this,
                           [this, id, frame] { m_document->setCelKey(id, frame, m_document->celPoseAt(id, frame)); });
        QMenu *only = nullptr;
        for (doc::Channel c : doc::kChannels) {
            if (motion.keyAt(c, frame) || !doc::hasChannel(cel.properties(), c))
                continue;
            if (!only)
                only = menu.addMenu(tr("Add a keyframe of"));
            const QString name = c == doc::Channel::Position   ? tr("Position")
                                 : c == doc::Channel::Rotation ? tr("Rotation")
                                 : c == doc::Channel::Scale    ? tr("Scale")
                                 : c == doc::Channel::Deform   ? tr("Deformation")
                                                               : tr("Opacity");
            only->addAction(name, this, [this, id, frame, c] {
                m_document->setCelChannelKey(id, c, frame, m_document->celPoseAt(id, frame));
            });
        }
    }
    menu.addSeparator();
    QAction *copyAction = menu.addAction(tr("Copy keyframes"), this, &TimelineView::copyKeys);
    copyAction->setShortcut(Shortcuts::instance().key(QStringLiteral("edit.copy")));
    copyAction->setEnabled(!m_chosenKeys.empty());
    QAction *pasteAction = menu.addAction(tr("Paste keyframes"), this, [this] { pasteKeys(); });
    pasteAction->setShortcut(Shortcuts::instance().key(QStringLiteral("edit.paste")));
    pasteAction->setEnabled(!m_copiedKeys.empty());
    menu.addSeparator();
    // The cels of the keys chosen together, when there are more than this one: all their keys.
    std::set<doc::CelId> cels{id};
    if (together)
        for (const auto &k : chosen)
            cels.insert(k.cel);
    if (cels.size() > 1)
        menu.addAction(tr("Delete all keyframes of the chosen cels"), this, [this, cels] {
            std::vector<document::DocumentController::CelKeyRef> all;
            for (const doc::CelId c : cels)
                if (const doc::CelMotion *m = m_document->celMotion(c))
                    for (doc::Channel ch : doc::kChannels)
                        for (const doc::CelKey &k : m->keys(ch))
                            all.push_back({c, k.frame, ch});
            clearKeySelection();
            m_document->removeCelKeys(all);
        });
    else
        menu.addAction(tr("Delete all keyframes of the cel"), this, [this, id] { m_document->clearCelMotion(id); });
    menu.exec(globalPos);
}

void TimelineView::paintCamera(QPainter &p) const
{
    const auto &camera = m_document->camera();
    if (!hasCamera())
        return;
    const TimelineMetrics &m = m_metrics;
    const int top = cameraTop();
    const QRect row(m.headerWidth, top, viewport()->width() - m.headerWidth, m.rowHeight);
    p.fillRect(row, palette().base().color());
    p.setPen(palette().mid().color());
    p.drawLine(row.left(), row.bottom(), row.right(), row.bottom());

    const QColor red(235, 55, 55);
    const QColor ink = camera->visible ? red : QColor(150, 150, 150);
    const int midY = top + m.rowHeight / 2;
    // A line from a key to the next with the spacing of its curve, unless the first holds.
    const auto &keys = camera->keys();
    p.setRenderHint(QPainter::Antialiasing);
    for (std::size_t i = 0; i + 1 < keys.size(); ++i)
        paintSegment(p, m, keys[i].frame, keys[i + 1].frame, midY, keys[i].easing, ink);
    const int current = m_document->currentFrame();
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const doc::CameraKey &key = keys[i];
        int frame = key.frame;
        const bool dragged = m_cameraDrag && m_cameraDrag->from == frame;
        if (dragged)
            frame = m_cameraDrag->to;
        const int cx = m.frameX(frame) + m.frameWidth / 2;
        const int r = key.frame == current || dragged ? 7 : 5;
        const KeyHalf left = halfFor(i > 0 ? std::optional(keys[i - 1].easing) : std::nullopt);
        const KeyHalf right = halfFor(i + 1 < keys.size() ? std::optional(key.easing) : std::nullopt);
        p.setPen(QPen(key.frame == current ? Qt::white : ink.darker(150), 1));
        p.setBrush(dragged ? ink.lighter(130) : ink);
        p.drawPath(keyShape(QPointF(cx, midY), r, left, right));
    }
    p.setRenderHint(QPainter::Antialiasing, false);
}

void TimelineView::paintCameraHeader(QPainter &p) const
{
    const auto &camera = m_document->camera();
    if (!hasCamera())
        return;
    const TimelineMetrics &m = m_metrics;
    const QRect r(0, cameraTop(), m.headerWidth - 1, m.rowHeight);
    const QColor ink = palette().text().color();
    const IconTone tone = IconTone::Plain;
    p.fillRect(QRect(r.left() + 4, r.top() + 6, 4, r.height() - 12), QColor(235, 55, 55));
    p.setPen(palette().placeholderText().color());
    p.drawRect(cameraEyeRect().adjusted(0, 0, -1, -1));
    if (camera->visible)
        icon(IconId::Eye, tone).paint(&p, cameraEyeRect().adjusted(1, 1, -1, -1));
    p.setPen(camera->visible ? ink : palette().color(QPalette::Disabled, QPalette::Text));
    p.drawText(r.adjusted(cameraEyeRect().right() + 8, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, tr("Camera"));
    p.setPen(palette().mid().color());
    p.drawLine(r.bottomLeft(), r.bottomRight());
}

void TimelineView::showCameraMenu(const QPoint &globalPos, int frame)
{
    const auto &camera = m_document->camera();
    if (!camera)
        return;
    QMenu menu(this);
    if (const doc::CameraKey *key = camera->keyAt(frame)) {
        QMenu *easing = menu.addMenu(tr("To the next key"));
        auto add = [&](const QString &text, const doc::Easing &e) {
            QAction *action = easing->addAction(text, this, [this, frame, e] { m_document->setCameraEasing(frame, e); });
            action->setCheckable(true);
            action->setChecked(key->easing == e);
        };
        add(tr("Linear"), doc::Easing::linear());
        add(tr("Hold"), doc::Easing::hold());
        add(tr("Ease in"), doc::Easing::easeIn());
        add(tr("Ease out"), doc::Easing::easeOut());
        add(tr("Ease in and out"), doc::Easing::easeInOut());
        menu.addAction(tr("Delete keyframe"), this, [this, frame] { m_document->removeCameraKey(frame); });
    } else {
        menu.addAction(tr("Add keyframe here"), this,
                       [this, frame] { m_document->setCameraKey(frame, m_document->camera()->poseAt(frame)); });
    }
    menu.addSeparator();
    menu.addAction(camera->visible ? tr("Turn the camera off") : tr("Turn the camera on"), this,
                   [this] { m_document->setCameraVisible(!m_document->camera()->visible); });
    menu.addAction(tr("Delete the camera"), this, [this] { m_document->removeCamera(); });
    menu.exec(globalPos);
}

// --- audio track ------------------------------------------------------------------

bool TimelineView::hasAudio() const
{
    return (m_shown & ShowAudio) && m_document->audioTrack().has_value();
}

int TimelineView::audioTop() const
{
    return cameraTop() + cameraHeight();
}

QRect TimelineView::audioHeaderRect() const
{
    return QRect(0, audioTop(), m_metrics.headerWidth - 1, kAudioRowHeight);
}

QRect TimelineView::audioMuteRect() const
{
    return QRect(12, audioTop() + 4, 16, 16);
}

QRect TimelineView::audioScrubRect() const
{
    return audioMuteRect().translated(18, 0);
}

QRect TimelineView::audioVolumeRect() const
{
    return QRect(12, audioTop() + 26, 90, 12);
}

float TimelineView::audioVolumeAt(int x) const
{
    const QRect r = audioVolumeRect();
    return std::clamp(float(x - r.left()) / float(std::max(1, r.width() - 1)), 0.0f, 1.0f);
}

bool TimelineView::inAudioRow(int y) const
{
    return hasAudio() && y >= m_metrics.rulerHeight && y >= audioTop() && y < audioTop() + kAudioRowHeight;
}

double TimelineView::audioSeconds() const
{
    const auto &track = m_document->audioTrack();
    if (!track)
        return 0.0;
    return track->duration > 0.0 ? track->duration : m_wave.duration;
}

QRect TimelineView::audioBlockRect(int offset) const
{
    const double fps = m_document->document().frameRate().fps();
    const double seconds = audioSeconds();
    const int width = seconds > 0.0 ? std::max(1, int(std::lround(seconds * fps * m_metrics.frameWidth)))
                                    : kMinAudioFrames * m_metrics.frameWidth;
    return QRect(m_metrics.frameX(offset), audioTop() + 2, width, kAudioRowHeight - 4);
}

void TimelineView::paintAudio(QPainter &p) const
{
    const auto &track = m_document->audioTrack();
    if (!hasAudio())
        return;
    const TimelineMetrics &m = m_metrics;
    const int offset = m_audioDrag ? m_audioDrag->offset : track->offset;
    const QRect row(m.headerWidth, audioTop(), viewport()->width() - m.headerWidth, kAudioRowHeight);
    p.setPen(palette().mid().color());
    p.drawLine(row.left(), row.top(), row.right(), row.top());

    const QRect block = audioBlockRect(offset);
    const QColor color(0x4a, 0xa8, 0xa8);
    const QColor fill = track->muted ? color.darker(300) : color.darker(190);
    p.fillRect(block, fill);
    p.setPen(track->muted ? color.darker(220) : color.darker(110));
    p.drawRect(block.adjusted(0, 0, -1, -1));

    // The waveform: a line for each column of pixels, as long as the largest peak of the slices under it.
    const double fps = m_document->document().frameRate().fps();
    const double pixelsPerSecond = fps * m.frameWidth;
    if (!m_wave.isEmpty() && m_waveKey == track->data.get() && pixelsPerSecond > 0.0) {
        const int middle = block.center().y();
        const double half = (block.height() - 4) / 2.0;
        const QRect visible = block & row;
        p.setPen(track->muted ? color.darker(160) : QColor(0xd8, 0xf2, 0xf2));
        for (int x = visible.left(); x <= visible.right(); ++x) {
            const double from = (x - block.left()) / pixelsPerSecond;
            const double to = (x + 1 - block.left()) / pixelsPerSecond;
            const int first = std::max(0, int(from / audio::Waveform::kPeakSeconds));
            const int last = std::min(int(m_wave.peaks.size()) - 1, std::max(first, int(to / audio::Waveform::kPeakSeconds)));
            float peak = 0.0f;
            for (int i = first; i <= last; ++i)
                peak = std::max(peak, m_wave.peaks[std::size_t(i)]);
            const int h = std::max(1, int(std::lround(peak * track->volume * half)));
            p.drawLine(x, middle - h, x, middle + h);
        }
    } else if (m_analyzer.isRunning()) {
        p.setPen(palette().text().color());
        p.drawText(block.adjusted(6, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, tr("Reading the sound…"));
    }
}

void TimelineView::paintAudioHeader(QPainter &p) const
{
    const auto &track = m_document->audioTrack();
    if (!hasAudio())
        return;
    const QRect r = audioHeaderRect();
    p.fillRect(r.adjusted(0, 0, 1, 0), palette().window());
    p.fillRect(QRect(r.left() + 4, r.top() + 8, 4, r.height() - 16), QColor(0x4a, 0xa8, 0xa8));
    const QColor textColor = palette().text().color();
    const QColor offColor = palette().color(QPalette::Disabled, QPalette::Text);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);

    // The mute button, in the slot of a cel's eye: a loudspeaker, crossed out when the sound is off.
    const QRect mute = audioMuteRect();
    p.setPen(palette().placeholderText().color());
    p.drawRect(mute.adjusted(0, 0, -1, -1));
    const QColor muteInk = track->muted ? offColor : textColor;
    p.setPen(QPen(muteInk, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(muteInk);
    const QPointF c = mute.center() + QPointF(-1.5, 0);
    QPolygonF cone;
    cone << QPointF(c.x() - 3, c.y() - 2) << QPointF(c.x(), c.y() - 2) << QPointF(c.x() + 3, c.y() - 5)
         << QPointF(c.x() + 3, c.y() + 5) << QPointF(c.x(), c.y() + 2) << QPointF(c.x() - 3, c.y() + 2);
    p.drawPolygon(cone);
    p.setBrush(Qt::NoBrush);
    if (track->muted)
        p.drawLine(QPointF(mute.left() + 3, mute.top() + 3), QPointF(mute.right() - 3, mute.bottom() - 3));
    else
        p.drawArc(QRectF(c.x() + 2, c.y() - 3, 5, 6), -60 * 16, 120 * 16);

    // The scrubbing button, in the slot of a cel's lock: bars of a waveform with the play head through them,
    // crossed out when the sound is not heard while scrubbing.
    const QRect scrub = audioScrubRect();
    p.setPen(palette().placeholderText().color());
    p.drawRect(scrub.adjusted(0, 0, -1, -1));
    const QColor scrubInk = track->scrub ? textColor : offColor;
    p.setPen(QPen(scrubInk, 1.4, Qt::SolidLine, Qt::RoundCap));
    const QPointF m(scrub.center().x(), scrub.center().y());
    for (const auto &[dx, half] : {std::pair{-4.5, 2.0}, std::pair{-2.0, 4.0}, std::pair{2.0, 3.0}, std::pair{4.5, 1.5}})
        p.drawLine(QPointF(m.x() + dx, m.y() - half), QPointF(m.x() + dx, m.y() + half));
    p.setPen(QPen(scrubInk, 1.0));
    p.drawLine(QPointF(m.x() + 0.2, scrub.top() + 2), QPointF(m.x() + 0.2, scrub.bottom() - 2)); // the play head
    if (!track->scrub) {
        p.setPen(QPen(offColor, 1.4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(scrub.left() + 3, scrub.top() + 3), QPointF(scrub.right() - 3, scrub.bottom() - 3));
    }

    // The name, after the buttons.
    p.setPen(track->muted ? offColor : textColor);
    const QRect text(scrub.right() + 6, r.top() + 3, r.right() - scrub.right() - 10, 17);
    p.drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
               p.fontMetrics().elidedText(QString::fromStdString(track->name), Qt::ElideRight, text.width()));

    // The volume slider: a groove filled up to the volume, a handle, and the number.
    const QRect slider = audioVolumeRect();
    const int grooveY = slider.center().y();
    p.setPen(QPen(palette().mid().color().darker(130), 3, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(slider.left() + 4, grooveY, slider.right() - 4, grooveY);
    const double handleX = double(slider.left() + 4) + double(track->volume) * double(slider.width() - 8);
    p.setPen(QPen(palette().highlight().color(), 3, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(slider.left() + 4, grooveY), QPointF(handleX, grooveY));
    p.setPen(QPen(QColor(0x4a, 0x4a, 0x4a), 1));
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(handleX, grooveY), 4.5, 4.5);
    p.restore();
    p.setPen(palette().placeholderText().color());
    p.drawText(QRect(slider.right() + 3, slider.top() - 2, r.right() - slider.right() - 4, slider.height() + 4),
               Qt::AlignVCenter | Qt::AlignRight, QStringLiteral("%1").arg(int(std::lround(track->volume * 100.0f))));
    p.setPen(palette().mid().color());
    p.drawLine(r.bottomLeft(), r.bottomRight());
}

void TimelineView::syncAudio()
{
    const auto &track = m_document->audioTrack();
    const void *key = track && track->data ? track->data.get() : nullptr;
    if (key == m_waveKey)
        return;
    m_wave = {};
    m_waveKey = nullptr;
    if (key)
        m_analyzer.analyze(track->data, key); // the answer comes in the background: finished() or failed()
}

void TimelineView::showAudioMenu(const QPoint &globalPos)
{
    const auto &track = m_document->audioTrack();
    if (!track)
        return;
    QMenu menu(this);
    menu.addAction(tr("Replace the audio…"), this, &TimelineView::audioImportRequested);
    QAction *mute = menu.addAction(tr("Mute"), this, [this](bool on) { m_document->setAudioMuted(on); });
    mute->setCheckable(true);
    mute->setChecked(track->muted);
    QAction *scrub = menu.addAction(tr("Hear it while scrubbing"), this, [this](bool on) { m_document->setAudioScrub(on); });
    scrub->setCheckable(true);
    scrub->setChecked(track->scrub);
    scrub->setToolTip(tr("A short burst of the sound as the timeline is scrubbed or stepped"));
    menu.addAction(tr("Start at the first frame"), this, [this] { m_document->setAudioOffset(0); })
        ->setEnabled(track->offset != 0);
    menu.addSeparator();
    menu.addAction(tr("Remove the audio"), this, [this] { m_document->removeAudio(); });
    menu.exec(globalPos);
}

void TimelineView::paintBlockedExposure(QPainter &p, const doc::Exposure &e, int y) const
{
    const TimelineMetrics &m = m_metrics;
    const QRect block(m.frameX(e.start) + 1, y + 2, e.length * m.frameWidth - 2, m.rowHeight - 4);
    const QColor red(220, 60, 60);
    p.save();
    p.fillRect(block, QColor(red.red(), red.green(), red.blue(), 60));
    p.fillRect(block, QBrush(red, Qt::BDiagPattern)); // zebra stripes
    p.setPen(QPen(red, 1, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(block.adjusted(0, 0, -1, -1));
    p.restore();
}

void TimelineView::paintRuler(QPainter &p) const
{
    const TimelineMetrics &m = m_metrics;
    p.fillRect(QRect(m.headerWidth, 0, viewport()->width(), m.rulerHeight), palette().window());

    // The play range, as a band along the foot of the ruler.
    if (m_playLast >= m_playFirst) {
        const int x0 = std::max(m.headerWidth, m.frameX(m_playFirst)), x1 = m.frameX(m_playLast + 1);
        if (x1 > x0) {
            QColor band = kRangeColor;
            band.setAlpha(110);
            p.fillRect(QRect(x0, m.rulerHeight - 6, x1 - x0, 6), band);
            p.fillRect(QRect(x0, m.markerStrip, x1 - x0, m.rulerHeight - m.markerStrip - 6), QColor(band.red(), band.green(), band.blue(), 40));
        }
    }
    const int first = m.frameAt(m.headerWidth);
    const int last = m.frameAt(viewport()->width());
    // Label every frame if there is room, otherwise every 5 / 10.
    const int labelEvery = m.frameWidth >= 22 ? 1 : (m.frameWidth >= 10 ? 5 : 10);
    for (int f = first; f <= last; ++f) {
        const int x = m.frameX(f);
        const int number = m_document->document().frameNumber(f); // 1-based as a rule, as animators count them
        const bool labelled = f == 0 || number % labelEvery == 0;
        p.setPen(palette().mid().color());
        p.drawLine(x, labelled ? m.rulerHeight - 10 : m.rulerHeight - 5, x, m.rulerHeight);
        if (labelled) {
            p.setPen(palette().text().color());
            p.drawText(QRect(x - 20, m.markerStrip, m.frameWidth + 40, m.rulerHeight - m.markerStrip - 8), Qt::AlignCenter,
                       QString::number(number));
        }
    }
}

namespace {

QColor markerColor() { return QColor(0xe0, 0x9a, 0x2b); }

} // namespace

void TimelineView::paintMarkerLines(QPainter &p) const
{
    // A thin line down the cells at each marker: where it is, as the eye runs along the rows.
    const TimelineMetrics &m = m_metrics;
    QColor line = markerColor();
    line.setAlpha(150);
    p.setPen(QPen(line, 1, Qt::DashLine));
    for (const auto &[frame, name] : m_document->markers()) {
        int at = frame;
        if (m_markerDrag && m_markerDrag->from == frame)
            at = m_markerDrag->to;
        const int x = m.frameX(at) + m.frameWidth / 2; // the middle of the slot, where the cursor's line is
        if (x < m.headerWidth - m.frameWidth || x > viewport()->width())
            continue;
        p.drawLine(x, m.rulerHeight, x, viewport()->height());
    }
}

void TimelineView::paintMarkerFlags(QPainter &p) const
{
    const TimelineMetrics &m = m_metrics;
    const auto &markers = m_document->markers();
    // Where each flag is now (a dragged one is where it would drop), with its name.
    std::vector<std::pair<int, QString>> shown;
    for (const auto &[frame, name] : markers) {
        const int at = m_markerDrag && m_markerDrag->from == frame ? m_markerDrag->to : frame;
        shown.emplace_back(at, QString::fromStdString(name));
    }
    std::sort(shown.begin(), shown.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    QFont small = font();
    small.setPointSizeF(std::max(6.0, small.pointSizeF() - 1.5));
    p.setFont(small);
    for (std::size_t i = 0; i < shown.size(); ++i) {
        const int x = m.frameX(shown[i].first) + m.frameWidth / 2; // the pole is at the middle of the slot, as the cursor
        if (x + flagWidth() < m.headerWidth || x > viewport()->width())
            continue;
        // A pennant, flying to the right of its pole.
        const QRectF flag(x, 1.5, flagWidth(), m.markerStrip - 3);
        QPainterPath shape;
        shape.moveTo(flag.topLeft());
        shape.lineTo(flag.topRight());
        shape.lineTo(flag.right() - 3, flag.center().y());
        shape.lineTo(flag.bottomRight());
        shape.lineTo(flag.bottomLeft());
        shape.closeSubpath();
        p.setPen(shown[i].first == m_document->currentFrame() ? palette().text().color() : markerColor().darker(140));
        p.setBrush(markerColor());
        p.drawPath(shape);
        // The name, to the next flag (or the edge).
        if (!shown[i].second.isEmpty()) {
            const int left = x + int(flag.width()) + 3;
            const int right = i + 1 < shown.size() ? m.frameX(shown[i + 1].first) + m.frameWidth / 2 - 2 : viewport()->width();
            if (right - left > 12) {
                p.setPen(palette().text().color());
                p.drawText(QRect(left, 0, right - left, m.markerStrip), Qt::AlignVCenter | Qt::AlignLeft,
                           QFontMetrics(small).elidedText(shown[i].second, Qt::ElideRight, right - left));
            }
        }
    }
    p.setBrush(Qt::NoBrush);
}

int TimelineView::flagWidth() const { return std::max(8, m_metrics.frameWidth - 3); }

std::optional<int> TimelineView::markerAt(const QPoint &pos) const
{
    if (pos.y() >= m_metrics.markerStrip || pos.x() < m_metrics.headerWidth)
        return std::nullopt;
    // The flag and its pole: from just left of the pole (the middle of the slot) to the end of the pennant.
    std::optional<int> found;
    for (const auto &[frame, name] : m_document->markers()) {
        const int pole = m_metrics.frameX(frame) + m_metrics.frameWidth / 2;
        if (pos.x() >= pole - 3 && pos.x() <= pole + flagWidth() && (!found || std::abs(pos.x() - pole) < std::abs(pos.x() - (m_metrics.frameX(*found) + m_metrics.frameWidth / 2))))
            found = frame;
    }
    return found;
}

void TimelineView::renameMarker(int frame)
{
    const auto it = m_document->markers().find(frame);
    if (it == m_document->markers().end())
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Marker"), tr("Name of the marker on frame %1:").arg(m_document->document().frameNumber(frame)),
                                               QLineEdit::Normal, QString::fromStdString(it->second), &ok);
    if (ok)
        m_document->setMarker(frame, name.trimmed());
}

void TimelineView::showMarkerMenu(const QPoint &global, int frame)
{
    QMenu menu(this);
    if (m_document->markers().count(frame)) {
        menu.addAction(tr("Rename marker…"), this, [this, frame] { renameMarker(frame); });
        menu.addAction(tr("Delete marker"), this, [this, frame] { m_document->removeMarker(frame); });
    } else {
        menu.addAction(tr("Add marker here"), this, [this, frame] {
            m_document->setMarker(frame, QString());
            renameMarker(frame); // asked for a name, which may stay empty
        });
    }
    menu.exec(global);
}

void TimelineView::paintHeaders(QPainter &p) const
{
    const TimelineMetrics &m = m_metrics;
    const doc::Document &d = m_document->document();
    p.fillRect(QRect(0, m.rulerHeight, m.headerWidth, viewport()->height()), palette().window());
    for (int row = 0; row < rowCount(); ++row) {
        const int celIndex = celIndexForRow(row);
        if (isLinkRow(row)) {
            paintLinkHeader(p, row);
            continue;
        }
        if (isTimeRow(row)) {
            paintTimeHeader(p, row);
            continue;
        }
        if (isMotionRow(row)) {
            paintMotionHeader(p, celIndex, row);
            continue;
        }
        const doc::Cel &cel = d.celAt(celIndex);
        const QRect r(0, m.rowY(row), m.headerWidth - 1, m.rowHeight);
        const QColor ink = palette().text().color();
        const IconTone tone = IconTone::Plain;
        const int indent = indentOf(row);
        p.fillRect(QRect(r.left() + 4 + indent, r.top() + 6, 4, r.height() - 12), colorForCel(colorSlot(cel.id())));
        if (indent > 0) { // inside its parent: a line from the parent's bar down to this one
            p.setPen(palette().placeholderText().color());
            p.drawLine(r.left() + 6 + indent - kIndent, r.top(), r.left() + 6 + indent - kIndent, r.top() + r.height() / 2);
            p.drawLine(r.left() + 6 + indent - kIndent, r.top() + r.height() / 2, r.left() + 2 + indent, r.top() + r.height() / 2);
        }
        // The toggles: the icon when on, an empty slot when off.
        p.setPen(palette().placeholderText().color());
        for (const QRect &slot : {eyeRect(row), lockRect(row)})
            p.drawRect(slot.adjusted(0, 0, -1, -1));
        // A trajectory or a deformer is not shown or hidden: its slot says it is active.
        if (cel.properties().visible)
            icon(cel.properties().trajectory                                    ? IconId::Trajectory
                 : cel.properties().deformer == doc::DeformerKind::Bones    ? IconId::Bones
                 : cel.properties().deformer == doc::DeformerKind::Curve    ? IconId::DeformCurve
                 : cel.properties().deformer == doc::DeformerKind::Envelope ? IconId::DeformEnvelope
                                                                             : IconId::Eye,
                 tone)
                .paint(&p, eyeRect(row).adjusted(1, 1, -1, -1));
        if (cel.properties().locked)
            icon(IconId::Lock, tone).paint(&p, lockRect(row).adjusted(1, 1, -1, -1));
        p.setPen(cel.properties().visible ? ink
                                          : palette().color(QPalette::Disabled, QPalette::Text));
        const bool keyed = hasKeys(celIndex) || hasFollowers(celIndex) || followsTrajectory(celIndex);
        p.drawText(r.adjusted(lockRect(row).right() + 6, 0, keyed ? -22 : -4, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   QString::fromStdString(cel.properties().name));
        if (keyed)
            paintFoldArrow(p, foldRect(row), m_foldedCel.count(cel.id()) > 0);
        p.setPen(palette().mid().color());
        p.drawLine(r.bottomLeft(), r.bottomRight());
    }
    paintCameraHeader(p);
    paintAudioHeader(p);
}

void TimelineView::paintCursor(QPainter &p) const
{
    const TimelineMetrics &m = m_metrics;
    const int frame = m_document->currentFrame();
    const int x = m.frameX(frame);
    // Frame number badge in the ruler (under the strip of the markers), line through the cells.
    const QRect badge(x, m.markerStrip + 1, std::max(m.frameWidth, 26), m.rulerHeight - m.markerStrip - 3);
    p.fillRect(badge, kCursorColor);
    p.setPen(Qt::white);
    p.drawText(badge, Qt::AlignCenter, QString::number(m_document->document().frameNumber(frame)));
    p.setPen(QPen(kCursorColor, 1));
    const int cx = x + m.frameWidth / 2;
    p.drawLine(cx, m.rulerHeight, cx, viewport()->height());
}

// --- interaction ------------------------------------------------------------------

int TimelineView::celDropPosition(int y) const
{
    const int n = m_document->document().celCount();
    const int row = (y - m_metrics.rulerHeight + m_metrics.scrollY) / m_metrics.rowHeight;
    if (y < m_metrics.rulerHeight || row < 0)
        return n;
    if (row >= rowCount())
        return 0;
    const int celIndex = celIndexForRow(row);
    // Above the middle of the cel's own row: above the cel; anywhere lower (its keys' rows are its own): below it.
    const bool upperHalf = !isMotionRow(row) && y < m_metrics.rowY(row) + m_metrics.rowHeight / 2;
    return upperHalf ? celIndex + 1 : celIndex;
}

int TimelineView::celDropY(int position) const
{
    const int n = m_document->document().celCount();
    if (position >= n)
        return m_metrics.rowY(0);
    // The rows are top first: the line is under the rows of the cels at or above the position, which is above the others.
    int last = 0;
    for (int row = 0; row < rowCount(); ++row)
        if (celIndexForRow(row) >= position)
            last = row + 1; // one past the rows of the cels at or above the position
    return m_metrics.rowY(last);
}

void TimelineView::scrubTo(const QPoint &pos, bool selectCel)
{
    if (selectCel) {
        const int row = rowAt(pos.y());
        if (row >= 0)
            m_document->setCurrentCel(m_document->document().celAt(celIndexForRow(row)).id());
    }
    m_document->setCurrentFrame(cursorFrameAt(pos.x()));
    emit frameScrubbed(m_document->currentFrame());
}

void TimelineView::mousePressEvent(QMouseEvent *event)
{
    const auto published = qScopeGuard([this] { publishFrames(); }); // the blocks selected may be others when it is done
    if (m_keyScale) { // a click makes the scale, another button drops it
        m_dropContextMenu = event->button() == Qt::RightButton;
        finishKeyScale(event->button() == Qt::LeftButton);
        return;
    }
    if (event->button() == Qt::LeftButton && onNameEdge(event->position().toPoint())) {
        m_nameDrag = m_metrics.headerWidth - event->position().toPoint().x();
        return;
    }
    if (event->button() != Qt::LeftButton || event->position().x() < m_metrics.headerWidth) {
        // In a header: the toggles, or the cel made current.
        if (event->button() == Qt::LeftButton && inCameraRow(int(event->position().y()))) {
            if (cameraEyeRect().contains(event->position().toPoint()))
                m_document->setCameraVisible(!m_document->camera()->visible);
            else
                m_document->selectCamera(true); // the camera is what the canvas moves now
            return;
        }
        if (event->button() == Qt::LeftButton && inAudioRow(int(event->position().y()))) {
            const QPoint at = event->position().toPoint();
            if (const auto &track = m_document->audioTrack()) {
                if (audioMuteRect().contains(at)) {
                    m_document->setAudioMuted(!track->muted);
                } else if (audioScrubRect().contains(at)) {
                    m_document->setAudioScrub(!track->scrub);
                } else if (audioVolumeRect().adjusted(-2, -2, 2, 2).contains(at)) {
                    m_volumeBefore = track->volume; // dragged: heard as it goes, one step when it is let go
                    m_document->previewAudioVolume(audioVolumeAt(at.x()));
                }
            }
            return;
        }
        const int row = rowAt(int(event->position().y()));
        if (event->button() != Qt::LeftButton || row < 0)
            return;
        const doc::Cel &cel = m_document->document().celAt(celIndexForRow(row));
        const QPoint pos = event->position().toPoint();
        if (foldRect(row).contains(pos)) { // the arrow: fold or unfold the keys and the trajectories inside
            toggleFold(cel.id(), isMotionRow(row));
            return;
        }
        if (isTimeRow(row)) { // a time layer, by itself: the layer drawn on and transformed, not the whole cel
            m_document->chooseTimeLayer(cel.id(), rowRef(row).time);
            viewport()->update();
            return;
        }
        if (isLinkRow(row)) { // a trajectory the cel follows: it is chosen (its circle is what moves it)
            m_document->chooseCel(m_document->document().celAt(rowRef(row).link).id());
            return;
        }
        if (isMotionRow(row)) { // the keys' row: its cel is chosen, and no toggles are there
            m_document->chooseCel(cel.id());
            return;
        }
        doc::CelProperties p = cel.properties();
        if (eyeRect(row).contains(pos))
            p.visible = !p.visible;
        else if (lockRect(row).contains(pos))
            p.locked = !p.locked;
        else if (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) {
            // Chosen together with the others: Ctrl adds it or takes it out, Shift all the cels from the current one.
            const doc::Document &d = m_document->document();
            std::vector<doc::CelId> cels = m_document->celSelection();
            const auto at = std::find(cels.begin(), cels.end(), cel.id());
            if (event->modifiers() & Qt::ShiftModifier) {
                const int from = d.indexOf(m_document->currentCel()), to = d.indexOf(cel.id());
                cels.clear();
                for (int i = std::min(from, to); i <= std::max(from, to); ++i)
                    cels.push_back(d.celAt(i).id());
                m_document->setCelSelection(cels, cel.id());
            } else if (at == cels.end()) {
                cels.push_back(cel.id());
                m_document->setCelSelection(cels, cel.id());
            } else if (cels.size() > 1) { // taken out: another is the current one
                cels.erase(at);
                m_document->setCelSelection(cels, cels.back());
            }
            return;
        } else {
            // A cel chosen with others stays so (the press may begin a drag of all of them); alone, it is chosen whole:
            // all its frames (a transform moves them all).
            const std::vector<doc::CelId> cels = m_document->celSelection();
            if (cels.size() > 1 && std::find(cels.begin(), cels.end(), cel.id()) != cels.end()) {
                if (m_document->currentCel() != cel.id())
                    m_document->setCelSelection(cels, cel.id());
            } else {
                m_document->chooseCel(cel.id());
            }
            m_celDrag = CelDrag{pos, false, 0, cel.id()};
        }
        m_document->execute(doc::makeSetCelProperties(m_document->document(), cel.id(), p));
        return;
    }
    const QPoint pos = event->position().toPoint();
    if (pos.y() < m_metrics.markerStrip) {
        // The strip of the markers: a drag on a flag moves the marker; the strip is not for moving the cursor.
        if (const auto marker = markerAt(pos))
            m_markerDrag = MarkerDrag{*marker, *marker, frameAt(pos.x())};
        return;
    }
    if (inCameraRow(pos.y())) {
        // On a keyframe: its frame is shown, and a drag moves the key; elsewhere in the row: the frame under the pointer.
        const int frame = frameAt(pos.x());
        if (m_document->camera()->keyAt(frame))
            m_cameraDrag = CameraDrag{frame, frame};
        else
            setScrubbing(true);
        scrubTo(pos, false);
        return;
    }
    if (inAudioRow(pos.y())) {
        // On the sound's block: dragged along the frames; elsewhere in the row: the frame under the pointer.
        const int start = m_document->audioTrack()->offset;
        if (audioBlockRect(start).contains(pos)) {
            m_audioDrag = AudioDrag{m_metrics.frameAt(pos.x()), start, start, false};
            viewport()->update();
            return;
        }
        setScrubbing(true);
        scrubTo(pos, false);
        return;
    }
    if (const int row = rowAt(pos.y()); row >= 0 && isTimeRow(row)) {
        // A time layer's bar: the layer chosen, the frame under the pointer shown.
        const doc::Cel &cel = m_document->document().celAt(celIndexForRow(row));
        setScrubbing(true);
        scrubTo(pos, false); // first: the copy chosen is the one of the frame shown
        m_document->chooseTimeLayer(cel.id(), rowRef(row).time);
        scrubTo(pos, false);
        viewport()->update();
        return;
    }
    if (const int row = rowAt(pos.y()); row >= 0 && isMotionRow(row)) {
        // The keys of a cel: on a diamond its frame is shown, and a drag moves the key; elsewhere the frame under the pointer.
        const doc::Cel &cel = m_document->document().celAt(celIndexForRow(row));
        m_document->setCurrentCel(cel.id());
        if (const int frame = motionKeyAt(pos, row); frame >= 0) {
            m_selected.clear(); // the keys now, not the blocks, are what is copied and deleted
            pressKey(cel.id(), frame, channelOfRow(row), row, event->modifiers());
        } else if (event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) {
            // on nothing, with a key down: the choice stays as it is
        } else {
            clearKeySelection();
            setScrubbing(true);
            scrubTo(pos, false);
        }
        viewport()->update();
        return;
    }
    if (auto edge = edgeAt(pos)) {
        m_resize = edge;
        m_previewTiming = m_document->document().celAt(edge->celIndex).timing();
        return;
    }
    // On a block: its selection, and maybe a drag of the selected ones.
    const int row = rowAt(pos.y());
    if (row >= 0) {
        const doc::Cel &cel = m_document->document().celAt(celIndexForRow(row));
        const int frame = frameAt(pos.x());
        if (const doc::Exposure *e = cel.timing().exposureAt(frame)) {
            pressFrame({cel.id(), e->start}, frame, pos.x(), event->modifiers());
            return;
        }
        m_selected.clear(); // an empty cell
        clearKeySelection();
        m_anchor.reset();
        viewport()->update();
    }
    setScrubbing(true);
    scrubTo(pos, pos.y() >= m_metrics.rulerHeight);
}

void TimelineView::pressFrame(const doc::ExposureRef &ref, int frame, int x, Qt::KeyboardModifiers modifiers)
{
    clearKeySelection(); // Delete is for the blocks now
    FrameDrag drag;
    drag.pressX = x;
    drag.grabbed = ref;
    drag.pressFrame = frame;
    if (modifiers & Qt::ShiftModifier) {
        // The row's blocks from the last one clicked to this one.
        if (m_anchor && m_anchor->cel == ref.cel) {
            const int from = std::min(m_anchor->start, ref.start), to = std::max(m_anchor->start, ref.start);
            for (const doc::Exposure &e : m_document->document().cel(ref.cel)->timing().exposures())
                if (e.start >= from && e.start <= to && !isSelected(ref.cel, e.start))
                    m_selected.push_back({ref.cel, e.start});
        } else if (!isSelected(ref.cel, ref.start)) {
            m_selected.push_back(ref);
        }
    } else if (modifiers & Qt::ControlModifier) {
        if (isSelected(ref.cel, ref.start))
            std::erase(m_selected, ref);
        else
            m_selected.push_back(ref);
        m_anchor = ref;
    } else {
        if (!isSelected(ref.cel, ref.start))
            m_selected = {ref};
        else
            drag.selectOnlyIt = m_selected.size() > 1;
        m_anchor = ref;
    }
    m_frameDrag = drag; // a click or a drag: known on release
    viewport()->update();
}

void TimelineView::dragFrames(int x)
{
    FrameDrag &drag = *m_frameDrag;
    if (!isSelected(drag.grabbed.cel, drag.grabbed.start))
        return; // Ctrl took it out of the selection: nothing to drag
    if (!drag.moved && std::abs(x - drag.pressX) < 4)
        return;
    drag.moved = true;
    // As many frames as the pen went, but none of them before frame 0.
    int earliest = std::numeric_limits<int>::max();
    for (const doc::ExposureRef &ref : m_selected)
        earliest = std::min(earliest, ref.start);
    const int offset = std::max(m_metrics.frameAt(x) - drag.pressFrame, -earliest);
    if (offset == drag.offset && !m_movePreview.empty())
        return;
    drag.offset = offset;
    const doc::Document &d = m_document->document();
    std::map<doc::CelId, std::vector<int>> byCel;
    for (const doc::ExposureRef &ref : m_selected)
        byCel[ref.cel].push_back(ref.start);
    m_movePreview.clear();
    drag.blocked = false;
    for (const auto &[cel, starts] : byCel)
        if (const int index = d.indexOf(cel); index >= 0) {
            drag.blocked = drag.blocked || !doc::exposuresFit(d.celAt(index).timing(), starts, offset);
            m_movePreview[index] = doc::movedExposures(d.celAt(index).timing(), starts, offset);
        }
    if (drag.blocked)
        m_movePreview.clear(); // the timing as it is, the blocks striped where they would go
    updateScrollBars();
    viewport()->update();
}

void TimelineView::dropFrames()
{
    const FrameDrag drag = *m_frameDrag;
    m_frameDrag.reset();
    m_movePreview.clear();
    if (!drag.moved) {
        // A click: the frame under it current (a drag leaves the cursor where it is).
        if (drag.selectOnlyIt)
            m_selected = {drag.grabbed};
        m_document->setCurrentCel(drag.grabbed.cel);
        m_document->setCurrentFrame(drag.pressFrame);
        viewport()->update();
        return;
    }
    if (!isSelected(drag.grabbed.cel, drag.grabbed.start))
        return; // Ctrl took it out of the selection: nothing was dragged
    if (drag.offset != 0 && !drag.blocked) {
        const std::vector<doc::ExposureRef> moving = m_selected;
        const std::optional<doc::ExposureRef> anchor = m_anchor;
        for (doc::ExposureRef &ref : m_selected) // where they will be
            ref.start += drag.offset;
        if (drag.grabbed.cel != doc::kNoId)
            m_anchor = doc::ExposureRef{drag.grabbed.cel, drag.grabbed.start + drag.offset};
        if (!m_document->execute(doc::makeMoveExposures(m_document->document(), moving, drag.offset))) {
            m_selected = moving; // refused: where they were
            m_anchor = anchor;
        }
    }
    updateScrollBars();
    viewport()->update();
}

void TimelineView::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint pos = event->position().toPoint();
    if (m_nameDrag) {
        setNameWidth(pos.x() + *m_nameDrag);
        return;
    }
    if (m_keyScale) {
        m_keyScale->pointer = std::max(0.0, (pos.x() - cursorX()) / m_keyScale->reference);
        if (m_keyScale->typed.isEmpty())
            updateKeyScale();
        return;
    }
    if (m_volumeBefore) {
        m_document->previewAudioVolume(audioVolumeAt(pos.x()));
        return;
    }
    if (m_celDrag) {
        if (!m_celDrag->moving && (pos - m_celDrag->pressed).manhattanLength() >= QApplication::startDragDistance())
            m_celDrag->moving = true;
        if (m_celDrag->moving) {
            m_celDrag->insertAt = celDropPosition(pos.y());
            // A lone trajectory over the middle of another one's row: that is following it, not a place in the stack.
            m_celDrag->parentTarget = doc::kNoId;
            const doc::Document &d = m_document->document();
            const doc::Cel *dragged = d.cel(m_celDrag->cel);
            const int row = rowAt(pos.y());
            if (dragged && dragged->properties().trajectory && m_document->celSelection().size() == 1 && row >= 0
                && !isMotionRow(row)) {
                const doc::Cel &over = d.celAt(celIndexForRow(row));
                const int inRow = pos.y() - m_metrics.rowY(row);
                if (over.properties().trajectory && inRow >= m_metrics.rowHeight / 4 && inRow < m_metrics.rowHeight * 3 / 4)
                    m_celDrag->parentTarget = over.id();
            }
            viewport()->update();
        }
        return;
    }
    if (m_markerDrag) {
        // By as many frames as the pointer has moved (it may have taken the flag by its pennant, past the pole).
        const int to = std::max(0, m_markerDrag->from + frameAt(pos.x()) - m_markerDrag->grabbed);
        if (to != m_markerDrag->to) {
            m_markerDrag->to = to;
            viewport()->update();
        }
        return;
    }
    if (m_motionDrag) {
        const int to = std::max(0, frameAt(pos.x()));
        if (to != m_motionDrag->to) {
            m_motionDrag->to = to;
            // The canvas shows the keys where they would go (the path of a trajectory bends with them).
            std::vector<document::DocumentController::CelKeyRef> keys;
            if (m_chosenKeys.size() > 1) {
                keys = chosenKeyRefs();
            } else {
                const doc::Cel *cel = m_document->document().cel(m_motionDrag->cel);
                for (doc::Channel c : doc::kChannels)
                    if (cel && (!m_motionDrag->channel || *m_motionDrag->channel == c)
                        && cel->motion().keyAt(c, m_motionDrag->from))
                        keys.push_back({m_motionDrag->cel, m_motionDrag->from, c});
            }
            m_document->previewKeyMove(keys, to - m_motionDrag->from);
            viewport()->update();
        }
        return;
    }
    if (m_cameraDrag) {
        const int to = std::max(0, frameAt(pos.x()));
        if (to != m_cameraDrag->to) {
            m_cameraDrag->to = to;
            viewport()->update();
        }
        return;
    }
    if (m_audioDrag) {
        const int offset = m_audioDrag->startOffset + m_metrics.frameAt(pos.x()) - m_audioDrag->pressFrame;
        if (offset != m_audioDrag->offset) {
            m_audioDrag->offset = offset;
            m_audioDrag->moved = true;
            viewport()->update();
        }
        return;
    }
    if (m_resize) {
        // New length: up to the frame under the pointer, at least one frame.
        const int length = std::max(1, m_metrics.frameAt(pos.x() + m_metrics.frameWidth / 2) - m_resize->start);
        if (length != m_resize->newLength) {
            m_resize->newLength = length;
            m_previewTiming = m_document->document().celAt(m_resize->celIndex).timing();
            m_previewTiming.resizeExposure(m_resize->start, length);
            updateScrollBars();
            viewport()->update();
        }
        return;
    }
    if (m_frameDrag) {
        dragFrames(pos.x());
        return;
    }
    if (m_scrubbing) {
        scrubTo(pos, false);
        return;
    }
    viewport()->setCursor(onNameEdge(pos)                ? Qt::SplitHCursor
                          : edgeAt(pos) || markerAt(pos) ? Qt::SizeHorCursor // a flag moves sideways
                                                         : Qt::ArrowCursor);
}

void TimelineView::mouseReleaseEvent(QMouseEvent *)
{
    const auto published = qScopeGuard([this] { publishFrames(); }); // the blocks selected may be others when it is done
    if (m_nameDrag) {
        m_nameDrag.reset();
        QSettings().setValue(QStringLiteral("timeline/nameWidth"), m_chosenNameWidth);
        return;
    }
    setScrubbing(false);
    if (m_volumeBefore) {
        const float before = *m_volumeBefore;
        m_volumeBefore.reset();
        m_document->commitAudioVolume(before);
        viewport()->update();
        return;
    }
    if (m_celDrag) {
        const CelDrag drag = *m_celDrag;
        m_celDrag.reset();
        if (drag.moving && drag.parentTarget != doc::kNoId) {
            if (drag.parentTarget == drag.cel)
                m_document->setTrajectoryParent(drag.cel, doc::kNoId); // on itself: it lets go
            else
                m_document->setTrajectoryParent(drag.cel, drag.parentTarget);
        } else if (drag.moving) {
            m_document->moveChosenCels(drag.insertAt);
        } else if (m_document->celSelection().size() > 1) {
            m_document->chooseCel(drag.cel); // pressed and let go: that cel alone
        }
        viewport()->update();
        return;
    }
    if (m_markerDrag) {
        const MarkerDrag drag = *m_markerDrag;
        m_markerDrag.reset();
        // A marker goes where there is none: one on the way is a place taken.
        if (drag.to != drag.from)
            m_document->moveMarker(drag.from, drag.to);
        viewport()->update();
        return;
    }
    if (m_motionDrag) {
        const MotionDrag drag = *m_motionDrag;
        m_motionDrag.reset();
        m_document->clearKeyMovePreview(); // (the move itself, if it is made, is the edit)
        const int delta = drag.to - drag.from;
        if (delta == 0 && drag.collapse) { // a click on one of several: it alone
            m_chosenKeys = {{drag.cel, drag.from, drag.channel}};
        } else if (delta != 0) {
            // The chosen keys go where there is none (one on the way is not jumped: it is a place taken).
            const bool moved = m_chosenKeys.size() > 1
                                   ? m_document->moveCelKeys(chosenKeyRefs(), delta)
                                   : m_document->moveCelKey(drag.cel, drag.from, drag.to, drag.channel);
            if (moved) {
                for (ChosenKey &k : m_chosenKeys)
                    k.frame += delta;
                m_selectedKey = std::make_pair(drag.cel, drag.to);
                m_selectedChannel = drag.channel;
                m_document->setCurrentFrame(drag.to);
                emit frameScrubbed(drag.to);
            }
        }
        viewport()->update();
        return;
    }
    if (m_cameraDrag) {
        const CameraDrag drag = *m_cameraDrag;
        m_cameraDrag.reset();
        // A key goes where there is none (one on the way is not jumped: it is a place taken).
        if (drag.to != drag.from && m_document->moveCameraKey(drag.from, drag.to)) {
            m_document->setCurrentFrame(drag.to);
            emit frameScrubbed(m_document->currentFrame());
        }
        viewport()->update();
        return;
    }
    if (m_audioDrag) {
        const AudioDrag drag = *m_audioDrag;
        m_audioDrag.reset();
        if (drag.moved && drag.offset != drag.startOffset)
            m_document->setAudioOffset(drag.offset); // one undo step
        viewport()->update();
        return;
    }
    if (m_frameDrag) {
        dropFrames();
        return;
    }
    if (!m_resize)
        return;
    const Resize r = *m_resize;
    m_resize.reset();
    const doc::CelId cel = m_document->document().celAt(r.celIndex).id();
    m_document->execute(doc::makeResizeExposure(m_document->document(), cel, r.start, r.newLength));
    updateScrollBars();
    viewport()->update();
}

void TimelineView::mouseDoubleClickEvent(QMouseEvent *event)
{
    const int row = rowAt(int(event->position().y()));
    const QPoint pos = event->position().toPoint();
    if (event->button() == Qt::LeftButton && onNameEdge(pos)) {
        setNameWidth(TimelineMetrics::kNameWidth);
        QSettings().setValue(QStringLiteral("timeline/nameWidth"), m_chosenNameWidth);
        return;
    }
    if (event->button() == Qt::LeftButton && pos.y() < m_metrics.markerStrip && pos.x() >= m_metrics.headerWidth) {
        const int frame = frameAt(pos.x()); // on a flag: its name; on the strip elsewhere: a marker here
        if (frame >= 0) {
            if (!m_document->markers().count(frame))
                m_document->setMarker(frame, QString());
            renameMarker(frame);
        }
        return;
    }
    if (event->button() == Qt::LeftButton && inCameraRow(pos.y()) && pos.x() >= m_metrics.headerWidth) {
        const int frame = frameAt(pos.x()); // a key here, at the pose the camera has
        if (frame >= 0 && !m_document->camera()->keyAt(frame))
            m_document->setCameraKey(frame, m_document->camera()->poseAt(frame));
        return;
    }
    if (row >= 0 && isTimeRow(row))
        return; // (renamed in the Layers panel)
    if (event->button() == Qt::LeftButton && row >= 0 && isMotionRow(row) && !isLinkRow(row)) {
        // On the keys' row: a key here, at the pose the cel has. (In its header: nothing.)
        if (pos.x() >= m_metrics.headerWidth) {
            const doc::CelId cel = m_document->document().celAt(celIndexForRow(row)).id();
            const int frame = frameAt(pos.x());
            const auto channel = channelOfRow(row);
            const doc::CelMotion &motion = *m_document->celMotion(cel);
            if (frame >= 0 && channel && !motion.keyAt(*channel, frame))
                m_document->setCelChannelKey(cel, *channel, frame, m_document->celPoseAt(cel, frame));
            else if (frame >= 0 && !channel && !motion.hasKeyAt(frame))
                m_document->setCelKey(cel, frame, m_document->celPoseAt(cel, frame));
        }
        return;
    }
    if (event->button() == Qt::LeftButton && row >= 0 && pos.x() < m_metrics.headerWidth
        && !eyeRect(row).contains(pos) && !lockRect(row).contains(pos) && !foldRect(row).contains(pos)) {
        renameCel(celIndexForRow(row));
        return;
    }
    mousePressEvent(event); // a quick second click on the cells is a click
}

void TimelineView::renameCel(int celIndex)
{
    const doc::Cel &cel = m_document->document().celAt(celIndex);
    const doc::CelId id = cel.id();
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename cel"), tr("Name:"), QLineEdit::Normal,
                                               QString::fromStdString(cel.properties().name), &ok);
    const doc::Cel *still = m_document->document().cel(id);
    if (!ok || name.trimmed().isEmpty() || !still)
        return;
    doc::CelProperties props = still->properties();
    props.name = name.trimmed().toStdString();
    m_document->execute(doc::makeSetCelProperties(m_document->document(), id, props));
}

bool TimelineView::keyChosen(doc::CelId cel, int frame, std::optional<doc::Channel> rowChannel) const
{
    for (const ChosenKey &k : m_chosenKeys)
        if (k.cel == cel && k.frame == frame && (!rowChannel || !k.channel || *k.channel == *rowChannel))
            return true;
    return false;
}

std::vector<document::DocumentController::CelKeyRef> TimelineView::chosenKeyRefs() const
{
    std::vector<document::DocumentController::CelKeyRef> refs;
    auto add = [&refs](const document::DocumentController::CelKeyRef &ref) {
        if (std::find(refs.begin(), refs.end(), ref) == refs.end())
            refs.push_back(ref);
    };
    for (const ChosenKey &k : m_chosenKeys) {
        const doc::CelMotion *motion = m_document->celMotion(k.cel);
        if (!motion)
            continue;
        for (doc::Channel c : doc::kChannels)
            if ((!k.channel || *k.channel == c) && motion->keyAt(c, k.frame))
                add({k.cel, k.frame, c});
    }
    return refs;
}

void TimelineView::clearKeySelection()
{
    m_chosenKeys.clear();
    m_selectedKey.reset();
    m_selectedChannel.reset();
}

void TimelineView::pressKey(doc::CelId cel, int frame, std::optional<doc::Channel> channel, int row,
                            Qt::KeyboardModifiers modifiers)
{
    const ChosenKey key{cel, frame, channel};
    if (modifiers & Qt::ShiftModifier) {
        // The row's keys from the one last clicked to this one.
        if (m_selectedKey && m_selectedKey->first == cel && m_selectedChannel == channel) {
            const int from = std::min(m_selectedKey->second, frame), to = std::max(m_selectedKey->second, frame);
            const doc::CelMotion &motion = m_document->document().celAt(celIndexForRow(row)).motion();
            std::vector<int> frames;
            if (channel) {
                for (const doc::CelKey &k : motion.keys(*channel))
                    frames.push_back(k.frame);
            } else {
                frames = motion.keyFrames();
            }
            for (int f : frames)
                if (f >= from && f <= to && !keyChosen(cel, f, channel))
                    m_chosenKeys.push_back({cel, f, channel});
        } else if (!keyChosen(cel, frame, channel)) {
            m_chosenKeys.push_back(key);
            m_selectedKey = std::make_pair(cel, frame);
            m_selectedChannel = channel;
        }
        return;
    }
    if (modifiers & Qt::ControlModifier) {
        if (keyChosen(cel, frame, channel)) {
            std::erase_if(m_chosenKeys, [&](const ChosenKey &k) {
                return k.cel == cel && k.frame == frame && (!channel || !k.channel || *k.channel == *channel);
            });
            if (m_chosenKeys.empty())
                clearKeySelection();
        } else {
            m_chosenKeys.push_back(key);
            m_selectedKey = std::make_pair(cel, frame);
            m_selectedChannel = channel;
        }
        return;
    }
    // A plain click: a key already among several chosen keeps them all for a drag (the click alone chooses it on release).
    const bool among = m_chosenKeys.size() > 1 && keyChosen(cel, frame, channel);
    if (!among)
        m_chosenKeys = {key};
    m_selectedKey = std::make_pair(cel, frame);
    m_selectedChannel = channel;
    m_motionDrag = MotionDrag{cel, frame, frame, channel, among};
    m_document->setCurrentFrame(frame);
    emit frameScrubbed(frame);
}

void TimelineView::copyKeys()
{
    auto copied = m_document->copyCelKeys(chosenKeyRefs());
    if (copied.empty())
        return;
    m_copiedKeys = std::move(copied);
    m_keysNewer = true;
    m_blocksNewer = false;
}

bool TimelineView::pasteKeys()
{
    // From the current frame, on the current cel (on their own, for keys copied from several).
    const int frame = m_document->currentFrame();
    if (!m_document->pasteCelKeys(m_copiedKeys, frame, m_document->currentCel()))
        return false;
    bool oneCel = true;
    for (const auto &c : m_copiedKeys)
        oneCel = oneCel && c.cel == m_copiedKeys.front().cel;
    m_chosenKeys.clear(); // the pasted ones
    for (const auto &c : m_copiedKeys)
        m_chosenKeys.push_back({oneCel ? m_document->currentCel() : c.cel, frame + c.offset, c.channel});
    m_selectedKey = std::make_pair(m_chosenKeys.back().cel, m_chosenKeys.back().frame);
    m_selectedChannel = m_chosenKeys.back().channel;
    viewport()->update();
    return true;
}

void TimelineView::copyFrames()
{
    // Each selected block, from the first of them.
    const doc::Document &d = m_document->document();
    int first = std::numeric_limits<int>::max();
    for (const doc::ExposureRef &ref : m_selected)
        first = std::min(first, ref.start);
    std::vector<doc::ExposureCopy> copied;
    for (const doc::ExposureRef &ref : m_selected) {
        const doc::Cel *cel = d.cel(ref.cel);
        const doc::Exposure *e = cel ? cel->timing().exposureAt(ref.start) : nullptr;
        if (e && e->start == ref.start)
            copied.push_back({ref.cel, e->drawing, e->start - first, e->length});
    }
    if (!copied.empty()) {
        m_copied = std::move(copied);
        m_blocksNewer = true;
        m_keysNewer = false;
    }
}

bool TimelineView::canPasteFrames() const
{
    // The same drawings again: a try that allocates nothing.
    return !m_copied.empty()
           && doc::makePasteExposures(m_document->documentForCommands(), m_copied, m_document->currentFrame(),
                                      false);
}

bool TimelineView::pasteFrames(bool asCopies)
{
    const int frame = m_document->currentFrame();
    auto command = doc::makePasteExposures(m_document->documentForCommands(), m_copied, frame, asCopies);
    if (!command)
        return false;
    if (!m_document->execute(std::move(command)))
        return true; // refused, and said why
    m_selected.clear(); // the pasted ones
    for (const doc::ExposureCopy &c : m_copied)
        m_selected.push_back({c.cel, frame + c.start});
    pruneSelection();
    viewport()->update();
    return true;
}

bool TimelineView::event(QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride) {
        const auto *key = static_cast<QKeyEvent *>(event);
        const Shortcuts &keymap = Shortcuts::instance();
        const bool copy = keymap.matches(QStringLiteral("edit.copy"), key)
                          || keymap.matches(QStringLiteral("edit.cut"), key);
        const bool paste = keymap.matches(QStringLiteral("edit.paste"), key)
                           || keymap.matches(QStringLiteral("timeline.pasteCopies"), key);
        // The timeline's own when it has blocks to copy, or blocks were copied last; else the window's copy and
        // paste (the pixels of the drawing) work from here too, as from the canvas.
        if ((copy && (!m_selected.empty() || !m_chosenKeys.empty())) || (paste && (m_blocksNewer || m_keysNewer))) {
            event->accept();
            return true;
        }
        // Delete with blocks selected (and no keys chosen) takes them out: the timeline's.
        if ((key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace) && !m_selected.empty()
            && m_chosenKeys.empty()) {
            event->accept();
            return true;
        }
        // S with keys chosen is the timeline's (elsewhere it is a tool's); while scaling, every key is.
        if (m_keyScale || (key->key() == Qt::Key_S && key->modifiers() == Qt::NoModifier && !m_chosenKeys.empty())) {
            event->accept();
            return true;
        }
    }
    return QAbstractScrollArea::event(event);
}

void TimelineView::addCelActions(QMenu &menu, const doc::Cel &cel)
{
    const doc::CelId celId = cel.id();
    // What the cel shows, keys and all, as plain pictures in a new cel.
    QAction *raster = menu.addAction(tr("Raster into new Cel"), this, [this, celId] { m_document->rasterCel(celId); });
    raster->setEnabled(!cel.timing().exposures().empty());
    // A cel follows a trajectory (Follow trajectory), a trajectory another (Parent to): what it does comes on top of the
    // cel's own keys.
    addParentTrajectoryMenu(menu, m_document, cel, this);
    if (!cel.properties().drawsNothing()) {
        // Lip sync: the cel's drawings are mouths (A to H, X), drawn in the Mouth chart panel and put by the mouth bar.
        QAction *chart = menu.addAction(tr("Mouth chart (lip sync)"), this, [this, celId](bool on) {
            QString reason;
            if (!m_document->setMouthChart(celId, on, &reason) && !reason.isEmpty())
                QMessageBox::warning(this, tr("Mouth chart"), reason);
        });
        chart->setCheckable(true);
        chart->setChecked(cel.properties().mouthChart);
        chart->setToolTip(tr("The cel's frames are a character's mouths, one for each shape (A to H, X): the empty "
                             "ones it lacks are made, to draw in the Mouth chart panel. The Timeline's mouth bar then "
                             "puts them frame by frame."));
    }
}

void TimelineView::showCelMenu(const QPoint &globalPos, const doc::Cel &cel)
{
    const doc::CelId celId = cel.id();
    QMenu menu(this);
    addCelActions(menu, cel);
    menu.addSeparator();
    const bool more = m_document->document().celCount() > 1; // a document keeps one cel
    menu.addAction(tr("Copy Cel"), this, [this, celId] { m_document->copyCel(celId); });
    menu.addAction(tr("Cut Cel"), this, [this, celId] { m_document->cutCel(celId); })->setEnabled(more);
    QAction *paste = menu.addAction(tr("Paste Cel"), this, [this] { m_document->pasteCel(); });
    paste->setToolTip(tr("As a new cel above this one"));
    paste->setEnabled(m_document->canPasteCel());
    menu.addAction(tr("Delete Cel"), this, [this, celId] { m_document->deleteCel(celId); })->setEnabled(more);
    menu.setToolTipsVisible(true);
    menu.exec(globalPos);
}

void TimelineView::contextMenuEvent(QContextMenuEvent *event)
{
    const auto published = qScopeGuard([this] { publishFrames(); }); // the blocks selected may be others when it is done
    if (std::exchange(m_dropContextMenu, false))
        return;
    if (m_keyScale) {
        finishKeyScale(false);
        return;
    }
    if (event->pos().y() < m_metrics.rulerHeight && event->pos().x() >= m_metrics.headerWidth) {
        const int frame = frameAt(event->pos().x());
        if (frame >= 0)
            showMarkerMenu(event->globalPos(), frame);
        return;
    }
    if (inCameraRow(event->pos().y())) {
        const int frame = event->pos().x() < m_metrics.headerWidth ? m_document->currentFrame() : frameAt(event->pos().x());
        if (frame >= 0)
            showCameraMenu(event->globalPos(), frame);
        return;
    }
    if (inAudioRow(event->pos().y())) {
        showAudioMenu(event->globalPos());
        return;
    }
    const int row = rowAt(event->pos().y());
    if (row < 0)
        return;
    if (isTimeRow(row)) { // what the time layer follows of its own, and its deletion
        showTimeLayerMenu(event->globalPos(), row);
        return;
    }
    if (event->pos().x() < m_metrics.headerWidth) { // on the cel itself (its name): what is done to the whole cel
        if (isLinkRow(row) || isMotionRow(row))
            return;
        const doc::Cel &cel = m_document->document().celAt(celIndexForRow(row));
        m_document->setCurrentCel(cel.id());
        showCelMenu(event->globalPos(), cel);
        return;
    }
    const int frame = frameAt(event->pos().x());
    if (isMotionRow(row)) { // (a trajectory's or deformer's row inside a cel: its keys' menu)
        const doc::CelId cel = m_document->document().celAt(celIndexForRow(row)).id();
        m_document->setCurrentCel(cel);
        if (const int keyFrame = motionKeyAt(event->pos(), row); keyFrame >= 0 && !keyChosen(cel, keyFrame, channelOfRow(row))) {
            m_selected.clear(); // a key not chosen yet: it alone, as the menu's copy acts on the chosen ones
            m_chosenKeys = {{cel, keyFrame, channelOfRow(row)}};
            m_selectedKey = std::make_pair(cel, keyFrame);
            m_selectedChannel = channelOfRow(row);
            viewport()->update();
        }
        showMotionMenu(event->globalPos(), celIndexForRow(row), frame, channelOfRow(row));
        return;
    }
    const doc::Cel &cel = m_document->document().celAt(celIndexForRow(row));
    const doc::CelId celId = cel.id();
    m_document->setCurrentCel(celId);
    m_document->setCurrentFrame(frame);
    if (cel.properties().drawsNothing()) { // no frames to work on: only its keys
        QMenu menu(this);
        QAction *key = menu.addAction(tr("Add keyframe here"), this, [this, celId, frame] {
            m_document->setCelKey(celId, frame, m_document->celPoseAt(celId, frame));
        });
        key->setEnabled(!m_document->celMotion(celId)->hasKeyAt(frame));
        menu.addSeparator();
        // Its keys played backwards over the same frames (the curves turned around too).
        QAction *reverse = menu.addAction(cel.properties().trajectory ? tr("Reverse Trajectory") : tr("Reverse Keyframes"), this, [this, celId] { m_document->reverseCelMotion(celId); });
        reverse->setEnabled(m_document->celMotion(celId)->keyFrames().size() >= 2);
        menu.exec(event->globalPos());
        return;
    }
    // A block not selected yet: it alone, as the menu's copy acts on it.
    if (const doc::Exposure *e = cel.timing().exposureAt(frame); e && !isSelected(celId, e->start)) {
        m_selected = {{celId, e->start}};
        viewport()->update();
    }

    QMenu menu(this);
    // A new frame here or just after, the ones after it moved on.
    menu.addAction(tr("New frame"), this, [this, celId, frame] { m_document->insertFrame(celId, frame, false); });
    const doc::Drawing *drawing = cel.drawingAt(frame);
    QAction *clear = menu.addAction(tr("Clear frame"), this, [this, celId, frame] {
        m_document->execute(doc::makeSetExposure(m_document->document(), celId, frame, 1, doc::kNoId));
    });
    clear->setEnabled(drawing != nullptr);
    // Two independent frames from here: the hold's second part gets a copy.
    const doc::Exposure *hold = cel.timing().exposureAt(frame);
    QAction *split = menu.addAction(tr("Split frame"), this, [this, celId, frame] {
        m_document->execute(doc::makeSplitDrawing(m_document->documentForCommands(), celId, frame).command);
    });
    split->setEnabled(hold && hold->start < frame);
    // The whole hold cut at regular intervals from where it starts.
    QMenu *every = menu.addMenu(tr("Split frame every"));
    auto splitEvery = [this, celId, frame](int step) {
        if (auto command = doc::makeSplitEvery(m_document->documentForCommands(), celId, frame, step))
            m_document->execute(std::move(command));
    };
    for (int step : {1, 2, 3, 4})
        every->addAction(tr("%n frame(s)", nullptr, step), this, [splitEvery, step] { splitEvery(step); });
    const int holdLength = hold ? hold->length : 0;
    every->addAction(tr("Other…"), this, [this, holdLength, splitEvery] {
        bool ok = false;
        const int step = QInputDialog::getInt(this, tr("Split frame"), tr("Cut every (frames):"), 2, 1,
                                              std::max(1, holdLength - 1), 1, &ok);
        if (ok)
            splitEvery(step);
    });
    every->setEnabled(hold && hold->length > 1);
    menu.addAction(tr("Insert inbetween"), this, [this, celId, frame] { m_document->insertFrame(celId, frame, true); });
    menu.addSeparator();
    menu.addAction(tr("Insert empty frame"), this, [this, celId, frame] {
        m_document->execute(doc::makeInsertEmptyFrames(m_document->document(), celId, frame, 1));
    });
    // On a block of a selection of several: all the blocks selected taken out, as one step.
    const doc::Exposure *here = cel.timing().exposureAt(frame);
    if (here && m_selected.size() > 1 && isSelected(celId, here->start)) {
        menu.addAction(tr("Delete frames"), this, [this] { deleteSelectedFrames(); });
    } else {
        menu.addAction(tr("Delete frame"), this, [this, celId, frame] {
            m_document->execute(doc::makeRemoveFrames(m_document->document(), celId, frame, 1));
        });
    }
    if (drawing) {
        menu.addSeparator();
        const doc::DrawingId id = drawing->id;
        // Its name, shown in its cells (a mouth chart's drawings are named after the shapes: A, B... X).
        menu.addAction(tr("Rename frame “%1”…").arg(QString::fromStdString(drawing->name)), this, [this, celId, id] {
            const doc::Cel *c = m_document->document().cel(celId);
            const doc::Drawing *d = c ? c->drawing(id) : nullptr;
            if (!d)
                return;
            bool ok = false;
            const QString name = QInputDialog::getText(this, tr("Rename frame"), tr("Name:"), QLineEdit::Normal,
                                                       QString::fromStdString(d->name), &ok);
            QString reason;
            if (ok && !m_document->renameDrawing(celId, id, name, &reason))
                QMessageBox::warning(this, tr("Rename frame"), reason);
        });
        menu.addAction(tr("Delete frame “%1” (from the whole timeline)").arg(QString::fromStdString(drawing->name)),
                       this, [this, celId, id] {
                           m_document->execute(std::make_unique<doc::RemoveDrawingCommand>(celId, id));
                       });
    }
    menu.addSeparator();
    addCelActions(menu, cel);
    menu.addSeparator();
    QAction *copy = menu.addAction(tr("Copy frames"), this, &TimelineView::copyFrames);
    copy->setShortcut(Shortcuts::instance().key(QStringLiteral("edit.copy")));
    copy->setEnabled(!m_selected.empty());
    const bool fits = canPasteFrames();
    QAction *paste = menu.addAction(tr("Paste frames"), this, [this] { pasteFrames(false); });
    paste->setShortcut(Shortcuts::instance().key(QStringLiteral("edit.paste")));
    paste->setToolTip(tr("The same drawings again: a change to one shows on both"));
    paste->setEnabled(fits);
    QAction *pasteCopies = menu.addAction(tr("Paste frames as copies"), this, [this] { pasteFrames(true); });
    pasteCopies->setShortcut(Shortcuts::instance().key(QStringLiteral("timeline.pasteCopies")));
    pasteCopies->setEnabled(fits);
    if (!hasAudio()) {
        menu.addSeparator();
        menu.addAction(tr("Import audio…"), this, &TimelineView::audioImportRequested);
    }
    menu.setToolTipsVisible(true);
    menu.exec(event->globalPos());
}

void TimelineView::deleteSelectedFrames()
{
    if (m_document->execute(doc::makeRemoveExposures(m_document->document(), m_selected)))
        m_selected.clear(); // (refused: they stay selected)
    viewport()->update();
}

void TimelineView::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        const int steps = event->angleDelta().y() / 120;
        setFrameWidth(m_metrics.frameWidth + steps * 2);
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event); // vertical; Shift = horizontal (Qt default)
}

void TimelineView::keyPressEvent(QKeyEvent *event)
{
    const auto published = qScopeGuard([this] { publishFrames(); }); // the blocks selected may be others when it is done
    if (m_keyScale) {
        const QString text = event->text();
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            finishKeyScale(true);
        } else if (event->key() == Qt::Key_Escape) {
            finishKeyScale(false);
        } else if (event->key() == Qt::Key_Backspace) {
            m_keyScale->typed.chop(1);
            updateKeyScale();
        } else if (text.size() == 1 && (text[0].isDigit() || text[0] == u'.' || text[0] == u',')) {
            if (!(text[0].isDigit() || !m_keyScale->typed.contains(u'.')))
                return; // one point
            m_keyScale->typed += text[0].isDigit() ? text[0] : QChar(u'.');
            updateKeyScale();
        }
        return; // nothing else while scaling
    }
    if (event->key() == Qt::Key_S && event->modifiers() == Qt::NoModifier && !event->isAutoRepeat()
        && !m_chosenKeys.empty() && !m_motionDrag) {
        startKeyScale();
        return;
    }
    // Copy and paste of blocks: the window's keys for those commands (see event()).
    const Shortcuts &keymap = Shortcuts::instance();
    if (keymap.matches(QStringLiteral("edit.copy"), event)) {
        if (!m_chosenKeys.empty())
            copyKeys();
        else
            copyFrames();
        return;
    }
    if (keymap.matches(QStringLiteral("edit.cut"), event) && (!m_chosenKeys.empty() || !m_selected.empty())) {
        // Copied, then taken out as Delete does (the frames after move back).
        if (!m_chosenKeys.empty()) {
            copyKeys();
            const auto keys = chosenKeyRefs();
            if (m_document->removeCelKeys(keys))
                clearKeySelection();
            viewport()->update();
        } else {
            copyFrames();
            deleteSelectedFrames();
        }
        return;
    }
    const bool paste = keymap.matches(QStringLiteral("edit.paste"), event);
    if (paste && m_keysNewer) {
        if (!pasteKeys())
            QApplication::beep();
        return;
    }
    if (paste || keymap.matches(QStringLiteral("timeline.pasteCopies"), event)) {
        if (!pasteFrames(!paste))
            QApplication::beep(); // no room here
        return;
    }
    const int frame = m_document->currentFrame();
    const doc::Document &d = m_document->document();
    // The camera selected, on one of its keys: Delete takes the key away.
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) && m_document->cameraSelected()
        && m_document->removeCameraKey(m_document->currentFrame()))
        return;
    // A key of motion chosen (its channel's, or those of the frame): Delete takes it away, one undo step.
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) && !m_chosenKeys.empty()) {
        const auto keys = chosenKeyRefs();
        const bool removed = m_document->removeCelKeys(keys);
        if (removed || keys.empty())
            clearKeySelection(); // (refused: they stay chosen)
        viewport()->update();
        if (removed || !keys.empty())
            return;
    }
    // Blocks selected: Delete takes their frames out (the ones after move back), one undo step.
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) && !m_selected.empty()) {
        deleteSelectedFrames();
        return;
    }
    const int celIndex = d.indexOf(m_document->currentCel());
    switch (event->key()) {
    case Qt::Key_Left: m_document->setCurrentFrame(frame - 1); emit frameScrubbed(m_document->currentFrame()); break;
    case Qt::Key_Right: m_document->setCurrentFrame(frame + 1); emit frameScrubbed(m_document->currentFrame()); break;
    case Qt::Key_Home: m_document->setCurrentFrame(0); emit frameScrubbed(0); break;
    case Qt::Key_End: m_document->setCurrentFrame(d.frameCount() - 1); emit frameScrubbed(m_document->currentFrame()); break;
    case Qt::Key_Up: // up the list = higher cel
        if (celIndex >= 0 && celIndex + 1 < d.celCount())
            m_document->setCurrentCel(d.celAt(celIndex + 1).id());
        break;
    case Qt::Key_Down:
        if (celIndex > 0)
            m_document->setCurrentCel(d.celAt(celIndex - 1).id());
        break;
    case Qt::Key_Escape: // a drag dropped, else the selection cleared
        if (m_frameDrag) {
            m_frameDrag.reset();
            m_movePreview.clear();
        } else {
            m_selected.clear();
            clearKeySelection();
        }
        viewport()->update();
        break;
    default: QAbstractScrollArea::keyPressEvent(event); return;
    }
}

void TimelineView::focusOutEvent(QFocusEvent *event)
{
    if (m_keyScale)
        finishKeyScale(false); // the keys go to another panel: the scale is dropped
    QAbstractScrollArea::focusOutEvent(event);
}

double TimelineView::KeyScale::factor() const
{
    if (typed.isEmpty())
        return pointer;
    bool ok = false;
    const double value = typed.toDouble(&ok);
    return ok ? value : pointer;
}

double TimelineView::cursorX() const
{
    return m_metrics.frameX(m_document->currentFrame()) + m_metrics.frameWidth / 2.0;
}

void TimelineView::startKeyScale()
{
    KeyScale scale;
    scale.keys = chosenKeyRefs();
    if (scale.keys.empty()) {
        QApplication::beep();
        return;
    }
    scale.pivot = m_document->currentFrame();
    // Where the pointer is now leaves the keys as they are; not too near the cursor, or a little move would be a lot.
    const double minimum = 4.0 * m_metrics.frameWidth;
    const double from = viewport()->mapFromGlobal(QCursor::pos()).x() - cursorX();
    scale.reference = std::abs(from) >= minimum ? from : (from < 0 ? -minimum : minimum);
    scale.pointer = std::abs(from) >= minimum ? 1.0 : std::max(0.0, from / scale.reference);
    m_keyScale = std::move(scale);
    viewport()->setCursor(Qt::SizeHorCursor);
    updateKeyScale();
}

void TimelineView::updateKeyScale()
{
    const double factor = m_keyScale->factor();
    m_document->previewKeyScale(m_keyScale->keys, m_keyScale->pivot, factor);
    // The preview shows nothing moved when it would be refused.
    m_keyScale->fits = factor == 1.0 || m_document->previewedMotion(m_keyScale->keys.front().cel) != nullptr;
    viewport()->update();
}

void TimelineView::finishKeyScale(bool apply)
{
    const KeyScale scale = std::move(*m_keyScale);
    m_keyScale.reset();
    m_document->clearKeyMovePreview();
    viewport()->unsetCursor();
    if (apply) {
        const double factor = scale.factor();
        if (m_document->scaleCelKeys(scale.keys, scale.pivot, factor)) {
            for (ChosenKey &k : m_chosenKeys)
                k.frame = document::DocumentController::scaledKeyFrame(k.frame, scale.pivot, factor);
            if (m_selectedKey)
                m_selectedKey->second = document::DocumentController::scaledKeyFrame(m_selectedKey->second, scale.pivot, factor);
        } else if (!scale.fits) {
            QApplication::beep(); // two keys on one frame: refused
        }
    }
    viewport()->update();
}

void TimelineView::paintKeyScale(QPainter &p) const
{
    const KeyScale &s = *m_keyScale;
    const QString factor = s.typed.isEmpty() ? QString::number(s.pointer, 'f', 2) : s.typed;
    QString text = tr("Scale keys ×%1 from frame %2 · move the pointer or type a number · Enter or click: apply · Esc: cancel")
                       .arg(factor)
                       .arg(m_document->document().frameNumber(s.pivot));
    if (!s.fits)
        text += tr(" · two keys would land on one frame");
    const QFontMetrics fm(font());
    const QRect box(m_metrics.headerWidth + 6, viewport()->height() - fm.height() - 10,
                    std::min(fm.horizontalAdvance(text) + 12, viewport()->width() - m_metrics.headerWidth - 12), fm.height() + 6);
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 190));
    p.drawRoundedRect(box, 4, 4);
    p.setPen(s.fits ? QColor(Qt::white) : QColor(255, 140, 140));
    p.drawText(box.adjusted(6, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(text, Qt::ElideRight, box.width() - 12));
    p.restore();
}

} // namespace mothion::ui
