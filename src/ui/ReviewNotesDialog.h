#pragma once

#include "export/ReviewNotesPdf.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace atk::ui {

class ApplicationSettings;
class NotesPdfContent;

/// Destination, paper size and shared review content options. Counts drawings
/// and eligible F6 comments independently of the optional copies of D text.
class ReviewNotesDialog final : public QDialog {
    Q_OBJECT

public:
    ReviewNotesDialog(const annotation::SourceAnnotations& annotations, const QString& suggestedPath,
                      int tracingPaperPercent = 0, QWidget* parent = nullptr, bool hasPlaybackRange = false);

    exporter::ReviewNotesOptions options() const;
    QString destination() const;
    void setOpenWhenDone(bool open);
    bool openWhenDone() const;
    void setDefaults(const ApplicationSettings& settings);
    void setVisibleReviewers(const annotation::AuthorFilter& visible);
    void setIncludeNoteText(bool include);
    bool includeNoteText() const;

private:
    void browse();
    void refreshSummary();

    annotation::SourceAnnotations m_annotations;
    bool m_hasPlaybackRange;
    QLineEdit* m_destination = nullptr;
    NotesPdfContent* m_content = nullptr;
    QCheckBox* m_openWhenDone = nullptr;
    QLabel* m_summary = nullptr;
    QPushButton* m_export = nullptr;
};

} // namespace atk::ui
