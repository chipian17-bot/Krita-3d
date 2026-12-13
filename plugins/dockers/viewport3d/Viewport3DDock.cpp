/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Viewport3DDock.h"

#include <QApplication>
#include <QComboBox>
#include <QFileDialog>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QActionGroup>
#include <QMenu>
#include <QElapsedTimer>
#include <QSlider>
#include <QWidgetAction>
#include <QPainter>
#include <QLabel>
#include <QMessageBox>
#include <QSplitter>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <klocalizedstring.h>
#include <kis_icon_utils.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <KisDocument.h>
#include <kundo2stack.h>
#include <KisViewManager.h>
#include <KisView.h>
#include <kis_node_manager.h>
#include <kis_layer.h>
#include <kis_group_layer.h>

#include "ModelLoader.h"
#include "TextureExport.h"
#include "Viewport3DTextureSets.h"
#include "Viewport3DStrokeController.h"
#include "Viewport3DWidget.h"

Viewport3DDock::Viewport3DDock()
    : QDockWidget(i18n("3D Viewport"))
    , m_uvOverlay(new UVOverlayData)
    , m_strokeController(new Viewport3DStrokeController)
{
    QWidget *page = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(page);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);

    // toolbar, first row: model and view
    QHBoxLayout *bar = new QHBoxLayout;
    bar->setSpacing(2);

    QToolButton *openButton = new QToolButton(page);
    openButton->setIcon(KisIconUtils::loadIcon("document-open"));
    openButton->setToolTip(i18n("Import a 3D model (OBJ, FBX, glTF, ...)"));
    openButton->setAutoRaise(true);
    connect(openButton, SIGNAL(clicked()), SLOT(slotOpenModel()));
    bar->addWidget(openButton);

    m_viewModeCombo = new QComboBox(page);
    m_viewModeCombo->addItem(i18n("Lit"), int(Viewport3DWidget::Lit));
    m_viewModeCombo->addItem(i18n("Flat"), int(Viewport3DWidget::Flat));
    m_viewModeCombo->addItem(i18n("Wireframe"), int(Viewport3DWidget::Wireframe));
    m_viewModeCombo->addItem(i18n("Unlit"), int(Viewport3DWidget::Unlit));
    m_viewModeCombo->setToolTip(i18n("View mode"));
    connect(m_viewModeCombo, SIGNAL(currentIndexChanged(int)), SLOT(slotViewModeChanged(int)));
    bar->addWidget(m_viewModeCombo);

    // display options
    QToolButton *displayButton = new QToolButton(page);
    displayButton->setIcon(KisIconUtils::loadIcon("configure"));
    displayButton->setToolTip(i18n("Display options"));
    displayButton->setPopupMode(QToolButton::InstantPopup);
    displayButton->setAutoRaise(true);
    QMenu *displayMenu = new QMenu(displayButton);
    m_envAction = displayMenu->addAction(i18n("Environment light"));
    m_envAction->setCheckable(true);
    m_envAction->setChecked(true);
    m_envAction->setToolTip(i18n("Soft studio lighting and reflections, so roughness shows"));
    connect(m_envAction, &QAction::toggled, this, [this](bool on) {
        m_viewport->setEnvironmentLight(on);
        slotStateChanged();
    });
    m_gridAction = displayMenu->addAction(i18n("Grid"));
    m_gridAction->setCheckable(true);
    m_gridAction->setChecked(true);
    connect(m_gridAction, &QAction::toggled, this, [this](bool on) {
        m_viewport->setGridVisible(on);
        slotStateChanged();
    });
    {
        QWidget *bumpBox = new QWidget(displayMenu);
        QHBoxLayout *bumpLayout = new QHBoxLayout(bumpBox);
        bumpLayout->setContentsMargins(8, 2, 8, 2);
        bumpLayout->addWidget(new QLabel(i18n("Height bumps"), bumpBox));
        m_bumpSlider = new QSlider(Qt::Horizontal, bumpBox);
        m_bumpSlider->setRange(0, 100);
        m_bumpSlider->setValue(50);
        m_bumpSlider->setToolTip(i18n("How strongly the Height map shows as bumps in the 3D view"));
        bumpLayout->addWidget(m_bumpSlider);
        QWidgetAction *bumpAction = new QWidgetAction(displayMenu);
        bumpAction->setDefaultWidget(bumpBox);
        displayMenu->addAction(bumpAction);
        connect(m_bumpSlider, &QSlider::valueChanged, this, [this](int value) {
            m_viewport->setBumpStrength(value / 100.0f);
            slotStateChanged();
        });
    }
    displayMenu->addSeparator();
    displayMenu->addSection(i18n("Show on the model"));
    m_displayGroup = new QActionGroup(displayMenu);
    const QStringList displayNames = {i18n("Material (all maps)"), i18n("Active map only"), i18n("Active layer only")};
    for (int i = 0; i < displayNames.size(); ++i) {
        QAction *action = displayMenu->addAction(displayNames[i]);
        action->setCheckable(true);
        action->setChecked(i == 0);
        action->setData(i);
        m_displayGroup->addAction(action);
    }
    connect(m_displayGroup, &QActionGroup::triggered, this, [this](QAction *action) { setDisplay(action->data().toInt()); });
    displayButton->setMenu(displayMenu);
    bar->addWidget(displayButton);

    m_orthoButton = new QToolButton(page);
    m_orthoButton->setText(i18nc("orthographic view, keep short", "Ortho"));
    m_orthoButton->setToolTip(i18n("Orthographic view, no perspective (numpad 5)"));
    m_orthoButton->setCheckable(true);
    m_orthoButton->setAutoRaise(true);
    bar->addWidget(m_orthoButton);

    QToolButton *frameButton = new QToolButton(page);
    frameButton->setIcon(KisIconUtils::loadIcon("zoom-fit"));
    frameButton->setToolTip(i18n("Frame model (F)"));
    frameButton->setAutoRaise(true);
    bar->addWidget(frameButton);

    QToolButton *helpButton = new QToolButton(page);
    helpButton->setText(QStringLiteral("?"));
    helpButton->setAutoRaise(true);
    helpButton->setToolTip(i18n("<p><b>Left drag / pen:</b> paint on the selected mesh (all meshes of the active texture set if none is selected)<br/>"
                                "<b>Space + drag:</b> orbit &nbsp; <b>Shift+Space + drag:</b> pan &nbsp; <b>Ctrl+Space + drag:</b> zoom<br/>"
                                "<b>Middle drag</b> or <b>Alt + left drag:</b> orbit<br/>"
                                "<b>Right drag, Shift + middle drag</b> or <b>Alt + middle drag:</b> pan<br/>"
                                "<b>Alt + right drag</b> or <b>wheel:</b> zoom<br/>"
                                "<b>Ctrl+click:</b> select mesh (on empty space: deselect)<br/>"
                                "<b>F:</b> frame &nbsp; <b>Home:</b> reset view &nbsp; <b>Arrows:</b> orbit &nbsp; <b>+/-:</b> zoom<br/>"
                                "<b>Numpad 1 / 3 / 7:</b> front / right / top (with Ctrl: back / left / bottom)<br/>"
                                "<b>Numpad 5:</b> perspective / orthographic</p>"));
    connect(helpButton, &QToolButton::clicked, this, [helpButton]() {
        QToolTip::showText(helpButton->mapToGlobal(QPoint(0, helpButton->height())), helpButton->toolTip(), helpButton);
    });
    bar->addWidget(helpButton);

    m_statusLabel = new QLabel(page);
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bar->addWidget(m_statusLabel, 1);
    layout->addLayout(bar);

    // second row: painting
    QHBoxLayout *paintBar = new QHBoxLayout;
    paintBar->setSpacing(2);

    QToolButton *paintButton = new QToolButton(page);
    paintButton->setIcon(KisIconUtils::loadIcon("krita_tool_freehand"));
    paintButton->setToolTip(i18n("Paint on the model with the current brush and layer"));
    paintButton->setCheckable(true);
    paintButton->setChecked(true);
    paintButton->setAutoRaise(true);
    connect(paintButton, SIGNAL(toggled(bool)), SLOT(slotPaintToggled(bool)));
    paintBar->addWidget(paintButton);

    QComboBox *paintModeCombo = new QComboBox(page);
    m_paintModeCombo = paintModeCombo;
    paintModeCombo->addItem(i18n("UV space"), int(Viewport3DStrokeController::UVSpace));
    paintModeCombo->addItem(i18n("Projection"), int(Viewport3DStrokeController::Projection));
    paintModeCombo->setToolTip(i18n("UV space: dabs are placed directly in the texture. "
                                     "Projection: brushes keep their on-screen shape and cross UV seams."));
    paintBar->addWidget(paintModeCombo);

    QToolButton *lockSizeButton = new QToolButton(page);
    m_lockSizeButton = lockSizeButton;
    lockSizeButton->setEnabled(false); // UV space is the default
    lockSizeButton->setIcon(KisIconUtils::loadIcon("brush-size-increase"));
    lockSizeButton->setToolTip(i18n("Keep the brush size on the model: the size is measured in texture pixels, "
                                    "so zooming the view doesn't change how big the stroke is on the surface. "
                                    "Off: the size is in screen pixels."));
    lockSizeButton->setCheckable(true);
    lockSizeButton->setChecked(m_strokeController->lockBrushSize());
    lockSizeButton->setAutoRaise(true);
    connect(lockSizeButton, &QToolButton::toggled, this, [this](bool on) {
        m_strokeController->setLockBrushSize(on);
        m_viewport->update();
        slotStateChanged();
    });
    paintBar->addWidget(lockSizeButton);

    connect(paintModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, paintModeCombo, lockSizeButton](int index) {
        const auto mode = Viewport3DStrokeController::Mode(paintModeCombo->itemData(index).toInt());
        m_strokeController->setMode(mode);
        // UV space strokes are always sized in texture pixels
        lockSizeButton->setEnabled(mode == Viewport3DStrokeController::Projection);
        m_symmetryButton->setEnabled(mode == Viewport3DStrokeController::UVSpace);
        m_viewport->update();
        slotStateChanged();
    });

    m_symmetryButton = new QToolButton(page);
    m_symmetryButton->setIcon(KisIconUtils::loadIcon("symmetry-horizontal"));
    m_symmetryButton->setText(i18nc("mirror painting across X, keep short", "Mirror X"));
    m_symmetryButton->setToolTip(i18n("Mirror strokes across the model's center on X (UV space mode)"));
    m_symmetryButton->setCheckable(true);
    m_symmetryButton->setAutoRaise(true);
    connect(m_symmetryButton, &QToolButton::toggled, this, [this](bool on) {
        m_viewport->setSymmetryX(on);
        slotStateChanged();
    });
    paintBar->addWidget(m_symmetryButton);

    m_mapCombo = new QComboBox(page);
    for (int m = 0; m < Viewport3DTextureSets::MapCount; ++m) {
        m_mapCombo->addItem(Viewport3DTextureSets::mapDisplayName(m), m);
    }
    m_mapCombo->setToolTip(i18n("Texture map to paint: shows its layers on the 2D canvas and makes its top layer active"));
    connect(m_mapCombo, SIGNAL(activated(int)), SLOT(slotMapChanged(int)));
    paintBar->addWidget(m_mapCombo);

    m_layerViewButton = new QToolButton(page);
    m_layerViewButton->setIcon(KisIconUtils::loadIcon("visible"));
    m_layerViewButton->setToolTip(i18n("Show only the layer being painted on the model (quick toggle with the full texture)"));
    m_layerViewButton->setCheckable(true);
    m_layerViewButton->setAutoRaise(true);
    connect(m_layerViewButton, &QToolButton::toggled, this, [this](bool on) {
        if (m_updatingDisplay) return;
        setDisplay(on ? DisplayActiveLayer : DisplayMaterial);
    });
    paintBar->addWidget(m_layerViewButton);

    QToolButton *uvButton = new QToolButton(page);
    m_uvButton = uvButton;
    uvButton->setText(i18nc("short for UV layout overlay", "UV"));
    uvButton->setToolTip(i18n("Show the UV layout on the 2D canvas"));
    uvButton->setCheckable(true);
    uvButton->setChecked(true);
    uvButton->setAutoRaise(true);
    connect(uvButton, SIGNAL(toggled(bool)), SLOT(slotUVOverlayToggled(bool)));
    paintBar->addWidget(uvButton);

    QToolButton *exportButton = new QToolButton(page);
    exportButton->setIcon(KisIconUtils::loadIcon("document-export"));
    exportButton->setToolTip(i18n("Export the textures with seam padding, for game engines and Blender"));
    exportButton->setAutoRaise(true);
    connect(exportButton, SIGNAL(clicked()), SLOT(slotExportTexture()));
    paintBar->addWidget(exportButton);

    m_groupsButton = new QToolButton(page);
    m_groupsButton->setIcon(KisIconUtils::loadIcon("groupLayer"));
    m_groupsButton->setText(i18n("Texture groups"));
    m_groupsButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_groupsButton->setToolTip(i18n("With meshes selected: separate them into layer groups of their own "
                                    "(the other meshes share one group). Nothing selected: one group per material. "
                                    "Each group holds Color, Roughness, Metallic, Height and Emission. "
                                    "Only the active mesh's group shows on the 2D canvas."));
    m_groupsButton->setAutoRaise(true);
    connect(m_groupsButton, SIGNAL(clicked()), SLOT(slotCreateGroups()));
    paintBar->addWidget(m_groupsButton);
    paintBar->addStretch(1);
    layout->addLayout(paintBar);

    // viewport + mesh list
    QSplitter *splitter = new QSplitter(Qt::Vertical, page);

    m_viewport = new Viewport3DWidget(splitter);
    m_viewport->setStrokeController(m_strokeController.data());
    m_strokeController->setViewport(m_viewport);
    m_viewport->setPaintingEnabled(true);
    connect(frameButton, SIGNAL(clicked()), m_viewport, SLOT(frameAll()));
    connect(m_orthoButton, &QToolButton::toggled, m_viewport, &Viewport3DWidget::setOrthographic);
    connect(m_viewport, &Viewport3DWidget::orthographicChanged, this, [this](bool ortho) {
        m_orthoButton->setChecked(ortho);
        slotStateChanged();
    });
    connect(m_viewport, SIGNAL(selectedMeshChanged(int)), SLOT(slotViewportSelectionChanged(int)));
    connect(m_viewport, SIGNAL(cameraChanged()), SLOT(slotStateChanged()));

    m_stateTimer.setSingleShot(true);
    m_stateTimer.setInterval(1000);
    connect(&m_stateTimer, SIGNAL(timeout()), SLOT(slotStoreState()));
    splitter->addWidget(m_viewport);

    QWidget *listPage = new QWidget(splitter);
    QVBoxLayout *listLayout = new QVBoxLayout(listPage);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(2);

    m_meshList = new QTreeWidget(listPage);
    m_meshList->setHeaderLabels({i18n("Meshes"), i18n("Texture set")});
    m_meshList->setRootIsDecorated(false);
    m_meshList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_meshList->setToolTip(i18n("Check to show, uncheck to hide. Click to select, Ctrl+click or Shift+click to select several."));
    connect(m_meshList, SIGNAL(itemChanged(QTreeWidgetItem*,int)), SLOT(slotMeshItemChanged(QTreeWidgetItem*,int)));
    connect(m_meshList, SIGNAL(itemSelectionChanged()), SLOT(slotListSelectionChanged()));
    listLayout->addWidget(m_meshList);

    QHBoxLayout *listBar = new QHBoxLayout;
    QToolButton *showAll = new QToolButton(listPage);
    showAll->setText(i18n("Show all"));
    connect(showAll, SIGNAL(clicked()), SLOT(slotShowAll()));
    QToolButton *isolate = new QToolButton(listPage);
    isolate->setText(i18n("Isolate selected"));
    connect(isolate, SIGNAL(clicked()), SLOT(slotIsolateSelected()));
    QToolButton *selectNone = new QToolButton(listPage);
    selectNone->setText(i18n("Select none"));
    selectNone->setToolTip(i18n("Paint on all visible meshes"));
    connect(selectNone, &QToolButton::clicked, this, [this]() { m_viewport->setSelectedMesh(-1); });
    listBar->addWidget(showAll);
    listBar->addWidget(isolate);
    listBar->addWidget(selectNone);
    listBar->addStretch(1);
    listLayout->addLayout(listBar);

    splitter->addWidget(listPage);
    splitter->setStretchFactor(0, 4);
    splitter->setStretchFactor(1, 1);
    layout->addWidget(splitter, 1);

    setWidget(page);
    m_statusLabel->setText(i18n("No model loaded"));

    m_structureTimer.setSingleShot(true);
    m_structureTimer.setInterval(100);
    connect(&m_structureTimer, &QTimer::timeout, this, [this]() { updateTextureSets(false); });
    updateTextureSetUi();
}

