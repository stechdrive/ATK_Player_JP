#include "export/ReviewNotesPdf.h"

#include <QCoreApplication>

#include "export/ExportRenderer.h"
#include "platform/PlatformInfo.h"
#include "timeline/Timecode.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QTextLayout>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <utility>

namespace atk::exporter {
namespace {

// Layout in PDF points (1/72 inch); the writer maps them to its resolution.
constexpr qreal kMargin = 34.0;
constexpr qreal kRowGap = 12.0;
constexpr qreal kHeaderHeight = 92.0;
constexpr qreal kFooterHeight = 26.0;
constexpr int kResolution = 144; // PDF device resolution (dpi)
const QColor kInk(40, 44, 52);
const QColor kMuted(91, 104, 119);
const QColor kAccent(13, 112, 105);
const QColor kBar(56, 60, 68);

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

QString noteText(const annotation::FrameNote& note)
{
    const QString author = note.author.trimmed();
    return author.isEmpty() ? note.text.trimmed() : author + QStringLiteral(": ") + note.text.trimmed();
}

struct TextLine {
    QString text;
    QFont font;
    QColor color;
    qreal height = 0;
    qreal ascent = 0;
};

// Measure the very lines we will print, including explicit newlines in notes
// and the two simultaneous counts of a dissolve. No page-sized text bitmap.
void appendText(QVector<TextLine>& lines, const QString& text, const QFont& font, const QColor& color,
                qreal width, QPaintDevice* device, qreal gap = 0)
{
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    for (const QString& paragraph : text.split(QLatin1Char('\n'))) {
        QTextLayout layout(paragraph, font, device);
        layout.setTextOption(option);
        layout.beginLayout();
        for (;;) {
            QTextLine line = layout.createLine();
            if (!line.isValid()) break;
            line.setLineWidth(width);
            lines.append({paragraph.mid(line.textStart(), line.textLength()), font, color,
                          line.height() + 1.5, line.ascent()});
        }
        layout.endLayout();
    }
    if (!lines.isEmpty()) lines.last().height += gap;
}

struct RowPart {
    int row = 0;
    QRectF image;
    QPointF textOrigin;
    QVector<TextLine> lines;
    qreal height = 0;
};

void layoutRow(QVector<RowPart>& parts, const ReviewNotesRow& row, int index, qreal width,
               qreal height, QPaintDevice* device, bool withText)
{
    const qreal imageWidth = withText ? width * 0.45 : width;
    const qreal textWidth = withText ? width - imageWidth - 14 : width;
    const auto size = row.image.isNull() ? row.nativeSize : row.image.size();
    QVector<TextLine> caption;
    if (!row.clipLabel.isEmpty()) {
        const auto font = fontPt(11);
        const auto label = QFontMetricsF(font, device).elidedText(row.clipLabel.simplified(), Qt::ElideMiddle,
                                                                  textWidth * 4);
        appendText(caption, label, font, kAccent, textWidth, device, 3);
    }
    if (row.animationLabel.isEmpty()) {
        appendText(caption, QStringLiteral("FRAME  %1     TIMECODE  %2").arg(row.frame + 1).arg(row.timecode),
                   fontPt(11), kInk, textWidth, device, 5);
    } else {
        appendText(caption, row.animationLabel, fontPt(13), kInk, textWidth, device, 3);
        if (!row.timecode.isEmpty())
            appendText(caption, QCoreApplication::translate("ReviewNotesPdf", "Source TC  %1").arg(row.timecode), fontPt(9), kMuted, textWidth, device, 4);
    }
    QVector<TextLine> notes;
    if (withText) {
        if (row.notes.isEmpty() && row.drawingText.isEmpty())
            appendText(notes, QCoreApplication::translate("ReviewNotesPdf", "(drawing only)"), fontPt(9), kMuted, textWidth, device);
        if (!row.notes.isEmpty() && std::all_of(row.notes.cbegin(), row.notes.cend(),
                                                [](const auto& n) { return n.resolved; }))
            appendText(caption, QStringLiteral("RESOLVED"), fontPt(8), kMuted, textWidth, device, 3);
        for (const auto& note : row.notes)
            appendText(notes, noteText(note), fontPt(10), note.resolved ? kMuted : kInk, textWidth, device, 7);
        for (const auto& text : row.drawingText)
            appendText(notes, QCoreApplication::translate("ReviewNotesPdf", "Drawing: %1").arg(text),
                       fontPt(10), kInk, textWidth, device, 7);
    }
    qreal captionHeight = 0;
    for (const auto& line : caption) captionHeight += line.height;
    qsizetype next = 0;
    do {
        RowPart part;
        part.row = index;
        part.lines = caption;
        part.textOrigin = QPointF(withText ? imageWidth + 14 : 0, 0);
        part.height = captionHeight;
        // Only unusually long notes continue. Keep their identification on
        // the following page, without embedding a second copy of the image.
        if (next == 0) {
            const qreal top = withText ? 0 : captionHeight;
            // Leave room for two landscape pictures on a continuous
            // images-only sheet. Portraits still get the full page height.
            const bool pair = !withText && !row.clipLabel.isEmpty() && size.width() > size.height();
            const qreal slotHeight = pair ? (height - kRowGap) / 2 : height;
            const qreal imageHeight = withText ? std::min(imageWidth, height) : std::max(1.0, slotHeight - top);
            const auto fitted = QSizeF(size.isEmpty() ? QSize(16, 9) : size)
                                    .scaled(imageWidth, imageHeight, Qt::KeepAspectRatio);
            part.image = QRectF(QPointF((imageWidth - fitted.width()) / 2, top), fitted);
        }
        const auto first = next;
        while (next < notes.size() && (next == first || part.height + notes[next].height <= height)) {
            part.height += notes[next].height;
            part.lines.append(notes[next++]);
        }
        part.height = std::max(part.height, part.image.bottom());
        parts.append(std::move(part));
    } while (next < notes.size());
}

} // namespace

QVector<int> ReviewNotesPdfWriter::paginate(const QVector<qreal>& rowHeights, qreal firstPageSpace, qreal pageSpace)
{
    QVector<int> pages;
    pages.reserve(rowHeights.size());
    int page = 0;
    qreal remaining = firstPageSpace;
    bool pageEmpty = true;
    for (qreal height : rowHeights) {
        // Rows never split: move to a new page unless this one is still empty.
        if (height > remaining && !pageEmpty) {
            ++page;
            remaining = pageSpace;
            pageEmpty = true;
        }
        pages.append(page);
        remaining -= height + kRowGap;
        pageEmpty = false;
    }
    return pages;
}

namespace {

// Layout is known before decoding. QPdfWriter receives one original-sized
// RGB image per illustrated row. Only the PDF placement matrix scales it.
class PdfStream {
public:
    explicit PdfStream(const ReviewNotesDocument& doc) : m_doc(doc) {}

