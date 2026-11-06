// SPDX-FileCopyrightText: 2026 Luis Aguero
// SPDX-License-Identifier: MIT
//
// Written against the public KWin 6.8 effect API (effect/effect.h,
// effect/effecthandler.h, core/renderviewport.h). No KWin source is copied.

#include "oledcare.h"
#include "oledcareconfig.h"

#include <core/output.h>
#include <core/region.h>
#include <core/renderviewport.h>
#include <effect/effecthandler.h>
#include <effect/effectwindow.h>
#include <scene/windowitem.h>
#include <idledetector.h>
#include <input.h>

#include <KGlobalAccel>
#include <KLocalizedString>
#include <KSharedConfig>

#include <QStandardPaths>

#include <QAction>
#include <QDBusConnection>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QLoggingCategory>

Q_LOGGING_CATEGORY(OLEDCARE, "kwin_effect_oledcare", QtWarningMsg)

using namespace KWin;
using namespace std::chrono_literals;

namespace OledCare
{

static const QString s_dbusPath = QStringLiteral("/OledCare");
static const QString s_pdService = QStringLiteral("org.kde.Solid.PowerManagement");
static const QString s_pdPath = QStringLiteral("/org/kde/Solid/PowerManagement/PolicyAgent");
static const QString s_pdInterface = QStringLiteral("org.kde.Solid.PowerManagement.PolicyAgent");
// PowerDevil PolicyAgent::ChangeScreenSettings: what ScreenSaver.Inhibit and
// the battery applet's "block screen locking" map to.
static constexpr uint s_pdChangeScreenSettings = 4;
static constexpr int s_dimFadeMs = 1000;
static const QString s_upService = QStringLiteral("org.freedesktop.UPower");
static const QString s_upPath = QStringLiteral("/org/freedesktop/UPower");

// Ping-pong walk over a snake path through the (2R+1)^2 grid of offsets, so
// every step moves by exactly one pixel and the walk never jumps.
static int pathLength(int radius)
{
    const int w = 2 * radius + 1;
    return w * w;
}

static int cycleLength(int radius)
{
    return 2 * pathLength(radius) - 2;
}

static QPoint offsetForStep(int step, int radius)
{
    const int n = pathLength(radius);
    const int w = 2 * radius + 1;
    const int idx = step < n ? step : 2 * n - 2 - step;
    const int row = idx / w;
    int col = idx % w;
    if (row % 2 == 1) {
        col = w - 1 - col;
    }
    return QPoint(col - radius, row - radius);
}

// Walk position survives KWin restarts, so frequent logins do not keep
// wearing the positions near the centre. Kept out of kwinrc on purpose: a
// kwinrc write makes KWin reconfigure the effect.
static KConfigGroup stateGroup()
{
    auto cfg = KSharedConfig::openConfig(QStringLiteral("oled-care-state"), KConfig::SimpleConfig,
                                         QStandardPaths::GenericStateLocation);
    return cfg->group(QStringLiteral("Shift"));
}

static int centerStep(int radius)
{
    return pathLength(radius) / 2;
}

OledCareEffect::OledCareEffect()
{
    OledCareConfig::instance(effects->config());

    m_shiftTimer.setTimerType(Qt::VeryCoarseTimer);
    connect(&m_shiftTimer, &QTimer::timeout, this, &OledCareEffect::onShiftTimer);

    m_dimTimer.setSingleShot(true);
    m_dimTimer.setTimerType(Qt::CoarseTimer);
    connect(&m_dimTimer, &QTimer::timeout, this, [this]() {
        setDimTarget(true);
    });

    connect(effects, &EffectsHandler::screenAdded, this, &OledCareEffect::updateOutput);
    connect(effects, &EffectsHandler::screenRemoved, this, &OledCareEffect::updateOutput);
    connect(effects, &EffectsHandler::windowAdded, this, &OledCareEffect::trackWindow);
    connect(effects, &EffectsHandler::windowClosed, this, &OledCareEffect::untrackWindow);
    connect(effects, &EffectsHandler::windowDeleted, this, &OledCareEffect::untrackWindow);
    connect(effects, &EffectsHandler::windowActivated, this, &OledCareEffect::updateState);
    connect(effects, &EffectsHandler::desktopChanged, this, &OledCareEffect::updateState);
    connect(effects, &EffectsHandler::mouseChanged, this, [this](const QPointF &pos) {
        onMouseChanged(pos);
    });

    const auto windows = effects->stackingOrder();
    for (EffectWindow *w : windows) {
        trackWindow(w);
    }

    // Global shortcut, registered under the "kwin" component like built-in effects.
    auto *toggleAction = new QAction(this);
    toggleAction->setObjectName(QStringLiteral("OledCareToggle"));
    toggleAction->setText(i18n("Toggle OLED Care"));
    KGlobalAccel::self()->setDefaultShortcut(toggleAction, {QKeySequence(Qt::META | Qt::CTRL | Qt::Key_O)});
    KGlobalAccel::self()->setShortcut(toggleAction, {QKeySequence(Qt::META | Qt::CTRL | Qt::Key_O)});
    connect(toggleAction, &QAction::triggered, this, &OledCareEffect::toggle);
    m_actions << toggleAction;

    // Screen-related inhibitions from PowerDevil (org.freedesktop.ScreenSaver and
    // friends). Async only: a blocking call from the compositor could deadlock.
    QDBusConnection::sessionBus().connect(s_pdService, s_pdPath, s_pdInterface, QStringLiteral("InhibitionsChanged"),
                                          this, SLOT(queryScreenInhibition()));
    // AC / battery from UPower on the system bus; signal driven, no polling.
    QDBusConnection::systemBus().connect(s_upService, s_upPath, QStringLiteral("org.freedesktop.DBus.Properties"),
                                         QStringLiteral("PropertiesChanged"), this,
                                         SLOT(onUPowerPropertiesChanged(QString, QVariantMap, QStringList)));

    QDBusConnection::sessionBus().registerObject(s_dbusPath, this, QDBusConnection::ExportScriptableSlots);

    reconfigure(ReconfigureAll);
    queryScreenInhibition();
    queryOnBattery();
}

OledCareEffect::~OledCareEffect()
{
    m_scanoutGuards.clear();
    QDBusConnection::sessionBus().unregisterObject(s_dbusPath);
    if (m_cursorHidden) {
        effects->showCursor();
        m_cursorHidden = false;
    }
    m_idleDetector.reset();
}

bool OledCareEffect::supported()
{
    // Everything is drawn through KWin's own renderer; no backend specific code.
    return effects->compositingType() != NoCompositing;
}

void OledCareEffect::reconfigure(ReconfigureFlags)
{
    OledCareConfig::self()->read();
    m_active = OledCareConfig::active();
    m_batteryMode = OledCareConfig::onBattery();
    m_outputName = OledCareConfig::outputName().trimmed();
    m_shiftEnabled = OledCareConfig::shiftEnabled();
    m_shiftIntervalMin = int(OledCareConfig::shiftInterval());
    m_radius = std::clamp(int(OledCareConfig::shiftRadius()), 1, 16);
    m_dimEnabled = OledCareConfig::dimEnabled();
    m_dimDelaySec = int(OledCareConfig::dimDelay());
    m_dimLevel = std::clamp(OledCareConfig::dimLevel() / 100.0, 0.1, 1.0);
    m_dimOpacity = OledCareConfig::dimMode() == OledCareConfig::EnumDimMode::Opacity;
    m_screensaverEnabled = OledCareConfig::screensaverEnabled();
    m_screensaverDelaySec = int(OledCareConfig::screensaverDelay());
    m_pauseOnFullscreen = OledCareConfig::pauseOnFullscreen();
    m_pauseShiftOnInhibit = OledCareConfig::pauseShiftOnInhibit();
    m_screensaverRespectsInhibit = OledCareConfig::screensaverRespectsInhibit();

    if (m_step < 0) {
        const KConfigGroup state = stateGroup();
        if (state.readEntry("Radius", -1) == m_radius) {
            m_step = state.readEntry("Step", -1);
        }
    }
    if (m_step < 0 || m_step >= cycleLength(m_radius)) {
        m_step = centerStep(m_radius);
    }
    m_shiftTimer.start(std::chrono::minutes(m_shiftIntervalMin));
    m_dimTimer.setInterval(std::chrono::seconds(m_dimDelaySec));

    recreateIdleDetector();
    updateOutput();
}

void OledCareEffect::recreateIdleDetector()
{
    m_idleDetector.reset();
    if (m_blackout) {
        setBlackout(false);
    }
    if (!m_active || !m_screensaverEnabled) {
        return;
    }
    // FollowsInhibitors: Wayland idle-inhibit (mpv, browsers playing video)
    // keeps this detector from firing at all.
    m_idleDetector = std::make_unique<IdleDetector>(std::chrono::seconds(m_screensaverDelaySec),
                                                    IdleDetector::OperatingMode::FollowsInhibitors);
    connect(m_idleDetector.get(), &IdleDetector::idle, this, &OledCareEffect::onIdle);
    connect(m_idleDetector.get(), &IdleDetector::resumed, this, &OledCareEffect::onResumed);
}

void OledCareEffect::updateOutput()
{
    LogicalOutput *found = nullptr;
    const auto screens = effects->screens();
    if (!m_outputName.isEmpty()) {
        for (LogicalOutput *o : screens) {
            if (o->name() == m_outputName) {
                found = o;
                break;
            }
        }
    } else {
        for (LogicalOutput *o : screens) {
            if (o->isInternal()) {
                found = o;
                break;
            }
        }
        if (!found) {
            for (LogicalOutput *o : screens) {
                if (o->name().startsWith(QLatin1String("eDP"))) {
                    found = o;
                    break;
                }
            }
        }
    }

    if (found != m_output) {
        qCDebug(OLEDCARE) << "protected output:" << (found ? found->name() : QStringLiteral("none"));
        if (m_blackout) {
            setBlackout(false);
        }
        m_output = found;
        m_appliedOffset = QPoint();
    }
    updateState();
    effects->addRepaintFull();
}

bool OledCareEffect::hasFullscreenOnOutput() const
{
    if (!m_output) {
        return false;
    }
    const auto windows = effects->stackingOrder();
    for (const EffectWindow *w : windows) {
        if (w->isFullScreen() && !w->isMinimized() && !w->isDeleted() && w->isOnCurrentDesktop()
            && w->screen() == m_output) {
            return true;
        }
    }
    return false;
}

bool OledCareEffect::hasWaylandIdleInhibitor() const
{
    // KWin only lists inhibitors whose window is visible on the current desktop.
    return input() && !input()->idleInhibitors().isEmpty();
}

bool OledCareEffect::shiftPaused() const
{
    return m_pausedFullscreen || m_pausedInhibit;
}

QPoint OledCareEffect::currentOffset() const
{
    if (!shiftAllowed() || !m_shiftEnabled || !m_output || shiftPaused()) {
        return QPoint();
    }
    return offsetForStep(m_step, m_radius);
}

void OledCareEffect::updateState()
{
    const QPoint before = currentOffset();
    m_pausedFullscreen = m_pauseOnFullscreen && hasFullscreenOnOutput();
    if (!m_pauseShiftOnInhibit) {
        m_pausedInhibit = false;
    }
    syncScanoutGuards();
    if (currentOffset() != before && m_output) {
        effects->addRepaint(m_output->geometry());
    }
    // Panel dimming state may depend on m_active.
    onMouseChanged(effects->cursorPos());
}

void OledCareEffect::onShiftTimer()
{
    // Inhibitors have no change signal, so re-evaluate at each tick (cheap list
    // check). Pausing is also detected per frame in prePaintScreen.
    const QPoint before = currentOffset();
    m_pausedInhibit = m_pauseShiftOnInhibit && hasWaylandIdleInhibitor();
    m_pausedFullscreen = m_pauseOnFullscreen && hasFullscreenOnOutput();
    if (shiftAllowed() && m_shiftEnabled && m_output && !shiftPaused()) {
        m_step = (m_step + 1) % cycleLength(m_radius);
        KConfigGroup state = stateGroup();
        state.writeEntry("Step", m_step);
        state.writeEntry("Radius", m_radius);
        state.sync();
    }
    syncScanoutGuards();
    if (currentOffset() != before && m_output) {
        effects->addRepaint(m_output->geometry());
    }
}

// ---------------------------------------------------------------------------
// Painting

void OledCareEffect::prePaintScreen(ScreenPrePaintData &data)
{
    if (data.screen && data.screen == m_output) {
        if (m_blackout && hasWaylandIdleInhibitor()) {
            // Something started playing video under the black screen.
            setBlackout(false);
        }
        if (m_pauseShiftOnInhibit && !m_pausedInhibit && !currentOffset().isNull() && hasWaylandIdleInhibitor()) {
            m_pausedInhibit = true;
            effects->addRepaint(m_output->geometry());
        }
        const QPoint offset = currentOffset();
        if (offset != m_appliedOffset) {
            // Repaint everything whenever the offset changes so that the
            // vacated edge is cleared and no stale content survives.
            data.paint |= Region(m_output->geometry());
            m_appliedOffset = offset;
            syncScanoutGuards();
        }
        m_shiftThisFrame = !offset.isNull() && !m_blackout;
    } else {
        m_shiftThisFrame = false;
    }

    if (m_dimTarget && m_dimProgress < 1.0) {
        m_dimProgress = std::min(1.0, m_dimClock.elapsed() / double(s_dimFadeMs));
    }

    effects->prePaintScreen(data);
}

bool OledCareEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask,
                                 const Region &deviceRegion, LogicalOutput *screen)
{
    if (!screen || screen != m_output) {
        return effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
    }

    const double scale = viewport.scale();

    if (m_blackout) {
        // Point the viewport at an empty part of the scene: KWin's renderer
        // clears the background to black and finds no windows to draw.
        const RectF away = viewport.renderRect().translated(-1.0e6, -1.0e6);
        const RenderViewport black(away, scale, renderTarget, viewport.renderOffset());
        return effects->paintScreen(renderTarget, black, mask, Region(viewport.deviceRect()), screen);
    }

    if (!m_shiftThisFrame) {
        return effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen);
    }

    // Translate by whole device pixels: moving the logical render rect by
    // offset/scale yields an exact integer shift after KWin scales it, so no
    // resampling happens and nothing gets blurred.
    const QPoint offset = m_appliedOffset;
    const RectF shiftedRect = viewport.renderRect().translated(-offset.x() / scale, -offset.y() / scale);
    const RenderViewport shifted(shiftedRect, scale, renderTarget, viewport.renderOffset());

    // Damage is computed by KWin in unshifted device coordinates. Content that
    // changed at D is now drawn at D + offset, so repaint both.
    Region region;
    if (deviceRegion == Region::infinite()) {
        region = deviceRegion;
    } else {
        region = (deviceRegion | deviceRegion.translated(offset)) & viewport.deviceRect();
    }
    return effects->paintScreen(renderTarget, shifted, mask, region, screen);
}

