#include "media/MediaDecoder.h"
#include "media/SequenceDecoder.h"
#include "timeline/Timecode.h"

#include <QCoreApplication>

#include "core/Logging.h"
#include "core/ParallelRows.h"
#include "media/FrameAudioRange.h"
#include "platform/VideoDevice.h"
#include "media/ffmpeg/FFmpegUtil.h"
#include "media/ffmpeg/VideoColorConversion.h"

#include <QFileInfo>
#include <QPainter>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QRgba64>

extern "C" {
#include <libavutil/dict.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <cmath>
#include <optional>

namespace atk::media {
namespace {

using namespace atk::media::ffmpeg;

/// The pixel format frames are converted to for display.
///
/// BGRA matches QImage::Format_RGB32 byte-for-byte on little-endian, so the
/// QImage can wrap the scaler's output with no further conversion.
constexpr AVPixelFormat kDisplayPixelFormat = AV_PIX_FMT_BGRA;

/// Interleaved signed 16-bit is universally accepted by audio devices and is
/// what AudioFormat::bytesPerSample = 2 describes.
constexpr AVSampleFormat kOutputSampleFormat = AV_SAMPLE_FMT_S16;

/// Guard against a runaway decode when a seek target can never be reached.
constexpr int kMaxDecodeStepsPerSeek = 4000;

/// How far back to retry when a seek lands after the requested frame.
constexpr int kSeekRetryAttempts = 4;

/// Caps on decoded-but-unclaimed output. Both streams come from one packet
/// sequence, so asking for video also produces audio; these bound how far one
/// may run ahead of the other before it is treated as a decode error rather
/// than growing without limit.
constexpr std::size_t kMaxPendingVideo = 256;
constexpr std::size_t kMaxPendingAudio = 512;

/// A container-reported frame count is only believed when it is plausible.
bool frameCountLooksTrustworthy(int64_t reported, int64_t estimated)
{
    if (reported <= 0) {
        return false;
    }
    if (estimated <= 0) {
        return true;
    }
    // Some muxers write a wildly wrong nb_frames. Accept it only when it agrees
    // with duration x rate to within 5%.
    const double ratio = static_cast<double>(reported) / static_cast<double>(estimated);
    return ratio > 0.95 && ratio < 1.05;
}

} // namespace

MediaDecoder::MediaDecoder() = default;

MediaDecoder::~MediaDecoder()
{
    close();
}

// ---------------------------------------------------------------------------
// Open / close
// ---------------------------------------------------------------------------

bool MediaDecoder::open(const QString& filePath, QString* error,
                        const ImageSourceOptions& still, VideoColorMode colorMode,
                        const QByteArray& expectedIdentity)
{
    close();
    m_videoColorMode = colorMode;
    if (!expectedIdentity.isEmpty() && (still.isSequence() || isStillImagePath(filePath))) {
        if (error) *error = ffmpeg::mediaChangedError(filePath);
        return false;
    }

    // A sequence path is a pattern ("shot.%04d.exr"), not a file, so it is
    // checked frame by frame inside openImageSequence() instead.
    if (still.isSequence()) {
        return openImageSequence(filePath, still, error);
    }

    const QFileInfo info(filePath);
    if (!info.exists()) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "File not found: %1").arg(filePath);
        }
        return false;
    }
    if (!info.isReadable()) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "File cannot be read (check permissions): %1").arg(filePath);
        }
        return false;
    }

    if (isStillImagePath(filePath)) {
        return openStillImage(filePath, still, error);
    }

    AVFormatContext* raw = nullptr;
    int result = m_input.open(raw, filePath, expectedIdentity);
    if (result < 0) {
        if (error) {
            *error = result == AVERROR_INPUT_CHANGED ? ffmpeg::mediaChangedError(filePath)
                : QCoreApplication::translate("MediaDecoder", "Could not open media: %1")
                      .arg(ffmpeg::errorString(result));
        }
        qCWarning(log::media).noquote()
            << ffmpeg::errorString("avformat_open_input", result) << filePath;
        return false;
    }
    m_format.reset(raw);

    result = avformat_find_stream_info(m_format.get(), nullptr);
    if (result < 0) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Could not read stream information: %1")
                         .arg(ffmpeg::errorString(result));
        }
        qCWarning(log::media).noquote()
            << ffmpeg::errorString("avformat_find_stream_info", result);
        close();
        return false;
    }

    m_metadata = MediaMetadata{};
    m_metadata.filePath = filePath;
    m_metadata.fileName = info.fileName();
    m_metadata.movieStamp = MovieStamp::read(info);
    if (const auto& file = m_input.file()) {
        m_metadata.fileIdentity = file->identity();
        m_metadata.fileHandle = file;
    }

    if (m_format->iformat != nullptr) {
        m_metadata.containerFormat = QString::fromUtf8(m_format->iformat->name);
        if (m_format->iformat->long_name != nullptr) {
            m_metadata.containerLongName = QString::fromUtf8(m_format->iformat->long_name);
        }
    }

    m_metadata.videoStreamIndex =
        av_find_best_stream(m_format.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    m_metadata.audioStreamIndex =
        av_find_best_stream(m_format.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);

    if (m_metadata.videoStreamIndex < 0 && m_metadata.audioStreamIndex < 0) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "The file contains no playable video or audio stream.");
        }
        close();
        return false;
    }

    if (m_metadata.videoStreamIndex >= 0 && !openVideoStream(error)) {
        close();
        return false;
    }

    // Audio is optional: a file with no usable audio track is still reviewable,
    // so a failure here degrades to video-only rather than refusing the file.
    if (m_metadata.audioStreamIndex >= 0 && !openAudioStream(nullptr)) {
        qCWarning(log::media) << "Audio stream could not be opened; continuing without audio";
        m_metadata.hasAudio = false;
        m_metadata.audioStreamIndex = -1;
        m_audioCodec.reset();
    }

    if (!m_metadata.hasVideo) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "The file has no video stream ATK Player can decode.");
        }
        close();
        return false;
    }

    readMetadata();

    m_packet = makePacket();
    m_frame = makeFrame();
    if (!m_packet || !m_frame) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Out of memory while preparing the decoder.");
        }
        close();
        return false;
    }

    m_open = true;
    resetStreamState();

    qCInfo(log::media).noquote()
        << "Opened" << m_metadata.fileName
        << "|" << m_metadata.containerFormat
        << "|" << m_metadata.videoCodecName
        << QStringLiteral("%1x%2").arg(m_metadata.resolution.width()).arg(m_metadata.resolution.height())
        << QStringLiteral("%1 fps").arg(m_metadata.frameRate.toDouble())
        << "| audio:" << (m_metadata.hasAudio ? m_metadata.audioCodecName : QStringLiteral("none"))
        << "| video stream" << m_metadata.videoStreamIndex
        << "| audio stream" << m_metadata.audioStreamIndex;

    return true;
}

bool MediaDecoder::openVideoStream(QString* error, bool forceSoftware)
{
    AVStream* stream = m_format->streams[m_metadata.videoStreamIndex];

    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (codec == nullptr) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "No decoder available for this video codec.");
        }
        return false;
    }

    m_videoCodec.reset(avcodec_alloc_context3(codec));
    if (!m_videoCodec) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Out of memory allocating the video decoder.");
        }
        return false;
    }

    int result = avcodec_parameters_to_context(m_videoCodec.get(), stream->codecpar);
    if (result < 0) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Could not configure the video decoder: %1")
                         .arg(ffmpeg::errorString(result));
        }
        return false;
    }

    // Let FFmpeg use the machine's cores for decoding; software decode of 1080p
    // on one thread does not keep up with real-time playback.
    const bool device = m_preferHardware && !forceSoftware
                     && platform::attachVideoDevice(m_videoCodec.get(), codec);
    m_videoCodec->thread_count = device ? 1 : 0;
    m_videoCodec->pkt_timebase = stream->time_base;

    result = avcodec_open2(m_videoCodec.get(), codec, nullptr);
    if (result < 0) {
        if (device) return openVideoStream(error, true);
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Could not open the video decoder: %1")
                         .arg(ffmpeg::errorString(result));
        }
        return false;
    }

    m_metadata.hasVideo = true;
    m_metadata.videoCodecName = QString::fromUtf8(codec->name);
    if (codec->long_name != nullptr) {
        m_metadata.videoCodecLongName = QString::fromUtf8(codec->long_name);
    }
    return true;
}

bool MediaDecoder::openAudioStream(QString* error)
{
    AVStream* stream = m_format->streams[m_metadata.audioStreamIndex];

    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (codec == nullptr) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "No decoder available for this audio codec.");
        }
        return false;
    }

    m_audioCodec.reset(avcodec_alloc_context3(codec));
    if (!m_audioCodec) {
        return false;
    }

    int result = avcodec_parameters_to_context(m_audioCodec.get(), stream->codecpar);
    if (result < 0) {
        return false;
    }
    m_audioCodec->pkt_timebase = stream->time_base;

    result = avcodec_open2(m_audioCodec.get(), codec, nullptr);
    if (result < 0) {
        return false;
    }

    m_metadata.hasAudio = true;
    m_metadata.audioCodecName = QString::fromUtf8(codec->name);
    if (codec->long_name != nullptr) {
        m_metadata.audioCodecLongName = QString::fromUtf8(codec->long_name);
    }
    return true;
}

