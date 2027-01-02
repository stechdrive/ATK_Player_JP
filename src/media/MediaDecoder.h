#pragma once

#include "media/AudioBuffer.h"
#include "media/MediaMetadata.h"
#include "media/ImageSource.h"
#include "media/VideoFrame.h"
#include "media/ffmpeg/FFmpegRaii.h"

#include <QString>

#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

namespace atk::media {

struct SequenceSource;
class SequenceDecoder;

/// Outcome of a decode step.
enum class DecodeStatus {
    Ok,         ///< Produced something.
    EndOfFile,  ///< The stream is exhausted and fully drained.
    Error,      ///< Failed; see the error string.
};

/// The FFmpeg decoder.
///
/// Owns every FFmpeg object for one media file: the demuxer, both codec
/// contexts, the scaler and the resampler. All of them are held by the RAII
/// types in ffmpeg/FFmpegRaii.h, so closing a file or hitting an error path
/// cannot leak.
///
/// THREADING
/// ---------
/// This class is **not** thread-safe and is owned by exactly one thread: the
/// decode thread created by DecoderWorker. Nothing on the UI thread may touch a
/// MediaDecoder, because FFmpeg contexts cannot be driven from two threads at
/// once. The UI communicates with it only through DecoderWorker's queued
/// signals.
///
/// FRAME INDEXING
/// --------------
/// Every decoded frame carries both its stream timestamp and a frame index
/// derived from it by exact rational arithmetic (see ffmpeg/FFmpegUtil.h).
/// Indices are never obtained by counting decoded frames, because a counter
/// becomes wrong the moment anything seeks.
///
/// STILL IMAGES
/// ------------
/// A path with a still-image extension (ImageSource.h) is opened with the image2
/// demuxer and pattern_type=none, so the name is always exactly one file and
/// never a sequence pattern. The picture is decoded once during open(), every
/// FFmpeg context is then released, and the decoder serves that picture as a
/// synthesized stream of ImageSourceOptions::holdFrames frames: index N has
/// ptsTicks N in a 1/frameRate time base, the count is exact
/// (FrameCountSource::Synthesized) and there is no audio. Every consumer opens
/// media through this class, which is why playlist, A/B, export and relink need
/// no image code of their own.
///
/// IMAGE SEQUENCES
/// ---------------
/// When ImageSourceOptions describes a sequence, the path is a printf-style
/// pattern ("shot.%04d.exr") and frame N is file sequenceFirst + N. Each frame
/// is opened and decoded as its own single image (again pattern_type=none), so
/// seeking and stepping are exact by construction and no demuxer state is held
/// between frames. A number missing from disk holds the nearest earlier frame,
/// keeping indices aligned with the DCC scene.
class MediaDecoder {
public:
    MediaDecoder();
    ~MediaDecoder();

    MediaDecoder(const MediaDecoder&) = delete;
    MediaDecoder& operator=(const MediaDecoder&) = delete;

    /// Opens and probes a file. On failure the decoder is left closed and
    /// `error` receives a user-presentable message. `still` describes the hold
    /// when the path is a still image and is ignored otherwise.
    bool open(const QString& filePath, QString* error,
              const ImageSourceOptions& still = {}, VideoColorMode colorMode = VideoColorMode::Auto,
              const QByteArray& expectedIdentity = {});

    bool openSequence(std::shared_ptr<const SequenceSource> source, QString* error);

    /// Probe an edit reference on a worker. Check a bounded prefix of the
    /// presentation clock without converting pictures or decoding the mix.
    static MediaMetadata probeReferenceMovie(const QString& path);

    /// Call on the decoder thread before requesting the current picture again.
    void setVideoColorMode(VideoColorMode mode);

    /// Releases every FFmpeg resource. Safe to call when already closed.
    void close();

    /// Opt-in for playback only. Read on the next open on this decoder's thread.
    void setHardwareDecodingEnabled(bool enabled) { m_preferHardware = enabled; }

    /// Set before open(). Only interactive review needs both RGB pictures.
    void setPrecisionDecodingEnabled(bool enabled) { m_precisionDecoding = enabled; }

    bool isOpen() const { return m_open; }
    const MediaMetadata& metadata() const { return m_metadata; }

    // --- Video ------------------------------------------------------------

    /// Produces the next video frame in presentation order.
    DecodeStatus nextVideoFrame(VideoFrame& out, QString* error);