    bool begin(QString* error)
    {
        if (!m_file.open()) {
            if (error) *error = m_file.errorString();
            return false;
        }
        m_writer = std::make_unique<QPdfWriter>(&m_file);
        m_writer->setPageSize(m_doc.pageSize);
        m_writer->setPageMargins(QMarginsF(0, 0, 0, 0));
        m_writer->setResolution(kResolution);
        m_writer->setTitle(QCoreApplication::translate("ReviewNotesPdf", "Review Notes - %1").arg(m_doc.clipName));
        m_writer->setCreator(m_doc.footerLeft);
        if (!m_painter.begin(m_writer.get())) {
            if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF could not be started.");
            return false;
        }
        m_page = m_doc.pageSize.size(QPageSize::Point);
        m_width = m_page.width() - 2 * kMargin;
        const qreal bodyHeight = m_page.height() - 2 * kMargin - kFooterHeight;
        for (int i = 0; i < m_doc.rows.size(); ++i)
            layoutRow(m_parts, m_doc.rows[i], i, m_width, bodyHeight - kHeaderHeight,
                      m_writer.get(), m_doc.includeNoteText);
        QVector<qreal> heights;
        for (const auto& part : std::as_const(m_parts)) heights.append(part.height);
        m_pages = ReviewNotesPdfWriter::paginate(heights, bodyHeight - kHeaderHeight, bodyHeight);
        startPage();
        return true;
    }

