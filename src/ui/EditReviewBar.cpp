#include "ui/EditReviewBar.h"

#include "playback/PlaybackController.h"
#include "timeline/Timecode.h"
#include "ui/ApplicationSettings.h"
#include "ui/Theme.h"

#include <QAction>
#include <QComboBox>
#include <QEvent>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>
#include <utility>

namespace atk::ui {

EditReviewBar::EditReviewBar(playback::PlaybackController* player, ApplicationSettings* settings,
                             QAction* stepAudio, QWidget* parent)
    : QWidget(parent), m_player(player), m_settings(settings)
{
    setObjectName(QStringLiteral("EditReviewBar"));
    hide();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 4, 10, 2);
    layout->setSpacing(3);
    auto* row = new QHBoxLayout;
    row->setSpacing(6);
    layout->addLayout(row);
    const auto label = [this](const QString& name) {
        auto* view = new QLabel(this);
        view->setObjectName(name);
        view->setTextFormat(Qt::PlainText);
        return view;
    };
    const auto combo = [this](const QString& name) {
        auto* box = new QComboBox(this);
        box->setObjectName(name);
        box->setFocusPolicy(Qt::NoFocus);
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        return box;
    };
    const auto action = [this](const QString& title, const QString& tip, auto slot) {
        auto* b = new QToolButton(this);
        b->setText(title);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, slot);
        return b;
    };
    m_cut = label(QStringLiteral("EditCut"));
    m_cut->setStyleSheet(QStringLiteral("font-weight: 600;"));
    row->addWidget(m_cut);
    m_occurrence = combo(QStringLiteral("EditOccurrence"));
    m_occurrence->setMinimumContentsLength(12);
    row->addWidget(m_occurrence);
    m_back = action(QStringLiteral("◀"), tr("Previous picture match"), [this] { cycle(-1); });
    m_forward = action(QStringLiteral("▶"), tr("Next picture match"), [this] { cycle(1); });
    row->addWidget(m_back);
    m_choice = combo(QStringLiteral("EditChoice"));
    m_choice->setMinimumContentsLength(12);
    m_choice->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    row->addWidget(m_choice, 1);
    row->addWidget(m_forward);
    m_first = new QSpinBox(this);
    m_first->setObjectName(QStringLiteral("EditFirst"));
    m_first->setKeyboardTracking(false);
    m_first->setPrefix(tr("First "));
    m_first->setToolTip(tr("First drawing frame, excluding the leader (1-based)"));
    row->addWidget(m_first);
    m_mode = combo(QStringLiteral("EditMode"));
    m_mode->addItems({tr("Edit only"), tr("Full source")});
    m_mode->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_mode->setToolTip(tr("Edit only follows the selected picture match. Full source plays unused frames in silence."));
    row->addWidget(m_mode);
    auto* step = new QToolButton(this);
    step->setDefaultAction(stepAudio);
    step->setFocusPolicy(Qt::NoFocus);
    const auto stepLabel = [this, step] { step->setText(tr("Step audio")); };
    connect(stepAudio, &QAction::changed, this, stepLabel);
    stepLabel();
    row->addWidget(step);
    row->addWidget(action(tr("Setup"), tr("Edit audio settings"), &EditReviewBar::configure));
    row->addWidget(action(QStringLiteral("×"), tr("End edit audio review"), [this] { setReviewEnabled(false); }));

    auto* info = new QHBoxLayout;
    info->setSpacing(10);
    m_status = label(QStringLiteral("EditStatus"));
    m_details = label(QStringLiteral("EditDetails"));
    m_details->installEventFilter(this);
    m_details->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_details->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textPrimary().name()));
    info->addWidget(m_status);
    info->addWidget(m_details, 1);
    m_position = label(QStringLiteral("EditPosition"));
    m_position->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_position->setToolTip(tr("Frame in edit / duration and current record timecode"));
    info->addWidget(m_position);
    layout->addLayout(info);

    connect(m_choice, &QComboBox::currentIndexChanged, this, &EditReviewBar::applyChoice);
    connect(m_first, &QSpinBox::valueChanged, this, &EditReviewBar::applyChoice);
    connect(m_occurrence, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index >= 0) matchSource(index);
    });
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_profile.editOnly = index == 0;
        applyChoice();
    });
    connect(m_player, &playback::PlaybackController::editReviewChanged, this, &EditReviewBar::refreshStatus);
    connect(m_player, &playback::PlaybackController::frameChanged, this, &EditReviewBar::refreshPosition);
    connect(m_player, &playback::PlaybackController::mediaClosed, this, [this] { matchSource(); });
    connect(m_player, &playback::PlaybackController::stateChanged, this, [this](playback::PlayerState state) {
        if (state == playback::PlayerState::Loading || state == playback::PlayerState::Error) matchSource();
    });
}