Viewport3DDock::~Viewport3DDock()
{
}

void Viewport3DDock::setCanvas(KoCanvasBase *canvas)
{
    if (m_canvas == canvas) return;

    if (m_canvas) {
        m_canvas->disconnectCanvasObserver(this);
    }
    // the previous document keeps its latest view
    if (m_stateDirty) storeState(false);
    if (KisDocument *doc = document()) doc->disconnect(this);

    if (m_canvas && m_canvas->image()) m_canvas->image()->disconnect(this);
    m_canvas = dynamic_cast<KisCanvas2*>(canvas);
    m_strokeController->setCanvas(m_canvas);
    m_viewport->setImage(m_canvas ? m_canvas->image() : KisImageWSP());
    m_lastLayer.clear();

    if (m_canvas && m_canvas->viewManager() && m_canvas->viewManager()->nodeManager()) {
        connect(m_canvas->viewManager()->nodeManager(), SIGNAL(sigNodeActivated(KisNodeSP)),
                this, SLOT(slotNodeActivated(KisNodeSP)), Qt::UniqueConnection);
    }
    if (m_canvas && m_canvas->image()) {
        // layers added, removed, moved or renamed: the texture sets may have changed
        KisImage *image = m_canvas->image().data();
        connect(image, SIGNAL(sigLayersChangedAsync()), SLOT(slotImageStructureChanged()), Qt::QueuedConnection);
        connect(image, SIGNAL(sigNodeAddedAsync(KisNodeSP,KisNodeAdditionFlags)), SLOT(slotImageStructureChanged()), Qt::QueuedConnection);
        connect(image, SIGNAL(sigRemoveNodeAsync(KisNodeSP)), SLOT(slotImageStructureChanged()), Qt::QueuedConnection);
        connect(image, SIGNAL(sigNodeChanged(KisNodeSP)), SLOT(slotImageStructureChanged()), Qt::QueuedConnection);
    }

    if (m_canvas && !m_canvas->decoration(UVOverlayDecoration::Id)) {
        m_canvas->addDecoration(new UVOverlayDecoration(m_canvas->imageView(), m_uvOverlay));
    }
    if (KisDocument *doc = document()) {
        connect(doc, SIGNAL(modified(bool)), this, SLOT(slotDocumentModified(bool)));
    }
    restoreFromDocument();
    updateTextureSets(false);
}

