/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_WIDGET_H
#define VIEWPORT3D_WIDGET_H

#include <QOpenGLExtraFunctions>
#include <QOpenGLWidget>
#include <QMatrix4x4>
#include <QPointer>
#include <QElapsedTimer>
#include <QImage>
#include <QRect>
#include <QScopedPointer>
#include <QTimer>
#include <QVector>

#include <kis_types.h>

#include "ModelLoader.h"

class QOpenGLShaderProgram;
class QOpenGLBuffer;
class QOpenGLVertexArrayObject;
class QOpenGLFramebufferObject;
class QTabletEvent;
class Viewport3DStrokeController;

/**
 * OpenGL view of the imported model. The open Krita document's composited
 * image is used as the model's texture and is kept in sync with every edit.
 */
class Viewport3DWidget : public QOpenGLWidget, protected QOpenGLExtraFunctions
{
    Q_OBJECT
public:
    enum ViewMode {
        Lit = 0,       ///< textured, one directional light with shadows
        Flat,          ///< textured, faceted lighting, no shadows
        Wireframe,     ///< triangle edges only
        Unlit          ///< texture only
    };
    Q_ENUM(ViewMode)

    /// Texture maps of a texture set (one material or mesh group).
    enum TextureMap { ColorMap = 0, RoughnessMap, MetallicMap, HeightMap, EmissionMap, MapCount };

    /// Where a texture map comes from: the projection of a node, or the whole image.
    struct TextureSource {
        KisNodeWSP node;
        bool imageProjection {false};
        bool isNull() const { return !node && !imageProjection; }
        bool operator==(const TextureSource &other) const {
            return node.data() == other.node.data() && imageProjection == other.imageProjection;
        }
        bool operator!=(const TextureSource &other) const { return !(*this == other); }
    };
    struct TextureSetSources {
        TextureSource maps[MapCount];
    };

    struct PickResult {
        int mesh {-1};
        float u {0};
        float v {0};
        bool isValid() const { return mesh >= 0; }
    };

    struct CameraState {
        QVector3D target;
        float yaw {35.0f};
        float pitch {20.0f};
        float distance {3.0f};
    };

    explicit Viewport3DWidget(QWidget *parent = nullptr);
    ~Viewport3DWidget() override;

    void setModel(const Viewport3DModel &model);
    const Viewport3DModel &model() const { return m_model; }

    void setImage(KisImageWSP image);

    /// Textures of each texture set and the set every mesh uses (-1: none).
    /// By default every mesh shows the whole image as its color.
    void setTextureSets(const QVector<TextureSetSources> &sets, const QVector<int> &meshSet);
    /// Meshes strokes may land on, on top of visibility and selection. Empty: all.
    void setPaintableMeshes(const QVector<bool> &paintable);

    bool isOrthographic() const { return m_ortho; }
    void setOrthographic(bool ortho);
    /// Height map bump strength, 0..1.
    void setBumpStrength(float strength);
    float bumpStrength() const { return m_bumpStrength; }
    bool environmentLight() const { return m_envLight; }
    void setEnvironmentLight(bool on);
    bool isGridVisible() const { return m_gridVisible; }
    void setGridVisible(bool on);

    /// Mirror strokes across the model's center plane on X.
    bool symmetryX() const { return m_symmetryX; }
    void setSymmetryX(bool on);
    /// The surface point mirrored across X from the one under @p widgetPos.
    PickResult mirrorPick(const QPointF &widgetPos);

    CameraState cameraState() const;
    void setCameraState(const CameraState &state);

    ViewMode viewMode() const { return m_viewMode; }
    void setViewMode(ViewMode mode);

    bool isMeshVisible(int index) const;
    void setMeshVisible(int index, bool visible);

    /// The mesh selected last, -1 if none.
    int selectedMesh() const { return m_selectedMesh; }
    void setSelectedMesh(int index);
    /// All selected meshes; strokes land on these only (all visible meshes if none).
    QVector<int> selectedMeshes() const { return m_selectedMeshes; }
    void setSelectedMeshes(const QVector<int> &meshes);

    /// Mesh index and texture coordinate under a widget position.
    PickResult pick(const QPointF &widgetPos);

    /// Image pixel position of a pick result, if the mesh has UVs and an image is set.
    bool imagePosition(const PickResult &pick, QPointF *imagePos) const;

