#pragma once

#include "media/VideoFrame.h"
#include "timeline/ReviewSequence.h"

#include <QWidget>

class QAction;
class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QGridLayout;
class QLabel;
class QToolButton;

namespace atk::ui {

class ReviewAudioButton;

class SequenceBar final : public QWidget {
    Q_OBJECT
public:
    SequenceBar(QAction* previousCut, QAction* nextCut, QWidget* parent);
    void setSequence(const timeline::ReviewSequence* edit);
    void setAudioState(bool loading, bool available, const QString& other = {});
    void showFrame(const timeline::ReviewSequence& edit, const media::VideoFrame& frame,
                   bool available, bool previousAvailable, bool audioAvailable);
    bool latestOnly() const;
    const QString& picture() const { return m_picture; }
    const QString& reviewHint() const { return m_reviewHint; }
    void setRollReport(const QString& summary, const QStringList& details);

signals:
    void navigate(int cut);
    void filterChanged();
    void pictureChanged();
    void returnToSequence();
    void openShot(bool compare);
    void chooseTake();
    void importRoll();
    void configure();
    void switchAudio(const QString& path);

protected:
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    void arrange();
    void updateInfo();
    QGridLayout* m_grid;
    QHBoxLayout *m_navigation, *m_details, *m_actions;
    int m_rows = 0;
    QString m_fullInfo;
    QToolButton *m_back, *m_next, *m_shot, *m_compare, *m_choose, *m_return;
    ReviewAudioButton* m_audio;
    QAction* m_report;
    QString m_reportTitle, m_reportText;
    QComboBox* m_cuts;
    QCheckBox* m_latest;
    QLabel* m_info;
    QString m_lastInfo, m_status, m_picture, m_reviewHint;
};

} // namespace atk::ui
