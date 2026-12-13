/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "UVOverlayDecoration.h"

#include <QSet>
#include <QPainter>
#include <QPaintDevice>
#include <QtMath>

#include <kis_canvas2.h>
#include <kis_coordinates_converter.h>
#include <kis_image.h>

const QString UVOverlayDecoration::Id = QStringLiteral("viewport3d_uv_overlay");

namespace
{
// Shared edges appear twice (once per triangle); quantize to dedupe them.
quint64 edgeKey(const QPointF &a, const QPointF &b)
{
    auto q = [](const QPointF &p) -> quint64 {
        const quint64 x = quint64(qint64(p.x() * 65536.0) & 0xffff'ffff);
        const quint64 y = quint64(qint64(p.y() * 65536.0) & 0xffff'ffff);
        return (x * 0x9E3779B97F4A7C15ull) ^ (y + 0x632BE59BD9B4E019ull + (x << 6) + (x >> 2));
    };
    const quint64 ka = q(a);
    const quint64 kb = q(b);
    return ka < kb ? (ka * 31 + kb) : (kb * 31 + ka);
}
} // namespace

void UVOverlayData::setModel(const Viewport3DModel &model)
{
    meshEdges.clear();
    meshVisible = QVector<bool>(model.meshes.size(), true);
    selectedMesh = -1;

    for (const Viewport3DMesh &mesh : model.meshes) {
        QVector<QLineF> edges;
        if (mesh.hasUVs) {
            QSet<quint64> seen;
            const int stride = Viewport3DMesh::FloatsPerVertex;
            for (int t = 0; t + 2 < mesh.vertexCount; t += 3) {
                QPointF uv[3];
                for (int k = 0; k < 3; ++k) {
                    const float *v = mesh.vertices.constData() + (t + k) * stride;
                    uv[k] = QPointF(v[6], v[7]);
                }
                for (int k = 0; k < 3; ++k) {
                    const QPointF &a = uv[k];
                    const QPointF &b = uv[(k + 1) % 3];
                    const quint64 key = edgeKey(a, b);
                    if (seen.contains(key)) continue;
                    seen.insert(key);
                    edges.append(QLineF(a, b));
                }
            }
        }
        meshEdges.append(edges);
    }
}

UVOverlayDecoration::UVOverlayDecoration(QPointer<KisView> view, UVOverlayDataSP data)
    : KisCanvasDecoration(Id, view)
    , m_data(data)
{
    setVisible(true);
}

void UVOverlayDecoration::drawDecoration(QPainter &gc, const QRectF &updateArea,
                                         const KisCoordinatesConverter *converter, KisCanvas2 *canvas)
{
    Q_UNUSED(updateArea);
    if (!m_data || !m_data->enabled || m_data->meshEdges.isEmpty() || !canvas) return;

    const QRect bounds = canvas->image()->bounds();
    // UV (0,0) is the bottom left corner of the image
    QTransform uvToImage;
    uvToImage.translate(bounds.x(), bounds.y() + bounds.height());
    uvToImage.scale(bounds.width(), -bounds.height());

    const QTransform transform = uvToImage * converter->imageToWidgetTransform();
    const qreal dpr = gc.device()->devicePixelRatioF();
    const QSize size(qCeil(gc.device()->width() * dpr), qCeil(gc.device()->height() * dpr));

    if (m_cache.size() != size || m_cacheTransform != transform || m_cacheGeneration != m_data->generation) {
        m_cache = QImage(size, QImage::Format_ARGB32_Premultiplied);
        m_cache.setDevicePixelRatio(dpr);
        m_cache.fill(Qt::transparent);
        m_cacheTransform = transform;
        m_cacheGeneration = m_data->generation;

        QPainter p(&m_cache);
        p.setTransform(transform);
        p.setRenderHint(QPainter::Antialiasing, true);

        // cyan and orange read on both light and dark textures; width 0 = cosmetic
        const QPen pen(QColor(0, 170, 255, 150), 0);
        const QPen selectedPen(QColor(255, 140, 0, 230), 0);

        for (int i = 0; i < m_data->meshEdges.size(); ++i) {
            if (i >= m_data->meshVisible.size() || !m_data->meshVisible[i] || i == m_data->selectedMesh
                    || m_data->selectedMeshes.contains(i)) continue;
            p.setPen(pen);
            p.drawLines(m_data->meshEdges[i]);
        }
        // selected meshes go on top
        QVector<int> selected = m_data->selectedMeshes;
        if (m_data->selectedMesh >= 0 && !selected.contains(m_data->selectedMesh)) selected.append(m_data->selectedMesh);
        p.setPen(selectedPen);
        for (int sel : selected) {
            if (sel >= 0 && sel < m_data->meshEdges.size() && sel < m_data->meshVisible.size() && m_data->meshVisible[sel]) {
                p.drawLines(m_data->meshEdges[sel]);
            }
        }
    }

    gc.save();
    gc.resetTransform();
    gc.drawImage(QPointF(0, 0), m_cache);
    gc.restore();
}
