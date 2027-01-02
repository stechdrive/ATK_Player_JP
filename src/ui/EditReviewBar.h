#pragma once

#include "ui/EditReviewDialog.h"

#include <QPointer>
#include <QWidget>

class QToolButton;
namespace atk::playback { class PlaybackController; }

namespace atk::ui {

class ApplicationSettings;
class ReviewAudioButton;

class EditReviewBar final : public QWidget {
    Q_OBJECT
public:
    EditReviewBar(playback::PlaybackController* player, ApplicationSettings* settings,
                  QAction* stepAudio, QWidget* parent);

    void configure();
    void loadSetup(const QString& path);
    void selectEdit(const QStringList& edls, const QStringList& sources);
    void setReviewEnabled(bool enabled);
    void setSuspended(bool suspended);
    void setCompanion(const media::MediaMetadata* movie);
    const timeline::EditPath& companionPath() const { return m_companion; }
    EditReviewProfile profile() const;
    void setSequence(const timeline::ReviewSequence* sequence);
    void updateSequenceAudio(const timeline::ReviewSequence& sequence);
    void preparePlaylistClip(const timeline::ReviewSequence& sequence, const QUuid& id);
    void openSequenceShot(const timeline::ReviewSequence& sequence, int cut,
                          const timeline::EditPath& path, qint64 offset);
    void matchSource(int occurrence = -1, qint64 offset = -1);
    void cycle(int direction);
    bool enabled() const { return m_enabled && !m_suspended; }
    bool canCycle() const;
    int board() const { return m_profile.board; }

signals:
    void reviewStarting();
    void sequenceRequested(const EditReviewProfile& profile);
    void controlsChanged();

private:
    bool eventFilter(QObject* object, QEvent* event) override;
    void fitDetails();
    void applyChoice(qint64 offset = -1);
    void refreshStatus();
    void refreshPosition();

    playback::PlaybackController* m_player;
    ApplicationSettings* m_settings;
    EditReviewProfile m_profile;
    timeline::EditReview m_index;
    enum class Setup { Standalone, Sequence, SequenceOff };
    Setup m_setup = Setup::Standalone;
    timeline::ReviewSequence::PlaylistMatch m_sequenceMatch;
    timeline::EditMatch m_match;
    timeline::EditPath m_companion;
    QString m_comparisonNote;
    QString m_matchedSource;
    qint64 m_returnPosition = -1;
    bool m_enabled = false;
    bool m_suspended = false;
    QPointer<EditReviewDialog> m_dialog;

    QLabel* m_cut;
    QLabel* m_status;
    QLabel* m_details;
    QString m_detailText;
    QLabel* m_position;
    QComboBox* m_occurrence;
    QComboBox* m_choice;
    QComboBox* m_mode;
    QSpinBox* m_first;
    ReviewAudioButton* m_audio;
    QToolButton* m_back;
    QToolButton* m_forward;
};

} // namespace atk::ui