void OledCareEffect::postPaintScreen()
{
    if (m_dimTarget && m_dimProgress < 1.0) {
        repaintPanels();
    }
    effects->postPaintScreen();
}

void OledCareEffect::prePaintWindow(RenderView *view, EffectWindow *w, WindowPrePaintData &data)
{
    if (m_shiftThisFrame) {
        // KWin's occlusion data is in unshifted coordinates; turning it off
        // for this frame keeps windows below from being culled wrongly.
        data.setTranslucent();
    } else if (m_dimOpacity && m_dimProgress > 0.0 && m_panels.contains(w) && w->screen() == m_output) {
        data.setTranslucent();
    }
    effects->prePaintWindow(view, w, data);
}

bool OledCareEffect::paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w,
                                 int mask, const Region &deviceRegion, WindowPaintData &data)
{
    if (m_dimProgress > 0.0 && m_panels.contains(w) && w->screen() == m_output) {
        const qreal f = dimFactor();
        if (m_dimOpacity) {
            data.multiplyOpacity(f);
        } else {
            data.multiplyBrightness(f);
        }
    }
    return effects->paintWindow(renderTarget, viewport, w, mask, deviceRegion, data);
}

bool OledCareEffect::isActive() const
{
    if (!m_output) {
        return false;
    }
    return m_blackout || !currentOffset().isNull() || !m_appliedOffset.isNull() || m_dimProgress > 0.0 || m_dimTarget;
}

