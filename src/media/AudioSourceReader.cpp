#include "media/AudioSourceReader.h"

#include <QCoreApplication>

#include "core/Logging.h"
#include "media/AafMix.h"
#include "media/ImageSource.h"
#include "media/ffmpeg/FFmpegUtil.h"

#include <QFileInfo>

extern "C" {
#include <libavutil/opt.h>
}

#include <algorithm>
#include <numeric>
#include <utility>

namespace atk::media {
namespace {

using namespace atk::media::ffmpeg;

constexpr AVSampleFormat kOutputSampleFormat = AV_SAMPLE_FMT_S16;

/// Upper bound on packets discarded while homing in on a requested position,
/// so a container with unhelpful timestamps cannot spin forever.
constexpr int kMaxSkipChunks = 4000;

} // namespace

AudioSourceReader::AudioSourceReader() = default;

AudioSourceReader::~AudioSourceReader()
{
    close();
}

bool AudioSourceReader::open(const QString& filePath, const AudioFormat& format, QString* error,
                             const QByteArray& expectedIdentity)
{
    close();

    if (!format.isValid()) {
        if (error) {
            *error = QCoreApplication::translate("AudioSourceReader", "Invalid audio format requested.");
        }
        return false;
    }
    if (!QFileInfo::exists(filePath)) {
        if (error) {
            *error = QCoreApplication::translate("AudioSourceReader", "File not found: %1").arg(filePath);
        }
        return false;
    }

    // A still image never has sound. Refusing it here, before FFmpeg probes the
    // name, covers the waveform, scrub, compare and export audio paths at once,
    // with the same message a silent video produces, so each of them takes its
    // existing quiet "no audio" path.
    if (isStillImagePath(filePath)) {
        if (error) {
            *error = QCoreApplication::translate("AudioSourceReader", "The file has no audio stream.");
        }
        return false;
    }

    m_format = format;

    AVFormatContext* raw = nullptr;
    const AVInputFormat* input = nullptr;
    if (filePath.endsWith(QStringLiteral(".aaf"), Qt::CaseInsensitive)) {
        if (!expectedIdentity.isEmpty()) {
            if (error) *error = ffmpeg::mediaChangedError(filePath);
            return false;
        }
        m_aaf = std::make_unique<AafMix>();
        if (!m_aaf->open(filePath, error)) {
            close();
            return false;
        }
        input = av_find_input_format("wav");
        raw = avformat_alloc_context();
        if (!raw) {
            close();
            return false;
        }
        raw->pb = m_aaf->io();
        raw->flags |= AVFMT_FLAG_CUSTOM_IO;
    }
    int result = m_aaf ? avformat_open_input(&raw, nullptr, input, nullptr)
                       : m_input.open(raw, filePath, expectedIdentity);
    if (result < 0) {
        if (error) {
            *error = result == AVERROR_INPUT_CHANGED ? ffmpeg::mediaChangedError(filePath)
                                                     : ffmpeg::errorString("avformat_open_input", result);
        }
        close();
        return false;
    }
    m_format_ctx.reset(raw);

    result = avformat_find_stream_info(m_format_ctx.get(), nullptr);
    if (result < 0) {
        if (error) {
            *error = ffmpeg::errorString("avformat_find_stream_info", result);
        }
        close();
        return false;
    }

    if (!openStream(error) || !configureResampler(error)) {
        close();
        return false;
    }

    m_packet = makePacket();
    m_frame = makeFrame();
    if (!m_packet || !m_frame) {
        if (error) {
            *error = QCoreApplication::translate("AudioSourceReader", "Out of memory preparing the audio reader.");
        }
        close();
        return false;
    }

    m_open = true;
    m_endOfStream = false;
    return true;
}

bool AudioSourceReader::openStream(QString* error)
{
    m_streamIndex =
        av_find_best_stream(m_format_ctx.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (m_streamIndex < 0) {
        if (error) {
            *error = QCoreApplication::translate("AudioSourceReader", "The file has no audio stream.");
        }
        return false;
    }

    AVStream* stream = m_format_ctx->streams[m_streamIndex];

    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (codec == nullptr) {
        if (error) {
            *error = QCoreApplication::translate("AudioSourceReader", "No decoder available for this audio codec.");
        }
        return false;
    }

    m_codec.reset(avcodec_alloc_context3(codec));
    if (!m_codec) {
        return false;
    }
    if (avcodec_parameters_to_context(m_codec.get(), stream->codecpar) < 0) {
        return false;
    }
    m_codec->pkt_timebase = stream->time_base;

    const int result = avcodec_open2(m_codec.get(), codec, nullptr);
    if (result < 0) {
        if (error) {
            *error = ffmpeg::errorString("avcodec_open2", result);
        }
        return false;
    }

    m_startTimeUs = stream->start_time == AV_NOPTS_VALUE
        ? 0
        : ffmpeg::ptsToMicroseconds(stream->start_time, stream->time_base);

    if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0) {
        m_durationUs = ffmpeg::ptsToMicroseconds(stream->duration, stream->time_base);
    } else if (m_format_ctx->duration != AV_NOPTS_VALUE && m_format_ctx->duration > 0) {
        m_durationUs = m_format_ctx->duration;
    }

    return true;
}

QString AudioSourceReader::startTimecode() const
{
    if (!m_open) return {};
    if (m_aaf) return m_aaf->timecode();
    const auto tc = [](const AVDictionary* tags) {
        const auto* tag = av_dict_get(tags, "timecode", nullptr, 0);
        return tag ? QString::fromUtf8(tag->value).trimmed() : QString{};
    };
    const auto* ctx = m_format_ctx.get();
    const int video = av_find_best_stream(m_format_ctx.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    auto result = tc(ctx->streams[video >= 0 ? video : m_streamIndex]->metadata);
    if (result.isEmpty()) result = tc(ctx->metadata);
    for (unsigned i = 0; result.isEmpty() && i < ctx->nb_streams; ++i)
        if (ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_DATA)
            result = tc(ctx->streams[i]->metadata);
    return result;
}

qint64 AudioSourceReader::broadcastStart48k() const
{
    if (!m_open || m_aaf || m_codec->sample_rate <= 0) return -1;
    const auto* ctx = m_format_ctx.get();
    auto* tag = av_dict_get(ctx->metadata, "time_reference", nullptr, 0);
    if (!tag) tag = av_dict_get(ctx->streams[m_streamIndex]->metadata, "time_reference", nullptr, 0);
    if (!tag) return -1;
    bool ok = false;
    const auto samples = QByteArray(tag->value).toLongLong(&ok);
    if (!ok || samples < 0 || samples >= 86400LL * m_codec->sample_rate) return -1;
    return av_rescale_q(samples, {1, m_codec->sample_rate}, {1, 48000});
}

FrameRate AudioSourceReader::pictureRate() const
{
    if (!m_open) return {};
    if (m_aaf) return m_aaf->rate();
    const int video = av_find_best_stream(m_format_ctx.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (video < 0) return {};
    const auto fps = av_guess_frame_rate(m_format_ctx.get(), m_format_ctx->streams[video], nullptr);
    return {fps.num, fps.den};
}

int64_t AudioSourceReader::pictureOffsetUs() const
{
    if (!m_open) return 0;
    const int video = av_find_best_stream(m_format_ctx.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (video < 0) return 0;
    const auto* stream = m_format_ctx->streams[video];
    return stream->start_time == AV_NOPTS_VALUE ? 0
        : ffmpeg::ptsToMicroseconds(stream->start_time, stream->time_base) - m_startTimeUs;
}

bool AudioSourceReader::configureResampler(QString* error)
{
    AVChannelLayout outLayout{};
    av_channel_layout_default(&outLayout, m_format.channelCount);

    SwrContext* raw = nullptr;
    const int result = swr_alloc_set_opts2(
        &raw,
        &outLayout, kOutputSampleFormat, m_format.sampleRate,
        &m_codec->ch_layout, m_codec->sample_fmt, m_codec->sample_rate,
        0, nullptr);

    av_channel_layout_uninit(&outLayout);

    if (result < 0 || raw == nullptr) {
        if (error) {
            *error = ffmpeg::errorString("swr_alloc_set_opts2", result);
        }
        return false;
    }
    m_resampler.reset(raw);

    const int initResult = swr_init(m_resampler.get());
    if (initResult < 0) {
        if (error) {
            *error = ffmpeg::errorString("swr_init", initResult);
        }
        m_resampler.reset();
        return false;
    }
    return true;
}

void AudioSourceReader::close()
{
    m_frame.reset();
    m_packet.reset();
    m_resampler.reset();
    m_codec.reset();
    m_format_ctx.reset();
    m_input.close();
    m_aaf.reset();

    m_streamIndex = -1;
    m_durationUs = -1;
    m_startTimeUs = 0;
    m_nextSample = AV_NOPTS_VALUE;
    m_alignResampler = false;
    m_open = false;
    m_endOfStream = false;
}

bool AudioSourceReader::seekToMicroseconds(int64_t mediaUs, QString* error, bool alignResampler)
{
    if (!m_open) {
        return false;
    }

    AVStream* stream = m_format_ctx->streams[m_streamIndex];

    // Media time is measured from the stream's own start, so the offset has to
    // go back on before asking the demuxer for a timestamp.
    const int64_t target = ffmpeg::microsecondsToPts(
        std::max<int64_t>(0, mediaUs) + m_startTimeUs, stream->time_base);

    const int result = ffmpeg::seekBackward(m_format_ctx.get(), m_streamIndex, target,
                                            mediaUs <= 0 ? m_streamIndex : -1);
    if (result < 0) {
        if (error) {
            *error = ffmpeg::errorString("av_seek_frame", result);
        }
        return false;
    }

    avcodec_flush_buffers(m_codec.get());
    // Drop samples the resampler is holding from before the seek.
    const int reset = swr_init(m_resampler.get());
    if (reset < 0) {
        if (error) *error = ffmpeg::errorString("swr_init", reset);
        return false;
    }
    m_nextSample = AV_NOPTS_VALUE;
    m_alignResampler = alignResampler;
    m_endOfStream = false;
    return true;
}

bool AudioSourceReader::convertAudio(const AVFrame* frame, AudioChunk& out, QString* error)
{
    // A null frame flushes the remaining resampler delay after the codec drains.
    const int inputCount = frame ? frame->nb_samples : 0;
    const AVRational samples{1, m_format.sampleRate};
    int64_t first = m_nextSample;
    if (frame) {
        const AVStream* stream = m_format_ctx->streams[m_streamIndex];
        const auto pts = frame->best_effort_timestamp == AV_NOPTS_VALUE
            ? frame->pts : frame->best_effort_timestamp;
        if (pts != AV_NOPTS_VALUE) {
            // Output may start with samples retained from the previous packet.
            // Keep the PCM cursor across container rounding but preserve gaps.
            const auto start = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
            auto position = av_rescale_q(pts - start, stream->time_base, samples)
                - swr_get_delay(m_resampler.get(), m_format.sampleRate);
            // The first packet after a seek may start between output samples.
            // Prime from the preceding common sample boundary (every 147
            // input samples for 44.1 -> 48 kHz). Only discarded preroll
            // contains this silence. Rounding a PTS alone loses the phase.
            const int inputRate = m_codec->sample_rate;
            if (m_alignResampler && first == AV_NOPTS_VALUE && inputRate > 0
                && inputRate != m_format.sampleRate && pts > start) {
                const auto inputPos = av_rescale_q(pts - start, stream->time_base, {1, inputRate});
                const int period = inputRate / std::gcd(inputRate, m_format.sampleRate);
                const int phase = int(inputPos % period);
                if (phase > 0 && phase <= 8192) {
                    const int result = swr_inject_silence(m_resampler.get(), phase);
                    if (result < 0) {
                        if (error) *error = ffmpeg::errorString("swr_inject_silence", result);
                        return false;
                    }
                    position = av_rescale_q(inputPos - phase, {1, inputRate}, samples);
                }
            }
            const auto tolerance = std::max<int64_t>(1, av_rescale_q(1, stream->time_base, samples));
            if (first == AV_NOPTS_VALUE || position < first - tolerance || position > first + tolerance)
                first = position;
        }
    }
    if (first == AV_NOPTS_VALUE) first = 0;
    const int maxOut = swr_get_out_samples(m_resampler.get(), inputCount);
    if (maxOut < 0) {
        if (error) *error = ffmpeg::errorString("swr_get_out_samples", maxOut);
        return false;
    }
    QByteArray pcm(qsizetype(maxOut) * m_format.bytesPerFrame(), Qt::Uninitialized);
    auto* destination = reinterpret_cast<uint8_t*>(pcm.data());
    const auto input = frame ? const_cast<const uint8_t**>(frame->extended_data) : nullptr;
    const int converted = swr_convert(m_resampler.get(), &destination, maxOut, input, inputCount);
    if (converted < 0) {
        if (error) *error = ffmpeg::errorString("swr_convert", converted);
        return false;
    }
    m_nextSample = first + converted;
    pcm.resize(qsizetype(converted) * m_format.bytesPerFrame());
    out.ptsUs = ffmpeg::ptsToMicroseconds(first, samples);
    out.pcm = std::move(pcm);
    return true;
}

bool AudioSourceReader::readChunk(AudioChunk& out, QString* error)
{
    if (!m_open || m_endOfStream) return false;

    for (int attempt = 0; attempt < kMaxSkipChunks; ++attempt) {
        // One packet can produce several frames. Drain these before reading a
        // new packet, otherwise a full decoder can reject and lose that packet.
        const int received = avcodec_receive_frame(m_codec.get(), m_frame.get());
        if (received == 0) {
            const bool ok = convertAudio(m_frame.get(), out, error);
            av_frame_unref(m_frame.get());
            if (!ok) return false;
            if (!out.pcm.isEmpty()) return true;
            continue;
        }
        if (received == AVERROR_EOF) {
            if (!convertAudio(nullptr, out, error)) return false;
            m_endOfStream = out.pcm.isEmpty();
            return !m_endOfStream;
        }
        if (received != AVERROR(EAGAIN)) {
            if (error) *error = ffmpeg::errorString("avcodec_receive_frame", received);
            return false;
        }

        const int read = av_read_frame(m_format_ctx.get(), m_packet.get());
        if (read == AVERROR_EOF) {
            const int sent = avcodec_send_packet(m_codec.get(), nullptr);
            if (sent < 0 && sent != AVERROR_EOF) {
                if (error) *error = ffmpeg::errorString("avcodec_send_packet", sent);
                return false;
            }
        } else if (read < 0) {
            if (error) *error = ffmpeg::errorString("av_read_frame", read);
            return false;
        } else {
            PacketUnrefGuard guard(m_packet.get());
            if (m_packet->stream_index == m_streamIndex) {
                // Skip damaged input packets so one packet cannot end a scan.
                avcodec_send_packet(m_codec.get(), m_packet.get());
            }
        }
    }
    return false;
}

bool AudioSourceReader::readRange(int64_t startUs, int64_t durationUs, QByteArray& pcm,
                                  int64_t* actualStartUs, QString* error)
{
    if (!m_open || durationUs <= 0) {
        return false;
    }

    if (!seekToMicroseconds(startUs, error)) {
        return false;
    }

    pcm.clear();
    const int64_t wantedBytes = m_format.microsecondsToBytes(durationUs);
    int64_t rangeStartUs = -1;

    for (int attempt = 0; attempt < kMaxSkipChunks && pcm.size() < wantedBytes; ++attempt) {
        AudioChunk chunk;
        if (!readChunk(chunk, error)) {
            break;
        }

        const int64_t chunkDurationUs = m_format.bytesToMicroseconds(chunk.pcm.size());
        const int64_t chunkEndUs = chunk.ptsUs + chunkDurationUs;

        // Seeking lands on a packet boundary at or before the request, so the
        // first chunk usually begins early. Trim the lead-in rather than
        // returning audio from the wrong moment -- for lip-sync review a grain
        // that starts 40 ms early is simply the wrong sound.
        if (chunkEndUs <= startUs) {
            continue;
        }

        int64_t offsetBytes = 0;
        if (chunk.ptsUs < startUs) {
            offsetBytes = m_format.microsecondsToBytes(startUs - chunk.ptsUs);
            offsetBytes = std::min<int64_t>(offsetBytes, chunk.pcm.size());
        }

        if (rangeStartUs < 0) {
            rangeStartUs = chunk.ptsUs + m_format.bytesToMicroseconds(offsetBytes);
        }

        const int64_t available = chunk.pcm.size() - offsetBytes;
        const int64_t take = std::min<int64_t>(available, wantedBytes - pcm.size());
        if (take > 0) {
            pcm.append(chunk.pcm.constData() + offsetBytes, static_cast<qsizetype>(take));
        }
    }

    if (actualStartUs != nullptr) {
        *actualStartUs = rangeStartUs < 0 ? startUs : rangeStartUs;
    }
    return !pcm.isEmpty();
}

bool AudioSourceReader::scan(const std::function<void(const AudioChunk&)>& sink,
                             const CancelPredicate& isCancelled, QString* error)
{
    if (!m_open) {
        return false;
    }

    if (!seekToMicroseconds(0, error)) {
        return false;
    }

    while (true) {
        if (isCancelled && isCancelled()) {
            qCDebug(log::media) << "Audio scan cancelled";
            return false;
        }

        AudioChunk chunk;
        if (!readChunk(chunk, error)) {
            break;
        }
        if (sink) {
            sink(chunk);
        }
    }
    return true;
}

} // namespace atk::media
