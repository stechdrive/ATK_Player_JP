#include "ui/TimelineWheel.h"
#include "timeline/TimelineModel.h"

#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace atk::ui {

bool TimelineWheel::handle(QWheelEvent* event, timeline::TimelineModel* model, qint64 anchor, int width)
{
    if (!model || model->frameCount() <= 1 || width <= 1) return false;
    if (event->phase() == Qt::ScrollBegin) *this = {};
    const bool pixels = !event->pixelDelta().isNull();
    const QPoint delta = pixels ? event->pixelDelta() : event->angleDelta();
    if (delta.isNull()) return false;
    const auto modifiers = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier
                                                | Qt::AltModifier | Qt::MetaModifier);
    if (modifiers & (Qt::AltModifier | Qt::MetaModifier)) return false;

    // Choose one dominant axis so a diagonal touchpad gesture cannot zoom
    // and pan in the same event. Shift emulates a horizontal wheel.
    const bool horizontal = std::abs(delta.x()) > std::abs(delta.y());
    const double distance = horizontal ? delta.x() : delta.y();
    const auto& viewport = model->viewport();
    const auto visible = viewport.visibleFrameCount();
    if (visible <= 1) return false;
    if (horizontal || (modifiers & Qt::ShiftModifier && !(modifiers & Qt::ControlModifier))) {
        m_zoomRemainder = 0;
        const double perUnit = pixels ? double(visible - 1) / (width - 1)
                                      : double(std::max<int64_t>(1, visible / 10)) / 120.0;
        const double wanted = m_panRemainder - distance * perUnit;
        const auto frames = std::llround(std::clamp(wanted, -double(visible), double(visible)));
        m_panRemainder = wanted - std::round(wanted);
        if (frames != 0) model->panViewport(frames);
        if ((viewport.startFrame() == 0 && wanted < 0)
            || (viewport.endFrame() == model->lastFrame() && wanted > 0)) m_panRemainder = 0;
    } else {
        m_panRemainder = 0;
        const double steps = distance / (pixels ? 100.0 : 120.0);
        const double minimum = double(std::min(timeline::TimelineViewport::kMinimumVisibleFrames,
                                                model->frameCount()));
        const double wanted = std::clamp((visible + m_zoomRemainder) * std::pow(1.25, -steps),
                                         minimum, double(model->frameCount()));
        const auto target = std::llround(wanted);
        m_zoomRemainder = wanted - target;
        if (target != visible) model->zoomViewport(double(visible) / target, anchor);
    }
    event->accept();
    return true;
}

} // namespace atk::ui
