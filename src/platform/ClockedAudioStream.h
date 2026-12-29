#pragma once

#include "media/AudioBuffer.h"

#include <memory>

class QByteArray;
class QIODevice;

namespace atk::platform {

/// Optional shared output that can timestamp the samples actually leaving the
/// device queue. A failed start leaves the same PCM available to the Qt sink.
class ClockedAudioStream {
public:
    virtual ~ClockedAudioStream() = default;
#ifdef _WIN32
    static std::unique_ptr<ClockedAudioStream> start(const QByteArray& deviceId,
        media::AudioFormat format, QIODevice& pcm, float gain);
#else
    static std::unique_ptr<ClockedAudioStream> start(const QByteArray&,
        media::AudioFormat, QIODevice&, float) { return {}; }
#endif
    virtual void setGain(float gain) = 0;
    virtual void suspend(bool paused) = 0;
    virtual int64_t elapsedUs() const = 0;
    virtual bool refill() = 0;
};

} // namespace atk::platform
