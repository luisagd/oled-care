// SPDX-FileCopyrightText: 2026 Luis Aguero
// SPDX-License-Identifier: MIT

#pragma once

#include <KCModule>

#include "ui_oledcare_config.h"

namespace OledCare
{

class OledCareEffectConfig : public KCModule
{
    Q_OBJECT

public:
    explicit OledCareEffectConfig(QObject *parent, const KPluginMetaData &data);

    void save() override;

private:
    Ui::OledCareEffectConfigForm m_ui;
};

} // namespace OledCare
