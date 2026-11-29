#pragma once

#include "core/rig3d/JointLimit.h"
#include "core/rig3d/Model.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mothion::doc {

// The 3D model a 3D layer shows, as it was imported: the file's name and bytes (kept whole in the project, so it opens
// anywhere) and the model read from them. Never changed once made: cels and undo steps share it.
struct ModelSource
{
    std::string fileName;
    std::vector<std::uint8_t> bytes;
    std::shared_ptr<const rig3d::Model> model;
};

// A 3D layer cel's own (see CelProperties::model3d): its models, seen together by one camera, and what the person set for
// each of their nodes to pose them (one for each node; see rig3d::JointSettings). Its poses are the keys of its Deform
// channel (see rig3d::Pose); its rest is the models as they were made, kept as the cel's Deformer rest so a first key
// starts from it.
struct ModelRig
{
    std::vector<rig3d::JointSettings> joints;

    // The files, in the order they were put in; each is a part of model() (see rig3d::Part).
    const std::vector<std::shared_ptr<const ModelSource>> &sources() const { return m_sources; }
    // Sets the files (those with no model are left out) and puts their models together.
    void setSources(std::vector<std::shared_ptr<const ModelSource>> sources);

    bool isEmpty() const { return !m_model; }
    // All the models in one; the file's own for a single one.
    const rig3d::Model *model() const { return m_model.get(); }
    const std::shared_ptr<const rig3d::Model> &sharedModel() const { return m_model; }
    bool operator==(const ModelRig &o) const { return m_sources == o.m_sources && joints == o.joints; }

private:
    std::vector<std::shared_ptr<const ModelSource>> m_sources;
    std::shared_ptr<const rig3d::Model> m_model;
};

// The model read from a file's bytes, ready to share; nullptr (and `error` says why) if they are no model.
std::shared_ptr<const ModelSource> makeModelSource(std::string fileName, std::vector<std::uint8_t> bytes,
                                                   std::string *error = nullptr);
// The numbers of the model's rest pose (see rig3d::Pose::toNumbers()); none for an empty rig.
std::vector<double> modelRestPose(const ModelRig &rig);

} // namespace mothion::doc
