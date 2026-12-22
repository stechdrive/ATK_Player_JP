#include "ui/MainWindow.h"

#include "annotation/AnnotationStore.h"
#include "project/Project.h"
#include "ui/NotesPanel.h"
#include "ui/ViewerWidget.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace atk::ui {

void MainWindow::changeNoteAuthors(const QString& initialName, const annotation::FrameNote* single,
                                   const annotation::AnnotationItem* drawing)
{
    const auto generation = m_projectGeneration;
    QMap<QString, project::NoteAuthorTargets> authors;
    const bool one = single || drawing;
    if (one) {
        if (m_annotationSourceId.isNull() || !m_layers.editable(initialName)) return;
        if (single) authors[initialName].notesByClip[m_annotationSourceId].insert(single->id, single->createdMsUtc);
        else authors[initialName].drawingsByClip[m_annotationSourceId].insert(drawing->id, drawing->reviewId);
    } else {
        authors = m_project->noteAuthors(true);
    }

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("NoteAuthorDialog"));
    dialog.setWindowTitle(one ? NotesPanel::tr("Change Author") : NotesPanel::tr("Change Authors in Project"));
    dialog.setMinimumWidth(380);
    auto* layout = new QVBoxLayout(&dialog);
    auto* scope = new QLabel(drawing ? tr("Only this drawing will change.")
        : single ? tr("Only this note will change.")
        : tr("Match exact reviewer names across all clips. Include filtered and resolved notes. Hidden or locked layers cannot be edited."), &dialog);
    scope->setWordWrap(true);
    layout->addWidget(scope);

    auto* form = new QFormLayout;
    auto* previous = new QComboBox(&dialog);
    previous->setObjectName(QStringLiteral("NoteAuthorFrom"));
    previous->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    previous->setEnabled(!one && !authors.isEmpty());
    for (auto it = authors.cbegin(); it != authors.cend(); ++it)
        previous->addItem(it.key().isEmpty() ? tr("(Anonymous)") : it.key(), it.key());
    const int initial = previous->findData(initialName);
    if (initial >= 0) previous->setCurrentIndex(initial);
    form->addRow(tr("Current author"), previous);

    auto* kinds = new QComboBox(&dialog);
    kinds->setObjectName(QStringLiteral("AuthorTargetTypes"));
    kinds->addItems({tr("Notes and drawings"), tr("Notes only"), tr("Drawings only")});
    if (one) kinds->hide();
    else form->addRow(tr("Apply to"), kinds);
    auto* next = new QLineEdit(&dialog);
    next->setObjectName(QStringLiteral("NoteAuthorTo"));
    next->setMaxLength(annotation::AnnotationLimits::kMaxAuthorLength);
    next->setPlaceholderText(tr("Leave blank for anonymous"));
    next->setEnabled(!authors.isEmpty());
    form->addRow(tr("New author"), next);
    layout->addLayout(form);
    auto* count = new QLabel(&dialog);
    count->setObjectName(QStringLiteral("NoteAuthorCount"));
    count->setWordWrap(true);
    layout->addWidget(count);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* apply = buttons->button(QDialogButtonBox::Ok);
    apply->setObjectName(QStringLiteral("NoteAuthorApply"));
    apply->setProperty("atkRole", QStringLiteral("primary"));
    apply->setDefault(true);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto selection = [&] {
        auto result = authors.value(previous->currentData().toString());
        if (kinds->currentIndex() == 1) result.drawingsByClip.clear();
        if (kinds->currentIndex() == 2) result.notesByClip.clear();
        return result;
    };
    const auto validate = [&] {
        const auto name = next->text().trimmed();
        const auto from = previous->currentData().toString();
        const auto targets = selection();
        const bool blocked = !m_layers.editable(from) || m_layers.locked.contains(name);
        const auto notes = targets.count();
        const auto drawings = targets.drawingCount();
        QSet<QUuid> clips(targets.notesByClip.keyBegin(), targets.notesByClip.keyEnd());
        for (auto it = targets.drawingsByClip.cbegin(); it != targets.drawingsByClip.cend(); ++it)
            clips.insert(it.key());
        if (previous->currentIndex() < 0) count->setText(tr("There are no reviews in this project."));
        else if (blocked) count->setText(tr("Show and unlock the source reviewer and unlock the destination first."));
        else if (drawings > 0) count->setText(tr("Notes (%1) · Drawings (%2) · Clips (%3)")
                                                 .arg(notes).arg(drawings).arg(clips.size()));
        else count->setText(tr("Matching notes (%1) · Clips (%2)").arg(notes).arg(clips.size()));
        count->setVisible(!one || blocked);
        apply->setText(name.isEmpty() ? tr("Make Anonymous") : tr("Change"));
        apply->setEnabled(!blocked && notes + drawings > 0 && name != from);
    };
    const auto preview = [&] {
        next->setText(previous->currentData().toString());
        next->selectAll();
        validate();
    };
    connect(previous, &QComboBox::currentIndexChanged, &dialog, preview);
    connect(next, &QLineEdit::textChanged, &dialog, validate);
    connect(kinds, &QComboBox::currentIndexChanged, &dialog, validate);
    preview();
    next->setFocus();
    if (dialog.exec() != QDialog::Accepted || !apply->isEnabled() || generation != m_projectGeneration) return;

    const QString from = previous->currentData().toString();
    const QString to = next->text().trimmed();
    const auto targets = selection();
    m_viewer->commitTextEdit();
    // Keep only the original matches, even when another author already
    // uses the destination name. The window owns both the project and stack.
    m_annotations->pushProjectEdit(dialog.windowTitle(), [this, generation, targets, from, to](bool forward) {
        if (generation != m_projectGeneration
            || !m_project->changeNoteAuthors(targets, forward ? from : to, forward ? to : from)) return false;
        const int active = m_project->indexForId(m_annotationSourceId);
        if (active >= 0 && (targets.notesByClip.contains(m_annotationSourceId)
                            || targets.drawingsByClip.contains(m_annotationSourceId))) {
            m_annotations->setAnnotations(m_project->entries().at(active).annotations,
                                         annotation::AnnotationStore::BindMode::RefreshProjectEdit);
        } else {
            refreshNotesPanel();
        }
        return true;
    });
    // Ctrl+Z should undo the rename, even if a text field previously had focus.
    if (m_notesPanel->isVisible()) m_notesPanel->focusList();
}

} // namespace atk::ui
