#include "ui/DisplayColor.h"
#include "ui/DisplayTransform.h"

#include <QEvent>
#include <QGuiApplication>
#include <QScreen>
#include <QWidget>
#include <algorithm>

namespace atk::ui {

using media::ReviewCurve;
using media::VideoCurvePolicy;

DisplayColor::DisplayColor(bool enabled, VideoCurvePolicy defaultCurve, QObject* parent, Reader reader)
    : QObject(parent), m_reader(std::move(reader)), m_enabled(enabled), m_defaultCurve(defaultCurve)
{
    if (!m_reader && QGuiApplication::platformName() == QStringLiteral("windows"))
        m_reader = platform::displayProfiles;
    if (!m_reader) return;
    m_pool.setMaxThreadCount(1);
    const auto listen = [this](QScreen* screen) {
        connect(screen, &QScreen::geometryChanged, this, &DisplayColor::topologyChanged);
    };
    for (auto* screen : QGuiApplication::screens()) listen(screen);
    connect(qGuiApp, &QGuiApplication::screenAdded, this, [this, listen](QScreen* screen) {
        listen(screen);
        topologyChanged();
    });
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, &DisplayColor::topologyChanged);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (m_enabled && state == Qt::ApplicationActive) refresh();
    });
    // A default profile or its file can change without a screenChanged event.
    connect(&m_timer, &QTimer::timeout, this, [this] {
        if (m_enabled && !m_busy) startScan();
    });
    m_timer.start(5000);
    refresh();
}

DisplayColor::~DisplayColor()
{
    m_timer.stop();
    m_pool.waitForDone();
}

void DisplayColor::topologyChanged()
{
    // Never reuse a removed monitor's transform at a newly occupied position.
    m_outputs.clear();
    emit outputsChanged();
    refresh();
}

void DisplayColor::refresh()
{
    if (!m_reader) return;
    if (m_busy) m_rescan = true;
    else startScan();
}

void DisplayColor::startScan()
{
    m_busy = true;
    m_pool.start([this, read = m_reader, previous = m_outputs] {
        QList<Output> next;
        for (const auto& profile : read()) {
            Output output{profile, {}};
            if (profile.mode == platform::DisplayMode::SDR && !profile.icc.isEmpty()) {
                const auto same = std::find_if(previous.cbegin(), previous.cend(), [&](const auto& old) {
                    return old.profile.mode == profile.mode && old.profile.icc == profile.icc;
                });
                output.transform = same == previous.cend() ? DisplayTransform::fromIcc(profile.icc)
                                                           : same->transform;
            }
            next.append(std::move(output));
        }
        QMetaObject::invokeMethod(this, [this, next = std::move(next)] {
            m_busy = false;
            if (m_rescan) {
                m_rescan = false;
                startScan();
            } else if (m_outputs != next) {
                m_outputs = next;
                emit outputsChanged();
            }
        }, Qt::QueuedConnection);
    });
}

void DisplayColor::watch(QWidget* widget)
{
    widget->installEventFilter(this);
}

bool DisplayColor::eventFilter(QObject*, QEvent* event)
{
    // Even a small move within the same nominal screen can change which
    // rows of a paused frame are visible on a neighbouring monitor.
    if (m_enabled && (event->type() == QEvent::Move || event->type() == QEvent::Show
                      || event->type() == QEvent::Resize || event->type() == QEvent::ParentChange))
        emit placementChanged();
    return false;
}

void DisplayColor::setEnabled(bool enabled)
{
    if (m_enabled == enabled) return;
    m_enabled = enabled;
    if (enabled) topologyChanged();
    emit inputsChanged();
}

void DisplayColor::setDefaultCurve(VideoCurvePolicy curve)
{
    if (curve == m_defaultCurve) return;
    m_defaultCurve = curve;
    emit inputsChanged();
}

void DisplayColor::setSourceCurves(ReviewCurve a, ReviewCurve b)
{
    if (m_a == a && m_b == b) return;
    m_a = a;
    m_b = b;
    emit inputsChanged();
}

ReviewCurve DisplayColor::defaultFor(media::ReviewSignal signal) const
{
    if (signal == media::ReviewSignal::Unsupported) return ReviewCurve::Default;
    if (signal == media::ReviewSignal::SRgb) return ReviewCurve::SRgb;
    // Gamma 2.4 is a broadcast viewing convention, not a measured mastering gamma.
    if (m_defaultCurve == VideoCurvePolicy::Gamma24
        || (m_defaultCurve == VideoCurvePolicy::Auto && signal == media::ReviewSignal::Bt709))
        return ReviewCurve::Gamma24;
    return ReviewCurve::SRgb;
}

ReviewCurve DisplayColor::curveFor(media::ReviewSignal signal, bool b) const
{
    if (!m_enabled || signal == media::ReviewSignal::Unsupported) return ReviewCurve::Default;
    const auto overrideCurve = b ? m_b : m_a;
    if (overrideCurve != ReviewCurve::Default) return overrideCurve;
    return defaultFor(signal);
}

QRect DisplayColor::nativeViewport(const QWidget* viewer)
{
    const auto* top = viewer->window();
    const auto origin = platform::displayClientOrigin(top->internalWinId());
    if (!origin) return {};
    const qreal dpr = viewer->devicePixelRatioF();
    const auto offset = viewer->mapTo(top, QPoint()) * dpr;
    return QRect(*origin + offset, (QSizeF(viewer->size()) * dpr).toSize());
}

DisplayMapping DisplayColor::mapping(const QRect& viewport, ReviewCurve curve) const
{
    DisplayMapping result;
    if (!m_enabled || curve == ReviewCurve::Default) return result;
    result.gamma24 = curve == ReviewCurve::Gamma24;
    for (const auto& output : m_outputs) {
        if (!output.transform) continue;
        const QRect part = viewport.intersected(output.profile.pixels);
        if (!part.isEmpty()) result.regions.append({part.translated(-viewport.topLeft()), output.transform});
    }
    return result;
}

} // namespace atk::ui
