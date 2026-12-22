#pragma once

#include "project/ReviewMerge.h"

#include <QDialog>

class QLabel;
class QPushButton;
class QTableWidget;
class QTimer;

namespace atk::ui {

class ReviewMergeDialog final : public QDialog {
    Q_OBJECT
public:
    ReviewMergeDialog(const project::Project& project, QVector<project::ReviewInput> inputs,
                      const QString& reviewer, QWidget* parent = nullptr);

    const project::ReviewMergePlan& plan() const { return m_plan; }
    bool stillMatches(const project::Project& live) const;

private:
    void scheduleRefresh();
    void rebuild();
    void fillRow(int index, const project::ReviewMergeRow& row);

    QVector<project::SourceEntry> m_current;
    QSet<QString> m_locks;
    QStringList m_categories;
    QVector<project::ReviewInput> m_inputs;
    project::ReviewMergeOptions m_options;
    project::ReviewMergePlan m_plan;
    QHash<int, int> m_clipNumbers;
    QTimer* m_refresh = nullptr;
    QTableWidget* m_rows = nullptr;
    QLabel* m_summary = nullptr;
    QPushButton* m_apply = nullptr;
};

} // namespace atk::ui
