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

void MainWindow::changeNoteAuthors(const QString& initialName, const annotation::FrameNote* single)
{
    const auto generation = m_projectGeneration;
    QMap<QString, project::NoteAuthorTargets> authors;
    if (single) {
        if (m_annotationSourceId.isNull()) return;
        authors[initialName].notesByClip[m_annotationSourceId].insert(single->id, single->createdMsUtc);
    } else {
        authors = m_project->noteAuthors();
    }

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("NoteAuthorDialog"));
    dialog.setWindowTitle(single ? NotesPanel::tr("Change Author") : NotesPanel::tr("Change Authors in Project"));
    dialog.setMinimumWidth(380);
    auto* layout = new QVBoxLayout(&dialog);
    auto* scope = new QLabel(single ? tr("Only this note will change.")
        : tr("Matches the exact name across all clips, including hidden and resolved notes."), &dialog);
    scope->setWordWrap(true);
    layout->addWidget(scope);

    auto* form = new QFormLayout;
    auto* previous = new QComboBox(&dialog);
    previous->setObjectName(QStringLiteral("NoteAuthorFrom"));
    previous->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    previous->setEnabled(!single && !authors.isEmpty());
    for (auto it = authors.cbegin(); it != authors.cend(); ++it)
        previous->addItem(it.key().isEmpty() ? tr("(Anonymous)") : it.key(), it.key());
    const int initial = previous->findData(initialName);
    if (initial >= 0) previous->setCurrentIndex(initial);
    form->addRow(tr("Current author"), previous);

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
    const auto validate = [=] {
        const auto name = next->text().trimmed();
        apply->setText(name.isEmpty() ? tr("Make Anonymous") : tr("Change"));
        apply->setEnabled(previous->currentIndex() >= 0 && name != previous->currentData().toString());
    };
    const auto preview = [&, validate] {
        const auto from = previous->currentData().toString();
        next->setText(from);
        next->selectAll();
        const auto it = authors.constFind(from);
        count->setText(it == authors.cend() ? tr("There are no notes in this project.")
            : tr("Matching notes (%1) · Clips (%2)").arg(it->count()).arg(it->notesByClip.size()));
        count->setVisible(!single);
        validate();
    };
    connect(previous, &QComboBox::currentIndexChanged, &dialog, preview);
    connect(next, &QLineEdit::textChanged, &dialog, validate);
    preview();
    next->setFocus();
    if (dialog.exec() != QDialog::Accepted || !apply->isEnabled() || generation != m_projectGeneration) return;

    const QString from = previous->currentData().toString();
    const QString to = next->text().trimmed();
    const auto targets = authors.value(from);
    m_viewer->commitTextEdit();
    // Keep only the original matches, even when another author already
    // uses the destination name. The window owns both the project and stack.
    m_annotations->pushProjectEdit(dialog.windowTitle(), [this, generation, targets, from, to](bool forward) {
        if (generation != m_projectGeneration
            || !m_project->changeNoteAuthors(targets, forward ? from : to, forward ? to : from)) return false;
        const int active = m_project->indexForId(m_annotationSourceId);
        if (active >= 0 && targets.notesByClip.contains(m_annotationSourceId)) {
            m_annotations->setAnnotations(m_project->entries().at(active).annotations,
                                         annotation::AnnotationStore::BindMode::RefreshProjectEdit);
        }
        return true;
    });
    // Ctrl+Z should undo the rename, even if a text field previously had focus.
    if (m_notesPanel->isVisible()) m_notesPanel->focusList();
}

} // namespace atk::ui
