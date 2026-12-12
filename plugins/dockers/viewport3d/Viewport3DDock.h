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
#include <QTimer>

#include <KoCanvasObserverBase.h>
#include <kis_canvas2.h>

#include "UVOverlayDecoration.h"
#include "Viewport3DDocumentState.h"

class QComboBox;
class QToolButton;
class KisDocument;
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
    void slotExportTexture();
    void slotStateChanged();
    void slotStoreState();
    void slotDocumentModified(bool modified);

private:
    void rebuildMeshList();
    void syncOverlay();
    void updateStatus();
    void applyModel(const Viewport3DModel &model);
    /// Shows the model saved in the current document, if it has one.
    void restoreFromDocument();
    /// Writes the model and view into the document. Unless @p force, only
    /// when the document has unsaved changes anyway.
    void storeState(bool force);
    Viewport3DDocumentState::View currentView() const;
    KisDocument *document() const;

    QPointer<KisCanvas2> m_canvas;
    Viewport3DWidget *m_viewport {nullptr};
    QComboBox *m_viewModeCombo {nullptr};
    QComboBox *m_paintModeCombo {nullptr};
    QToolButton *m_lockSizeButton {nullptr};
    QToolButton *m_uvButton {nullptr};
    QTreeWidget *m_meshList {nullptr};
    QLabel *m_statusLabel {nullptr};
    bool m_updatingList {false};
    UVOverlayDataSP m_uvOverlay;

    // saving with the document
    QByteArray m_modelData;          ///< serialized current model
    KisImageWSP m_modelStoredIn;     ///< image that already holds m_modelData
    bool m_stateDirty {false};
    bool m_restoring {false};
    QTimer m_stateTimer;
    QScopedPointer<Viewport3DStrokeController> m_strokeController;
};

#endif
