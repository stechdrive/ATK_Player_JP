#include "ui/SequenceTakeDialog.h"

#include "timeline/Timecode.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>
#include <utility>

namespace atk::ui {

SequenceTakeDialog::SequenceTakeDialog(const timeline::ReviewSequence& sequence,
    const QHash<QUuid, QString>& paths, int current, QWidget* parent)
    : QDialog(parent), m_edit(sequence), m_files(paths)
{
    setObjectName(QStringLiteral("SequenceTakeDialog"));
    setWindowTitle(tr("Choose a take and trim"));
    setWindowModality(Qt::WindowModal);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(14);
    auto* grid = new QGridLayout;
    grid->setColumnStretch(1, 1);
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(8);
    layout->addLayout(grid);
    auto combo = [this](const char* name) {
        auto* c = new QComboBox(this);
        c->setObjectName(QString::fromLatin1(name));
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        return c;
    };
    const auto text = [this] {
        auto* label = new QLabel(this);
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        return label;
    };
    m_filter = combo("TakeFilter");
    m_filter->setAccessibleName(tr("Filter cuts"));
    m_filter->addItems({tr("All cuts"), tr("Check match"), tr("Latest changes"), tr("No take")});
    m_cuts = combo("TakeCut");
    m_cuts->setAccessibleName(tr("Go to cut"));
    m_locate = new QPushButton(tr("Go to cut"), this);
    m_locate->setObjectName(QStringLiteral("TakeLocate"));
    grid->addWidget(m_filter, 0, 0);
    grid->addWidget(m_cuts, 0, 1);
    grid->addWidget(m_locate, 0, 2);
    m_current = text();
    grid->addWidget(new QLabel(tr("Adopted"), this), 1, 0);
    grid->addWidget(m_current, 1, 1, 1, 2);

    m_takes = combo("TakeCandidate");
    m_takes->setAccessibleName(tr("Candidate A"));
    m_b = combo("TakeCompareWith");
    m_b->setAccessibleName(tr("Compare with B"));
    m_choices = combo("TakeTrim");
    m_choices->setAccessibleName(tr("Picture range"));
    m_first = new QSpinBox(this);
    m_first->setObjectName(QStringLiteral("TakeFirst"));
    m_first->setPrefix(tr("First "));
    m_first->setAccessibleName(tr("First drawing frame, excluding the slate (1-based)"));
    m_first->setToolTip(tr("First drawing frame, excluding the slate (1-based)"));
    grid->addWidget(new QLabel(tr("Candidate A"), this), 2, 0);
    grid->addWidget(m_takes, 2, 1, 1, 2);
    m_path = text();
    m_path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    grid->addWidget(m_path, 3, 1, 1, 2);
    grid->addWidget(new QLabel(tr("Picture range"), this), 4, 0);
    grid->addWidget(m_choices, 4, 1);
    grid->addWidget(m_first, 4, 2);
    grid->addWidget(new QLabel(tr("Compare with B"), this), 5, 0);
    grid->addWidget(m_b, 5, 1, 1, 2);
    m_lock = new QCheckBox(tr("Keep this take when importing later rolls"), this);
    m_lock->setObjectName(QStringLiteral("TakeLock"));
    layout->addWidget(m_lock);
    m_details = text();
    m_details->setObjectName(QStringLiteral("TakeDetails"));
    m_details->setMinimumHeight(fontMetrics().lineSpacing() * 3);
    layout->addWidget(m_details);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_preview = buttons->addButton(tr("Review A"), QDialogButtonBox::ActionRole);
    m_preview->setObjectName(QStringLiteral("TakePreview"));
    m_compare = buttons->addButton(tr("Compare A/B"), QDialogButtonBox::ActionRole);
    m_compare->setObjectName(QStringLiteral("TakeCompare"));
    m_accept = buttons->addButton(tr("Adopt"), QDialogButtonBox::AcceptRole);
    m_accept->setObjectName(QStringLiteral("TakeAdopt"));
    m_accept->setDefault(true);
    layout->addWidget(buttons);

    connect(m_filter, &QComboBox::currentIndexChanged, this, [this] { fillCuts(cutIndex()); });
    connect(m_cuts, &QComboBox::currentIndexChanged, this, &SequenceTakeDialog::fillTakes);
    connect(m_takes, &QComboBox::currentIndexChanged, this, &SequenceTakeDialog::fillChoices);
    connect(m_choices, &QComboBox::currentIndexChanged, this, &SequenceTakeDialog::refresh);
    connect(m_b, &QComboBox::currentIndexChanged, this, &SequenceTakeDialog::refresh);
    connect(m_first, &QSpinBox::valueChanged, this, &SequenceTakeDialog::refresh);
    connect(m_locate, &QPushButton::clicked, this, [this] { done(Locate); });
    connect(m_compare, &QPushButton::clicked, this, [this] { done(Compare); });
    connect(m_preview, &QPushButton::clicked, this, [this] { done(Preview); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    resize(690, 388);
    fillCuts(current);
}

int SequenceTakeDialog::cutIndex() const
{
    return m_cuts->currentIndex() < 0 ? -1 : m_cuts->currentData().toInt();
}

QUuid SequenceTakeDialog::source() const { return m_takes->currentData().toUuid(); }
QUuid SequenceTakeDialog::companion() const { return m_b->currentData().toUuid(); }
bool SequenceTakeDialog::locked() const { return m_lock->isChecked(); }

timeline::EditPath SequenceTakeDialog::path() const
{
    const auto i = m_choices->currentIndex();
    if (i < 0) return {};
    if (i == m_match.choices.size()) return m_match.continuous(m_first->value(), m_edit.board);
    return m_match.choices.at(i).path;
}

void SequenceTakeDialog::fillCuts(int preferred)
{
    const QSignalBlocker blocker(m_cuts);
    m_cuts->clear();
    for (int i : m_edit.visibleCuts) {
        const auto& shot = m_edit.cuts.at(i);
        if (m_filter->currentIndex() == 1 && !shot.check) continue;
        if (m_filter->currentIndex() == 2 && (!m_edit.batch || shot.lastChange != m_edit.batch)) continue;
        if (m_filter->currentIndex() == 3 && !shot.source.isNull()) continue;
        const auto tc = timeline::timecode::fromFrame(shot.in, m_edit.rate());
        m_cuts->addItem(tr("%1  ·  %2  ·  %3 frames").arg(shot.label(), tc).arg(shot.out - shot.in)
                        + (shot.check ? QStringLiteral("  ?") : QString()), i);
    }
    m_cuts->setCurrentIndex(std::max(0, m_cuts->findData(preferred)));
    fillTakes();
}

void SequenceTakeDialog::fillTakes()
{
    const QSignalBlocker blockA(m_takes), blockB(m_b);
    m_takes->clear();
    m_b->clear();
    const int i = cutIndex();
    m_locate->setEnabled(i >= 0);
    m_current->clear();
    m_lock->setChecked(false);
    if (i >= 0) {
        const auto& cut = m_edit.cuts.at(i);
        m_lock->setChecked(cut.locked);
        QVector<timeline::SequenceTake> candidates;
        for (const auto& t : m_edit.takes)
            if (timeline::EditReview::shotKey(t.name) == cut.key) candidates.append(t);
        std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
            if (a.batch != b.batch) return a.batch > b.batch;
            if (a.name != b.name) return a.name > b.name;
            if (a.roll != b.roll) return a.roll < b.roll;
            return a.id < b.id;
        });
        m_current->setText(tr("No take"));
        for (const auto& t : std::as_const(candidates)) {
            auto label = t.roll + QStringLiteral("  /  ") + t.name;
            if (!m_files.contains(t.id)) label += tr("  (offline)");
            if (t.id == cut.source) m_current->setText(label);
            for (auto* c : {m_takes, m_b}) {
                c->addItem(label, t.id);
                c->setItemData(c->count() - 1, m_files.value(t.id), Qt::ToolTipRole);
            }
        }
        if (!cut.source.isNull()) m_takes->setCurrentIndex(m_takes->findData(cut.source));
    }
    fillChoices();
}

void SequenceTakeDialog::fillChoices()
{
    const QSignalBlocker blockChoice(m_choices), blockFirst(m_first), blockB(m_b);
    m_choices->clear();
    m_path->setText(m_files.value(source()));
    m_match = m_edit.match(cutIndex(), source());
    const auto chosen = m_edit.cuts.value(cutIndex());
    auto partner = chosen.source == source() ? chosen.previous : chosen.source;
    int b = m_b->findData(partner);
    if (b < 0) b = m_takes->currentIndex() == 0 ? 1 : 0;
    m_b->setCurrentIndex(b < m_b->count() ? b : -1);
    int selected = -1;
    for (const auto& c : std::as_const(m_match.choices)) {
        QString text;
        switch (c.kind) {
        case timeline::EditChoice::OriginalHead: text = tr("Original trim"); break;
        case timeline::EditChoice::Head: text = tr("Head"); break;
        case timeline::EditChoice::Tail: text = tr("Tail"); break;
        case timeline::EditChoice::Offline: text = tr("Offline edit"); break;
        case timeline::EditChoice::Underlying: text = tr("Lower track duration"); break;
        }
        if (chosen.source == source() && chosen.path == c.path) selected = m_choices->count();
        m_choices->addItem(text + QStringLiteral("   ") + c.path.label(m_edit.board));
    }
    if (!m_match.choices.isEmpty()) {
        const auto maximum = m_match.body - (chosen.out - chosen.in) + 1;
        if (maximum > 1) {
            m_first->setRange(1, int(std::min<qint64>(maximum, std::numeric_limits<int>::max())));
            const bool manual = chosen.source == source() && selected < 0;
            if (manual) selected = m_choices->count();
            const auto& first = manual ? chosen.path : m_match.choices.first().path;
            m_first->setValue(int(first.sourceAt(0) - m_edit.board + 1));
            m_choices->addItem(tr("Manual start"));
        }
        m_choices->setCurrentIndex(std::max(0, selected));
    }
    refresh();
}

void SequenceTakeDialog::refresh()
{
    const bool valid = m_choices->currentIndex() >= 0 && m_files.contains(source()) && path().length() > 0;
    m_first->setVisible(valid && m_choices->currentIndex() == m_match.choices.size());
    m_lock->setEnabled(valid);
    m_preview->setEnabled(valid);
    m_accept->setEnabled(valid);
    m_compare->setEnabled(valid && source() != companion() && m_files.contains(companion()));
    QStringList notes;
    if (cutIndex() < 0) notes << tr("No cuts in this filter.");
    else if (source().isNull()) notes << tr("Drop a roll folder to add matching movies.");
    else if (!m_files.contains(source())) notes << tr("This take is offline. Choose another take or relink it in the playlist.");
    else if (!m_match.error.isEmpty()) notes << m_match.error;
    else {
        notes = m_match.notes;
        notes.prepend(tr("%1 of %2 frames").arg(path().length()).arg(m_match.body));
        if (m_match.choices.size() > 1) notes << tr("Check the first and last drawings.");
        if (m_edit.cuts.at(cutIndex()).check && m_takes->count() > 1)
            notes << tr("Check the roll and take before adopting. Previewing leaves the edit unchanged.");
    }
    m_details->setText(notes.join(QStringLiteral("  ·  ")));
}

} // namespace atk::ui