bool EditReviewBar::eventFilter(QObject* object, QEvent* event)
{
    if (object == m_details && event->type() == QEvent::Resize) fitDetails();
    return QWidget::eventFilter(object, event);
}

void EditReviewBar::fitDetails()
{
    m_details->setText(m_details->fontMetrics().elidedText(
        m_detailText, Qt::ElideRight, m_details->contentsRect().width()));
}

void EditReviewBar::loadSetup(const QString& path)
{
    configure();
    if (m_dialog) m_dialog->loadFile(path);
}

void EditReviewBar::selectEdit(const QStringList& edls, const QStringList& sources)
{
    configure();
    if (m_dialog) m_dialog->selectEdit(edls, sources);
}

void EditReviewBar::configure()
{
    if (m_dialog) {
        m_dialog->raise();
        m_dialog->activateWindow();
        return;
    }
    auto profile = m_profile;
    if (profile.edls.isEmpty()) {
        if (const auto saved = EditReviewProfile::parse(m_settings->lastEditReview())) {
            profile = *saved;
        } else {
            profile.board = m_settings->edlLeaderFrames();
            profile.rate = m_player->metadata().frameRate;
        }
    }
    auto* dialog = new EditReviewDialog(profile, window());
    m_dialog = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog] {
        m_index = dialog->index();
        m_profile = dialog->profile();
        m_matchedSource.clear();
        m_returnPosition = -1;
        m_settings->setLastEditReview(m_profile.serialize());
        setReviewEnabled(true);
    });
    connect(dialog, &QDialog::rejected, this, &EditReviewBar::controlsChanged);
    dialog->open();
}

void EditReviewBar::setReviewEnabled(bool enabled)
{
    if (enabled && m_index.count() == 0) {
        configure();
        emit controlsChanged();
        return;
    }
    if (enabled) emit reviewStarting();
    m_suspended = false;
    m_enabled = enabled;
    setVisible(m_enabled);
    if (enabled && !m_matchedSource.isEmpty() && m_matchedSource == m_player->metadata().filePath)
        applyChoice();
    else matchSource();
}

void EditReviewBar::setSuspended(bool suspended)
{
    if (m_suspended == suspended) return;
    if (suspended) m_returnPosition = m_player->editPosition();
    m_suspended = suspended;
    setVisible(m_enabled && !m_suspended);
    if (m_enabled && !suspended) setReviewEnabled(true);
    else if (m_enabled) matchSource();
    else emit controlsChanged();
}

void EditReviewBar::setCompanion(const media::MediaMetadata* movie)
{
    m_companion = {};
    m_comparisonNote.clear();
    if (movie && enabled() && m_player->hasEditReview()) {
        m_companion = m_index.companionPath(m_player->metadata(), *movie, m_match, m_player->editPath(),
                                            m_profile.board, m_profile.tail);
        m_comparisonNote = m_companion.spans.isEmpty()
            ? tr("A audio only · B is not matched to the edit")
            : tr("A/B sync  ·  B %1").arg(m_companion.label(m_profile.board));
    }
    refreshStatus();
}