void Viewport3DDock::unsetCanvas()
{
    if (m_stateDirty) storeState(false);
    if (KisDocument *doc = document()) doc->disconnect(this);
    if (m_canvas && m_canvas->image()) m_canvas->image()->disconnect(this);
    m_canvas = nullptr;
    m_strokeController->setCanvas(nullptr);
    m_viewport->setImage(KisImageWSP());
}

void Viewport3DDock::syncOverlay()
{
    const int count = m_viewport->model().meshes.size();
    m_uvOverlay->meshVisible.resize(count);
    const bool sets = hasTextureSets();
    for (int i = 0; i < count; ++i) {
        // with texture sets, the canvas shows the active set only
        m_uvOverlay->meshVisible[i] = m_viewport->isMeshVisible(i) && (!sets || meshKey(i) == m_activeKey);
    }
    m_uvOverlay->selectedMesh = m_viewport->selectedMesh();
    m_uvOverlay->selectedMeshes = m_viewport->selectedMeshes();
    m_uvOverlay->generation++;
    if (m_canvas) {
        m_canvas->updateCanvas();
    }
    slotStateChanged();
}

// ---------------------------------------------------------------------------
// Saving the model and view with the document
// ---------------------------------------------------------------------------

KisDocument *Viewport3DDock::document() const
{
    return m_canvas && m_canvas->imageView() ? m_canvas->imageView()->document() : nullptr;
}

