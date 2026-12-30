#pragma once

#include "media/MediaMetadata.h"
#include "media/ffmpeg/FFmpegRaii.h"
#include <memory>

namespace atk::platform { class CompoundStorage; }

namespace atk::media {

// A seekable WAVE view of one continuous embedded mix. No on-disk
// extraction. Its AVIOContext must outlive the demuxer using it.
class AafMix {
public:
    AafMix();
    ~AafMix();
    bool open(const QString& path, QString* error);
    bool open(std::unique_ptr<platform::CompoundStorage> document, QString* error);
    AVIOContext* io() const;
    QString timecode() const;
    FrameRate rate() const;

private:
    struct Data;
    std::unique_ptr<Data> m_data;
};

} // namespace atk::media