void MediaDecoder::readMetadata()
{
    if (m_metadata.hasVideo) {
        AVStream* stream = m_format->streams[m_metadata.videoStreamIndex];

        const auto timecode = [](const AVDictionary* tags) {
            const auto* tag = av_dict_get(tags, "timecode", nullptr, 0);
            return tag ? QString::fromUtf8(tag->value).trimmed() : QString{};
        };
        m_metadata.startTimecode = timecode(stream->metadata);
        if (m_metadata.startTimecode.isEmpty()) m_metadata.startTimecode = timecode(m_format->metadata);
        for (unsigned i = 0; m_metadata.startTimecode.isEmpty() && i < m_format->nb_streams; ++i) {
            const auto* track = m_format->streams[i];
            if (track->codecpar->codec_type == AVMEDIA_TYPE_DATA)
                m_metadata.startTimecode = timecode(track->metadata);
        }

        m_metadata.resolution = QSize(m_videoCodec->width, m_videoCodec->height);
        m_metadata.videoTimeBase = { stream->time_base.num, stream->time_base.den };
        m_metadata.videoStartTime =
            stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;

        const char* pixelName = av_get_pix_fmt_name(m_videoCodec->pix_fmt);
        if (pixelName != nullptr) {
            m_metadata.pixelFormatName = QString::fromUtf8(pixelName);
        }

        if (m_videoCodec->sample_aspect_ratio.num > 0
            && m_videoCodec->sample_aspect_ratio.den > 0) {
            m_metadata.pixelAspectRatio =
                av_q2d(m_videoCodec->sample_aspect_ratio);
        }

        // av_guess_frame_rate combines the container's declared rate with the
        // codec's, which is what handles the many files that get one of the two
        // wrong.
        const AVRational guessed = av_guess_frame_rate(m_format.get(), stream, nullptr);
        if (ffmpeg::isValidRational(guessed)) {
            m_metadata.frameRate = { guessed.num, guessed.den };
            m_metadata.variableTimingHint = ffmpeg::isValidRational(stream->avg_frame_rate)
                && av_cmp_q(stream->avg_frame_rate, guessed) != 0;
        }

        // Display rotation, if the container carries one.
        for (int i = 0; i < stream->codecpar->nb_coded_side_data; ++i) {
            const AVPacketSideData& side = stream->codecpar->coded_side_data[i];
            if (side.type != AV_PKT_DATA_DISPLAYMATRIX || side.data == nullptr) {
                continue;
            }
            const double degrees =
                av_display_rotation_get(reinterpret_cast<const int32_t*>(side.data));
            if (!std::isnan(degrees)) {
                // av_display_rotation_get returns the rotation to undo, in
                // (-180, 180]. Normalise to a positive multiple of 90.
                int normalised = static_cast<int>(std::lround(-degrees)) % 360;
                if (normalised < 0) {
                    normalised += 360;
                }
                m_metadata.rotationDegrees = normalised;
            }
            break;
        }
    }

    if (m_metadata.hasAudio) {
        AVStream* stream = m_format->streams[m_metadata.audioStreamIndex];
        m_metadata.audioSampleRate = m_audioCodec->sample_rate;
        m_metadata.audioChannelCount = m_audioCodec->ch_layout.nb_channels;
        m_metadata.audioTimeBase = { stream->time_base.num, stream->time_base.den };
        m_metadata.audioStartTimeUs = stream->start_time == AV_NOPTS_VALUE
            ? 0 : ffmpeg::ptsToMicroseconds(stream->start_time, stream->time_base);

        char layout[128] = {};
        if (av_channel_layout_describe(&m_audioCodec->ch_layout, layout, sizeof(layout)) > 0) {
            m_metadata.audioChannelLayout = QString::fromUtf8(layout);
        }
    }

    // --- Duration ---------------------------------------------------------
    if (m_format->duration != AV_NOPTS_VALUE && m_format->duration > 0) {
        // AV_TIME_BASE is already microseconds.
        m_metadata.durationUs = m_format->duration;
    } else if (m_metadata.hasVideo) {
        AVStream* stream = m_format->streams[m_metadata.videoStreamIndex];
        if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0) {
            m_metadata.durationUs =
                ffmpeg::ptsToMicroseconds(stream->duration, stream->time_base);
        }
    }

    // --- Frame count ------------------------------------------------------
    //
    // Priority: a trustworthy container count, then duration x rate. Which one
    // was used is recorded so the UI can mark an estimate as such rather than
    // presenting a guess as fact.
    const int64_t estimated =
        (m_metadata.durationUs > 0 && m_metadata.frameRate.isValid())
            ? ffmpeg::microsecondsToFrameIndex(
                  m_metadata.durationUs,
                  AVRational{ m_metadata.frameRate.numerator, m_metadata.frameRate.denominator })
            : -1;

    int64_t reported = -1;
    if (m_metadata.hasVideo) {
        reported = m_format->streams[m_metadata.videoStreamIndex]->nb_frames;
    }

    if (frameCountLooksTrustworthy(reported, estimated)) {
        m_metadata.frameCount = reported;
        m_metadata.frameCountSource = FrameCountSource::StreamMetadata;
    } else if (estimated > 0) {
        m_metadata.frameCount = estimated;
        m_metadata.frameCountSource = FrameCountSource::EstimatedFromDuration;
    } else {
        m_metadata.frameCount = -1;
        m_metadata.frameCountSource = FrameCountSource::Unknown;
    }

    qCDebug(log::media).noquote()
        << "Frame count" << m_metadata.frameCount
        << "source" << static_cast<int>(m_metadata.frameCountSource)
        << "(container reported" << reported << ", estimate" << estimated << ")";
}

// ---------------------------------------------------------------------------
// Image sources: stills and sequences
// ---------------------------------------------------------------------------

namespace {

/// One picture decoded from one image file, plus what Media Information shows.
struct DecodedImage {
    QImage image;
    QString containerName;
    QString containerLongName;
    QString codecName;
    QString codecLongName;
    QString pixelFormatName;
    double pixelAspectRatio = 1.0;
};

/// Playback uses opaque RGB32. A reference image keeps its alpha channel
/// and has a separate pixel budget. Neither retains a decoder after reading.
bool decodeImageFile(const QString& filePath, DecodedImage& out, QString* error,
                     std::optional<qint64> referencePixelLimit = {})
{
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return false;
    };

    // image2 with pattern_type=none treats the name as exactly one file. Left to
    // auto-probing, image2's default pattern handling reads '%d'-style text as
    // a sequence pattern, so "shot_%03d.png" could open shot_001.png instead.
    const AVInputFormat* image2 = av_find_input_format("image2");
    if (image2 == nullptr) {
        return fail(QCoreApplication::translate("MediaDecoder", "This FFmpeg build cannot read images."));
    }
    AVDictionary* options = nullptr;
    av_dict_set(&options, "pattern_type", "none", 0);
    AVFormatContext* raw = nullptr;
    int result = avformat_open_input(&raw, filePath.toUtf8().constData(), image2, &options);
    av_dict_free(&options);
    if (result < 0) {
        qCWarning(log::media).noquote()
            << ffmpeg::errorString("avformat_open_input", result) << filePath;
        return fail(QCoreApplication::translate("MediaDecoder", "Could not open image: %1").arg(ffmpeg::errorString(result)));
    }
    FormatContextPtr format(raw);