bool OledCareEffect::blocksDirectScanout() const
{
    // Only the black screen blocks scanout globally (a scanned-out fullscreen
    // window would bypass it). While shifting, the windows on the protected
    // output are kept off planes individually (see syncScanoutGuards), so the
    // cursor keeps its hardware plane and other outputs keep direct scanout.
    return m_blackout;
}

void OledCareEffect::syncScanoutGuards()
{
    if (!m_output || currentOffset().isNull()) {
        m_scanoutGuards.clear();
        return;
    }
    const Rect og = m_output->geometry();
    const auto windows = effects->stackingOrder();
    for (EffectWindow *w : windows) {
        const RectF g = w->frameGeometry();
        const bool onOutput = !w->isDeleted() && g.x() < og.x() + og.width() && g.x() + g.width() > og.x()
            && g.y() < og.y() + og.height() && g.y() + g.height() > og.y();
        if (onOutput) {
            // An item with effects is never put on an overlay/underlay plane
            // or scanned out directly, so it is always composited (and shifted).
            m_scanoutGuards.try_emplace(w, w->windowItem());
        } else {
            m_scanoutGuards.erase(w);
        }
    }
}

int OledCareEffect::requestedEffectChainPosition() const
{
    // Outermost, so the shift applies to what every other effect draws.
    return -10;
}

