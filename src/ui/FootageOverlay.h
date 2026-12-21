#pragma once

#include "media/MediaMetadata.h"
#include "timeline/FootageMarkers.h"
#include <QRectF>

class QFontMetricsF;
class QPainter;

namespace atk::ui {

struct FootageOverlay {
    bool visible = true;
    bool oneBased = true;
    int offset = 0;
    bool left = false;
    int fontSize = 20;
    timeline::FootageMarkers markers;
    bool reserveBurnIn = false; ///< Leave the bottom timecode/name strip clear on guides.

    qint64 numberAt(qint64 index) const;
    QString textAt(qint64 index, media::FrameRate rate, const QFontMetricsF* metrics = nullptr,
                   qreal availableWidth = 0) const;

    // Draw after the picture transform is restored. Even flipped or zoomed
    // footage keeps a legible counter inside the visible part of the image.
    // Return the painted bounds in widget coordinates for hit testing.
    QRectF paint(QPainter& painter, const QRectF& image, qint64 index, media::FrameRate rate) const;
};

} // namespace atk::ui