    // For a reference, image2 already identifies the codec by extension.
    // Stream probing could decode the whole image before max_pixels is set.
    if (!referencePixelLimit) {
        result = avformat_find_stream_info(format.get(), nullptr);
        if (result < 0) {
            return fail(QCoreApplication::translate("MediaDecoder", "Could not read image information: %1")
                            .arg(ffmpeg::errorString(result)));
        }
    }
    const int streamIndex = av_find_best_stream(format.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (streamIndex < 0) {
        return fail(QCoreApplication::translate("MediaDecoder", "The image contains no picture ATK Player can decode."));
    }
    AVStream* stream = format->streams[streamIndex];
    const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (decoder == nullptr) {
        return fail(QCoreApplication::translate("MediaDecoder", "No decoder available for this image format."));
    }
    CodecContextPtr codec(avcodec_alloc_context3(decoder));
    if (!codec || avcodec_parameters_to_context(codec.get(), stream->codecpar) < 0) {
        return fail(QCoreApplication::translate("MediaDecoder", "Could not configure the image decoder."));
    }
    if (referencePixelLimit) codec->max_pixels = *referencePixelLimit;
    codec->thread_count = 0;
    codec->pkt_timebase = stream->time_base;
    if (decoder->id == AV_CODEC_ID_EXR) {
        // EXR is scene-linear. Shown as raw values it looks dark and clips, so
        // ask the decoder to encode it for an sRGB display. This is a display
        // transform only, not colour management.
        av_opt_set_int(codec.get(), "apply_trc", AVCOL_TRC_IEC61966_2_1, AV_OPT_SEARCH_CHILDREN);
    }
    result = avcodec_open2(codec.get(), decoder, nullptr);
    if (result < 0) {
        return fail(QCoreApplication::translate("MediaDecoder", "Could not open the image decoder: %1")
                        .arg(ffmpeg::errorString(result)));
    }

    PacketPtr packet = makePacket();
    FramePtr frame = makeFrame();
    if (!packet || !frame) {
        return fail(QCoreApplication::translate("MediaDecoder", "Out of memory while preparing the decoder."));
    }

    // Feed packets until the decoder yields its picture. An image is normally
    // one packet, but a decoder may want the flush before it releases output.
    bool flushed = false;
    int packetsRead = 0;
    while (true) {
        const int received = avcodec_receive_frame(codec.get(), frame.get());
        if (received == 0) break;
        if (received != AVERROR(EAGAIN) || flushed) {
            return fail(QCoreApplication::translate("MediaDecoder", "Could not decode image: %1")
                            .arg(ffmpeg::errorString(received == AVERROR(EAGAIN) ? AVERROR_EOF
                                                                                 : received)));
        }
        const int read = av_read_frame(format.get(), packet.get());
        if (read == AVERROR_EOF || ++packetsRead > kMaxDecodeStepsPerSeek) {
            avcodec_send_packet(codec.get(), nullptr);
            flushed = true;
            continue;
        }
        if (read < 0) {
            return fail(QCoreApplication::translate("MediaDecoder", "Error reading image: %1").arg(ffmpeg::errorString(read)));
        }
        PacketUnrefGuard guard(packet.get());
        if (packet->stream_index != streamIndex) continue;
        const int sent = avcodec_send_packet(codec.get(), packet.get());
        if (sent < 0 && sent != AVERROR(EAGAIN)) {
            return fail(QCoreApplication::translate("MediaDecoder", "Could not decode image: %1").arg(ffmpeg::errorString(sent)));
        }
    }

    const AVFrame* picture = frame.get();
    if (picture->width <= 0 || picture->height <= 0) {
        return fail(QCoreApplication::translate("MediaDecoder", "The image has no pixels."));
    }
    if (referencePixelLimit && qint64(picture->width) * picture->height > *referencePixelLimit) return false;
    const auto pixelFormat = static_cast<AVPixelFormat>(picture->format);
    const AVPixFmtDescriptor* descriptor = av_pix_fmt_desc_get(pixelFormat);
    const bool hasAlpha =
        descriptor != nullptr && (descriptor->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;

    SwsContextPtr scaler(sws_getContext(picture->width, picture->height, pixelFormat,
                                        picture->width, picture->height, kDisplayPixelFormat,
                                        SWS_BILINEAR, nullptr, nullptr, nullptr));
    // BGRA is QImage::Format_ARGB32 byte-for-byte on little-endian, so an
    // image with alpha keeps it meaningful until it is composited below.
    QImage converted(picture->width, picture->height,
                     hasAlpha ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    if (!scaler || converted.isNull()) {
        return fail(QCoreApplication::translate("MediaDecoder", "Out of memory converting the image."));
    }
    uint8_t* destinationData[4] = { converted.bits(), nullptr, nullptr, nullptr };
    int destinationStride[4] = { static_cast<int>(converted.bytesPerLine()), 0, 0, 0 };
    if (sws_scale(scaler.get(), picture->data, picture->linesize, 0, picture->height,
                  destinationData, destinationStride) <= 0) {
        return fail(QCoreApplication::translate("MediaDecoder", "Pixel format conversion produced no output."));
    }

    if (hasAlpha && !referencePixelLimit) {
        // Every frame the viewer, compositor and exporter handle is opaque
        // RGB32. Compositing over black matches the canvas export pads with.
        QImage opaque(converted.size(), QImage::Format_RGB32);
        opaque.fill(Qt::black);
        QPainter painter(&opaque);
        painter.drawImage(0, 0, converted);
        painter.end();
        out.image = std::move(opaque);
    } else {
        out.image = std::move(converted);
    }

    out.containerName = QString::fromUtf8(format->iformat->name);
    out.containerLongName = format->iformat->long_name != nullptr
        ? QString::fromUtf8(format->iformat->long_name) : QString();
    out.codecName = QString::fromUtf8(decoder->name);
    out.codecLongName = decoder->long_name != nullptr ? QString::fromUtf8(decoder->long_name)
                                                      : QString();
    if (const char* pixelName = av_get_pix_fmt_name(codec->pix_fmt)) {
        out.pixelFormatName = QString::fromUtf8(pixelName);
    }
    if (codec->sample_aspect_ratio.num > 0 && codec->sample_aspect_ratio.den > 0) {
        out.pixelAspectRatio = av_q2d(codec->sample_aspect_ratio);
    }
    return true;
}

} // namespace

QImage readStillImageWithAlpha(const QString& path, qint64 maxPixels)
{
    if (maxPixels <= 0 || !isStillImagePath(path)) return {};
    const QFileInfo file(path);
    if (!file.isAbsolute() || !file.isFile() || file.size() <= 0) return {};
    DecodedImage decoded;
    if (!decodeImageFile(file.absoluteFilePath(), decoded, nullptr, maxPixels)) return {};
    return decoded.image;
}

void MediaDecoder::fillImageMetadata(const QString& filePath, const DecodedImageInfo& info,
                                     const ImageSourceOptions& options, int64_t frameCount)
{
    m_metadata = MediaMetadata{};
    m_metadata.filePath = filePath;
    m_metadata.fileName = QFileInfo(filePath).fileName();
    m_metadata.containerFormat = info.containerName;
    m_metadata.containerLongName = info.containerLongName;
    m_metadata.hasVideo = true;
    m_metadata.videoStreamIndex = 0;
    m_metadata.videoCodecName = info.codecName;
    m_metadata.videoCodecLongName = info.codecLongName;
    m_metadata.pixelFormatName = info.pixelFormatName;
    m_metadata.pixelAspectRatio = info.pixelAspectRatio;
    m_metadata.resolution = info.size;

    // The extent is synthesized: a 1/rate time base makes ptsTicks equal the
    // frame index, so every timestamp-based mapping (A/B, export rebasing)
    // works on an image source exactly as it does on real video.
    m_metadata.frameRate = options.frameRate;
    m_metadata.videoTimeBase = { options.frameRate.denominator, options.frameRate.numerator };
    m_metadata.videoStartTime = 0;
    m_metadata.frameCount = frameCount;
    m_metadata.frameCountSource = FrameCountSource::Synthesized;
    m_metadata.durationUs = ffmpeg::frameIndexToMicroseconds(
        frameCount, AVRational{ options.frameRate.numerator, options.frameRate.denominator });
    m_metadata.hasAudio = false;
    m_metadata.audioStreamIndex = -1;
}

bool MediaDecoder::openStillImage(const QString& filePath, const ImageSourceOptions& still,
                                  QString* error)
{
    const ImageSourceOptions hold = still.normalized();
    DecodedImage decoded;
    if (!decodeImageFile(filePath, decoded, error)) {
        close();
        return false;
    }

    fillImageMetadata(filePath,
                      { decoded.containerName, decoded.containerLongName, decoded.codecName,
                        decoded.codecLongName, decoded.pixelFormatName,
                        decoded.pixelAspectRatio, decoded.image.size() },
                      hold, hold.holdFrames);
    m_metadata.isStillImage = true;

    m_imageMode = ImageMode::Still;
    m_heldImage = std::move(decoded.image);
    m_open = true;
    resetStreamState();

    qCInfo(log::media).noquote()
        << "Opened still" << m_metadata.fileName
        << "|" << m_metadata.videoCodecName
        << QStringLiteral("%1x%2").arg(m_metadata.resolution.width()).arg(m_metadata.resolution.height())
        << "| held" << m_metadata.frameCount << "frames at"
        << QStringLiteral("%1/%2").arg(hold.frameRate.numerator).arg(hold.frameRate.denominator);
    return true;
}

bool MediaDecoder::openImageSequence(const QString& pattern, const ImageSourceOptions& options,
                                     QString* error)
{
    const ImageSourceOptions sequence = options.normalized();
    if (!sequence.isSequence()) {
        if (error) *error = QCoreApplication::translate("MediaDecoder", "The image sequence frame range is invalid.");
        return false;
    }
    // A saved range has exact addresses already. Probes, thumbnails and
    // playback must not re-discover its siblings, including on a share.
    const bool direct = sequence.sequenceReference >= 0;
    const QList<int64_t> present = direct ? sequenceReferenceFrames(sequence)
        : presentSequenceFrames(pattern, sequence.sequenceFirst, sequence.sequenceLast);
    if (present.isEmpty()) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "No frames of the image sequence were found: %1")
                         .arg(sequenceDisplayName(pattern, sequence.sequenceFirst,
                                                  sequence.sequenceLast));
        }
        return false;
    }

    // The first frame that decodes describes the sequence (size, codec).
    DecodedImage decoded;
    QString decodeError;
    int64_t decodedFrame = -1;
    for (const int64_t frame : present) {
        if (decodeImageFile(sequenceFramePath(pattern, frame), decoded, &decodeError)) {
            decodedFrame = frame;
            break;
        }
    }
    if (decodedFrame < 0) {
        if (error) *error = decodeError;
        return false;
    }

    fillImageMetadata(pattern,
                      { decoded.containerName, decoded.containerLongName, decoded.codecName,
                        decoded.codecLongName, decoded.pixelFormatName,
                        decoded.pixelAspectRatio, decoded.image.size() },
                      sequence, sequence.sequenceLength());
    m_metadata.fileName =
        sequenceDisplayName(pattern, sequence.sequenceFirst, sequence.sequenceLast);
    m_metadata.isImageSequence = true;
    m_metadata.sequenceFirstFrame = sequence.sequenceFirst;
    m_metadata.sequenceMissingFrames = direct ? -1 : sequence.sequenceLength() - present.size();

    m_imageMode = ImageMode::Sequence;
    m_sequencePattern = pattern;
    m_sequenceFirst = sequence.sequenceFirst;
    m_directSequence = direct;
    if (direct) m_sequencePresent.push_back(decodedFrame);
    else m_sequencePresent.assign(present.cbegin(), present.cend());
    m_heldImage = std::move(decoded.image);
    m_heldSourceFrame = decodedFrame;
    m_open = true;
    resetStreamState();

    qCInfo(log::media).noquote()
        << "Opened image sequence" << m_metadata.fileName
        << "|" << m_metadata.videoCodecName
        << QStringLiteral("%1x%2").arg(m_metadata.resolution.width()).arg(m_metadata.resolution.height())
        << "|" << m_metadata.frameCount << "frames at"
        << QStringLiteral("%1/%2").arg(sequence.frameRate.numerator).arg(sequence.frameRate.denominator);
    return true;
}

