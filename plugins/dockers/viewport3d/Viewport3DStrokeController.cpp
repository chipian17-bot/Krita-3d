/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Viewport3DStrokeController.h"

#include <KoPointerEvent.h>
#include <klocalizedstring.h>
#include <kundo2magicstring.h>

#include <KisViewManager.h>
#include <kis_icon_utils.h>
#include <kis_image.h>
#include <kis_node.h>
#include <kis_painting_information_builder.h>
#include <kis_tool_freehand_helper.h>

Viewport3DStrokeController::Viewport3DStrokeController()
    // the base builder maps document points 1:1 to image pixels, which is
    // exactly what we feed it
    : m_infoBuilder(new KisPaintingInformationBuilder())
{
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
    if (m_canvas) {
        m_helper.reset(new KisToolFreehandHelper(m_infoBuilder.data(), m_canvas->resourceManager(),
                                                 kundo2_i18n("3D Paint")));
    }
}

bool Viewport3DStrokeController::begin(KoPointerEvent *event, const QPointF &imagePos)
{
    if (m_active) end();
    if (!m_canvas || !m_helper) return false;

    KisImageWSP image = m_canvas->image();
    KisViewManager *viewManager = m_canvas->viewManager();
    KisNodeSP node = viewManager ? viewManager->activeNode() : KisNodeSP();

    if (!image || !node || !node->paintDevice() || !node->isEditable()) {
        if (viewManager) {
            viewManager->showFloatingMessage(i18n("Select an unlocked paint layer to paint on the model"),
                                             KisIconUtils::loadIcon("object-locked"));
        }
        return false;
    }

    m_helper->initPaint(event, imagePos, image, node, image.data());
    m_active = true;
    m_lastPos = imagePos;
    return true;
}

void Viewport3DStrokeController::move(KoPointerEvent *event, const QPointF &imagePos)
{
    if (!m_active) return;
    m_helper->paintEvent(event);
    m_lastPos = imagePos;
}

void Viewport3DStrokeController::end()
{
    if (!m_active) return;
    m_helper->endPaint();
    m_active = false;
}
