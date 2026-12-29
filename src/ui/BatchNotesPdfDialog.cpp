#include "ui/BatchNotesPdfDialog.h"

#include "ui/ExportUi.h"
#include "ui/ClipLeaderMenu.h"
#include "ui/NotesPdfContent.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>
#include <algorithm>

namespace atk::ui {

// A filtered row must be unchecked for export. Restore its previous choice
// when comments or resolved notes make it eligible again.
constexpr int kWasCheckedBeforeFilter = Qt::UserRole + 1;

BatchNotesPdfDialog::BatchNotesPdfDialog(QVector<BatchNotesClip> clips, const QString& initialFolder,
                                         int tracingPaperPercent, QWidget* parent)
    : QDialog(parent), m_clips(std::move(clips)), m_initialFolder(initialFolder)
{
    setObjectName(QStringLiteral("BatchNotesPdfDialog"));
    setWindowTitle(tr("Export Notes PDFs for Playlist"));
    setStyleSheet(exportui::styleSheet());
    setMinimumWidth(600);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    m_summary = exportui::addHeader(root, this, QStringLiteral("PDF"), tr("Export Notes PDFs for Playlist"), QString());
    m_summary->setObjectName(QStringLiteral("BatchNotesSummary"));
    auto* body = exportui::addBody(root);

    body->setContentsMargins(16, 10, 16, 10);
    body->setSpacing(8);
    auto* clipsCard = exportui::addCard(body, this, tr("Clips"));
    m_layout = new QComboBox(this);
    m_layout->setObjectName(QStringLiteral("BatchNotesLayout"));
    m_layout->addItem(tr("One PDF per clip"));
    m_layout->addItem(tr("One continuous PDF in playlist order"));
    exportui::addRow(clipsCard, this, tr("File grouping"), m_layout);
    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("BatchNotesClips"));
    m_list->setMinimumHeight(90);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    for (int i = 0; i < m_clips.size(); ++i) {
        auto* item = new QListWidgetItem(m_list);
        item->setData(Qt::UserRole, i);
        item->setCheckState(Qt::Unchecked);
    }
    clipsCard->addWidget(m_list);
    auto* selectRow = new QHBoxLayout;
    auto* selectAll = new QPushButton(tr("Select All"), this);
    selectAll->setObjectName(QStringLiteral("BatchNotesSelectAll"));
    auto* selectNone = new QPushButton(tr("Select None"), this);
    selectNone->setObjectName(QStringLiteral("BatchNotesSelectNone"));
    selectRow->addWidget(selectAll);
    selectRow->addWidget(selectNone);
    selectRow->addStretch(1);
    m_leader = new QPushButton(tr("First frame for selected rows…"), this);
    m_leader->setObjectName(QStringLiteral("BatchNotesLeader"));
    m_leader->setToolTip(tr("Select rows with Shift or Ctrl. Changes to checked clips are applied to the project on export."));
    m_leader->setEnabled(false);
    selectRow->addWidget(m_leader);
    clipsCard->addLayout(selectRow);

    auto* output = exportui::addCard(body, this, tr("Output"));
    auto* where = new QWidget(this);
    where->setObjectName(QStringLiteral("ExportRow"));
    auto* whereRow = new QHBoxLayout(where);
    whereRow->setContentsMargins(0, 0, 0, 0);
    m_folder = new QLineEdit(where);
    m_folder->setObjectName(QStringLiteral("BatchNotesFolder"));
    m_folder->setPlaceholderText(tr("Choose a folder when exporting"));
    auto* browseButton = new QPushButton(tr("Browse…"), where);
    browseButton->setObjectName(QStringLiteral("BatchNotesBrowse"));
    whereRow->addWidget(m_folder, 1);
    whereRow->addWidget(browseButton);
    exportui::addRow(output, this, tr("Folder"), where);

    annotation::AuthorCounts authors;
    for (const auto& clip : std::as_const(m_clips)) annotation::countAuthors(authors, clip.annotations);
    m_content = new NotesPdfContent(output, output, this, QStringLiteral("BatchNotes"), tracingPaperPercent, authors);
    m_openWhenDone = new QCheckBox(tr("Open the folder when it is done"), this);
    m_openWhenDone->setObjectName(QStringLiteral("BatchNotesOpenWhenDone"));
    m_openWhenDone->setChecked(true);
    m_export = exportui::addFooter(root, this, tr("Export PDFs"), m_openWhenDone);
    m_export->setObjectName(QStringLiteral("BatchNotesExport"));