    bool append(int row, const QImage& image, QString* error)
    {
        while (m_next < m_parts.size() && m_parts[m_next].row == row) {
            if (m_pages[m_next] != m_pageIndex) {
                finishPage();
                if (!m_writer->newPage()) {
                    if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF could not be finished.");
                    return false;
                }
                ++m_pageIndex;
                startPage();
            }
            const auto& part = m_parts[m_next++];
            const QPointF origin(kMargin, m_y);
            if (!part.image.isEmpty()) {
                if (image.isNull() || (m_doc.rows[row].nativeSize.isValid()
                                       && image.size() != m_doc.rows[row].nativeSize)) {
                    if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The review image does not match the source resolution.");
                    return false;
                }
                m_painter.drawImage(part.image.translated(origin), image);
                m_imageSizes.insert(image.size());
            }
            QPointF pos = origin + part.textOrigin;
            for (const auto& line : part.lines) {
                m_painter.setFont(line.font);
                m_painter.setPen(line.color);
                m_painter.drawText(pos + QPointF(0, line.ascent), line.text);
                pos.ry() += line.height;
            }
            m_y += part.height + kRowGap;
        }
        return true;
    }

    int pageCount() const { return m_pages.isEmpty() ? 1 : m_pages.constLast() + 1; }
    QString fileName() const { return m_file.fileName(); }
    QSet<QSize> imageSizes() const { return m_imageSizes; }

    bool end(QString* error)
    {
        finishPage();
        const bool ok = m_painter.end();
        m_writer.reset(); // finish the xref before verifying or copying it
        if (!ok || m_next != m_parts.size() || !m_file.flush() || m_file.error() != QFile::NoError) {
            if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF could not be finished.");
            return false;
        }
        m_file.close();
        return true;
    }

private:
    QString fit(const QString& text, qreal width) const
    {
        return QFontMetricsF(m_painter.font(), m_writer.get()).elidedText(text, Qt::ElideMiddle, width);
    }

    void startPage()
    {
        auto& p = m_painter;
        p.resetTransform();
        p.scale(kResolution / 72.0, kResolution / 72.0);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::LosslessImageRendering);
        m_y = kMargin;
        if (m_pageIndex == 0) {
            p.setPen(kInk);
            p.setFont(fontPt(24));
            const QString title = QStringLiteral("REVIEW NOTES");
            p.drawText(QPointF(kMargin, m_y + 25), title);
            const qreal titleWidth = QFontMetricsF(p.font(), m_writer.get()).horizontalAdvance(title);
            p.setFont(fontPt(9));
            p.setPen(kMuted);
            p.drawText(QRectF(kMargin, m_y + 10, m_width, 20), Qt::AlignRight | Qt::AlignVCenter,
                       fit(m_doc.generatedText, m_width - titleWidth - 12));
            p.setFont(fontPt(13));
            p.drawText(QPointF(kMargin, m_y + 46), fit(m_doc.projectName, m_width));
            const QRectF bar(kMargin, m_y + 56, m_width, 21);
            p.fillRect(bar, kBar);
            p.setPen(Qt::white);
            p.setFont(fontPt(9));
            const bool authors = m_doc.includeNoteText && !m_doc.reviewers.isEmpty();
            p.drawText(bar.adjusted(6, 0, -6, 0), Qt::AlignLeft | Qt::AlignVCenter,
                       fit(m_doc.clipName, authors ? m_width * 0.59 : m_width - 12));
            if (authors) {
                p.setPen(QColor(213, 221, 230));
                p.drawText(bar.adjusted(6, 0, -6, 0), Qt::AlignRight | Qt::AlignVCenter,
                           fit(QCoreApplication::translate("ReviewNotesPdf", "Notes by %1").arg(m_doc.reviewers), m_width * 0.36));
            }
            m_y += kHeaderHeight;
            if (m_doc.rows.isEmpty()) {
                p.setFont(fontPt(11));
                p.setPen(kMuted);
                p.drawText(QPointF(kMargin, m_y + 20), QCoreApplication::translate("ReviewNotesPdf", "There are no notes or drawings on this clip."));
            }
        }
    }

    // Keep the PDF content stream in reading order for Select All / Copy.
    void finishPage()
    {
        auto& p = m_painter;
        const qreal fy = m_page.height() - kMargin - kFooterHeight + 8;
        p.setPen(QPen(QColor(200, 204, 210), 0.6));
        p.drawLine(QPointF(kMargin, fy), QPointF(m_page.width() - kMargin, fy));
        p.setFont(fontPt(8));
        p.setPen(kMuted);
        const QRectF band(kMargin, fy + 3, m_width, 14);
        p.drawText(band, Qt::AlignLeft | Qt::AlignVCenter, fit(m_doc.footerLeft, m_width * 0.38));
        p.drawText(band, Qt::AlignCenter, QStringLiteral("Page %1 of %2").arg(m_pageIndex + 1).arg(pageCount()));
        p.drawText(band, Qt::AlignRight | Qt::AlignVCenter, fit(m_doc.projectName, m_width * 0.38));
    }

