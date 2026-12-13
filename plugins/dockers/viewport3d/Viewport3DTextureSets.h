/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_TEXTURE_SETS_H
#define VIEWPORT3D_TEXTURE_SETS_H

#include <QString>
#include <QStringList>
#include <QHash>

#include <kis_types.h>

class KisViewManager;

/**
 * Texture sets live in the document as layer groups:
 *
 *   <material or mesh name>      one group per texture set, at the top level
 *       Color                    one group per texture map
 *       Roughness
 *       Metallic
 *       Height
 *       Emission
 *
 * Meshes that share a material share a set. Each map group is a normal
 * group: any layers, masks and blending modes work inside it. The viewport
 * shows each map group's merged result on that set's meshes.
 */
namespace Viewport3DTextureSets
{
// same order as Viewport3DWidget::TextureMap
enum Map { Color = 0, Roughness, Metallic, Height, Emission, MapCount };

/// Name of a map group in the layer stack (not translated, it is how groups are found).
QString mapGroupName(int map);
/// Name shown to the user.
QString mapDisplayName(int map);

KisNodeSP findSetGroup(KisImageSP image, const QString &key);
KisNodeSP findMapGroup(KisNodeSP setGroup, int map);
bool hasAnySetGroup(KisImageSP image, const QStringList &keys);

/// Which set and map a node belongs to, by walking up its parents.
bool locate(KisNodeSP node, const QStringList &keys, QString *key, int *map);

/// The layer to paint on in a map group: its topmost editable paint layer, if any.
KisNodeSP defaultPaintLayer(KisNodeSP mapGroup);

/// Map index from a map group name, -1 if unknown.
int mapFromName(const QString &name);

/// Creates the groups that are missing, as one undo step.
/// A new set listed in @p sources starts as a copy of that existing set's maps.
/// The first time, the layers already in the document move into the Color
/// group of @p receiver (the first key if empty), and other new sets start
/// with copies of them. Returns false when nothing had to be created.
bool createGroups(KisViewManager *view, KisImageSP image, const QStringList &keys,
                  const QHash<QString, QString> &sources = QHash<QString, QString>(),
                  const QString &receiver = QString());

/// File name friendly version of a set key.
QString fileNamePart(const QString &key);
}

#endif
