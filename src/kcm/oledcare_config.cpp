// SPDX-FileCopyrightText: 2026 Luis Aguero
// SPDX-License-Identifier: MIT

#include "oledcare_config.h"
#include "oledcareconfig.h"

#include <kwineffects_interface.h>

#include <KPluginFactory>
#include <KSharedConfig>

K_PLUGIN_CLASS(OledCare::OledCareEffectConfig)

namespace OledCare
{

OledCareEffectConfig::OledCareEffectConfig(QObject *parent, const KPluginMetaData &data)
    : KCModule(parent, data)
{
    m_ui.setupUi(widget());
    OledCareConfig::instance(KSharedConfig::openConfig(QStringLiteral("kwinrc")));
    addConfig(OledCareConfig::self(), widget());
}

void OledCareEffectConfig::save()
{
    KCModule::save();
    OrgKdeKwinEffectsInterface interface(QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
                                         QDBusConnection::sessionBus());
    interface.reconfigureEffect(QStringLiteral("oledcare"));
}

} // namespace OledCare

#include "oledcare_config.moc"