    const ReviewNotesDocument& m_doc;
    QTemporaryFile m_file;
    std::unique_ptr<QPdfWriter> m_writer;
    QPainter m_painter;
    QSizeF m_page;
    qreal m_width = 0;
    qreal m_y = 0;
    QVector<RowPart> m_parts;
    QVector<int> m_pages;
    QSet<QSize> m_imageSizes;
    int m_pageIndex = 0;
    int m_next = 0;
};

bool copyPdf(QFile& verified, const QString& path, QString* error, const std::atomic<bool>* cancel = nullptr)
{
    QSaveFile file(path);
    if (verified.seek(0) && file.open(QIODevice::WriteOnly)) {
        qint64 written = 0;
        while (!verified.atEnd()) {
            if (cancel && *cancel) return false;
            const auto chunk = verified.read(1024 * 1024);
            if (chunk.isEmpty() || file.write(chunk) != chunk.size()) break;
            written += chunk.size();
        }
        if (written == verified.size() && file.error() == QFile::NoError && !(cancel && *cancel)
            && file.commit()) return true;
    }
    if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "Could not save %1 (%2).").arg(QDir::toNativeSeparators(path), file.errorString());
    return false;
}

bool openVerified(QFile& file, QString* error, const QSet<QSize>& expectedPictures = {})
{
    // Keep even a large playlist bounded in RAM. The xref check touches the
    // trailer and object headers, not every byte of every embedded image.
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF did not come out right (it could not be read back).");
        return false;
    }
    auto* bytes = file.map(0, file.size());
    const auto data = bytes ? QByteArray::fromRawData(reinterpret_cast<const char*>(bytes), file.size())
                            : file.readAll();
    const bool ok = ReviewNotesPdfWriter::verifyBytes(data, error, expectedPictures);
    if (bytes) file.unmap(bytes);
    return ok;
}

} // namespace

bool ReviewNotesPdfWriter::write(const ReviewNotesDocument& doc, const QString& path, QString* error, int* pages)
{
    PdfStream stream(doc);
    if (!stream.begin(error)) return false;
    for (int i = 0; i < doc.rows.size(); ++i)
        if (!stream.append(i, doc.rows[i].image, error)) return false;
    if (!stream.end(error)) return false;
    if (pages) *pages = stream.pageCount();
    QFile file(stream.fileName());
    return openVerified(file, error, stream.imageSizes()) && copyPdf(file, path, error);
}

bool ReviewNotesPdfWriter::verify(const QString& path, QString* error)
{
    QFile file(path);
    return openVerified(file, error);
}

