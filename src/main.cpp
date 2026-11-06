// SPDX-FileCopyrightText: 2026 Luis Aguero
// SPDX-License-Identifier: MIT

#include "oledcare.h"

namespace OledCare
{

// The plugin IID embeds the KWin version this was built against, so KWin
// refuses to load a stale build after an upgrade instead of crashing.
KWIN_EFFECT_FACTORY_SUPPORTED(OledCareEffect, "metadata.json", return OledCareEffect::supported();)

} // namespace OledCare

#include "main.moc"
