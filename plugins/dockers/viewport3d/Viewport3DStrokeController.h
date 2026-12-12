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

#include <kis_canvas2.h>
#include <kis_types.h>

class KoPointerEvent;
class KisPaintingInformationBuilder;
class KisToolFreehandHelper;
class Viewport3DWidget;

/**
 * Turns pointer events on the 3D model into Krita freehand strokes.
 *
 * Projection mode (default): the brush paints into a hidden, screen-sized
 * Krita image with the user's preset, exactly as it would on the 2D canvas.
 * The viewport shows that buffer on the model while the stroke runs. When the
 * stroke ends the buffer is projected through the mesh into texture space and
 * composited onto the active layer in one undoable step, using the preset's
 * blending mode, the selection and alpha lock. Brushes keep their on-screen
 * shape and strokes cross UV seams.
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

    /// UV mode: starts a stroke at an image pixel. False when there is nothing to paint on.
    bool begin(KoPointerEvent *event, const QPointF &imagePos);
    /// Projection mode: starts a stroke at a viewport position in device pixels.
    bool beginProjection(KoPointerEvent *event, const QPointF &screenPos);
    void move(KoPointerEvent *event, const QPointF &pos);
    void end();
    bool isActive() const { return m_active; }

    /// True while a finished projection stroke is still being rendered and applied.
    bool isFinishing() const { return m_finishing; }

private Q_SLOTS:
    void slotBufferUpdated(const QRect &rect);
    void slotFlushBuffer();
    void slotPollBufferDone();

private:
    bool targetNode(KisImageWSP *image, KisNodeSP *node) const;
    void finishProjection();
    void applyProjection();

    QPointer<KisCanvas2> m_canvas;
    QPointer<Viewport3DWidget> m_viewport;
    Mode m_mode {Projection};

    QScopedPointer<KisPaintingInformationBuilder> m_infoBuilder;
    QScopedPointer<KisToolFreehandHelper> m_helper;           // UV mode, paints on the layer
    QScopedPointer<KisToolFreehandHelper> m_projectionHelper; // paints into the screen buffer
    bool m_active {false};
    bool m_projecting {false};

    // projection stroke state
    KisImageSP m_bufferImage;
    KisNodeSP m_bufferLayer;
    KisNodeSP m_targetNode;
    QString m_targetCompositeOp;
    KisSelectionSP m_targetSelection;
    QBitArray m_targetChannelFlags;
    QRect m_pendingBufferRect;
    QTimer m_bufferTimer;
    QTimer m_finishTimer;
    bool m_finishing {false};
};

#endif
