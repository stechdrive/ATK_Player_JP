#include "export/ReviewNotesPdf.h"

#include <QCoreApplication>

#include "annotation/AnnotationRenderer.h"
#include "export/ExportRenderer.h"
#include "export/ReviewNotesLayout.h"
#include "export/ReviewPdfImages.h"
#include "platform/PlatformInfo.h"
#include "timeline/Timecode.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QPageLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <utility>

namespace atk::exporter {
using namespace noteslayout;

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

// Layout is known before decoding. Only the placement matrix scales a picture.
class PdfStream {
public:
    explicit PdfStream(const ReviewNotesDocument& doc) : m_doc(doc) {}

    bool begin(QString* error)
    {
        if (!m_output.open()) {
            if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF could not be started.");
            return false;
        }
        m_writer = std::make_unique<QPdfWriter>(m_output.layout());
        m_writer->setPageSize(m_doc.pageSize);
        if (m_doc.imagePriority) m_writer->setPageOrientation(QPageLayout::Landscape);
        m_writer->setPageMargins(QMarginsF(0, 0, 0, 0));
        m_writer->setResolution(kResolution);
        m_writer->setTitle(QCoreApplication::translate("ReviewNotesPdf", "Review Notes - %1").arg(m_doc.clipName));
        m_writer->setCreator(m_doc.footerLeft);
        if (!m_painter.begin(m_writer.get())) {
            if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF could not be started.");
            return false;
        }
        m_page = m_writer->pageLayout().fullRectPoints().size();
        m_width = m_page.width() - 2 * kMargin;
        m_parts = plan(m_doc, m_page, m_writer.get());
        startPage();
        return true;
    }