bool MediaDecoder::openSequence(std::shared_ptr<const SequenceSource> source, QString* error)
{
    close();
    if (!source || source->edit.length() < 1 || !source->edit.rate().isValid() || source->size.isEmpty()) {
        if (error) *error = QCoreApplication::translate("MediaDecoder", "Invalid review sequence.");
        return false;
    }
    const auto& edit = source->edit;
    m_sequence = std::make_unique<SequenceDecoder>(source);
    DecodedImageInfo info;
    info.size = source->size;
    info.containerName = QStringLiteral("ATK");
    info.codecName = QStringLiteral("Sequence");
    info.pixelFormatName = QStringLiteral("rgb32");
    ImageSourceOptions options;
    options.frameRate = edit.rate();
    fillImageMetadata({}, info, options, edit.length());
    m_metadata.fileName = edit.name;
    m_metadata.startTimecode = timeline::timecode::fromFrame(edit.first, edit.rate());
    m_metadata.isReviewSequence = true;
    m_metadata.sequenceMix = edit.mix;
    QString audioError;
    if (m_sequence->configureAudio({48000, 2, 2}, &audioError)) {
        m_metadata.hasAudio = true;
        m_metadata.audioSampleRate = 48000;
        m_metadata.audioChannelCount = 2;
        m_metadata.audioTimeBase = {1, 48000};
        m_metadata.sequenceMixOffsetUs = m_sequence->audioOffsetUs();
        m_outputAudioFormat = {48000, 2, 2};
    }
    m_imageMode = ImageMode::Review;
    m_open = true;
    return true;
}

bool MediaDecoder::imageFrame(int64_t index, VideoFrame& out, QString* error, const CancelPredicate& cancel)
{
    if (m_sequence) return m_sequence->frame(index, out, cancel);
    if (m_imageMode == ImageMode::Sequence) {
        // A missing number holds the nearest earlier frame that exists (the
        // first one for leading gaps), so indices stay aligned with the DCC
        // scene instead of collapsing over the gap.
        const int64_t wanted = m_sequenceFirst + index;
        const auto it = std::upper_bound(m_sequencePresent.cbegin(), m_sequencePresent.cend(), wanted);
        int64_t source = it == m_sequencePresent.cbegin() ? m_sequencePresent.front() : *std::prev(it);
        if (m_directSequence && wanted != source) {
            // Seek directly, never walk a long gap. Sequential playback has
            // already cached the last available picture before each gap.
            const int64_t lower = std::max(m_sequenceFirst, wanted - 2);
            for (int64_t frame = wanted; frame >= lower && frame != source; --frame) {
                if (!mediaFileExists(sequenceFramePath(m_sequencePattern, frame))) continue;
                source = frame;
                m_sequencePresent.insert(it, frame);
                break;
            }
        }
        if (source != m_heldSourceFrame) {
            DecodedImage decoded;
            QString decodeError;
            if (decodeImageFile(sequenceFramePath(m_sequencePattern, source), decoded, &decodeError)) {
                m_heldImage = std::move(decoded.image);
                m_heldSourceFrame = source;
            } else if (m_heldImage.isNull()) {
                if (error) *error = decodeError;
                return false;
            } else {
                // A damaged or vanished frame holds the last good picture
                // rather than ending review of the whole sequence.
                qCWarning(log::media).noquote()
                    << "Holding previous picture for unreadable sequence frame" << source
                    << ":" << decodeError;
            }
        }
    }

    out = VideoFrame{};
    out.image = m_heldImage;
    out.width = m_heldImage.width();
    out.height = m_heldImage.height();
    out.frameIndex = index;
    out.ptsTicks = index;
    out.ptsUs = ffmpeg::frameIndexToMicroseconds(
        index, AVRational{ m_metadata.frameRate.numerator, m_metadata.frameRate.denominator });
    return true;
}

void MediaDecoder::setVideoColorMode(VideoColorMode mode)
{
    if (m_videoColorMode == mode) return;
    m_videoColorMode = mode;
    // Audio look-ahead can already have converted pictures with the old
    // matrix. The worker requests the current picture again after a change.
    m_pendingVideo.clear();
}

void MediaDecoder::close()
{
    m_sequence.reset();
    // Reverse acquisition order. The RAII types do the actual freeing; this
    // just makes the ordering explicit and drops the buffered output.
    m_pendingVideo.clear();
    m_pendingAudio.clear();

    m_frame.reset();
    m_packet.reset();
    m_resampler.reset();
    m_scaler.reset();
    m_chromaScaler.reset();
    m_fullChroma.reset();
    m_unpacker.reset();
    m_planar.reset();
    m_audioCodec.reset();
    m_videoCodec.reset();
    m_format.reset();
    m_input.close();

    m_metadata = MediaMetadata{};
    m_outputAudioFormat = AudioFormat{};
    m_imageMode = ImageMode::None;
    m_heldImage = QImage{};
    m_heldSourceFrame = -1;
    m_sequencePattern.clear();
    m_sequenceFirst = 0;
    m_sequencePresent.clear();
    m_directSequence = false;
    m_open = false;
    resetStreamState();
}

void MediaDecoder::resetStreamState()
{
    m_nextVideoFrameIndex = 0;
    m_lastKeyframeIndex = -1;
    m_keyframeInterval = 0;
    m_seekOperationCount = 0;
    m_nextAudioPtsUs = 0;
    m_demuxEof = false;
    m_videoEof = false;
    m_audioEof = false;
    m_draining = false;
}

// ---------------------------------------------------------------------------
// Packet pump
// ---------------------------------------------------------------------------

DecodeStatus MediaDecoder::pump(QString* error)
{
    if (!m_open) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "No media is open.");
        }
        return DecodeStatus::Error;
    }

    if (m_demuxEof) {
        return drain(error);
    }

    const int result = av_read_frame(m_format.get(), m_packet.get());
    if (result == AVERROR_EOF) {
        m_demuxEof = true;
        // Tell both codecs no more packets are coming so they release whatever
        // they have buffered; B-frame reordering means the last frames only
        // appear during this flush.
        if (m_videoCodec) {
            avcodec_send_packet(m_videoCodec.get(), nullptr);
        }
        if (m_audioCodec) {
            avcodec_send_packet(m_audioCodec.get(), nullptr);
        }
        m_draining = true;
        return drain(error);
    }
    if (result < 0) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Error reading media: %1").arg(ffmpeg::errorString(result));
        }
        qCWarning(log::media).noquote() << ffmpeg::errorString("av_read_frame", result);
        return DecodeStatus::Error;
    }

    // Release the packet payload however this scope exits.
    PacketUnrefGuard guard(m_packet.get());

    AVCodecContext* target = nullptr;
    bool isVideo = false;
    if (m_videoCodec && m_packet->stream_index == m_metadata.videoStreamIndex) {
        target = m_videoCodec.get();
        isVideo = true;
    } else if (!m_counting && m_audioCodec && m_packet->stream_index == m_metadata.audioStreamIndex) {
        target = m_audioCodec.get();
    } else {
        // A stream we do not consume (subtitles, data). Skipping is normal.
        return DecodeStatus::Ok;
    }

    int sendResult = avcodec_send_packet(target, m_packet.get());
    if (sendResult < 0 && sendResult != AVERROR(EAGAIN)) {
        // A damaged packet is not fatal: log it and keep going, so one bad
        // frame does not end playback of an otherwise usable file.
        qCDebug(log::media).noquote()
            << ffmpeg::errorString("avcodec_send_packet", sendResult);
        return DecodeStatus::Ok;
    }

    while (true) {
        const int receiveResult = avcodec_receive_frame(target, m_frame.get());
        if (receiveResult == AVERROR(EAGAIN) || receiveResult == AVERROR_EOF) {
            break;
        }
        if (receiveResult < 0) {
            if (error) {
                *error = QCoreApplication::translate("MediaDecoder", "Decoding failed: %1")
                             .arg(ffmpeg::errorString(receiveResult));
            }
            return DecodeStatus::Error;
        }

        if (isVideo) {
            VideoFrame frame;
            if (!convertVideoFrame(m_frame.get(), frame, error)) {
                av_frame_unref(m_frame.get());
                return DecodeStatus::Error;
            }
            m_pendingVideo.push_back(std::move(frame));
        } else {
            convertAudioFrame(m_frame.get(), error);
        }
        av_frame_unref(m_frame.get());
    }

    if (m_pendingVideo.size() > kMaxPendingVideo || m_pendingAudio.size() > kMaxPendingAudio) {
        // One stream has run far ahead of the other, which means the caller is
        // not consuming both. Refusing here keeps memory bounded instead of
        // letting the queues grow until the process dies.
        // Trim from the BACK, never the front.
        //
        // The front of these queues holds the frames closest to being
        // presented; discarding those is directly visible as a skip. The newest
        // decoded output is the furthest from being needed, so dropping it
        // costs only a re-decode if the playhead ever gets that far.
        qCWarning(log::media)
            << "Decoder output queues exceeded their bound; trimming newest output";
        while (m_pendingVideo.size() > kMaxPendingVideo) {
            m_pendingVideo.pop_back();
        }
        while (m_pendingAudio.size() > kMaxPendingAudio) {
            m_pendingAudio.pop_back();
        }
    }

    return DecodeStatus::Ok;
}

