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

| Input | Action |
|---|---|
| Left drag / pen | paint on the model (toggle with the brush button) |
| Middle drag, Alt+left drag | orbit |
| Right drag, Shift+middle drag | pan |
| Wheel | zoom |
| Ctrl+click | select the mesh under the cursor |
| F | frame the model |

Paint modes:

- **Projection** (default): the brush paints in screen space, like on the 2D
  canvas, and the stroke is projected onto the model when you lift the pen.
  Brushes keep their shape on the surface and strokes cross UV seams. Brush
  size is in screen pixels, so a bigger 3D Viewport gives finer detail. The
  camera is frozen while a stroke is in progress. The whole stroke is one
  undo step and uses the preset's blending mode, the selection and alpha lock.
- **UV space**: dabs are placed directly in the texture. Faster feedback on
  the 2D canvas, but dabs stretch with the UV layout and stop at seams.

View modes: **Lit** (one light with shadows), **Flat**, **Wireframe**,
**Unlit** (texture only). The mesh list shows and hides meshes; *Isolate
selected* hides all others. The **UV** button toggles the UV layout overlay
on the 2D canvas (the selected mesh is drawn in orange).

## Known limits

- In projection mode the 2D canvas updates when the stroke ends, not during it.
- Projection goes through 8-bit sRGB, so 16-bit and float documents lose
  some precision in painted areas.
- The model is not saved with the document yet.

## Windows download (no compiling)

GitHub Actions builds Windows on every push to `main`
(`.github/workflows/windows-build.yml`). Open the repository's **Actions**
tab, pick the latest "Windows build" run and download the zip under
**Artifacts**. Unzip it to a short path such as `C:\Krita3D` and run
`Krita 3D.cmd` (not `bin\\krita.exe` directly, it needs the paths the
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
