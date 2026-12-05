#pragma once

#include "core/document/Ids.h"
#include "core/document/Tile.h"

#include <cstddef>
#include <set>
#include <vector>

namespace mothion::doc {

class Document;

// What a command changed, so views refresh only what they must.
struct ChangeSet
{
    struct Pixels
    {
        CelId cel = kNoId;
        DrawingId drawing = kNoId;
        LayerId layer = kNoId;
        std::vector<TileCoord> tiles;
    };

    bool structure = false;     // cels, drawings, layers, timing or document properties
    bool camera = false;        // the camera: its keys or whether it is on
    bool markers = false;       // the timeline's markers
    bool motion = false;        // the keys or the pivot of a cel's motion
    std::vector<Pixels> pixels; // painted tiles

    bool isEmpty() const { return !structure && !camera && !markers && !motion && pixels.empty(); }
    void merge(ChangeSet other)
    {
        structure = structure || other.structure;
        camera = camera || other.camera;
        markers = markers || other.markers;
        motion = motion || other.motion;
        for (Pixels &p : other.pixels)
            pixels.push_back(std::move(p));
    }
};

// For UI labels ("Undo stroke"); the core stays free of display strings.
enum class CommandKind {
    Paint,
    AddDrawing,
    RemoveDrawing,
    ChangeTiming,
    AddCel,
    RemoveCel,
    MoveCel,
    ChangeCelProperties,
    AddLayer,
    RemoveLayer,
    MoveLayer,
    ChangeLayerProperties,
    ImportImage,
    ImportSequence,
    UpdateSequence,
    ClearLayer,
    Move,
    Select,
    CutToLayer,
    CopyToLayer,
    Fill,
    Transform,
    Paste,
    SplitFrame,
    InsertInbetween,
    MoveFrames,
    PasteFrames,
    MergeLayers,
    PasteLayers,
    Blend,
    Liquify,
    Shape,
    SetAudio,
    ChangeAudio,
    EditCompositing,
    Tween,
    EditCamera,
    SceneLength,
    ShiftFrames,
    ChangeMask,
    EditMarkers,
    Flip,
    EditMotion,
    EditDeformer,
    EditModel,
    EditBlenderLink,
    AdjustColor,
    RenameDrawing,
    SetMouthShape,
    MouthChart,
    LipSync,
    AddTimeLayer,
    RemoveTimeLayer,
    EditTimeLayer,
};

// An undoable change to a Document.
//
// apply() does (and redoes) the change, revert() undoes it; each is called
// only when the document is in the matching state, as History guarantees.
// Anything a command needs to redo exactly (new ids, removed cels or
// drawings, old tiles) is captured when it is created or first applied.
class Command
{
public:
    virtual ~Command() = default;

    virtual CommandKind kind() const = 0;
    virtual ChangeSet apply(Document &doc) = 0;
    virtual ChangeSet revert(Document &doc) = 0;

    // The cels whose drawings, layers, frames or motion it changes (or that it takes away), added to `cels`: what a locked
    // cel refuses. Its name, looks and place in the stack are not among them.
    virtual void addChangedCels(std::set<CelId> &) const {}

    // Approximate memory kept alive by this command (for History limits).
    virtual std::size_t memoryBytes() const { return 256; }
};

} // namespace mothion::doc
