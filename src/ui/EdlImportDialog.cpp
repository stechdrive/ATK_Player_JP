#include "ui/EdlImportDialog.h"

#include "timeline/Timecode.h"
#include "ui/Theme.h"

#include <QAbstractTableModel>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>

namespace atk::ui {

class EdlTableModel final : public QAbstractTableModel {
public:
    explicit EdlTableModel(QObject* parent) : QAbstractTableModel(parent) {}

    void reset(const timeline::EdlPlan& plan, int filter, qint64 origin, media::FrameRate rate)
    {
        beginResetModel();
        m_rows.clear();
        m_origin = origin;
        m_rate = rate;
        for (const auto& row : plan.rows) {
            if ((filter == -1 && row.notes.isEmpty()) || (filter == -2 && !row.warning)
                || (filter > 0 && !(filter & row.categories))) continue;
            m_rows.append(row);
        }
        endResetModel();
    }

    int rowCount(const QModelIndex& = {}) const override { return static_cast<int>(m_rows.size()); }
    int columnCount(const QModelIndex& = {}) const override { return 5; }
    QVariant headerData(int column, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
        switch (column) {
        case 0: return EdlImportDialog::tr("Record TC");
        case 1: return EdlImportDialog::tr("Track");
        case 2: return EdlImportDialog::tr("Cut");
        case 3: return EdlImportDialog::tr("Count");
        case 4: return EdlImportDialog::tr("Details");
        }
        return {};
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_rows.size()) return {};
        const auto& row = m_rows[index.row()];
        if (role == Qt::UserRole) return row.frame;
        if (role == Qt::TextAlignmentRole && index.column() != 4) return int(Qt::AlignCenter);
        const auto separator = QStringLiteral("  ·  ");
        if (role == Qt::ToolTipRole) return row.clip + QLatin1Char('\n') + row.notes.join(separator);
        if (role == Qt::ForegroundRole && row.warning) return theme::statusNeedsChanges();
        if (role != Qt::DisplayRole) return {};
        switch (index.column()) {
        case 0: return timeline::timecode::fromFrame(row.frame + m_origin, m_rate);
        case 1: return row.track ? QStringLiteral("V%1").arg(row.track) : QStringLiteral("—");
        case 2: return row.label;
        case 3: return row.number ? QString::number(*row.number) : QStringLiteral("—");
        case 4: return row.notes.isEmpty() ? row.clip : row.notes.join(separator);
        }
        return {};
    }

private:
    QVector<timeline::EdlRow> m_rows;
    media::FrameRate m_rate;
    qint64 m_origin = 0;
};

