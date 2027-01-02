#pragma once

#include "media/VideoFrame.h"
#include "media/AudioSourceReader.h"
#include "timeline/ReviewSequence.h"

#include <functional>
#include <list>
#include <memory>

namespace atk::media {

class MediaDecoder;

/// An immutable copy for one open generation. Playlist entries, GUI objects
/// and mutable project state never cross into the FFmpeg thread.
struct SequenceSource {
    struct Clip {
        QString path;
        QByteArray identity;
        VideoColorMode color = VideoColorMode::Auto;
    };
    timeline::ReviewSequence edit;
    QHash<QUuid, Clip> clips;
    QSize size{1920, 1080};
};

class SequenceDecoder {
public:
    explicit SequenceDecoder(std::shared_ptr<const SequenceSource> source);
    ~SequenceDecoder();
    bool frame(qint64 frame, VideoFrame& out, const std::function<bool()>& cancelled);
    static bool supportsWipe(int pattern);
    bool configureAudio(const AudioFormat& format, QString* error);
    bool startAudio(qint64 frame, QString* error);
    bool audioChunk(AudioChunk& out, QString* error);
    qint64 audioOffsetUs() const;

private:
    struct Reader;
    using Event = timeline::SequenceEvent;
    using Track = QVector<Event>;
    using Cancel = std::function<bool()>;

    VideoFrame picture(const Event& event, qint64 record, const Cancel& cancel);
    VideoFrame read(const QUuid& id, qint64 index, const Cancel& cancel);
    VideoFrame offline(const QString& text, const QString& label, qint64 duration);
    VideoFrame guide(qint64 record, const Cancel& cancel);
    VideoFrame layer(const Track& track, int at, qint64 record, const Cancel& cancel);

    std::shared_ptr<const SequenceSource> m_source;
    std::list<std::unique_ptr<Reader>> m_readers;
    QImage m_white, m_black;
    QString m_lastMessage;
    QImage m_lastCard;
    AudioSourceReader m_audio;
    AudioChunk m_chunk;
    qint64 m_audioOffset = 0, m_cursor = 0, m_audioEnd = 0;
    bool m_exhausted = false;
};

} // namespace atk::media
