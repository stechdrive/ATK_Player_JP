#include "ui/FootageOverlay.h"

#include "timeline/Timecode.h"
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <algorithm>
#include <limits>

namespace atk::ui {

namespace {

qint64 countAt(qint64 index, const timeline::FootageMarker* marker, qint64 initial)
{
    if (index < 0) return 0;
    const qint64 delta = marker ? index - marker->frame : index;
    const qint64 first = marker ? marker->number : initial;
    if (first > 0 && delta > std::numeric_limits<qint64>::max() - first)
        return std::numeric_limits<qint64>::max();
    return first + delta;
}

} // namespace

qint64 FootageOverlay::numberAt(qint64 index) const
{
    return countAt(index, markers.active(index), qint64(offset) + (oneBased ? 1 : 0));
}

QString FootageOverlay::textAt(qint64 index, media::FrameRate rate, const QFontMetricsF* metrics,
                               qreal availableWidth) const
{
    if (index < 0 || !rate.isValid()) return {};
    const auto* marker = markers.active(index);
    const auto value = countAt(index, marker, qint64(offset) + (oneBased ? 1 : 0));
    const auto count = timeline::timecode::footageCount(value, rate);
    if (!marker || marker->label.isEmpty() || count.isEmpty()) return count;

    // Keep the number readable in narrow comparison panes and small windows.
    const auto suffix = QStringLiteral("  ") + count;
    if (!metrics) return marker->label + suffix;
    const qreal room = availableWidth - metrics->horizontalAdvance(suffix);
    if (room < metrics->horizontalAdvance(QStringLiteral("…"))) return count;
    return metrics->elidedText(marker->label, Qt::ElideMiddle, room) + suffix;
}

QRectF FootageOverlay::paint(QPainter& painter, const QRectF& image, qint64 index, media::FrameRate rate) const
{
    if (!visible || index < 0 || !rate.isValid()) return {};
    const QRectF area = image.intersected(painter.viewport()).adjusted(10, 10, -10, -10);
    if (area.width() < 40 || area.height() < 16) return {};

    QFont font;
    font.setFamilies({QStringLiteral("Consolas"), QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Menlo")});
    font.setStyleHint(QFont::Monospace);
    font.setBold(true);
    font.setPixelSize(fontSize);
    const QFontMetricsF metrics(font, painter.device());
    const QString text = textAt(index, rate, &metrics, area.width() - 18);
    if (text.isEmpty()) return {};
    painter.save();
    painter.setFont(font);
    const QSizeF size(metrics.horizontalAdvance(text) + 18, metrics.height() + 8);
    const qreal scale = std::min({1.0, area.width() / size.width(), area.height() / size.height()});
    const QSizeF scaled = size * scale;
    const QPointF origin(left ? area.left() : area.right() - scaled.width(),
                         area.bottom() - scaled.height());
    painter.translate(origin);
    painter.scale(scale, scale);
    const QRectF box(QPointF(), size);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 178));
    painter.drawRoundedRect(box, 4, 4);
    painter.setPen(Qt::white);
    painter.drawText(box, Qt::AlignCenter, text);
    painter.restore();
    return QRectF(origin, scaled);
}

} // namespace atk::ui
