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
#include <QElapsedTimer>
#include <QHash>
#include <QUuid>

#include <KoCanvasObserverBase.h>
#include <kis_canvas2.h>

#include "UVOverlayDecoration.h"
#include "Viewport3DDocumentState.h"

class QAction;
class QActionGroup;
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
    void slotCreateGroups();
    void slotMapChanged(int index);
    void slotNodeActivated(KisNodeSP node);
    void slotImageStructureChanged();

private:
    enum Display { DisplayMaterial = 0, DisplayActiveMap, DisplayActiveLayer };

    /// Texture set keys of the model, and whether the document has groups for them.
    QStringList setKeys() const;
    bool hasTextureSets() const;
    /// Re-reads the groups: viewport textures, canvas visibility, paintable meshes, overlay.
    /// With @p activateLayer, a layer of the active set and map becomes the active layer.
    void updateTextureSets(bool activateLayer);
    void updateTextureSetUi();
    void setActiveSet(const QString &key, int map, bool activateLayer);
    void applyCanvasVisibility(KisImageSP image, const QStringList &keys);
    void setCanvasVisible(KisNodeSP node, bool visible);
    void setDisplay(int display);
    QString meshKey(int mesh) const;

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

    // texture sets
    QComboBox *m_mapCombo {nullptr};
    QToolButton *m_groupsButton {nullptr};
    QToolButton *m_layerViewButton {nullptr};
    QToolButton *m_orthoButton {nullptr};
    QToolButton *m_symmetryButton {nullptr};
    QAction *m_envAction {nullptr};
    QAction *m_gridAction {nullptr};
    QActionGroup *m_displayGroup {nullptr};
    QString m_activeKey;
    int m_activeMap {0};
    int m_display {DisplayMaterial};
    bool m_switching {false};
    bool m_updatingDisplay {false};
    bool m_canvasVisibilityChanged {false};
    QHash<QString, KisNodeWSP> m_lastLayer;     ///< per set and map, the layer last painted on
    QHash<QUuid, quint8> m_savedOpacity;        ///< opacity of groups hidden on the canvas
    QTimer m_structureTimer;
    QVector<QString> m_meshSetOverride;          ///< per mesh, set chosen by separating; empty: by material
    class QSlider *m_bumpSlider {nullptr};
    QElapsedTimer m_ignoreActivations;
};

#endif
