"""Export what a .blend shows as a .glb that Mothion can pose.

Mothion runs this itself for a .blend chosen as a 3D model (see src/io/BlenderModel.cpp); by hand:

    blender character.blend --background --python export_model.py -- character.glb

A generated Rigify rig is cleaned up on the way: only its deform bones, hung from one another as a skeleton, the twist
segments of the limbs merged. It works on the file in memory and never saves it, so the .blend stays as it is: do not run
it from Blender's text editor on a file you are going to save. Lines starting with "MOTHION " are read by Mothion.
"""
import re
import sys

import bpy

SEGMENT = re.compile(r"^(DEF-(?:upper_arm|forearm|thigh|shin)\.[LR](?:\.[A-Za-z_]+)?)\.\d{3}$")


def fail(message):
    print("MOTHION ERROR:", message, flush=True)
    sys.exit(1)


def warn(message):
    print("MOTHION WARNING:", message, flush=True)


def apply_mirrors(meshes):
    """A mirror not applied would leave half of the character out. (With shape keys Blender cannot apply it.)"""
    for mesh in meshes:
        mirrors = [m.name for m in mesh.modifiers if m.type == "MIRROR" and m.show_viewport]
        if not mirrors:
            continue
        if mesh.data.shape_keys:
            warn("'%s' has a Mirror modifier and shape keys: apply the mirror in Blender, or half of it is missing"
                 % mesh.name)
            continue
        mesh.data = mesh.data.copy()
        bpy.context.view_layer.objects.active = mesh
        for name in mirrors:
            bpy.ops.object.modifier_apply(modifier=name)


def export(objects):
    bpy.ops.object.select_all(action="DESELECT")
    for item in objects:
        item.select_set(True)
    bpy.ops.export_scene.gltf(
        filepath=out,
        export_format="GLB",
        use_selection=True,
        export_animations=False,
        export_influence_nb=4,            # Mothion reads four bones for each vertex
        export_try_sparse_sk=False,       # and no sparse accessors (shape keys)
        export_draco_mesh_compression_enable=False,
    )


out = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else None
if not out:
    fail("give the output file after --")

if bpy.context.object and bpy.context.object.mode != "OBJECT":
    bpy.ops.object.mode_set(mode="OBJECT")
shown = [o for o in bpy.context.view_layer.objects if o.visible_get()]
rigs = [o for o in shown if o.type == "ARMATURE" and any(b.name.startswith("DEF-") for b in o.data.bones)]
if len(rigs) > 1:
    fail("there are %d Rigify rigs: leave only one visible" % len(rigs))

if not rigs:  # nothing to clean up: what is visible, as it is
    meshes = [o for o in shown if o.type == "MESH"]
    if not meshes:
        fail("there is no visible mesh")
    apply_mirrors(meshes)
    export(meshes + [o for o in shown if o.type in ("ARMATURE", "EMPTY")])
    sys.exit(0)

rig = rigs[0]
meshes = [o for o in shown
          if o.type == "MESH" and any(m.type == "ARMATURE" and m.object == rig for m in o.modifiers)]
if not meshes:
    fail("no visible mesh is bound to '%s' by an Armature modifier" % rig.name)
for item in shown:
    if item.type == "MESH" and item not in meshes and item.parent == rig:
        warn("'%s' hangs from the rig without an Armature modifier: it is left out" % item.name)
apply_mirrors(meshes)

bones = rig.data.bones
deform = {b.name for b in bones if b.name.startswith("DEF-") and b.use_deform}

# The twist segments of the limbs go into their first bone: IK would otherwise bend the middle of an arm.
merged = {}
for name in deform:
    match = SEGMENT.match(name)
    if match and match.group(1) in deform:
        merged[name] = match.group(1)
for mesh in meshes:
    for part, whole in merged.items():
        source = mesh.vertex_groups.get(part)
        if source is None:
            continue
        target = mesh.vertex_groups.get(whole) or mesh.vertex_groups.new(name=whole)
        for vertex in mesh.data.vertices:
            for group in vertex.groups:
                if group.group == source.index:
                    target.add([vertex.index], group.weight, "ADD")
        mesh.vertex_groups.remove(source)
kept = deform - set(merged)


def new_parent(bone):
    """The deform bone this one hangs from: Rigify parents DEF bones to ORG ones."""
    p = bone.parent
    while p:
        name = merged.get(p.name, p.name)
        if name.startswith("ORG-"):
            twin = "DEF-" + name[4:]
            name = merged.get(twin, twin)
        if name in kept and name != bone.name:
            return name
        p = p.parent
    return None


parents = {name: new_parent(bones[name]) for name in kept}

# Nothing may drive the bones any more.
rig.animation_data_clear()
rig.data.animation_data_clear()
for pose_bone in rig.pose.bones:
    for constraint in list(pose_bone.constraints):
        pose_bone.constraints.remove(constraint)
    pose_bone.matrix_basis.identity()

bpy.ops.object.select_all(action="DESELECT")
rig.select_set(True)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
edit = rig.data.edit_bones
for bone in edit:
    bone.use_connect = False
for name, parent in parents.items():
    edit[name].parent = edit[parent] if parent else None
for bone in list(edit):
    if bone.name not in kept:
        edit.remove(bone)
bpy.ops.object.mode_set(mode="OBJECT")

export(meshes + [rig])
loose = sorted(n for n, p in parents.items() if p is None)
print("EXPORTED %d bones, %d twist segments merged, roots: %s" % (len(kept), len(merged), ", ".join(loose)))
