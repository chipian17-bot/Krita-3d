# Krita 3D painting fork

This is Krita with a **3D Viewport** docker: import a model, see it next to
the 2D canvas, and paint on it with Krita's own brushes and layers. The open
document is the model's texture, so layers, blending modes, selections and
undo work as usual.

## Using it

1. Create or open a document to use as the texture (for example 2048x2048).
2. Settings > Dockers > **3D Viewport**.
3. Click the folder button and import a model (OBJ, FBX, glTF/GLB, DAE, PLY,
   STL and anything else Assimp reads). The model needs UVs to be painted.
4. Paint on the model with the left mouse button or the pen.
5. Save the document as .kra: the model, the camera, hidden meshes and the
   docker's options are saved inside it and come back when you reopen it
   (the original model file is no longer needed).

Strokes land on the **selected mesh** only (its name is shown in the top left
corner of the viewport). With nothing selected, all visible meshes take paint.
Select a mesh with Ctrl+click or in the mesh list; *Select none* or Ctrl+click
on empty space goes back to all meshes.

| Input | Action |
|---|---|
| Left drag / pen | paint (toggle with the brush button) |
| Space + drag | orbit |
| Shift+Space + drag | pan |
| Ctrl+Space + drag | zoom |
| Middle drag, Alt + left drag | orbit |
| Right drag, Shift + middle drag, Alt + middle drag | pan |
| Alt + right drag, wheel | zoom |
| Ctrl+click | select the mesh under the cursor (empty space: deselect) |
| F / Home | frame the model / reset the view |
| Arrow keys, + / - | orbit in steps, zoom |
| Numpad 1 / 3 / 7 | front / right / top view (with Ctrl: back / left / bottom) |
| Numpad 5 | perspective / orthographic |

The keys work while the cursor is over the viewport. The pen's side buttons
act like the middle and right mouse buttons. The **?** button shows this list.

### Texture sets and maps (several materials or UV layouts)

Click **Texture groups** (second row of the docker) after importing a model.

- **With meshes selected** (Ctrl/Shift+click in the mesh list, or
  Ctrl+Shift+click in the viewport to add meshes): each selected mesh is
  separated into a layer group of its own. It starts as a copy of the group it
  was in (or of the layers painted so far), so it keeps its look. Meshes that
  have no group yet stay together in one **Shared** group. Do it again later
  to separate more meshes.
- **With nothing selected**: one group per material; a mesh without a named
  material gets its own group.

The mesh list shows each mesh's set. Each set group holds five map groups
(a PBR metallic/roughness set): **Color**, **Roughness** (gray, white =
rough), **Metallic** (black = not metal, white = metal), **Height** (50% gray
= flat, lighter raises, darker carves in) and **Emission**. The first time,
the layers already in the document move into the Color group. Add any
layers, masks or blending modes inside a map group as usual.

- Selecting a mesh (Ctrl+click or the mesh list) makes its set active: the
  2D canvas then shows that set's layers with its UV layout, and the top layer
  of the active map becomes the layer you paint on. Picking a layer in the
  Layers docker switches the set and map to follow it.
- Other sets, and the other maps of the active set, are hidden **on the 2D
  canvas only** (their group opacity is set to 0%; it comes back when they are
  active again). The 3D view always shows every set with all its maps.
- The **map** drop-down (Color / Roughness / Metallic / Height / Emission)
  picks the map to paint.
- Strokes only land on meshes of the active set (or the selected mesh).
- The 3D view shades with PBR (GGX metallic/roughness, like Blender,
  Unity, Unreal and glTF). Height shows as bumps; the display menu has a
  **Height bumps** slider. Emission adds its color on top of the lighting.

### Symmetry

**Mirror X** (the mirror button, UV space mode): every stroke is repeated on
the other side of the model, mirrored across the center of the model on X.
It works through UVs, so the two sides can use different parts of the
texture. The model should be symmetric for the result to line up.

### Display

The display button (next to the view mode) has **Environment light** (soft
studio light and reflections, so roughness shows), **Grid** and what the
model shows: **Material** (all maps), **Active map only** or **Active layer
only**. The eye button in the second row is a quick toggle between the full
material and the layer you are painting. **Ortho** switches to an
orthographic camera (also numpad 5).

