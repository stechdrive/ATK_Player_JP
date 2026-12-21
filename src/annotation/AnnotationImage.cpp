#include "annotation/AnnotationImage.h"
#include "media/ImageSource.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QImageReader>

namespace atk::annotation {
namespace {

bool supported(const QSize& size)
{
    return !size.isEmpty() && size.width() <= 16384 && size.height() <= 16384
        && qint64(size.width()) * size.height() <= AnnotationImage::kMaxPixels;
}

} // namespace

AnnotationImage AnnotationImage::make(const QImage& image, QByteArray png)
{
    if (!supported(image.size()) || png.isEmpty() || png.size() > kMaxPngBytes) return {};
    QImage pixels = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (pixels.isNull()) return {};
    pixels.setDevicePixelRatio(1);
    const QString id = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
    AnnotationImage result;
    result.m_data = std::make_shared<const Data>(Data{id, std::move(pixels), std::move(png)});
    return result;
}

AnnotationImage AnnotationImage::fromImage(const QImage& image)
{
    if (!supported(image.size())) return {};
    // A fresh raster carries no clipboard text, paths or other metadata.
    const QImage rgba = image.convertToFormat(QImage::Format_RGBA8888);
    if (rgba.isNull()) return {};
    const QImage plain(rgba.constBits(), rgba.width(), rgba.height(), rgba.bytesPerLine(), rgba.format());
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly) || !plain.save(&buffer, "PNG")) return {};
    return make(plain, std::move(png));
}

AnnotationImage AnnotationImage::fromFile(const QString& path)
{
    // image2 reads a single packet. Bound the input as well as the decoded
    // and embedded data, allowing up to 16 bits per channel in the source.
    if (QFileInfo(path).size() > kMaxPixels * 8) return {};
    return fromImage(media::readStillImageWithAlpha(path, kMaxPixels));
}

static QImage readPng(QByteArray& png)
{
    if (png.size() > AnnotationImage::kMaxPngBytes || !png.startsWith("\x89PNG\r\n\x1a\n")) return {};
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::ReadOnly)) return {};
    QImageReader reader(&buffer, "png");
    reader.setAutoDetectImageFormat(false);
    if (!supported(reader.size())) return {};
    return reader.read();
}

AnnotationImage AnnotationImage::fromClipboardPng(QByteArray png)
{
    return fromImage(readPng(png)); // strip metadata also for native PNG clipboard formats
}

AnnotationImage AnnotationImage::fromPng(QByteArray png)
{
    const auto image = readPng(png);
    return make(image, std::move(png));
}

bool AnnotationImages::add(const AnnotationImage& image)
{
    if (image.isNull()) return false;
    if (m_images.contains(image.id())) return true;
    const QSize size = image.pixels().size();
    const qint64 count = qint64(size.width()) * size.height();
    if (m_images.size() >= kMaxImages || m_pixels + count > 128 * 1024 * 1024
        || m_bytes + image.png().size() > 128 * 1024 * 1024) return false;
    m_pixels += count;
    m_bytes += image.png().size();
    m_images.insert(image.id(), image);
    return true;
}

} // namespace atk::annotation
