#include "ui/ComparisonCompositeWidget.h"
#include "playback/ComparisonCompositor.h"
#include "ui/Theme.h"
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace atk::ui {

ComparisonCompositeWidget::ComparisonCompositeWidget(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("ComparisonCompositeWidget"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
}

void ComparisonCompositeWidget::setFrameA(const media::VideoFrame& frame) { m_frameA = frame; invalidateComposite(); }
void ComparisonCompositeWidget::setFrameB(const media::VideoFrame& frame) { m_frameB = frame; invalidateComposite(); }
void ComparisonCompositeWidget::setMode(playback::CompareLayout mode)
{
    if (m_mode == mode) return;
    m_pan.suppressClick();
    m_draggingWipe = false;
    m_wipeBeforePress = -1;
    m_mode = mode;
    invalidateComposite();
}
void ComparisonCompositeWidget::setWipePosition(int value) { value = std::clamp(value, 0, 100); if (m_wipePosition == value) return; m_wipePosition = value; if (m_mode == playback::CompareLayout::Wipe) invalidateComposite(); }
void ComparisonCompositeWidget::setBlendAmount(int value) { value = std::clamp(value, 0, 100); if (m_blendAmount == value) return; m_blendAmount = value; if (m_mode == playback::CompareLayout::Blend) invalidateComposite(); }
void ComparisonCompositeWidget::fitImage() { m_transform.fit(); emit zoomChanged(m_transform.zoomRatio() * 100.0, true); update(); }
void ComparisonCompositeWidget::showActualSize() { m_transform.setActualSize(); emit zoomChanged(m_transform.zoomRatio() * 100.0, false); update(); }
void ComparisonCompositeWidget::zoomToPercent(qreal percent) { m_transform.setZoomRatioAt(percent / 100.0, rect().center()); emit zoomChanged(m_transform.zoomRatio() * 100.0, m_transform.isFit()); update(); }
void ComparisonCompositeWidget::zoomIn() { m_transform.zoomAt(ViewerTransform::kWheelStepFactor, rect().center()); emit zoomChanged(m_transform.zoomRatio() * 100.0, m_transform.isFit()); update(); }
void ComparisonCompositeWidget::zoomOut() { m_transform.zoomAt(1.0 / ViewerTransform::kWheelStepFactor, rect().center()); emit zoomChanged(m_transform.zoomRatio() * 100.0, m_transform.isFit()); update(); }
void ComparisonCompositeWidget::restoreTransform(const ViewerTransform& value) { m_transform = value; m_transform.setDevicePixelRatio(devicePixelRatioF()); m_transform.setViewportSize(size()); update(); }
void ComparisonCompositeWidget::setVideoOnlyPresentation(bool value) { m_videoOnlyPresentation = value; update(); }
void ComparisonCompositeWidget::setFlipHorizontal(bool flipped) { if (m_flipHorizontal == flipped) return; m_flipHorizontal = flipped; update(); }

QImage ComparisonCompositeWidget::compositeImages(const QImage& a, const QImage& b,
                                                   playback::CompareLayout mode, int amount)
{
    return playback::ComparisonCompositor::compose(a, b, mode, amount);
}

void ComparisonCompositeWidget::invalidateComposite()
{
    // Keep the transform available for zoom and hit testing immediately.
    // Compose once at paint time, after the A and B updates have coalesced.
    m_composite = {};
    syncTransform(m_transform.sourceSize().isEmpty());
    update();
}

void ComparisonCompositeWidget::syncTransform(bool reset)
{
    m_transform.setDevicePixelRatio(devicePixelRatioF());
    m_transform.setViewportSize(size());
    const QSize cell = m_frameA.image.isNull() ? m_frameB.image.size() : m_frameA.image.size();
    m_transform.setSourceSize(cell.isEmpty() ? QSize()
                                            : playback::ComparisonCompositor::canvasSize(cell, m_mode),
                              reset);
}

void ComparisonCompositeWidget::paintEvent(QPaintEvent*)
{
    m_footageBounds = {};
    QPainter painter(this);
    painter.fillRect(rect(), m_videoOnlyPresentation ? Qt::black : theme::viewerBackground());
    if (m_composite.isNull()) {
        if (!m_frameA.isValid() && !m_frameB.isValid()) return;
        const int amount = m_mode == playback::CompareLayout::Blend ? m_blendAmount : m_wipePosition;
        m_composite = compositeImages(m_frameA.image, m_frameB.image, m_mode, amount);
        if (m_composite.isNull()) return;
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_transform.zoomRatio() <= 1.0);
    const QRectF image = m_transform.imageRect();
    if (m_flipHorizontal) {
        painter.save();
        painter.translate(image.left() + image.right(), 0.0);
        painter.scale(-1.0, 1.0);
    }
    painter.drawImage(image, m_composite);
    if (m_flipHorizontal) painter.restore();
    if (m_mode == playback::CompareLayout::Wipe) {
        // The split sits at the same composite column the compositor used,
        // which is mirrored on screen when the picture is.
        const qreal offset = image.width() * m_wipePosition / 100.0;
        const qreal x = m_flipHorizontal ? image.right() - offset : image.left() + offset;
        painter.setPen(QPen(QColor(255, 255, 255, 170), 1));
        painter.drawLine(QPointF(x, image.top()), QPointF(x, image.bottom()));
    }
    if (m_frameA.isValid()) m_footageBounds = m_footage.paint(painter, image, m_frameA.frameIndex, m_footageRate);
    if (!m_videoOnlyPresentation && m_flipHorizontal) {
        // Same indicator as ViewerWidget: a mirrored comparison must never be
        // mistaken for the real one.
        painter.setPen(theme::textSecondary());
        QFont font = painter.font();
        font.setBold(true);
        painter.setFont(font);
        painter.drawText(rect().adjusted(10, 8, -10, -8), Qt::AlignTop | Qt::AlignRight,
                         tr("FLIPPED H"));
    }
}

void ComparisonCompositeWidget::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); syncTransform(); }
bool ComparisonCompositeWidget::event(QEvent* event)
{
    if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::UngrabMouse
        || event->type() == QEvent::Hide) {
        if (m_pan.active()) unsetCursor();
        m_pan.reset();
        m_draggingWipe = false;
        m_wipeBeforePress = -1;
    }
    return QWidget::event(event);
}

