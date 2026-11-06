# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)
project(oled-care VERSION 0.1.0 LANGUAGES CXX)

set(QT_MIN_VERSION "6.8.0")
set(KF6_MIN_VERSION "6.10.0")

find_package(ECM ${KF6_MIN_VERSION} REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(FeatureSummary)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Core DBus Gui Widgets)
find_package(KF6 ${KF6_MIN_VERSION} REQUIRED COMPONENTS Config CoreAddons GlobalAccel I18n KCMUtils WidgetsAddons)
find_package(KWin REQUIRED)
find_package(KWinDBusInterface REQUIRED)

# KWin 6.8 headers require C++23.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_definitions(-DTRANSLATION_DOMAIN=\"kwin_effect_oledcare\")
remove_definitions(-DQT_NO_KEYWORDS)
list(APPEND CMAKE_AUTOMOC_MACRO_NAMES "KWIN_EFFECT_FACTORY" "KWIN_EFFECT_FACTORY_ENABLED" "KWIN_EFFECT_FACTORY_SUPPORTED" "KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED")

add_subdirectory(src)

install(PROGRAMS tools/oled-care-disable DESTINATION ${KDE_INSTALL_BINDIR})
install(FILES config/oledcare.kwinrc DESTINATION ${KDE_INSTALL_DATADIR}/oled-care)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
