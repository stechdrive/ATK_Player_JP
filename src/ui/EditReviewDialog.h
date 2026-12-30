#pragma once

#include "media/EditAudio.h"
#include "timeline/EditReview.h"

#include <QDialog>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace atk::ui {

struct EditReviewProfile {
    QStringList edls;
    QString guide;
    media::FrameRate rate;
    QString startTC;
    int board = 8;
    int tail = 0;
    int offset48k = 0;
    bool editOnly = true;

    QByteArray serialize() const;
    static std::optional<EditReviewProfile> parse(const QByteArray& data);
};

class EditReviewDialog final : public QDialog {
    Q_OBJECT
public:
    explicit EditReviewDialog(const EditReviewProfile& profile, QWidget* parent = nullptr);
    void setProfile(const EditReviewProfile& profile);
    void selectEdit(const QStringList& edls, const QStringList& sources = {});
    void loadFile(const QString& path);
    EditReviewProfile profile() const;
    const timeline::EditReview& index() const { return m_index; }

private:
    void refresh();
    void inspect();
    void chooseEdls();
    void chooseGuide();
    void loadProfile();
    void saveProfile();
    void setFiles(const QStringList& edls, const QString& guide);

    QStringList m_edls;
    QString m_guide;
    QStringList m_supplied;
    QString m_notice;
    bool m_auto = false;
    QLabel* m_files;
    QLabel* m_audio;
    QComboBox* m_rate;
    QLineEdit* m_origin;
    QSpinBox* m_leader;
    QSpinBox* m_tail;
    QSpinBox* m_offset;
    QCheckBox* m_edited;
    QLabel* m_summary;
    QPushButton* m_apply;
    QPushButton* m_save;
    QPushButton* m_embedded;
    QPushButton* m_find;
    quint64 m_generation = 0;
    bool m_pending = false;
    media::EditAudioInfo m_info;
    timeline::EditReview m_index;
};

} // namespace atk::ui
