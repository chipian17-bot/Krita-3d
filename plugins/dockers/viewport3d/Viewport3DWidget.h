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

    struct PickResult {
        int mesh {-1};
        float u {0};
        float v {0};
        bool isValid() const { return mesh >= 0; }
    };

    explicit Viewport3DWidget(QWidget *parent = nullptr);
    ~Viewport3DWidget() override;

    void setModel(const Viewport3DModel &model);
    const Viewport3DModel &model() const { return m_model; }

    void setImage(KisImageWSP image);

    ViewMode viewMode() const { return m_viewMode; }
    void setViewMode(ViewMode mode);

    bool isMeshVisible(int index) const;
    void setMeshVisible(int index, bool visible);

    int selectedMesh() const { return m_selectedMesh; }
    void setSelectedMesh(int index);

    /// Mesh index and texture coordinate under a widget position.
    PickResult pick(const QPointF &widgetPos);

    /// Image pixel position of a pick result, if the mesh has UVs and an image is set.
    bool imagePosition(const PickResult &pick, QPointF *imagePos) const;

    // --- projection painting -------------------------------------------
    // The brush paints into a screen-sized buffer. While the stroke runs the
    // buffer is shown on the model directly; at the end it is projected
    // through the mesh into texture space.

    /// Size in device pixels of the screen buffer strokes are painted into.
    QSize strokeBufferSize() const;
    /// Freezes the camera, captures scene depth and allocates the stroke buffer.
    bool beginProjectionStroke();
    /// Uploads part of the stroke buffer. @p image is straight-alpha RGBA, covering @p rect.
    void updateProjectionStroke(const QImage &image, const QRect &rect);
    /// Projects the stroke buffer into a texture of @p textureSize (image orientation,
    /// straight alpha, padded across UV seams). @p bbox receives the touched area.
    QImage bakeProjectionStroke(const QSize &textureSize, QRect *bbox);
    void endProjectionStroke();
    bool isProjectionStrokeActive() const { return m_projActive; }

    /// Painting on the model: left drag paints when a controller is set and painting is enabled.
    void setStrokeController(Viewport3DStrokeController *controller);
    bool isPaintingEnabled() const { return m_paintingEnabled; }
    void setPaintingEnabled(bool enabled);

public Q_SLOTS:
    void frameAll();

Q_SIGNALS:
    void selectedMeshChanged(int index);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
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
    void uploadTexture(const QRect &rect);
    void ensureShadowMap();
    void renderShadowMap(const QMatrix4x4 &lightMatrix);
    void drawMesh(int index);
    void viewChanged();
    void renderPickCache();

    // painting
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
    ViewMode m_viewMode {Lit};

    QVector<GpuMesh*> m_gpuMeshes;
    bool m_meshesDirty {false};

    QScopedPointer<QOpenGLShaderProgram> m_mainProgram;
    QScopedPointer<QOpenGLShaderProgram> m_depthProgram;
    QScopedPointer<QOpenGLShaderProgram> m_pickProgram;
    QScopedPointer<QOpenGLShaderProgram> m_bakeProgram;
    bool m_glReady {false};

    // shadow map
    GLuint m_shadowFbo {0};
    GLuint m_shadowTex {0};
    static constexpr int ShadowMapSize = 2048;

    // document texture
    KisImageWSP m_image;
    GLuint m_texture {0};
    QSize m_textureSize;
    QRect m_pendingTextureRect;
    bool m_textureNeedsRealloc {false};
    QTimer m_textureTimer;

    // camera (orbit)
    QVector3D m_target;
    float m_yaw {35.0f};
    float m_pitch {20.0f};
    float m_distance {3.0f};
    float m_sceneRadius {1.0f};

    // interaction
    enum class Drag { None, Orbit, Pan, Click, Paint };
    Drag m_drag {Drag::None};
    QPoint m_lastMousePos;
    QPoint m_pressPos;

    // pick buffers, re-rendered only when the view changes
    bool m_pickCacheValid {false};
    QImage m_pickIds;
    QImage m_pickUVs;

    Viewport3DStrokeController *m_strokeController {nullptr};
    bool m_paintingEnabled {true};
    bool m_strokeOnSurface {false};
    QPointF m_lastStrokeImagePos;
    bool m_tabletDown {false};

    // projection stroke
    bool m_projActive {false};
    GLuint m_strokeTex {0};
    GLuint m_strokeDepthTex {0};
    GLuint m_strokeDepthFbo {0};
    QSize m_strokeSize;
    QMatrix4x4 m_strokeViewProj;
    QVector3D m_strokeEye;
    float m_strokeNear {0.1f};
    float m_strokeFar {100.0f};
};

#endif
