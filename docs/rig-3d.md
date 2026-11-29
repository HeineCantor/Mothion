# 3D layers: posing a rigged model

A **A **3D layer** shows rigged glTF models inside an ordinary cel. It is a time layer (one layer in every frame of its
cel), posed by dragging joints on the canvas and animated with its own keys. The design follows a static reading of
how CLIP STUDIO PAINT 5.0.4 poses its 3D models (CCD inverse kinematics, swing/twist joint limits, CPU linear blend
skinning). The algorithms are written from that description, not ported from decompiled code, and where this
implementation chooses differently it says so below.

The rig maths live in `src/core/rig3d/` (plain C++, no Qt). The document side is `src/core/document/ModelCel.h`, and
the canvas side is `src/canvas/ModelRenderer.*` and `src/canvas/ModelGizmo.*`. The dialogs are in
`src/ui/ModelDialogs.*`.

## Using it

- **New 3D layer**: the cube button in the Layers panel opens one or more `.glb` files, `.gltf` files that keep their
  buffers inside (data URIs), or `.blend` scenes (see *From Blender* below). The layer goes into the current cel. On an empty frame a drawing is made first
  (for the whole scene if the cel has none). The files are kept whole in the project. The layer takes part in the
  stack like any other (opacity, blend, order), but nothing is painted on it. The gizmo is there while it is the
  current layer.
- **Keys**: the Timeline shows a *3D pose* row under the layer. Unlike other cels, a change on a frame with no key
  is not left on the frame: it makes a key there, so each drag is its own undo step. The cel's own position, rotation and scale keys still
  move the whole cel.
- **Posing** (any tool, out of rig mode). The model is taken by its surface: the part a bone holds (the triangles it
  weighs most) lights up under the pointer, and a drag on it brings the point taken along with the pointer. The bones
  of a palm (named *palm* or *metacarpal*, under a *hand* or *wrist*; not the thumb's) count as their hand; in rig mode
  they still have their own dots. Each drag
  goes into the layer's Deform key on the current frame and is one undo step:
  - drag a part: IK of its limb. The chain is that bone and those above it up to where the skeleton forks (chest,
    pelvis) or to the first *Anchor*. The part of a root or of a pelvis moves the model;
  - **Shift**+drag: that bone alone turns. Bones above it marked *Follow* share the turn;
  - **Ctrl**+drag: the bone twists round itself, one degree per pointer step;
  - drag on nothing: the camera orbits round the model. **Alt**+drag pans and **Ctrl**+drag dollies. This is off
    while Transform or Move is the tool, so they still move the cel as a flat picture.
- **The 3D gizmo** (hidden while a joint, a model or the camera is dragged by itself): a click on a bone's part, or on a model's diamond (below its origin), chooses it and shows the gizmo.
  - Arrows move a joint along an axis, by IK of the limb above it. On a model they move the whole model.
  - Rings turn the bone (within its limits) or the model round an axis.
  - The square scales a model.
  - The **Local/World** tag switches between the bone's limit-frame axes (or the model's) and the world's.
  - Dragging the diamond moves the model across the view. A click on nothing lets go.
- **Several models**: the layer's menu (Layers panel or Timeline) has *Add models…* and *Remove model*. The models share the cel's
  camera and hide each other by depth. Each has its own position, rotation and uniform scale, keyed with the pose. At
  rest they stand side by side. Adding or removing one keeps the keys of the others and is one undo step.
- **Joint settings**: double-click a bone's part (or its dot in rig mode, where the bones show as dots and lines). The dialog sets anchor, follow, stiffness, soft limit zone, and twist and
  bend limits. In rig mode the chosen joint shows its limit frame: red along the bone, green and blue the two bend
  directions.
- **Blend shapes**: the layer's menu, *Blend shapes…*: one slider per morph target, keyed with the pose.

The cel's other channels (position, rotation, scale, opacity) work as on any cel: they move the rendered picture.

## From Blender

A `.blend` is made into a `.glb` by a Blender run in the background (`io::exportBlendModel`, with
`blender/export_model.py`), with the user's add-ons off and the file's own scripts not run. The `.blend` is not saved,
and the layer keeps no link to it: after changing the scene, add the model again. Blender is looked for as for the live
link, and asked for if it is not found.

What is **visible** in the scene is exported. Mirror modifiers are applied (not on meshes with shape keys: a warning
says so). A generated **Rigify** rig is cleaned up, because its plain export is no skeleton (arms, thighs and the face
hang loose from the armature): only the `DEF-` bones are kept, each hung from its deform parent, and the twist segments
of the limbs are merged into the first one with their weights.

