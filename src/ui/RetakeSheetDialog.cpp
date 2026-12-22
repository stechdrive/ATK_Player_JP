#include "ui/RetakeSheetDialog.h"

#include "project/Project.h"
#include "ui/ExportUi.h"
#include "ui/ReviewAuthorPicker.h"

#include <QAbstractTableModel>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace atk::ui {
namespace {

enum Scope { Playlist, Selection, Current };

QPushButton* button(QWidget* parent, const QString& name, const QString& label, bool primary = false)
{
    auto* result = new QPushButton(label, parent);
    result->setObjectName(name);
    result->setAutoDefault(false);
    if (primary) result->setProperty("atkExport", QStringLiteral("primary"));
    return result;
}

QLabel* message(QWidget* parent, const QString& text = {})
{
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}

void setupTable(QTableView* table, const QString& title)
{
    table->setAccessibleName(title);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(32);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->horizontalHeader()->setStretchLastSection(true);
    table->horizontalHeader()->setMinimumSectionSize(46);
}

QString excerpt(const QString& text)
{
    // The unabridged cell is always available in the editor.
    const auto lines = text.split(QLatin1Char('\n'));
    return lines.size() <= 5 ? text : lines.mid(0, 5).join(QLatin1Char('\n')) + QStringLiteral(" …");
}

QVector<int> editKey(const review::RetakeRow& row, bool includeResolved)
{
    auto key = row.members;
    if (includeResolved) key.append(-1);
    return key;
}

} // namespace

// Only materialize display strings for visible rows. Retain choices and
// temporary cut numbers across scope / reviewer filter changes.
class RetakeInputModel final : public QAbstractTableModel {
    Q_DECLARE_TR_FUNCTIONS(RetakeInputModel)
public:
    enum Column { Include, Clip, Frame, Author, Cut, Take, Origin, Text, Columns };

    RetakeInputModel(const QVector<project::SourceEntry>& playlist, QObject* parent)
        : QAbstractTableModel(parent), source(review::retakeInstructions(playlist)) {}

