/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Viewport3DDock.h"

#include <QApplication>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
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

#include "ModelLoader.h"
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

    // toolbar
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

    QToolButton *paintButton = new QToolButton(page);
    paintButton->setIcon(KisIconUtils::loadIcon("krita_tool_freehand"));
    paintButton->setToolTip(i18n("Paint on the model with the current brush and layer"));
    paintButton->setCheckable(true);
    paintButton->setChecked(true);
    paintButton->setAutoRaise(true);
    connect(paintButton, SIGNAL(toggled(bool)), SLOT(slotPaintToggled(bool)));
    bar->addWidget(paintButton);

    QComboBox *paintModeCombo = new QComboBox(page);
    paintModeCombo->addItem(i18n("Projection"), int(Viewport3DStrokeController::Projection));
    paintModeCombo->addItem(i18n("UV space"), int(Viewport3DStrokeController::UVSpace));
    paintModeCombo->setToolTip(i18n("Projection: brushes keep their on-screen shape and cross UV seams. "
                                     "UV space: dabs are placed directly in the texture."));
    bar->addWidget(paintModeCombo);

    QToolButton *lockSizeButton = new QToolButton(page);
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
    });
    bar->addWidget(lockSizeButton);

    connect(paintModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, paintModeCombo, lockSizeButton](int index) {
        const auto mode = Viewport3DStrokeController::Mode(paintModeCombo->itemData(index).toInt());
        m_strokeController->setMode(mode);
        // UV space strokes are always sized in texture pixels
        lockSizeButton->setEnabled(mode == Viewport3DStrokeController::Projection);
        m_viewport->update();
    });

    QToolButton *uvButton = new QToolButton(page);
    uvButton->setText(i18nc("short for UV layout overlay", "UV"));
    uvButton->setToolTip(i18n("Show the UV layout on the 2D canvas"));
    uvButton->setCheckable(true);
    uvButton->setChecked(true);
    uvButton->setAutoRaise(true);
    connect(uvButton, SIGNAL(toggled(bool)), SLOT(slotUVOverlayToggled(bool)));
    bar->addWidget(uvButton);

    QToolButton *frameButton = new QToolButton(page);
    frameButton->setIcon(KisIconUtils::loadIcon("zoom-fit"));
    frameButton->setToolTip(i18n("Frame model (F)"));
    frameButton->setAutoRaise(true);
    bar->addWidget(frameButton);

    QToolButton *helpButton = new QToolButton(page);
    helpButton->setText(QStringLiteral("?"));
    helpButton->setAutoRaise(true);
    helpButton->setToolTip(i18n("<p><b>Left drag / pen:</b> paint on the selected mesh (all visible meshes if none is selected)<br/>"
                                "<b>Space + drag:</b> orbit &nbsp; <b>Shift+Space + drag:</b> pan &nbsp; <b>Ctrl+Space + drag:</b> zoom<br/>"
                                "<b>Middle drag</b> or <b>Alt + left drag:</b> orbit<br/>"
                                "<b>Right drag, Shift + middle drag</b> or <b>Alt + middle drag:</b> pan<br/>"
                                "<b>Alt + right drag</b> or <b>wheel:</b> zoom<br/>"
                                "<b>Ctrl+click:</b> select mesh (on empty space: deselect)<br/>"
                                "<b>F:</b> frame &nbsp; <b>Home:</b> reset view &nbsp; <b>Arrows:</b> orbit &nbsp; <b>+/-:</b> zoom<br/>"
                                "<b>Numpad 1 / 3 / 7:</b> front / right / top (with Ctrl: back / left / bottom)</p>"));
    connect(helpButton, &QToolButton::clicked, this, [helpButton]() {
        QToolTip::showText(helpButton->mapToGlobal(QPoint(0, helpButton->height())), helpButton->toolTip(), helpButton);
    });
    bar->addWidget(helpButton);

    m_statusLabel = new QLabel(page);
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bar->addWidget(m_statusLabel, 1);
    layout->addLayout(bar);

    // viewport + mesh list
    QSplitter *splitter = new QSplitter(Qt::Vertical, page);

    m_viewport = new Viewport3DWidget(splitter);
    m_viewport->setStrokeController(m_strokeController.data());
    m_strokeController->setViewport(m_viewport);
    m_viewport->setPaintingEnabled(true);
    connect(frameButton, SIGNAL(clicked()), m_viewport, SLOT(frameAll()));
    connect(m_viewport, SIGNAL(selectedMeshChanged(int)), SLOT(slotViewportSelectionChanged(int)));
    splitter->addWidget(m_viewport);

    QWidget *listPage = new QWidget(splitter);
    QVBoxLayout *listLayout = new QVBoxLayout(listPage);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(2);

    m_meshList = new QTreeWidget(listPage);
    m_meshList->setHeaderLabels({i18n("Meshes")});
    m_meshList->setRootIsDecorated(false);
    m_meshList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_meshList->setToolTip(i18n("Check to show, uncheck to hide. Click to select."));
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
    m_canvas = dynamic_cast<KisCanvas2*>(canvas);
    m_strokeController->setCanvas(m_canvas);
    m_viewport->setImage(m_canvas ? m_canvas->image() : KisImageWSP());

    if (m_canvas && !m_canvas->decoration(UVOverlayDecoration::Id)) {
        m_canvas->addDecoration(new UVOverlayDecoration(m_canvas->imageView(), m_uvOverlay));
    }
    syncOverlay();
}