// ---------------------------------------------------------------------------
// Panel dimming

bool OledCareEffect::isPanel(const EffectWindow *w) const
{
    return w->isDock() && w->windowClass().contains(QLatin1String("plasmashell"), Qt::CaseInsensitive);
}

bool OledCareEffect::isPlasmaPopup(const EffectWindow *w) const
{
    if (!w->windowClass().contains(QLatin1String("plasmashell"), Qt::CaseInsensitive)) {
        return false;
    }
    if (w->isDock() || w->isDesktop() || w->isTooltip() || w->isNotification() || w->isCriticalNotification()
        || w->isOnScreenDisplay()) {
        return false;
    }
    return w->isAppletPopup() || w->isPopupMenu() || w->isDropdownMenu() || w->isDialog() || w->isPopupWindow();
}

void OledCareEffect::trackWindow(EffectWindow *w)
{
    if (!w) {
        return;
    }
    if (isPanel(w)) {
        m_panels.insert(w);
    } else if (isPlasmaPopup(w)) {
        m_popups.insert(w);
    }
    connect(w, &EffectWindow::windowFullScreenChanged, this, &OledCareEffect::updateState, Qt::UniqueConnection);
    connect(w, &EffectWindow::minimizedChanged, this, &OledCareEffect::updateState, Qt::UniqueConnection);
    connect(w, &EffectWindow::windowDesktopsChanged, this, &OledCareEffect::updateState, Qt::UniqueConnection);
    // UniqueConnection only works with member functions, not lambdas.
    connect(w, &EffectWindow::windowFrameGeometryChanged, this, &OledCareEffect::onWindowGeometryChanged,
            Qt::UniqueConnection);
    if (w->isFullScreen() || !m_popups.isEmpty()) {
        updateState();
    }
    syncScanoutGuards();
}