bool EditReviewBar::canCycle() const
{
    return m_enabled && !m_suspended && m_match.choices.size() > 1;
}

void EditReviewBar::cycle(int direction)
{
    if (!canCycle()) return;
    const int count = int(m_match.choices.size());
    const int current = m_choice->currentIndex();
    m_choice->setCurrentIndex(current >= count ? (direction > 0 ? 0 : count - 1)
                                              : (current + direction + count) % count);
}

void EditReviewBar::matchSource(int occurrence)
{
    if (!m_player->hasMedia() || m_player->state() == playback::PlayerState::Loading
        || m_player->state() == playback::PlayerState::Error) {
        m_matchedSource.clear();
        m_returnPosition = -1;
    }
    if (!m_enabled || m_suspended) {
        m_player->clearEditReview();
        emit controlsChanged();
        return;
    }
    const QSignalBlocker blockOccurrence(m_occurrence), blockChoice(m_choice), blockMode(m_mode), blockFirst(m_first);
    m_match = {};
    m_occurrence->clear();
    m_choice->clear();
    m_mode->setCurrentIndex(m_profile.editOnly ? 0 : 1);
    if (m_player->hasMedia() && m_player->state() != playback::PlayerState::Loading
        && m_player->state() != playback::PlayerState::Error) {
        m_match = m_index.match(m_player->metadata(), m_profile.board, m_profile.tail, occurrence);
        m_matchedSource = m_player->metadata().filePath;
    }
    m_cut->setText(m_match.cut.isEmpty() ? tr("Edit audio") : m_match.cut);
    m_occurrence->setVisible(m_match.occurrences.size() > 1);
    m_occurrence->setPlaceholderText(tr("Choose TC"));
    for (const auto& shot : std::as_const(m_match.occurrences))
        m_occurrence->addItem(timeline::timecode::fromFrame(shot.in, m_profile.rate));
    m_occurrence->setCurrentIndex(m_match.selected);
    for (const auto& choice : std::as_const(m_match.choices)) {
        QString title;
        switch (choice.kind) {
        case timeline::EditChoice::OriginalHead: title = tr("Original trim"); break;
        case timeline::EditChoice::Head: title = tr("Head"); break;
        case timeline::EditChoice::Tail: title = tr("Tail"); break;
        case timeline::EditChoice::Offline: title = tr("Offline edit"); break;
        case timeline::EditChoice::Underlying: title = tr("Lower track duration"); break;
        }
        m_choice->addItem(title + QStringLiteral("   ") + choice.path.label(m_profile.board));
    }
    if (const auto* shot = m_match.occurrence()) {
        const auto maximum = m_match.body - (shot->out - shot->in) + 1;
        if (maximum > 1 && !m_match.choices.isEmpty()) {
            m_choice->addItem(tr("Manual start"));
            m_first->setRange(1, int(std::min<qint64>(maximum, std::numeric_limits<int>::max())));
            m_first->setValue(int(m_match.choices.first().path.sourceAt(0) - m_profile.board + 1));
        }
    }
    applyChoice();
}

void EditReviewBar::applyChoice()
{
    const auto* shot = m_match.occurrence();
    const int index = m_choice->currentIndex();
    const bool valid = m_enabled && !m_suspended && shot && index >= 0 && m_match.error.isEmpty();
    const bool manual = valid && index == m_match.choices.size();
    m_first->setVisible(manual);
    m_choice->setEnabled(valid);
    m_mode->setEnabled(valid);
    m_back->setEnabled(canCycle());
    m_forward->setEnabled(canCycle());
    if (!valid) {
        m_player->clearEditReview();
    } else {
        const auto path = manual ? m_match.continuous(m_first->value(), m_profile.board)
                                 : m_match.choices.at(index).path;
        const auto origin = timeline::timecode::toFrame(m_profile.startTC, m_profile.rate);
        m_player->setEditReview({m_profile.guide, m_profile.rate, shot->in - origin,
                                 path.length(), m_profile.offset48k, {}}, path, m_profile.editOnly,
                                std::exchange(m_returnPosition, -1));
        m_choice->setToolTip(m_choice->currentText());
    }
    refreshStatus();
    emit controlsChanged();
}

