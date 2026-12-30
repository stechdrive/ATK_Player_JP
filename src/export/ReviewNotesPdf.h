#pragma once

#include "annotation/ReviewLayers.h"
#include "export/ExportSpec.h"
#include "review/FootageOverlay.h"

#include <QImage>
#include <QObject>
#include <QPageSize>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <memory>

namespace atk::exporter {

/// One frame of a Review Notes PDF: the picture with its drawings, and its notes.
struct ReviewNotesRow {
    qint64 frame = 0; // zero-based source frame
    QString timecode;
    QImage image;     // already annotated; any size, drawn aspect-correct
    QVector<annotation::FrameNote> notes;
    QString clipLabel;  // repeated on each row of a playlist PDF
    QString animationLabel; // empty for the original FRAME / TIMECODE mode
    QSize nativeSize; // for layout before the decoder delivers the picture
    QStringList drawingText; // readable copies of text burned into the picture
    QString reviewerLabel; // also identifies image-only rows
};

/// Everything the PDF shows, decided up front (immutable during writing).
struct ReviewNotesDocument {
    QString projectName;
    QString clipName;
    QString reviewers;      // shown in the title bar, e.g. "David, Selena"
    QString generatedText;  // e.g. "from Oct 10th, 2026, 09:12"
    QString footerLeft;     // e.g. "ATK Player 0.4.0"
    QPageSize pageSize = QPageSize(QPageSize::A4);
    /// Either F6 comments or copies of D text need the text column. Compact
    /// sheets use the full width for captioned pictures when both are off.
    bool includeNoteText = true;
    QVector<ReviewNotesRow> rows;
    bool imagePriority = false; // Landscape, one or two reviews per page.
    bool losslessImages = false; // Both modes keep native dimensions.
};

/// Lays out and writes a SyncSketch-style review notes PDF: a header block,
/// then one row per frame (picture on the left; frame, timecode, status and
/// notes on the right), keeping ordinary rows together, with page numbers
/// in the footer. Text and images are vector/embedded, so the PDF is
/// searchable and prints sharply.
class ReviewNotesPdfWriter {
public:
    /// Writes native pictures and selectable text, verifies the PDF, then
    /// replaces the target atomically. Never flatten a failed PDF to page images.
    static bool write(const ReviewNotesDocument& document, const QString& path, QString* error,
                      int* pages = nullptr);

    /// Structural check of a PDF: header, end marker, and every object where
    /// the cross-reference table says it is. Catches truncated or scrambled
    /// output before it replaces a good file.
    /// When exporting, also require a Unicode text map and native-size image
    /// objects for the supplied dimensions. Qt can reuse identical pictures.
    static bool verifyBytes(const QByteArray& data, QString* error, QSet<QSize> expectedPictures = {});
    static bool verify(const QString& path, QString* error);

    /// Which page each row lands on, given row heights and the space available
    /// on the first page (after the header) and on following pages. A row taller
    /// than a page gets a page of its own. Pure, for tests.
    static QVector<int> paginate(const QVector<qreal>& rowHeights, qreal firstPageSpace, qreal pageSpace);
};

/// Options chosen in the export dialog.
enum class ReviewerLayout { Overlay, SeparateImages, SeparateFiles };

struct ReviewNotesOptions {
    QString outputPath;
    QPageSize pageSize = QPageSize(QPageSize::A4);
    bool includeResolved = true;
    /// F6 comments determine whether comment-only frames are included.
    bool includeNoteText = true;
    /// Optional caption copies of D text. The drawings always stay in the image.
    bool includeDrawingText = false;
    bool combineClips = false;
    bool animationFrames = false;
    bool includeSourceTimecode = true;
    bool includeFootage = false;
    int tracingPaperPercent = 0; // white wash under the drawings, as in the viewer
    bool imagePriority = false; // Landscape is available for either file grouping.
    annotation::AuthorFilter authors;
    ReviewerLayout reviewerLayout = ReviewerLayout::Overlay;
    bool losslessImages = false;
};

/// Snapshot of one clip. Keep each counter and frame rate with its own source.
struct ReviewNotesSource {
    ExportSpec spec;
    review::FootageOverlay counter;
    QString clipLabel;

    QString animationLabel(qint64 frame) const;
    /// The picture already includes any tracing paper. Keep annotations
    /// above the optional counter and the original pixel dimensions intact.
    void paintReview(QImage& picture, const annotation::FrameAnnotation& overlay, bool includeFootage) const;
};

/// A worker owns the decoder and renders one picture at a time. The owner
/// thread embeds it and the selectable text before requesting the next one.
/// Shutdown order: cancel(), then wait() or destroy.
class ReviewNotesJob final : public QObject {
    Q_OBJECT

public:
    /// `spec` provides the source and its annotations snapshot (as for video
    /// export); `document` provides the header text.
    ReviewNotesJob(ExportSpec spec, ReviewNotesDocument header, ReviewNotesOptions options,
                   QObject* parent = nullptr);
    ReviewNotesJob(QVector<ReviewNotesSource> sources, ReviewNotesDocument header, ReviewNotesOptions options,
                   QObject* parent = nullptr);
    ~ReviewNotesJob() override;

    /// Frames that will become rows, in order: frames with drawings or with
    /// F6 comments that pass the resolved filter. Copies of D text never
    /// affect membership since their frames already have drawings.
    static QVector<qint64> framesToInclude(const annotation::SourceAnnotations& annotations, bool includeResolved,
                                           bool includeNoteText = true);

    /// Same selection for the dialog, output planning, captions and image.
    /// Separate rows stay in source frame order, then reviewer name order.
    static QVector<annotation::FrameAnnotation> reviewRows(const annotation::SourceAnnotations& annotations,
                                                            const ReviewNotesOptions& options);
    static QSet<QString> reviewers(const annotation::SourceAnnotations& annotations, const ReviewNotesOptions& options);

    void start();
    void cancel();
    void wait();
    bool isRunning() const;
    const ReviewNotesOptions& options() const { return m_options; }

signals:
    void progress(int percent);
    /// `outputPath` is where the PDF went: the chosen file, or "name (2).pdf"
    /// beside it when the chosen file could not be replaced (open elsewhere).
    void completed(const QString& outputPath, int pages);
    void cancelled();
    void failed(const QString& message);

private:
    struct State;
    void nextRow();
    void finish(const QString& error, const QString& saved = {});

    QVector<ReviewNotesSource> m_sources;
    ReviewNotesDocument m_header;
    ReviewNotesOptions m_options;
    std::atomic<bool> m_cancel{false};
    std::unique_ptr<State> m_state;
    quint64 m_run = 0;
};

} // namespace atk::exporter