Viewport3DDocumentState::View Viewport3DDock::currentView() const
{
    Viewport3DDocumentState::View view;
    const Viewport3DWidget::CameraState camera = m_viewport->cameraState();
    view.valid = true;
    view.target = camera.target;
    view.yaw = camera.yaw;
    view.pitch = camera.pitch;
    view.distance = camera.distance;
    for (int i = 0; i < m_viewport->model().meshes.size(); ++i) {
        view.meshVisible.append(m_viewport->isMeshVisible(i));
    }
    view.selectedMesh = m_viewport->selectedMesh();
    view.viewMode = int(m_viewport->viewMode());
    view.paintMode = int(m_strokeController->mode());
    view.lockBrushSize = m_strokeController->lockBrushSize();
    view.uvOverlay = m_uvOverlay->enabled;
    view.activeTextureSet = m_activeKey;
    view.activeMap = m_activeMap;
    view.activeMapName = Viewport3DTextureSets::mapGroupName(m_activeMap);
    view.meshSets = m_meshSetOverride;
    view.bumpStrength = m_viewport->bumpStrength();
    view.display = m_display;
    view.orthographic = m_viewport->isOrthographic();
    view.symmetryX = m_viewport->symmetryX();
    view.environmentLight = m_viewport->environmentLight();
    view.grid = m_viewport->isGridVisible();
    return view;
}

void Viewport3DDock::slotStateChanged()
{
    if (m_restoring || m_viewport->model().isEmpty()) return;
    m_stateDirty = true;
    // Moving the camera alone shouldn't ask to save the document. The view
    // is written once the document has unsaved changes anyway.
    KisDocument *doc = document();
    if (doc && doc->isModified()) m_stateTimer.start();
}

void Viewport3DDock::slotDocumentModified(bool modified)
{
    if (modified && m_stateDirty && !m_stateTimer.isActive()) m_stateTimer.start();
}

void Viewport3DDock::slotStoreState()
{
    storeState(false);
}

void Viewport3DDock::storeState(bool force)
{
    if (!m_canvas || m_viewport->model().isEmpty() || m_modelData.isEmpty()) return;
    KisDocument *doc = document();
    KisImageSP image = m_canvas->image().toStrongRef();
    if (!doc || !image) return;
    if (!force && !doc->isModified()) return; // stays dirty until then

    // the mesh data is big: write it only once per document
    const bool needsModel = m_modelStoredIn.data() != image.data() || !Viewport3DDocumentState::hasModel(image);
    Viewport3DDocumentState::store(image, needsModel ? m_modelData : QByteArray(), currentView());
    m_modelStoredIn = image;
    m_stateDirty = false;
}

void Viewport3DDock::applyModel(const Viewport3DModel &model)
{
    m_viewport->setModel(model);
    m_uvOverlay->setModel(model);
    rebuildMeshList();
    updateStatus();
    updateTextureSets(false);
}

void Viewport3DDock::restoreFromDocument()
{
    KisImageSP image = m_canvas ? m_canvas->image().toStrongRef() : KisImageSP();
    if (!image || !Viewport3DDocumentState::hasModel(image)) {
        // a document without a model keeps showing the current one; it is
        // saved into it once that document is changed
        if (!m_viewport->model().isEmpty()) m_stateDirty = true;
        return;
    }
    if (m_modelStoredIn.data() == image.data() && !m_viewport->model().isEmpty()) return; // already shown

    Viewport3DModel model;
    Viewport3DDocumentState::View view;
    if (!Viewport3DDocumentState::load(image, &model, &view)) return;

    // Krita marks a document as changed when it reads extra annotations
    // from a .kra. Opening a file must not ask to save it again, so undo
    // that once, if nothing else happened to the document meanwhile.
    KisDocument *doc = document();
    if (doc && !doc->property("krita3d_restored").toBool()) {
        doc->setProperty("krita3d_restored", true);
        QPointer<KisDocument> d(doc);
        QTimer::singleShot(500, this, [d]() {
            if (d && d->isModified() && d->undoStack() && d->undoStack()->isClean()) d->setModified(false);
        });
    }

    m_restoring = true;
    m_meshSetOverride = view.valid ? view.meshSets : QVector<QString>();
    m_modelData = Viewport3DDocumentState::serializeModel(model);
    m_modelStoredIn = image;
    applyModel(model);

    if (view.valid) {
        for (int i = 0; i < view.meshVisible.size() && i < model.meshes.size(); ++i) {
            m_viewport->setMeshVisible(i, view.meshVisible[i]);
        }
        rebuildMeshList(); // checkboxes
        m_viewport->setSelectedMesh(view.selectedMesh);
        Viewport3DWidget::CameraState camera;
        camera.target = view.target;
        camera.yaw = view.yaw;
        camera.pitch = view.pitch;
        camera.distance = view.distance;
        m_viewport->setCameraState(camera);

        const int viewIndex = m_viewModeCombo->findData(view.viewMode);
        if (viewIndex >= 0) m_viewModeCombo->setCurrentIndex(viewIndex);
        const int paintIndex = m_paintModeCombo->findData(view.paintMode);
        if (paintIndex >= 0) m_paintModeCombo->setCurrentIndex(paintIndex);
        m_lockSizeButton->setChecked(view.lockBrushSize);
        m_uvButton->setChecked(view.uvOverlay);
        m_orthoButton->setChecked(view.orthographic);
        m_symmetryButton->setChecked(view.symmetryX);
        m_envAction->setChecked(view.environmentLight);
        m_gridAction->setChecked(view.grid);
        m_activeKey = view.activeTextureSet;
        m_activeMap = qBound(0, view.activeMap, int(Viewport3DTextureSets::MapCount) - 1);
        if (!view.activeMapName.isEmpty() && Viewport3DTextureSets::mapFromName(view.activeMapName) >= 0) {
            m_activeMap = Viewport3DTextureSets::mapFromName(view.activeMapName);
        } else if (view.activeMap == 2) {
            m_activeMap = Viewport3DTextureSets::Emission; // saved before Metallic and Height existed
        }
        m_viewport->setBumpStrength(view.bumpStrength);
        m_bumpSlider->setValue(qRound(view.bumpStrength * 100));
        setDisplay(view.display);
    }
    m_restoring = false;
    m_stateDirty = false;
    updateTextureSets(false);
    m_stateDirty = false;

    // The layer that was active when the document was saved wins: show its
    // set and map, so the canvas and the brush agree.
    QTimer::singleShot(0, this, [this]() {
        if (!hasTextureSets() || !m_canvas || !m_canvas->viewManager()) return;
        QString key;
        int map = 0;
        KisNodeSP node = m_canvas->viewManager()->activeNode();
        const bool dirty = m_stateDirty;
        if (node && Viewport3DTextureSets::locate(node, setKeys(), &key, &map)) {
            if (key != m_activeKey || map != m_activeMap) {
                m_activeKey = key;
                m_activeMap = map;
                updateTextureSets(false);
            }
        } else {
            updateTextureSets(true);
        }
        m_stateDirty = dirty;
    });
}