**Export texture** (the export button): saves the merged image as PNG, TGA
or JPEG with seam padding. With texture groups, it writes one file per set
and map instead, named `<name>_<set>_<map>.png` (emission over black), plus
a `<name>_<set>_Normal.png` normal map made from the height map (OpenGL
convention, green up; flip green for DirectX engines such as Unreal). Colors at the edges of the UV islands are extended
outward by the number of pixels you choose (16 by default), so filtering and
mipmaps in game engines or Blender don't pull in background color and show
lines along the seams. Only meshes that are shown count. The document itself
is not changed.

Paint modes:

- **UV space** (default): dabs are placed directly in the texture. Dabs
  stretch with the UV layout and stop at seams.
- **Projection**: the brush paints in screen space, exactly like on
  the 2D canvas, over the active layer as the camera sees it. Blending modes,
  color mixing and smudging work on the real layer content, and the stroke
  shows up on the model and on the 2D canvas while you paint. Brushes keep
  their shape on the surface and strokes cross UV seams. The camera is frozen
  while a stroke is in progress. The whole stroke is one undo step and
  respects the selection and alpha lock.

**Brush size lock** (projection mode, the button next to the paint mode, on by default): the
brush size is measured in texture pixels, so a 40 px brush covers the same
area of the model however far you zoom in or out. Turn it off to measure the
size in screen pixels instead. The circle under the cursor shows the size.

View modes: **Lit** (one light with shadows), **Flat**, **Wireframe**,
**Unlit** (texture only). The mesh list shows and hides meshes; *Isolate
selected* hides all others. The **UV** button toggles the UV layout overlay
on the 2D canvas (the selected mesh is drawn in orange).

## Known limits

- All texture sets share the document's size.
- Symmetry works in UV space mode only.

- Projection goes through 8-bit sRGB, so 16-bit and float documents lose
  some precision in painted areas.

## Windows download (no compiling)

GitHub Actions builds Windows on every push to `main`
(`.github/workflows/windows-build.yml`). Open the repository's **Actions**
tab, pick the latest "Windows build" run and download the zip under
**Artifacts**. Unzip it to a short path such as `C:\Krita3D` and run
`Krita 3D.cmd` (not `bin\krita.exe` directly, it needs the paths the
launcher sets). Pushing a tag like `v0.1.0` also publishes the zip as a
Release. The first build can take most of the 6-hour job limit; if it times
out, press "Re-run jobs": it continues from the saved caches.

## Building on Windows

Krita builds on Windows with the LLVM-MinGW compiler and Krita's prebuilt
dependencies. Opening the folder in Visual Studio does not work (Krita does
not support MSVC, and the dependencies such as Qt and ECM are not on your
machine yet).

1. Install **Git** (https://git-scm.com/download/win), **CMake 3.31.x**
   (https://cmake.org/download/, not 4.x; tick "Add CMake to the PATH") and
   **Python 3.13** (https://www.python.org/downloads/, 64-bit installer).
2. Put this repository at `C:\krita-dev\krita` (short path, no spaces):
   `git clone https://github.com/chipian17-bot/Krita-3d.git C:\krita-dev\krita`
   or extract the ZIP there.
3. Open **Command Prompt** (not PowerShell) and run
   `C:\krita-dev\krita\build-tools\windows\build-krita-3d.cmd`.
   It downloads the compiler, Ninja and Krita's dependencies, builds Assimp,
   then builds and installs Krita into `C:\krita-dev\_install`. The first run
   needs several GB of downloads and 1-3 hours of compiling. Running it again
   only rebuilds what changed.
4. Start Krita with `C:\krita-dev\run-krita-3d.cmd`.

## Building on Linux / macOS

Build Krita as usual. The docker is built when Assimp 5 is found
(`libassimp-dev` on Debian/Ubuntu). Code: `plugins/dockers/viewport3d`.
Developer render check: configure with `-DKRITA_VIEWPORT3D_RENDER_TEST=ON`
and run `viewport3d_render_test model.obj /tmp/out`.