EdlImportDialog::EdlImportDialog(const timeline::Edl& edl, const media::MediaMetadata& movie,
                                 const FootageOverlay& existing, int leader, const media::VideoFrame& frame,
                                 QWidget* parent)
    : QDialog(parent), m_edl(edl), m_movie(movie), m_existing(existing.markers), m_overlay(existing)
{
    setObjectName(QStringLiteral("EdlImportDialog"));
    setWindowTitle(tr("Create Footage Markers from EDL"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    resize(940, 610);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 16, 18, 14);
    layout->setSpacing(10);
    const auto label = [this](const QString& text = QString()) {
        auto* view = new QLabel(text, this);
        view->setTextFormat(Qt::PlainText);
        return view;
    };

    auto* files = label(tr("%1  ·  %2 fps\n%3").arg(movie.fileName,
        QString::number(movie.frameRate.toDouble(), 'g', 7), edl.files().join(QStringLiteral("    "))));
    files->setWordWrap(true);
    files->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    files->setMaximumHeight(fontMetrics().lineSpacing() * 3 + 6);
    files->setToolTip(files->text());
    layout->addWidget(files);
    auto* match = label(tr("Use the movie and EDLs from the same edit. The picture content is not matched automatically."));
    match->setWordWrap(true);
    match->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSecondary().name()));
    layout->addWidget(match);

    auto* settings = new QHBoxLayout();
    settings->addWidget(label(tr("Movie start TC")));
    m_timecode = new QLineEdit(this);
    m_timecode->setObjectName(QStringLiteral("EdlStartTimecode"));
    m_timecode->setMaxLength(16);
    m_timecode->setFixedWidth(std::max(120, fontMetrics().horizontalAdvance(QStringLiteral("000:00:00:000")) + 32));
    m_timecode->setPlaceholderText(QStringLiteral("HH:MM:SS:FF"));
    m_timecode->setText(movie.startTimecode);
    settings->addWidget(m_timecode);
    auto* restore = new QPushButton(tr("Embedded TC"), this);
    restore->setEnabled(!movie.startTimecode.isEmpty());
    restore->setToolTip(movie.startTimecode);
    restore->setAutoDefault(false);
    connect(restore, &QPushButton::clicked, this, [this] { m_timecode->setText(m_movie.startTimecode); });
    settings->addWidget(restore);
    auto* anchor = new QPushButton(tr("First cut at current frame"), this);
    anchor->setObjectName(QStringLiteral("EdlAlignFirst"));
    anchor->setAutoDefault(false);
    anchor->setToolTip(tr("Set the first identified cut (%1) at the displayed frame.")
                           .arg(timeline::timecode::fromFrame(edl.firstCut(), movie.frameRate)));
    connect(anchor, &QPushButton::clicked, this, [this] {
        if (m_displayed < 0) return;
        m_timecode->setText(timeline::timecode::fromFrame(m_edl.firstCut() - m_displayed, m_movie.frameRate));
    });
    settings->addWidget(anchor);
    settings->addStretch();
    settings->addWidget(label(tr("Source slate")));
    m_leader = new QSpinBox(this);
    m_leader->setObjectName(QStringLiteral("EdlLeader"));
    m_leader->setRange(0, 9999);
    m_leader->setValue(leader);
    m_leader->setSuffix(tr(" frames"));
    m_leader->setToolTip(tr("Number of slate frames before the first picture of each clip. Use 0 for clips without a slate."));
    settings->addWidget(m_leader);
    layout->addLayout(settings);

    auto* counts = new QHBoxLayout();
    m_summary = label();
    m_summary->setObjectName(QStringLiteral("EdlSummary"));
    m_summary->setWordWrap(true);
    counts->addWidget(m_summary, 1);
    m_filter = new QComboBox(this);
    m_filter->setObjectName(QStringLiteral("EdlFilter"));
    m_filter->addItem(tr("All edits"), 0);
    m_filter->addItem(tr("Special cases"), -1);
    m_filter->addItem(tr("Head trims"), int(timeline::EdlRow::Trim));
    m_filter->addItem(tr("Repeated cuts"), int(timeline::EdlRow::Reuse));
    m_filter->addItem(tr("Dissolves and fades"), int(timeline::EdlRow::Transition));
    m_filter->addItem(tr("Upper edits and titles"), int(timeline::EdlRow::Upper));
    m_filter->addItem(tr("Counter off"), int(timeline::EdlRow::Off));
    m_filter->addItem(tr("Manual edits"), int(timeline::EdlRow::Manual));
    m_filter->addItem(tr("Warnings only"), -2);
    counts->addWidget(m_filter);
    layout->addLayout(counts);

    auto* content = new QHBoxLayout();
    m_table = new QTableView(this);
    m_table->setObjectName(QStringLiteral("EdlTable"));
    m_model = new EdlTableModel(this);
    m_table->setModel(m_model);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 12);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setStyleSheet(QStringLiteral(
        "QTableView { background: %1; alternate-background-color: %2;"
        " selection-background-color: %3; selection-color: %4; border: 1px solid %5; }"
        "QHeaderView::section { background: %6; color: %4; border: none; padding: 5px 3px; }")
        .arg(theme::windowBackground().name(), theme::panelBackground().name(), theme::accentMuted().name(),
             theme::textOnAccent().name(), theme::panelBorder().name(), theme::controlBackground().name()));
    m_table->setAlternatingRowColors(true);
    m_table->setColumnWidth(0, std::max(110, fontMetrics().horizontalAdvance(QStringLiteral("00:00:00:00")) + 36));
    m_table->setColumnWidth(1, 60);
    m_table->setColumnWidth(2, 74);
    m_table->setColumnWidth(3, 84);
    content->addWidget(m_table, 1);

    auto* side = new QVBoxLayout();
    m_picture = label();
    m_picture->setAlignment(Qt::AlignCenter);
    m_picture->setFixedSize(304, 171);
    m_picture->setStyleSheet(QStringLiteral("background: %1;").arg(theme::viewerBackground().name()));
    side->addWidget(m_picture);
    m_count = label();
    m_count->setObjectName(QStringLiteral("EdlCountPreview"));
    m_count->setAlignment(Qt::AlignCenter);
    m_count->setStyleSheet(QStringLiteral("color: %1; font-weight: bold; font-size: 16px;")
                               .arg(theme::currentFrameNumber().name()));
    m_count->setMinimumHeight(46);
    side->addWidget(m_count);
    auto* steps = new QHBoxLayout();
    m_position = label();
    m_position->setAlignment(Qt::AlignCenter);
    const auto step = [this](const QString& text, int delta) {
        auto* button = new QPushButton(text, this);
        button->setAutoDefault(false);
        button->setMaximumWidth(60);
        connect(button, &QPushButton::clicked, this, [this, delta] { seek(m_requested + delta); });
        return button;
    };
    steps->addWidget(step(QStringLiteral("−1"), -1));
    steps->addWidget(m_position, 1);
    steps->addWidget(step(QStringLiteral("+1"), 1));
    side->addLayout(steps);
    m_details = label(tr("Select an edit to preview the movie and counter."));
    m_details->setWordWrap(true);
    m_details->setFixedWidth(304);
    m_details->setMaximumHeight(fontMetrics().lineSpacing() * 4 + 8);
    side->addWidget(m_details);
    side->addStretch();
    content->addLayout(side);
    layout->addLayout(content, 1);

    auto* hint = label(tr("Replaces the previous EDL import for this movie. Manual edits are kept. Undo once to restore."));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_apply = buttons->addButton(tr("Create markers"), QDialogButtonBox::AcceptRole);
    m_apply->setObjectName(QStringLiteral("EdlApply"));
    m_apply->setProperty("atkRole", QStringLiteral("primary"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_timecode, &QLineEdit::textChanged, this, &EdlImportDialog::rebuild);
    connect(m_leader, &QSpinBox::valueChanged, this, &EdlImportDialog::rebuild);
    connect(m_filter, &QComboBox::currentIndexChanged, this, &EdlImportDialog::updateTable);
    connect(m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex& index) {
        if (!index.isValid()) return;
        const auto details = index.data(Qt::ToolTipRole).toString().trimmed();
        m_table->scrollTo(index, QAbstractItemView::EnsureVisible);
        m_details->setText(details);
        m_details->setToolTip(details);
        seek(index.data(Qt::UserRole).toLongLong());
    });
    m_requested = frame.frameIndex;
    showFrame(frame);
    rebuild();
}

