#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>

namespace atk::platform {

/// Each call corresponds to a free presentation slot, not a decoded frame.
/// A delayed event-loop callback should not move a picture across a refresh
/// boundary. Follow the output's phase and compare it with the controller's
/// absolute deadlines. Never derive media position from refresh counts.
class RefreshCadence {
public:
    using Time = std::chrono::steady_clock::time_point;
    using Duration = Time::duration;

    bool advance(Time now, double hz, Time deadline, bool prepared = false)
    {
        using namespace std::chrono;
        if (!std::isfinite(hz) || hz < 1.0 || hz > 1000.0) {
            *this = {};
            return true;
        }
        const auto period = duration_cast<Duration>(duration<double>(1.0 / hz));
        const auto predicted = m_slot + period;
        const auto error = now - predicted;
        if (m_slot == Time{} || period != m_period || error < -period * 3 / 4 || error >= 4 * period) {
            m_slot = now;
            m_hold = false;
        } else {
            // A paint may delay a notification until just before the next
            // refresh. Re-anchoring at that point would advance a prepared
            // picture by one refresh. Skip only complete periods and keep
            // the existing phase, tracking slow drift as before.
            const auto slot = predicted + period * (error / period);
            const auto drift = std::clamp(now - slot, -period / 4, period / 4) / 32;
            m_slot = std::min(now, slot + drift);
        }
        m_period = period;
        if (deadline == Time{} || now >= deadline + period) return true;

        // The next scan-out is one period after the free slot. For an
        // uploaded picture round to the nearest refresh, preferring the
        // later one on an uncertain tie. Do not let the anti-jitter band
        // make a prepared picture more than half a period early.
        const auto tolerance = prepared
            ? std::min(period / 24, duration_cast<Duration>(microseconds(500)))
            : std::min(period / 10, duration_cast<Duration>(microseconds(1500)));
        const auto margin = prepared ? -period - period / 2 + tolerance
            : std::min(period / 4, duration_cast<Duration>(milliseconds(4)));
        // Hysteresis around this boundary prevents repeated ±1 refresh
        // jumps. A sustained phase change (23.976 on 60 Hz) gets through.
        const auto delta = m_slot - deadline - margin;
        if (abs(delta) < period / 4 && abs(delta) >= tolerance) m_hold = delta < Duration::zero();
        return delta >= (m_hold ? tolerance : -tolerance);
    }

private:
    Time m_slot{};
    Duration m_period{};
    bool m_hold = false;
};

} // namespace atk::platform