bool ReviewNotesPdfWriter::verifyBytes(const QByteArray& data, QString* error, QSet<QSize> expectedPictures)
{
    auto fail = [&](const QString& why) {
        if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF did not come out right (%1).").arg(why);
        return false;
    };
    if (!data.startsWith("%PDF-")) return fail(QCoreApplication::translate("ReviewNotesPdf", "no PDF header"));
    if (!data.right(1024).contains("%%EOF")) return fail(QCoreApplication::translate("ReviewNotesPdf", "it is incomplete"));
    // The cross-reference table must be where the trailer says, and every
    // object it lists must start at its recorded offset.
    const qsizetype start = data.lastIndexOf("startxref");
    if (start < 0) return fail(QCoreApplication::translate("ReviewNotesPdf", "no cross-reference"));
    bool ok = false;
    const qsizetype xref = data.mid(start + 9, 24).trimmed().split('\n').value(0).trimmed().toLongLong(&ok);
    if (!ok || xref < 0 || xref >= data.size() || !data.mid(xref, 4).startsWith("xref"))
        return fail(QCoreApplication::translate("ReviewNotesPdf", "the cross-reference is misplaced"));
    qsizetype at = data.indexOf('\n', xref) + 1;
    int checked = 0;
    bool needsUnicode = !expectedPictures.isEmpty();
    while (at > 0 && at < data.size() && !data.mid(at, 7).startsWith("trailer")) {
        const qsizetype lineEnd = data.indexOf('\n', at);
        if (lineEnd < 0) return fail(QCoreApplication::translate("ReviewNotesPdf", "the cross-reference is cut short"));
        const QList<QByteArray> head = data.mid(at, lineEnd - at).trimmed().split(' ');
        if (head.size() != 2) return fail(QCoreApplication::translate("ReviewNotesPdf", "the cross-reference is malformed"));
        const qint64 first = head[0].toLongLong(&ok);
        if (!ok) return fail(QCoreApplication::translate("ReviewNotesPdf", "the cross-reference is malformed"));
        const qint64 count = head[1].toLongLong(&ok);
        if (!ok || count < 0 || count > 10000000) return fail(QCoreApplication::translate("ReviewNotesPdf", "the cross-reference is malformed"));
        at = lineEnd + 1;
        for (qint64 i = 0; i < count; ++i, at += 20) {
            const QByteArray entry = data.mid(at, 20);
            if (entry.size() < 18) return fail(QCoreApplication::translate("ReviewNotesPdf", "the cross-reference is cut short"));
            if (entry.at(17) != 'n') continue; // free entry
            const qint64 offset = entry.left(10).toLongLong(&ok);
            if (!ok || offset <= 0 || offset >= data.size()) return fail(QCoreApplication::translate("ReviewNotesPdf", "an object is missing"));
            const QByteArray expected = QByteArray::number(first + i) + ' ';
            if (!data.mid(offset, expected.size()).startsWith(expected) || !data.mid(offset, 32).contains(" obj"))
                return fail(QCoreApplication::translate("ReviewNotesPdf", "an object is out of place"));
            if (needsUnicode || !expectedPictures.isEmpty()) {
                // Inspect Qt's object dictionaries at their verified offsets.
                // Never search an image stream for PDF keywords.
                auto object = data.mid(offset, 1024);
                for (const auto* boundary : {">>", "endobj", "stream"}) {
                    const auto end = object.indexOf(boundary);
                    if (end >= 0) object.truncate(end);
                }
                if (object.contains("/ToUnicode")) needsUnicode = false;
                if (object.contains("/Subtype /Image")) {
                    static const QRegularExpression width(QStringLiteral("/Width\\s+(\\d+)"));
                    static const QRegularExpression height(QStringLiteral("/Height\\s+(\\d+)"));
                    const auto header = QString::fromLatin1(object);
                    expectedPictures.remove(QSize(width.match(header).captured(1).toInt(),
                                                   height.match(header).captured(1).toInt()));
                }
            }
            ++checked;
        }
    }
    if (checked == 0) return fail(QCoreApplication::translate("ReviewNotesPdf", "it has no content"));
    if (needsUnicode) return fail(QCoreApplication::translate("ReviewNotesPdf", "missing text mapping"));
    if (!expectedPictures.isEmpty())
        return fail(QCoreApplication::translate("ReviewNotesPdf", "missing original-size image"));
    return true;
}

// --- Job ---------------------------------------------------------------------

namespace {

QString animationLabel(const review::FootageOverlay& counter, qint64 frame, media::FrameRate rate)
{
    if (counter.inLeader(frame))
        return QCoreApplication::translate("ReviewNotesPdf", "Leader %1/%2").arg(frame + 1).arg(*counter.leaderFrames);
    const auto text = counter.textAt(frame, rate);
    // Silent EDL intervals and missing rates must not manufacture a sheet number.
    if (text.isEmpty()) return QCoreApplication::translate("ReviewNotesPdf", "No counter (source frame %1)").arg(frame + 1);
    return QCoreApplication::translate("ReviewNotesPdf", "Animation  %1").arg(text);
}

// Lives and is destroyed in the decoding thread. No decoders or GUI objects
// cross threads. The next frame is requested only after the last is embedded.
class RowRenderer final : public QObject {
public:
    QImage render(int sourceIndex, const ReviewNotesSource& source, qint64 frame,
                  const ReviewNotesOptions& options, const std::atomic<bool>& cancel, QString* error)
    {
        if (sourceIndex != m_current) {
            m_renderer = std::make_unique<ExportRenderer>();
            ExportSpec spec = source.spec;
            spec.kind = ExportKind::CurrentFrame; // no even-size video padding
            spec.comparison = false;
            spec.burnIns = {};
            spec.burnIns.annotations = true;
            spec.burnIns.tracingPaperPercent = options.tracingPaperPercent;
            spec.firstFrame = spec.lastFrame = -1;
            spec.sourceA.rangeStartFrame = 0;
            if (!m_renderer->open(spec, error)) return {};
            m_current = sourceIndex;
        }
        RenderedExportFrame out;
        if (!m_renderer->render(frame, out, error, [&cancel] { return cancel.load(); })) return {};
        if (out.sourceAFrameIndex != frame) {
            *error = QCoreApplication::translate("ReviewNotesPdf", "The requested review frame could not be decoded.");
            return {};
        }
        QImage image = std::move(out.image).convertToFormat(QImage::Format_RGB32);
        if (options.includeFootage && !image.isNull()) {
            auto counter = source.counter;
            counter.visible = true;
            // Size the same counter relative to the printed picture. The
            // painter's logical window changes, never the source pixels.
            QPainter p(&image);
            constexpr int referenceWidth = 680;
            p.setWindow(0, 0, referenceWidth, std::max(1, qRound(double(image.height()) * referenceWidth / image.width())));
            counter.paint(p, p.window(), frame, source.spec.sourceA.metadata.frameRate);
        }
        return image;
    }