void Viewport3DDock::updateStatus()
{
    const Viewport3DModel &model = m_viewport->model();
    if (model.isEmpty()) {
        m_statusLabel->setText(i18n("No model loaded"));
        return;
    }
    int triangles = 0;
    bool missingUVs = false;
    for (const Viewport3DMesh &mesh : std::as_const(model.meshes)) {
        triangles += mesh.vertexCount / 3;
        missingUVs |= !mesh.hasUVs;
    }
    QString status = i18n("%1: %2 meshes, %3 triangles", QFileInfo(model.sourcePath).fileName(),
                          model.meshes.size(), triangles);
    if (missingUVs) {
        status += i18n(" (some meshes have no UVs)");
    }
    m_statusLabel->setText(status);
    m_statusLabel->setToolTip(status);
}

// ---------------------------------------------------------------------------
// Texture export with seam padding
// ---------------------------------------------------------------------------

void Viewport3DDock::slotExportTexture()
{
    KisImageSP image = m_canvas ? m_canvas->image().toStrongRef() : KisImageSP();
    if (!image) return;
    const Viewport3DModel &model = m_viewport->model();
    if (model.isEmpty()) {
        QMessageBox::information(this, i18n("Export Texture"), i18n("Import a model first: the padding follows its UV layout."));
        return;
    }

    bool ok = false;
    const int padding = QInputDialog::getInt(this, i18n("Export Texture"),
                                             i18n("Seam padding in pixels.\nColors are extended this far past the edges\n"
                                                  "of the UV islands, so seams don't show in\ngame engines or Blender."),
                                             16, 0, 512, 1, &ok);
    if (!ok) return;

    QString base = document() ? QFileInfo(document()->path()).completeBaseName() : QString();
    if (base.isEmpty()) base = QStringLiteral("texture");
    const QString path = QFileDialog::getSaveFileName(this, i18n("Export Texture"), base + QStringLiteral(".png"),
                                                      i18n("PNG image (*.png);;TGA image (*.tga);;JPEG image (*.jpg *.jpeg)"));
    if (path.isEmpty()) return;

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QRect bounds = image->bounds();
    const QFileInfo target(path);
    const QString suffix = target.suffix().toLower();
    const bool jpeg = suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg");

    struct Job {
        KisPaintDeviceSP device;
        QVector<bool> include;
        QString path;
        bool overBlack {false}; ///< emission: unpainted areas emit nothing
        QString normalPath;     ///< height: also write a normal map here
    };
    QVector<Job> jobs;
    const QStringList keys = setKeys();
    if (hasTextureSets()) {
        // one file per texture set and map: <name>_<set>_<map>.<ext>
        using namespace Viewport3DTextureSets;
        for (const QString &key : keys) {
            KisNodeSP set = findSetGroup(image, key);
            if (!set) continue;
            QVector<bool> include;
            for (int i = 0; i < model.meshes.size(); ++i) {
                include.append(m_viewport->isMeshVisible(i) && meshKey(i) == key);
            }
            for (int m = 0; m < MapCount; ++m) {
                KisNodeSP group = findMapGroup(set, m);
                if (!group) continue;
                Job job;
                job.device = group->projection();
                job.include = include;
                job.overBlack = m == Emission;
                if (m == Height) {
                    job.normalPath = target.dir().filePath(QStringLiteral("%1_%2_Normal.%3").arg(target.completeBaseName(),
                                                           fileNamePart(key), target.suffix()));
                }
                job.path = target.dir().filePath(QStringLiteral("%1_%2_%3.%4").arg(target.completeBaseName(),
                                                 fileNamePart(key), mapGroupName(m), target.suffix()));
                jobs.append(job);
            }
        }
    } else {
        // merged image
        Job job;
        job.device = image->projection();
        for (int i = 0; i < model.meshes.size(); ++i) job.include.append(m_viewport->isMeshVisible(i));
        job.path = path;
        jobs.append(job);
    }

    QStringList failed;
    int written = 0;
    for (const Job &job : jobs) {
        // 8 bit sRGB
        QImage texture = job.device->convertToQImage(nullptr, bounds.x(), bounds.y(), bounds.width(), bounds.height());
        // pad around the islands of the meshes that are shown
        const QImage coverage = TextureExport::uvCoverage(model, job.include, texture.size());
        TextureExport::dilate(texture, coverage, padding);
        if (job.overBlack) {
            QImage flat(texture.size(), QImage::Format_RGB32);
            flat.fill(Qt::black);
            QPainter gc(&flat);
            gc.drawImage(0, 0, texture);
            gc.end();
            texture = flat;
        }
        texture = texture.convertToFormat(jpeg ? QImage::Format_RGB32 : QImage::Format_ARGB32);
        if (!texture.save(job.path, nullptr, jpeg ? 95 : -1)) failed.append(job.path);
        if (!job.normalPath.isEmpty()) {
            const QImage normal = TextureExport::normalFromHeight(texture, 4.0f * m_viewport->bumpStrength() / 0.5f);
            if (!normal.save(job.normalPath, nullptr, jpeg ? 95 : -1)) failed.append(job.normalPath);
            ++written;
        }
        ++written;
    }
    QApplication::restoreOverrideCursor();

    if (!failed.isEmpty()) {
        QMessageBox::warning(this, i18n("Export Texture"), i18n("Could not write %1", failed.join(QStringLiteral(", "))));
    } else if (m_canvas && m_canvas->viewManager()) {
        m_canvas->viewManager()->showFloatingMessage(
            i18np("Texture exported with %2 px seam padding", "%1 textures exported with %2 px seam padding",
                  written, padding), QIcon());
    }
}

