#pragma once

#include "media/VideoColor.h"
#include "platform/DisplayProfile.h"

#include <QObject>
#include <QThreadPool>
#include <QTimer>
#include <functional>
#include <memory>

class QWidget;

namespace atk::ui {

class DisplayTransform;

struct DisplayRegion {
    QRect pixels; // viewer-relative device pixels
    std::shared_ptr<const DisplayTransform> transform;
    friend bool operator==(const DisplayRegion&, const DisplayRegion&) = default;
};

struct DisplayMapping {
    QList<DisplayRegion> regions;
    bool gamma24 = false;
    bool isEmpty() const { return !gamma24 && regions.isEmpty(); }
    friend bool operator==(const DisplayMapping&, const DisplayMapping&) = default;
};

/// Shared by the viewer, both comparison panes and the video-only window.
/// All UI state belongs to the GUI thread; profiles are read and compiled
/// together on one worker and published as a complete snapshot.
class DisplayColor final : public QObject {
    Q_OBJECT
public:
    struct Output {
        platform::DisplayProfile profile;
        std::shared_ptr<const DisplayTransform> transform;
        friend bool operator==(const Output&, const Output&) = default;
    };
    using Reader = std::function<QList<platform::DisplayProfile>()>;

    DisplayColor(bool enabled, media::VideoCurvePolicy defaultCurve, QObject* parent,
                 Reader reader = {});
    ~DisplayColor() override;
    void refresh();
    void watch(QWidget* widget);
    bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled);
    void setDefaultCurve(media::VideoCurvePolicy curve);
    media::VideoCurvePolicy defaultCurve() const { return m_defaultCurve; }
    media::ReviewCurve defaultFor(media::ReviewSignal signal) const;
    void setSourceCurves(media::ReviewCurve a, media::ReviewCurve b);
    media::ReviewCurve curveFor(media::ReviewSignal signal, bool b) const;

    const QList<Output>& outputs() const { return m_outputs; }
    static QRect nativeViewport(const QWidget* viewer);
    DisplayMapping mapping(const QRect& viewport, media::ReviewCurve curve) const;

signals:
    void inputsChanged();
    void outputsChanged();
    void placementChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void topologyChanged();
    void startScan();
    Reader m_reader;
    QThreadPool m_pool;
    QTimer m_timer;
    bool m_busy = false;
    bool m_rescan = false;
    bool m_enabled;
    media::VideoCurvePolicy m_defaultCurve;
    media::ReviewCurve m_a = media::ReviewCurve::Default;
    media::ReviewCurve m_b = media::ReviewCurve::Default;
    QList<Output> m_outputs;
};

} // namespace atk::ui
