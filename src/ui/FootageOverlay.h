#pragma once

#include "media/MediaMetadata.h"
#include <QRectF>

class QPainter;

namespace atk::ui {

struct FootageOverlay {
    bool visible = true;
    bool oneBased = true;
    int offset = 0;
    bool left = false;
    int fontSize = 20;

    // Draw after the picture transform is restored. Even flipped or zoomed
    // footage keeps a legible counter inside the visible part of the image.
    // Return the painted bounds in widget coordinates for hit testing.
    QRectF paint(QPainter& painter, const QRectF& image, qint64 index, media::FrameRate rate) const;
};

} // namespace atk::ui
