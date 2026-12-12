/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_STROKE_CONTROLLER_H
#define VIEWPORT3D_STROKE_CONTROLLER_H

#include <QBitArray>
#include <QObject>
#include <QPointer>
#include <QPointF>
#include <QRect>
#include <QScopedPointer>
#include <QTimer>
#include <QVector>
#include <QPair>

#include <kis_canvas2.h>
#include <kis_types.h>

class KoPointerEvent;
class KisPaintingInformationBuilder;
class KisToolFreehandHelper;
class Viewport3DWidget;
class Viewport3DLiveProjectionStrategy;

/**
 * Turns pointer events on the 3D model into Krita freehand strokes.
 *
 * Projection mode (default): the brush paints into a hidden, screen-sized
 * Krita image that starts out as the active layer seen through the camera,
 * using the user's preset, blending mode and alpha lock exactly as on the 2D
 * canvas, so color mixing and smudging pick up the real layer. While the
 * stroke runs, the changed part of that buffer is projected through the mesh
 * into texture space and written to the layer, so the stroke appears on the
 * model and on the 2D canvas as it is painted. The whole stroke is one undo
 * step. Brushes keep their shape across UV seams.
 *
 * UV mode: each event is resolved to a texture pixel and painted there
 * directly. Dabs follow the UV layout, so they stretch with it.
 */
class Viewport3DStrokeController : public QObject
{
    Q_OBJECT
public:
    enum Mode { Projection = 0, UVSpace };

    Viewport3DStrokeController();
    ~Viewport3DStrokeController() override;

    void setCanvas(KisCanvas2 *canvas);
    void setViewport(Viewport3DWidget *viewport) { m_viewport = viewport; }

    Mode mode() const { return m_mode; }
    void setMode(Mode mode);

    /// Projection mode: keep the brush size in texture pixels, whatever the zoom.
    bool lockBrushSize() const { return m_lockBrushSize; }
    void setLockBrushSize(bool lock) { m_lockBrushSize = lock; }

    /// False, with a message to the user, when there is no layer to paint on.
    bool canPaint();

    /// UV mode: starts a stroke at an image pixel. False when there is nothing to paint on.
    /// With @p symmetry, a second brush follows the mirrored image positions passed
    /// as @p mirrorPos here and to move() (null where the mirror point is off the model).
    bool begin(KoPointerEvent *event, const QPointF &imagePos, bool symmetry = false,
               const QPointF *mirrorPos = nullptr);
    /// Projection mode: starts a stroke at a viewport position in device pixels.
    bool beginProjection(KoPointerEvent *event, const QPointF &screenPos);
    void move(KoPointerEvent *event, const QPointF &pos, const QPointF *mirrorPos = nullptr);
    void end();
    bool isActive() const { return m_active; }

    /// True while a finished projection stroke is still being rendered and applied.
    bool isFinishing() const { return m_finishing; }

    /// Diameter in device pixels the brush covers at a viewport position, 0 if unknown.
    qreal brushOutlineDiameter(const QPointF &devicePos);

private Q_SLOTS:
    void slotImageUpdated(const QRect &rect);
    void slotBufferUpdated(const QRect &rect);
    void slotFlushBuffer();
    void slotPollBufferDone();

private:
    bool targetNode(KisImageWSP *image, KisNodeSP *node, bool quiet = false) const;
    qreal presetSize() const;
    qreal sizeScaleAt(const QPointF &devicePos) const;
    void syncLayerTexture(KisImageSP image, KisNodeSP node);
    void writeBack(const QRect &screenRect);
    void finishProjection();
    void applyProjection();

    QPointer<KisCanvas2> m_canvas;
    QPointer<Viewport3DWidget> m_viewport;
    Mode m_mode {UVSpace};
    bool m_lockBrushSize {true};

    QScopedPointer<KisPaintingInformationBuilder> m_infoBuilder;
    QScopedPointer<KisToolFreehandHelper> m_helper;           // UV mode, paints on the layer
    QVector<QPair<QPointF, QPointF>> m_mirrorSamples;         // UV mode symmetry: position, mirror (NaN if none)
    QScopedPointer<KisToolFreehandHelper> m_projectionHelper; // paints into the screen buffer
    bool m_active {false};
    bool m_projecting {false};

    // the viewport's copy of the active layer
    KisNodeWSP m_layerTextureNode;
    QSize m_layerTextureSize;
    QRect m_layerTextureDirty;

    // projection stroke state
    KisImageSP m_bufferImage;
    KisNodeSP m_bufferLayer;
    KisImageWSP m_targetImage;
    KisStrokeId m_liveStroke;
    Viewport3DLiveProjectionStrategy *m_liveStrategy {nullptr};
    QRect m_pendingBufferRect;
    QTimer m_bufferTimer;
    QTimer m_finishTimer;
    bool m_finishing {false};
};

#endif