    /// Asked repeatedly during long decode loops; returning true abandons the
    /// work in progress.
    ///
    /// Seeking to a frame deep inside a long GOP can mean decoding hundreds of
    /// pictures. If the user has already moved on, finishing that decode is
    /// pure waste and delays the frame they actually want, so the loops check
    /// this and give up early.
    using CancelPredicate = std::function<bool()>;

    /// Decodes exactly frame `index`, seeking first when it is not simply the
    /// next frame.
    ///
    /// This is what frame stepping and timeline seeking both use: it seeks to
    /// the keyframe at or before the target and then decodes forward to the
    /// requested presentation frame, so the frame returned is the one asked
    /// for -- never the nearest keyframe.
    bool frameAtIndex(int64_t index, VideoFrame& out, QString* error,
                      const CancelPredicate& isCancelled = {},
                      std::vector<VideoFrame>* preceding = nullptr);

    /// The index the next call to nextVideoFrame() is expected to produce.
    int64_t nextFrameIndex() const { return m_nextVideoFrameIndex; }

    /// Number of demuxer seek operations performed since the current source
    /// was opened. Diagnostic only; used to protect local decode-forward paths.
    int64_t seekOperationCount() const { return m_seekOperationCount; }

    /// True once the video stream has been fully drained.
    bool atEndOfVideo() const
    {
        return isImageSource() ? m_nextVideoFrameIndex >= m_metadata.frameCount
                               : m_videoEof && m_pendingVideo.empty();
    }

    // --- Audio ------------------------------------------------------------

    /// Configures resampling to the format the output device accepts. Must be
    /// called after open() and before any audio is decoded.
    bool configureAudioOutput(const AudioFormat& format, QString* error);

    /// The format audio is currently being resampled to.
    AudioFormat outputAudioFormat() const { return m_outputAudioFormat; }

    /// Produces the next chunk of resampled interleaved PCM.
    DecodeStatus nextAudioChunk(AudioChunk& out, QString* error);

    // --- Positioning ------------------------------------------------------

    /// Seeks so decoding resumes at or before `index`, flushing both codecs and
    /// discarding buffered output. Does not decode.
    bool seekToFrameIndex(int64_t index, QString* error);

    /// Prepare both streams for playback from index. A previously decoded
    /// picture can be reused only if the matching audio is still available.
    bool prepareAudioPlayback(int64_t index, VideoFrame& positioned, QString* error,
                              const CancelPredicate& isCancelled = {});

    /// Counts the video frames by decoding the whole stream, then restores the
    /// start position. Also builds a PTS index for short sources with variable
    /// timing. Counting skips audio, hardware downloads and RGB conversion.
    ///
    /// Returns -1 when the count was abandoned as too expensive.
    int64_t countFramesExactly(QString* error, const CancelPredicate& isCancelled = {});

    /// Upper bound on frames countFramesExactly() will decode before giving up.
    /// A full scan of a feature-length movie to fill in a status-bar number is
    /// not a trade worth making; an estimate is shown instead, marked as one.
    static constexpr int64_t kMaxFramesToCount = 20000;

private:
    /// A required seek point keeps audio preroll intact even for long GOPs.
    bool decodeToFrame(int64_t index, std::optional<int64_t> seekFrom, VideoFrame& out,
                       QString* error, const CancelPredicate& isCancelled,
                       std::vector<VideoFrame>* preceding);

    /// Reads one packet and routes it to whichever decoder owns its stream,
    /// appending any output to the pending queues.
    DecodeStatus pump(QString* error);

    /// Drains frames already buffered inside the codecs at end of stream.
    DecodeStatus drain(QString* error);

    bool openVideoStream(QString* error, bool forceSoftware = false);
    bool restartInSoftware(int64_t index, QString* error);

    std::unique_ptr<SequenceDecoder> m_sequence;
    enum class ImageMode { None, Still, Sequence, Review };
    bool isImageSource() const { return m_imageMode != ImageMode::None; }

    /// What a decoded image contributes to the synthesized metadata.
    struct DecodedImageInfo {
        QString containerName;
        QString containerLongName;
        QString codecName;
        QString codecLongName;
        QString pixelFormatName;
        double pixelAspectRatio = 1.0;
        QSize size;
    };
    void fillImageMetadata(const QString& filePath, const DecodedImageInfo& info,
                           const ImageSourceOptions& options, int64_t frameCount);

