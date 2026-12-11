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
    PickResult pick(const QPoint &widgetPos);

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

private Q_SLOTS:
    void slotImageUpdated(const QRect &rect);
    void slotImageSizeChanged();
    void slotFlushTextureUpdates();

private:
    struct GpuMesh;

    QString shaderHeader() const;
    bool buildPrograms();
    void uploadMeshes();
    void releaseMeshes();
    void uploadTexture(const QRect &rect);
    void ensureShadowMap();
    void renderShadowMap(const QMatrix4x4 &lightMatrix);
    void drawMesh(int index);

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
    enum class Drag { None, Orbit, Pan, Click };
    Drag m_drag {Drag::None};
    QPoint m_lastMousePos;
    QPoint m_pressPos;
};

#endif
