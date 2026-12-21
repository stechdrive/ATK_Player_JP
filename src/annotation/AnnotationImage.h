#pragma once

#include <QHash>
#include <QImage>
#include <QString>

#include <memory>

namespace atk::annotation {

/// A pasted picture is immutable. Transforming, copying, undoing and handing
/// an export to a worker all share the same pixels and original PNG.
class AnnotationImage {
public:
    static constexpr qsizetype kMaxPngBytes = 48 * 1024 * 1024;
    static constexpr qint64 kMaxPixels = 32 * 1024 * 1024;

    static AnnotationImage fromImage(const QImage& image);
    /// Worker only. Read exactly one still and embed its pixels, never its path.
    static AnnotationImage fromFile(const QString& path);
    static AnnotationImage fromClipboardPng(QByteArray png);
    static AnnotationImage fromPng(QByteArray png);
    bool isNull() const { return !m_data; }
    QString id() const { return m_data ? m_data->id : QString(); }
    QImage pixels() const { return m_data ? m_data->pixels : QImage(); }
    QByteArray png() const { return m_data ? m_data->png : QByteArray(); }

    friend bool operator==(const AnnotationImage& a, const AnnotationImage& b)
    {
        return a.m_data == b.m_data || a.id() == b.id();
    }

private:
    struct Data {
        QString id;
        QImage pixels;
        QByteArray png;
    };
    static AnnotationImage make(const QImage& image, QByteArray png);
    std::shared_ptr<const Data> m_data;
};

/// Per-project inventory, never an application-global image registry.
class AnnotationImages {
public:
    static constexpr int kMaxImages = 4096;
    bool add(const AnnotationImage& image);
    AnnotationImage find(const QString& id) const { return m_images.value(id); }
    const QHash<QString, AnnotationImage>& images() const { return m_images; }

private:
    QHash<QString, AnnotationImage> m_images;
    qint64 m_bytes = 0;
    qint64 m_pixels = 0;
};

} // namespace atk::annotation
