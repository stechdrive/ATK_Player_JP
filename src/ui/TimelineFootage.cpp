#include "ui/TimelineWidget.h"

#include "timeline/TimelineModel.h"
#include "ui/Theme.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace atk::ui {

QRect TimelineWidget::footageLaneRect() const
{
    const auto track = trackRect();
    return QRect(track.left(), 0, track.width(), m_footageLaneHeight);
}

qint64 TimelineWidget::footageMarkerAtPosition(const QPoint& point) const
{
    if (!m_model || !footageLaneRect().adjusted(-4, 0, 4, 0).contains(point)) return -1;
    const auto& markers = m_model->footageMarkers();
    const auto frame = frameForX(point.x());
    // Hit the nearest cut line, even at a zoom where one pixel spans many
    // frames. Elsewhere in a labelled segment, select the visible start.
    const auto* current = markers.active(frame);
    const auto* next = markers.next(frame);
    const int x = current ? xForFrame(current->frame) : -1;
    const int nx = next ? xForFrame(next->frame) : -1;
    if (nx >= 0 && std::abs(point.x() - nx) <= 4
        && (x < 0 || std::abs(point.x() - nx) < std::abs(point.x() - x))) return next->frame;
    return x >= 0 ? current->frame : -1;
}

void TimelineWidget::paintFootageMarkers(QPainter& painter)
{
    if (!m_model || m_footageLaneHeight <= 0) return;
    const auto& viewport = m_model->viewport();
    const auto& markers = m_model->footageMarkers();
    const QRect lane = footageLaneRect();
    painter.save();
    painter.fillRect(lane, theme::timelineTrack());
    painter.setPen(theme::textSecondary());
    painter.drawText(QRect(0, 0, lane.left() - 6, lane.height()),
                     Qt::AlignRight | Qt::AlignVCenter, tr("Cut"));
    const auto* current = markers.active(displayFrame());
    const auto& items = markers.items();
    const auto first = std::lower_bound(items.cbegin(), items.cend(), viewport.startFrame(),
                                       [](const auto& m, qint64 frame) { return m.frame < frame; });
    // Include a partial segment crossing the left edge, with no false boundary.
    for (auto it = first == items.cbegin() ? first : first - 1;
         it != items.cend() && it->frame <= viewport.endFrame(); ++it) {
        const auto next = it + 1;
        const bool visibleStart = it->frame >= viewport.startFrame();
        const int x = visibleStart ? xForFrame(it->frame) : lane.left();
        const int end = next != items.cend() && next->frame <= viewport.endFrame()
            ? xForFrame(next->frame) : lane.right() + 1;
        const QRect span(x, lane.top() + 1, std::max(1, end - x), lane.height() - 2);
        const bool active = current == &*it;
        painter.fillRect(span, active ? theme::accentMuted() : theme::controlBackground());
        if (visibleStart) {
            // Dense cut lists still need a gap between lines at fit zoom.
            const int thickness = span.width() < 5 ? 1 : 2;
            painter.fillRect(QRect(x, span.top(), thickness, span.height()),
                             active ? theme::currentFrameNumber() : theme::accent());
        }
        if (span.width() < 25) continue;
        const QRect textRect = span.adjusted(6, 0, -3, 0);
        const QString label = it->silent ? QStringLiteral("—") : it->label.isEmpty() ? QString::number(it->number)
            : it->label + QStringLiteral("  ·  ") + QString::number(it->number);
        painter.setPen(active ? theme::textOnAccent() : theme::textPrimary());
        painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                         painter.fontMetrics().elidedText(label, Qt::ElideRight, textRect.width()));
    }
    if (m_footageTo >= 0) {
        const int x = xForFrame(m_footageTo);
        const bool occupied = m_footageTo != m_footageFrom && markers.at(m_footageTo);
        painter.fillRect(QRect(x - 1, lane.top(), 3, lane.height()),
                         occupied ? theme::statusNeedsChanges() : theme::currentFrameNumber());
    }
    painter.restore();
}

void TimelineWidget::resetFootageDrag()
{
    if (m_footageFrom < 0) return;
    m_footageFrom = m_footageTo = -1;
    unsetCursor();
    update(footageLaneRect());
}

void TimelineWidget::contextMenuEvent(QContextMenuEvent* event)
{
    const auto frame = footageMarkerAtPosition(event->pos());
    if (frame < 0) {
        QWidget::contextMenuEvent(event);
        return;
    }
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction(tr("Edit Footage Marker..."), this, [this, frame] { emit footageMarkerEditRequested(frame); });
    auto* remove = menu->addAction(tr("Delete Marker"), this, [this, frame] { emit footageMarkerDeleteRequested(frame); });
    remove->setObjectName(QStringLiteral("RemoveFootageMarker"));
    connect(m_model, &timeline::TimelineModel::footageMarkersChanged, menu, &QWidget::close);
    menu->popup(event->globalPos());
    event->accept();
}

} // namespace atk::ui
