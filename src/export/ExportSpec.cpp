#include "export/ExportSpec.h"
#include "playback/ComparisonCompositor.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <algorithm>

namespace atk::exporter {

std::optional<ImageFormat> parseImageFormat(const QString& name)
{
    if (name.compare(QLatin1StringView("png"), Qt::CaseInsensitive) == 0) return ImageFormat::Png;
    if (name.compare(QLatin1StringView("jpg"), Qt::CaseInsensitive) == 0
        || name.compare(QLatin1StringView("jpeg"), Qt::CaseInsensitive) == 0) return ImageFormat::Jpeg;
    return std::nullopt;
}

QString imageExtension(ImageFormat format)
{
    return format == ImageFormat::Jpeg ? QStringLiteral("jpg") : QStringLiteral("png");
}

QString ExportSpec::imageFileName(qint64 frame) const
{
    const auto count = std::max<qint64>(1, sourceA.metadata.effectiveFrameCount());
    const auto padding = std::max<qsizetype>(4, QString::number(count).size());
    return imagePrefix + QLatin1Char('_') + QString::number(frame + 1).rightJustified(padding, QLatin1Char('0'))
           + QLatin1Char('.') + imageExtension(imageFormat);
}

QSize ExportSpec::contentSize() const
{
    const QSize a = sourceA.metadata.resolution;
    return comparison ? playback::ComparisonCompositor::canvasSize(a, layout) : a;
}

QSize ExportSpec::outputSize() const
{
    QSize value = contentSize();
    if (value.width() % 2) value.setWidth(value.width() + 1);
    if (value.height() % 2) value.setHeight(value.height() + 1);
    return value;
}

QSize ExportSpec::renderSize() const
{
    return kind == ExportKind::ReviewVideo ? outputSize() : contentSize();
}

qint64 ExportSpec::frameCount() const
{
    return exportEndFrame() >= exportStartFrame()
        ? exportEndFrame() - exportStartFrame() + 1 : 0;
}

qint64 ExportSpec::exportStartFrame() const
{
    return firstFrame >= 0 ? firstFrame : sourceA.rangeStartFrame;
}

qint64 ExportSpec::exportEndFrame() const
{
    return lastFrame >= 0 ? lastFrame : sourceA.rangeEndFrame;
}

QString ExportSpec::audioSummary() const
{
    if (!comparison || audioMode == playback::CompareAudioMode::SourceA)
        return sourceA.metadata.hasAudio ? QCoreApplication::translate("ExportSpec", "Source A") : QCoreApplication::translate("ExportSpec", "None");
    if (audioMode == playback::CompareAudioMode::SourceB)
        return sourceB.metadata.hasAudio ? QCoreApplication::translate("ExportSpec", "Source B") : QCoreApplication::translate("ExportSpec", "None");
    return externalAudioPath.isEmpty() ? QCoreApplication::translate("ExportSpec", "None") : QCoreApplication::translate("ExportSpec", "External");
}

QString ExportSpec::validate() const
{
    if (!media::imageSourceExists(sourceA.path, sourceA.still)) return QCoreApplication::translate("ExportSpec", "Source A is unavailable.");
    if (comparison && !media::imageSourceExists(sourceB.path, sourceB.still)) return QCoreApplication::translate("ExportSpec", "Source B is unavailable.");
    if (comparison && audioMode == playback::CompareAudioMode::External
        && !externalAudioPath.isEmpty() && !QFileInfo::exists(externalAudioPath))
        return QCoreApplication::translate("ExportSpec", "External Audio is unavailable.");
    if (outputPath.isEmpty()) return QCoreApplication::translate("ExportSpec", "Choose an output destination.");
    const QFileInfo output(outputPath);
    if (!output.absoluteDir().exists()) return QCoreApplication::translate("ExportSpec", "The output folder does not exist.");
    if (kind != ExportKind::ImageSequence && output.isDir())
        return QCoreApplication::translate("ExportSpec", "Choose a filename. This path is a folder.");
    if (kind == ExportKind::ImageSequence && output.exists())
        return QCoreApplication::translate("ExportSpec", "The image-sequence folder already exists.");
    if (kind == ExportKind::ImageSequence && imagePrefix.trimmed().isEmpty())
        return QCoreApplication::translate("ExportSpec", "Choose an image-sequence filename prefix.");
    if (kind == ExportKind::CurrentFrame && parseImageFormat(output.suffix()) != imageFormat)
        return QCoreApplication::translate("ExportSpec", "The filename extension must match the image format (PNG or JPG).");
    if (kind != ExportKind::ReviewVideo && imageFormat == ImageFormat::Jpeg
        && (jpegQuality < 1 || jpegQuality > 100))
        return QCoreApplication::translate("ExportSpec", "JPG quality must be between 1 and 100.");
    if (media::isSourceFile(sourceA.path, sourceA.still, outputPath)
        || (!sourceB.path.isEmpty() && media::isSourceFile(sourceB.path, sourceB.still, outputPath)))
        return QCoreApplication::translate("ExportSpec", "The export cannot overwrite source media.");
    if (frameCount() <= 0 || renderSize().isEmpty()) return QCoreApplication::translate("ExportSpec", "The active review range is invalid.");
    const qint64 sourceLast = sourceA.metadata.effectiveFrameCount() - 1;
    if (exportStartFrame() < 0 || exportEndFrame() > sourceLast)
        return QCoreApplication::translate("ExportSpec", "The requested frames are outside Source A.");
    if (kind == ExportKind::CurrentFrame && frameCount() != 1)
        return QCoreApplication::translate("ExportSpec", "Current-frame export requires exactly one frame.");
    if (kind == ExportKind::ReviewVideo && videoEncoder.isEmpty())
        return QCoreApplication::translate("ExportSpec", "No compatible H.264 encoder is available.");
    return {};
}

QString numberedSibling(const QString& path)
{
    const QFileInfo info(path);
    const QString suffix = info.suffix().isEmpty() ? QString() : QStringLiteral(".") + info.suffix();
    const QDir dir = info.absoluteDir();
    for (int n = 2; n < 1000; ++n) {
        const QString candidate = dir.filePath(QStringLiteral("%1 (%2)%3").arg(info.completeBaseName()).arg(n).arg(suffix));
        if (!QFileInfo::exists(candidate)) return candidate;
    }
    return {};
}

} // namespace atk::exporter
