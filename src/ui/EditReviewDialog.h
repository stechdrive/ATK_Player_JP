#pragma once

#include "media/EditAudio.h"
#include "timeline/ReviewSequence.h"

#include <QDialog>
#include <QFuture>
#include <QPointer>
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
    timeline::AudioPlacements otherAudio;

    static EditReviewProfile fromSequence(const timeline::ReviewSequence& sequence);
    bool switchAudio(const QString& path);
    QByteArray serialize() const;
    static std::optional<EditReviewProfile> parse(const QByteArray& data);
};

class EditReviewDialog final : public QDialog {
    Q_OBJECT
public:
    explicit EditReviewDialog(const EditReviewProfile& profile, QWidget* parent = nullptr,
                              bool sequence = false, const timeline::ReviewSequence* existing = nullptr);
    ~EditReviewDialog() override;
    void setReference(const QString& path);
    void selectAudio(const QString& path);
    QString referencePath() const;
    qint64 referenceStart() const;
    bool silent() const;
    void setProfile(const EditReviewProfile& profile);
    void selectEdit(const QStringList& edls, const QStringList& sources = {});
    void loadFile(const QString& path);
    EditReviewProfile profile() const;
    const timeline::EditReview& index() const { return m_index; }

signals:
    void sequenceRequested(const EditReviewProfile& profile);

private:
    struct Inspection;
    struct Inspector;
    struct ReferenceInfo {
        timeline::ReviewSequence edit;
        QString embeddedTC;
        QString error;
        qint64 frames = -1;
        bool exact = false;
    };
    const timeline::ReviewSequence& referenceEdit() const;
    bool refreshReference();
    void showReferenceDetails();
    void refresh();
    void inspect(bool audioOnly = false);
    void setTiming(const QString& tc, int offset, bool automatic);
    void setCandidates(const QStringList& paths);
    void chooseEdls();
    void chooseGuide();
    void loadProfile();
    void saveProfile();
    void setFiles(const QStringList& edls, const QString& guide);

    QString m_referencePath;
    QLineEdit* m_reference = nullptr;
    QLineEdit* m_referenceTC = nullptr;
    QCheckBox* m_silent = nullptr;
    timeline::ReviewSequence m_savedEdit;
    QStringList m_edls;
    QString m_guide;
    QStringList m_supplied;
    ReferenceInfo m_referenceInfo;
    QLabel* m_referenceStatus = nullptr;
    QPushButton* m_referenceDetails = nullptr;
    QString m_notice;
    timeline::AudioPlacements m_otherAudio;
    QStringList m_candidates;
    bool m_automaticTime = false;
    QFuture<void> m_inspection;
    QPointer<QThread> m_inspectionThread;
    Inspector* m_inspector = nullptr;
    QLabel* m_files;
    QComboBox* m_audio;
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
