#pragma once

#include <QBuffer>
#include <QImage>
#include <QMap>
#include <QTemporaryFile>

class QPainter;

namespace atk::exporter::pdfimages {

struct Picture {
    QSize size;
    QByteArray bytes;
    bool lossless = false;
};

// Called in the render worker. The owner thread only receives compressed bytes.
Picture encode(const QImage& image, bool lossless);

// QPdfWriter owns layout, fonts and text. Its public API cannot take an
// already compressed picture. Keep its small layout in memory and stream the
// actual image objects directly to the temporary PDF, one at a time.
class Output {
public:
    bool open();
    QIODevice* layout() { return &m_layout; }
    bool draw(QPainter& painter, const QRectF& target, const Picture& picture);
    bool finish();
    QString fileName() const { return m_file.fileName(); }

private:
    bool write(QByteArrayView bytes);
    QTemporaryFile m_file;
    QBuffer m_layout;
    qint64 m_copied = 0;
    // Cumulative differences in byte positions, keyed by original offset.
    QMap<qint64, qint64> m_shifts{{0, 0}};
};

} // namespace atk::exporter::pdfimages
