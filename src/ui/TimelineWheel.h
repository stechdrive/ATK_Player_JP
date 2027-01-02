#pragma once

#include <QtGlobal>

class QWheelEvent;
namespace atk::timeline { class TimelineModel; }

namespace atk::ui {

/// Wheel behaviour shared by the ruler and its horizontal scroll bar. Sub-frame motion
/// belongs to this input device interaction, not to the saved timeline.
class TimelineWheel {
public:
    bool handle(QWheelEvent* event, timeline::TimelineModel* model, qint64 anchor, int width);

private:
    double m_panRemainder = 0.0;
    double m_zoomRemainder = 0.0;
};

} // namespace atk::ui