    /// Strokes land on the selected mesh only, or on every visible mesh when none is selected.
    bool isMeshPaintable(int index) const;
    /// Name of the mesh strokes land on, empty when all visible meshes take paint.
    QString paintTargetName() const;
    /// Texture set and map strokes go to, shown in the corner.
    void setPaintTargetHint(const QString &hint);
    /// Screen (device) pixels per texture pixel on the surface under a device position, 0 if none.
    qreal devicePixelsPerTexel(const QPointF &devicePos);

    // --- projection painting -------------------------------------------
    // The brush paints into a screen-sized buffer that starts out as the
    // active layer seen through the camera. While the stroke runs, the
    // changed part of the buffer is projected back through the mesh into
    // texture space and written to the layer.

    /// Size in device pixels of the screen buffer strokes are painted into.
    QSize strokeBufferSize() const;
    /// Updates the copy of the active layer used as the stroke background.
    /// @p image covers the area at @p offset of a layer of @p size.
    void updateLayerTexture(const QImage &image, const QPoint &offset, const QSize &size);
    /// Freezes the camera, captures scene depth and renders the layer as the
    /// camera sees it into @p background (straight RGBA, rows top-down).
    bool beginProjectionStroke(QImage *background);
    /// The stroke buffer's starting content, as it will come back from updateProjectionStroke().
    void setProjectionReference(const QImage &image);
    /// Uploads part of the stroke buffer. @p image is straight-alpha RGBA, covering @p rect.
    void updateProjectionStroke(const QImage &image, const QRect &rect);
    /// Projects the part of the stroke buffer under @p screenRect into texture space.
    /// @p color: straight RGBA; @p weight: write weight in red; both cover @p textureRect
    /// of a texture of @p textureSize, in image orientation.
    bool bakeProjection(const QRect &screenRect, const QSize &textureSize,
                        QImage *color, QImage *weight, QRect *textureRect);
    void endProjectionStroke();
    bool isProjectionStrokeActive() const { return m_projActive; }

