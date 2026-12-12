/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Viewport3DStrokeController.h"

#include <QImage>

#include <KoColorSpaceRegistry.h>
#include <KoCompositeOpRegistry.h>
#include <KoPointerEvent.h>
#include <klocalizedstring.h>
#include <kundo2magicstring.h>

#include <KisViewManager.h>
#include <kis_debug.h>
#include <kis_icon_utils.h>
#include <kis_image.h>
#include <kis_node.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>
#include <kis_group_layer.h>
#include <kis_painter.h>
#include <kis_painting_information_builder.h>
#include <kis_resources_snapshot.h>
#include <kis_selection.h>
#include <kis_tool_freehand_helper.h>
#include <strokes/KisFreehandStrokeInfo.h>
#include <kis_distance_information.h>
#include <QLineF>
#include <QtMath>
#include <QtNumeric>
#include <kis_transaction.h>
#include <kis_command_utils.h>
#include <kis_processing_applicator.h>
#include <KisRunnableBasedStrokeStrategy.h>
#include <KisRunnableStrokeJobData.h>
#include <kis_paintop_preset.h>
#include <kis_paintop_settings.h>
#include <kis_pixel_selection.h>
#include <KoCanvasResourcesIds.h>
#include <KoCanvasResourceProvider.h>

#include "Viewport3DWidget.h"

namespace
{
/**
 * Paints the user's brush into the hidden screen buffer. The buffer holds
 * the layer as the camera sees it, so the preset's own blending mode is kept.
 * The document's selection applies when the result is written to the layer.
 * With the size lock on, the brush is scaled from texture pixels to screen
 * pixels at the point where the stroke starts.
 */
class ProjectionFreehandHelper : public KisToolFreehandHelper
{
public:
    using KisToolFreehandHelper::KisToolFreehandHelper;

    qreal sizeScale {1.0};

protected:
    void adjustResourcesSnapshot(KisResourcesSnapshotSP resources) override
    {
        resources->setSelectionOverride(KisSelectionSP());
        KisPaintOpPresetSP preset = resources->currentPaintOpPreset(); // a private copy
        if (preset && preset->settings() && !qFuzzyCompare(sizeScale, 1.0)) {
            preset->settings()->setPaintOpSize(preset->settings()->paintOpSize() * sizeScale);
        }
    }
};

/**
 * UV mode with symmetry: a second brush paints the mirrored stroke. The
 * mirrored point of a texture position is only known for the positions the
 * pointer went through (from the viewport's mirrored pick), so positions in
 * between, from interpolation or smoothing, are looked up along that path.
 */
class SymmetryFreehandHelper : public KisToolFreehandHelper
{
public:
    using KisToolFreehandHelper::KisToolFreehandHelper;

    bool symmetry {false};
    const QVector<QPair<QPointF, QPointF>> *samples {nullptr};

protected:
    void createPainters(QVector<KisFreehandStrokeInfo*> &strokeInfos, const KisDistanceInformation &startDist) override
    {
        KisToolFreehandHelper::createPainters(strokeInfos, startDist);
        if (symmetry) {
            KisToolFreehandHelper::createPainters(strokeInfos, startDist);
        }
    }

    void paintAt(const KisPaintInformation &pi) override
    {
        KisToolFreehandHelper::paintAt(0, pi);
        QPointF m;
        if (symmetry && mirrorOf(pi.pos(), &m)) {
            KisToolFreehandHelper::paintAt(1, mirrored(pi, m));
        }
    }

    void paintLine(const KisPaintInformation &pi1, const KisPaintInformation &pi2) override
    {
        KisToolFreehandHelper::paintLine(0, pi1, pi2);
        mirrorLine(pi1, pi2);
    }

