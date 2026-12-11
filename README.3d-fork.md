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

View modes: **Lit** (one light with shadows), **Flat**, **Wireframe**,
**Unlit** (texture only). The mesh list shows and hides meshes; *Isolate
selected* hides all others. The **UV** button toggles the UV layout overlay
on the 2D canvas (the selected mesh is drawn in orange).

## Known limits

- Dabs are placed in texture space, so brushes stretch where the UV layout is
  distorted and strokes restart when they cross a UV seam. Projection
  painting is the next milestone.
- The model is not saved with the document yet.

## Building

Build Krita as usual. The docker is built when Assimp 5 is found
(`libassimp-dev` on Debian/Ubuntu). Code: `plugins/dockers/viewport3d`.
Developer render check: configure with `-DKRITA_VIEWPORT3D_RENDER_TEST=ON`
and run `viewport3d_render_test model.obj /tmp/out`.
