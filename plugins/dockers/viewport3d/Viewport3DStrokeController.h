/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_STROKE_CONTROLLER_H
#define VIEWPORT3D_STROKE_CONTROLLER_H

#include <QPointer>
#include <QPointF>
#include <QScopedPointer>

#include <kis_canvas2.h>

class KoPointerEvent;
class KisPaintingInformationBuilder;
class KisToolFreehandHelper;

/**
 * Turns pointer events on the 3D model into ordinary Krita freehand strokes.
 *
 * The viewport resolves each event to a texture pixel (via the UV under the
 * cursor) and this class feeds that pixel to KisToolFreehandHelper as if it
 * came from the 2D canvas. The current brush preset, the active layer,
 * selections, blending modes and undo all behave as they do in 2D.
 */
class Viewport3DStrokeController
{
public:
    Viewport3DStrokeController();
    ~Viewport3DStrokeController();

    void setCanvas(KisCanvas2 *canvas);

    /// Returns false when there is nothing to paint on (no canvas or the active layer is locked).
    bool begin(KoPointerEvent *event, const QPointF &imagePos);
    void move(KoPointerEvent *event, const QPointF &imagePos);
    void end();
    bool isActive() const { return m_active; }

private:
    QPointer<KisCanvas2> m_canvas;
    QScopedPointer<KisPaintingInformationBuilder> m_infoBuilder;
    QScopedPointer<KisToolFreehandHelper> m_helper;
    bool m_active {false};
    QPointF m_lastPos;
};

#endif
