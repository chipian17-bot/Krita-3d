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
#include <kis_transaction.h>
#include <kis_command_utils.h>
#include <kis_processing_applicator.h>

#include "Viewport3DWidget.h"

namespace
{
/**
 * Paints the user's brush into the hidden screen buffer. The buffer must
 * receive a plain "over" stroke: blending mode, selection and alpha lock
 * apply later, when the projected stroke is composited onto the real layer.
 */
class ProjectionFreehandHelper : public KisToolFreehandHelper
{
public:
    using KisToolFreehandHelper::KisToolFreehandHelper;

protected:
    void adjustResourcesSnapshot(KisResourcesSnapshotSP resources) override
    {
        resources->setCompositeOpId(COMPOSITE_OVER);
        resources->setSelectionOverride(KisSelectionSP());
    }
};
} // namespace

Viewport3DStrokeController::Viewport3DStrokeController()
    // the base builder maps document points 1:1 to pixels, which is what we feed it
    : m_infoBuilder(new KisPaintingInformationBuilder())
{
    m_bufferTimer.setSingleShot(true);
    m_bufferTimer.setInterval(16);
    connect(&m_bufferTimer, SIGNAL(timeout()), SLOT(slotFlushBuffer()));

    m_finishTimer.setInterval(10);
    connect(&m_finishTimer, SIGNAL(timeout()), SLOT(slotPollBufferDone()));
}

Viewport3DStrokeController::~Viewport3DStrokeController()
{
    end();
}

void Viewport3DStrokeController::setCanvas(KisCanvas2 *canvas)
{
    if (m_canvas == canvas) return;
    end();
    m_canvas = canvas;
    m_helper.reset();
    m_projectionHelper.reset();
    if (m_canvas) {
        m_helper.reset(new KisToolFreehandHelper(m_infoBuilder.data(), m_canvas->resourceManager(),
                                                 kundo2_i18n("3D Paint")));
        m_projectionHelper.reset(new ProjectionFreehandHelper(m_infoBuilder.data(), m_canvas->resourceManager(),
                                                              kundo2_i18n("3D Paint")));
    }
}

void Viewport3DStrokeController::setMode(Mode mode)
{
    if (m_mode == mode) return;
    end();
    m_mode = mode;
}

bool Viewport3DStrokeController::targetNode(KisImageWSP *image, KisNodeSP *node) const
{
    if (!m_canvas) return false;
    KisViewManager *viewManager = m_canvas->viewManager();
    *image = m_canvas->image();
    *node = viewManager ? viewManager->activeNode() : KisNodeSP();

    if (!*image || !*node || !(*node)->paintDevice() || !(*node)->isEditable()) {
        if (viewManager) {
            viewManager->showFloatingMessage(i18n("Select an unlocked paint layer to paint on the model"),
                                             KisIconUtils::loadIcon("object-locked"));
        }
        return false;
    }
    return true;
}

bool Viewport3DStrokeController::begin(KoPointerEvent *event, const QPointF &imagePos)
{
    if (m_active) end();
    if (!m_helper) return false;

    KisImageWSP image;
    KisNodeSP node;
    if (!targetNode(&image, &node)) return false;

    m_helper->initPaint(event, imagePos, image, node, image.data());
    m_active = true;
    m_projecting = false;
    return true;
}