    int rowCount(const QModelIndex& = {}) const override { return int(visible.size()); }
    int columnCount(const QModelIndex& = {}) const override { return Columns; }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
        switch (section) {
        case Include: return tr("Use");
        case Clip: return tr("Source clip");
        case Frame: return tr("Source frame");
        case Author: return tr("Author");
        case Cut: return QStringLiteral("cut");
        case Take: return QStringLiteral("take");
        case Origin: return tr("Identified by");
        case Text: return tr("Instructions");
        }
        return {};
    }

    QVariant data(const QModelIndex& cell, int role) const override
    {
        if (!cell.isValid()) return {};
        const int index = visible.at(cell.row());
        const auto& g = source.at(index);
        const auto col = cell.column();
        if (col == Include && role == Qt::CheckStateRole) return excluded.contains(index) ? Qt::Unchecked : Qt::Checked;
        if (col == Cut && role == Qt::EditRole) return g.cut;
        if (col == Cut && role == Qt::ForegroundRole && g.cut.isEmpty()) return QColor(238, 156, 70);
        if (role != Qt::DisplayRole && role != Qt::ToolTipRole) return {};
        switch (col) {
        case Clip: return QStringLiteral("#%1  %2").arg(g.position).arg(g.filename);
        case Frame: return QString::number(g.frame + 1);
        case Author: return g.author.isEmpty() ? tr("Anonymous") : g.author;
        case Cut: return g.cut.isEmpty() ? tr("Unassigned") : g.cut;
        case Take: return g.take;
        case Origin:
            if (manual.contains(index)) return tr("Manual entry");
            if (g.origin == review::CutOrigin::Overlap) return tr("Dissolve · %1").arg(g.marker);
            if (g.origin == review::CutOrigin::Marker) return tr("Marker · %1").arg(g.marker);
            if (g.origin == review::CutOrigin::Filename) return tr("File name");
            return g.marker.isEmpty() ? tr("Check cut") : tr("Check · %1").arg(g.marker);
        case Text: {
            const auto lines = g.directions(resolved);
            if (role == Qt::ToolTipRole) {
                QStringList details;
                for (const auto& note : g.comments)
                    if (resolved || !note.resolved) details.append(QStringLiteral("F6    ") + note.text);
                for (const auto& text : g.drawingText) details.append(QStringLiteral("D     ") + text);
                if (g.artwork) details.append(tr("D     Drawing or reference image"));
                return QStringLiteral("<pre>") + details.join(QLatin1Char('\n')).toHtmlEscaped() + QStringLiteral("</pre>");
            }
            return lines.join(QStringLiteral("  /  ")).simplified();
        }
        }
        return {};
    }

    Qt::ItemFlags flags(const QModelIndex& cell) const override
    {
        auto f = QAbstractTableModel::flags(cell);
        if (cell.column() == Include) f |= Qt::ItemIsUserCheckable;
        if (cell.column() == Cut) f |= Qt::ItemIsEditable;
        return f;
    }

    bool setData(const QModelIndex& cell, const QVariant& value, int role) override
    {
        if (!cell.isValid()) return false;
        const int index = visible.at(cell.row());
        if (role == Qt::CheckStateRole && cell.column() == Include) {
            if (value.toInt() == Qt::Checked) excluded.remove(index);
            else excluded.insert(index);
        } else if (role == Qt::EditRole && cell.column() == Cut) {
            assign(index, value.toString().simplified());
        } else {
            return false;
        }
        emit dataChanged(cell, this->index(cell.row(), std::max(cell.column(), int(Origin))));
        return true;
    }

    void assign(int index, const QString& number)
    {
        if (source.at(index).cut == number) return;
        source[index].cut = number;
        manual.insert(index);
    }

    void setChecks(bool checked)
    {
        for (int index : std::as_const(visible)) {
            if (checked) excluded.remove(index);
            else excluded.insert(index);
        }
        if (!visible.isEmpty()) emit dataChanged(this->index(0, Include), this->index(rowCount() - 1, Include));
    }

    void filter(Scope scope, const QSet<QUuid>& selected, const QUuid& current,
                const annotation::AuthorFilter& authors, bool includeResolved)
    {
        beginResetModel();
        resolved = includeResolved;
        visible.clear();
        for (int i = 0; i < source.size(); ++i) {
            const auto& g = source.at(i);
            if ((scope == Selection && !selected.contains(g.clip)) || (scope == Current && current != g.clip)
                || !authors.accepts(g.author)) continue;
            if (!resolved && !g.artwork && g.drawingText.isEmpty()
                && std::all_of(g.comments.cbegin(), g.comments.cend(), [](const auto& note) { return note.resolved; }))
                continue;
            visible.append(i);
        }
        endResetModel();
    }

    QVector<int> included() const
    {
        QVector<int> result;
        for (int index : visible)
            if (!excluded.contains(index)) result.append(index);
        return result;
    }

    QVector<review::RetakeInstruction> source;
    QVector<int> visible;
    QSet<int> excluded;
    QSet<int> manual;
    bool resolved = true;
};

RetakeSheetDialog::RetakeSheetDialog(const QVector<project::SourceEntry>& playlist, const QSet<QUuid>& selected,
                                     const QUuid& current, const annotation::AuthorFilter& visible, QWidget* parent)
    : QDialog(parent), m_input(new RetakeInputModel(playlist, this)), m_selected(selected), m_current(current)
{
    setObjectName(QStringLiteral("RetakeSheetDialog"));
    setWindowTitle(tr("Copy for Retake Sheet"));
    setStyleSheet(exportui::styleSheet());
    annotation::AuthorCounts authors;
    for (const auto& group : std::as_const(m_input->source)) authors[group.author];
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    m_pages = new QStackedWidget(this);
    root->addWidget(m_pages);
    m_pages->addWidget(selectionPage(authors, visible));
    m_pages->addWidget(previewPage());
    resize(QSize(1140, 708).boundedTo(screen()->availableGeometry().size() - QSize(50, 86)));
    refreshFilter();
}

RetakeSheetDialog::~RetakeSheetDialog()
{
    // Discard an open cell editor before QWidget hides it. Detaching the
    // model first would invalidate the row while focus-out submits the edit.
    m_instructions->reset();
}