    bool append(int row, const pdfimages::Picture& image, QString* error)
    {
        while (m_next < m_parts.size() && m_parts[m_next].row == row) {
            if (m_parts[m_next].page != m_pageIndex) {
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
            if (m_doc.imagePriority && m_y > kLandscapeInset)
                drawRule(m_y - kLandscapeGap / 2);
            if (part.ruleY > 0)
                drawRule(m_y + part.ruleY, part.textOrigin.x(),
                         part.image.isEmpty() ? part.textOrigin.x() : 0);
            if (!part.image.isEmpty()) {
                if (image.size.isEmpty() || (m_doc.rows[row].nativeSize.isValid()
                                             && image.size != m_doc.rows[row].nativeSize)) {
                    if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The review image does not match the source resolution.");
                    return false;
                }
                if (image.bytes.isEmpty() || !m_output.draw(m_painter, part.image.translated(origin), image)) {
                    if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF could not be finished.");
                    return false;
                }
                m_imageSizes.insert(image.size);
            }
            QPointF pos = origin + part.textOrigin;
            for (const auto& line : part.lines) {
                const auto drawRun = [&](const TextRun& run) {
                    m_painter.setFont(run.font);
                    m_painter.setPen(run.color);
                    m_painter.drawText(pos + QPointF(run.x, line.ascent), run.text);
                };
                if (line.alongside && line.alongside->x < line.main.x) drawRun(*line.alongside);
                drawRun(line.main);
                if (line.alongside && line.alongside->x >= line.main.x) drawRun(*line.alongside);
                pos.ry() += line.height;
            }
            m_y += part.height + (m_doc.imagePriority ? kLandscapeGap : kRowGap);
        }
        return true;
    }

    int pageCount() const { return m_parts.isEmpty() ? 1 : m_parts.constLast().page + 1; }
    QString fileName() const { return m_output.fileName(); }
    QSet<QSize> imageSizes() const { return m_imageSizes; }

    bool end(QString* error)
    {
        finishPage();
        const bool ok = m_painter.end();
        m_writer.reset(); // finish the xref before verifying or copying it
        if (!ok || m_next != m_parts.size() || !m_output.finish()) {
            if (error) *error = QCoreApplication::translate("ReviewNotesPdf", "The PDF could not be finished.");
            return false;
        }
        return true;
    }

private:
    QString fit(const QString& text, qreal width) const
    {
        return QFontMetricsF(m_painter.font(), m_writer.get()).elidedText(text, Qt::ElideMiddle, width);
    }

    void drawRule(qreal y, qreal left = 0, qreal right = 0)
    {
        m_painter.setPen(QPen(QColor(200, 204, 210), 0.6));
        m_painter.drawLine(QPointF(kMargin + left, y), QPointF(m_page.width() - kMargin - right, y));
    }

    void landscapeHeader()
    {
        auto& p = m_painter;
        p.setFont(fontPt(13));
        p.setPen(kInk);
        QString title = QStringLiteral("REVIEW NOTES");
        if (m_next < m_parts.size() && m_parts[m_next].image.isEmpty())
            title += QCoreApplication::translate("ReviewNotesPdf", " (continued)");
        p.drawText(QPointF(kMargin, 33), title);
        const auto left = QFontMetricsF(p.font(), m_writer.get()).horizontalAdvance(title) + 16;

        p.setFont(fontPt(9));
        p.setPen(kMuted);
        const auto date = fit(m_doc.generatedText, m_width * 0.32);
        const auto dateWidth = QFontMetricsF(p.font(), m_writer.get()).horizontalAdvance(date);
        QStringList location{m_doc.projectName, m_doc.clipName};
        location.removeAll(QString());
        p.setFont(fontPt(10));
        p.drawText(QPointF(kMargin + left, 33),
                   fit(location.join(QStringLiteral("   /   ")), m_width - left - dateWidth - 16));
        p.setFont(fontPt(9));
        p.drawText(QPointF(kMargin + m_width - dateWidth, 33), date);
        drawRule(kLandscapeInset - 10);
        m_y = kLandscapeInset;
    }

    void startPage()
    {
        auto& p = m_painter;
        p.resetTransform();
        p.scale(kResolution / 72.0, kResolution / 72.0);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::LosslessImageRendering);
        if (m_doc.imagePriority)
            landscapeHeader();
        else
            m_y = kMargin;
        if (!m_doc.imagePriority && m_pageIndex == 0) {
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
        }
        if (m_doc.rows.isEmpty()) {
            p.setFont(fontPt(11));
            p.setPen(kMuted);
            p.drawText(QPointF(kMargin, m_y + 20), QCoreApplication::translate("ReviewNotesPdf", "There are no notes or drawings on this clip."));
        }
    }

    // Keep the PDF content stream in reading order for Select All / Copy.
    void finishPage()
    {
        auto& p = m_painter;
        const qreal fy = m_doc.imagePriority ? m_page.height() - kLandscapeInset + 10
                                             : m_page.height() - kMargin - kFooterHeight + 8;
        drawRule(fy);
        p.setFont(fontPt(8));
        p.setPen(kMuted);
        const QRectF band(kMargin, fy + 3, m_width, 14);
        p.drawText(band, Qt::AlignLeft | Qt::AlignVCenter, fit(m_doc.footerLeft, m_width * 0.38));
        p.drawText(band, Qt::AlignCenter, QStringLiteral("Page %1 of %2").arg(m_pageIndex + 1).arg(pageCount()));
        const auto right = m_doc.imagePriority && m_doc.includeNoteText && !m_doc.reviewers.isEmpty()
            ? QCoreApplication::translate("ReviewNotesPdf", "Notes by %1").arg(m_doc.reviewers)
            : m_doc.projectName;
        p.drawText(band, Qt::AlignRight | Qt::AlignVCenter, fit(right, m_width * 0.38));
    }

