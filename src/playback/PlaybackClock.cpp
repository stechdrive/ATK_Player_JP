#include "playback/PlaybackClock.h"

#include "media/ffmpeg/FFmpegUtil.h"

#include <algorithm>
#include <cmath>

namespace atk::playback {

int64_t AudioPlaybackClock::renderedUs(int64_t wallUs, int64_t playedUs)
{
    if (playedUs <= 0) return 0;
    // Estimate only the phase between two running clocks. Weight by time,
    // not by how often a presenter requests a picture. This filters small
    // timestamp fluctuations without smoothing across a device interruption.
    const int64_t error = playedUs - wallUs - m_renderOffsetUs;
    const auto dt = std::clamp<int64_t>(wallUs - m_lastWallUs, 0, 100'000);
    m_lastWallUs = wallUs;
    if (!m_renderStarted || std::abs(error) > 2'000) {
        m_renderOffsetUs = playedUs - wallUs;
        m_renderStarted = true;
    } else {
        m_renderOffsetUs += error * dt / (100'000 + dt);
    }
    return wallUs + m_renderOffsetUs;
}

int64_t AudioPlaybackClock::elapsedUs(int64_t wallUs, int64_t processedUs)
{
    const int64_t deltaUs = std::max<int64_t>(0, wallUs - m_lastWallUs);
    m_lastWallUs = wallUs;
    if (processedUs > m_lastProcessedUs) {
        const int64_t audioDeltaUs = processedUs - m_lastProcessedUs;
        const bool interrupted = m_lastProcessedUs > 0 && deltaUs >= 100'000
            && deltaUs - audioDeltaUs > 20'000;
        m_lastProcessedUs = processedUs;
        const int64_t offsetUs = processedUs - wallUs;
        // Estimate the initial queue from distinct reports. A single reading
        // can straddle a block boundary. Do not bake in a device-specific delay.
        if (m_initialReports == 0 || wallUs < 250'000) {
            m_leadUs += (std::max<int64_t>(0, offsetUs) - m_leadUs) / ++m_initialReports;
        }
        const int64_t errorUs = offsetUs - m_leadUs - m_correctionUs;
        if (interrupted && errorUs < 0) {
            // The UI was blocked longer than the device queue lasted. Don't
            // count the silent gap as played sound or move the clock back.
            m_correctionUs += std::max(errorUs, -deltaUs);
        } else {
            // Filter ordinary block jitter and follow drift at up to 1%.
            // Repeated reports (including EOF) never accumulate more error.
            const int64_t limitUs = deltaUs / 100;
            m_correctionUs += std::clamp(errorUs / 8, -limitUs, limitUs);
        }
    }
    return wallUs + m_correctionUs;
}

std::chrono::steady_clock::time_point PresentationInterval::deadline(
    std::chrono::steady_clock::time_point sample, int64_t positionUs, double speed) const
{
    return sample - std::chrono::microseconds(std::llround(double(positionUs - startUs) / speed));
}

PresentationInterval presentationAt(int64_t positionUs, media::FrameRate rate,
                                    const media::MediaMetadata& metadata)
{
    const AVRational fps{rate.numerator, rate.denominator};
    const auto& ticks = metadata.presentationTicks;
    if (metadata.variableTimingHint && !ticks.isEmpty()) {
        const auto base = metadata.videoTimeBase;
        const auto timeUs = [&](int64_t pts) {
            return media::ffmpeg::ptsToMicroseconds(pts - metadata.videoStartTime,
                                                     {base.numerator, base.denominator});
        };
        const auto next = std::upper_bound(ticks.cbegin(), ticks.cend(), positionUs,
            [&](int64_t us, int64_t pts) { return us < timeUs(pts); });
        if (next != ticks.cend()) {
            const auto index = std::max<int64_t>(0, next - ticks.cbegin() - 1);
            return {index, timeUs(*next), timeUs(ticks.at(index))};
        }
        const int64_t lastUs = timeUs(ticks.constLast());
        const int64_t endUs = metadata.durationUs > lastUs
            ? metadata.durationUs : lastUs + media::ffmpeg::frameIndexToMicroseconds(1, fps);
        return {positionUs >= endUs ? ticks.size() : ticks.size() - 1, endUs, lastUs};
    }

    // The nearest frame is useful when matching timestamps, but can be up to
    // half a picture early for playback. Compare in the same rounded µs as PTS.
    int64_t frame = media::ffmpeg::microsecondsToFrameIndex(positionUs, fps);
    if (frame > 0 && media::ffmpeg::frameIndexToMicroseconds(frame, fps) > positionUs) {
        --frame;
    }
    return {frame, media::ffmpeg::frameIndexToMicroseconds(frame + 1, fps),
            media::ffmpeg::frameIndexToMicroseconds(frame, fps)};
}

void PlaybackClock::setFrameRate(media::FrameRate rate)
{
    // Re-anchor first so frames already elapsed are not reinterpreted at the
    // new rate.
    if (m_running || m_accumulatedUs != 0) {
        seekTo(currentFrame());
    }
    m_frameRate = rate;
}

void PlaybackClock::setSpeed(double speed)
{
    if (speed <= 0.0) {
        return;
    }
    if (m_running || m_accumulatedUs != 0) {
        seekTo(currentFrame());
    }
    m_speed = speed;
}

void PlaybackClock::start(int64_t startFrame)
{
    m_anchorFrame = startFrame;
    m_accumulatedUs = 0;
    m_timer.start();
    m_running = true;
}

void PlaybackClock::pause()
{
    if (!m_running) {
        return;
    }
    m_accumulatedUs += m_timer.nsecsElapsed() / 1000;
    m_running = false;
}

void PlaybackClock::resume()
{
    if (m_running) {
        return;
    }
    m_timer.start();
    m_running = true;
}

void PlaybackClock::stop()
{
    m_running = false;
    m_accumulatedUs = 0;
}

void PlaybackClock::seekTo(int64_t frame)
{
    m_anchorFrame = frame;
    m_accumulatedUs = 0;
    if (m_running) {
        m_timer.start();
    }
}

int64_t PlaybackClock::elapsedUs() const
{
    const int64_t live = m_running ? (m_timer.nsecsElapsed() / 1000) : 0;
    return m_accumulatedUs + live;
}

int64_t PlaybackClock::currentFrame() const
{
    if (!m_frameRate.isValid()) {
        return m_anchorFrame;
    }

    // frames = elapsed_us * speed * (num / den) / 1'000'000
    const double elapsedSeconds = static_cast<double>(elapsedUs()) / 1'000'000.0;
    const double frames = elapsedSeconds * m_speed * m_frameRate.toDouble();

    return m_anchorFrame + static_cast<int64_t>(frames);
}

} // namespace atk::playback
