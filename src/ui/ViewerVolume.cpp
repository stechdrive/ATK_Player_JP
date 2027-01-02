#include "ui/ViewerVolume.h"

#include <QPainter>
#include <QWheelEvent>
#include <QWidget>

namespace atk::ui {

ViewerVolume::ViewerVolume(QWidget* surface)
    : QObject(surface), m_surface(surface)
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] { setNotice({}); });
    connect(this, &ViewerVolume::noticeChanged, surface, qOverload<>(&QWidget::update));
}

bool ViewerVolume::handleWheel(QWheelEvent* event)
{
    if (event->modifiers() != Qt::ShiftModifier) {
        m_remainder = 0;
        return false;
    }

    // Keep sub-notch deltas on this pane. Never pass a partial volume step
    // through to zoom. Pixel-only trackpads use the viewer's zoom scale.
    const int angle = event->angleDelta().y();
    const int units = angle ? 120 : 100;
    if (event->phase() == Qt::ScrollBegin || units != m_unitsPerStep) m_remainder = 0;
    m_unitsPerStep = units;
    const qint64 total = qint64(m_remainder) + (angle ? angle : event->pixelDelta().y());
    const int steps = int(total / units);
    m_remainder = event->phase() == Qt::ScrollEnd ? 0 : int(total % units);
    event->accept();
    if (steps) emit stepsRequested(steps);
    return true;
}

void ViewerVolume::setNotice(const QString& text)
{
    if (text.isEmpty()) m_timeout.stop();
    else m_timeout.start(1000);
    if (m_text == text) return;
    m_text = text;
    emit noticeChanged();
}

void ViewerVolume::paint(QPainter& painter) const
{
    if (m_text.isEmpty()) return;
    // Paint into the presented image so the native video surface cannot
    // cover the notice. This stays out of annotations and exports.
    painter.save();
    QFont font = painter.font();
    font.setBold(true);
    font.setPointSize(12);
    painter.setFont(font);
    const auto metrics = painter.fontMetrics();
    const auto text = metrics.elidedText(m_text, Qt::ElideRight, qMax(0, m_surface->width() - 48));
    const int height = metrics.height() + 14;
    const QRect box(12, m_surface->height() - height - 12, metrics.horizontalAdvance(text) + 24, height);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(12, 15, 19, 215));
    painter.drawRoundedRect(box, 5, 5);
    painter.setPen(Qt::white);
    painter.drawText(box, Qt::AlignCenter, text);
    painter.restore();
}

} // namespace atk::ui