bool Viewport3DStrokeController::beginProjection(KoPointerEvent *event, const QPointF &screenPos)
{
    if (m_active) end();
    if (m_finishing) return false; // previous stroke is still being applied
    if (!m_projectionHelper || !m_viewport) return false;

    KisImageWSP image;
    KisNodeSP node;
    if (!targetNode(&image, &node)) return false;

    // What the real layer stroke would use, applied when the buffer is composited.
    KisResourcesSnapshotSP target = new KisResourcesSnapshot(image, node, m_canvas->resourceManager());
    m_targetNode = node;
    m_targetCompositeOp = target->compositeOpId();
    m_targetSelection = target->activeSelection();
    m_targetChannelFlags = target->channelLockFlags();

    if (!m_viewport->beginProjectionStroke()) return false;

    // Hidden screen-sized image in the layer's color space, so the brush
    // behaves exactly as on the canvas (colors, mixing, textures, pressure).
    const QSize size = m_viewport->strokeBufferSize();
    const KoColorSpace *cs = node->paintDevice()->colorSpace();
    m_bufferImage = new KisImage(nullptr, size.width(), size.height(), cs, QStringLiteral("viewport3d stroke"));
    m_bufferLayer = new KisPaintLayer(m_bufferImage, QStringLiteral("stroke"), OPACITY_OPAQUE_U8, cs);
    m_bufferImage->addNode(m_bufferLayer, m_bufferImage->rootLayer());
    // No initialRefreshGraph(): the layer is empty, and it would block the
    // GUI thread until the image's workers are free.
    connect(m_bufferImage.data(), SIGNAL(sigImageUpdated(QRect)), this, SLOT(slotBufferUpdated(QRect)),
            Qt::QueuedConnection);

    m_projectionHelper->initPaint(event, screenPos, m_bufferImage, m_bufferLayer, m_bufferImage.data());
    m_active = true;
    m_projecting = true;
    return true;
}

void Viewport3DStrokeController::move(KoPointerEvent *event, const QPointF &pos)
{
    Q_UNUSED(pos);
    if (!m_active) return;
    if (m_projecting) {
        m_projectionHelper->paintEvent(event);
    } else {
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

    KisImageSP bufferImage = m_bufferImage;
    m_bufferImage.clear();
    m_bufferLayer.clear();
    m_pendingBufferRect = QRect();

    KisNodeSP node = m_targetNode;
    m_targetNode.clear();
    KisSelectionSP selection = m_targetSelection;
    m_targetSelection.clear();

    if (!m_viewport) return;

    KisImageWSP image = m_canvas ? m_canvas->image() : KisImageWSP();
    if (!bufferImage || !image || !node || !node->paintDevice() || node->image() != image) {
        m_viewport->endProjectionStroke();
        return;
    }

    // final state of the stroke, then project it into texture space
    bufferImage->disconnect(this);
    const QRect b = bufferImage->bounds();
    m_viewport->updateProjectionStroke(
        bufferImage->projection()->convertToQImage(nullptr, b.x(), b.y(), b.width(), b.height()), b);

    const QRect bounds = image->bounds();
    QRect touched;
    const QImage baked = m_viewport->bakeProjectionStroke(bounds.size(), &touched);
    m_viewport->endProjectionStroke();
    if (baked.isNull() || touched.isEmpty()) return;

    // projected stroke as a paint device in the layer's color space
    KisPaintDeviceSP dst = node->paintDevice();
    KisPaintDeviceSP src = new KisPaintDevice(dst->colorSpace());
    const QImage part = baked.copy(touched).convertToFormat(QImage::Format_ARGB32);
    const QPoint origin = bounds.topLeft() + touched.topLeft();
    src->convertFromQImage(part, nullptr, origin.x(), origin.y());
    const QRect dirty(origin, touched.size());

    const QString compositeOp = m_targetCompositeOp.isEmpty() ? QString(COMPOSITE_OVER) : m_targetCompositeOp;
    const QBitArray channelFlags = m_targetChannelFlags;

    // Composite inside the image's own stroke queue, like any other edit,
    // so nothing on the GUI thread has to wait for the image.
    KisProcessingApplicator applicator(image, node, KisProcessingApplicator::NONE,
                                       KisImageSignalVector(), kundo2_i18n("3D Paint"));
    applicator.applyCommand(new KisCommandUtils::LambdaCommand(
        [node, dst, src, selection, compositeOp, channelFlags, dirty]() mutable -> KUndo2Command* {
            KisTransaction transaction(dst);
            KisPainter gc(dst, selection);
            gc.setCompositeOpId(compositeOp);
            if (!channelFlags.isEmpty()) {
                gc.setChannelFlags(channelFlags);
            }
            gc.bitBlt(dirty.topLeft(), src, dirty);
            gc.end();
            node->setDirty(dirty);
            return transaction.endAndTake();
        }),
        KisStrokeJobData::SEQUENTIAL, KisStrokeJobData::EXCLUSIVE);
    applicator.end();
}