void Viewport3DDock::unsetCanvas()
{
    m_canvas = nullptr;
    m_strokeController->setCanvas(nullptr);
    m_viewport->setImage(KisImageWSP());
}

void Viewport3DDock::syncOverlay()
{
    const int count = m_viewport->model().meshes.size();
    m_uvOverlay->meshVisible.resize(count);
    for (int i = 0; i < count; ++i) {
        m_uvOverlay->meshVisible[i] = m_viewport->isMeshVisible(i);
    }
    m_uvOverlay->selectedMesh = m_viewport->selectedMesh();
    m_uvOverlay->generation++;
    if (m_canvas) {
        m_canvas->updateCanvas();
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

    m_viewport->setModel(model);
    m_uvOverlay->setModel(model);
    rebuildMeshList();
    syncOverlay();

    int triangles = 0;
    bool missingUVs = false;
    for (const Viewport3DMesh &mesh : std::as_const(model.meshes)) {
        triangles += mesh.vertexCount / 3;
        missingUVs |= !mesh.hasUVs;
    }
    QString status = i18n("%1: %2 meshes, %3 triangles", QFileInfo(path).fileName(),
                          model.meshes.size(), triangles);
    if (missingUVs) {
        status += i18n(" (some meshes have no UVs)");
    }
    m_statusLabel->setText(status);
    m_statusLabel->setToolTip(status);
}

void Viewport3DDock::slotViewModeChanged(int index)
{
    m_viewport->setViewMode(Viewport3DWidget::ViewMode(m_viewModeCombo->itemData(index).toInt()));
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
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(0, m_viewport->isMeshVisible(i) ? Qt::Checked : Qt::Unchecked);
        item->setData(0, Qt::UserRole, i);
    }
    m_updatingList = false;
}

void Viewport3DDock::slotMeshItemChanged(QTreeWidgetItem *item, int column)
{
    if (m_updatingList || column != 0) return;
    m_viewport->setMeshVisible(item->data(0, Qt::UserRole).toInt(), item->checkState(0) == Qt::Checked);
    syncOverlay();
}

void Viewport3DDock::slotListSelectionChanged()
{
    if (m_updatingList) return;
    const QList<QTreeWidgetItem*> items = m_meshList->selectedItems();
    m_viewport->setSelectedMesh(items.isEmpty() ? -1 : items.first()->data(0, Qt::UserRole).toInt());
}

void Viewport3DDock::slotViewportSelectionChanged(int index)
{
    m_updatingList = true;
    m_meshList->clearSelection();
    if (index >= 0 && index < m_meshList->topLevelItemCount()) {
        QTreeWidgetItem *item = m_meshList->topLevelItem(index);
        item->setSelected(true);
        m_meshList->scrollToItem(item);
    }
    m_updatingList = false;
    syncOverlay();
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
}

void Viewport3DDock::slotIsolateSelected()
{
    const int selected = m_viewport->selectedMesh();
    if (selected < 0) return;
    m_updatingList = true;
    for (int i = 0; i < m_meshList->topLevelItemCount(); ++i) {
        const bool visible = (i == selected);
        m_meshList->topLevelItem(i)->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked);
        m_viewport->setMeshVisible(i, visible);
    }
    m_updatingList = false;
    syncOverlay();
}
