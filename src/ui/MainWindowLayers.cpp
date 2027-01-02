#include "ui/MainWindow.h"

#include "annotation/AnnotationRenderer.h"
#include "annotation/AnnotationStore.h"
#include "project/Project.h"
#include "timeline/Timecode.h"
#include "timeline/TimelineModel.h"
#include "ui/AnnotationToolbar.h"
#include "ui/IconProvider.h"
#include "ui/NotesPanel.h"
#include "ui/TimelineWidget.h"
#include "ui/ViewerWidget.h"

#include <QAction>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileInfo>
#include <QLabel>
#include <QStatusBar>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace atk::ui {

void MainWindow::connectReviewLayers()
{
    auto* author = m_annotationToolbar->addAction(icons::icon(QStringLiteral("atk-author-edit")),
                                                  tr("Change Drawing Author"));
    author->setObjectName(QStringLiteral("ChangeDrawingAuthor"));
    author->setEnabled(false);
    connect(m_viewer, &ViewerWidget::annotationSelectionChanged, author, [this, author] {
        author->setEnabled(m_viewer->selectedItemId() != 0);
    });
    connect(author, &QAction::triggered, this, [this] {
        const auto id = m_viewer->selectedItemId();
        for (const auto& item : std::as_const(m_shown.frame.items)) {
            if (item.id != id || !m_layers.editable(item.author)) continue;
            const auto copy = item;
            changeNoteAuthors(copy.author, nullptr, &copy);
            return;
        }
    });
    connect(m_notesPanel, &NotesPanel::postingNameChanged, this, [this] {
        m_viewer->commitTextEdit();
        refreshLayerAccess();
    });
    connect(m_viewer, &ViewerWidget::postingBlocked, this, [this] {
        statusBar()->showMessage(tr("Show and unlock your reviewer layer in Notes (F6) to draw."), 4500);
    });
    connect(m_notesPanel, &NotesPanel::layerLockChanged, this, [this](const QString& name, bool locked) {
        m_viewer->commitTextEdit();
        auto names = m_project->lockedAuthors();
        if (locked) names.insert(name);
        else names.remove(name);
        m_project->setLockedAuthors(names);
    });
    connect(m_project.get(), &project::Project::authorLocksChanged, this, [this] {
        m_layers.locked = m_project->lockedAuthors();
        refreshLayerAccess();
        refreshNotesPanel();
    });
    connect(m_notesPanel, &NotesPanel::layerVisibilityChanged, this, [this](const QString& name, bool visible) {
        m_viewer->commitTextEdit();
        if (m_layers.solo) {
            // Changing a checkbox in solo mode starts from the displayed set.
            m_layers.hidden.clear();
            for (const auto& entry : m_authorCounts)
                for (auto it = entry.cbegin(); it != entry.cend(); ++it)
                    if (it.key() != *m_layers.solo) m_layers.hidden.insert(it.key());
            m_layers.solo.reset();
        }
        if (visible) m_layers.hidden.remove(name);
        else m_layers.hidden.insert(name);
        refreshLayerAccess();
        refreshAnnotationView();
    });
    connect(m_notesPanel, &NotesPanel::toggleSoloRequested, this, [this](QString name) {
        m_viewer->commitTextEdit();
        if (m_layers.solo == name) m_layers.solo.reset();
        else m_layers.solo = name;
        refreshLayerAccess();
        refreshAnnotationView();
    });
    connect(m_notesPanel, &NotesPanel::showAllRequested, this, [this] {
        m_viewer->commitTextEdit();
        m_layers.hidden.clear();
        m_layers.solo.reset();
        refreshLayerAccess();
        refreshAnnotationView();
    });
    connect(m_notesPanel, &NotesPanel::offlineClipRequested, this, &MainWindow::inspectOfflineClip);
    connect(m_project.get(), &project::Project::annotationsChanged, this,
            [this](const QUuid& id) { m_authorCounts.remove(id); });
    connect(m_project.get(), &project::Project::entriesChanged, this, &MainWindow::refreshReviewSources);
    refreshLayerAccess();
}

