/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * Developer tool: renders a model with every view mode to PNG files, using a
 * generated Krita image as the texture. Not installed.
 *
 *   viewport3d_render_test model.obj output-prefix
 */

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QSurfaceFormat>
#include <QTextStream>

#include <KoColorSpaceRegistry.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>
#include <kis_group_layer.h>

#include "ModelLoader.h"
#include "Viewport3DWidget.h"

static void pump(int ms)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    }
}

int main(int argc, char **argv)
{
    QSurfaceFormat format;
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CompatibilityProfile);
    format.setDepthBufferSize(24);
    QSurfaceFormat::setDefaultFormat(format);

    QApplication app(argc, argv);
    QTextStream out(stdout);
    if (argc < 3) {
        out << "usage: viewport3d_render_test model output-prefix\n";
        return 2;
    }

    Viewport3DModel model;
    QString error;
    if (!ModelLoader::load(QString::fromLocal8Bit(argv[1]), model, &error)) {
        out << "load failed: " << error << "\n";
        return 1;
    }
    for (const Viewport3DMesh &m : model.meshes) {
        out << "mesh " << m.name << " triangles=" << m.vertexCount / 3 << " uvs=" << m.hasUVs << "\n";
    }

    // texture: UV checker so distortion and orientation are visible
    const int size = 1024;
    QImage tex(size, size, QImage::Format_ARGB32);
    {
        QPainter p(&tex);
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                const QColor c = ((x + y) % 2) ? QColor(235, 225, 200) : QColor(60, 120, 170);
                p.fillRect(x * size / 16, y * size / 16, size / 16, size / 16, c);
            }
        }
        p.fillRect(0, 0, size / 4, size / 4, QColor(220, 60, 50)); // top-left marker
    }

    const KoColorSpace *cs = KoColorSpaceRegistry::instance()->rgb8();
    KisImageSP image = new KisImage(nullptr, size, size, cs, "viewport3d test");
    KisPaintLayerSP layer = new KisPaintLayer(image, "texture", OPACITY_OPAQUE_U8);
    layer->paintDevice()->convertFromQImage(tex, nullptr);
    image->addNode(layer, image->rootLayer());
    image->initialRefreshGraph();
    image->waitForDone();

    Viewport3DWidget widget;
    widget.resize(800, 600);
    widget.setModel(model);
    widget.setImage(image);
    widget.show();
    pump(400);

    const char *names[] = {"lit", "flat", "wireframe", "unlit"};
    for (int mode = 0; mode < 4; ++mode) {
        widget.setViewMode(Viewport3DWidget::ViewMode(mode));
        if (mode == 0) widget.setSelectedMesh(1);
        else widget.setSelectedMesh(-1);
        pump(150);
        const QString file = QString::fromLocal8Bit(argv[2]) + "_" + names[mode] + ".png";
        widget.grabFramebuffer().save(file);
        out << "wrote " << file << "\n";
    }

    // picking in the middle of the view
    const Viewport3DWidget::PickResult pick = widget.pick(QPoint(400, 300));
    out << "pick center: mesh=" << pick.mesh << " uv=" << pick.u << "," << pick.v << "\n";

    // live update: paint a stripe into the layer, the texture should follow
    QImage stripe(size, 64, QImage::Format_ARGB32);
    stripe.fill(QColor(40, 200, 80));
    layer->paintDevice()->convertFromQImage(stripe, nullptr, 0, size / 2);
    layer->setDirty(QRect(0, size / 2, size, 64));
    image->waitForDone();
    pump(300);
    widget.setViewMode(Viewport3DWidget::Lit);
    pump(150);
    widget.grabFramebuffer().save(QString::fromLocal8Bit(argv[2]) + "_after_edit.png");
    out << "wrote after_edit\n";
    return 0;
}