## Data path

```
glTF bytes ─▶ rig3d::Model ─▶ Pose (from the Deform key) ─▶ FK ─▶ morph + skinning ─▶ OpenGL / CPU raster ─▶ cel image
 GltfLoader      nodes, skins,      rotations, places,       globalMatrices   posedMeshes      ModelRenderer     FrameRenderer
                 meshes (CSR)       morphs, camera
```

### Reading glTF (`GltfLoader`)

The model is read with [cgltf](https://github.com/jkuhlmann/cgltf) (MIT, fetched at a fixed release by CMake).
The loader takes the default scene's nodes, triangle meshes (positions, normals, the first UV set, the first joints and
weights set), morph targets, skins and the base colour of materials (factor and texture). Weights go into compressed
rows per vertex (CSR, zeros left out) and are made to add up to 1, as glTF requires. CSP does not renormalise in its
kernel; a file that breaks the rule would otherwise shrink toward the origin. Animations, cameras and lights are
ignored.

JSON numbers are parsed with `std::from_chars`, not cgltf's default `atof`. Under a locale with a decimal comma
(Italian, German) `atof` reads "0.8" as 0.

### The pose (`Pose`)

A pose is, per node, a local rotation (unit quaternion) and translation (scale stays as at rest), plus a weight per
blend shape and an orbit camera (yaw, pitch, distance, target, field of view). It is saved as plain numbers, which are
the cel's Deform key:

```
camera: yaw pitch distance tx ty tz fov │ node 0: qw qx qy qz tx ty tz │ node 1: … │ morph weights… │
model 0: tx ty tz qw qx qy qz scale │ model 1: …
```

The keys interpolate number by number, and a quaternion in between is normalised again (nlerp). The gizmo keeps each
quaternion on the same hemisphere as at the start of the drag, so neighbouring keys go the short way round. The rest
pose (the model as made, seen whole from the front) is kept as the cel's `Deformer::rest`, so the code that makes a
first key for a deformer works unchanged.

Several models are put together into one `rig3d::Model` (`Combine.cpp`), each a *part*: its nodes, blend shapes and
bones keep to their own range, and the part's placement is applied above its root nodes. IK chains stop at a root, so
they never cross models. Old keys carry no placements; they are padded on load.

### Skinning (`Skinning`), as in CSP

Linear blend skinning on the CPU, in double, with the vertices spread over the cores (`parallelFor`, 2048 a task). For
bone *b*, `M_b = global(b) · inverseBind(b)` and `N_b` is the inverse transpose of its 3×3:

```
p' = Σ_k w_k · (M_{b_k} · p) / h_k        h_k: the homogeneous w of that product (1 for affine)
n' = unit( Σ_k w_k · unit(N_{b_k} · n) )
```

The division by *w* is per bone, before the sum. Each bone's normal is made unit length before the sum, and the sum
again after. Blend shapes are added before skinning (`pos += w · Δpos`). A mesh with no skin is carried rigidly by its
node. A vertex with no weight stays where it was bound (a guard of this implementation).

### Joint limits (`JointLimit`)

A bone's rotation from its rest is expressed in its **limit frame**: x along the bone (towards its first child, or the
node's +y for a leaf, Blender's bone axis), y and z across it. It is then split into a **swing** (where x goes: the
direction *v*) and a **twist** round x before it: `R = swing(v) · twist(θ)`.

- **Twist**: an interval `[min, max]` with wrap-around. Outside it, the twist goes to the nearer end, measured round
  whichever way is shorter.
- **Swing**: seen in the stereographic projection from the pole −x, a bend of angle *a* towards y lands at
  `tan(a/2)`. The region is either a **rectangle** `[tan(aMin/2), tan(aMax/2)] × [tan(bMin/2), tan(bMax/2)]`, or a
  **stadium**: the same rectangle with its short sides replaced by half circles, which cuts off the corners (a bone bent
  fully both ways at once). On the sphere every edge is a circle `n·v = d`:
  - a rectangle side `P_y ≥ tan(θ/2)` is the plane `−sin(θ/2)·v_x + cos(θ/2)·v_y ≥ sin(θ/2)` (through the pole);
  - a stadium end, the disk `|P − C| ≤ r`, is `(1 − t)·v_x + 2C_y·v_y + 2C_z·v_z ≥ 1 + t` with `t = |C|² − r²`,
    divided by `√((1 + t)² + 4r²)`.

  Bends are capped at ±(π − 0.001), away from the pole. A free bend makes the region a rectangle. Two locked bends (min
  = max) leave only the twist.
