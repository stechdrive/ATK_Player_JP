#include "media/EditAudio.h"

#include "media/EditAudioProbe.h"
#include "media/ffmpeg/FFmpegUtil.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QtEndian>

#include <algorithm>
#include <cstring>

namespace atk::media {
namespace {

qint64 boundary(qint64 frame, const EditAudioRequest& r)
{
    return av_rescale_q(frame, {r.rate.denominator, r.rate.numerator}, {1, r.format.sampleRate});
}

} // namespace

AudioSourceReader* EditAudioProbe::open(const QString& path, QString* error)
{
    const QFileInfo info(path);
    auto& slot = info.suffix().compare(QStringLiteral("aaf"), Qt::CaseInsensitive) == 0 ? m_aaf : m_source;
    const auto changed = info.lastModified().toMSecsSinceEpoch();
    const auto size = info.size();
    if (slot.path == path && slot.size == size && slot.modified == changed && slot.reader.isOpen())
        return &slot.reader;
    if (!slot.reader.open(path, {48000, 1, 2}, error)) return nullptr;
    slot.path = path;
    slot.modified = changed;
    slot.size = size;
    return &slot.reader;
}

void EditAudioProbe::clear()
{
    m_source.reader.close();
    m_aaf.reader.close();
}

EditAudioInfo EditAudioInfo::probe(const QString& path, EditAudioProbe* cache)
{
    EditAudioProbe local;
    QString error;
    auto* reader = (cache ? cache : &local)->open(path, &error);
    if (!reader)
        return {{}, {}, error.isEmpty() ? QCoreApplication::translate("EditAudio", "Cannot read guide audio.") : error};
    return {reader->startTimecode(), reader->pictureRate(), {}, reader->durationUs(), reader->broadcastStart48k()};
}

qint64 EditAudio::sampleAt(qint64 relativeFrame) const
{
    return boundary(request.firstFrame + relativeFrame, request) - boundary(request.firstFrame, request);
}

qint64 EditAudio::sampleCount() const
{
    return request.format.isValid() ? pcm.size() / request.format.bytesPerFrame() : 0;
}

EditAudio EditAudio::read(const EditAudioRequest& r, const std::function<bool()>& cancelled)
{
    EditAudio clip;
    clip.request = r;
    const auto fail = [&](const QString& message) {
        clip.pcm.clear();
        clip.error = message;
        return clip;
    };
    const auto invalid = QCoreApplication::translate("EditAudio", "Check the audio timecode, offset and edit duration.");
    constexpr qint64 maxBytes = 128 * 1024 * 1024;
    if (r.frames < 1 || r.frames > 1'000'000 || r.firstFrame < -2'000'000'000
        || r.firstFrame > 2'000'000'000 || !r.rate.isValid() || r.rate.toDouble() < 1
        || r.rate.toDouble() > 1000 || !r.format.isValid() || r.format.bytesPerSample != 2
        || r.format.channelCount > 32 || r.format.sampleRate > 768000) return fail(invalid);

    const qint64 stride = r.format.bytesPerFrame();
    const qint64 count = clip.sampleAt(r.frames);
    if (count < 1 || count > maxBytes / stride)
        return fail(QCoreApplication::translate("EditAudio", "This audio interval exceeds the cut review memory limit."));

    AudioSourceReader reader;
    QString error;
    if (!reader.open(r.path, r.format, &error)) return fail(error.isEmpty() ? invalid : error);
    const AVRational samples{1, r.format.sampleRate};
    const auto pictureOffset = ffmpeg::microsecondsToPts(reader.pictureOffsetUs(), samples);
    clip.firstSample = boundary(r.firstFrame, r) + pictureOffset
        + av_rescale_q(r.offset48k, {1, 48000}, samples);
    const auto end = clip.firstSample + count;
    const auto duration = ffmpeg::microsecondsToPts(reader.durationUs(), samples);
    // Some fractional-rate picture exports end a handful of samples after
    // the last audio packet. Allow at most 1 ms of zero padding at EOF only.
    const auto eofTolerance = std::max(1, r.format.sampleRate / 1000);
    if (clip.firstSample < 0 || (reader.durationUs() > 0 && end > duration + eofTolerance))
        return fail(invalid);

    // Prime codec and resampler before IN. Align the seek to a tenth of a
    // second, then place each decoded packet on the absolute sample grid.
    const auto grid = std::max(1, r.format.sampleRate / 10);
    const auto seek = std::max<qint64>(0, clip.firstSample - r.format.sampleRate / 4) / grid * grid;
    if (cancelled && cancelled()) return {};
    if (!reader.seekToMicroseconds(ffmpeg::ptsToMicroseconds(seek, samples), &error, true))
        return fail(error.isEmpty() ? invalid : error);
    clip.pcm = QByteArray(count * stride, '\0');
    AudioChunk chunk;
    qint64 covered = clip.firstSample;
    while (reader.readChunk(chunk, &error)) {
        if (cancelled && cancelled()) return {};
        const auto pos = ffmpeg::microsecondsToPts(chunk.ptsUs, samples);
        if (pos >= end) break;
        const auto first = std::max<qint64>(pos, clip.firstSample);
        const auto stop = std::min<qint64>(end, pos + chunk.pcm.size() / stride);
        if (first >= stop) continue;
        if (first > covered + 1) return fail(invalid);
        std::memcpy(clip.pcm.data() + (first - clip.firstSample) * stride,
                    chunk.pcm.constData() + (first - pos) * stride,
                    static_cast<size_t>((stop - first) * stride));
        covered = std::max(covered, stop);
        if (covered >= end) break;
    }
    if (!error.isEmpty() || covered + eofTolerance < end || covered == clip.firstSample)
        return fail(error.isEmpty() ? invalid : error);

    // Peak both channels independently so out-of-phase audio remains visible.
    const auto framesPerBucket = std::max<qint64>(1, r.format.sampleRate * WaveformData::kBaseBucketUs / 1'000'000);
    for (qint64 i = 0; i < count; i += framesPerBucket) {
        if (cancelled && cancelled()) return {};
        WaveformPeak peak;
        const qint64 limit = std::min(i + framesPerBucket, count) * stride;
        for (auto j = i * stride; j < limit; j += 2) {
            const float v = qFromLittleEndian<qint16>(clip.pcm.constData() + j) / 32768.0f;
            peak.minimum = std::min(peak.minimum, v);
            peak.maximum = std::max(peak.maximum, v);
        }
        clip.peaks.append(peak);
    }
    return clip;
}

} // namespace atk::media
