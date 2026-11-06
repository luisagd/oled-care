// SPDX-FileCopyrightText: 2026 Luis Aguero
// SPDX-License-Identifier: MIT

#pragma once

#include <effect/effect.h>
#include <scene/item.h>

#include <QElapsedTimer>
#include <QPoint>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <memory>
#include <unordered_map>

class QAction;

namespace KWin
{
class EffectWindow;
class IdleDetector;
class LogicalOutput;
}

namespace OledCare
{

/*
 * KWin effect that reduces OLED burn-in:
 *  - pixel shift: the whole output is translated by a few device pixels,
 *    one pixel per step, by painting the scene through a shifted viewport;
 *  - panel dimming: Plasma dock windows on the OLED are dimmed while the
 *    pointer stays away from them;
 *  - black screensaver: after an idle timeout the OLED output is painted
 *    black until any input arrives.
 */
class OledCareEffect : public KWin::Effect
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.oledcare")

public:
    OledCareEffect();
    ~OledCareEffect() override;

    static bool supported();

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(KWin::ScreenPrePaintData &data) override;
    bool paintScreen(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, int mask,
                     const KWin::Region &deviceRegion, KWin::LogicalOutput *screen) override;
    void postPaintScreen() override;
    void prePaintWindow(KWin::RenderView *view, KWin::EffectWindow *w, KWin::WindowPrePaintData &data) override;
    bool paintWindow(const KWin::RenderTarget &renderTarget, const KWin::RenderViewport &viewport, KWin::EffectWindow *w,
                     int mask, const KWin::Region &deviceRegion, KWin::WindowPaintData &data) override;
    bool isActive() const override;
    bool blocksDirectScanout() const override;
    int requestedEffectChainPosition() const override;

public Q_SLOTS:
    // D-Bus API on org.kde.KWin /OledCare
    Q_SCRIPTABLE void toggle();
    Q_SCRIPTABLE void setEnabled(bool enabled);
    Q_SCRIPTABLE bool enabled() const;
    Q_SCRIPTABLE QString status() const;
    // Testing helpers.
    Q_SCRIPTABLE void stepShift();
    Q_SCRIPTABLE void startScreensaver();

private Q_SLOTS:
    // Connected by name to PowerDevil's InhibitionsChanged signal.
    void queryScreenInhibition();
    // UPower org.freedesktop.DBus.Properties.PropertiesChanged on the system bus.
    void onUPowerPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    void updateOutput();
    void updateState();
    QPoint currentOffset() const;
    bool shiftPaused() const;
    bool running() const; // enabled and not paused by battery
    bool shiftAllowed() const; // running and shift not paused by battery
    void setOnBattery(bool onBattery);
    void queryOnBattery();
    bool hasFullscreenOnOutput() const;
    bool hasWaylandIdleInhibitor() const;
    void syncScanoutGuards();
    void onWindowGeometryChanged();

    void onShiftTimer();

    bool isPanel(const KWin::EffectWindow *w) const;
    bool isPlasmaPopup(const KWin::EffectWindow *w) const;
    void onMouseChanged(const QPointF &pos);
    void setDimTarget(bool dimmed);
    qreal dimFactor() const;
    void repaintPanels();
    void trackWindow(KWin::EffectWindow *w);
    void untrackWindow(KWin::EffectWindow *w);

    void onIdle();
    void onResumed();
    void setBlackout(bool on);
    void recreateIdleDetector();

    // configuration
    bool m_active = true;
    QString m_outputName;
    bool m_shiftEnabled = true;
    int m_shiftIntervalMin = 3;
    int m_radius = 4;
    bool m_dimEnabled = true;
    int m_dimDelaySec = 30;
    qreal m_dimLevel = 0.6;
    bool m_dimOpacity = false;
    bool m_screensaverEnabled = true;
    int m_screensaverDelaySec = 120;
    bool m_pauseOnFullscreen = true;
    bool m_pauseShiftOnInhibit = true;
    bool m_screensaverRespectsInhibit = true;
    int m_batteryMode = 0; // OledCareConfig::EnumOnBattery
    bool m_onBattery = false;

    // output
    QPointer<KWin::LogicalOutput> m_output;

    // pixel shift
    QTimer m_shiftTimer;
    int m_step = -1; // index into the ping-pong path; -1 = start at the centre
    QPoint m_appliedOffset; // offset painted in the last frame for m_output
    bool m_shiftThisFrame = false;
    bool m_pausedFullscreen = false;
    bool m_pausedInhibit = false;
    // Windows on the protected output kept off hardware planes while shifted.
    std::unordered_map<KWin::EffectWindow *, KWin::ItemEffect> m_scanoutGuards;

    // dimming
    QSet<KWin::EffectWindow *> m_panels;
    QSet<KWin::EffectWindow *> m_popups;
    QTimer m_dimTimer;
    bool m_pointerOnPanel = false;
    bool m_dimTarget = false;
    qreal m_dimProgress = 0.0; // 0 = normal, 1 = fully dimmed
    QElapsedTimer m_dimClock;

    // screensaver
    std::unique_ptr<KWin::IdleDetector> m_idleDetector;
    QPointer<KWin::IdleDetector> m_resumeCatcher;
    bool m_blackout = false;
    bool m_screenInhibited = false;
    bool m_cursorHidden = false;

    QList<QAction *> m_actions;
};

} // namespace OledCare