    const ReviewNotesDocument& m_doc;
    pdfimages::Output m_output;
    std::unique_ptr<QPdfWriter> m_writer;
    QPainter m_painter;
    QSizeF m_page;
    qreal m_width = 0;
    qreal m_y = 0;
    QVector<RowPart> m_parts;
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
        if (!stream.append(i, pdfimages::encode(doc.rows[i].image, doc.losslessImages), error)) return false;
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

QString ReviewNotesSource::animationLabel(qint64 frame) const
{
    if (counter.inLeader(frame))
        return QCoreApplication::translate("ReviewNotesPdf", "Leader %1/%2").arg(frame + 1).arg(*counter.leaderFrames);
    const auto text = counter.textAt(frame, spec.sourceA.metadata.frameRate);
    // Silent EDL intervals and missing rates must not manufacture a sheet number.
    if (text.isEmpty()) return QCoreApplication::translate("ReviewNotesPdf", "No counter (source frame %1)").arg(frame + 1);
    return text;
}

void ReviewNotesSource::paintReview(QImage& picture, const annotation::FrameAnnotation& overlay,
                                    bool includeFootage) const
{
    if (picture.isNull() || (!includeFootage && overlay.items.isEmpty())) return;
    QPainter painter(&picture);
    const QRectF target(QPointF(), picture.deviceIndependentSize());
    if (includeFootage) {
        auto readout = counter;
        readout.visible = true;
        readout.paint(painter, target, overlay.frame, spec.sourceA.metadata.frameRate);
    }
    annotation::AnnotationRenderer::paintFrame(painter, target, overlay);
}

namespace {

// Lives and is destroyed in the decoding thread. No decoders or GUI objects
// cross threads. The next frame is requested only after the last is embedded.
class RowRenderer final : public QObject {
public:
    QImage render(int sourceIndex, const ReviewNotesSource& source, const annotation::FrameAnnotation& overlay,
                  const ReviewNotesOptions& options, const std::atomic<bool>& cancel, QString* error)
    {
        if (sourceIndex != m_current) {
            m_renderer = std::make_unique<ExportRenderer>();
            ExportSpec spec = source.spec;
            spec.kind = ExportKind::CurrentFrame; // no even-size video padding
            spec.comparison = false;
            spec.burnIns = {};
            spec.annotations.clear(); // draw only this row's overlay after decoding
            spec.burnIns.tracingPaperPercent = options.tracingPaperPercent;
            spec.firstFrame = spec.lastFrame = -1;
            spec.sourceA.rangeStartFrame = 0;
            if (!m_renderer->open(spec, error)) return {};
            m_current = sourceIndex;
            m_frame = -1;
        }
        const qint64 frame = overlay.frame;
        // All reviewers at the same source frame share one unmarked decode.
        // QImage detaches on paint so no ink can leak between reviewers.
        if (m_frame != frame || m_picture.isNull()) {
            RenderedExportFrame out;
            if (!m_renderer->render(frame, out, error, [&cancel] { return cancel.load(); })) return {};
            if (out.sourceAFrameIndex != frame) {
                *error = QCoreApplication::translate("ReviewNotesPdf", "The requested review frame could not be decoded.");
                return {};
            }
            m_picture = std::move(out.image).convertToFormat(QImage::Format_RGB32);
            m_frame = frame;
        }
        QImage image = m_picture;
        source.paintReview(image, overlay, options.includeFootage);
        return image;
    }

