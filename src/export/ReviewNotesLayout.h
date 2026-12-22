#pragma once

#include "export/ReviewNotesPdf.h"

#include <QColor>
#include <QFont>
#include <QRectF>
#include <QSizeF>

#include <optional>

class QPaintDevice;

namespace atk::exporter::noteslayout {

// All geometry is in PDF points. The device measures and prints the same glyphs.
constexpr int kResolution = 144;
constexpr qreal kMargin = 34;
constexpr qreal kRowGap = 12;
constexpr qreal kHeaderHeight = 92;
constexpr qreal kFooterHeight = 26;
constexpr qreal kLandscapeInset = 51;
constexpr qreal kLandscapeGap = 14;

inline const QColor kInk(40, 44, 52);
inline const QColor kMuted(91, 104, 119);
inline const QColor kAccent(13, 112, 105);
inline const QColor kBar(56, 60, 68);

QFont fontPt(qreal points);

struct TextRun {
    QString text;
    QFont font;
    QColor color;
    qreal x = 0;
};

struct TextLine {
    TextRun main;
    qreal height;
    qreal ascent;
    std::optional<TextRun> alongside; // author on the left or source TC on the right
};

struct RowPart {
    int row = 0;
    int page = 0;
    QRectF image; // empty for a continuation
    QPointF textOrigin;
    QVector<TextLine> lines;
    qreal ruleY = 0;
    qreal height = 0;
};

// Page planning never decodes or rescales a picture. Rows stay in source order.
QVector<RowPart> plan(const ReviewNotesDocument& doc, QSizeF page, QPaintDevice* device);

} // namespace atk::exporter::noteslayout
