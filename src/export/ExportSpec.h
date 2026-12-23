#pragma once

#include "annotation/AnnotationTypes.h"
#include "export/ExportBurnIns.h"
#include "media/MediaMetadata.h"
#include "media/ImageSource.h"
#include "media/VideoColor.h"
#include "playback/CompareSession.h"
#include <QString>
#include <QUuid>
#include <QVector>
#include <optional>

namespace atk::exporter {

enum class ExportKind { ReviewVideo, CurrentFrame, ImageSequence };
enum class ImageFormat { Png, Jpeg };

/// File suffix or API format name, without the dot. JPEG accepts jpg and jpeg.
std::optional<ImageFormat> parseImageFormat(const QString& name);
QString imageExtension(ImageFormat format);

struct ExportBookmark {
    quint64 id = 0;
    bool range = false;
    qint64 startFrame = 0;
    qint64 endFrame = 0;
    QString name;
    QString note;
    int colorIndex = -1;
};

struct ExportSource {
    QUuid id;
    QString path;
    media::MediaMetadata metadata;
    /// The source's hold when it is a still image, so the export decoder
    /// synthesizes exactly the extent the review was made against.
    media::ImageSourceOptions still;
    qint64 rangeStartFrame = 0;
    qint64 rangeEndFrame = 0;
    media::VideoColorMode videoColorMode = media::VideoColorMode::Auto;
};

/// Immutable value snapshot consumed by an offline export job.
struct ExportSpec {
    ExportKind kind = ExportKind::ReviewVideo;
    ExportSource sourceA;
    ExportSource sourceB;
    bool comparison = false;
    playback::CompareLayout layout = playback::CompareLayout::SideBySide;
    qint64 sourceBOffsetUs = 0;
    int wipePosition = 50;
    int blendAmount = 50;
    playback::CompareAudioMode audioMode = playback::CompareAudioMode::SourceA;
    QString externalAudioPath;
    qint64 externalAudioOffsetUs = 0;
    QString outputPath;
    QString imagePrefix;
    ImageFormat imageFormat = ImageFormat::Png;
    int jpegQuality = 90;  ///< 1..100, ignored for lossless PNG and video
    ExportBurnIns burnIns;
    QVector<ExportBookmark> bookmarks;
    /// Snapshot of Source A's drawings and notes (implicitly shared, read-only
    /// in the export thread). Burned in for single-source exports only.
    annotation::SourceAnnotations annotations;
    /// Optional output subset. Mapping origins remain the source review ranges.
    qint64 firstFrame = -1;
    qint64 lastFrame = -1;
    QString videoEncoder = QStringLiteral("h264_mf");
    QString audioEncoder = QStringLiteral("aac");
    int audioSampleRate = 48'000;
    int audioChannels = 2;

    QSize contentSize() const;
    QSize renderSize() const;
    QSize outputSize() const;
    qint64 frameCount() const;
    qint64 exportStartFrame() const;
    qint64 exportEndFrame() const;
    QString audioSummary() const;
    /// One-based, padded source position for the suggested name and sequence output.
    QString imageFileName(qint64 frame) const;
    QString validate() const;
};

/// "name (2).ext", "name (3).ext"... beside `path`: the first that does not
/// exist. Used when the destination cannot be replaced because another app
/// has it open (Windows locks files a viewer has open).
QString numberedSibling(const QString& path);

} // namespace atk::exporter