void Viewport3DDock::slotPaintToggled(bool enabled)
{
    m_viewport->setPaintingEnabled(enabled);
}

void Viewport3DDock::slotUVOverlayToggled(bool enabled)
{
    m_uvOverlay->enabled = enabled;
    syncOverlay();
}

void Viewport3DDock::slotOpenModel()
{
    const QString path = QFileDialog::getOpenFileName(this, i18n("Import 3D Model"), QString(),
                                                      ModelLoader::fileDialogFilter());
    if (path.isEmpty()) return;

    Viewport3DModel model;
    QString error;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = ModelLoader::load(path, model, &error);
    QApplication::restoreOverrideCursor();

    if (!ok) {
        QMessageBox::warning(this, i18n("Import 3D Model"),
                             i18n("Could not load %1:\n%2", QFileInfo(path).fileName(), error));
        return;
    }

    model.sourcePath = path;
    m_meshSetOverride.clear();
    m_modelData = Viewport3DDocumentState::serializeModel(model);
    m_modelStoredIn = KisImageWSP();
    applyModel(model);
    syncOverlay();
    // importing is a change to the document: save the model with it
    storeState(true);
}

void Viewport3DDock::slotViewModeChanged(int index)
{
    m_viewport->setViewMode(Viewport3DWidget::ViewMode(m_viewModeCombo->itemData(index).toInt()));
    slotStateChanged();
}

void Viewport3DDock::rebuildMeshList()
{
    m_updatingList = true;
    m_meshList->clear();
    const Viewport3DModel &model = m_viewport->model();
    for (int i = 0; i < model.meshes.size(); ++i) {
        const Viewport3DMesh &mesh = model.meshes[i];
        QTreeWidgetItem *item = new QTreeWidgetItem(m_meshList);
        item->setText(0, mesh.hasUVs ? mesh.name : i18n("%1 (no UVs)", mesh.name));
        item->setText(1, meshKey(i));
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(0, m_viewport->isMeshVisible(i) ? Qt::Checked : Qt::Unchecked);
        item->setData(0, Qt::UserRole, i);
        item->setSelected(m_viewport->selectedMeshes().contains(i));
    }
    m_updatingList = false;
}

void Viewport3DDock::slotMeshItemChanged(QTreeWidgetItem *item, int column)
{
    if (m_updatingList || column != 0) return;
    m_viewport->setMeshVisible(item->data(0, Qt::UserRole).toInt(), item->checkState(0) == Qt::Checked);
    syncOverlay();
    storeState(true); // hiding a mesh is an edit, like hiding a layer
}

void Viewport3DDock::slotListSelectionChanged()
{
    if (m_updatingList) return;
    QVector<int> meshes;
    for (QTreeWidgetItem *item : m_meshList->selectedItems()) meshes.append(item->data(0, Qt::UserRole).toInt());
    // the item clicked last decides the active set
    QTreeWidgetItem *current = m_meshList->currentItem();
    if (current && current->isSelected()) {
        const int c = current->data(0, Qt::UserRole).toInt();
        meshes.removeAll(c);
        meshes.append(c);
    }
    m_viewport->setSelectedMeshes(meshes);
}

void Viewport3DDock::slotViewportSelectionChanged(int index)
{
    m_updatingList = true;
    const QVector<int> selected = m_viewport->selectedMeshes();
    for (int i = 0; i < m_meshList->topLevelItemCount(); ++i) {
        m_meshList->topLevelItem(i)->setSelected(selected.contains(i));
    }
    if (index >= 0 && index < m_meshList->topLevelItemCount()) {
        m_meshList->setCurrentItem(m_meshList->topLevelItem(index), 0, QItemSelectionModel::NoUpdate);
        m_meshList->scrollToItem(m_meshList->topLevelItem(index));
    }
    m_updatingList = false;
    if (!m_switching && index >= 0 && hasTextureSets() && meshKey(index) != m_activeKey) {
        // painting goes to the selected mesh's texture set
        setActiveSet(meshKey(index), m_activeMap, true);
    } else {
        syncOverlay();
    }
    storeState(true);
}

void Viewport3DDock::slotShowAll()
{
    m_updatingList = true;
    for (int i = 0; i < m_meshList->topLevelItemCount(); ++i) {
        m_meshList->topLevelItem(i)->setCheckState(0, Qt::Checked);
        m_viewport->setMeshVisible(i, true);
    }
    m_updatingList = false;
    syncOverlay();
    storeState(true);
}

void Viewport3DDock::slotIsolateSelected()
{
    const QVector<int> selected = m_viewport->selectedMeshes();
    if (selected.isEmpty()) return;
    m_updatingList = true;
    for (int i = 0; i < m_meshList->topLevelItemCount(); ++i) {
        const bool visible = selected.contains(i);
        m_meshList->topLevelItem(i)->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked);
        m_viewport->setMeshVisible(i, visible);
    }
    m_updatingList = false;
    syncOverlay();
    storeState(true);
}

// ---------------------------------------------------------------------------
// Texture sets: a layer group per material, with a group per texture map
// ---------------------------------------------------------------------------

QString Viewport3DDock::meshKey(int mesh) const
{
    const Viewport3DModel &model = m_viewport->model();
    if (mesh < 0 || mesh >= model.meshes.size()) return QString();
    // set by separating meshes into their own groups
    if (mesh < m_meshSetOverride.size() && !m_meshSetOverride[mesh].isEmpty()) return m_meshSetOverride[mesh];
    return model.meshes[mesh].textureSetKey();
}