void OledCareEffect::onWindowGeometryChanged()
{
    if (!m_scanoutGuards.empty() || !currentOffset().isNull()) {
        syncScanoutGuards();
    }
}

void OledCareEffect::untrackWindow(EffectWindow *w)
{
    // Must drop the guard before the window item goes away.
    m_scanoutGuards.erase(w);
    const bool wasPopup = m_popups.remove(w);
    m_panels.remove(w);
    if (wasPopup || w->isFullScreen()) {
        updateState();
    }
}

void OledCareEffect::onMouseChanged(const QPointF &pos)
{
    bool onPanel = false;
    for (const EffectWindow *panel : std::as_const(m_panels)) {
        const RectF g = panel->frameGeometry();
        // A couple of pixels of slack so that the screen edge counts as "on".
        if (pos.x() >= g.x() - 2 && pos.x() <= g.x() + g.width() + 2 && pos.y() >= g.y() - 2
            && pos.y() <= g.y() + g.height() + 2) {
            onPanel = true;
            break;
        }
    }
    m_pointerOnPanel = onPanel;

    const bool keepBright = !running() || !m_dimEnabled || !m_output || m_pointerOnPanel || !m_popups.isEmpty();
    if (keepBright) {
        m_dimTimer.stop();
        setDimTarget(false);
    } else if (!m_dimTarget && !m_dimTimer.isActive()) {
        m_dimTimer.start();
    }
}

