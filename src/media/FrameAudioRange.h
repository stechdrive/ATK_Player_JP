#pragma once

#include <cstdint>

namespace atk::media {

struct MediaMetadata;
struct VideoFrame;

/// Absolute sample frames per channel in the selected audio stream. Negative
/// positions represent silence before that stream starts.
struct FrameAudioRange {
    int64_t first = 0;
    int64_t end = 0;
    int64_t count() const { return end - first; }
};

/// Round the two presentation boundaries independently so adjacent pictures
/// tile the PCM stream even at rates like 30000/1001 and 44100 Hz.
FrameAudioRange frameAudioRange(const VideoFrame& frame, const MediaMetadata& metadata,
                                int sampleRate, int64_t originOffsetUs);

} // namespace atk::media
