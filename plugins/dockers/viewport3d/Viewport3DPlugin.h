/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VIEWPORT3D_PLUGIN_H
#define VIEWPORT3D_PLUGIN_H

#include <QObject>
#include <QVariant>

class Viewport3DPlugin : public QObject
{
    Q_OBJECT
public:
    Viewport3DPlugin(QObject *parent, const QVariantList &);
    ~Viewport3DPlugin() override;
};

#endif