QStringList Viewport3DDock::setKeys() const
{
    // meshes without UVs can't show a texture, they get no set
    QStringList keys;
    const Viewport3DModel &model = m_viewport->model();
    for (int i = 0; i < model.meshes.size(); ++i) {
        const QString key = meshKey(i);
        if (model.meshes[i].hasUVs && !keys.contains(key)) keys.append(key);
    }
    return keys;
}

bool Viewport3DDock::hasTextureSets() const
{
    KisImageSP image = m_canvas ? m_canvas->image().toStrongRef() : KisImageSP();
    return image && !m_viewport->model().isEmpty() && Viewport3DTextureSets::hasAnySetGroup(image, setKeys());
}

void Viewport3DDock::slotCreateGroups()
{
    KisImageSP image = m_canvas ? m_canvas->image().toStrongRef() : KisImageSP();
    if (!image || !m_canvas->viewManager()) return;
    if (m_viewport->model().isEmpty()) {
        QMessageBox::information(this, i18n("Texture Groups"), i18n("Import a model first: the groups follow its materials."));
        return;
    }
    using namespace Viewport3DTextureSets;
    const Viewport3DModel &model = m_viewport->model();
    QVector<int> selected;
    for (int i : m_viewport->selectedMeshes()) {
        if (model.meshes[i].hasUVs) selected.append(i);
    }

    QHash<QString, QString> sources;
    QString receiver;
    if (!selected.isEmpty()) {
        // Separate the selected meshes: each gets a group of its own, which
        // starts as a copy of the group it was in. Meshes not grouped yet
        // stay together in one shared group.
        m_meshSetOverride.resize(model.meshes.size());
        const QStringList before = setKeys();
        bool anyUngrouped = false;
        for (int i = 0; i < model.meshes.size(); ++i) {
            if (selected.contains(i) || !model.meshes[i].hasUVs) continue;
            if (!findSetGroup(image, meshKey(i))) anyUngrouped = true;
        }
        const QString shared = i18nc("layer group of meshes not separated", "Shared");
        for (int i = 0; i < model.meshes.size(); ++i) {
            if (selected.contains(i) || !model.meshes[i].hasUVs) continue;
            if (!findSetGroup(image, meshKey(i))) m_meshSetOverride[i] = shared;
        }
        if (anyUngrouped) receiver = shared;
        for (int i : selected) {
            const QString previous = meshKey(i);
            QString key = model.meshes[i].name;
            // a mesh name can clash with a material or another mesh
            int n = 2;
            QStringList taken = before;
            for (int j = 0; j < model.meshes.size(); ++j) {
                if (j != i) taken.append(meshKey(j));
            }
            while (key != previous && taken.contains(key)) key = QStringLiteral("%1 %2").arg(model.meshes[i].name).arg(n++);
            if (key == previous) continue; // already its own group
            m_meshSetOverride[i] = key;
            if (findSetGroup(image, previous)) sources.insert(key, previous);
        }
        if (receiver.isEmpty() && !hasAnySetGroup(image, before)) receiver = meshKey(selected.last());
        rebuildMeshList();
    }

    const QStringList keys = setKeys();
    if (!createGroups(m_canvas->viewManager(), image, keys, sources, receiver)) {
        m_canvas->viewManager()->showFloatingMessage(i18n("Every texture set already has its layer groups"), QIcon());
        return;
    }
    image->waitForDone();
    // Krita activates the layers it just added or moved, a little later.
    // That must not switch the active set away from the separated mesh.
    m_ignoreActivations.start();
    if (!selected.isEmpty()) {
        m_activeKey = meshKey(selected.last());
    } else if (m_activeKey.isEmpty() || !keys.contains(m_activeKey)) {
        const int sel = m_viewport->selectedMesh();
        m_activeKey = sel >= 0 ? meshKey(sel) : keys.first();
    }
    updateTextureSets(true);
    const QString key = m_activeKey;
    QTimer::singleShot(400, this, [this, key]() {
        m_ignoreActivations.invalidate();
        if (setKeys().contains(key)) setActiveSet(key, m_activeMap, true);
    });
    storeState(true);
    m_canvas->viewManager()->showFloatingMessage(
        selected.isEmpty()
            ? i18np("Texture groups ready for 1 texture set", "Texture groups ready for %1 texture sets", keys.size())
            : i18np("Separated 1 mesh into its own group", "Separated %1 meshes into their own groups", selected.size()),
        QIcon());
}

void Viewport3DDock::slotMapChanged(int index)
{
    setActiveSet(m_activeKey, m_mapCombo->itemData(index).toInt(), true);
}

void Viewport3DDock::slotNodeActivated(KisNodeSP node)
{
    if (m_switching || !node || m_viewport->model().isEmpty()) return;
    if (m_ignoreActivations.isValid() && m_ignoreActivations.elapsed() < 400) return;
    QString key;
    int map = 0;
    if (Viewport3DTextureSets::locate(node, setKeys(), &key, &map)) {
        m_lastLayer.insert(key + QLatin1Char('/') + QString::number(map), node);
        if (key != m_activeKey || map != m_activeMap) {
            // picked a layer of another set or map in the Layers docker: follow it
            const int selected = m_viewport->selectedMesh();
            if (selected >= 0 && meshKey(selected) != key) {
                m_switching = true;
                m_viewport->setSelectedMesh(-1);
                m_switching = false;
            }
            setActiveSet(key, map, false);
            return;
        }
    }
    if (m_display == DisplayActiveLayer) updateTextureSets(false);
}

void Viewport3DDock::slotImageStructureChanged()
{
    if (!m_structureTimer.isActive()) m_structureTimer.start();
}

void Viewport3DDock::setActiveSet(const QString &key, int map, bool activateLayer)
{
    m_activeKey = key;
    m_activeMap = qBound(0, map, int(Viewport3DTextureSets::MapCount) - 1);
    updateTextureSets(activateLayer);
    slotStateChanged();
}

void Viewport3DDock::setCanvasVisible(KisNodeSP node, bool visible)
{
    // Hidden on the canvas through opacity, not visibility: a hidden group
    // isn't rendered at all, but the 3D view still needs its pixels.
    const quint8 opacity = node->opacity();
    if (!visible && opacity > 0) {
        m_savedOpacity.insert(node->uuid(), opacity);
        node->setOpacity(0);
        m_canvasVisibilityChanged = true;
    } else if (visible && opacity == 0) {
        node->setOpacity(m_savedOpacity.value(node->uuid(), OPACITY_OPAQUE_U8));
        m_canvasVisibilityChanged = true;
    }
}

