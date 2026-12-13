/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_DOCUMENT_STATE_H
#define VIEWPORT3D_DOCUMENT_STATE_H

#include <QByteArray>
#include <QVector>
#include <QVector3D>

#include <kis_types.h>

#include "ModelLoader.h"

/**
 * The 3D side of a document, stored in the .kra as two image annotations
 * (Krita saves and loads annotations of unknown types as-is):
 *  - the imported meshes, already triangulated, so reopening needs neither
 *    the original file nor its textures and side files;
 *  - the view: camera, hidden and selected meshes and the docker's options.
 */
namespace Viewport3DDocumentState
{
struct View {
    bool valid {false};
    QVector3D target;
    float yaw {35.0f};
    float pitch {20.0f};
    float distance {3.0f};
    QVector<bool> meshVisible;
    int selectedMesh {-1};
    int viewMode {0};
    int paintMode {1};
    bool lockBrushSize {true};
    bool uvOverlay {true};
    QString activeTextureSet;
    int activeMap {0};
    QString activeMapName;
    QVector<QString> meshSets;
    float bumpStrength {0.5f};
    int display {0};
    bool orthographic {false};
    bool symmetryX {false};
    bool environmentLight {true};
    bool grid {true};
};

QByteArray serializeModel(const Viewport3DModel &model);
bool deserializeModel(const QByteArray &data, Viewport3DModel *model);

QByteArray serializeView(const View &view);
View deserializeView(const QByteArray &data);

/// Reads what the image carries. False when it has no model.
bool load(KisImageSP image, Viewport3DModel *model, View *view);
/// Stores the model (pass an empty array to keep the stored one) and the view.
void store(KisImageSP image, const QByteArray &modelData, const View &view);
bool hasModel(KisImageSP image);
}

#endif
