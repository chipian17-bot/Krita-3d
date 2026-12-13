/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_UV_OVERLAY_DECORATION_H
#define VIEWPORT3D_UV_OVERLAY_DECORATION_H

#include <QImage>
#include <QLineF>
#include <QTransform>
#include <QSharedPointer>
#include <QVector>

#include <kis_canvas_decoration.h>

#include "ModelLoader.h"

/**
 * UV edges of the imported model, shared by the overlays of every open view.
 * Coordinates are normalized UV with v pointing up.
 */
struct UVOverlayData
{
    QVector<QVector<QLineF>> meshEdges;
    QVector<bool> meshVisible;
    int selectedMesh {-1};
    QVector<int> selectedMeshes;
    bool enabled {true};
    int generation {0}; ///< bumped whenever anything above changes

    void setModel(const Viewport3DModel &model);
};

using UVOverlayDataSP = QSharedPointer<UVOverlayData>;

/// Draws the UV layout of the visible meshes over the 2D canvas.
class UVOverlayDecoration : public KisCanvasDecoration
{
    Q_OBJECT
public:
    static const QString Id;

    UVOverlayDecoration(QPointer<KisView> view, UVOverlayDataSP data);

protected:
    void drawDecoration(QPainter &gc, const QRectF &updateArea,
                        const KisCoordinatesConverter *converter, KisCanvas2 *canvas) override;

private:
    UVOverlayDataSP m_data;

    // The edges are drawn once into an image and reused until the view or
    // the data changes: the canvas repaints on every cursor move.
    QImage m_cache;
    QTransform m_cacheTransform;
    int m_cacheGeneration {-1};
};

#endif
