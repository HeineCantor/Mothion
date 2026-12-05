#pragma once

#include "core/document/Document.h"

#include <QString>

#include <memory>

namespace mothion::io {

// Mothion project files (.moth): an SQLite database, so a save is one
// transaction and the file can be inspected with any SQLite tool.
//
//   PRAGMA application_id  'MOTH'
//   PRAGMA user_version    format version (kProjectFormatVersion)
//   document   one row: canvas size, frame rate, scene length, paper color,
//              next ids to allocate, version of Mothion that saved it
//   cels       id, position (0 = bottom), name, visible, locked, opacity, blend
//   drawings   id, cel, name
//   layers     id, drawing, position (0 = bottom), name, visible, locked,
//              opacity, blend, kind ("raster", "perspective" or "vector"), perspective
//              (a perspective layer's grid, as a JSON object; else empty)
//   exposures  cel, start, length, drawing (the Timing runs)
//   thumbnail  one row: the preview file managers show (ProjectThumbnail.h)
//   tiles      layer, x, y (tile units), pixels: the 64×64 premultiplied
//              ARGB pixels as little-endian uint32, compressed with qCompress
//              (zlib with a 4-byte big-endian length in front)
//
// Format 1 had no layers in drawings: its "layers" table held the cels and
// its tiles belonged to drawings. Such a file opens with each drawing made
// of one layer. Format 2 had no kinds of layers: all of them are raster.
//
// Format 3 stored each tile's pixels as they are (deflated); format 4 filters them first, with the PNG
// "Paeth" predictor, which makes photographs and shaded drawings a fifth smaller.
//
// Format 5 adds the audio track: the table "audio" (at most one row) holds the sound file whole, as it was, and
// where and how it plays. Older files have none.
//
// Format 6 adds to it whether the sound is heard while the timeline is scrubbed (older files: it is).
//
// Format 7 adds the compositing network: the table "compositing" (at most one row) holds it as JSON text (see
// GraphData). Older files have none.
//
// Format 8 adds the camera: the table "camera" (at most one row) holds it as JSON text (see doc::Camera). Older
// files have none.
//
// Format 9 adds the masks of layers: the tables "masks" (the layers that have one) and "masktiles" (its pixels).
// Older files have none.
//
// Format 12 adds the Blender link of a cel rendered from a scene: the table "blender_links". Older files have none.
//
// Format 13 adds the layers clipped to the one below: the table "clipped_layers". Older files have none.
//
// Format 14 adds the trajectory cels (cels that are not drawn, only moved by their keys): the table "trajectory_cels".
// Older files have none.
//
// Format 15 adds the parent of a trajectory cel: the table "trajectory_parents". Older files have none.
//
// Format 17 adds the table "play_range": the Timeline's From and To (one row, none for the whole scene; a null last frame is the end of the scene).
// They are the scene's first and last frames now: a file saved since has a null last frame (the end is the frame count), and
// a last frame of an older file is where its scene ends.
// Format 16 adds the vector layers (kind "vector"): the table "vector_strokes" holds the strokes of each as JSON
// text (see doc::VectorStroke); their tiles are saved as the raster layers' are. Older files have none.
// Format 18 adds the table "symmetry": the axes of the brushes' symmetry, once placed.
// Format 19 adds the table "mouth_charts": the cels that are mouth charts, for the lip sync. Older files have none.
// Format 20 adds the deformation cels: the tables "deformer_cels" and "deformer_parts".
// Format 21 adds the time layers: the tables "time_layers" and "time_layer_places".
// Format 22 adds the 3D model cels: the table "model_cels" (the model's glTF file whole, and the settings of its bones).
// Older files have none.
//
// Format 23 had the cels that turn with the path of the trajectory they follow: the table "oriented_cels".
//
// Format 24 adds the trajectory a cel turns with, whether it follows it or not: the table "turning_cels", in place of
// "oriented_cels".
//
// Format 25 adds the models of a 3D model cel after its first: the table "added_models"; and, in the keys of such a
// cel, where each of its models stands (see rig3d::Pose).
//
// Format 26 has 3D layers in place of 3D model cels: the tables "model_layers" and "model_layer_files" in place of
// "model_cels" and "added_models"; those of an older file are read as cels with one 3D layer.
//
// Format 27 adds the layers shown in one color (see LayerProperties::tinted): the table "tinted_layers".
//
// Format 28 adds the number shown for the first frame (see Document::firstFrameNumber()): the table "frame_numbering"
// (one row, none for the usual 1).
//
// A save writes a new file next to the target and renames it over the old
// one at the end, so a failed save never damages the previous file.
inline constexpr int kProjectFormatVersion = 28;
inline constexpr char kProjectSuffix[] = "moth";
inline constexpr char kOldProjectSuffix[] = "mothion"; // what projects were named before; they still open

// Writes `document` to `path`. On failure returns false and sets `error`.
bool saveProject(const doc::Document &document, const QString &path, QString *error);

// Reads a project. On failure returns nullptr and sets `error`.
std::unique_ptr<doc::Document> loadProject(const QString &path, QString *error);

} // namespace mothion::io