void Viewport3DDock::applyCanvasVisibility(KisImageSP image, const QStringList &keys)
{
    using namespace Viewport3DTextureSets;
    m_canvasVisibilityChanged = false;
    for (const QString &key : keys) {
        KisNodeSP set = findSetGroup(image, key);
        if (!set) continue;
        setCanvasVisible(set, key == m_activeKey);
        for (int m = 0; m < MapCount; ++m) {
            KisNodeSP group = findMapGroup(set, m);
            if (group) setCanvasVisible(group, m == m_activeMap);
        }
    }
    if (m_canvasVisibilityChanged) {
        // Recomposite the whole stack once. Per-node dirty requests while
        // the groups were just created could leave parts of the canvas stale.
        image->refreshGraphAsync(KisNodeSP(), image->bounds());
    }
}

void Viewport3DDock::updateTextureSets(bool activateLayer)
{
    using namespace Viewport3DTextureSets;
    const Viewport3DModel &model = m_viewport->model();
    KisImageSP image = m_canvas ? m_canvas->image().toStrongRef() : KisImageSP();
    KisViewManager *viewManager = m_canvas ? m_canvas->viewManager() : nullptr;
    KisNodeSP activeNode = viewManager ? viewManager->activeNode() : KisNodeSP();
    KisNodeSP activeLayer = activeNode && qobject_cast<KisLayer*>(activeNode.data()) ? activeNode : KisNodeSP();
    const QStringList keys = setKeys();
    const bool sets = image && !model.isEmpty() && hasAnySetGroup(image, keys);

    QVector<Viewport3DWidget::TextureSetSources> sources;
    QVector<int> meshSet(model.meshes.size(), 0);
    QVector<bool> paintable;

    if (!sets) {
        // one texture: the whole image, or the active layer
        Viewport3DWidget::TextureSetSources s;
        if (m_display == DisplayActiveLayer && activeLayer) {
            s.maps[Viewport3DWidget::ColorMap].node = activeLayer;
        } else {
            s.maps[Viewport3DWidget::ColorMap].imageProjection = true;
        }
        sources.append(s);
    } else {
        if (!keys.contains(m_activeKey) || !findSetGroup(image, m_activeKey)) {
            const int selected = m_viewport->selectedMesh();
            m_activeKey = selected >= 0 && findSetGroup(image, meshKey(selected)) ? meshKey(selected) : QString();
            for (int k = 0; m_activeKey.isEmpty() && k < keys.size(); ++k) {
                if (findSetGroup(image, keys[k])) m_activeKey = keys[k];
            }
        }
        for (const QString &key : keys) {
            Viewport3DWidget::TextureSetSources s;
            KisNodeSP set = findSetGroup(image, key);
            for (int m = 0; set && m < MapCount; ++m) {
                s.maps[m].node = findMapGroup(set, m);
            }
            if (set && key == m_activeKey) {
                if (m_display == DisplayActiveMap) {
                    s.maps[Viewport3DWidget::ColorMap].node = findMapGroup(set, m_activeMap);
                    for (int m = 1; m < MapCount; ++m) s.maps[m] = Viewport3DWidget::TextureSource();
                } else if (m_display == DisplayActiveLayer && activeLayer) {
                    s.maps[Viewport3DWidget::ColorMap].node = activeLayer;
                    for (int m = 1; m < MapCount; ++m) s.maps[m] = Viewport3DWidget::TextureSource();
                }
            }
            sources.append(s);
        }
        paintable.resize(model.meshes.size());
        for (int i = 0; i < model.meshes.size(); ++i) {
            const QString key = meshKey(i);
            meshSet[i] = keys.contains(key) && findSetGroup(image, key) ? keys.indexOf(key) : -1;
            paintable[i] = key == m_activeKey;
        }

        applyCanvasVisibility(image, keys);

        if (activateLayer && viewManager && viewManager->nodeManager()) {
            KisNodeSP mapGroup = findMapGroup(findSetGroup(image, m_activeKey), m_activeMap);
            QString nodeKey;
            int nodeMap = -1;
            const bool alreadyThere = activeNode && locate(activeNode, keys, &nodeKey, &nodeMap)
                    && nodeKey == m_activeKey && nodeMap == m_activeMap;
            if (mapGroup && !alreadyThere) {
                KisNodeSP target = m_lastLayer.value(m_activeKey + QLatin1Char('/') + QString::number(m_activeMap));
                QString targetKey;
                int targetMap = -1;
                if (!target || !locate(target, keys, &targetKey, &targetMap)
                        || targetKey != m_activeKey || targetMap != m_activeMap) {
                    target = defaultPaintLayer(mapGroup);
                }
                if (!target) target = mapGroup;
                m_switching = true;
                viewManager->nodeManager()->slotNonUiActivatedNode(target);
                m_switching = false;
                activeNode = target;
                if (m_display == DisplayActiveLayer && qobject_cast<KisLayer*>(target.data())) {
                    sources[keys.indexOf(m_activeKey)].maps[Viewport3DWidget::ColorMap].node = target;
                }
            }
        }
    }

    m_viewport->setTextureSets(sources, meshSet);
    m_viewport->setPaintableMeshes(paintable);
    updateTextureSetUi();
    syncOverlay();
}

void Viewport3DDock::updateTextureSetUi()
{
    const bool sets = hasTextureSets();
    m_mapCombo->setEnabled(sets);
    const int index = m_mapCombo->findData(m_activeMap);
    if (index >= 0 && m_mapCombo->currentIndex() != index) m_mapCombo->setCurrentIndex(index);
    m_groupsButton->setEnabled(!m_viewport->model().isEmpty());
    m_groupsButton->setToolButtonStyle(sets ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    m_viewport->setPaintTargetHint(sets ? i18n("%1 / %2", m_activeKey, Viewport3DTextureSets::mapDisplayName(m_activeMap)) : QString());
}

void Viewport3DDock::setDisplay(int display)
{
    m_display = qBound(0, display, int(DisplayActiveLayer));
    m_updatingDisplay = true;
    for (QAction *action : m_displayGroup->actions()) {
        action->setChecked(action->data().toInt() == m_display);
    }
    m_layerViewButton->setChecked(m_display == DisplayActiveLayer);
    m_updatingDisplay = false;
    if (!m_restoring) {
        updateTextureSets(false);
        slotStateChanged();
    }
}