void OledCareEffect::setDimTarget(bool dimmed)
{
    if (m_dimTarget == dimmed) {
        return;
    }
    m_dimTarget = dimmed;
    if (dimmed) {
        m_dimClock.start();
    } else {
        // Restore instantly.
        m_dimProgress = 0.0;
    }
    repaintPanels();
}

qreal OledCareEffect::dimFactor() const
{
    return 1.0 - (1.0 - m_dimLevel) * m_dimProgress;
}

void OledCareEffect::repaintPanels()
{
    for (EffectWindow *panel : std::as_const(m_panels)) {
        panel->addRepaintFull();
    }
}

// ---------------------------------------------------------------------------
// Screensaver

void OledCareEffect::onIdle()
{
    if (!running() || !m_screensaverEnabled || !m_output) {
        return;
    }
    if (m_screensaverRespectsInhibit && m_screenInhibited) {
        return;
    }
    setBlackout(true);
}

void OledCareEffect::onResumed()
{
    setBlackout(false);
}

void OledCareEffect::setBlackout(bool on)
{
    if (m_blackout == on) {
        return;
    }
    m_blackout = on;
    if (on && !m_cursorHidden) {
        effects->hideCursor();
        m_cursorHidden = true;
    } else if (!on && m_cursorHidden) {
        effects->showCursor();
        m_cursorHidden = false;
    }

    // Independent safety net: a zero-timeout detector that ignores inhibitors
    // goes idle immediately and reports "resumed" on the very next input event,
    // whatever started the blackout.
    if (m_resumeCatcher) {
        m_resumeCatcher->disconnect(this);
        m_resumeCatcher->deleteLater();
        m_resumeCatcher = nullptr;
    }
    if (on) {
        m_resumeCatcher = new IdleDetector(0ms, IdleDetector::OperatingMode::IgnoresInhibitors, this);
        connect(m_resumeCatcher, &IdleDetector::resumed, this, [this]() {
            setBlackout(false);
        });
    }
    if (m_output) {
        effects->addRepaint(m_output->geometry());
    } else {
        effects->addRepaintFull();
    }
}

bool OledCareEffect::running() const
{
    return m_active && !(m_onBattery && m_batteryMode == OledCareConfig::EnumOnBattery::PauseAll);
}

bool OledCareEffect::shiftAllowed() const
{
    return running() && !(m_onBattery && m_batteryMode == OledCareConfig::EnumOnBattery::PauseShift);
}

void OledCareEffect::setOnBattery(bool onBattery)
{
    if (m_onBattery == onBattery) {
        return;
    }
    qCDebug(OLEDCARE) << "on battery:" << onBattery;
    m_onBattery = onBattery;
    if (!running() && m_blackout) {
        setBlackout(false);
    }
    // Re-evaluates offset, scanout guards and dimming; repaints if needed.
    updateState();
    effects->addRepaintFull();
}