QWidget* RetakeSheetDialog::selectionPage(const annotation::AuthorCounts& authors,
                                          const annotation::AuthorFilter& visible)
{
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(0, 0, 0, 0);
    exportui::addHeader(root, page, QStringLiteral("1/2"), tr("Choose instructions"),
        tr("Double-click a cut number to correct it. Select several rows to assign the same cut. "
           "Changes in this window only affect the copy."));
    auto* body = exportui::addBody(root);
    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Scope"), page));
    m_scope = new QComboBox(page);
    m_scope->setObjectName(QStringLiteral("RetakeScope"));
    m_scope->setAccessibleName(tr("Scope"));
    m_scope->addItem(tr("Entire playlist"), Playlist);
    if (!m_selected.isEmpty()) m_scope->addItem(tr("Selected clips (%1)").arg(m_selected.size()), Selection);
    if (!m_current.isNull()) m_scope->addItem(tr("Current clip"), Current);
    top->addWidget(m_scope);
    top->addSpacing(14);
    top->addWidget(new QLabel(tr("Reviewers"), page));
    m_authors = new ReviewAuthorPicker(authors, page);
    m_authors->setVisibleFilter(visible);
    top->addWidget(m_authors);
    top->addStretch();
    m_resolved = new QCheckBox(tr("Include resolved comments"), page);
    m_resolved->setObjectName(QStringLiteral("RetakeResolved"));
    m_resolved->setChecked(true);
    top->addWidget(m_resolved);
    body->addLayout(top);
    m_instructions = new QTableView(page);
    m_instructions->setObjectName(QStringLiteral("RetakeInstructions"));
    m_instructions->setModel(m_input);
    setupTable(m_instructions, tr("Instructions by clip, frame and reviewer"));
    m_instructions->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_instructions->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed
                                    | QAbstractItemView::AnyKeyPressed);
    using Input = RetakeInputModel;
    m_instructions->setColumnWidth(Input::Include, 52);
    m_instructions->setColumnWidth(Input::Clip, 192);
    m_instructions->setColumnWidth(Input::Frame, 100);
    m_instructions->setColumnWidth(Input::Author, 96);
    m_instructions->setColumnWidth(Input::Cut, 104);
    m_instructions->setColumnWidth(Input::Take, 64);
    m_instructions->setColumnWidth(Input::Origin, 158);
    m_instructions->setColumnWidth(Input::Text, 200);
    body->addWidget(m_instructions, 1);
    auto* tools = new QHBoxLayout;
    auto* all = button(page, QStringLiteral("RetakeAll"), tr("Check all shown"));
    auto* none = button(page, QStringLiteral("RetakeNone"), tr("Uncheck all shown"));
    tools->addWidget(all);
    tools->addWidget(none);
    tools->addStretch();
    m_missing = button(page, QStringLiteral("RetakeMissing"), tr("Next unassigned cut"));
    m_assign = button(page, QStringLiteral("RetakeAssign"), tr("Set cut for selected rows…"));
    tools->addWidget(m_missing);
    tools->addWidget(m_assign);
    body->addLayout(tools);
    auto* bottom = new QHBoxLayout;
    m_selectionSummary = message(page);
    m_selectionSummary->setObjectName(QStringLiteral("RetakeSelectionSummary"));
    bottom->addWidget(m_selectionSummary, 1);
    auto* cancel = button(page, QStringLiteral("RetakeCancel"), tr("Cancel"));
    bottom->addWidget(cancel);
    m_next = button(page, QStringLiteral("RetakeNext"), tr("Preview by cut"), true);
    bottom->addWidget(m_next);
    body->addLayout(bottom);

    connect(m_scope, &QComboBox::currentIndexChanged, this, &RetakeSheetDialog::refreshFilter);
    connect(m_resolved, &QCheckBox::toggled, this, &RetakeSheetDialog::refreshFilter);
    connect(m_authors, &ReviewAuthorPicker::changed, this, &RetakeSheetDialog::refreshFilter);
    connect(m_input, &QAbstractItemModel::dataChanged, this, &RetakeSheetDialog::refreshSelection);
    connect(m_instructions->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        m_assign->setEnabled(m_instructions->selectionModel()->hasSelection());
    });
    connect(all, &QPushButton::clicked, this, [this] { m_input->setChecks(true); });
    connect(none, &QPushButton::clicked, this, [this] { m_input->setChecks(false); });
    connect(m_assign, &QPushButton::clicked, this, &RetakeSheetDialog::editSelectedCuts);
    connect(m_missing, &QPushButton::clicked, this, [this] {
        const int from = m_instructions->currentIndex().row() + 1;
        const int count = m_input->rowCount();
        for (int n = 0; n < count; ++n) {
            const int row = (from + n) % count;
            const int index = m_input->visible.at(row);
            if (!m_input->excluded.contains(index) && m_input->source.at(index).cut.isEmpty()) {
                const auto cell = m_input->index(row, RetakeInputModel::Cut);
                m_instructions->setCurrentIndex(cell);
                m_instructions->edit(cell);
                break;
            }
        }
    });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_next, &QPushButton::clicked, this, &RetakeSheetDialog::showPreview);
    return page;
}