- **Clamping a swing outside the region**: the nearest point of a small circle to *v* is
  `normalize(v − n·(n·v − g·d))` with `g = √((1 − (n·v)²)/(1 − d²))` (skipped when `|n·v| > 0.9999995`). **This
  implementation's choice**: it takes the truly nearest point of the region, the best (largest `v·u`) among the
  projections onto every edge that land in the region and the corners. The research describes CSP trying the violated
  bands in a fixed order, which is not always the nearest. A test checks the nearest point against a dense sampling of
  the region for six shapes.

### Inverse kinematics (`Ik`)

**CCD**, as in CSP. Up to 24 sweeps; each goes over the chain from the tip to the root. For joint *j* at *P*, with
`a = tip − P` and `b = target − P`:

1. skip if `|a|·|b|` or `|a × b|` is tiny (`1e-4` of the model's size, CSP's `1e-4` for a model of size 1);
2. `θ = acos(a·b / |a||b|) · (1 − stiffness)`, axis `unit(a × b)`;
3. turn the joint, then apply the **soft limit**, then the **hard limit**;
4. if the joint is limited, apply CSP's rejection test: if what is left of the turn moves the tip about an axis whose
   cosine with the asked axis is below 0.1, the step is taken back.

The solver's chain is the dragged joint's parent and up, to the root or to the first **anchor** (the canvas cuts
it at the limb, `limbChain`), and never past a node that is
not a bone of a skin (an "Armature" node). The CSP driver's habit of solving every other mouse event, and its
multi-effector reconciliation, are not reproduced: here there is one effector, solved from the pose the drag started
with on every event, so the result depends only on where the pointer is.

**Soft limit** (this implementation's design: the research leaves CSP's details open). Within `softZone` degrees of a
limit, a step that moves toward it is scaled to `max(0.1, margin/zone)` of the way (slerp), then clamped again.

**Aim with followers** (§6.6 of the research). A plain drag turns the parent to point the joint at the pointer. The
bones above it marked *Follow* (each while the one below also does) share the turn: from the top down each takes `1/n`
of the angle still left, so the parent, last, points the joint exactly.

**Twist**, as CSP's twist tool: ±1° for each pointer event, by the sign of `dx + dy`, within the twist limit.

### Drawing (`ModelRenderer`)

On the application's thread the posed mesh is drawn by OpenGL into an offscreen framebuffer with 4 samples per pixel:
ambient 0.35 plus 0.65 Lambert from the camera, in linear colour, written out in sRGB and premultiplied. Opaque
materials are drawn first, alpha-blended ones after. Elsewhere (another thread, no OpenGL, or `MOTHION_SOFTWARE_3D=1`)
`rig3d::rasterize` draws the same on the CPU: z-buffer, 2×2 samples, perspective-correct UVs. `FrameRenderer` keeps
each model cel's picture until its model, settings, pose or the page size change. It crops the picture to what it
covers and moves it with the cel's own keys and trajectory.

**A straight chain** pulled along itself by an arrow leaves CCD with no axis to turn about. When the target is not
reached, the gizmo tries again from a slight bend across the view and keeps the result if it comes nearer.

## File format

Format 26 saves 3D layers as time layers of the kind `model`, with two tables: `model_layers (layer, cel_id, joints,
motion)` and `model_layer_files (layer, position, file_name, model)`. The glTF bytes are kept whole. The joint
settings are JSON (only what differs from the defaults), and `motion` holds the pose keys. In memory each 3D layer
keeps its models and keys in a cel of its own (`doc::TimeLayer::model`). That cel is not one of the document's cels,
so the posing code is the same as for any cel.

Formats 22 to 25 had 3D model cels (`model_cels`, `added_models`). They open as a cel with one drawing for the whole
scene and a 3D layer, with the pose keys moved to the layer. A model that can no longer be read leaves a layer that
shows nothing.

## What is not done

- glTF files with external buffers (export a `.glb`); textures other than the base colour; animations in the file.
- CSP's PuruPuru spring physics (hair, cloth), its axis-reordering table, its solver for several effectors at once.
- CSP's own axis-constrained translation (`FUN_143a23d90`): the gizmo's arrows are this implementation's design.
- Validation against CSP itself: as the research says, it is static reading until a dynamic test confirms it.