    connect(browseButton, &QPushButton::clicked, this, &BatchNotesPdfDialog::browse);
    connect(m_layout, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_content->setCombined(index == 1);
        refresh();
    });
    connect(m_leader, &QPushButton::clicked, this, &BatchNotesPdfDialog::editLeaders);
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this] {
        m_leader->setEnabled(!m_list->selectedItems().isEmpty());
    });
    connect(selectAll, &QPushButton::clicked, this, [this] {
        m_refreshing = true;
        for (int i = 0; i < m_list->count(); ++i)
            if (m_list->item(i)->flags() & Qt::ItemIsEnabled) m_list->item(i)->setCheckState(Qt::Checked);
        m_refreshing = false;
        refresh();
    });
    connect(selectNone, &QPushButton::clicked, this, [this] {
        m_refreshing = true;
        for (int i = 0; i < m_list->count(); ++i) {
            auto* item = m_list->item(i);
            item->setData(kWasCheckedBeforeFilter, false);
            item->setCheckState(Qt::Unchecked);
        }
        m_refreshing = false;
        refresh();
    });
    connect(m_list, &QListWidget::itemChanged, this, [this] { if (!m_refreshing) refresh(); });
    connect(m_content, &NotesPdfContent::filterChanged, this, &BatchNotesPdfDialog::refresh);

    // Every clip with something to list starts ticked.
    m_refreshing = true;
    for (int i = 0; i < m_list->count(); ++i) {
        const BatchNotesClip& clip = m_clips.at(i);
        if (clip.unavailableReason.isEmpty() && framesFor(clip) > 0) m_list->item(i)->setCheckState(Qt::Checked);
    }
    m_refreshing = false;
    refresh();
    resize(680, std::min(730, screen()->availableGeometry().height() - 80));
}

int BatchNotesPdfDialog::framesFor(const BatchNotesClip& clip) const
{
    return int(exporter::ReviewNotesJob::reviewRows(clip.annotations, options()).size());
}

QVector<QUuid> BatchNotesPdfDialog::chosenClips() const
{
    QVector<QUuid> chosen;
    for (int i = 0; i < m_list->count(); ++i) {
        const QListWidgetItem* item = m_list->item(i);
        if ((item->flags() & Qt::ItemIsEnabled) && item->checkState() == Qt::Checked)
            chosen.append(m_clips.at(item->data(Qt::UserRole).toInt()).id);
    }
    return chosen;
}

project::ClipLeaders BatchNotesPdfDialog::changedLeaders() const
{
    project::ClipLeaders result;
    for (const auto& id : chosenClips())
        if (m_leaders.contains(id)) result.insert(id, m_leaders.value(id));
    return result;
}

void BatchNotesPdfDialog::editLeaders()
{
    const auto items = m_list->selectedItems();
    QList<std::optional<int>> values;
    for (const auto* item : items) {
        const auto& clip = m_clips.at(item->data(Qt::UserRole).toInt());
        values.append(m_leaders.value(clip.id, clip.leaderFrames));
    }
    if (values.isEmpty()) return;
    ClipLeaderMenu menu(values, false, this);
    auto* choice = menu.exec(m_leader->mapToGlobal(m_leader->rect().bottomLeft()));
    std::optional<int> frames;
    if (!menu.readChoice(choice, frames)) return;
    for (const auto* item : items) {
        const auto& clip = m_clips.at(item->data(Qt::UserRole).toInt());
        if (clip.leaderFrames == frames) m_leaders.remove(clip.id);
        else m_leaders.insert(clip.id, frames);
    }
    refresh();
}