    void paintBezierCurve(const KisPaintInformation &pi1, const QPointF &control1, const QPointF &control2,
                          const KisPaintInformation &pi2) override
    {
        KisToolFreehandHelper::paintBezierCurve(0, pi1, control1, control2, pi2);
        mirrorLine(pi1, pi2);
    }

private:
    static KisPaintInformation mirrored(const KisPaintInformation &pi, const QPointF &pos)
    {
        KisPaintInformation r = pi;
        r.setPos(pos);
        r.setCanvasMirroredH(!pi.canvasMirroredH());
        return r;
    }

    void mirrorLine(const KisPaintInformation &pi1, const KisPaintInformation &pi2)
    {
        if (!symmetry) return;
        QPointF m1, m2;
        const bool ok1 = mirrorOf(pi1.pos(), &m1);
        const bool ok2 = mirrorOf(pi2.pos(), &m2);
        // the mirrored path may cross a UV seam where the original doesn't
        const qreal limit = 4.0 * QLineF(pi1.pos(), pi2.pos()).length() + 16.0;
        if (ok1 && ok2 && QLineF(m1, m2).length() <= limit) {
            KisToolFreehandHelper::paintLine(1, mirrored(pi1, m1), mirrored(pi2, m2));
        } else if (ok2) {
            KisToolFreehandHelper::paintAt(1, mirrored(pi2, m2));
        }
    }

    bool mirrorOf(const QPointF &p, QPointF *result) const
    {
        if (!samples || samples->isEmpty()) return false;
        const int n = samples->size();
        qreal best = 1e30;
        bool found = false;
        auto valid = [](const QPointF &m) { return !qIsNaN(m.x()); };
        for (int i = n - 1; i >= qMax(0, n - 48); --i) {
            const QPointF &a = (*samples)[i].first;
            const QPointF &ma = (*samples)[i].second;
            if (!valid(ma)) continue;
            // nearest point on the segment to the next sample, or the sample itself
            qreal t = 0.0;
            QPointF mb = ma;
            QPointF b = a;
            if (i + 1 < n && valid((*samples)[i + 1].second)) {
                b = (*samples)[i + 1].first;
                mb = (*samples)[i + 1].second;
            }
            const QPointF ab = b - a;
            const qreal len2 = QPointF::dotProduct(ab, ab);
            if (len2 > 0.0) t = qBound<qreal>(0.0, QPointF::dotProduct(p - a, ab) / len2, 1.0);
            const QPointF closest = a + ab * t;
            const qreal d = QLineF(p, closest).length();
            if (d < best) {
                best = d;
                *result = ma + (mb - ma) * t;
                found = true;
            }
        }
        return found && best <= 12.0;
    }
};

} // namespace

/**
 * Writes the projected stroke into the layer while it is painted. Every
 * write restores the original pixels of its area first, so writing the same
 * area again never accumulates. Finishing records one undo step.
 */
class Viewport3DLiveProjectionStrategy : public KisRunnableBasedStrokeStrategy
{
public:
    Viewport3DLiveProjectionStrategy(KisImageWSP image, KisNodeSP node, KisSelectionSP selection,
                                 const QBitArray &channelFlags)
        : KisRunnableBasedStrokeStrategy(QLatin1String("viewport3d-projection-stroke"), kundo2_i18n("3D Paint"))
        , m_image(image)
        , m_node(node)
        , m_selection(selection)
        , m_channelFlags(channelFlags)
    {
        enableJob(JOB_INIT, true, KisStrokeJobData::SEQUENTIAL, KisStrokeJobData::EXCLUSIVE);
        enableJob(JOB_FINISH, true, KisStrokeJobData::SEQUENTIAL, KisStrokeJobData::EXCLUSIVE);
        enableJob(JOB_CANCEL, true, KisStrokeJobData::SEQUENTIAL, KisStrokeJobData::EXCLUSIVE);
        enableJob(JOB_DOSTROKE);
        setClearsRedoOnStart(true);
        setRequestsOtherStrokesToEnd(false);
        setCanForgetAboutMe(false);
    }

