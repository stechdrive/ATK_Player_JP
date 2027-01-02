#pragma once

#include "media/AudioBuffer.h"
#include "media/MediaMetadata.h"
#include "media/WaveformData.h"

#include <functional>

namespace atk::media {

class EditAudioProbe;

struct EditAudioInfo {
    QString timecode;
    FrameRate pictureRate;
    QString error;
    qint64 durationUs = -1;
    qint64 broadcastStart48k = -1;

    static bool isWave(const QString& path);

    static EditAudioInfo probe(const QString& path, EditAudioProbe* cache = nullptr);
};

/// Resolved once in the review setup worker, never per frame. Explicit
/// choices override automatic selection. Neighbouring files stay selectable.
struct EditAudioSelection {
    QString path;
    EditAudioInfo info;
    QString aaf;
    QStringList candidates;
    qint64 aafStart = -1; // A saved or user-adjusted placement, if present.
    int aafOffset48k = 0;

    static EditAudioSelection discover(const QStringList& edls, const QStringList& supplied = {},
                                       const QString& selected = {}, EditAudioProbe* cache = nullptr);
};

struct EditAudioRequest {
    QString path;
    FrameRate rate;
    qint64 firstFrame = 0;  // Record IN minus guide origin, in edit frames.
    qint64 frames = 0;
    int offset48k = 0;      // Positive picks a later sample from the guide.
    AudioFormat format;

    bool operator==(const EditAudioRequest&) const = default;
};

/// Only the audible record interval is decoded. Shared by playback, waveform,
/// stepping and scrubbing, regardless of the choice of source picture.
struct EditAudio {
    EditAudioRequest request;
    qint64 firstSample = 0;
    QByteArray pcm;
    QVector<WaveformPeak> peaks;
    QString error;

    qint64 sampleAt(qint64 relativeFrame) const;
    qint64 sampleCount() const;
    static EditAudio read(const EditAudioRequest& request, const std::function<bool()>& cancelled);
};

} // namespace atk::media