QString BatchNotesPdfDialog::folder() const
{
    const QString path = QDir::fromNativeSeparators(m_folder->text().trimmed());
    return path.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

exporter::ReviewNotesOptions BatchNotesPdfDialog::options() const
{
    exporter::ReviewNotesOptions options;
    options.combineClips = m_layout->currentIndex() == 1;
    m_content->applyTo(options);
    return options;
}

void BatchNotesPdfDialog::setOpenFolderWhenDone(bool open) { m_openWhenDone->setChecked(open); }
bool BatchNotesPdfDialog::openFolderWhenDone() const { return m_openWhenDone->isChecked(); }
void BatchNotesPdfDialog::setVisibleReviewers(const annotation::AuthorFilter& visible)
{
    m_content->setVisibleReviewers(visible);
}

void BatchNotesPdfDialog::setDefaults(const ApplicationSettings& settings) { m_content->setDefaults(settings); }
void BatchNotesPdfDialog::setIncludeNoteText(bool include) { m_content->setIncludeNoteText(include); }
bool BatchNotesPdfDialog::includeNoteText() const { return m_content->includeNoteText(); }

bool BatchNotesPdfDialog::browse()
{
    const QString current = folder();
    const QString path = QFileDialog::getExistingDirectory(this, tr("Export Notes PDFs to"),
                                                          current.isEmpty() ? m_initialFolder : current);
    if (path.isEmpty()) return false;
    m_folder->setText(QDir::toNativeSeparators(path));
    return true;
}

void BatchNotesPdfDialog::accept()
{
    // Use the project folder only as the starting point for the picker.
    if (chosenClips().isEmpty()) return;
    if (folder().isEmpty() && !browse()) return;
    QDialog::accept();
}

void BatchNotesPdfDialog::refresh()
{
    const auto current = options();
    const bool split = current.reviewerLayout == exporter::ReviewerLayout::SeparateFiles;
    int unavailable = 0;
    int files = 0;
    QSet<QString> authors;
    // Counts follow the content choices; a clip left with nothing to list
    // cannot be chosen.
    m_refreshing = true;
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem* item = m_list->item(i);
        const BatchNotesClip& clip = m_clips.at(item->data(Qt::UserRole).toInt());
        const int frames = framesFor(clip);
        const bool usable = clip.unavailableReason.isEmpty() && frames > 0;
        if (!clip.unavailableReason.isEmpty() && frames > 0) ++unavailable;
        const QString detail = !clip.unavailableReason.isEmpty() ? clip.unavailableReason
                             : frames == 0 ? tr("nothing to list")
                             : current.reviewerLayout != exporter::ReviewerLayout::Overlay ? tr("%1 images").arg(frames)
                                           : tr("%n frame(s)", nullptr, frames);
        QString text = QStringLiteral("%1. %2 — %3").arg(i + 1).arg(clip.name, detail);
        if (usable) {
            text += QStringLiteral("  ·  ") + ClipLeaderMenu::description(m_leaders.value(clip.id, clip.leaderFrames));
            if (clip.hasMarkers) text += tr(" (markers take priority)");
            if (m_leaders.contains(clip.id)) text += QStringLiteral(" *");
        }
        item->setText(text);
        item->setToolTip(text);
        Qt::ItemFlags flags = item->flags();
        if (!usable && flags.testFlag(Qt::ItemIsEnabled)) {
            item->setData(kWasCheckedBeforeFilter, item->checkState() == Qt::Checked);
            item->setCheckState(Qt::Unchecked);
        } else if (usable && !flags.testFlag(Qt::ItemIsEnabled)) {
            item->setCheckState(item->data(kWasCheckedBeforeFilter).toBool() ? Qt::Checked : Qt::Unchecked);
        }
        flags.setFlag(Qt::ItemIsEnabled, usable);
        flags.setFlag(Qt::ItemIsUserCheckable, usable);
        item->setFlags(flags);
        if (usable && split && item->checkState() == Qt::Checked) {
            const auto names = exporter::ReviewNotesJob::reviewers(clip.annotations, current);
            files += int(names.size());
            authors.unite(names);
        }
    }
    m_refreshing = false;

    const int chosen = int(chosenClips().size());
    QString summary = chosen == 0 ? tr("Choose the clips to export.")
        : m_layout->currentIndex() == 1 ? tr("%n clip(s) in one continuous PDF.", nullptr, chosen)
                                        : tr("%n PDF(s) will be saved, one per clip.", nullptr, chosen);
    if (chosen && split)
        summary = tr("%1 PDFs by reviewer.").arg(current.combineClips ? authors.size() : files);
    if (unavailable > 0)
        summary += tr("  Skipping %1 unavailable clips. Their reviews stay in the project.").arg(unavailable);
    if (!changedLeaders().isEmpty()) summary += tr("  * Clip starts will be updated in the project.");
    m_summary->setText(summary);
    m_export->setEnabled(chosen > 0);
}

} // namespace atk::ui