    void initStrokeCallback() override
    {
        m_device = m_node->paintDevice();
        if (!m_device) return;
        m_original = new KisPaintDevice(*m_device); // copy-on-write, cheap
        m_transaction.reset(new KisTransaction(name(), m_device));
    }

    /// @p src: projected colors over @p rect; @p weight: one byte per pixel of @p rect.
    void write(KisPaintDeviceSP src, const QByteArray &weight, const QRect &rect)
    {
        if (!m_device || !m_transaction) return;

        KisSelectionSP mask = new KisSelection();
        QByteArray w = weight;
        if (m_selection) {
            QByteArray sel(rect.width() * rect.height(), 0);
            m_selection->projection()->readBytes(reinterpret_cast<quint8*>(sel.data()), rect);
            for (int i = 0; i < w.size(); ++i) {
                w[i] = char(quint8(w[i]) * quint8(sel[i]) / 255);
            }
        }
        mask->pixelSelection()->writeBytes(reinterpret_cast<const quint8*>(w.constData()), rect);

        KisPainter::copyAreaOptimized(rect.topLeft(), m_original, m_device, rect);
        KisPainter gc(m_device, mask);
        gc.setCompositeOpId(COMPOSITE_COPY);
        if (!m_channelFlags.isEmpty()) gc.setChannelFlags(m_channelFlags);
        gc.bitBlt(rect.topLeft(), src, rect);
        gc.end();
        m_node->setDirty(rect);
    }

    void finishStrokeCallback() override
    {
        if (!m_transaction) return;
        KisImageSP image = m_image;
        if (image) {
            m_transaction->commit(image->postExecutionUndoAdapter());
        }
        m_transaction.reset();
        m_original.clear();
    }

    void cancelStrokeCallback() override
    {
        if (!m_transaction) return;
        m_transaction->revert();
        m_transaction.reset();
        m_original.clear();
        m_node->setDirty();
    }

private:
    KisImageWSP m_image;
    KisNodeSP m_node;
    KisSelectionSP m_selection;
    QBitArray m_channelFlags;
    KisPaintDeviceSP m_device;
    KisPaintDeviceSP m_original;
    QScopedPointer<KisTransaction> m_transaction;
};

Viewport3DStrokeController::Viewport3DStrokeController()
    // the base builder maps document points 1:1 to pixels, which is what we feed it
    : m_infoBuilder(new KisPaintingInformationBuilder())
{
    m_bufferTimer.setSingleShot(true);
    m_bufferTimer.setInterval(30);
    connect(&m_bufferTimer, SIGNAL(timeout()), SLOT(slotFlushBuffer()));

    m_finishTimer.setInterval(10);
    connect(&m_finishTimer, SIGNAL(timeout()), SLOT(slotPollBufferDone()));
}

Viewport3DStrokeController::~Viewport3DStrokeController()
{
    end();
    if (m_finishing) {
        // can't wait for the timer any more: close the layer's stroke now
        m_finishTimer.stop();
        applyProjection();
        m_finishing = false;
    }
}

void Viewport3DStrokeController::setCanvas(KisCanvas2 *canvas)
{
    if (m_canvas == canvas) return;
    end();
    if (m_canvas && m_canvas->image()) {
        m_canvas->image()->disconnect(this);
    }
    m_canvas = canvas;
    m_helper.reset();
    m_projectionHelper.reset();
    m_layerTextureNode = KisNodeWSP();
    m_layerTextureDirty = QRect();
    if (m_canvas) {
        SymmetryFreehandHelper *helper = new SymmetryFreehandHelper(m_infoBuilder.data(), m_canvas->resourceManager(),
                                                                    kundo2_i18n("3D Paint"));
        helper->samples = &m_mirrorSamples;
        m_helper.reset(helper);
        m_projectionHelper.reset(new ProjectionFreehandHelper(m_infoBuilder.data(), m_canvas->resourceManager(),
                                                              kundo2_i18n("3D Paint")));
        if (m_canvas->image()) {
            // emitted from the image's worker threads
            connect(m_canvas->image().data(), SIGNAL(sigImageUpdated(QRect)), this, SLOT(slotImageUpdated(QRect)),
                    Qt::QueuedConnection);
        }
    }
}

