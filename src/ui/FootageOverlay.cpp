#include "ui/FootageOverlay.h"

#include "timeline/Timecode.h"
#include <QFont>
#include <QPainter>
#include <algorithm>

namespace atk::ui {

void FootageOverlay::paint(QPainter& painter, const QRectF& image, qint64 index, media::FrameRate rate) const
{
    if (!visible) return;
    const QString text = timeline::timecode::footage(index, rate, oneBased, offset);
    const QRectF area = image.intersected(painter.viewport()).adjusted(10, 10, -10, -10);
    if (text.isEmpty() || area.width() < 40 || area.height() < 16) return;

    painter.save();
    QFont font;
    font.setFamilies({QStringLiteral("Consolas"), QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Menlo")});
    font.setStyleHint(QFont::Monospace);
    font.setBold(true);
    font.setPixelSize(fontSize);
    painter.setFont(font);
    const QFontMetricsF metrics(font, painter.device());
    const QSizeF size(metrics.horizontalAdvance(text) + 18, metrics.height() + 8);
    const qreal scale = std::min({1.0, area.width() / size.width(), area.height() / size.height()});
    painter.translate(left ? area.left() : area.right() - size.width() * scale,
                      area.bottom() - size.height() * scale);
    painter.scale(scale, scale);
    const QRectF box(QPointF(), size);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 178));
    painter.drawRoundedRect(box, 4, 4);
    painter.setPen(Qt::white);
    painter.drawText(box, Qt::AlignCenter, text);
    painter.restore();
}

} // namespace atk::ui
