#pragma once

#include <QApplication>
#include <QElapsedTimer>
#include <QMouseEvent>

namespace atk::ui {

/// Shared by the single viewer, both comparison panes and the composite.
/// Classify the pointer motion, even when the image cannot pan any further.
class ViewerPanGesture {
public:
    bool active() const { return m_state != State::Idle; }

    void begin(const QMouseEvent& event, bool allowClick)
    {
        m_hold.start();
        m_last = event.position();
        // Keep the old, immediate pan for drawing and pen barrel buttons.
        m_state = allowClick && plainMouse(event)
            ? State::Pressed : State::Panning;
    }

    QPointF move(const QMouseEvent& event)
    {
        if (!active()) return {};
        const QPointF delta = event.position() - m_last;
        if (m_state == State::Pressed) {
            if (plainMouse(event) && delta.manhattanLength() < QApplication::startDragDistance()
                && !m_hold.hasExpired(QApplication::startDragTime()))
                return {};
            // Include the initial movement and never turn a drag back into a
            // click, even if the pointer returns to the press position.
            m_state = State::Panning;
        }
        m_last = event.position();
        return delta;
    }

    struct Release {
        QPointF delta;
        bool clicked;
    };

    /// On a quick flick the last position can arrive on release, with no move.
    Release finish(const QMouseEvent& event)
    {
        const QPointF delta = move(event);
        const bool click = m_state == State::Pressed && event.buttons() == Qt::NoButton;
        reset();
        return {delta, click};
    }

    void suppressClick() { if (active()) m_state = State::Panning; }
    void reset() { m_state = State::Idle; }

private:
    static bool plainMouse(const QMouseEvent& event)
    {
        return event.modifiers() == Qt::NoModifier && event.source() == Qt::MouseEventNotSynthesized
            && event.pointingDevice()->type() == QInputDevice::DeviceType::Mouse;
    }
    enum class State { Idle, Pressed, Panning };
    State m_state = State::Idle;
    QPointF m_last;
    QElapsedTimer m_hold;
};

} // namespace atk::ui