void Viewport3DStrokeController::setMode(Mode mode)
{
    if (m_mode == mode) return;
    end();
    m_mode = mode;
}

bool Viewport3DStrokeController::targetNode(KisImageWSP *image, KisNodeSP *node, bool quiet) const
{
    if (!m_canvas) return false;
    KisViewManager *viewManager = m_canvas->viewManager();
    *image = m_canvas->image();
    *node = viewManager ? viewManager->activeNode() : KisNodeSP();

    if (!*image || !*node || !(*node)->paintDevice() || !(*node)->isEditable()) {
        if (viewManager && !quiet) {
            viewManager->showFloatingMessage(i18n("Select an unlocked paint layer to paint on the model"),
                                             KisIconUtils::loadIcon("object-locked"));
        }
        return false;
    }
    return true;
}

bool Viewport3DStrokeController::canPaint()
{
    KisImageWSP image;
    KisNodeSP node;
    return targetNode(&image, &node);
}

qreal Viewport3DStrokeController::presetSize() const
{
    if (!m_canvas) return 0.0;
    KisPaintOpPresetSP preset =
        m_canvas->resourceManager()->resource(KoCanvasResource::CurrentPaintOpPreset).value<KisPaintOpPresetSP>();
    return preset && preset->settings() ? preset->settings()->paintOpSize() : 0.0;
}

qreal Viewport3DStrokeController::sizeScaleAt(const QPointF &devicePos) const
{
    if (!m_viewport) return 1.0;
    const qreal s = m_viewport->devicePixelsPerTexel(devicePos);
    return s > 0.0 ? qBound<qreal>(0.02, s, 50.0) : 0.0;
}

qreal Viewport3DStrokeController::brushOutlineDiameter(const QPointF &devicePos)
{
    const qreal size = presetSize();
    if (size <= 0.0) return 0.0;
    if (m_mode == Projection && !m_lockBrushSize) return size;
    // texture pixels shown at the surface under the cursor
    return size * sizeScaleAt(devicePos);
}

bool Viewport3DStrokeController::begin(KoPointerEvent *event, const QPointF &imagePos, bool symmetry,
                                       const QPointF *mirrorPos)
{
    if (m_active) end();
    if (!m_helper) return false;

    KisImageWSP image;
    KisNodeSP node;
    if (!targetNode(&image, &node)) return false;

    static_cast<SymmetryFreehandHelper*>(m_helper.data())->symmetry = symmetry;
    m_mirrorSamples.clear();
    const qreal nan = qQNaN();
    m_mirrorSamples.append(qMakePair(imagePos, mirrorPos ? *mirrorPos : QPointF(nan, nan)));

    m_helper->initPaint(event, imagePos, image, node, image.data());
    m_active = true;
    m_projecting = false;
    return true;
}

void Viewport3DStrokeController::slotImageUpdated(const QRect &rect)
{
    // any change may have touched the layer the viewport keeps a copy of
    m_layerTextureDirty |= rect;
}

void Viewport3DStrokeController::syncLayerTexture(KisImageSP image, KisNodeSP node)
{
    const QRect bounds = image->bounds();
    QRect dirty = m_layerTextureDirty;
    if (m_layerTextureNode.data() != node.data() || m_layerTextureSize != bounds.size()) {
        dirty = bounds;
    }
    dirty &= bounds;
    m_layerTextureNode = node;
    m_layerTextureSize = bounds.size();
    m_layerTextureDirty = QRect();
    if (dirty.isEmpty()) {
        m_viewport->updateLayerTexture(QImage(), QPoint(), bounds.size());
        return;
    }
    const QImage img = node->paintDevice()->convertToQImage(nullptr, dirty.x(), dirty.y(), dirty.width(), dirty.height());
    m_viewport->updateLayerTexture(img, dirty.topLeft() - bounds.topLeft(), bounds.size());
}