    void release() { m_renderer.reset(); }

private:
    int m_current = -1;
    qint64 m_frame = -1;
    QImage m_picture;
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
    QVector<annotation::FrameAnnotation> overlays;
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

QVector<annotation::FrameAnnotation> ReviewNotesJob::reviewRows(const annotation::SourceAnnotations& annotations,
                                                                 const ReviewNotesOptions& options)
{
    QVector<annotation::FrameAnnotation> rows;
    for (const auto& frame : annotations.frames()) {
        auto visible = frame;
        if (!options.authors.all())
            visible.items.removeIf([&](const auto& item) { return !options.authors.accepts(item.author); });
        if (!options.includeNoteText) visible.notes.clear();
        else visible.notes.removeIf([&](const auto& note) {
            return !options.authors.accepts(note.author) || (!options.includeResolved && note.resolved);
        });
        if (visible.isEmpty()) continue;
        if (options.reviewerLayout == ReviewerLayout::Overlay) {
            rows.append(std::move(visible));
            continue;
        }
        QMap<QString, annotation::FrameAnnotation> separate;
        for (const auto& item : std::as_const(visible.items)) separate[item.author].items.append(item);
        for (const auto& note : std::as_const(visible.notes)) separate[note.author].notes.append(note);
        for (auto& part : separate) {
            part.frame = frame.frame;
            part.mediaTimeUs = frame.mediaTimeUs;
            rows.append(std::move(part));
        }
    }
    return rows;
}

QSet<QString> ReviewNotesJob::reviewers(const annotation::SourceAnnotations& annotations,
                                        const ReviewNotesOptions& options)
{
    QSet<QString> result;
    for (const auto& frame : annotations.frames()) {
        for (const auto& item : frame.items)
            if (options.authors.accepts(item.author)) result.insert(item.author);
        if (options.includeNoteText)
            for (const auto& note : frame.notes)
                if (options.authors.accepts(note.author) && (options.includeResolved || !note.resolved))
                    result.insert(note.author);
    }
    return result;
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
    m_header.imagePriority = m_options.imagePriority;
    m_header.rows.clear();
    m_state = std::make_unique<State>(m_header);
    for (int i = 0; i < m_sources.size(); ++i) {
        const auto& source = m_sources.at(i);
        const auto& spec = source.spec;
        auto rows = reviewRows(spec.annotations, m_options);
        for (auto& annotated : rows) {
            const auto frame = annotated.frame;
            ReviewNotesRow row;
            row.frame = frame;
            row.nativeSize = spec.sourceA.metadata.resolution;
            row.clipLabel = source.clipLabel;
            if (m_options.animationFrames)
                row.animationLabel = source.animationLabel(frame);
            if (!m_options.animationFrames || m_options.includeSourceTimecode)
                row.timecode = timeline::timecode::fromFrame(frame, spec.sourceA.metadata.frameRate);
            row.notes = std::move(annotated.notes);
            const bool separate = m_options.reviewerLayout != ReviewerLayout::Overlay;
            const auto displayName = [](const QString& author) {
                return author.isEmpty() ? QCoreApplication::translate("ReviewNotesPdf", "Anonymous") : author;
            };
            QStringList drawingAuthors;
            for (const auto& item : std::as_const(annotated.items)) {
                const auto name = displayName(item.author);
                if (!drawingAuthors.contains(name)) drawingAuthors.append(name);
                if (m_options.includeDrawingText && item.tool == annotation::AnnotationTool::Text
                    && item.opacity > 0 && item.color.alpha() > 0 && !item.text.trimmed().isEmpty())
                    row.drawingText.append(separate || item.author.isEmpty() ? item.text
                        : QStringLiteral("%1 / %2").arg(name, item.text));
            }
            if (separate) {
                row.reviewerLabel = drawingAuthors.isEmpty() ? displayName(row.notes.first().author) : drawingAuthors.first();
            } else if (drawingAuthors.size() > 1 || (!annotated.items.isEmpty() && !annotated.items.first().author.isEmpty())) {
                row.reviewerLabel = QCoreApplication::translate("ReviewNotesPdf", "Drawings by %1")
                                        .arg(drawingAuthors.join(QStringLiteral(", ")));
            }
            m_header.rows.append(std::move(row));
            m_state->sourceForRow.append(i);
            m_state->overlays.append(std::move(annotated));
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
    const auto overlay = m_state->overlays.at(row);
    QMetaObject::invokeMethod(worker, [this, worker, run, index, overlay] {
        const auto& source = m_sources.at(index);
        QString why;
        const auto frame = m_cancel ? QImage() : worker->render(index, source, overlay, m_options, m_cancel, &why);
        if (frame.isNull() && why.isEmpty()) why = QCoreApplication::translate("ReviewNotesPdf", "The requested review frame could not be decoded.");
        auto image = m_cancel || !why.isEmpty() ? pdfimages::Picture{} : pdfimages::encode(frame, m_options.losslessImages);
        if (image.bytes.isEmpty() && why.isEmpty()) why = QCoreApplication::translate("ReviewNotesPdf", "The PDF could not be finished.");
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