DecodeStatus MediaDecoder::drain(QString* error)
{
    bool produced = false;

    if (m_videoCodec && !m_videoEof) {
        while (true) {
            const int result = avcodec_receive_frame(m_videoCodec.get(), m_frame.get());
            if (result == AVERROR_EOF) {
                m_videoEof = true;
                break;
            }
            if (result == AVERROR(EAGAIN)) {
                break;
            }
            if (result < 0) {
                if (error) {
                    *error = QCoreApplication::translate("MediaDecoder", "Decoding failed while draining: %1")
                                 .arg(ffmpeg::errorString(result));
                }
                return DecodeStatus::Error;
            }
            VideoFrame frame;
            if (!convertVideoFrame(m_frame.get(), frame, error)) {
                av_frame_unref(m_frame.get());
                return DecodeStatus::Error;
            }
            m_pendingVideo.push_back(std::move(frame));
            produced = true;
            av_frame_unref(m_frame.get());
        }
    }

    if (m_audioCodec && !m_audioEof) {
        while (true) {
            const int result = avcodec_receive_frame(m_audioCodec.get(), m_frame.get());
            if (result == AVERROR_EOF) {
                m_audioEof = true;
                break;
            }
            if (result == AVERROR(EAGAIN)) {
                break;
            }
            if (result < 0) {
                break;
            }
            if (convertAudioFrame(m_frame.get(), error)) {
                produced = true;
            }
            av_frame_unref(m_frame.get());
        }
    }

    if (produced) {
        return DecodeStatus::Ok;
    }
    if (m_videoCodec) {
        m_videoEof = true;
    }
    if (m_audioCodec) {
        m_audioEof = true;
    }
    return DecodeStatus::EndOfFile;
}

// ---------------------------------------------------------------------------
// Conversion
// ---------------------------------------------------------------------------

int64_t MediaDecoder::frameIndexForTimestamp(int64_t pts) const
{
    const AVRational rate{ m_metadata.frameRate.numerator, m_metadata.frameRate.denominator };
    const AVRational timeBase{ m_metadata.videoTimeBase.numerator,
                               m_metadata.videoTimeBase.denominator };
    const auto& stamps = m_metadata.presentationTicks;
    if (!stamps.isEmpty()) {
        const auto found = std::lower_bound(stamps.cbegin(), stamps.cend(), pts);
        if (found != stamps.cend() && *found == pts) return found - stamps.cbegin();
    }
    return ffmpeg::ptsToFrameIndex(pts, rate, timeBase, m_metadata.videoStartTime);
}

namespace {

// One reusable buffer per conversion stage on the owning decoder thread.
const AVFrame* planarPixels(const AVFrame* source, AVPixelFormat output, int flags,
                            ffmpeg::SwsContextPtr& scaler, ffmpeg::FramePtr& buffer)
{
    const auto input = static_cast<AVPixelFormat>(source->format);
    if (output == input) return source;
    const int width = source->width, height = source->height;
    scaler.reset(sws_getCachedContext(scaler.release(), width, height, input,
                                      width, height, output, flags, nullptr, nullptr, nullptr));
    if (!scaler) return nullptr;
    if (!buffer || buffer->width != width || buffer->height != height || buffer->format != output) {
        auto frame = ffmpeg::makeFrame();
        if (!frame) return nullptr;
        frame->format = output;
        frame->width = width;
        frame->height = height;
        if (av_frame_get_buffer(frame.get(), 32) < 0) return nullptr;
        buffer = std::move(frame);
    }
    const auto rows = sws_scale(scaler.get(), source->data, source->linesize,
                                0, height, buffer->data, buffer->linesize);
    return rows == height ? buffer.get() : nullptr;
}

AVPixelFormat fullChromaFormat(int depth)
{
    switch (depth) {
    case 9: return AV_PIX_FMT_YUV444P9;
    case 10: return AV_PIX_FMT_YUV444P10;
    case 12: return AV_PIX_FMT_YUV444P12;
    case 14: return AV_PIX_FMT_YUV444P14;
    case 16: return AV_PIX_FMT_YUV444P16;
    default: return AV_PIX_FMT_NONE;
    }
}

} // namespace

QImage MediaDecoder::precisionPicture(const AVFrame* pixels, const VideoColor& color)
{
    if (color.matrix != VideoMatrix::Bt709 && color.matrix != VideoMatrix::Bt601) return {};
    const auto* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(pixels->format));
    if (!desc) return {};
    const int depth = desc->comp[0].depth;
    const auto format = fullChromaFormat(depth);
    if (format == AV_PIX_FMT_NONE) return {};
    // Keep the decoded depth while expanding subsampled chroma. A native
    // planar 4:4:4 picture can be used directly, including all 12 ProRes bits.
    const auto* src = planarPixels(pixels, format, SWS_BILINEAR, m_chromaScaler, m_fullChroma);
    if (!src) return {};
    QImage result(src->width, src->height, QImage::Format_RGBX64);
    if (result.isNull()) return {};

    // Some libswscale RGBA64 paths map limited white to 255 << 8. Normalize
    // against the signal endpoints explicitly so white reaches 65535 and
    // clipping happens only after combining luma with signed chroma.
    const float kr = color.matrix == VideoMatrix::Bt709 ? 0.2126f : 0.299f;
    const float kb = color.matrix == VideoMatrix::Bt709 ? 0.0722f : 0.114f;
    const float kg = 1.f - kr - kb;
    const int step = 1 << (depth - 8);
    const int maxCode = (1 << depth) - 1;
    const int black = color.fullRange ? 0 : 16 * step;
    const int neutral = 128 * step;
    const float yScale = 65535.f / (color.fullRange ? maxCode : 219 * step);
    const float cScale = 65535.f / (color.fullRange ? maxCode : 224 * step);
    const float rv = 2.f * (1.f - kr) * cScale, bu = 2.f * (1.f - kb) * cScale;
    const float gu = -bu * kb / kg, gv = -rv * kr / kg;
    const auto code = [](float v) { return quint16(std::clamp(v + .5f, 0.f, 65535.f)); };
    // Capture only the finished planes and writable pixels. All FFmpeg
    // operations, including the next decode, stay on the decoder thread.
    auto* data = result.bits();
    const auto stride = result.bytesPerLine();
    const int width = src->width;
    const auto plane = [src](int i) {
        return [base = src->data[i], pitch = qsizetype(src->linesize[i])](int row) {
            return reinterpret_cast<const quint16*>(base + row * pitch);
        };
    };
    const auto lumaRow = plane(0), cbRow = plane(1), crRow = plane(2);
    parallelRows(result.rect(), [&](int from, int until) {
        for (int row = from; row < until; ++row) {
            const auto* y = lumaRow(row);
            const auto* u = cbRow(row);
            const auto* v = crRow(row);
            auto* dst = reinterpret_cast<QRgba64*>(data + row * stride);
            for (int x = 0; x < width; ++x) {
                const float luma = (y[x] - black) * yScale;
                const float cb = float(u[x] - neutral), cr = float(v[x] - neutral);
                dst[x] = QRgba64::fromRgba64(code(luma + rv * cr), code(luma + gu * cb + gv * cr),
                                             code(luma + bu * cb), 65535);
            }
        }
    }, 8);
    return result;
}

bool MediaDecoder::convertVideoFrame(const AVFrame* source, VideoFrame& out, QString* error)
{
    const int width = source->width;
    const int height = source->height;
    if (width <= 0 || height <= 0) {
        return false;
    }

    // best_effort_timestamp is what makes display order correct: it accounts for
    // reordering, so B-frames land at their presentation position rather than
    // the order they arrived in.
    int64_t pts = source->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE) {
        pts = source->pts;
    }

    const AVRational timeBase{ m_metadata.videoTimeBase.numerator,
                               m_metadata.videoTimeBase.denominator };

    out.width = width;
    out.height = height;
    out.ptsTicks = pts;
    out.durationTicks = source->duration;

    if (pts == AV_NOPTS_VALUE) {
        // No usable timestamp: fall back to sequential numbering so the file
        // still plays, and derive the time from the index instead.
        out.frameIndex = m_nextVideoFrameIndex;
        out.ptsUs = ffmpeg::frameIndexToMicroseconds(
            out.frameIndex,
            AVRational{ m_metadata.frameRate.numerator, m_metadata.frameRate.denominator });
    } else {
        out.frameIndex = frameIndexForTimestamp(pts);
        out.ptsUs = ffmpeg::ptsToMicroseconds(pts - m_metadata.videoStartTime, timeBase);
    }

    // Learn the keyframe spacing, for frameAtIndex's forward window.