bool Viewport3DStrokeController::beginProjection(KoPointerEvent *event, const QPointF &screenPos)
{
    if (m_active) end();
    if (m_finishing) return false; // previous stroke is still being applied
    if (!m_projectionHelper || !m_viewport) return false;

    KisImageWSP image;
    KisNodeSP node;
    if (!targetNode(&image, &node)) return false;

    qreal scale = 1.0;
    if (m_lockBrushSize) {
        scale = sizeScaleAt(screenPos);
        if (scale <= 0.0) return false; // not on a paintable surface yet
    }

    // what a stroke on the 2D canvas would use
    KisResourcesSnapshotSP target = new KisResourcesSnapshot(image, node, m_canvas->resourceManager());
    KisSelectionSP selection = target->activeSelection();
    const QBitArray channelFlags = target->channelLockFlags();

    syncLayerTexture(image, node);
    QImage background;
    if (!m_viewport->beginProjectionStroke(&background)) return false;

    // Hidden screen-sized image in the layer's color space, so the brush
    // behaves exactly as on the canvas (colors, mixing, textures, pressure).
    const QSize size = m_viewport->strokeBufferSize();
    const KoColorSpace *cs = node->paintDevice()->colorSpace();
    m_bufferImage = new KisImage(nullptr, size.width(), size.height(), cs, QStringLiteral("viewport3d stroke"));
    KisPaintLayerSP bufferLayer = new KisPaintLayer(m_bufferImage, QStringLiteral("stroke"), OPACITY_OPAQUE_U8, cs);
    if (KisPaintLayer *paintLayer = qobject_cast<KisPaintLayer*>(node.data())) {
        bufferLayer->setAlphaLocked(paintLayer->alphaLocked());
    }
    bufferLayer->paintDevice()->convertFromQImage(background, nullptr, 0, 0);
    m_bufferLayer = bufferLayer;
    m_bufferImage->addNode(m_bufferLayer, m_bufferImage->rootLayer());
    // Unchanged pixels must compare equal to what the stroke sends back, so
    // the reference goes through the same conversion.
    m_viewport->setProjectionReference(
        bufferLayer->paintDevice()->convertToQImage(nullptr, 0, 0, size.width(), size.height()));
    // No initialRefreshGraph(): only areas the stroke updates are read back,
    // and it would block the GUI thread until the image's workers are free.
    connect(m_bufferImage.data(), SIGNAL(sigImageUpdated(QRect)), this, SLOT(slotBufferUpdated(QRect)),
            Qt::QueuedConnection);

    // the real layer receives the stroke as it is painted
    m_targetImage = image;
    m_liveStrategy = new Viewport3DLiveProjectionStrategy(image, node, selection, channelFlags);
    m_liveStroke = image->startStroke(m_liveStrategy);

    static_cast<ProjectionFreehandHelper*>(m_projectionHelper.data())->sizeScale = scale;
    m_projectionHelper->initPaint(event, screenPos, m_bufferImage, m_bufferLayer, m_bufferImage.data());
    m_active = true;
    m_projecting = true;
    return true;
}

void Viewport3DStrokeController::move(KoPointerEvent *event, const QPointF &pos, const QPointF *mirrorPos)
{
    if (!m_active) return;
    if (m_projecting) {
        m_projectionHelper->paintEvent(event);
    } else {
        const qreal nan = qQNaN();
        m_mirrorSamples.append(qMakePair(pos, mirrorPos ? *mirrorPos : QPointF(nan, nan)));
        if (m_mirrorSamples.size() > 256) m_mirrorSamples.remove(0, m_mirrorSamples.size() - 128);
        m_helper->paintEvent(event);
    }
}