void RetakeSheetDialog::refreshFilter()
{
    m_input->filter(Scope(m_scope->currentData().toInt()), m_selected, m_current,
                    m_authors->filter(), m_resolved->isChecked());
    m_assign->setEnabled(false);
    refreshSelection();
}

void RetakeSheetDialog::refreshSelection()
{
    QSet<QString> cuts;
    int missing = 0;
    const auto included = m_input->included();
    for (int index : included) {
        const auto& number = m_input->source.at(index).cut;
        if (number.isEmpty()) ++missing;
        else cuts.insert(number.toCaseFolded());
    }
    const bool any = !included.isEmpty();
    QString text = tr("%1 selected · %2 cuts").arg(included.size()).arg(cuts.size());
    if (!any) text = tr("No instructions selected. Check the scope, reviewers and checkboxes.");
    else if (missing) text += tr(" · %1 unassigned. Enter a cut number or uncheck those rows.").arg(missing);
    if (any && !m_edits.isEmpty())
        text += tr(" · Changing the selection rebuilds the affected notes. Restore the same selection to recover edits.");
    m_selectionSummary->setText(text);
    m_missing->setEnabled(missing > 0);
    m_next->setEnabled(any && !missing);
}

void RetakeSheetDialog::editSelectedCuts()
{
    const auto rows = m_instructions->selectionModel()->selectedRows();
    if (rows.isEmpty()) return;
    bool accepted = false;
    auto number = QInputDialog::getText(this, tr("Set cut for selected rows"),
        tr("Cut number for %1 rows").arg(rows.size()), QLineEdit::Normal, {}, &accepted).simplified();
    if (!accepted || number.isEmpty()) return;
    for (const auto& row : rows) m_input->assign(m_input->visible.at(row.row()), number);
    refreshFilter();
}