    void release() { m_renderer.reset(); }

private:
    int m_current = -1;
    std::unique_ptr<ExportRenderer> m_renderer;
};

QString saveVerified(const QString& tempPath, QString target, const QSet<QSize>& sizes,
                     const std::atomic<bool>& cancel, QString* error)
{
    QFile file(tempPath);
    if (!openVerified(file, error, sizes)) return {};
    if (platform::PlatformInfo::isFileOpenElsewhere(target)) {
        const QString sibling = numberedSibling(target);
        if (!sibling.isEmpty()) target = sibling;
    }
    if (copyPdf(file, target, error, &cancel)) return target;
    // A file can be opened between the check and the atomic replacement.
    const QString sibling = !cancel && QFileInfo::exists(target) ? numberedSibling(target) : QString();
    if (!sibling.isEmpty() && copyPdf(file, sibling, error, &cancel)) return sibling;
    return {};
}

} // namespace

struct ReviewNotesJob::State {
    explicit State(const ReviewNotesDocument& doc) : pdf(doc)
    {
        renderer = new RowRenderer;
        renderer->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, renderer, &QObject::deleteLater);
        thread.start();
    }

    ~State()
    {
        thread.quit();
        thread.wait();
    }

    QThread thread;
    RowRenderer* renderer = nullptr;
    PdfStream pdf;
    QVector<int> sourceForRow;
    int row = 0;
};

ReviewNotesJob::ReviewNotesJob(ExportSpec spec, ReviewNotesDocument header, ReviewNotesOptions options,
                               QObject* parent)
    : ReviewNotesJob(QVector<ReviewNotesSource>{{std::move(spec), {}, {}}},
                     std::move(header), std::move(options), parent)
{
}

ReviewNotesJob::ReviewNotesJob(QVector<ReviewNotesSource> sources, ReviewNotesDocument header,
                               ReviewNotesOptions options, QObject* parent)
    : QObject(parent), m_sources(std::move(sources)), m_header(std::move(header)), m_options(std::move(options))
{
}

ReviewNotesJob::~ReviewNotesJob()
{
    cancel();
    wait();
}

QVector<qint64> ReviewNotesJob::framesToInclude(const annotation::SourceAnnotations& annotations,
                                                bool includeResolved, bool includeNoteText)
{
    QVector<qint64> frames;
    for (const annotation::FrameAnnotation& frame : annotations.frames()) {
        if (!includeNoteText) {
            if (frame.hasDrawings()) frames.append(frame.frame);
            continue;
        }
        const bool openNote = std::any_of(frame.notes.cbegin(), frame.notes.cend(),
                                          [&](const annotation::FrameNote& n) { return includeResolved || !n.resolved; });
        if (frame.hasDrawings() || openNote) frames.append(frame.frame);
    }
    return frames;
}

