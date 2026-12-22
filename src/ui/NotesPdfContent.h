#pragma once

#include <QObject>

class QCheckBox;
class QComboBox;
class QVBoxLayout;
class QWidget;

namespace atk::exporter { struct ReviewNotesOptions; }

namespace atk::ui {
class ApplicationSettings;

/// Shared content and numbering controls in both notes PDF dialogs.
class NotesPdfContent final : public QObject {
    Q_OBJECT
public:
    NotesPdfContent(QVBoxLayout* output, QVBoxLayout* card, QWidget* parent, const QString& prefix,
                    int tracingPaperPercent);
    void setDefaults(const ApplicationSettings& settings);
    void setCombined(bool combined);
    void setIncludeNoteText(bool include);
    bool includeNoteText() const;
    bool includeResolved() const;
    void applyTo(exporter::ReviewNotesOptions& options) const;

signals:
    void filterChanged();

private:
    QComboBox* m_paper;
    QComboBox* m_pageLayout;
    bool m_combined = false;
    bool m_clipImagePriority = false;
    bool m_playlistImagePriority = true;
    QCheckBox* m_text;
    QCheckBox* m_drawingText;
    QCheckBox* m_resolved;
    QComboBox* m_frames;
    QCheckBox* m_sourceTc;
    QCheckBox* m_counter;
    QComboBox* m_tracingPaper;
};
} // namespace atk::ui
