/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Viewport3DTextureSets.h"

#include <QColor>
#include <QRegularExpression>

#include <KoColor.h>
#include <klocalizedstring.h>
#include <kundo2magicstring.h>

#include <KisViewManager.h>
#include <kis_group_layer.h>
#include <kis_image.h>
#include <kis_layer.h>
#include <kis_node.h>
#include <kis_node_commands_adapter.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>

namespace Viewport3DTextureSets
{

QString mapGroupName(int map)
{
    switch (map) {
    case Roughness: return QStringLiteral("Roughness");
    case Emission: return QStringLiteral("Emission");
    default: return QStringLiteral("Color");
    }
}

QString mapDisplayName(int map)
{
    switch (map) {
    case Roughness: return i18nc("texture map", "Roughness");
    case Emission: return i18nc("texture map", "Emission");
    default: return i18nc("texture map", "Color");
    }
}

namespace
{
bool isGroup(KisNodeSP node)
{
    return node && qobject_cast<KisGroupLayer*>(node.data());
}

KisNodeSP findChildGroup(KisNodeSP parent, const QString &name)
{
    if (!parent) return KisNodeSP();
    for (KisNodeSP child = parent->firstChild(); child; child = child->nextSibling()) {
        if (isGroup(child) && child->name() == name) return child;
    }
    return KisNodeSP();
}
} // namespace

KisNodeSP findSetGroup(KisImageSP image, const QString &key)
{
    return image ? findChildGroup(image->rootLayer(), key) : KisNodeSP();
}

KisNodeSP findMapGroup(KisNodeSP setGroup, int map)
{
    return findChildGroup(setGroup, mapGroupName(map));
}

bool hasAnySetGroup(KisImageSP image, const QStringList &keys)
{
    for (const QString &key : keys) {
        if (findSetGroup(image, key)) return true;
    }
    return false;
}

bool locate(KisNodeSP node, const QStringList &keys, QString *key, int *map)
{
    // walk up to the child of the root
    KisNodeSP mapGroup;
    while (node && node->parent() && node->parent()->parent()) {
        mapGroup = node;
        node = node->parent();
    }
    if (!node || !node->parent() || !isGroup(node) || !keys.contains(node->name())) return false;
    *key = node->name();
    *map = Color;
    if (mapGroup) {
        // mapGroup is now the child of the set group the node is in
        for (int m = 0; m < MapCount; ++m) {
            if (isGroup(mapGroup) && mapGroup->name() == mapGroupName(m)) *map = m;
        }
    }
    return true;
}

KisNodeSP defaultPaintLayer(KisNodeSP mapGroup)
{
    if (!mapGroup) return KisNodeSP();
    // top of the stack first, descending into groups
    for (KisNodeSP child = mapGroup->lastChild(); child; child = child->prevSibling()) {
        if (qobject_cast<KisPaintLayer*>(child.data()) && child->isEditable()) return child;
        if (isGroup(child)) {
            KisNodeSP inner = defaultPaintLayer(child);
            if (inner) return inner;
        }
    }
    return KisNodeSP();
}

bool createGroups(KisViewManager *view, KisImageSP image, const QStringList &keys)
{
    if (!view || !image || keys.isEmpty()) return false;

    bool missing = false;
    for (const QString &key : keys) {
        KisNodeSP set = findSetGroup(image, key);
        if (!set) { missing = true; break; }
        for (int m = 0; m < MapCount; ++m) {
            if (!findMapGroup(set, m)) { missing = true; break; }
        }
    }
    if (!missing) return false;

    const bool firstTime = !hasAnySetGroup(image, keys);
    KisNodeSP root = image->rootLayer();

    // layers painted so far, bottom to top
    QList<KisNodeSP> existing;
    if (firstTime) {
        for (KisNodeSP child = root->firstChild(); child; child = child->nextSibling()) {
            if (qobject_cast<KisLayer*>(child.data())) existing.append(child);
        }
    }

    const KoColorSpace *cs = image->colorSpace();
    KisNodeCommandsAdapter adapter(view);
    adapter.beginMacro(kundo2_i18n("Create Texture Groups"));

    // the first set ends up on top
    for (int k = keys.size() - 1; k >= 0; --k) {
        const QString &key = keys[k];
        KisNodeSP set = findSetGroup(image, key);
        if (!set) {
            set = new KisGroupLayer(image, key, OPACITY_OPAQUE_U8);
            adapter.addNode(set, root, root->lastChild());
        }
        // Color on top, then Roughness, then Emission
        for (int m = MapCount - 1; m >= 0; --m) {
            if (findMapGroup(set, m)) continue;
            KisNodeSP group = new KisGroupLayer(image, mapGroupName(m), OPACITY_OPAQUE_U8);
            adapter.addNode(group, set, set->lastChild());

            if (m == Color && firstTime && k == 0 && !existing.isEmpty()) {
                KisNodeSP below;
                for (KisNodeSP node : existing) {
                    adapter.moveNode(node, group, below);
                    below = node;
                }
                continue;
            }

            KisPaintLayerSP layer;
            if (m == Color) {
                layer = new KisPaintLayer(image, i18n("Base color"), OPACITY_OPAQUE_U8, cs);
                layer->paintDevice()->fill(image->bounds(), KoColor(QColor(255, 255, 255), cs));
            } else if (m == Roughness) {
                // middle roughness, a satin look
                layer = new KisPaintLayer(image, i18n("Base roughness"), OPACITY_OPAQUE_U8, cs);
                layer->paintDevice()->fill(image->bounds(), KoColor(QColor(128, 128, 128), cs));
            } else {
                // transparent: nothing glows until painted
                layer = new KisPaintLayer(image, i18n("Emission"), OPACITY_OPAQUE_U8, cs);
            }
            adapter.addNode(layer, group, KisNodeSP());
        }
    }
    adapter.endMacro();
    return true;
}

QString fileNamePart(const QString &key)
{
    QString s = key;
    s.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_\\-]+")), QStringLiteral("_"));
    return s.isEmpty() ? QStringLiteral("set") : s;
}

} // namespace Viewport3DTextureSets
