#include "ui/ReviewMergeDialog.h"

#include "annotation/ReviewLayers.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace atk::ui {
namespace {

QTableWidget* table(QWidget* parent, const QStringList& columns)
{
    auto* widget = new QTableWidget(0, int(columns.size()), parent);
    widget->setHorizontalHeaderLabels(columns);
    widget->verticalHeader()->hide();
    widget->verticalHeader()->setMinimumSectionSize(32);
    widget->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    widget->setEditTriggers(QAbstractItemView::NoEditTriggers);
    widget->setSelectionBehavior(QAbstractItemView::SelectRows);
    widget->setSelectionMode(QAbstractItemView::SingleSelection);
    widget->setShowGrid(false);
    widget->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    return widget;
}

QTableWidgetItem* cell(const QString& title, const QString& help = {})
{
    auto* result = new QTableWidgetItem(title);
    result->setToolTip(help.isEmpty() ? title : help);
    return result;
}

} // namespace

ReviewMergeDialog::ReviewMergeDialog(const project::Project& project, QVector<project::ReviewInput> inputs,
                                     const QString& reviewer, QWidget* parent)
    : QDialog(parent), m_current(project.entries()), m_locks(project.lockedAuthors()),
      m_categories(project.categories()), m_inputs(std::move(inputs))
{
    setWindowTitle(tr("Merge Reviews"));
    setObjectName(QStringLiteral("ReviewMergeDialog"));
    resize(1060, 680);
    m_options.postingAuthor = reviewer;
    m_refresh = new QTimer(this);
    m_refresh->setSingleShot(true);
    connect(m_refresh, &QTimer::timeout, this, &ReviewMergeDialog::rebuild);
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Match by the original media filename and keep source frame numbers. "
                                "Existing clips keep their order, links, markers and playback ranges."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* sources = table(this, {tr("Project"), tr("Anonymous reviews"), tr("Fill in missing author only")});
    sources->setObjectName(QStringLiteral("ReviewMergeFiles"));
    sources->setAccessibleName(tr("Project"));
    sources->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    sources->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    sources->setRowCount(int(m_inputs.size()));
    for (int i = 0; i < m_inputs.size(); ++i) {
        const auto& file = m_inputs.at(i).document;
        annotation::AuthorCounts counts;
        for (const auto& entry : file.entries) annotation::countAuthors(counts, entry.annotations);
        const auto anonymous = counts.value({});
        const int count = anonymous.drawings + anonymous.notes;
        sources->setItem(i, 0, cell(QFileInfo(file.filePath).fileName(), QDir::toNativeSeparators(file.filePath)));
        sources->setItem(i, 1, cell(QString::number(count)));
        auto* edit = new QLineEdit(sources);
        edit->setObjectName(QStringLiteral("ReviewFallback%1").arg(i));
        edit->setAccessibleName(tr("Fill in missing author only") + QStringLiteral(" · ") + sources->item(i, 0)->text());
        edit->setPlaceholderText(count ? tr("Leave blank for anonymous") : tr("All reviews have authors"));
        edit->setEnabled(count > 0);
        edit->setMaxLength(annotation::AnnotationLimits::kMaxAuthorLength);
        sources->setCellWidget(i, 2, edit);
        connect(edit, &QLineEdit::textChanged, this, [this, i](const QString& value) {
            m_inputs[i].anonymousAuthor = value;
            m_options.conflicts.clear();
            scheduleRefresh();
        });
    }
    sources->setFixedHeight(sources->horizontalHeader()->sizeHint().height()
                            + std::min(3, sources->rowCount()) * sources->rowHeight(0) + 6);
    layout->addWidget(sources);
    auto* settings = new QGridLayout;
    auto option = [&](int position, const QString& id, const QString& label, bool project::ReviewMergeOptions::* field) {
        auto* box = new QCheckBox(label, this);
        box->setObjectName(id);
        box->setChecked(m_options.*field);
        settings->addWidget(box, position / 2, position % 2);
        connect(box, &QCheckBox::toggled, this, [this, field](bool checked) {
            m_options.*field = checked;
            if (field != &project::ReviewMergeOptions::protectNewAuthors) {
                m_options.choices.clear();
                m_options.conflicts.clear();
            }
            scheduleRefresh();
        });
    };
    option(0, QStringLiteral("ReviewIgnoreExtension"), tr("Ignore the last file extension"),
           &project::ReviewMergeOptions::ignoreExtension);
    option(1, QStringLiteral("ReviewCaseSensitive"), tr("Match letter case"),
           &project::ReviewMergeOptions::caseSensitive);
    option(2, QStringLiteral("ReviewIncludeEmpty"), tr("Include clips without reviews"),
           &project::ReviewMergeOptions::includeEmpty);
    option(3, QStringLiteral("ReviewProtect"), tr("Lock new reviewers except myself and anonymous"),
           &project::ReviewMergeOptions::protectNewAuthors);
    layout->addLayout(settings);
    m_rows = table(this, {tr("Project"), tr("Source clip"), tr("Destination"), tr("Action"),
                          tr("Notes"), tr("Drawings"), tr("Duplicates"), tr("Different edits")});
    m_rows->setObjectName(QStringLiteral("ReviewMergeRows"));
    m_rows->setAccessibleName(tr("Merge Reviews"));
    for (int column : {0, 1, 2}) m_rows->horizontalHeader()->setSectionResizeMode(column, QHeaderView::Stretch);
    m_rows->horizontalHeader()->setMinimumSectionSize(64);
    layout->addWidget(m_rows, 1);
    m_summary = new QLabel(this);
    m_summary->setTextFormat(Qt::PlainText);
    m_summary->setObjectName(QStringLiteral("ReviewMergeSummary"));
    m_summary->setWordWrap(true);
    layout->addWidget(m_summary);
    auto* hint = new QLabel(tr("New network paths and image sequences stay offline. Relink them later. "
                               "Only the selected projects and direct local paths are checked. "
                               "Save the result under a new name to keep the originals."), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_apply = buttons->button(QDialogButtonBox::Ok);
    m_apply->setText(tr("Merge"));
    m_apply->setObjectName(QStringLiteral("ReviewMergeApply"));
    m_apply->setProperty("atkRole", QStringLiteral("primary"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    rebuild();
}

bool ReviewMergeDialog::stillMatches(const project::Project& live) const
{
    if (m_refresh->isActive() || m_locks != live.lockedAuthors() || m_categories != live.categories()
        || m_current.size() != live.entries().size()) return false;
    for (qsizetype i = 0; i < m_current.size(); ++i) {
        const auto& a = m_current.at(i);
        const auto& b = live.entries().at(i);
        if (a.id != b.id || a.source != b.source || a.annotations != b.annotations || a.isMissing() != b.isMissing())
            return false;
    }
    return true;
}

void ReviewMergeDialog::scheduleRefresh()
{
    // Never replace a combo box inside its own signal handler.
    m_apply->setEnabled(false);
    m_refresh->start(50);
}

void ReviewMergeDialog::rebuild()
{
    const int scroll = m_rows->verticalScrollBar()->value();
    m_plan = project::planReviewMerge(m_current, m_locks, m_categories, m_inputs, m_options);
    // A filtered-out, matched or skipped source never consumes a playlist number.
    // Keep the internal slot stable while showing the actual playlist position.
    m_clipNumbers.clear();
    int number = 0;
    for (auto it = m_plan.destinations.cbegin(); it != m_plan.destinations.cend(); ++it)
        m_clipNumbers.insert(it.key(), ++number);
    m_rows->setUpdatesEnabled(false);
    m_rows->setRowCount(0);
    m_rows->setRowCount(int(m_plan.rows.size()));
    for (int i = 0; i < m_plan.rows.size(); ++i) fillRow(i, m_plan.rows.at(i));
    m_rows->verticalScrollBar()->setValue(scroll);
    m_rows->setUpdatesEnabled(true);
    QString label = tr("Merge %1 · Add %2 · Offline %3 · To confirm %4 · Duplicates %5 · Different edits %6")
        .arg(m_plan.merged).arg(m_plan.change.additions.size()).arg(m_plan.offline).arg(m_plan.pending)
        .arg(m_plan.duplicates).arg(m_plan.conflicts);
    if (!m_plan.error.isEmpty()) label = m_plan.error;
    else if (m_plan.pending) label += QLatin1Char('\n') + tr("Choose a destination or how to keep different edits.");
    else if (m_plan.change.empty()) label += QLatin1Char('\n') + tr("There are no new reviews or clips to add.");
    m_summary->setText(label);
    m_apply->setEnabled(m_plan.ready());
}

void ReviewMergeDialog::fillRow(int index, const project::ReviewMergeRow& row)
{
    const auto& file = m_inputs.at(row.input).document;
    const auto& clip = file.entries.at(row.source);
    const auto path = QDir::toNativeSeparators(clip.source->filePath());
    m_rows->setItem(index, 0, cell(QFileInfo(file.filePath).fileName(), file.filePath));
    m_rows->setItem(index, 1, cell(QFileInfo(path).fileName(), path));
    const int position = row.position;
    using Options = project::ReviewMergeOptions;
    if (row.candidates.size() > 1) {
        auto* combo = new QComboBox(m_rows);
        combo->setObjectName(QStringLiteral("ReviewMatch%1").arg(position));
        combo->setAccessibleName(tr("Destination") + QStringLiteral(" · ") + QFileInfo(path).fileName());
        combo->addItem(tr("Choose a clip…"), -3);
        for (int slot : row.candidates) {
            const auto dest = m_plan.destinations.value(slot);
            combo->addItem(QStringLiteral("#%1  %2").arg(m_clipNumbers.value(slot)).arg(dest), slot);
            combo->setItemData(combo->count() - 1, dest, Qt::ToolTipRole);
        }
        combo->addItem(tr("Add separately"), Options::kAdd);
        combo->addItem(tr("Skip this clip"), Options::kSkip);
        combo->setCurrentIndex(std::max(0, combo->findData(m_options.choices.value(position, -3))));
        connect(combo, &QComboBox::currentIndexChanged, this, [this, combo, position] {
            m_options.choices.insert(position, combo->currentData().toInt());
            m_options.conflicts.clear();
            scheduleRefresh();
        });
        m_rows->setCellWidget(index, 2, combo);
    } else {
        const auto dest = m_plan.destinations.value(row.destination);
        m_rows->setItem(index, 2, cell(QFileInfo(dest).fileName(), dest));
    }
    QString status = row.skipped ? tr("Skipped") : row.destination < 0 ? tr("Confirm")
        : row.add ? tr("Add") : row.drawings + row.comments ? tr("Merge") : tr("Unchanged");
    if (row.offline) status += tr(" · Offline");
    m_rows->setItem(index, 3, cell(status));
    m_rows->setItem(index, 4, cell(QString::number(row.comments)));
    m_rows->setItem(index, 5, cell(QString::number(row.drawings)));
    m_rows->setItem(index, 6, cell(QString::number(row.duplicates)));
    if (!row.conflicts) return;
    using Conflict = project::ReviewConflict;
    auto* combo = new QComboBox(m_rows);
    combo->setObjectName(QStringLiteral("ReviewConflict%1").arg(position));
    combo->setAccessibleName(tr("Different edits") + QStringLiteral(" · ") + QFileInfo(path).fileName());
    combo->addItem(tr("Choose (%1)…").arg(row.conflicts), int(Conflict::Ask));
    combo->addItem(tr("Keep existing"), int(Conflict::KeepDestination));
    combo->addItem(tr("Keep both"), int(Conflict::KeepBoth));
    combo->setToolTip(row.differences.join(QLatin1Char('\n')));
    combo->setCurrentIndex(combo->findData(int(m_options.conflicts.value(position, Conflict::Ask))));
    connect(combo, &QComboBox::currentIndexChanged, this, [this, combo, position] {
        m_options.conflicts.insert(position, Conflict(combo->currentData().toInt()));
        scheduleRefresh();
    });
    m_rows->setCellWidget(index, 7, combo);
}

} // namespace atk::ui
