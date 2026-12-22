#pragma once

#include "media/MediaMetadata.h"
#include "timeline/FootageMarkers.h"
#include <QRectF>
#include <optional>

class QFontMetricsF;
class QPainter;

namespace atk::review {

struct FootageOverlay {
    bool visible = true;
    bool oneBased = true;
    int offset = 0;
    bool left = false;
    // Lengths are in picture units, independent of the paint device.
    // A 1920 × 1080 frame uses the configured size in pixels.
    static constexpr qreal referenceShortSide = 1080.0;
    int fontSize = 20;
    timeline::FootageMarkers markers;
    bool reserveBurnIn = false; ///< Leave the bottom timecode/name strip clear on guides.
    // An explicit clip start counts from 001. Unset keeps the application's
    // signed offset and zero/one-based convention. Markers take precedence.
    std::optional<int> leaderFrames;

    bool inLeader(qint64 index) const;
    qint64 numberAt(qint64 index) const;
    QString textAt(qint64 index, media::FrameRate rate, const QFontMetricsF* metrics = nullptr,
                   qreal availableWidth = 0) const;

    // Draw after the picture transform is restored. Even flipped or zoomed
    // footage keeps a legible counter inside the visible part of the image.
    // Return the painted bounds in widget coordinates for hit testing.
    QRectF paint(QPainter& painter, const QRectF& image, qint64 index, media::FrameRate rate) const;
};

} // namespace atk::review
