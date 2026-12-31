#pragma once

#include "media/MediaMetadata.h"
#include "media/ImageSource.h"
#include "media/VideoColor.h"

#include <QString>
#include <QStringList>

#include <cstdint>

namespace atk::media {

/// A media file referenced by a project, together with what is known about it.
///
/// This is a *descriptor*, not a decoder. Decoding is owned by MediaDecoder on
/// the decode thread (see MediaDecoder.h); an object that a project holds in a
/// list must not also own an FFmpeg context, or a playlist would mean many open
/// demuxers and many decode threads.
///
/// The per-source frame offset lives here because it belongs to the source
/// rather than to playback: A/B comparison shifts one take relative to the
/// master clock so two versions of a shot line up (milestone M4).
class MediaSource {
public:
    MediaSource() = default;
    explicit MediaSource(QString filePath);

    const QString& filePath() const { return m_filePath; }
    /// The same file at a new path. Preserve its probe and inspection settings.
    void relocate(const QString& path);

    /// File name without directory, for the sources list; a sequence reads
    /// "shot.[1001-1096].exr".
    QString displayName() const;

    /// What probing found. Empty until the decoder fills it in.
    const MediaMetadata& metadata() const { return m_metadata; }
    void setMetadata(const MediaMetadata& metadata) { m_metadata = metadata; }

    /// True once metadata has been populated by a successful open.
    bool isProbed() const { return m_metadata.isValid(); }

    /// How this source is presented when it is a still image (the hold) or an
    /// image sequence (the frame range); the rate applies to both. Ignored for
    /// video. Stored per source (and in .atkproj) so the extent and timing
    /// bookmarks were made against cannot change when a preference does.
    const ImageSourceOptions& imageOptions() const { return m_imageOptions; }
    void setImageOptions(const ImageSourceOptions& options)
    {
        m_imageOptions = options.normalized();
    }

    /// True when the file is opened as a single held picture.
    bool isStillImage() const { return isStillImagePath(m_filePath) && !isImageSequence(); }

    /// True when filePath() is a numbered-sequence pattern ("shot.%04d.exr").
    bool isImageSequence() const { return m_imageOptions.isSequence(); }

    /// Session-only inspection choice. Never force a different clip to
    /// use the matrix selected for this one.
    VideoColorMode videoColorMode() const { return m_videoColorMode; }
    void setVideoColorMode(VideoColorMode mode) { m_videoColorMode = mode; }

    /// Session-only preview, independent of decoding, thumbnails and export.
    ReviewCurve reviewCurve() const { return m_reviewCurve; }
    void setReviewCurve(ReviewCurve curve) { m_reviewCurve = curve; }

    /// Whether the media is on disk; see imageSourceExists().
    bool exists() const { return imageSourceExists(m_filePath, m_imageOptions); }

    /// Frames added to the master frame number before reading from this source.
    /// May be negative.
    int64_t frameOffset() const { return m_frameOffset; }
    void setFrameOffset(int64_t offset) { m_frameOffset = offset; }

private:
    QString m_filePath;
    MediaMetadata m_metadata;
    ImageSourceOptions m_imageOptions;
    VideoColorMode m_videoColorMode = VideoColorMode::Auto;
    ReviewCurve m_reviewCurve = ReviewCurve::Default;
    int64_t m_frameOffset = 0;
};

/// Video extensions the media dialogs, drag and drop and folder scans offer.
/// FFmpeg decides what is actually readable; this is only the first filter.
const QStringList& videoFileExtensions();

/// A video or still-image file ATK Player will try to open (by extension).
bool isSupportedMediaPath(const QString& path);

} // namespace atk::media
