#include "review/FootageOverlay.h"

#include "timeline/Timecode.h"
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <algorithm>
#include <limits>

namespace atk::review {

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

bool FootageOverlay::inLeader(qint64 index) const
{
    return leaderFrames && index >= 0 && index < *leaderFrames && !markers.active(index);
}

qint64 FootageOverlay::numberAt(qint64 index) const
{
    const auto* marker = markers.active(index);
    if ((marker && marker->silent) || inLeader(index)) return leaderFrames || oneBased ? 1 : 0;
    const qint64 initial = leaderFrames ? 1LL - *leaderFrames : qint64(offset) + (oneBased ? 1 : 0);
    return countAt(index, marker, initial);
}

QString FootageOverlay::textAt(qint64 index, media::FrameRate rate, const QFontMetricsF* metrics,
                               qreal availableWidth) const
{
    if (index < 0 || !rate.isValid()) return {};
    const auto* marker = markers.active(index);
    if ((marker && marker->silent) || inLeader(index)) return {};
    const auto line = [&](const QString& label, qint64 value) {
        const auto count = timeline::timecode::footageCount(value, rate);
        if (label.isEmpty() || count.isEmpty()) return count;
        const auto suffix = QStringLiteral("  ") + count;
        if (!metrics) return label + suffix;
        const qreal room = availableWidth - metrics->horizontalAdvance(suffix);
        if (room < metrics->horizontalAdvance(QStringLiteral("…"))) return count;
        return metrics->elidedText(label, Qt::ElideMiddle, room) + suffix;
    };
    const auto current = line(marker ? marker->label : QString(), numberAt(index));
    if (!marker || !marker->outgoing || index - marker->frame >= marker->outgoing->frames) return current;
    return line(marker->outgoing->label, marker->outgoing->number + (index - marker->frame))
        + QLatin1Char('\n') + current;
}

QRectF FootageOverlay::paint(QPainter& painter, const QRectF& image, qint64 index, media::FrameRate rate) const
{
    if (!visible || index < 0 || !rate.isValid()) return {};
    // Fit and native-size PDF rendering use exactly the same proportions.
    // When zoomed, keep the readout anchored to the visible picture. Use
    // the viewport, not the dirty rect of a partially repainted stroke.
    const QRectF picture = image.intersected(painter.window());
    if (picture.isEmpty()) return {};
    const qreal unit = std::min(picture.width(), picture.height()) / referenceShortSide;
    const qreal margin = 10 * unit;
    const QRectF area = picture.adjusted(margin, margin, -margin, -margin);

    QFont font;
    font.setFamilies({QStringLiteral("Consolas"), QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Menlo")});
    font.setStyleHint(QFont::Monospace);
    font.setBold(true);
    font.setPixelSize(fontSize);
    const QFontMetricsF metrics(font, painter.device());
    const QString text = textAt(index, rate, &metrics, area.width() / unit - 18);
    if (text.isEmpty()) return {};
    painter.save();
    painter.setFont(font);
    const auto lines = text.split(QLatin1Char('\n'));
    qreal width = 0;
    for (const auto& line : lines) width = std::max(width, metrics.horizontalAdvance(line));
    const QSizeF size(width + 18, metrics.height() + metrics.lineSpacing() * (lines.size() - 1) + 8);
    const qreal scale = std::min({unit, area.width() / size.width(), area.height() / size.height()});
    const QSizeF scaled = size * scale;
    const auto lift = reserveBurnIn ? std::min(area.height() * 0.1, area.height() - scaled.height()) : 0.0;
    const QPointF origin(left ? area.left() : area.right() - scaled.width(),
                         area.bottom() - scaled.height() - lift);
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

} // namespace atk::review