void EditReviewBar::refreshStatus()
{
    refreshPosition();
    const auto* shot = m_match.occurrence();
    const auto& audio = m_player->editAudio();
    QString title;
    QString details;
    auto color = theme::textSecondary();
    if (!m_match.error.isEmpty()) {
        title = tr("No edit audio");
        details = m_match.error;
        color = theme::playhead();
    } else if (!m_player->hasEditReview() || !shot) {
        title = tr("Edit audio");
        details = tr("Open a shot to match it to the edit.");
    } else if (!audio.error.isEmpty()) {
        title = tr("No edit audio");
        details = audio.error;
        color = theme::statusNeedsChanges();
    } else {
        if (m_player->editAudioPending()) title = tr("Loading mix…");
        else if (!m_player->hasAudioOutput()) title = tr("No audio device");
        else if (m_match.needsReview) title = tr("Check match");
        else title = tr("Edit audio");
        color = m_match.needsReview || !m_player->hasAudioOutput() ? theme::playhead() : theme::accent();
        const auto trim = m_player->editPath().sourceAt(0) - m_profile.board;
        QStringList parts = m_match.notes;
        if (!m_comparisonNote.isEmpty()) {
            parts.prepend(m_comparisonNote);
            if (m_companion.spans.isEmpty()) color = theme::playhead();
        }
        if (shot->underlyingOut > shot->out && shot->underlyingOut - shot->in == m_match.body)
            parts << tr("Upper %1 / lower %2 frames").arg(shot->out - shot->in).arg(m_match.body);
        parts << tr("%1 of %2 frames").arg(m_player->editPath().length()).arg(m_match.body);
        if (trim > 0) parts << QStringLiteral("TRIM %1K").arg(trim, 2, 10, QLatin1Char('0'));
        parts << QFileInfo(m_profile.guide).fileName();
        details = parts.join(QStringLiteral("  ·  "));
    }
    m_status->setStyleSheet(QStringLiteral("font-weight: 600; color: %1;").arg(color.name()));
    m_status->setText(title);
    m_detailText = details;
    fitDetails();
    QStringList tooltip{details};
    if (shot) {
        tooltip << QStringLiteral("IN %1").arg(timeline::timecode::fromFrame(shot->in, m_profile.rate));
        if (!shot->unusualSource && !shot->retimed)
            tooltip << tr("Offline edit") + QStringLiteral("  ") + shot->original.label(m_profile.board);
    }
    tooltip << m_profile.guide;
    m_details->setToolTip(tooltip.join(QLatin1Char('\n')));
}

void EditReviewBar::refreshPosition()
{
    if (!m_enabled || m_suspended) return;
    const auto* shot = m_match.occurrence();
    if (!shot || !m_player->hasEditReview()) {
        m_position->clear();
        return;
    }
    const auto offset = m_player->editPosition();
    const auto length = m_player->editPath().length();
    const int digits = std::max(3, int(QString::number(length).size()));
    const auto frame = offset < 0 ? QString(digits, QLatin1Char('-'))
                                 : QString::number(offset + 1).rightJustified(digits, QLatin1Char('0'));
    const auto tc = offset < 0 ? QStringLiteral("--:--:--:--")
                               : timeline::timecode::fromFrame(shot->in + offset, m_profile.rate);
    m_position->setText(QStringLiteral("%1/%2   REC %3").arg(frame)
                            .arg(length, digits, 10, QLatin1Char('0')).arg(tc));
}

} // namespace atk::ui