void Viewport3DStrokeController::end()
{
    if (!m_active) return;
    m_active = false;
    if (m_projecting) {
        m_projectionHelper->endPaint();
        finishProjection();
    } else {
        m_helper->endPaint();
    }
}

void Viewport3DStrokeController::slotBufferUpdated(const QRect &rect)
{
    m_pendingBufferRect |= rect;
    if (!m_bufferTimer.isActive()) m_bufferTimer.start();
}

void Viewport3DStrokeController::slotFlushBuffer()
{
    if (!m_bufferImage || !m_viewport || m_pendingBufferRect.isEmpty()) return;
    const QRect r = m_pendingBufferRect & m_bufferImage->bounds();
    m_pendingBufferRect = QRect();
    if (r.isEmpty()) return;
    const QImage img = m_bufferImage->projection()->convertToQImage(nullptr, r.x(), r.y(), r.width(), r.height());
    m_viewport->updateProjectionStroke(img, r);
    writeBack(r);
}

void Viewport3DStrokeController::writeBack(const QRect &screenRect)
{
    KisImageSP image = m_targetImage;
    if (!image || !m_liveStroke || !m_viewport) return;

    const QRect bounds = image->bounds();
    QImage color, weight;
    QRect texRect;
    if (!m_viewport->bakeProjection(screenRect, bounds.size(), &color, &weight, &texRect)) return;

    // weights as one byte per pixel; skip areas the stroke didn't change
    QByteArray w(texRect.width() * texRect.height(), 0);
    bool any = false;
    for (int y = 0; y < weight.height(); ++y) {
        const uchar *row = weight.constScanLine(y);
        char *dst = w.data() + y * texRect.width();
        for (int x = 0; x < weight.width(); ++x) {
            dst[x] = char(row[x * 4]);
            any |= row[x * 4] != 0;
        }
    }
    if (!any) return;

    const QRect rect = texRect.translated(bounds.topLeft());
    KisPaintDeviceSP src = new KisPaintDevice(m_bufferLayer ? m_bufferLayer->paintDevice()->colorSpace()
                                                            : image->colorSpace());
    src->convertFromQImage(color.convertToFormat(QImage::Format_ARGB32), nullptr, rect.x(), rect.y());

    // Jobs run in order and all are queued before the stroke ends, so the
    // strategy (owned by the stroke) outlives them.
    Viewport3DLiveProjectionStrategy *strategy = m_liveStrategy;
    image->addJob(m_liveStroke, new KisRunnableStrokeJobData([strategy, src, w, rect]() {
        strategy->write(src, w, rect);
    }));
}

void Viewport3DStrokeController::finishProjection()
{
    // Never wait for the buffer image on the GUI thread: its stroke may need
    // the GUI thread itself (brush resources, updates), which would deadlock.
    // Poll until it is idle instead.
    m_projecting = false;
    m_finishing = true;
    m_finishTimer.start();
}

void Viewport3DStrokeController::slotPollBufferDone()
{
    if (m_bufferImage && !m_bufferImage->isIdle()) return;
    m_finishTimer.stop();
    applyProjection();
    m_finishing = false;
}

void Viewport3DStrokeController::applyProjection()
{
    m_bufferTimer.stop();

    // last changes of the stroke
    if (m_bufferImage && m_viewport && !m_pendingBufferRect.isEmpty()) {
        slotFlushBuffer();
    }
    if (m_bufferImage) m_bufferImage->disconnect(this);

    m_bufferImage.clear();
    m_bufferLayer.clear();
    m_pendingBufferRect = QRect();

    KisImageSP image = m_targetImage;
    if (image && m_liveStroke) {
        image->endStroke(m_liveStroke);
    }
    m_liveStroke.clear();
    m_liveStrategy = nullptr;
    m_targetImage = KisImageWSP();

    if (m_viewport) m_viewport->endProjectionStroke();
}