#ifdef AV_FRAME_FLAG_KEY
    const bool keyframe = (source->flags & AV_FRAME_FLAG_KEY) != 0;
#else
    const bool keyframe = source->key_frame != 0;
#endif
    if (m_lastKeyframeIndex >= 0 && out.frameIndex > m_lastKeyframeIndex)
        m_keyframeInterval = std::max(m_keyframeInterval, out.frameIndex - m_lastKeyframeIndex);
    if (keyframe) m_lastKeyframeIndex = out.frameIndex;

    const auto& ticks = m_metadata.presentationTicks;
    if (out.frameIndex >= 0 && out.frameIndex + 1 < ticks.size()
        && ticks.at(out.frameIndex) == pts) {
        out.durationTicks = ticks.at(out.frameIndex + 1) - pts;
        out.hasNextTimestamp = true;
    }
    if (m_counting || (m_convertFrom > 0 && out.frameIndex < m_convertFrom)) {
        m_nextVideoFrameIndex = out.frameIndex + 1;
        return true;
    }

    // The widget always receives a normal display image. Keep the device and
    // the download on the decoder thread and preserve the original timestamps.
    auto downloaded = ffmpeg::FramePtr{};
    const auto* pixels = source;
    if (source->hw_frames_ctx) {
        downloaded = ffmpeg::makeFrame();
        if (!downloaded || av_hwframe_transfer_data(downloaded.get(), source, 0) < 0) {
            if (error) *error = QCoreApplication::translate("MediaDecoder", "Could not transfer the decoded video frame.");
            return false;
        }
        // Match CPU rounding by unpacking D3D11 interleaved chroma without
        // changing depth or range before either RGB conversion.
        auto planar = static_cast<AVPixelFormat>(downloaded->format);
        if (planar == AV_PIX_FMT_NV12) planar = AV_PIX_FMT_YUV420P;
        else if (planar == AV_PIX_FMT_P010LE) planar = AV_PIX_FMT_YUV420P10LE;
        pixels = planarPixels(downloaded.get(), planar, SWS_POINT, m_unpacker, m_planar);
        if (!pixels) {
            if (error) *error = QCoreApplication::translate("MediaDecoder", "Could not unpack the decoded video frame.");
            return false;
        }
        const auto* frames = reinterpret_cast<const AVHWFramesContext*>(source->hw_frames_ctx->data);
        out.hardwareDecoder = QString::fromLatin1(av_hwdevice_get_type_name(frames->device_ctx->type));
    }

    // sws_getCachedContext reuses the existing scaler whenever the parameters
    // are unchanged, which is every frame of a normal file.
    m_scaler.reset(sws_getCachedContext(
        m_scaler.release(),
        width, height, static_cast<AVPixelFormat>(pixels->format),
        width, height, kDisplayPixelFormat,
        SWS_BILINEAR, nullptr, nullptr, nullptr));

    const auto* stream = m_format->streams[m_metadata.videoStreamIndex]->codecpar;
    out.videoColor = ffmpeg::resolveVideoColor(
        m_videoColorMode, static_cast<AVPixelFormat>(pixels->format), width, height,
        source->colorspace, source->color_range, stream->color_space, stream->color_range);
    out.reviewSignal = ffmpeg::reviewSignal(
        source->color_primaries == AVCOL_PRI_UNSPECIFIED ? stream->color_primaries : source->color_primaries,
        source->color_trc == AVCOL_TRC_UNSPECIFIED ? stream->color_trc : source->color_trc,
        source->colorspace == AVCOL_SPC_UNSPECIFIED ? stream->color_space : source->colorspace);
    if (!m_scaler || !ffmpeg::configureVideoToRgb(m_scaler.get(), out.videoColor)) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Could not create the pixel format converter.");
        }
        return false;
    }

    QImage image(width, height, QImage::Format_RGB32);
    if (image.isNull()) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Out of memory allocating a video frame.");
        }
        return false;
    }

    uint8_t* destinationData[4] = { image.bits(), nullptr, nullptr, nullptr };
    int destinationStride[4] = { static_cast<int>(image.bytesPerLine()), 0, 0, 0 };

    const int converted = sws_scale(m_scaler.get(), pixels->data, pixels->linesize,
                                    0, height, destinationData, destinationStride);
    if (converted <= 0) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Pixel format conversion produced no output.");
        }
        return false;
    }

    out.image = std::move(image);
    if (m_precisionDecoding && out.reviewSignal != ReviewSignal::Unsupported)
        out.preciseImage = precisionPicture(pixels, out.videoColor);
    // A failed device download must retry this picture, including at EOF.
    m_nextVideoFrameIndex = out.frameIndex + 1;
    return true;
}

bool MediaDecoder::convertAudioFrame(const AVFrame* source, QString* error)
{
    if (!m_resampler || !m_outputAudioFormat.isValid()) {
        // Audio output has not been configured; nothing to convert into.
        return false;
    }

    // Allow for the resampler holding samples back between calls.
    const int64_t delay = swr_get_delay(m_resampler.get(), m_audioCodec->sample_rate);
    const int64_t maxOutSamples = av_rescale_rnd(delay + source->nb_samples,
                                                 m_outputAudioFormat.sampleRate,
                                                 m_audioCodec->sample_rate,
                                                 AV_ROUND_UP);
    if (maxOutSamples <= 0) {
        return false;
    }

    QByteArray pcm(static_cast<qsizetype>(maxOutSamples * m_outputAudioFormat.bytesPerFrame()),
                   Qt::Uninitialized);

    auto* destination = reinterpret_cast<uint8_t*>(pcm.data());
    const int produced = swr_convert(m_resampler.get(), &destination,
                                     static_cast<int>(maxOutSamples),
                                     const_cast<const uint8_t**>(source->data),
                                     source->nb_samples);
    if (produced < 0) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Audio resampling failed: %1")
                         .arg(ffmpeg::errorString(produced));
        }
        return false;
    }
    if (produced == 0) {
        return false;
    }

    pcm.resize(static_cast<qsizetype>(produced) * m_outputAudioFormat.bytesPerFrame());

    int64_t pts = source->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE) {
        pts = source->pts;
    }

    AudioChunk chunk;
    if (pts == AV_NOPTS_VALUE) {
        chunk.ptsUs = m_nextAudioPtsUs;
    } else {
        AVStream* stream = m_format->streams[m_metadata.audioStreamIndex];
        const int64_t startTime =
            stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
        chunk.ptsUs = ffmpeg::ptsToMicroseconds(pts - startTime, stream->time_base);
    }
    chunk.pcm = std::move(pcm);

    m_nextAudioPtsUs = chunk.ptsUs + m_outputAudioFormat.bytesToMicroseconds(chunk.pcm.size());
    m_pendingAudio.push_back(std::move(chunk));
    return true;
}

// ---------------------------------------------------------------------------
// Audio configuration
// ---------------------------------------------------------------------------

bool MediaDecoder::configureAudioOutput(const AudioFormat& format, QString* error)
{
    if (m_sequence) {
        if (!m_sequence->configureAudio(format, error)) return false;
        m_outputAudioFormat = format;
        return true;
    }
    if (!m_open || !m_metadata.hasAudio || !m_audioCodec) {
        return false;
    }
    if (!format.isValid()) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Invalid audio output format requested.");
        }
        return false;
    }

    AVChannelLayout outLayout{};
    av_channel_layout_default(&outLayout, format.channelCount);

    SwrContext* raw = nullptr;
    const int result = swr_alloc_set_opts2(
        &raw,
        &outLayout, kOutputSampleFormat, format.sampleRate,
        &m_audioCodec->ch_layout, m_audioCodec->sample_fmt, m_audioCodec->sample_rate,
        0, nullptr);

    av_channel_layout_uninit(&outLayout);

    if (result < 0 || raw == nullptr) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Could not create the audio resampler: %1")
                         .arg(ffmpeg::errorString(result));
        }
        return false;
    }
    m_resampler.reset(raw);

    const int initResult = swr_init(m_resampler.get());
    if (initResult < 0) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Could not initialise the audio resampler: %1")
                         .arg(ffmpeg::errorString(initResult));
        }
        m_resampler.reset();
        return false;
    }

    m_outputAudioFormat = format;

    qCInfo(log::media).noquote()
        << "Audio resampling" << m_metadata.audioSampleRate << "Hz"
        << m_metadata.audioChannelCount << "ch ->"
        << format.sampleRate << "Hz" << format.channelCount << "ch s16";

    return true;
}

// ---------------------------------------------------------------------------
// Frame access
// ---------------------------------------------------------------------------

bool MediaDecoder::restartInSoftware(int64_t index, QString* error)
{
    if (!m_videoCodec || !m_videoCodec->hw_device_ctx) return false;
    qCWarning(log::media) << "Retrying video decode in software at frame" << index;
    av_frame_unref(m_frame.get());
    if (!openVideoStream(error, true) || !seekToFrameIndex(index, error)) return false;
    if (error) error->clear();
    return true;
}