void MainWindow::refreshLayerAccess()
{
    ++m_imagePasteContext;
    const auto name = m_notesPanel->reviewerName();
    m_annotations->setPostingAuthor(name);
    m_annotations->setLayers(m_layers);
    m_viewer->setAnnotationAccess(m_layers.locked, m_layers.editable(name));
    refreshDrawingTarget();
    updatePasteActions();
}

void MainWindow::refreshAnnotationView()
{
    m_shownTake = {};
    m_annotationView.reset(m_annotations->annotations(), m_layers.visible());
    refreshViewerAnnotations();
    m_timelineWidget->setAnnotatedFrames(m_annotationView.visible().annotatedFrames());
    refreshHoldSpans();
    refreshNotesPanel();
}

void MainWindow::removeShownContent(const annotation::FrameAnnotation& content)
{
    QMap<qint64, QVector<quint64>> drawings;
    QVector<quint64> notes;
    for (const auto& item : content.items)
        if (m_layers.editable(item.author)) drawings[m_shown.origins.value(item.author, content.frame)].append(item.id);
    for (const auto& note : content.notes)
        if (m_layers.editable(note.author)) notes.append(note.id);
    m_annotations->beginEditGroup();
    for (auto it = drawings.cbegin(); it != drawings.cend(); ++it)
        m_annotations->removeContent(it.key(), it.value(), {});
    if (!notes.isEmpty()) m_annotations->removeContent(content.frame, {}, notes);
    m_annotations->endEditGroup();
}

void MainWindow::refreshReviewSources()
{
    // Probe progress also emits entriesChanged. Don't rebuild the note list
    // or rescan all drawings for every probe.
    QVector<QPair<QUuid, QString>> offline;
    QSet<QUuid> ids;
    bool changed = false;
    bool playable = false;
    for (const auto& entry : m_project->entries()) {
        playable |= entry.canOpen();
        ids.insert(entry.id);
        if (!m_authorCounts.contains(entry.id)) changed = true;
        if (!entry.canOpen() && !entry.annotations.isEmpty()) {
            const auto file = entry.source ? entry.source->filePath() : entry.storedPath;
            offline.append({entry.id, QFileInfo(file).fileName()});
        }
    }
    // Reopening a wholly offline project clears the active index after
    // replacing its entries. Resolve that change even if the list is cached.
    const auto previous = m_reviewOfflineId;
    if (std::none_of(offline.cbegin(), offline.cend(), [this](const auto& pair) {
            return pair.first == m_reviewOfflineId;
        })) m_reviewOfflineId = {};
    if (m_reviewOfflineId.isNull() && !playable && m_project->activeIndex() < 0 && !offline.isEmpty())
        m_reviewOfflineId = offline.first().first;
    if (!changed && m_authorCounts.size() == ids.size() && m_offlineClips == offline
        && previous == m_reviewOfflineId
        && m_notesPanel->currentFrame() == (m_reviewOfflineId.isNull() ? m_displayedFrameIndex : -1)) return;
    m_authorCounts.removeIf([&](auto it) { return !ids.contains(it.key()); });
    m_offlineClips = std::move(offline);
    refreshNotesPanel();
}

void MainWindow::inspectOfflineClip(const QUuid& id)
{
    m_reviewOfflineId = id;
    refreshNotesPanel();
    if (!id.isNull()) {
        showReviewDock(m_notesDock);
    }
}

