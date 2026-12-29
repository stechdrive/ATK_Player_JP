#pragma once

#include "ui/EditReviewDialog.h"

#include <QPointer>
#include <QWidget>

class QToolButton;
namespace atk::playback { class PlaybackController; }

namespace atk::ui {

class ApplicationSettings;

class EditReviewBar final : public QWidget {
    Q_OBJECT
public:
    EditReviewBar(playback::PlaybackController* player, ApplicationSettings* settings,
                  QAction* stepAudio, QWidget* parent);

    void configure();
    void loadSetup(const QString& path);
    void setReviewEnabled(bool enabled);
    void setSuspended(bool suspended);
    void matchSource(int occurrence = -1);
    void cycle(int direction);
    bool enabled() const { return m_enabled; }
    bool canCycle() const;
    int board() const { return m_profile.board; }

signals:
    void controlsChanged();

private:
    bool eventFilter(QObject* object, QEvent* event) override;
    void fitDetails();
    void applyChoice();
    void refreshStatus();
    void refreshPosition();

    playback::PlaybackController* m_player;
    ApplicationSettings* m_settings;
    EditReviewProfile m_profile;
    timeline::EditReview m_index;
    timeline::EditMatch m_match;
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
    QToolButton* m_back;
    QToolButton* m_forward;
};

} // namespace atk::ui