void ComparisonCompositeWidget::wheelEvent(QWheelEvent* event)
{
    m_pan.suppressClick();
    const qreal steps = event->angleDelta().y() / 120.0;
    if (!qFuzzyIsNull(steps)) {
        m_transform.zoomAt(std::pow(ViewerTransform::kWheelStepFactor, steps), event->position());
        update();
        event->accept();
    }
}

bool ComparisonCompositeWidget::onFootageCounter(const QPointF& position) const
{
    return m_frameA.isValid() && m_footage.visible && m_footageBounds.contains(position);
}

void ComparisonCompositeWidget::mousePressEvent(QMouseEvent* event)
{
    emit activated();
    m_wipeBeforePress = -1;
    if (m_pan.active()) {
        m_pan.suppressClick();
        event->accept();
    } else if (event->button() == Qt::MiddleButton) {
        if (!m_draggingWipe && event->buttons() == Qt::MiddleButton) {
            m_pan.begin(*event, m_frameA.isValid());
            setCursor(Qt::ClosedHandCursor);
        }
        event->accept();
    } else if (event->button() == Qt::LeftButton && m_mode == playback::CompareLayout::Wipe) {
        // A press on the footage counter belongs to its editor.
        if (!onFootageCounter(event->position())) {
            m_wipeBeforePress = m_wipePosition;
            m_draggingWipe = true;
            updateWipeFromPosition(event->position().x());
        }
        event->accept();
    }
}

void ComparisonCompositeWidget::panBy(const QPointF& delta)
{
    if (delta.isNull()) return;
    m_transform.panBy(delta);
    update();
}

void ComparisonCompositeWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (m_pan.active()) {
        panBy(m_pan.move(*event));
        event->accept();
    } else if (m_draggingWipe) {
        updateWipeFromPosition(event->position().x());
        event->accept();
    }
}

void ComparisonCompositeWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::MiddleButton && m_pan.active()) {
        const auto [delta, click] = m_pan.finish(*event);
        panBy(delta);
        unsetCursor();
        event->accept();
        if (click && rect().contains(event->pos()) && m_frameA.isValid()) emit playPauseRequested();
    } else if (event->button() == Qt::LeftButton && m_draggingWipe) {
        m_draggingWipe = false;
        event->accept();
    }
}

void ComparisonCompositeWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (m_pan.active()) {
        m_pan.suppressClick();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        // The first press already moved the split. Restore it before moving
        // the widget to the full-screen host, keeping single clicks immediate.
        m_draggingWipe = false;
        if (m_wipeBeforePress >= 0 && m_wipeBeforePress != m_wipePosition) {
            setWipePosition(m_wipeBeforePress);
            emit wipePositionChanged(m_wipePosition);
        }
        m_wipeBeforePress = -1;
        if (onFootageCounter(event->position()))
            emit footageOffsetRequested();
        else if (m_frameA.isValid() && event->modifiers() == Qt::NoModifier
                 && event->buttons() == Qt::LeftButton)
            emit videoFullScreenRequested();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void ComparisonCompositeWidget::updateWipeFromPosition(qreal x) { const QRectF image = m_transform.imageRect(); if (image.width() <= 0) return; const qreal offset = m_flipHorizontal ? image.right() - x : x - image.left(); const int value = std::clamp(qRound(offset * 100.0 / image.width()), 0, 100); setWipePosition(value); emit wipePositionChanged(value); }

} // namespace atk::ui
