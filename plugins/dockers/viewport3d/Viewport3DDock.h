/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_DOCK_H
#define VIEWPORT3D_DOCK_H

#include <QDockWidget>
#include <QPointer>
#include <QScopedPointer>

#include <KoCanvasObserverBase.h>
#include <kis_canvas2.h>

#include "UVOverlayDecoration.h"

class QComboBox;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;
class Viewport3DWidget;
class Viewport3DStrokeController;

/**
 * Docker that holds the 3D viewport and the mesh list. The 2D canvas of the
 * active document is the texture of the model.
 */
class Viewport3DDock : public QDockWidget, public KoCanvasObserverBase
{
    Q_OBJECT
public:
    Viewport3DDock();
    ~Viewport3DDock() override;

    QString observerName() override { return QStringLiteral("Viewport3DDock"); }
    void setCanvas(KoCanvasBase *canvas) override;
    void unsetCanvas() override;

private Q_SLOTS:
    void slotOpenModel();
    void slotViewModeChanged(int index);
    void slotMeshItemChanged(QTreeWidgetItem *item, int column);
    void slotListSelectionChanged();
    void slotViewportSelectionChanged(int index);
    void slotShowAll();
    void slotIsolateSelected();
    void slotPaintToggled(bool enabled);
    void slotUVOverlayToggled(bool enabled);

private:
    void rebuildMeshList();
    void syncOverlay();

    QPointer<KisCanvas2> m_canvas;
    Viewport3DWidget *m_viewport {nullptr};
    QComboBox *m_viewModeCombo {nullptr};
    QTreeWidget *m_meshList {nullptr};
    QLabel *m_statusLabel {nullptr};
    bool m_updatingList {false};
    UVOverlayDataSP m_uvOverlay;
    QScopedPointer<Viewport3DStrokeController> m_strokeController;
};

#endif