DecodeStatus MediaDecoder::nextVideoFrame(VideoFrame& out, QString* error)
{
    if (!m_open) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "No media is open.");
        }
        return DecodeStatus::Error;
    }

    if (isImageSource()) {
        if (m_nextVideoFrameIndex >= m_metadata.frameCount) {
            return DecodeStatus::EndOfFile;
        }
        if (!imageFrame(m_nextVideoFrameIndex, out, error)) {
            return DecodeStatus::Error;
        }
        ++m_nextVideoFrameIndex;
        return DecodeStatus::Ok;
    }

    int steps = 0;
    int64_t recoveryIndex = -1;
    while (m_pendingVideo.empty()) {
        if (m_videoEof) {
            return DecodeStatus::EndOfFile;
        }
        if (++steps > kMaxDecodeStepsPerSeek) {
            if (error) {
                *error = QCoreApplication::translate("MediaDecoder", "Decoder produced no video frame within the step limit.");
            }
            return DecodeStatus::Error;
        }
        const DecodeStatus status = pump(error);
        if (status == DecodeStatus::Error
            || (status == DecodeStatus::EndOfFile && m_pendingVideo.empty() && m_nextVideoFrameIndex == 0)) {
            recoveryIndex = m_nextVideoFrameIndex;
            if (!restartInSoftware(recoveryIndex, error)) return status;
            continue;
        }
        while (!m_pendingVideo.empty() && m_pendingVideo.front().frameIndex < recoveryIndex)
            m_pendingVideo.pop_front();
        if (status == DecodeStatus::EndOfFile && m_pendingVideo.empty()) {
            return DecodeStatus::EndOfFile;
        }
    }

    out = std::move(m_pendingVideo.front());
    m_pendingVideo.pop_front();
    return DecodeStatus::Ok;
}

DecodeStatus MediaDecoder::nextAudioChunk(AudioChunk& out, QString* error)
{
    if (m_sequence) return m_sequence->audioChunk(out, error) ? DecodeStatus::Ok : DecodeStatus::EndOfFile;
    if (!m_open || !m_metadata.hasAudio) {
        return DecodeStatus::EndOfFile;
    }

    int steps = 0;
    while (m_pendingAudio.empty()) {
        if (m_audioEof) {
            return DecodeStatus::EndOfFile;
        }
        if (++steps > kMaxDecodeStepsPerSeek) {
            return DecodeStatus::EndOfFile;
        }
        const DecodeStatus status = pump(error);
        if (status == DecodeStatus::Error) {
            return status;
        }
        if (status == DecodeStatus::EndOfFile && m_pendingAudio.empty()) {
            return DecodeStatus::EndOfFile;
        }
    }

    out = std::move(m_pendingAudio.front());
    m_pendingAudio.pop_front();
    return DecodeStatus::Ok;
}

// ---------------------------------------------------------------------------
// Seeking
// ---------------------------------------------------------------------------

bool MediaDecoder::seekToFrameIndex(int64_t index, QString* error)
{
    if (!m_open || !m_metadata.hasVideo) {
        return false;
    }

    const int64_t target = std::max<int64_t>(index, 0);

    if (isImageSource()) {
        // No demuxer is involved: positioning an image source is choosing an index.
        m_nextVideoFrameIndex = std::min(target, m_metadata.frameCount);
        return true;
    }

    const AVRational rate{ m_metadata.frameRate.numerator, m_metadata.frameRate.denominator };
    const AVRational timeBase{ m_metadata.videoTimeBase.numerator,
                               m_metadata.videoTimeBase.denominator };

    const int64_t targetPts = target < m_metadata.presentationTicks.size()
        ? m_metadata.presentationTicks.at(target)
        : ffmpeg::frameIndexToPts(target, rate, timeBase, m_metadata.videoStartTime);

    // AVSEEK_FLAG_BACKWARD asks for the keyframe at or before the target, which
    // is what allows decoding forward to land on the exact frame. Seeking
    // forward would overshoot and make the requested frame unreachable.
    const bool jointStart = target == 0 && m_outputAudioFormat.isValid()
        && m_metadata.audioStartTimeUs == 0 && m_metadata.videoStartTime == 0;
    const int result = ffmpeg::seekBackward(m_format.get(), m_metadata.videoStreamIndex,
                                             targetPts, jointStart ? m_metadata.audioStreamIndex : -1);
    if (result < 0) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "Seek failed: %1").arg(ffmpeg::errorString(result));
        }
        qCWarning(log::media).noquote() << ffmpeg::errorString("av_seek_frame", result);
        return false;
    }
    ++m_seekOperationCount;

    // Buffered decoder state belongs to the old position and would otherwise be
    // presented as if it belonged to the new one.
    if (m_videoCodec) {
        avcodec_flush_buffers(m_videoCodec.get());
    }
    if (m_audioCodec) {
        avcodec_flush_buffers(m_audioCodec.get());
    }
    if (m_resampler) {
        // Drop samples the resampler is holding from before the seek.
        swr_init(m_resampler.get());
    }

    m_pendingVideo.clear();
    m_pendingAudio.clear();

    m_demuxEof = false;
    m_videoEof = false;
    m_audioEof = false;
    m_draining = false;
    m_nextVideoFrameIndex = target;
    m_lastKeyframeIndex = -1; // decoding restarts at a keyframe; the gap since the old one means nothing
    m_nextAudioPtsUs = ffmpeg::ptsToMicroseconds(targetPts - m_metadata.videoStartTime, timeBase);

    qCDebug(log::media) << "Seek to frame" << target << "pts" << targetPts;
    return true;
}

bool MediaDecoder::prepareAudioPlayback(int64_t index, VideoFrame& positioned, QString* error,
                                        const CancelPredicate& isCancelled)
{
    if (m_sequence) {
        if (!m_sequence->startAudio(index, error)) return false;
        if (positioned.frameIndex != index && !frameAtIndex(index, positioned, error, isCancelled)) return false;
        m_nextVideoFrameIndex = index + 1;
        return true;
    }
    // AAC needs the previous transform block for overlap. A video seek can
    // land exactly on the picture and still lack that block (e.g. intra MOV).
    const int64_t overlapUs = m_audioCodec && m_audioCodec->codec_id == AV_CODEC_ID_AAC
        && m_audioCodec->sample_rate > 0
        ? ffmpeg::ptsToMicroseconds(m_audioCodec->frame_size > 0 ? m_audioCodec->frame_size : 1024,
                                    {1, m_audioCodec->sample_rate}) : 0;
    if (positioned.frameIndex == index) {
        // At frame zero the initial seek has already restored codec priming.
        const int64_t neededUs = positioned.ptsUs + primaryAudioOffsetUs(m_metadata) - overlapUs;
        if (index == 0 || (!m_pendingAudio.empty() && m_pendingAudio.size() < kMaxPendingAudio
                           && m_pendingAudio.front().ptsUs <= neededUs)) {
            return true;
        }
    }

    // Seek before the packet that straddles the boundary, then decode to
    // the actual picture. Only Play pays this cost, never a scrub request.
    int64_t seekFrame = std::max<int64_t>(0, index - 1);
    const auto& ticks = m_metadata.presentationTicks;
    if (overlapUs > 0 && index > 0 && index < ticks.size()) {
        const auto base = m_metadata.videoTimeBase;
        while (seekFrame > 0 && ffmpeg::ptsToMicroseconds(ticks.at(index) - ticks.at(seekFrame),
                {base.numerator, base.denominator}) < overlapUs) {
            --seekFrame;
        }
    } else if (overlapUs > 0 && m_metadata.frameRate.isValid()) {
        const auto rate = m_metadata.frameRate;
        const auto frames = av_rescale_q_rnd(overlapUs, {1, 1'000'000},
                                              {rate.denominator, rate.numerator}, AV_ROUND_UP);
        seekFrame = std::max<int64_t>(0, index - frames);
    }
    return decodeToFrame(index, seekFrame, positioned, error, isCancelled, nullptr);
}

bool MediaDecoder::cancelled(const CancelPredicate& isCancelled)
{
    return static_cast<bool>(isCancelled) && isCancelled();
}

bool MediaDecoder::frameAtIndex(int64_t index, VideoFrame& out, QString* error,
                                const CancelPredicate& isCancelled,
                                std::vector<VideoFrame>* preceding)
{
    return decodeToFrame(index, std::nullopt, out, error, isCancelled, preceding);
}

