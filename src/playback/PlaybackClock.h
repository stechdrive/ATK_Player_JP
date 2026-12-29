#pragma once

#include "media/MediaMetadata.h"

#include <QElapsedTimer>

#include <chrono>
#include <cstdint>

namespace atk::playback {

/// The sink reports processed blocks, possibly including a device queue filled
/// at startup. Interpolate between reports and follow the device's long-term
/// rate. Both inputs are relative to the same uninterrupted output run.
class AudioPlaybackClock {
public:
    int64_t elapsedUs(int64_t wallUs, int64_t processedUs);
    /// Unlike block counts, a hardware position is already relative to
    /// sample zero at the output. Preserve its startup delay.
    int64_t renderedUs(int64_t wallUs, int64_t playedUs);

private:
    int64_t m_lastWallUs = 0;
    int64_t m_lastProcessedUs = 0;
    int64_t m_leadUs = 0;
    int64_t m_correctionUs = 0;
    int m_initialReports = 0;
    int64_t m_renderOffsetUs = 0;
    bool m_renderStarted = false;
};

/// The picture whose presentation interval contains a playback position, and
/// the absolute time its successor becomes due. Navigation uses exact seeks.
struct PresentationInterval {
    int64_t frame;
    int64_t nextUs;
    int64_t startUs;

    /// Map the beginning of this picture to the same monotonic timeline
    /// as the output device, before GUI wake-up and paint jitter.
    std::chrono::steady_clock::time_point deadline(std::chrono::steady_clock::time_point sample,
                                                   int64_t positionUs, double speed) const;
};

PresentationInterval presentationAt(int64_t positionUs, media::FrameRate rate,
                                    const media::MediaMetadata& metadata);

/// The master timing source for playback.
///
/// The clock converts elapsed monotonic time into a frame number. It is
/// deliberately the only thing that decides "what frame should be on screen
/// now": frames are never advanced by counting timer ticks, because a dropped
/// or late tick would then desynchronise playback from audio permanently.
///
/// A/B comparison uses ONE clock. Both viewers ask this same instance for the
/// current frame and apply their own per-source offset, so the two sources can
/// never drift apart no matter how differently they decode.
class PlaybackClock {
public:
    PlaybackClock() = default;

    void setFrameRate(media::FrameRate rate);
    media::FrameRate frameRate() const { return m_frameRate; }

    /// Playback speed multiplier; 1.0 is real time. Must be > 0.
    void setSpeed(double speed);
    double speed() const { return m_speed; }

    /// Starts running from `startFrame`.
    void start(int64_t startFrame);
    /// Freezes the frame number; resume() continues from there.
    void pause();
    void resume();
    /// Stops and forgets elapsed time. currentFrame() returns the anchor frame.
    void stop();

    bool isRunning() const { return m_running; }

    /// Re-anchors the clock to `frame` without changing running state. Used by
    /// seeks so playback continues smoothly from the new position.
    void seekTo(int64_t frame);

    /// The frame that should be displayed now.
    int64_t currentFrame() const;

    /// Microseconds of playback time since the current anchor.
    int64_t elapsedUs() const;

private:
    media::FrameRate m_frameRate;
    double m_speed = 1.0;
    /// Frame the clock was last anchored at (start, seek or pause).
    int64_t m_anchorFrame = 0;
    /// Elapsed playback time accumulated before the current run segment.
    int64_t m_accumulatedUs = 0;
    QElapsedTimer m_timer;
    bool m_running = false;
};

} // namespace atk::playback