    /// The still-image half of open(): decodes the one picture and holds it.
    bool openStillImage(const QString& filePath, const ImageSourceOptions& still,
                        QString* error);

    /// The sequence half of open(): lists the frames present and decodes the
    /// first readable one for the metadata.
    bool openImageSequence(const QString& pattern, const ImageSourceOptions& options,
                           QString* error);

    /// Image-source frame `index` (in range), decoding a sequence frame when
    /// it is not the one already held.
    bool imageFrame(int64_t index, VideoFrame& out, QString* error, const CancelPredicate& cancel = {});
    bool openAudioStream(QString* error);
    void readMetadata();

    /// Converts a decoded AVFrame to a display-ready VideoFrame.
    bool convertVideoFrame(const AVFrame* source, VideoFrame& out, QString* error);

    /// Converts and appends a decoded audio AVFrame to the pending queue.
    bool convertAudioFrame(const AVFrame* source, QString* error);

    /// Computes the frame index for a decoded video frame's timestamp.
    int64_t frameIndexForTimestamp(int64_t pts) const;

    void resetStreamState();

    /// True when `isCancelled` is set and reports cancellation.
    static bool cancelled(const CancelPredicate& isCancelled);

    // --- FFmpeg objects, all RAII-owned -----------------------------------
    ffmpeg::FileInput m_input;
    ffmpeg::FormatContextPtr m_format;
    bool m_preferHardware = false;
    bool m_precisionDecoding = false;
    VideoColorMode m_videoColorMode = VideoColorMode::Auto;
    ffmpeg::CodecContextPtr m_videoCodec;
    ffmpeg::CodecContextPtr m_audioCodec;
    ffmpeg::SwsContextPtr m_scaler;
    ffmpeg::SwsContextPtr m_unpacker;
    ffmpeg::FramePtr m_planar;
    ffmpeg::SwsContextPtr m_chromaScaler;
    ffmpeg::FramePtr m_fullChroma;
    QImage precisionPicture(const AVFrame* pixels, const VideoColor& color);
    ffmpeg::SwrContextPtr m_resampler;
    ffmpeg::PacketPtr m_packet;
    ffmpeg::FramePtr m_frame;

    MediaMetadata m_metadata;
    AudioFormat m_outputAudioFormat;

    /// Decoded output waiting to be taken. Both streams are decoded from one
    /// packet sequence, so whichever the caller is not asking for right now has
    /// to be held rather than dropped.
    std::deque<VideoFrame> m_pendingVideo;
    std::deque<AudioChunk> m_pendingAudio;

    bool m_counting = false;
    int64_t m_convertFrom = 0;
    int64_t m_nextVideoFrameIndex = 0;
    /// Keyframe spacing seen so far (frames): the longest run from one
    /// keyframe to the next, or since the last keyframe. A seek costs up to
    /// this much decoding, so decoding forward over a gap no longer than it
    /// is never slower (frameAtIndex uses it for its forward window).
    int64_t m_lastKeyframeIndex = -1;
    int64_t m_keyframeInterval = 0;
    int64_t m_seekOperationCount = 0;
    /// PTS of the next audio sample to be emitted, in output-format terms.
    int64_t m_nextAudioPtsUs = 0;

    /// Image sources keep no FFmpeg state between calls. m_heldImage is the
    /// last decoded picture -- the whole content of a still -- and is
    /// implicitly shared, so held frames reference one buffer.
    ImageMode m_imageMode = ImageMode::None;
    QImage m_heldImage;
    /// Sequence: source frame number m_heldImage came from, the pattern, the
    /// number of index 0, and the known present numbers (ascending). With
    /// direct addressing, only visited frames are cached here.
    int64_t m_heldSourceFrame = -1;
    QString m_sequencePattern;
    int64_t m_sequenceFirst = 0;
    std::vector<int64_t> m_sequencePresent;
    bool m_directSequence = false;

    bool m_open = false;
    bool m_demuxEof = false;   ///< av_read_frame returned EOF
    bool m_videoEof = false;   ///< video codec fully drained
    bool m_audioEof = false;   ///< audio codec fully drained
    bool m_draining = false;   ///< flush packets have been sent
};

} // namespace atk::media