int EdlImportDialog::leaderFrames() const
{
    return m_leader->value();
}

void EdlImportDialog::rebuild()
{
    // A manually aligned movie may contain a leader before edit TC zero.
    // Parse the sign separately so -1 frame cannot mean a parse failure.
    auto tc = m_timecode->text().trimmed();
    const bool negative = tc.startsWith(QLatin1Char('-'));
    if (negative) tc.remove(0, 1);
    const auto magnitude = timeline::timecode::toFrame(tc, m_movie.frameRate);
    m_origin.reset();
    if (magnitude >= 0) m_origin = negative ? -magnitude : magnitude;
    m_plan = m_origin ? m_edl.plan(*m_origin, m_movie.frameCount, leaderFrames(), m_overlay.oneBased, m_existing)
                      : timeline::EdlPlan{};
    m_overlay.markers = m_plan.markers;
    m_apply->setEnabled(m_plan.placements > 0 && m_plan.markers != m_existing);
    if (!m_origin) {
        m_summary->setText(tr("Enter a non-drop start TC or align the first cut to the displayed picture."));
    } else if (m_plan.placements == 0) {
        m_summary->setText(tr("No cuts within this movie. Check the start TC and EDL tracks."));
    } else {
        auto summary = tr("%1 cuts · %2 placements · %3 head trims · %4 dissolves · %5 fades\n"
                          "%6 upper edits · %7 titles · %8 off ranges · %9 manual · %10 warnings")
                           .arg(m_plan.cuts).arg(m_plan.placements).arg(m_plan.trimmed).arg(m_plan.dissolves)
                           .arg(m_plan.fades).arg(m_plan.replacements).arg(m_plan.titles).arg(m_plan.silentRanges)
                           .arg(m_plan.preserved).arg(m_plan.warnings);
        if (m_plan.markers == m_existing) summary += tr(" · No changes");
        m_summary->setText(summary);
    }
    m_summary->setToolTip(tr("%1 events outside the movie were excluded.").arg(m_plan.outside));
    updateTable();
    updatePreview();
}

void EdlImportDialog::updateTable()
{
    m_model->reset(m_plan, m_filter->currentData().toInt(), m_origin.value_or(0), m_movie.frameRate);
    m_details->setText(m_model->rowCount() ? tr("Select an edit to preview the movie and counter.") : tr("No matching edits."));
    m_table->scrollToTop();
}

void EdlImportDialog::seek(qint64 frame)
{
    m_requested = std::clamp<qint64>(frame, 0, m_movie.frameCount - 1);
    emit seekRequested(m_requested);
}

void EdlImportDialog::showFrame(const media::VideoFrame& frame)
{
    if (!frame.isValid()) return;
    m_displayed = frame.frameIndex;
    const auto size = m_picture->size() * m_picture->devicePixelRatioF();
    auto pixmap = QPixmap::fromImage(frame.image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    pixmap.setDevicePixelRatio(m_picture->devicePixelRatioF());
    m_picture->setPixmap(pixmap);
    updatePreview();
}

void EdlImportDialog::updatePreview()
{
    m_position->setText(m_origin && m_displayed >= 0
        ? timeline::timecode::fromFrame(m_displayed + *m_origin, m_movie.frameRate)
        : tr("Frame %1").arg(m_displayed + 1));
    const auto text = m_plan.placements > 0 ? m_overlay.textAt(m_displayed, m_movie.frameRate) : QString();
    m_count->setText(text.isEmpty() ? QStringLiteral("—") : text);
}

} // namespace atk::ui
