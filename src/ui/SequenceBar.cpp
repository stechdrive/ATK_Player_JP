#include "ui/SequenceBar.h"

#include "timeline/Timecode.h"
#include "ui/ReviewAudioButton.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QToolButton>

namespace atk::ui {

SequenceBar::SequenceBar(QAction* previousCut, QAction* nextCut, QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("SequenceBar"));
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_grid = new QGridLayout(this);
    m_grid->setContentsMargins(8, 4, 8, 3);
    m_grid->setSpacing(5);
    m_navigation = new QHBoxLayout;
    m_details = new QHBoxLayout;
    m_actions = new QHBoxLayout;
    auto* row = m_navigation;
    auto button = [&](const char* name, const QString& title, const QString& hint) {
        auto* b = new QToolButton(this);
        b->setObjectName(QString::fromLatin1(name));
        b->setText(title);
        b->setToolTip(hint);
        b->setAccessibleName(hint);
        b->setFocusPolicy(Qt::NoFocus);
        row->addWidget(b);
        return b;
    };
    m_return = button("SequenceReturn", tr("Back to sequence"), tr("Resume at the saved edit frame"));
    m_back = button("SequencePrevious", QStringLiteral("◀"), previousCut->text());
    m_cuts = new QComboBox(this);
    m_cuts->setObjectName(QStringLiteral("SequenceCuts"));
    m_cuts->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_cuts->setMinimumContentsLength(10);
    m_cuts->setFocusPolicy(Qt::NoFocus);
    m_cuts->setPlaceholderText(tr("Go to cut"));
    m_cuts->setToolTip(tr("Jump to a cut in edit order"));
    m_cuts->setAccessibleName(m_cuts->toolTip());
    row->addWidget(m_cuts);
    m_next = button("SequenceNext", QStringLiteral("▶"), nextCut->text());
    m_latest = new QCheckBox(tr("Navigate changed cuts only"), this);
    m_latest->setToolTip(tr("Limit cut navigation to shots changed by the last roll. Playback still follows the edit."));
    m_latest->setObjectName(QStringLiteral("SequenceLatest"));
    m_latest->setFocusPolicy(Qt::NoFocus);
    row->addWidget(m_latest);
    row = m_details;
    m_info = new QLabel(this);
    m_info->setObjectName(QStringLiteral("SequenceInfo"));
    m_info->setTextFormat(Qt::PlainText);
    m_info->installEventFilter(this);
    m_info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(m_info, 1);
    m_audio = new ReviewAudioButton(this);
    m_audio->setObjectName(QStringLiteral("SequenceAudio"));
    row->addWidget(m_audio);
    connect(m_audio, &ReviewAudioButton::selected, this, &SequenceBar::switchAudio, Qt::QueuedConnection);
    row = m_actions;
    m_shot = button("SequenceShot", tr("Review shot"), tr("Open the adopted take at this frame"));
    m_compare = button("SequenceCompare", tr("Compare previous"), tr("Compare this take with the previous take"));
    m_choose = button("SequenceChoose", tr("Choose take…"), tr("Select a take, check the trim or lock a shot"));
    auto* more = button("SequenceMenu", QStringLiteral("•••"), tr("Sequence commands"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more);
    menu->addAction(tr("Import a roll folder…"), this, &SequenceBar::importRoll);
    m_report = menu->addAction(tr("Last import…"), this, [this] {
        auto* dialog = new QDialog(this);
        dialog->setObjectName(QStringLiteral("SequenceImportReport"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle(tr("Last import"));
        auto* layout = new QVBoxLayout(dialog);
        auto* title = new QLabel(m_reportTitle, dialog);
        title->setTextFormat(Qt::PlainText);
        title->setWordWrap(true);
        layout->addWidget(title);
        auto* list = new QPlainTextEdit(dialog);
        list->setReadOnly(true);
        list->setAccessibleName(tr("Last import"));
        list->setPlainText(m_reportText);
        layout->addWidget(list);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog->resize(760, 480);
        dialog->open();
    });
    m_report->setObjectName(QStringLiteral("SequenceLastImport"));
    m_report->setEnabled(false);
    menu->addAction(tr("Sequence settings…"), this, &SequenceBar::configure);
    more->setMenu(menu);
    const auto bindArrow = [](QToolButton* arrow, QAction* action) {
        const auto updateHint = [arrow, action] {
            const auto key = action->shortcut().toString(QKeySequence::NativeText);
            const auto label = action->text();
            arrow->setAccessibleName(label);
            arrow->setToolTip(key.isEmpty() ? label : label + QStringLiteral(" (%1)").arg(key));
        };
        connect(action, &QAction::changed, arrow, updateHint);
        connect(arrow, &QToolButton::clicked, action, &QAction::trigger);
        updateHint();
    };
    bindArrow(m_back, previousCut);
    bindArrow(m_next, nextCut);
    connect(m_cuts, &QComboBox::activated, this, [this](int row) {
        if (row >= 0) emit navigate(m_cuts->itemData(row).toInt());
    });
    connect(m_latest, &QCheckBox::toggled, this, &SequenceBar::filterChanged);
    connect(m_return, &QToolButton::clicked, this, &SequenceBar::returnToSequence);
    connect(m_shot, &QToolButton::clicked, this, [this] { emit openShot(false); });
    connect(m_compare, &QToolButton::clicked, this, [this] { emit openShot(true); });
    connect(m_choose, &QToolButton::clicked, this, &SequenceBar::chooseTake);
    arrange();
    hide();
}

void SequenceBar::arrange()
{
    const int controls = m_navigation->sizeHint().width() + m_actions->sizeHint().width() + 26;
    const int details = m_audio->sizeHint().width() + fontMetrics().horizontalAdvance(QStringLiteral("00:00:00:00")) + 75;
    const int rows = width() >= controls + details ? 1 : width() >= controls ? 2 : 3;
    if (m_rows == rows) return;
    if (m_rows) {
        for (auto* row : {m_navigation, m_details, m_actions}) m_grid->removeItem(row);
    }
    m_rows = rows;
    m_grid->addLayout(m_navigation, 0, 0, 1, rows == 3 ? 3 : 1);
    m_grid->addLayout(m_details, rows == 1 ? 0 : 1, rows == 1 ? 1 : 0, 1, rows == 1 ? 1 : 3);
    m_grid->addLayout(m_actions, rows == 3 ? 2 : 0, rows == 3 ? 0 : 2, 1, rows == 3 ? 3 : 1);
    m_grid->setColumnStretch(1, 1);
}

void SequenceBar::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    arrange();
}

bool SequenceBar::eventFilter(QObject* object, QEvent* event)
{
    if (object == m_info && event->type() == QEvent::Resize) updateInfo();
    return QWidget::eventFilter(object, event);
}

void SequenceBar::updateInfo()
{
    m_info->setText(m_info->fontMetrics().elidedText(m_fullInfo, Qt::ElideRight, m_info->width()));
}

void SequenceBar::setRollReport(const QString& summary, const QStringList& details)
{
    m_reportTitle = summary;
    m_reportText = details.join(QLatin1Char('\n'));
    m_report->setEnabled(!summary.isEmpty());
}

bool SequenceBar::latestOnly() const
{
    return m_latest->isChecked();
}

void SequenceBar::setAudioState(bool loading, bool available, const QString& other)
{
    m_audio->setSourceState(loading, available, other);
    arrange();
}

void SequenceBar::setSequence(const timeline::ReviewSequence* edit)
{
    const QSignalBlocker blocker(m_latest);
    m_picture.clear();
    m_reviewHint.clear();
    if (!edit) {
        setRollReport({}, {});
        m_latest->setChecked(false);
        hide();
        return;
    }
    const auto& s = *edit;
    m_return->setVisible(!s.active);
    m_audio->setSources(s.mix, s.otherAudio);
    for (QWidget* w : QList<QWidget*>{m_back, m_next, m_cuts, m_shot, m_compare, m_latest, m_choose})
        w->setVisible(s.active);
    m_back->setEnabled(false);
    m_next->setEnabled(false);
    m_shot->setEnabled(false);
    m_compare->setEnabled(false);
    m_lastInfo.clear();
    m_fullInfo.clear();
    m_info->clear();
    m_info->setToolTip({});
    if (!s.active) {
        const int cut = s.cutAt(s.position);
        const auto shot = cut < 0 ? QString() : s.cuts.at(cut).label();
        m_fullInfo = shot + QStringLiteral("   ") + timeline::timecode::fromFrame(s.first + s.position, s.rate());
        updateInfo();
        arrange();
        return;
    }
    bool any = false;
    int pending = 0;
    for (int i : s.visibleCuts) {
        const auto& c = s.cuts.at(i);
        if (c.lastChange > 0 && c.lastChange == s.batch) any = true;
        if (c.check) ++pending;
    }
    m_choose->setText(pending ? tr("Choose take (%1 pending)…").arg(pending) : tr("Choose take…"));
    m_latest->setEnabled(any);
    if (!any) m_latest->setChecked(false);
    m_cuts->clear();
    for (int i : s.visibleCuts) {
        const auto& shot = s.cuts.at(i);
        if (latestOnly() && shot.lastChange != s.batch) continue;
        auto label = shot.label();
        if (!shot.source.isNull())
            label += QStringLiteral("  ") + timeline::ReviewSequence::takeTag(s.takes.value(shot.source).name);
        if (shot.check) label += QStringLiteral("  ?");
        m_cuts->addItem(label, i);
        m_cuts->setItemData(m_cuts->count() - 1, timeline::timecode::fromFrame(shot.firstVisible + s.first, s.rate()), Qt::ToolTipRole);
    }
    m_cuts->setCurrentIndex(-1);
    arrange();
}

void SequenceBar::showFrame(const timeline::ReviewSequence& s, const media::VideoFrame& frame,
                            bool available, bool previousAvailable, bool audioAvailable)
{
    if (!s.active) return;
    const int i = s.cutAt(frame.frameIndex);
    const auto* shot = i >= 0 ? &s.cuts.at(i) : nullptr;
    const auto take = shot ? s.takes.value(shot->source) : timeline::SequenceTake{};
    const auto key = QString::number(i) + QLatin1Char('/') + QString::number(int(frame.sequenceDisplay))
        + QString::number(available) + QString::number(previousAvailable) + QString::number(audioAvailable);
    const auto record = frame.frameIndex + s.first;
    if (key != m_lastInfo || (shot && frame.frameIndex == shot->firstVisible)) {
        m_cuts->setCurrentIndex(m_cuts->findData(i));
        m_next->setEnabled(s.adjacent(1, frame.frameIndex, latestOnly()) >= 0);
        m_shot->setEnabled(available);
        m_compare->setEnabled(available && previousAvailable);
        QStringList info;
        if (shot && m_cuts->currentIndex() < 0) info << shot->label();
        if (shot && latestOnly()) info << (shot->lastChange == s.batch ? tr("Changed") : tr("Unchanged"));
        QStringList picture;
        if (shot) picture << shot->label();
        if (frame.sequenceDisplay == media::SequenceDisplay::Take) {
            picture << tr("Adopted take");
            if (const auto tag = timeline::ReviewSequence::takeTag(take.name); !tag.isEmpty()) picture << tag;
        } else if (frame.sequenceDisplay == media::SequenceDisplay::Reference) {
            picture << tr("Reference");
        } else if (frame.sequenceDisplay == media::SequenceDisplay::Offline) {
            picture << (shot && !shot->source.isNull() ? tr("Offline") : tr("No take"));
        }
        m_picture = picture.join(QLatin1Char(' '));
        m_reviewHint = available ? tr("Choose Review shot to draw or add notes to the adopted take.")
            : !shot ? tr("Move to a cut to review a shot.")
            : !shot->source.isNull() ? tr("The adopted take is offline. Relink it or use Choose take to select another.")
            : s.takes.isEmpty() ? tr("Drop a roll folder to review individual shots.")
            : tr("Use Choose take to adopt a shot before reviewing it.");
        emit pictureChanged();
        if (frame.sequenceDisplay == media::SequenceDisplay::Reference) info << tr("Reference");
        else if (frame.sequenceDisplay == media::SequenceDisplay::Offline)
            info << (shot && shot->source.isNull() ? tr("No take") : tr("Offline"));
        else if (!take.roll.isEmpty()) info << take.roll;
        if (shot && shot->locked) info << tr("Locked");
        if (!audioAvailable && !s.mix.isEmpty()) info << tr("Mix offline");
        m_status = info.join(QStringLiteral("  ·  "));
        m_info->setToolTip(take.name + QLatin1Char('\n') + m_status + QLatin1Char('\n') + s.mix);
        m_lastInfo = key;
    }
    m_back->setEnabled(s.adjacent(-1, frame.frameIndex, latestOnly()) >= 0);
    m_fullInfo = timeline::timecode::fromFrame(record, s.rate()) + QStringLiteral("   ") + m_status;
    updateInfo();
}

} // namespace atk::ui