QWidget* RetakeSheetDialog::previewPage()
{
    auto* page = new QWidget(this);
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(0, 0, 0, 0);
    exportui::addHeader(root, page, QStringLiteral("2/2"), tr("One row per cut"),
        tr("Select a row to edit its full text. Check the order of on-screen text. "
           "These edits are temporary and do not change the project or PDFs."));
    auto* body = exportui::addBody(root);
    auto* content = new QHBoxLayout;
    m_preview = new QTableWidget(0, 3, page);
    m_preview->setObjectName(QStringLiteral("RetakePreview"));
    m_preview->setHorizontalHeaderLabels({QStringLiteral("cut"), QStringLiteral("take"), tr("Retake notes")});
    setupTable(m_preview, tr("Preview by cut"));
    m_preview->setSelectionMode(QAbstractItemView::SingleSelection);
    m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_preview->setColumnWidth(0, 92);
    m_preview->setColumnWidth(1, 78);
    content->addWidget(m_preview, 5);
    auto* editor = new QVBoxLayout;
    auto* fields = new QHBoxLayout;
    m_cut = new QLineEdit(page);
    m_cut->setObjectName(QStringLiteral("RetakeCut"));
    m_cut->setAccessibleName(QStringLiteral("cut"));
    fields->addWidget(new QLabel(QStringLiteral("cut"), page));
    fields->addWidget(m_cut);
    m_take = new QLineEdit(page);
    m_take->setObjectName(QStringLiteral("RetakeTake"));
    m_take->setAccessibleName(QStringLiteral("take"));
    m_take->setPlaceholderText(tr("Optional"));
    fields->addWidget(new QLabel(QStringLiteral("take"), page));
    fields->addWidget(m_take);
    editor->addLayout(fields);
    m_mixed = message(page);
    m_mixed->setObjectName(QStringLiteral("ExportWarning"));
    editor->addWidget(m_mixed);
    m_confirm = new QCheckBox(tr("Group these takes into one row"), page);
    m_confirm->setObjectName(QStringLiteral("RetakeConfirmTakes"));
    editor->addWidget(m_confirm);
    editor->addWidget(new QLabel(tr("Retake notes · one cell"), page));
    m_body = new QPlainTextEdit(page);
    m_body->setObjectName(QStringLiteral("RetakeBody"));
    m_body->setAccessibleName(tr("Retake notes"));
    editor->addWidget(m_body, 1);
    content->addLayout(editor, 4);
    body->addLayout(content, 1);

    auto* span = new QHBoxLayout;
    m_span = new QCheckBox(tr("Match merged F–H cells"), page);
    m_span->setObjectName(QStringLiteral("RetakeMerged"));
    m_span->setChecked(true);
    span->addWidget(m_span);
    span->addStretch();
    span->addWidget(message(page, tr("For existing rows, paste cut in D and notes in F separately to keep column E.")));
    body->addLayout(span);
    m_message = message(page);
    m_message->setObjectName(QStringLiteral("RetakeStatus"));
    body->addWidget(m_message);
    auto* tools = new QHBoxLayout;
    auto* back = button(page, QStringLiteral("RetakeBack"), tr("Review selection"));
    auto* close = button(page, QStringLiteral("RetakeClose"), tr("Close"));
    m_copyCuts = button(page, QStringLiteral("RetakeCopyCuts"), tr("Copy cut only"));
    m_copyBodies = button(page, QStringLiteral("RetakeCopyBodies"), tr("Copy notes only"));
    m_copyAll = button(page, QStringLiteral("RetakeCopyAll"), tr("Copy new rows (D, E, F)"), true);
    tools->addWidget(back);
    tools->addWidget(close);
    tools->addStretch();
    tools->addWidget(m_copyCuts);
    tools->addWidget(m_copyBodies);
    tools->addWidget(m_copyAll);
    body->addLayout(tools);

    connect(back, &QPushButton::clicked, this, [this] {
        for (const auto& row : std::as_const(m_rows))
            for (int index : row.members) m_input->assign(index, row.cut);
        refreshFilter();
        m_pages->setCurrentIndex(0);
    });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_preview, &QTableWidget::currentCellChanged, this, [this](int index) { showRow(index); });
    connect(m_cut, &QLineEdit::textChanged, this, &RetakeSheetDialog::updateRow);
    connect(m_take, &QLineEdit::textChanged, this, &RetakeSheetDialog::updateRow);
    connect(m_body, &QPlainTextEdit::textChanged, this, &RetakeSheetDialog::updateRow);
    connect(m_confirm, &QCheckBox::toggled, this, &RetakeSheetDialog::updateRow);
    connect(m_span, &QCheckBox::toggled, this, &RetakeSheetDialog::refreshActions);
    connect(m_copyCuts, &QPushButton::clicked, this, [this] { copy(review::RetakeColumns::Cut); });
    connect(m_copyBodies, &QPushButton::clicked, this, [this] { copy(review::RetakeColumns::Body); });
    connect(m_copyAll, &QPushButton::clicked, this, [this] { copy(review::RetakeColumns::All); });
    return page;
}

void RetakeSheetDialog::showPreview()
{
    m_rows = review::retakeRows(m_input->source, m_input->included(), m_input->resolved);
    if (m_rows.isEmpty()) return;
    m_confirmed.clear();
    const QSignalBlocker block(m_preview);
    m_preview->setRowCount(0);
    m_preview->setRowCount(int(m_rows.size()));
    int firstWarning = -1;
    for (int i = 0; i < m_rows.size(); ++i) {
        auto& row = m_rows[i];
        const auto saved = m_edits.constFind(editKey(row, m_input->resolved));
        if (saved != m_edits.cend()) {
            row.take = saved->take;
            row.body = saved->body;
            if (saved->confirmed) m_confirmed.insert(i);
        }
        if (firstWarning < 0 && row.mixedTakes() && !m_confirmed.contains(i)) firstWarning = i;
        m_preview->setItem(i, 0, new QTableWidgetItem(row.cut));
        m_preview->setItem(i, 1, new QTableWidgetItem(row.take));
        m_preview->setItem(i, 2, new QTableWidgetItem(excerpt(row.body)));
        m_preview->setRowHeight(i, 18 + fontMetrics().lineSpacing() * std::min(5, int(row.body.count(QLatin1Char('\n'))) + 1));
    }
    m_pages->setCurrentIndex(1);
    const int start = std::max(0, firstWarning);
    m_preview->setCurrentCell(start, 0);
    showRow(start);
    refreshActions();
}

