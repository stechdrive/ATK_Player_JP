#include "export/ReviewNotesLayout.h"

#include <QCoreApplication>
#include <QFontMetricsF>
#include <QStringTokenizer>
#include <QTextLayout>

#include <algorithm>
#include <utility>

namespace atk::exporter::noteslayout {

/// A font whose size is `points` in the page's point coordinates. Fonts are
/// resolved against the PDF device (kResolution dpi) and the painter is scaled
/// from points to device pixels, so the nominal size compensates for both.
QFont fontPt(qreal points)
{
    // Common outline fonts first, so text embeds as a plain TrueType subset.
    QFont font;
    // Some fonts share CJK ideographs and Kangxi radicals in their glyph
    // map (e.g. 白 and ⽩). Prefer a face with distinct copyable characters.
    font.setFamilies({QStringLiteral("MS PGothic"), QStringLiteral("MS Gothic"), QStringLiteral("Arial"),
                      QStringLiteral("Helvetica"), QStringLiteral("Liberation Sans"), QStringLiteral("DejaVu Sans")});
    font.setStyleHint(QFont::SansSerif, QFont::PreferOutline);
    font.setPointSizeF(points * 72.0 / kResolution);
    // Synthetic bold draws a glyph twice in some Qt backends and can
    // duplicate both Japanese and ASCII characters on the clipboard.
    font.setWeight(QFont::Normal);
    return font;
}

namespace {

constexpr qreal mm(qreal value) { return value * 72 / 25.4; }

constexpr qreal kLinePitch = mm(5.5);
constexpr qreal kNoteGap = 7;
constexpr qreal kMinPictureMm = 140;

// A failed width trial can stop at the first overflowing line, even for a
// very long note. Only the final choice needs to lay out continuation pages.
bool appendText(QVector<TextLine>& lines, const QString& text, const QFont& font, const QColor& color,
                qreal width, QPaintDevice* device, qreal gap = 0, qreal minHeight = 0, int limit = -1)
{
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    for (const QStringView paragraph : QStringView(text).tokenize(QLatin1Char('\n'))) {
        QTextLayout layout(paragraph.toString(), font, device);
        layout.setTextOption(option);
        layout.beginLayout();
        for (;;) {
            QTextLine line = layout.createLine();
            if (!line.isValid()) break;
            if (limit >= 0 && lines.size() >= limit) {
                layout.endLayout();
                return false;
            }
            line.setLineWidth(width);
            lines.append({{paragraph.mid(line.textStart(), line.textLength()).toString(), font, color},
                          std::max(minHeight, line.height() + 1.5), line.ascent(), {}});
        }
        layout.endLayout();
    }
    if (!lines.isEmpty()) lines.last().height += gap;
    return true;
}

QSizeF pictureSize(const ReviewNotesRow& row)
{
    const auto size = row.image.isNull() ? row.nativeSize : row.image.size();
    return size.isEmpty() ? QSize(16, 9) : size;
}

void addCaption(QVector<TextLine>& caption, const ReviewNotesRow& row, qreal width,
                QPaintDevice* device, bool landscape)
{
    if (!row.clipLabel.isEmpty()) {
        const auto font = fontPt(landscape ? 12 : 11);
        const auto label = QFontMetricsF(font, device).elidedText(row.clipLabel.simplified(), Qt::ElideMiddle,
                                                                  width * 4);
        appendText(caption, label, font, landscape ? kInk : kAccent, width, device, landscape ? 6 : 3);
    }
    if (!row.reviewerLabel.isEmpty()) {
        const auto font = fontPt(landscape ? 11 : 10);
        const auto label = QFontMetricsF(font, device).elidedText(row.reviewerLabel.simplified(), Qt::ElideRight, width * 3);
        appendText(caption, label, font, kAccent, width, device, 3);
    }
    if (row.animationLabel.isEmpty()) {
        appendText(caption, QStringLiteral("FRAME  %1     TIMECODE  %2").arg(row.frame + 1).arg(row.timecode),
                   fontPt(11), kInk, width, device, 5);
    } else {
        appendText(caption, row.animationLabel, fontPt(13), landscape ? kAccent : kInk, width, device, 3);
        if (!row.timecode.isEmpty()) {
            const auto tc = QCoreApplication::translate("ReviewNotesPdf", "Source TC  %1").arg(row.timecode);
            const auto font = fontPt(9);
            const qreal x = width - QFontMetricsF(font, device).horizontalAdvance(tc);
            auto& last = caption.last();
            if (landscape && QFontMetricsF(last.main.font, device).horizontalAdvance(last.main.text) + 12 < x)
                last.alongside = TextRun{tc, font, kMuted, x};
            else
                appendText(caption, tc, font, kMuted, width, device, 4);
        }
    }
}

bool addNotes(QVector<TextLine>& notes, const ReviewNotesRow& row, qreal width,
              QPaintDevice* device, bool landscape, int limit)
{
    if (row.notes.isEmpty() && row.drawingText.isEmpty())
        return appendText(notes, QCoreApplication::translate("ReviewNotesPdf", "(drawing only)"),
                          fontPt(9), kMuted, width, device);
    const auto font = fontPt(landscape ? 12 : 10);
    const auto authorFont = fontPt(10);
    const qreal pitch = landscape ? kLinePitch : 0;
    for (const auto& note : row.notes) {
        const QString author = note.author.trimmed();
        // Long author names wrap inline. Never truncate a name to fit a label.
        const bool separate = landscape && !author.isEmpty()
            && QFontMetricsF(authorFont, device).horizontalAdvance(author) + 4 <= mm(12);
        const qreal indent = separate ? mm(12) : 0;
        QString text = note.text.trimmed();
        if (!author.isEmpty() && !separate) text.prepend(author + QStringLiteral(": "));
        const auto first = notes.size();
        if (!appendText(notes, text, font, note.resolved ? kMuted : kInk,
                        width - indent, device, kNoteGap, pitch, limit))
            return false;
        if (separate && notes.size() > first) {
            notes[first].alongside = TextRun{author, authorFont, note.resolved ? kMuted : kAccent};
            for (auto i = first; i < notes.size(); ++i) notes[i].main.x = indent;
        }
    }
    for (const auto& text : row.drawingText)
        if (!appendText(notes, QCoreApplication::translate("ReviewNotesPdf", "Drawing: %1").arg(text),
                        font, kInk, width, device, kNoteGap, pitch, limit)) return false;
    if (landscape && !notes.isEmpty()) notes.last().height -= kNoteGap;
    return true;
}

// If imageWidth is zero, reproduce the compact portrait layout. For landscape
// trials, a single unbroken row must fit, unless continuation was requested.
bool layoutRow(QVector<RowPart>& parts, const ReviewNotesRow& row, int index, qreal width,
               qreal height, QPaintDevice* device, bool withText, qreal imageWidth = 0,
               bool allowContinuation = true)
{
    const bool landscape = imageWidth > 0;
    const bool sideBySide = withText || landscape;
    const QSizeF size = pictureSize(row);
    if (!landscape) imageWidth = withText ? width * 0.45 : width;
    // A tall portrait may reach the bottom of the page before it fills the column.
    else imageWidth = std::min(imageWidth, height * size.width() / size.height());
    const qreal textX = sideBySide ? imageWidth + (landscape ? mm(8) : 14) : 0;
    const qreal textWidth = width - textX;
    QVector<TextLine> caption;
    addCaption(caption, row, textWidth, device, landscape);
    QVector<TextLine> notes;
    if (withText) {
        if (!row.notes.isEmpty() && std::all_of(row.notes.cbegin(), row.notes.cend(),
                                                [](const auto& n) { return n.resolved; }))
            appendText(caption, QStringLiteral("RESOLVED"), fontPt(8), kMuted, textWidth, device, 3);
        const int limit = allowContinuation ? -1 : int(height / kLinePitch);
        if (!addNotes(notes, row, textWidth, device, landscape, limit)) return false;
    }
    qreal captionHeight = 0;
    for (const auto& line : caption) captionHeight += line.height;
    qreal ruleY = 0;
    if (landscape && !notes.isEmpty()) {
        const auto noteTop = std::max(captionHeight + mm(6), mm(row.clipLabel.isEmpty() ? 15 : 22));
        ruleY = noteTop - mm(4);
        caption.last().height += noteTop - captionHeight;
        captionHeight = noteTop;
    }
    qsizetype next = 0;
    do {
        RowPart part;
        part.row = index;
        part.lines = caption;
        part.ruleY = ruleY;
        part.textOrigin = QPointF(textX, 0);
        part.height = captionHeight;
        if (next == 0) {
            const qreal top = sideBySide ? 0 : captionHeight;
            qreal imageHeight = height;
            if (!sideBySide) {
                // Portrait sheets without comments put the caption above the image.
                const bool pair = !row.clipLabel.isEmpty() && size.width() > size.height();
                const qreal slot = pair ? (height - kRowGap) / 2 : height;
                imageHeight = std::max(1.0, slot - top);
            } else if (!landscape) {
                imageHeight = std::min(imageWidth, height);
            }
            const auto fitted = size.scaled(imageWidth, imageHeight, Qt::KeepAspectRatio);
            part.image = QRectF(QPointF((imageWidth - fitted.width()) / 2, top), fitted);
        } else if (landscape) {
            // Keep the same line breaks and repeat the clip/frame on every continuation.
            part.textOrigin.setX(textX / 2);
        }
        const auto first = next;
        while (next < notes.size() && (next == first || part.height + notes[next].height <= height)) {
            part.height += notes[next].height;
            part.lines.append(notes[next++]);
        }
        part.height = std::max(part.height, part.image.bottom());
        if (!allowContinuation && (next < notes.size() || part.height > height)) return false;
        parts.append(std::move(part));
    } while (next < notes.size());
    return true;
}

QVector<RowPart> landscapePages(const ReviewNotesDocument& doc, QSizeF page, QPaintDevice* device)
{
    const qreal width = page.width() - 2 * kMargin;
    const qreal height = page.height() - 2 * kLandscapeInset;
    QVector<RowPart> result;
    int pageNumber = 0;
    int index = 0;
    while (index < doc.rows.size()) {
        QVector<RowPart> trial;
        const auto fit = [&](int row, qreal pictureWidth) {
            return layoutRow(trial, doc.rows[row], row, width, height, device, doc.includeNoteText,
                             pictureWidth, false);
        };
        // Try two consecutive reviews first. Both pictures use the same width.
        // Rewrap the comments at each width, including actual font metrics,
        // author gaps, line breaks and the extra caption of an EDL overlap.
        if (index + 1 < doc.rows.size()) {
            const auto a = pictureSize(doc.rows[index]);
            const auto b = pictureSize(doc.rows[index + 1]);
            for (qreal w = 150; w >= kMinPictureMm; w -= 2.5) {
                if (mm(w) * (a.height() / a.width() + b.height() / b.width()) + kLandscapeGap > height)
                    continue;
                if (fit(index, mm(w)) && fit(index + 1, mm(w))
                    && trial[0].height + kLandscapeGap + trial[1].height <= height)
                    break;
                trial.clear();
            }
        }
        if (!trial.isEmpty()) {
            for (auto& part : trial) part.page = pageNumber;
            result += std::move(trial);
            index += 2;
            ++pageNumber;
            continue;
        }
        // A single review gets as much room as possible, but never compress
        // its text or shrink an ordinary landscape image below 140 mm.
        for (qreal w = 180; w >= kMinPictureMm; w -= 5)
            if (fit(index, mm(w))) break;
        if (trial.isEmpty())
            layoutRow(trial, doc.rows[index], index, width, height, device, doc.includeNoteText, mm(kMinPictureMm));
        for (auto& part : trial) part.page = pageNumber++;
        result += std::move(trial);
        ++index;
    }
    return result;
}

} // namespace

QVector<RowPart> plan(const ReviewNotesDocument& doc, QSizeF page, QPaintDevice* device)
{
    if (doc.imagePriority) return landscapePages(doc, page, device);
    const qreal width = page.width() - 2 * kMargin;
    const qreal bodyHeight = page.height() - 2 * kMargin - kFooterHeight;
    QVector<RowPart> parts;
    for (int i = 0; i < doc.rows.size(); ++i)
        layoutRow(parts, doc.rows[i], i, width, bodyHeight - kHeaderHeight, device, doc.includeNoteText);
    QVector<qreal> heights;
    for (const auto& part : std::as_const(parts)) heights.append(part.height);
    const auto pages = ReviewNotesPdfWriter::paginate(heights, bodyHeight - kHeaderHeight, bodyHeight);
    for (int i = 0; i < parts.size(); ++i) parts[i].page = pages[i];
    return parts;
}

} // namespace atk::exporter::noteslayout
