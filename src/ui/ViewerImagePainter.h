#pragma once

#include <QImage>

class QPainter;

namespace atk::ui {

/// Display-only scaling shared by the viewer, tracing paper and comparison.
/// Keep just one reduction for repaints of a paused or held picture.
class ViewerImagePainter {
public:
    void draw(QPainter& painter, const QRectF& target, const QImage& source,
              qreal zoomRatio, bool flipped);

private:
    QImage m_reduced;
    qint64 m_sourceKey = 0;
};

} // namespace atk::ui
