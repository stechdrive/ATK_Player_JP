#pragma once

#include "media/VideoFrame.h"
#include "timeline/Edl.h"
#include "ui/FootageOverlay.h"
#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableView;

namespace atk::ui {

class EdlTableModel;

class EdlImportDialog final : public QDialog {
    Q_OBJECT
public:
    EdlImportDialog(const timeline::Edl& edl, const media::MediaMetadata& movie,
                    const FootageOverlay& existing, int leader, const media::VideoFrame& frame,
                    QWidget* parent);
    const timeline::EdlPlan& plan() const { return m_plan; }
    int leaderFrames() const;
    void showFrame(const media::VideoFrame& frame);

signals:
    void seekRequested(qint64 frame);

private:
    void rebuild();
    void updateTable();
    void updatePreview();
    void seek(qint64 frame);

    timeline::Edl m_edl;
    timeline::EdlPlan m_plan;
    const media::MediaMetadata m_movie;
    const timeline::FootageMarkers m_existing;
    FootageOverlay m_overlay;
    std::optional<qint64> m_origin;
    qint64 m_displayed = -1;
    qint64 m_requested = -1;

    QLineEdit* m_timecode = nullptr;
    QSpinBox* m_leader = nullptr;
    QLabel* m_summary = nullptr;
    QComboBox* m_filter = nullptr;
    EdlTableModel* m_model = nullptr;
    QTableView* m_table = nullptr;
    QLabel* m_picture = nullptr;
    QLabel* m_count = nullptr;
    QLabel* m_position = nullptr;
    QLabel* m_details = nullptr;
    QPushButton* m_apply = nullptr;
};

} // namespace atk::ui
