#include "ui/ReviewNotesDialog.h"

#include "ui/ExportUi.h"
#include "ui/NotesPdfContent.h"

#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace atk::ui {

ReviewNotesDialog::ReviewNotesDialog(const annotation::SourceAnnotations& annotations,
                                     const QString& suggestedPath, int tracingPaperPercent, QWidget* parent,
                                     bool hasPlaybackRange)
    : QDialog(parent), m_annotations(annotations), m_hasPlaybackRange(hasPlaybackRange)
{
    setObjectName(QStringLiteral("ReviewNotesDialog"));
    setWindowTitle(tr("Export Notes PDF"));
    setStyleSheet(exportui::styleSheet());
    setMinimumWidth(660);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    m_summary = exportui::addHeader(root, this, QStringLiteral("PDF"), tr("Export Notes PDF"), QString());
    m_summary->setObjectName(QStringLiteral("ReviewNotesSummary"));
    auto* body = exportui::addBody(root);

    auto* output = exportui::addCard(body, this, tr("Output"));
    auto* where = new QWidget(this);
    where->setObjectName(QStringLiteral("ExportRow"));
    auto* whereRow = new QHBoxLayout(where);
    whereRow->setContentsMargins(0, 0, 0, 0);
    m_destination = new QLineEdit(QDir::toNativeSeparators(suggestedPath), where);
    m_destination->setObjectName(QStringLiteral("ReviewNotesDestination"));
    auto* browseButton = new QPushButton(tr("Browse…"), where);
    whereRow->addWidget(m_destination, 1);
    whereRow->addWidget(browseButton);
    exportui::addRow(output, this, tr("Save to"), where);

    auto* content = exportui::addCard(body, this, tr("Content"));
    annotation::AuthorCounts authors;
    annotation::countAuthors(authors, m_annotations);
    m_content = new NotesPdfContent(output, content, this, QStringLiteral("ReviewNotes"), tracingPaperPercent, authors);
    m_openWhenDone = new QCheckBox(tr("Open the PDF when it is done"), this);
    m_openWhenDone->setObjectName(QStringLiteral("ReviewNotesOpenWhenDone"));
    m_openWhenDone->setChecked(true);
    m_export = exportui::addFooter(root, this, tr("Export PDF"), m_openWhenDone);
    m_export->setObjectName(QStringLiteral("ReviewNotesExport"));
    connect(browseButton, &QPushButton::clicked, this, &ReviewNotesDialog::browse);
    connect(m_content, &NotesPdfContent::filterChanged, this, &ReviewNotesDialog::refreshSummary);
    connect(m_destination, &QLineEdit::textChanged, this, &ReviewNotesDialog::refreshSummary);
    refreshSummary();
}

QString ReviewNotesDialog::destination() const
{
    QString path = QDir::fromNativeSeparators(m_destination->text().trimmed());
    if (path.isEmpty()) return {};
    if (!path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) path += QStringLiteral(".pdf");
    return QFileInfo(path).absoluteFilePath();
}

exporter::ReviewNotesOptions ReviewNotesDialog::options() const
{
    exporter::ReviewNotesOptions options;
    options.outputPath = destination();
    m_content->applyTo(options);
    return options;
}

void ReviewNotesDialog::setOpenWhenDone(bool open) { m_openWhenDone->setChecked(open); }
bool ReviewNotesDialog::openWhenDone() const { return m_openWhenDone->isChecked(); }
void ReviewNotesDialog::setVisibleReviewers(const annotation::AuthorFilter& visible)
{
    m_content->setVisibleReviewers(visible);
}

void ReviewNotesDialog::setDefaults(const ApplicationSettings& settings) { m_content->setDefaults(settings); }
void ReviewNotesDialog::setIncludeNoteText(bool include) { m_content->setIncludeNoteText(include); }
bool ReviewNotesDialog::includeNoteText() const { return m_content->includeNoteText(); }
void ReviewNotesDialog::browse()
{
    QString path = QFileDialog::getSaveFileName(this, tr("Export Review Notes"), destination(),
                                                tr("PDF Document (*.pdf)"));
    if (!path.isEmpty()) m_destination->setText(QDir::toNativeSeparators(path));
}

void ReviewNotesDialog::refreshSummary()
{
    const auto current = options();
    const auto frames = exporter::ReviewNotesJob::reviewRows(m_annotations, current).size();
    const bool split = current.reviewerLayout == exporter::ReviewerLayout::SeparateFiles;
    m_openWhenDone->setText(split ? tr("Open the folder when it is done") : tr("Open the PDF when it is done"));
    if (frames > 0 && split) {
        const auto names = exporter::ReviewNotesJob::reviewers(m_annotations, current);
        m_summary->setText(tr("%1 PDFs. Reviewer names will be appended to the filename.").arg(names.size()));
    } else if (frames > 0 && current.reviewerLayout == exporter::ReviewerLayout::SeparateImages) {
        m_summary->setText(tr("%1 images in one PDF, grouped by frame and reviewer.").arg(frames));
    } else {
        m_summary->setText(frames == 0 ? (current.includeNoteText ? tr("No frames have drawings or notes yet.")
                                                   : tr("No frames have drawings yet."))
                                       : tr("%n frame(s) will be listed.", nullptr, int(frames)));
    }
    if (m_hasPlaybackRange)
        m_summary->setText(tr("The PDF covers the full clip, including frames outside In/Out.")
                           + QLatin1Char('\n') + m_summary->text());
    m_export->setEnabled(frames > 0 && !destination().isEmpty());
}

} // namespace atk::ui
