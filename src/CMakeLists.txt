# SPDX-License-Identifier: MIT

# --- Effect ----------------------------------------------------------------
kcoreaddons_add_plugin(oledcare INSTALL_NAMESPACE "kwin/effects/plugins")
target_sources(oledcare PRIVATE
    main.cpp
    oledcare.cpp
)
kconfig_add_kcfg_files(oledcare oledcareconfig.kcfgc)
target_link_libraries(oledcare PRIVATE
    KWin::kwin
    Qt6::DBus
    KF6::ConfigGui
    KF6::GlobalAccel
    KF6::I18n
)

# --- Settings page (System Settings > Desktop Effects > OLED Care) ---------
set(kwin_oledcare_config_SRCS kcm/oledcare_config.cpp)
ki18n_wrap_ui(kwin_oledcare_config_SRCS kcm/oledcare_config.ui)
kconfig_add_kcfg_files(kwin_oledcare_config_SRCS oledcareconfig.kcfgc)
qt_add_dbus_interface(kwin_oledcare_config_SRCS ${KWIN_EFFECTS_INTERFACE} kwineffects_interface)

kcoreaddons_add_plugin(kwin_oledcare_config INSTALL_NAMESPACE "kwin/effects/configs" SOURCES ${kwin_oledcare_config_SRCS})
target_include_directories(kwin_oledcare_config PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(kwin_oledcare_config PRIVATE
    Qt6::DBus
    Qt6::Widgets
    KF6::ConfigGui
    KF6::CoreAddons
    KF6::I18n
    KF6::KCMUtils
)