    /// Painting on the model: left drag paints when a controller is set and painting is enabled.
    void setStrokeController(Viewport3DStrokeController *controller);
    bool isPaintingEnabled() const { return m_paintingEnabled; }
    void setPaintingEnabled(bool enabled);

public Q_SLOTS:
    void frameAll();
    void resetView();

Q_SIGNALS:
    void selectedMeshChanged(int index);
    /// The camera moved.
    void cameraChanged();
    void orthographicChanged(bool ortho);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void enterEvent(QEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool event(QEvent *event) override;
    void tabletEvent(QTabletEvent *event) override;
    void showEvent(QShowEvent *event) override;

private Q_SLOTS:
    void slotImageUpdated(const QRect &rect);
    void slotImageSizeChanged();
    void slotFlushTextureUpdates();

private:
    struct GpuMesh;

    QString shaderHeader() const;
    bool textureUpdatesWanted() const;
    bool buildPrograms();
    void uploadMeshes();
    void releaseMeshes();
    void uploadTextures(const QRect &rect);
    void releaseTextures();
    void drawGrid(const QMatrix4x4 &viewProj);
    bool mirrorImagePosition(const QPointF &pos, QPointF *imagePos);
    QMatrix4x4 mirrorMatrix() const;
    void ensureShadowMap();
    void renderShadowMap(const QMatrix4x4 &lightMatrix);
    void drawMesh(int index);
    void viewChanged();
    void renderPickCache();
    void paintOverlay();
    void updateBrushOutline();
    QRect textureRectForScreenRect(const QRect &screenRect, const QSize &textureSize) const;

    // navigation
    void orbit(float yawDelta, float pitchDelta);
    void zoom(float factor);
    void setView(float yaw, float pitch);
    bool handlesKey(QKeyEvent *event) const;

    // pointer input shared by mouse and pen
    bool ignoreMouseEvent(QMouseEvent *event) const;
    void pointerPress(const QPointF &pos, Qt::MouseButton button, Qt::KeyboardModifiers mods, QEvent *event);
    void pointerMove(const QPointF &pos, QEvent *event);
    void pointerRelease(const QPointF &pos, Qt::MouseButton button);

    // painting
    bool paintablePosition(const QPointF &pos, QPointF *imagePos);
    bool startStrokeAt(const QPointF &pos, QEvent *event);
    bool paintPress(const QPointF &pos, QEvent *event);
    void paintMove(const QPointF &pos, QEvent *event);
    void paintRelease();

    QMatrix4x4 viewMatrix() const;
    QMatrix4x4 projectionMatrix() const;
    QVector3D eyePosition() const;
    QVector3D lightDirection() const;
    QMatrix4x4 lightMatrix() const;

private:
    Viewport3DModel m_model;
    QVector<bool> m_meshVisible;
    int m_selectedMesh {-1};
    QVector<int> m_selectedMeshes;
    ViewMode m_viewMode {Lit};

    QVector<GpuMesh*> m_gpuMeshes;
    bool m_meshesDirty {false};

    QScopedPointer<QOpenGLShaderProgram> m_mainProgram;
    QScopedPointer<QOpenGLShaderProgram> m_depthProgram;
    QScopedPointer<QOpenGLShaderProgram> m_pickProgram;
    QScopedPointer<QOpenGLShaderProgram> m_bakeProgram;
    QScopedPointer<QOpenGLShaderProgram> m_backgroundProgram;
    QScopedPointer<QOpenGLShaderProgram> m_gridProgram;
    bool m_glReady {false};

    // shadow map
    GLuint m_shadowFbo {0};
    GLuint m_shadowTex {0};
    bool m_shadowDirty {true};
    static constexpr int ShadowMapSize = 2048;

    // document textures, per texture set and map
    struct GpuTexture {
        TextureSource source;
        GLuint tex {0};
        QSize size;
        bool needsFull {true};
    };
    struct GpuTextureSet {
        GpuTexture maps[MapCount];
    };
    KisImageWSP m_image;
    QVector<GpuTextureSet> m_sets;
    QVector<int> m_meshSet;
    QVector<bool> m_paintableMeshes;
    QRect m_pendingTextureRect;
    QTimer m_textureTimer;
    QTimer m_mipmapTimer;

    // copy of the active layer, background of projection strokes
    GLuint m_layerTex {0};
    QSize m_layerTexSize;

    // camera (orbit)
    QVector3D m_target;
    float m_yaw {35.0f};
    float m_pitch {20.0f};
    float m_distance {3.0f};
    float m_sceneRadius {1.0f};
    bool m_ortho {false};

    // display
    bool m_envLight {true};
    float m_bumpStrength {0.5f};
    bool m_gridVisible {true};
    GLuint m_gridVao {0};
    GLuint m_gridVbo {0};
    int m_gridVertexCount {0};
    bool m_gridDirty {true};
    bool m_symmetryX {false};
    QString m_paintTargetHint;

    // interaction
    enum class Drag { None, Orbit, Pan, Zoom, Click, Paint };
    Drag m_drag {Drag::None};
    QPointF m_lastPointerPos;
    QPointF m_pressPos;
    QPointF m_hoverPos {-1, -1};
    bool m_spaceHeld {false};
    bool m_pressShift {false};
    bool m_outlineValid {false};
    qreal m_outlineDiameter {0.0};
    QElapsedTimer m_tabletReleaseTimer;

    // pick buffers, re-rendered only when the view changes
    bool m_pickCacheValid {false};
    QImage m_pickIds;
    QImage m_pickUVs;
    QImage m_pickMirrorIds;  ///< mirrored geometry, when symmetry is on
    QImage m_pickMirrorUVs;

    Viewport3DStrokeController *m_strokeController {nullptr};
    bool m_paintingEnabled {true};
    bool m_strokeOnSurface {false};
    QPointF m_lastStrokeImagePos;
    QPointF m_lastMirrorImagePos;
    bool m_lastMirrorValid {false};
    bool m_tabletDown {false};

    // projection stroke
    bool m_projActive {false};
    GLuint m_strokeTex {0};
    GLuint m_refTex {0};
    QScopedPointer<QOpenGLFramebufferObject> m_bakeFbo;
    GLuint m_strokeDepthTex {0};
    GLuint m_strokeDepthFbo {0};
    QSize m_strokeSize;
    QMatrix4x4 m_strokeViewProj;
    QVector3D m_strokeEye;
    float m_strokeNear {0.1f};
    float m_strokeFar {100.0f};
    bool m_strokeOrtho {false};
    QVector3D m_strokeViewDir;
};

#endif
