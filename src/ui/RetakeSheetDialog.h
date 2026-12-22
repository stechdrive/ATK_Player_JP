#pragma once

#include "annotation/ReviewLayers.h"
#include "review/RetakeSheet.h"

#include <QDialog>
#include <QHash>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTableView;
class QTableWidget;

namespace atk::ui {

class RetakeInputModel;
class ReviewAuthorPicker;

class RetakeSheetDialog final : public QDialog {
    Q_OBJECT
public:
    ~RetakeSheetDialog() override;
    RetakeSheetDialog(const QVector<project::SourceEntry>& playlist, const QSet<QUuid>& selected,
                      const QUuid& current, const annotation::AuthorFilter& visible, QWidget* parent = nullptr);

private:
    QWidget* selectionPage(const annotation::AuthorCounts& authors, const annotation::AuthorFilter& visible);
    QWidget* previewPage();
    void refreshFilter();
    void refreshSelection();
    void editSelectedCuts();
    void showPreview();
    void showRow(int index);
    void updateRow();
    void refreshActions();
    void copy(review::RetakeColumns columns);

    RetakeInputModel* m_input = nullptr;
    QSet<QUuid> m_selected;
    QUuid m_current;
    QStackedWidget* m_pages = nullptr;
    QComboBox* m_scope = nullptr;
    ReviewAuthorPicker* m_authors = nullptr;
    QCheckBox* m_resolved = nullptr;
    QTableView* m_instructions = nullptr;
    QPushButton* m_assign = nullptr;
    QPushButton* m_missing = nullptr;
    QLabel* m_selectionSummary = nullptr;
    QPushButton* m_next = nullptr;

    struct Edit {
        QString body;
        QString take;
        bool confirmed = false;
    };
    // Never reuse edited prose after changing who or what a cut contains.
    QHash<QVector<int>, Edit> m_edits;
    QVector<review::RetakeRow> m_rows;
    QSet<int> m_confirmed;
    QTableWidget* m_preview = nullptr;
    QLineEdit* m_cut = nullptr;
    QLineEdit* m_take = nullptr;
    QPlainTextEdit* m_body = nullptr;
    QLabel* m_mixed = nullptr;
    QCheckBox* m_confirm = nullptr;
    QCheckBox* m_span = nullptr;
    QLabel* m_message = nullptr;
    QPushButton* m_copyCuts = nullptr;
    QPushButton* m_copyBodies = nullptr;
    QPushButton* m_copyAll = nullptr;
};

} // namespace atk::ui
