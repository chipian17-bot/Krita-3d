/*
 *  SPDX-FileCopyrightText: 2026 Krita 3D painting fork contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Viewport3DPlugin.h"
#include "Viewport3DDock.h"

#include <kpluginfactory.h>

#include <KoDockFactoryBase.h>
#include <KoDockRegistry.h>

K_PLUGIN_FACTORY_WITH_JSON(Viewport3DPluginFactory, "krita_viewport3d.json", registerPlugin<Viewport3DPlugin>();)

class Viewport3DDockFactory : public KoDockFactoryBase
{
public:
    QString id() const override
    {
        return QStringLiteral("Viewport3DDocker");
    }

    virtual Qt::DockWidgetArea defaultDockWidgetArea() const
    {
        return Qt::RightDockWidgetArea;
    }

    QDockWidget *createDockWidget() override
    {
        Viewport3DDock *dock = new Viewport3DDock();
        dock->setObjectName(id());
        return dock;
    }

    DockPosition defaultDockPosition() const override
    {
        return DockRight;
    }
};

Viewport3DPlugin::Viewport3DPlugin(QObject *parent, const QVariantList &)
    : QObject(parent)
{
    KoDockRegistry::instance()->add(new Viewport3DDockFactory());
}

Viewport3DPlugin::~Viewport3DPlugin()
{
}

#include "Viewport3DPlugin.moc"
