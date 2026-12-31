#pragma once

#include <QImage>

class QPainter;

namespace atk::ui {

struct DisplayMapping;

/// Display-only scaling shared by the viewer, tracing paper and comparison.
/// Keep just one reduction for repaints of a paused or held picture.
class ViewerImagePainter {
public:
    void drawForDisplay(QPainter& painter, const QRectF& target, const QImage& source,
                        qreal zoomRatio, bool flipped, const QSize& viewport,
                        const DisplayMapping& mapping);

private:
    void blit(QPainter& painter, const QRectF& target, const QImage& source,
              qreal zoomRatio, bool flipped);
    bool drawPrecise(QPainter& painter, const QRectF& target, const QImage& source,
                     qreal zoomRatio, bool flipped, const QSize& viewport, const DisplayMapping& mapping);
    QImage m_preciseStage;
    QImage m_reduced;
    QImage m_display;
    qint64 m_sourceKey = 0;
};

} // namespace atk::ui
