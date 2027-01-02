#pragma once

#include "media/AudioSourceReader.h"

namespace atk::media {

/// Per setup worker. Keep at most the embedded mix and the selected
/// file open. Readers and their underlying storage never cross threads.
class EditAudioProbe {
public:
    AudioSourceReader* open(const QString& path, QString* error);
    void clear();

private:
    struct Slot {
        AudioSourceReader reader;
        QString path;
        qint64 size = -1;
        qint64 modified = -1;
    };
    Slot m_aaf, m_source;
};

} // namespace atk::media