bool MediaDecoder::decodeToFrame(int64_t index, std::optional<int64_t> seekFrom,
                                 VideoFrame& out, QString* error,
                                 const CancelPredicate& isCancelled,
                                 std::vector<VideoFrame>* preceding)
{
    if (!m_open || !m_metadata.hasVideo) {
        if (error) {
            *error = QCoreApplication::translate("MediaDecoder", "No media is open.");
        }
        return false;
    }

    const int64_t target = std::max<int64_t>(index, 0);

    if (isImageSource()) {
        if (cancelled(isCancelled)) {
            if (error) {
                *error = QCoreApplication::translate("MediaDecoder", "Decode cancelled.");
            }
            return false;
        }
        // Past the end answers with the last frame, as a video source does when
        // the file ends before the target.
        const int64_t clamped = std::min(target, m_metadata.frameCount - 1);
        if (!imageFrame(clamped, out, error, isCancelled)) {
            return false;
        }
        m_nextVideoFrameIndex = clamped + 1;
        return true;
    }

    // Avoid allocating RGB images for discarded keyframe preroll. When asked,
    // retain a small tail for subsequent backward steps in the controller's LRU.
    constexpr int64_t kHistoryBytes = 48LL * 1024 * 1024;
    const auto size = m_metadata.resolution;
    const int64_t bytes = 4LL * size.width() * size.height();
    const int64_t history = preceding && bytes > 0 ? std::min<int64_t>(8, kHistoryBytes / bytes) : 0;
    if (preceding) preceding->clear();
    const int64_t convertFrom = m_metadata.hasExactFrameCount() && target < m_metadata.frameCount
        ? std::max<int64_t>(0, target - history) : 0;
    QScopedValueRollback<int64_t> conversion(m_convertFrom, convertFrom);
    const auto discardSkipped = qScopeGuard([this] {
        while (!m_pendingVideo.empty() && !m_pendingVideo.front().isValid())
            m_pendingVideo.pop_front();
    });

    // Timeline movement commonly advances several source frames between its
    // 30 Hz preview events. Keep nearby forward requests on the live decoder
    // position instead of flushing and seeking for every small gap.
    // Beyond that, decoding forward is still cheaper than a seek whenever the
    // gap is within the keyframe spacing (a seek would decode that far anyway),
    // which matters for long-GOP files and for exports visiting frames in order.
    constexpr int64_t kMaxForwardDecode = 600;
    const int64_t sequentialWindow = std::max<int64_t>(
        std::max<int64_t>(2, static_cast<int64_t>(std::ceil(m_metadata.frameRate.toDouble()))),
        std::min(m_keyframeInterval, kMaxForwardDecode));
    // The fast path may give up and seek directly to target. It cannot be
    // used when playback needs an earlier packet for audio overlap.
    // Draining a threaded decoder can queue the last several pictures in
    // one pass. The conversion cursor has then reached EOF, even though
    // nextVideoFrame() can still deliver them without another seek.
    const auto nextIndex = m_pendingVideo.empty() ? m_nextVideoFrameIndex
                                                 : m_pendingVideo.front().frameIndex;
    if (!seekFrom && target >= nextIndex && target - nextIndex <= sequentialWindow) {
        // Walk the frames as they come rather than by m_nextVideoFrameIndex:
        // draining at the end of a file decodes several frames at once and
        // moves that counter past frames still waiting to be taken.
        VideoFrame next;
        for (int64_t taken = 0; taken <= sequentialWindow + 16; ++taken) {
            if (cancelled(isCancelled)) {
                if (error) {
                    *error = QCoreApplication::translate("MediaDecoder", "Decode cancelled.");
                }
                return false;
            }
            const DecodeStatus status = nextVideoFrame(next, error);
            if (status != DecodeStatus::Ok) {
                break;
            }
            if (next.frameIndex == target) {
                out = std::move(next);
                return true;
            }
            if (next.frameIndex > target) {
                break;
            }
        }
        // Timestamp discontinuity or EOF: preserve exactness by falling back
        // to the established seek/decode-forward path.
    }

    int64_t seekTarget = seekFrom.value_or(target);

    for (int attempt = 0; attempt <= kSeekRetryAttempts; ++attempt) {
        if (!seekToFrameIndex(seekTarget, error)) {
            return false;
        }

        VideoFrame frame;
        if (preceding) preceding->clear();
        int64_t retainedBytes = 0;
        int steps = 0;
        bool overshot = false;

        while (true) {
            if (cancelled(isCancelled)) {
                // Superseded by a newer request; the caller discards the result.
                if (error) {
                    *error = QCoreApplication::translate("MediaDecoder", "Decode cancelled.");
                }
                return false;
            }

            const DecodeStatus status = nextVideoFrame(frame, error);
            if (status == DecodeStatus::Error) {
                return false;
            }
            if (status == DecodeStatus::EndOfFile) {
                // The file ended before reaching the target. If anything was
                // decoded, the last frame is the closest answer available.
                if (frame.isValid()) {
                    out = std::move(frame);
                    return true;
                }
                if (error) {
                    *error = QCoreApplication::translate("MediaDecoder", "Frame %1 is past the end of the media.").arg(target);
                }
                return false;
            }

            if (frame.frameIndex == target) {
                out = std::move(frame);
                return true;
            }
            if (frame.frameIndex > target) {
                // The seek landed after the requested frame. Retry from further
                // back rather than showing the wrong frame.
                overshot = true;
                break;
            }
            if (seekFrom && m_pendingAudio.size() > 1) {
                // A long GOP can fill the bounded PCM queue before reaching
                // the restart point. Release only blocks already passed by
                // the video, retaining the one spanning the boundary.
                const auto audioUs = frame.ptsUs + primaryAudioOffsetUs(m_metadata);
                while (m_pendingAudio.size() > 1 && m_pendingAudio[1].ptsUs <= audioUs)
                    m_pendingAudio.pop_front();
            }
            if (preceding && history > 0 && frame.frameIndex >= target - history
                && frame.isValid() && preceding->size() < static_cast<size_t>(history)
                && frame.sizeInBytes() <= kHistoryBytes - retainedBytes) {
                retainedBytes += frame.sizeInBytes();
                preceding->push_back(frame);
            }
            if (++steps > kMaxDecodeStepsPerSeek) {
                if (error) {
                    *error = QCoreApplication::translate("MediaDecoder", "Could not reach frame %1 within the step limit.")
                                 .arg(target);
                }
                return false;
            }
        }

        if (!overshot) {
            break;
        }

        // Step back roughly a second at a time looking for an earlier keyframe.
        const int64_t stepBack =
            std::max<int64_t>(1, static_cast<int64_t>(std::lround(m_metadata.frameRate.toDouble())));
        seekTarget -= stepBack * (attempt + 1);
        if (seekTarget <= 0) {
            seekTarget = 0;
            if (attempt > 0) {
                break;
            }
        }
    }

    if (error && error->isEmpty()) {
        *error = QCoreApplication::translate("MediaDecoder", "Could not decode frame %1.").arg(target);
    }
    return false;
}

MediaMetadata MediaDecoder::probeReferenceMovie(const QString& path)
{
    MediaDecoder movie;
    QString error;
    if (!movie.open(path, &error) || !movie.metadata().hasVideo) return {};
    auto info = movie.metadata();
    if (info.variableTimingHint || !info.frameRate.isValid()) return info;

    // Some containers give the same nominal and average rates even when
    // presentation times skip or repeat indices on the declared frame grid.
    // Use the same display-order indices as the sequence reader. Never scan
    // an entire episode just to open the setup dialog.
    movie.m_counting = true;
    constexpr int prefix = 24;
    for (int i = 0; i < prefix; ++i) {
        VideoFrame frame;
        const auto status = movie.nextVideoFrame(frame, &error);
        if (status == DecodeStatus::EndOfFile && i > 0) {
            info.frameCount = i;
            info.frameCountSource = FrameCountSource::Counted;
            break;
        }
        if (status != DecodeStatus::Ok) return {};
        if (frame.frameIndex != i) {
            info.variableTimingHint = true;
            break;
        }
    }
    return info;
}

int64_t MediaDecoder::countFramesExactly(QString* error, const CancelPredicate& isCancelled)
{
    if (!m_open || !m_metadata.hasVideo) {
        return -1;
    }
    if (isImageSource()) {
        return m_metadata.frameCount;
    }

    // Only worth doing for short media; see kMaxFramesToCount.
    const int64_t estimate = m_metadata.effectiveFrameCount();
    if (estimate > kMaxFramesToCount) {
        qCDebug(log::media) << "Skipping exact frame count: estimated" << estimate
                            << "frames exceeds the limit";
        return -1;
    }

    if (!seekToFrameIndex(0, error)) {
        return -1;
    }

    QScopedValueRollback<bool> counting(m_counting, true);
    QList<int64_t> stamps;
    bool monotonic = true;
    bool variable = false;
    const AVRational rate{m_metadata.frameRate.numerator, m_metadata.frameRate.denominator};
    const AVRational base{m_metadata.videoTimeBase.numerator, m_metadata.videoTimeBase.denominator};
    bool complete = false;
    while (stamps.size() <= kMaxFramesToCount && !cancelled(isCancelled)) {
        VideoFrame frame;
        const DecodeStatus status = nextVideoFrame(frame, error);
        if (status != DecodeStatus::Ok) {
            complete = status == DecodeStatus::EndOfFile;
            break;
        }
        if (frame.ptsTicks == AV_NOPTS_VALUE
            || (!stamps.isEmpty() && frame.ptsTicks <= stamps.constLast()))
            monotonic = false;
        if (frame.ptsTicks != ffmpeg::frameIndexToPts(stamps.size(), rate, base,
                                                       m_metadata.videoStartTime))
            variable = true;
        stamps.append(frame.ptsTicks);
    }

    if (!seekToFrameIndex(0, nullptr) || !complete || stamps.isEmpty()) return -1;
    m_metadata.frameCount = stamps.size();
    m_metadata.frameCountSource = FrameCountSource::Counted;
    m_metadata.variableTimingHint = monotonic && variable;
    if (monotonic) m_metadata.presentationTicks = std::move(stamps);
    return m_metadata.frameCount;
}

} // namespace atk::media
