#pragma once

#include <QString>
#include <QStringList>

#include <functional>

namespace mothion::io {

// Makes what a .blend shows into a .glb at `out` that can be posed, with a Blender run in the background (see
// blender/export_model.py: a generated Rigify rig is cleaned up on the way). The .blend is not saved, nor are scripts it
// carries run. `cancelled`, if given, is asked every little while as Blender works, and stops it. False if it did not
// work: `error` says why (empty: cancelled). What the person should know of a model made is added to `warnings`.
bool exportBlendModel(const QString &blender, const QString &blend, const QString &out, QString *error,
                      QStringList *warnings, const std::function<bool()> &cancelled = {});

} // namespace mothion::io
