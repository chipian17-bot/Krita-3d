/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "TextureExport.h"

#include <QVector3D>

#include <QPainter>
#include <QPolygonF>
#include <QtMath>

namespace TextureExport
{

QImage uvCoverage(const Viewport3DModel &model, const QVector<bool> &include, const QSize &size)
{
    QImage mask(size, QImage::Format_Grayscale8);
    mask.fill(0);

    QPainter gc(&mask);
    gc.setRenderHint(QPainter::Antialiasing, false);
    gc.setPen(QPen(Qt::white, 1.0)); // edges too, so thin slivers and borders count
    gc.setBrush(Qt::white);

    const int stride = Viewport3DMesh::FloatsPerVertex;
    for (int m = 0; m < model.meshes.size(); ++m) {
        const Viewport3DMesh &mesh = model.meshes[m];
        if (!mesh.hasUVs) continue;
        if (!include.isEmpty() && (m >= include.size() || !include[m])) continue;

        for (int t = 0; t + 2 < mesh.vertexCount; t += 3) {
            QPointF uv[3];
            for (int k = 0; k < 3; ++k) {
                const float *v = mesh.vertices.constData() + (t + k) * stride;
                uv[k] = QPointF(v[6], v[7]);
            }
            // tiled UVs: bring the triangle back to the 0..1 tile
            const qreal ox = qFloor(qMin(uv[0].x(), qMin(uv[1].x(), uv[2].x())));
            const qreal oy = qFloor(qMin(uv[0].y(), qMin(uv[1].y(), uv[2].y())));
            QPolygonF poly;
            for (int k = 0; k < 3; ++k) {
                poly << QPointF((uv[k].x() - ox) * size.width(), (1.0 - (uv[k].y() - oy)) * size.height());
            }
            gc.drawPolygon(poly);
        }
    }
    gc.end();
    return mask;
}

void dilate(QImage &image, const QImage &coverage, int pixels)
{
    if (pixels <= 0 || image.size() != coverage.size()) return;
    image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);

    const int w = image.width();
    const int h = image.height();
    // 0 = empty, 1 = has color, 2 = in the ring being computed
    QVector<quint8> state(w * h, 0);
    QVector<int> ring;

    for (int y = 0; y < h; ++y) {
        const uchar *c = coverage.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            if (c[x]) state[y * w + x] = 1;
        }
    }
    // start from covered pixels next to an empty one
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (state[y * w + x] != 1) continue;
            bool edge = false;
            for (int dy = -1; dy <= 1 && !edge; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx >= 0 && yy >= 0 && xx < w && yy < h && state[yy * w + xx] == 0) {
                        edge = true;
                        break;
                    }
                }
            }
            if (edge) ring.append(y * w + x);
        }
    }

    for (int it = 0; it < pixels && !ring.isEmpty(); ++it) {
        QVector<int> next;
        for (int p : ring) {
            const int x = p % w, y = p / w;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                    const int q = yy * w + xx;
                    if (state[q] == 0) {
                        state[q] = 2;
                        next.append(q);
                    }
                }
            }
        }
        // average of the neighbours that already have color (premultiplied)
        for (int q : next) {
            const int x = q % w, y = q / w;
            int sum[4] = {0, 0, 0, 0};
            int count = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h || state[yy * w + xx] != 1) continue;
                    const QRgb c = reinterpret_cast<const QRgb*>(image.constScanLine(yy))[xx];
                    sum[0] += qRed(c); sum[1] += qGreen(c); sum[2] += qBlue(c); sum[3] += qAlpha(c);
                    ++count;
                }
            }
            if (count) {
                reinterpret_cast<QRgb*>(image.scanLine(y))[x] =
                    qRgba(sum[0] / count, sum[1] / count, sum[2] / count, sum[3] / count);
            }
        }
        for (int q : next) state[q] = 1;
        ring = next;
    }
}

QImage normalFromHeight(const QImage &heightImage, float strength)
{
    const QImage src = heightImage.convertToFormat(QImage::Format_RGB32);
    const int w = src.width();
    const int h = src.height();
    QVector<float> height(w * h);
    for (int y = 0; y < h; ++y) {
        const QRgb *row = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        for (int x = 0; x < w; ++x) height[y * w + x] = qGray(row[x]) / 255.0f;
    }
    // textures tile, so the neighbors wrap around
    auto at = [&](int x, int y) { return height[((y + h) % h) * w + ((x + w) % w)]; };

    QImage out(w, h, QImage::Format_RGB32);
    for (int y = 0; y < h; ++y) {
        QRgb *row = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const float du = (at(x + 1, y) - at(x - 1, y)) * 0.5f * strength * 255.0f / 16.0f;
            // image rows go down, v goes up
            const float dv = (at(x, y - 1) - at(x, y + 1)) * 0.5f * strength * 255.0f / 16.0f;
            QVector3D n(-du, -dv, 1.0f);
            n.normalize();
            row[x] = qRgb(qRound((n.x() * 0.5f + 0.5f) * 255.0f), qRound((n.y() * 0.5f + 0.5f) * 255.0f),
                          qRound((n.z() * 0.5f + 0.5f) * 255.0f));
        }
    }
    return out;
}

} // namespace TextureExport