void RetakeSheetDialog::showRow(int index)
{
    if (index < 0 || index >= m_rows.size()) return;
    const auto& row = m_rows.at(index);
    const QSignalBlocker a(m_cut), b(m_take), c(m_body), d(m_confirm);
    m_cut->setText(row.cut);
    m_take->setText(row.take);
    m_body->setPlainText(row.body);
    m_mixed->setText(tr("Different takes (%1). Choose the relevant instructions on the previous page, "
                        "or confirm one combined row. An empty take clears E in new-row mode.")
                         .arg(row.takes.join(QStringLiteral(", "))));
    m_confirm->setChecked(m_confirmed.contains(index));
    m_mixed->setVisible(row.mixedTakes());
    m_confirm->setVisible(row.mixedTakes());
}

void RetakeSheetDialog::updateRow()
{
    const int index = m_preview->currentRow();
    if (index < 0 || index >= m_rows.size()) return;
    auto& row = m_rows[index];
    row.cut = m_cut->text().simplified();
    row.take = m_take->text().simplified();
    row.body = m_body->toPlainText();
    if (m_confirm->isChecked()) m_confirmed.insert(index);
    else m_confirmed.remove(index);
    m_edits.insert(editKey(row, m_input->resolved), Edit{row.body, row.take, m_confirm->isChecked()});
    m_preview->item(index, 0)->setText(row.cut);
    m_preview->item(index, 1)->setText(row.take);
    m_preview->item(index, 2)->setText(excerpt(row.body));
    m_preview->setRowHeight(index, 18 + fontMetrics().lineSpacing() * std::min(5, int(row.body.count(QLatin1Char('\n'))) + 1));
    refreshActions();
}

void RetakeSheetDialog::refreshActions()
{
    QSet<QString> cuts;
    QString issue;
    for (int i = 0; i < m_rows.size(); ++i) {
        const auto& row = m_rows.at(i);
        const auto id = row.cut.toCaseFolded();
        const bool conflict = row.mixedTakes() && !m_confirmed.contains(i);
        if (conflict) {
            m_preview->item(i, 1)->setText(tr("Check"));
            m_preview->item(i, 1)->setForeground(QColor(238, 156, 70));
        } else if (row.mixedTakes()) {
            m_preview->item(i, 1)->setText(row.take);
            m_preview->item(i, 1)->setForeground(QBrush());
        }
        if (issue.isEmpty()) {
            if (row.cut.isEmpty() || row.body.trimmed().isEmpty())
                issue = tr("Row %1 needs a cut number and retake notes.").arg(i + 1);
            else if (cuts.contains(id))
                issue = tr("Cut %1 appears twice. Return to the selection to regroup it before editing the notes.").arg(row.cut);
            else if (conflict) issue = tr("Check the takes for cut %1.").arg(row.cut);
        }
        cuts.insert(id);
    }
    const bool ready = !m_rows.isEmpty() && issue.isEmpty();
    for (auto* b : {m_copyAll, m_copyCuts, m_copyBodies}) b->setEnabled(ready);
    m_message->setText(ready ? tr("%1 rows. Copy new rows into D only where column E may be replaced.").arg(m_rows.size())
                             : issue);
}

void RetakeSheetDialog::copy(review::RetakeColumns columns)
{
    if (!m_copyAll->isEnabled()) return;
    const auto fields = review::retakeClipboard(m_rows, columns, m_span->isChecked());
    auto* mime = new QMimeData;
    mime->setHtml(fields.html);
    mime->setText(fields.text);
    auto* clipboard = QApplication::clipboard();
    clipboard->setMimeData(mime);
    const auto* copied = clipboard->mimeData();
    if (!copied || !copied->hasHtml() || !copied->hasText()
        || (copied != mime && copied->text() != fields.text)) {
        m_message->setText(tr("Could not copy to the clipboard. Try again."));
        return;
    }
    switch (columns) {
    case review::RetakeColumns::All:
        m_message->setText(tr("Copied %1 new rows. Paste into D. Column E will also be replaced.").arg(m_rows.size()));
        break;
    case review::RetakeColumns::Cut:
        m_message->setText(tr("Copied %1 cut numbers. Paste into D.").arg(m_rows.size()));
        break;
    case review::RetakeColumns::Body:
        m_message->setText(tr("Copied %1 retake cells. Paste into F.").arg(m_rows.size()));
        break;
    }
}

} // namespace atk::ui
