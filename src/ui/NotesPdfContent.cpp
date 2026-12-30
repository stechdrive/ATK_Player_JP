#include "ui/NotesPdfContent.h"

#include "export/ReviewNotesPdf.h"
#include "ui/ApplicationSettings.h"
#include "ui/ExportUi.h"
#include "ui/ReviewAuthorPicker.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QVBoxLayout>
#include <cstdlib>

namespace atk::ui {

NotesPdfContent::NotesPdfContent(QVBoxLayout* output, QVBoxLayout* card, QWidget* parent, const QString& prefix,
                                 int tracingPaperPercent, const annotation::AuthorCounts& authors)
    : QObject(parent)
{
    m_paper = new QComboBox(parent);
    m_paper->setObjectName(prefix + QStringLiteral("Paper"));
    m_paper->addItem(tr("A4"), int(QPageSize::A4));
    m_paper->addItem(tr("US Letter"), int(QPageSize::Letter));
    const auto territory = QLocale().territory();
    if (territory == QLocale::UnitedStates || territory == QLocale::Canada || territory == QLocale::Mexico)
        m_paper->setCurrentIndex(1);
    auto* paperRow = exportui::addRow(output, parent, tr("Paper"), m_paper);
    paperRow->setStretchFactor(m_paper, 0);
    auto* layoutLabel = new QLabel(tr("Page layout"), parent);
    layoutLabel->setObjectName(QStringLiteral("ExportFieldLabel"));
    m_pageLayout = new QComboBox(parent);
    m_pageLayout->setObjectName(prefix + QStringLiteral("PageLayout"));
    m_pageLayout->addItem(tr("Compact (portrait)"));
    m_pageLayout->addItem(tr("Large images (landscape, auto-fit)"));
    m_pageLayout->setToolTip(tr("Landscape fits one or two images per page according to the notes. Both layouts keep the original resolution."));
    layoutLabel->setBuddy(m_pageLayout);
    paperRow->addWidget(layoutLabel);
    paperRow->addWidget(m_pageLayout, 1);

    m_authors = new ReviewAuthorPicker(authors, parent);
    m_reviewerLayout = new QComboBox(parent);
    m_reviewerLayout->setObjectName(QStringLiteral("ReviewAuthorLayout"));
    m_reviewerLayout->setAccessibleName(tr("Reviewer layout"));
    m_reviewerLayout->addItem(tr("Overlay on one image"), int(exporter::ReviewerLayout::Overlay));
    m_reviewerLayout->addItem(tr("Separate images in one PDF"), int(exporter::ReviewerLayout::SeparateImages));
    m_reviewerLayout->addItem(tr("Separate PDFs by reviewer"), int(exporter::ReviewerLayout::SeparateFiles));
    auto* people = exportui::addRow(card, parent, tr("Reviewers"), m_authors);
    people->addWidget(m_reviewerLayout, 1);
    connect(m_authors, &ReviewAuthorPicker::changed, this, &NotesPdfContent::filterChanged);
    connect(m_reviewerLayout, &QComboBox::currentIndexChanged, this, &NotesPdfContent::filterChanged);

    auto* notes = new QHBoxLayout;
    m_text = new QCheckBox(tr("Include text notes"), parent);
    m_text->setObjectName(prefix + QStringLiteral("IncludeText"));
    m_text->setToolTip(tr("Include F6 comments, including frames with comments only."));
    m_text->setChecked(true);
    m_resolved = new QCheckBox(tr("Include resolved notes"), parent);
    m_resolved->setObjectName(prefix + QStringLiteral("IncludeResolved"));
    m_resolved->setChecked(true);
    notes->addWidget(m_text);
    notes->addSpacing(12);
    notes->addWidget(m_resolved);
    notes->addStretch();
    card->addLayout(notes);
    m_drawingText = new QCheckBox(tr("Also list text from the image in the text column"), parent);
    m_drawingText->setObjectName(prefix + QStringLiteral("IncludeDrawingText"));
    m_drawingText->setToolTip(tr("Text drawn with D stays on the image even when this is off."));
    auto* drawingRow = new QHBoxLayout;
    drawingRow->addWidget(m_drawingText);
    drawingRow->addStretch();
    auto* compressionLabel = new QLabel(tr("Image compression"), parent);
    compressionLabel->setObjectName(QStringLiteral("ExportFieldLabel"));
    m_compression = new QComboBox(parent);
    m_compression->setObjectName(prefix + QStringLiteral("Compression"));
    m_compression->addItem(tr("Standard (JPEG)"));
    m_compression->addItem(tr("High fidelity (lossless)"));
    m_compression->setToolTip(tr("Both keep the original resolution. JPEG reduces file size. Lossless preserves the exact colours of the annotated image."));
    compressionLabel->setBuddy(m_compression);
    drawingRow->addWidget(compressionLabel);
    drawingRow->addWidget(m_compression);
    card->addLayout(drawingRow);

    m_frames = new QComboBox(parent);
    m_frames->setObjectName(prefix + QStringLiteral("FrameLabels"));
    m_frames->addItem(tr("Source frame and timecode"));
    m_frames->addItem(tr("Animation (follow footage counter)"));
    m_frames->setToolTip(tr("Animation counts follow each clip's start. Manual and EDL markers take priority."));
    auto* frameRow = exportui::addRow(card, parent, tr("Frame labels"), m_frames);
    m_sourceTc = new QCheckBox(tr("Also show source TC"), parent);
    m_sourceTc->setObjectName(prefix + QStringLiteral("SourceTC"));
    m_sourceTc->setChecked(true);
    m_sourceTc->setEnabled(false);
    frameRow->addWidget(m_sourceTc);
    m_tracingPaper = new QComboBox(parent);
    m_tracingPaper->setObjectName(prefix + QStringLiteral("TracingPaper"));
    for (int level : {0, 25, 50, 75, 100})
        m_tracingPaper->addItem(level == 0 ? tr("Off") : QStringLiteral("%1%").arg(level), level);
    m_tracingPaper->setToolTip(tr("Fade the pictures under the drawings, as tracing paper does in the viewer"));
    int nearest = 0;
    for (int i = 0; i < m_tracingPaper->count(); ++i)
        if (std::abs(m_tracingPaper->itemData(i).toInt() - tracingPaperPercent)
            < std::abs(m_tracingPaper->itemData(nearest).toInt() - tracingPaperPercent))
            nearest = i;
    m_tracingPaper->setCurrentIndex(nearest);
    auto* images = exportui::addRow(card, parent, tr("Tracing paper"), m_tracingPaper, 0);
    m_counter = new QCheckBox(tr("Show footage counter on pictures"), parent);
    m_counter->setObjectName(prefix + QStringLiteral("Footage"));
    m_counter->setToolTip(tr("Starts with the viewer setting each time. This choice only affects the current export. Drawings appear over the counter."));
    images->addWidget(m_counter);
    connect(m_frames, &QComboBox::currentIndexChanged, this, [this](int i) { m_sourceTc->setEnabled(i == 1); });
    connect(m_text, &QCheckBox::toggled, this, [this](bool on) {
        m_resolved->setEnabled(on);
        emit filterChanged();
    });
    connect(m_resolved, &QCheckBox::toggled, this, &NotesPdfContent::filterChanged);
}

void NotesPdfContent::setVisibleReviewers(const annotation::AuthorFilter& visible)
{
    m_authors->setVisibleFilter(visible);
}

void NotesPdfContent::setDefaults(const ApplicationSettings& settings)
{
    m_clipImagePriority = settings.reviewNotesImagePriority(false);
    m_playlistImagePriority = settings.reviewNotesImagePriority(true);
    m_pageLayout->setCurrentIndex(m_combined ? m_playlistImagePriority : m_clipImagePriority);
    m_compression->setCurrentIndex(settings.reviewNotesLosslessImages() ? 1 : 0);
    m_frames->setCurrentIndex(settings.reviewNotesAnimationFrames() ? 1 : 0);
    m_sourceTc->setChecked(settings.reviewNotesSourceTimecode());
    m_counter->setChecked(settings.footageOverlay().visible);
    setIncludeNoteText(settings.reviewNotesIncludeText());
    m_drawingText->setChecked(settings.reviewNotesIncludeDrawingText());
}

void NotesPdfContent::setCombined(bool combined)
{
    if (m_combined == combined) return;
    // Keep both edits in the open dialog. Only the exported mode is persisted.
    auto& previous = m_combined ? m_playlistImagePriority : m_clipImagePriority;
    previous = m_pageLayout->currentIndex() == 1;
    m_combined = combined;
    m_pageLayout->setCurrentIndex(m_combined ? m_playlistImagePriority : m_clipImagePriority);
}

void NotesPdfContent::setIncludeNoteText(bool include) { m_text->setChecked(include); }
bool NotesPdfContent::includeNoteText() const { return m_text->isChecked(); }
bool NotesPdfContent::includeResolved() const { return m_resolved->isChecked(); }

void NotesPdfContent::applyTo(exporter::ReviewNotesOptions& options) const
{
    options.pageSize = QPageSize(QPageSize::PageSizeId(m_paper->currentData().toInt()));
    options.imagePriority = m_pageLayout->currentIndex() == 1;
    options.losslessImages = m_compression->currentIndex() == 1;
    options.authors = m_authors->filter();
    options.reviewerLayout = exporter::ReviewerLayout(m_reviewerLayout->currentData().toInt());
    options.includeNoteText = includeNoteText();
    options.includeDrawingText = m_drawingText->isChecked();
    options.includeResolved = includeResolved();
    options.tracingPaperPercent = m_tracingPaper->currentData().toInt();
    options.animationFrames = m_frames->currentIndex() == 1;
    options.includeSourceTimecode = m_sourceTc->isChecked();
    options.includeFootage = m_counter->isChecked();
}

} // namespace atk::ui