void MainWindow::refreshNotesPanel()
{
    annotation::AuthorCounts counts;
    for (const auto& entry : m_project->entries()) {
        if (!m_authorCounts.contains(entry.id))
            annotation::countAuthors(m_authorCounts[entry.id], entry.annotations);
        const auto& clip = *m_authorCounts.constFind(entry.id);
        for (auto it = clip.cbegin(); it != clip.cend(); ++it) {
            auto& count = counts[it.key()];
            count.notes += it->notes;
            count.drawings += it->drawings;
        }
    }
    // A removed layer must not keep blocking its author from posting when
    // the last row disappears, for example after undoing a merge.
    const bool leftSolo = m_layers.solo && !counts.contains(*m_layers.solo);
    if (leftSolo) m_layers.solo.reset();
    const auto removed = m_layers.hidden.removeIf([&](const QString& name) {
        return !counts.contains(name) && !m_layers.locked.contains(name);
    });
    if (leftSolo || removed) {
        refreshLayerAccess();
        refreshAnnotationView();
        return;
    }
    for (const auto& name : std::as_const(m_layers.locked)) counts[name];
    m_notesPanel->setLayers(counts, m_layers);
    m_notesPanel->setOfflineClips(m_offlineClips, m_reviewOfflineId);
    const int index = m_project->indexForId(m_reviewOfflineId);
    const bool offline = index >= 0 && !m_project->entries().at(index).canOpen();
    auto visible = offline ? annotation::filterAuthors(m_project->entries().at(index).annotations, m_layers.visible())
                           : m_annotationView.visible();
    QVector<NoteRow> rows;
    for (const auto& frame : visible.frames()) {
        const QString timecode = offline ? tr("Offline") : timeline::timecode::fromFrame(frame.frame, m_timeline->frameRate());
        for (const auto& note : frame.notes) rows.append({frame.frame, timecode, note, frame.hasDrawings()});
        if (!offline) continue;
        // Show drawing-only instructions without touching the source path.
        // These summary cards never enter the annotation store or exports.
        QMap<QString, annotation::FrameNote> cards;
        QMap<QString, int> totals;
        for (const auto& item : frame.items) {
            auto& card = cards[item.author];
            card.id = item.id;
            card.author = item.author;
            ++totals[item.author];
            if (!item.text.isEmpty()) card.text += QLatin1Char('\n') + item.text;
        }
        for (auto& card : cards) {
            card.text.prepend(tr("%1 drawings · Click to preview").arg(totals.value(card.author)));
            rows.append({frame.frame, timecode, card, true});
        }
    }
    m_notesPanel->setNotes(rows);
    m_notesPanel->setCurrentFrame(offline ? -1 : m_displayedFrameIndex,
        timeline::timecode::fromFrame(std::max<qint64>(0, m_displayedFrameIndex), m_timeline->frameRate()),
        !offline && !m_annotationSourceId.isNull() && m_displayedFrameIndex >= 0);
}

void MainWindow::previewOfflineFrame(qint64 frame)
{
    const int index = m_project->indexForId(m_reviewOfflineId);
    if (index < 0) return;
    const auto& entry = m_project->entries().at(index);
    annotation::AnnotationView view;
    view.reset(entry.annotations, m_layers.visible());
    auto shown = view.at(frame, m_holdMode != annotation::HoldMode::Off);
    if (shown.frame.items.isEmpty()) return;
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("OfflineReviewPreview"));
    dialog.setWindowTitle(tr("Offline · %1 · Frame %2").arg(entry.displayName).arg(frame + 1));
    auto* layout = new QVBoxLayout(&dialog);
    auto* label = new QLabel(&dialog);
    QImage preview(1280, 720, QImage::Format_ARGB32_Premultiplied);
    preview.fill(QColor(85, 85, 85));
    annotation::AnnotationRenderer::renderOnto(preview, shown.frame);
    label->setPixmap(QPixmap::fromImage(preview.scaledToWidth(800, Qt::SmoothTransformation)));
    layout->addWidget(label);
    layout->addWidget(new QLabel(tr("Approximate 16:9 preview. Relink media to check the original framing."), &dialog));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

} // namespace atk::ui