void ReviewNotesJob::start()
{
    if (m_state) return;
    m_cancel = false;
    ++m_run;
    // Either source of text needs the text column. Only F6 changes the frame filter.
    m_header.includeNoteText = m_options.includeNoteText || m_options.includeDrawingText;
    if (!m_options.includeNoteText) m_header.reviewers.clear();
    m_header.pageSize = m_options.pageSize;
    m_header.rows.clear();
    m_state = std::make_unique<State>(m_header);
    for (int i = 0; i < m_sources.size(); ++i) {
        const auto& source = m_sources.at(i);
        const auto& spec = source.spec;
        const auto frames = framesToInclude(spec.annotations, m_options.includeResolved, m_options.includeNoteText);
        for (const auto frame : frames) {
            ReviewNotesRow row;
            row.frame = frame;
            row.nativeSize = spec.sourceA.metadata.resolution;
            row.clipLabel = source.clipLabel;
            if (m_options.animationFrames)
                row.animationLabel = animationLabel(source.counter, frame, spec.sourceA.metadata.frameRate);
            if (!m_options.animationFrames || m_options.includeSourceTimecode)
                row.timecode = timeline::timecode::fromFrame(frame, spec.sourceA.metadata.frameRate);
            const auto& annotated = *spec.annotations.find(frame);
            if (m_options.includeNoteText) {
                for (const auto& note : annotated.notes)
                    if (m_options.includeResolved || !note.resolved) row.notes.append(note);
            }
            if (m_options.includeDrawingText) {
                for (const auto& item : annotated.items)
                    if (item.tool == annotation::AnnotationTool::Text && item.opacity > 0
                        && item.color.alpha() > 0 && !item.text.trimmed().isEmpty())
                        row.drawingText.append(item.text);
            }
            m_header.rows.append(std::move(row));
            m_state->sourceForRow.append(i);
        }
    }
    QMetaObject::invokeMethod(this, [this, run = m_run] {
        if (!m_state || run != m_run) return;
        QString error;
        if (m_cancel || !m_state->pdf.begin(&error)) { finish(error); return; }
        nextRow();
    }, Qt::QueuedConnection);
}

void ReviewNotesJob::cancel() { m_cancel = true; }

void ReviewNotesJob::wait()
{
    if (!m_state) return;
    // A synchronous shutdown must not require event delivery on this thread.
    cancel();
    m_state.reset();
}

bool ReviewNotesJob::isRunning() const { return bool(m_state); }

void ReviewNotesJob::nextRow()
{
    if (m_cancel) { finish({}); return; }
    const auto run = m_run;
    auto* worker = m_state->renderer;
    const int row = m_state->row;
    if (row == m_header.rows.size()) {
        QString error;
        if (!m_state->pdf.end(&error)) { finish(error); return; }
        const auto path = m_state->pdf.fileName();
        QMetaObject::invokeMethod(worker, [this, worker, run, path, sizes = m_state->pdf.imageSizes()] {
            worker->release();
            QString why;
            const auto saved = saveVerified(path, m_options.outputPath, sizes, m_cancel, &why);
            QMetaObject::invokeMethod(this, [this, run, saved, why] {
                if (m_state && run == m_run) finish(why, saved);
            }, Qt::QueuedConnection);
        }, Qt::QueuedConnection);
        emit progress(95);
        return;
    }

    const int index = m_state->sourceForRow.at(row);
    const qint64 frame = m_header.rows.at(row).frame;
    QMetaObject::invokeMethod(worker, [this, worker, run, index, frame] {
        const auto& source = m_sources.at(index);
        QString why;
        auto image = m_cancel ? QImage() : worker->render(index, source, frame, m_options, m_cancel, &why);
        if (image.isNull() && why.isEmpty()) why = QCoreApplication::translate("ReviewNotesPdf", "The requested review frame could not be decoded.");
        if (!why.isEmpty() && !source.clipLabel.isEmpty()) why.prepend(source.clipLabel + QStringLiteral(": "));
        QMetaObject::invokeMethod(this, [this, run, image = std::move(image), why] {
            if (!m_state || run != m_run) return;
            QString error = why;
            if (m_cancel || !error.isEmpty() || !m_state->pdf.append(m_state->row, image, &error)) {
                finish(error);
                return;
            }
            ++m_state->row;
            emit progress(int(90.0 * m_state->row / m_header.rows.size()));
            if (m_state && run == m_run) nextRow();
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void ReviewNotesJob::finish(const QString& error, const QString& saved)
{
    const int pages = m_state->pdf.pageCount();
    m_state.reset();
    if (!saved.isEmpty()) {
        emit progress(100);
        emit completed(saved, pages);
    } else if (m_cancel) {
        emit cancelled();
    } else {
        emit failed(error + QCoreApplication::translate("ReviewNotesPdf", " Nothing was saved."));
    }
}

} // namespace atk::exporter