void OledCareEffect::queryOnBattery()
{
    QDBusMessage msg = QDBusMessage::createMethodCall(s_upService, s_upPath, QStringLiteral("org.freedesktop.DBus.Properties"),
                                                      QStringLiteral("Get"));
    msg << s_upService << QStringLiteral("OnBattery");
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        QDBusPendingReply<QDBusVariant> reply = *w;
        w->deleteLater();
        // No UPower (desktop, container): behave as if on AC.
        setOnBattery(reply.isValid() && reply.value().variant().toBool());
    });
}

void OledCareEffect::onUPowerPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated)
{
    if (interface != s_upService) {
        return;
    }
    if (auto it = changed.constFind(QStringLiteral("OnBattery")); it != changed.constEnd()) {
        setOnBattery(it->toBool());
    } else if (invalidated.contains(QLatin1String("OnBattery"))) {
        queryOnBattery();
    }
}

void OledCareEffect::queryScreenInhibition()
{
    QDBusMessage msg = QDBusMessage::createMethodCall(s_pdService, s_pdPath, s_pdInterface, QStringLiteral("HasInhibition"));
    msg << s_pdChangeScreenSettings;
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(msg, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        QDBusPendingReply<bool> reply = *w;
        w->deleteLater();
        // PowerDevil missing or erroring: treat as not inhibited.
        m_screenInhibited = reply.isValid() && reply.value();
        if (m_screenInhibited && m_screensaverRespectsInhibit && m_blackout) {
            setBlackout(false);
        }
    });
}

// ---------------------------------------------------------------------------
// D-Bus / shortcut

void OledCareEffect::toggle()
{
    setEnabled(!m_active);
}

void OledCareEffect::setEnabled(bool enabled)
{
    if (enabled == m_active) {
        return;
    }
    OledCareConfig::setActive(enabled);
    OledCareConfig::self()->save();
    m_active = enabled;
    recreateIdleDetector();
    updateState();
    effects->addRepaintFull();
    // Feedback through Plasma's OSD; fire-and-forget so KWin never waits on plasmashell.
    QDBusMessage osd = QDBusMessage::createMethodCall(QStringLiteral("org.kde.plasmashell"), QStringLiteral("/org/kde/osdService"),
                                                      QStringLiteral("org.kde.osdService"), QStringLiteral("showText"));
    osd << QStringLiteral("video-display") << (enabled ? i18n("OLED care on") : i18n("OLED care off"));
    QDBusConnection::sessionBus().call(osd, QDBus::NoBlock);
}

bool OledCareEffect::enabled() const
{
    return m_active;
}

QString OledCareEffect::status() const
{
    const QPoint o = currentOffset();
    return QStringLiteral(
               "enabled=%1 output=%2 offset=%3,%4 step=%5/%6 pausedFullscreen=%7 pausedInhibit=%8 "
               "screenInhibited=%9 panels=%10 popups=%11 pointerOnPanel=%12 dimmed=%13 blackout=%14 scanoutBlocked=%15 guardedWindows=%16")
        .arg(QStringLiteral("%1 onBattery=%2 running=%3").arg(m_active).arg(m_onBattery).arg(running()))
        .arg(m_output ? m_output->name() : QStringLiteral("none"))
        .arg(o.x())
        .arg(o.y())
        .arg(m_step)
        .arg(cycleLength(m_radius))
        .arg(m_pausedFullscreen)
        .arg(m_pausedInhibit)
        .arg(m_screenInhibited)
        .arg(m_panels.size())
        .arg(m_popups.size())
        .arg(m_pointerOnPanel)
        .arg(m_dimProgress, 0, 'f', 2)
        .arg(m_blackout)
        .arg(blocksDirectScanout())
        .arg(m_scanoutGuards.size());
}

void OledCareEffect::stepShift()
{
    onShiftTimer();
}

void OledCareEffect::startScreensaver()
{
    if (running() && m_output) {
        setBlackout(true);
    }
}

} // namespace OledCare

#include "moc_oledcare.cpp"
