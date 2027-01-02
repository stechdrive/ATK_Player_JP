#pragma once

#include "timeline/ReviewSequence.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;

namespace atk::ui {

class SequenceTakeDialog final : public QDialog {
    Q_OBJECT
public:
    enum Result { Preview = 2, Compare, Locate };
    SequenceTakeDialog(const timeline::ReviewSequence& sequence, const QHash<QUuid, QString>& paths,
                       int current, QWidget* parent);
    int cutIndex() const;
    QUuid source() const;
    QUuid companion() const;
    bool locked() const;
    timeline::EditPath path() const;

private:
    void fillCuts(int preferred);
    void fillTakes();
    void fillChoices();
    void refresh();

    const timeline::ReviewSequence m_edit;
    const QHash<QUuid, QString> m_files;
    timeline::EditMatch m_match;
    QComboBox *m_filter, *m_cuts, *m_takes, *m_b, *m_choices;
    QCheckBox* m_lock;
    QSpinBox* m_first;
    QLabel *m_current, *m_details, *m_path;
    QPushButton *m_accept, *m_preview, *m_compare, *m_locate;
};

} // namespace atk::ui
