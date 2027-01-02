#include "ui/MainWindow.h"
#include "ui/EditReviewBar.h"

#include "annotation/AnnotationStore.h"
#include "playback/CompareSession.h"
#include "playback/CompareVideoLane.h"
#include "project/Project.h"
#include "timeline/TimelineModel.h"
#include "ui/ApplicationSettings.h"
#include "ui/ComparisonCompositeWidget.h"
#include "ui/EdlImportDialog.h"
#include "ui/FootageMarkerDialog.h"
#include "ui/SequenceBar.h"
#include "ui/SourcesPanel.h"
#include "ui/TimelineWidget.h"
#include "ui/VideoFullscreenWindow.h"
#include "ui/ViewerWidget.h"
#include "ui/commands/CommandRegistry.h"

#include <QAction>
#include <QApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>
#include <QUndoCommand>
#include <algorithm>
#include <limits>

namespace atk::ui {
using commands::CommandId;
using timeline::FootageMarker;

namespace {

// The project owns the saved boundaries. Keep a delta and a stable source ID,
// so playlist reordering cannot send undo to the wrong clip.
class FootageMarkerCommand final : public QUndoCommand {
public:
    FootageMarkerCommand(project::Project* project, const QUuid& source,
                         const std::optional<FootageMarker>& before, const std::optional<FootageMarker>& after)
        : m_project(project), m_source(source), m_before(before), m_after(after)
    {
        if (!before) setText(MainWindow::tr("Add footage marker"));
        else if (!after) setText(MainWindow::tr("Delete footage marker"));
        else if (before->frame != after->frame) setText(MainWindow::tr("Move footage marker"));
        else setText(MainWindow::tr("Edit footage marker"));
    }

    void undo() override { apply(m_after, m_before); }
    void redo() override { apply(m_before, m_after); }

private:
    void apply(const std::optional<FootageMarker>& from, const std::optional<FootageMarker>& to)
    {
        if (!m_project || !m_project->changeFootageMarker(m_source, from, to)) setObsolete(true);
    }

    QPointer<project::Project> m_project;
    QUuid m_source;
    std::optional<FootageMarker> m_before;
    std::optional<FootageMarker> m_after;
};

class ClipLeaderCommand final : public QUndoCommand {
public:
    ClipLeaderCommand(project::Project* project, project::ClipLeaders before, project::ClipLeaders after)
        : m_project(project), m_before(std::move(before)), m_after(std::move(after))
    {
        setText(MainWindow::tr("Change first animation frame"));
    }
    void undo() override { apply(m_after, m_before); }
    void redo() override { apply(m_before, m_after); }

private:
    void apply(const project::ClipLeaders& from, const project::ClipLeaders& to)
    {
        if (!m_project || !m_project->replaceClipLeaders(from, to)) setObsolete(true);
    }
    QPointer<project::Project> m_project;
    project::ClipLeaders m_before;
    project::ClipLeaders m_after;
};

class ImportEdlCommand final : public QUndoCommand {
public:
    ImportEdlCommand(project::Project* project, const QUuid& id, const timeline::FootageMarkers& before,
                     const timeline::FootageMarkers& after)
        : m_project(project), m_source(id), m_before(before), m_after(after)
    {
        setText(MainWindow::tr("Import EDL footage markers"));
    }

    void undo() override { apply(m_after, m_before); }
    void redo() override { apply(m_before, m_after); }

private:
    void apply(const timeline::FootageMarkers& from, const timeline::FootageMarkers& to)
    {
        if (!m_project || !m_project->replaceFootageMarkers(m_source, from, to)) setObsolete(true);
    }

    QPointer<project::Project> m_project;
    QUuid m_source;
    timeline::FootageMarkers m_before;
    timeline::FootageMarkers m_after;
};

} // namespace

void MainWindow::importEdl(QStringList paths)
{
    if (m_project->activeIndex() < 0 || !m_playback->hasMedia() || m_footageDialog
        || findChild<EdlImportDialog*>()) return;
    auto movie = m_playback->metadata();
    movie.frameCount = m_timeline->frameCount();
    QWidget* owner = isVideoFullScreen() ? static_cast<QWidget*>(m_videoFullscreenWindow) : this;
    const auto title = tr("Create Footage Markers from EDL");
    if (movie.variableTimingHint || !movie.frameRate.isValid() || movie.frameCount <= 0
        || !movie.hasVideo || movie.isStillImage) {
        QMessageBox::warning(owner, title, tr("Open a constant-frame-rate movie before importing EDLs."));
        return;
    }
    if (m_playback->isPlaying()) m_playback->pause();
    const auto id = m_project->entries().at(m_project->activeIndex()).id;
    if (paths.isEmpty()) {
        paths = QFileDialog::getOpenFileNames(owner, title, QFileInfo(movie.filePath).absolutePath(),
                                              tr("Edit decision lists (*.edl *.EDL)"));
    }
    if (paths.isEmpty() || m_project->indexForId(id) != m_project->activeIndex() || m_project->activeIndex() < 0)
        return;
    const auto edl = timeline::Edl::read(paths, movie.frameRate);
    if (!edl.error().isEmpty()) {
        QMessageBox::warning(owner, title, edl.error());
        return;
    }
    const auto options = footageFor(m_project->entries().at(m_project->activeIndex()));
    const auto& frame = m_playback->currentVideoFrame();
    const auto original = frame.frameIndex;
    auto* dialog = new EdlImportDialog(edl, movie, options, m_settings->edlLeaderFrames(), frame, owner);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &EdlImportDialog::seekRequested, this, &MainWindow::seekToBoundary);
    connect(m_playback.get(), &playback::PlaybackController::frameChanged, dialog, &EdlImportDialog::showFrame);
    connect(m_project.get(), &project::Project::activeIndexChanged, dialog, &QDialog::reject);
    connect(dialog, &QDialog::finished, this, [this, dialog, id, original, before = options.markers](int result) {
        const int index = m_project->indexForId(id);
        if (index < 0 || m_project->activeIndex() != index) return;
        const auto& plan = dialog->plan();
        if (result != QDialog::Accepted || plan.placements == 0 || plan.markers == before) {
            if (original >= 0 && m_playback->navigationFrame() != original) seekToBoundary(original);
            return;
        }
        if (m_project->entries().at(index).footageMarkers != before) {
            statusBar()->showMessage(tr("Markers changed while previewing. Import the EDLs again."), 5000);
            return;
        }
        m_settings->setEdlLeaderFrames(dialog->leaderFrames());
        auto counter = m_settings->footageOverlay();
        counter.visible = true;
        m_settings->setFootageOverlay(counter);
        m_annotations->pushReviewCommand(std::make_unique<ImportEdlCommand>(m_project.get(), id, before, plan.markers));
        statusBar()->showMessage(tr("EDL · %1 cuts · %2 placements · %3 manual markers kept")
                                     .arg(plan.cuts).arg(plan.placements).arg(plan.preserved), 5000);
    });
    dialog->open();
}

void MainWindow::connectFootageMarkers()
{
    connect(m_sources, &SourcesPanel::clipLeaderRequested, this,
            [this](const QSet<QUuid>& ids, std::optional<int> frames) {
        project::ClipLeaders changes;
        for (const auto& id : ids) changes.insert(id, frames);
        setClipLeaders(changes);
    });
    connect(m_sources, &SourcesPanel::displayedFrameStartRequested, this, [this](const QUuid& id) {
        const auto frame = m_viewer->displayedFrameIndex();
        if (m_project->activeIndex() < 0 || m_project->indexForId(id) != m_project->activeIndex()
            || frame < 0 || frame > std::numeric_limits<int>::max()) return;
        setClipLeaders({{id, int(frame)}});
    });
    connect(m_viewer, &ViewerWidget::footageOffsetRequested, this, [this] { openFootageMarker(false); });
    connect(m_viewerB, &ViewerWidget::footageOffsetRequested, this, [this] { openFootageMarker(true); });
    connect(m_compareComposite, &ComparisonCompositeWidget::footageOffsetRequested,
            this, [this] { openFootageMarker(false); });
    connect(m_project.get(), &project::Project::activeIndexChanged, this, &MainWindow::refreshFootageCounter);
    connect(m_project.get(), &project::Project::entriesChanged, this, &MainWindow::refreshFootageCounter);
    connect(m_project.get(), &project::Project::footageMarkersChanged, this, &MainWindow::refreshFootageCounter);
    connect(m_timelineWidget, &TimelineWidget::footageMarkerActivated, this, &MainWindow::seekToBoundary);
    connect(m_timelineWidget, &TimelineWidget::footageMarkerEditRequested, this,
            [this](qint64 frame) { openFootageMarker(false, frame); });
    connect(m_timelineWidget, &TimelineWidget::footageMarkerDeleteRequested, this, [this](qint64 frame) {
        const auto* marker = m_timeline->footageMarkers().at(frame);
        if (marker && m_project->activeIndex() >= 0)
            changeFootageMarker(m_project->entries().at(m_project->activeIndex()).id, *marker, std::nullopt);
    });
    connect(m_timelineWidget, &TimelineWidget::footageMarkerMoved, this, [this](qint64 from, qint64 to) {
        const auto* marker = m_timeline->footageMarkers().at(from);
        if (!marker || m_project->activeIndex() < 0 || to < 0 || to >= m_timeline->frameCount() || to == from) return;
        if (m_timeline->footageMarkers().at(to)) {
            statusBar()->showMessage(tr("There is already a footage marker here."), 1800);
            return;
        }
        auto moved = *marker;
        if (moved.imported) moved.movedFrom = from;
        moved.imported = false;
        moved.frame = to;
        changeFootageMarker(m_project->entries().at(m_project->activeIndex()).id, *marker, moved);
    });
}

void MainWindow::setClipLeaders(const project::ClipLeaders& leaders)
{
    project::ClipLeaders before, after;
    for (const auto& entry : m_project->entries()) {
        const auto change = leaders.constFind(entry.id);
        if (change == leaders.cend() || change.value() == entry.leaderFrames) continue;
        before.insert(entry.id, entry.leaderFrames);
        after.insert(entry.id, change.value());
    }
    if (!after.isEmpty())
        m_annotations->pushReviewCommand(std::make_unique<ClipLeaderCommand>(
            m_project.get(), std::move(before), std::move(after)));
}

FootageOverlay MainWindow::footageFor(const project::SourceEntry& entry) const
{
    auto overlay = m_settings->footageOverlay();
    overlay.markers = entry.footageMarkers;
    overlay.leaderFrames = entry.leaderFrames;
    const auto& markers = overlay.markers.items();
    overlay.reserveBurnIn = std::any_of(markers.cbegin(), markers.cend(),
                                       [](const auto& m) { return m.imported || m.movedFrom.has_value(); });
    return overlay;
}

void MainWindow::refreshFootageCounter()
{
    const auto forSource = [&](int index) {
        if (index < 0) return m_settings->footageOverlay();
        const auto& entry = m_project->entries().at(index);
        auto overlay = footageFor(entry);
        const bool matchedB = isComparisonActive() && entry.id == m_compare->sourceBId()
            && !m_editReview->companionPath().spans.isEmpty();
        if (m_playback->hasEditReview() && (index == m_project->activeIndex() || matchedB))
            overlay.leaderFrames = m_editReview->board();
        // Preview a private copy. Nothing is saved or recorded until Enter.
        if (m_footageDialog && m_footagePreviewSource == entry.id) {
            const auto marker = m_footageDialog->marker();
            const auto* original = overlay.markers.at(marker.frame);
            overlay.markers.change(original ? std::optional(*original) : std::nullopt, marker);
        }
        return overlay;
    };
    const int active = m_project->activeIndex();
    m_timeline->setFootageMarkers(active < 0 ? timeline::FootageMarkers{}
                                             : m_project->entries().at(active).footageMarkers);
    const auto overlay = forSource(active);
    m_commands->action(CommandId::ToggleFootageCounter)->setChecked(overlay.visible);
    m_viewer->setFootageOverlay(overlay, m_timeline->frameRate());
    m_compareComposite->setFootageOverlay(overlay, m_timeline->frameRate());
    if (m_compareLane)
        m_viewerB->setFootageOverlay(forSource(m_project->indexForId(m_compare->sourceBId())),
                                      m_compareLane->metadata().frameRate);
    updateBoundaryActions();
}

void MainWindow::updateBoundaryActions()
{
    // Share the two configurable shortcuts. Sequence heads never become editable clip markers.
    const bool sequence = m_project->playingSequence();
    const bool hasTargets = sequence
        ? m_playback->metadata().isReviewSequence && !m_project->sequence()->visibleCuts.isEmpty()
        : !m_timeline->footageMarkers().isEmpty();
    const bool enabled = hasTargets && transportReady();
    for (auto id : {CommandId::PreviousPlaylistItem, CommandId::NextPlaylistItem,
                    CommandId::PreviousFootageMarker, CommandId::NextFootageMarker}) {
        auto* action = m_commands->action(id);
        const auto title = commands::find(id)->title(sequence);
        action->setText(title);
        action->setToolTip(title);
        const bool playlist = id == CommandId::PreviousPlaylistItem || id == CommandId::NextPlaylistItem;
        action->setEnabled(playlist && !sequence ? !m_project->entries().isEmpty() : enabled);
    }
}

void MainWindow::changeFootageMarker(const QUuid& sourceId, const std::optional<FootageMarker>& before,
                                     const std::optional<FootageMarker>& after)
{
    if (before == after || sourceId.isNull()) return;
    m_annotations->pushReviewCommand(std::make_unique<FootageMarkerCommand>(
        m_project.get(), sourceId, before, after));
}

void MainWindow::addFootageMarker()
{
    // F is a live, one-shot edit. Do not pause, seek, or replace a custom number.
    const bool fromB = activeViewer() == m_viewerB && m_viewerB->isVisible() && m_compareLane;
    const auto frame = (fromB ? m_viewerB : m_viewer)->displayedFrameIndex();
    const int index = fromB ? m_project->indexForId(m_compare->sourceBId()) : m_project->activeIndex();
    if (index < 0 || frame < 0) return;
    const auto& entry = m_project->entries().at(index);
    if (entry.footageMarkers.at(frame)) {
        statusBar()->showMessage(tr("There is already a footage marker here."), 1800);
        return;
    }
    const auto number = entry.leaderFrames || m_settings->footageOverlay().oneBased ? 1 : 0;
    changeFootageMarker(entry.id, std::nullopt, FootageMarker{frame, number, {}});
}

void MainWindow::openFootageMarker(bool usePaneB, qint64 frame)
{
    if (m_footageDialog) {
        m_footageDialog->raise();
        m_footageDialog->activateWindow();
        return;
    }
    const bool fromB = usePaneB && m_compareLane;
    const int index = fromB ? m_project->indexForId(m_compare->sourceBId()) : m_project->activeIndex();
    if (frame < 0) frame = (fromB ? m_viewerB : m_viewer)->displayedFrameIndex();
    const auto rate = fromB ? m_compareLane->metadata().frameRate : m_timeline->frameRate();
    if (index < 0 || frame < 0 || !rate.isValid()) return;
    const auto& entry = m_project->entries().at(index);
    const auto sourceId = entry.id;
    const auto options = footageFor(entry);
    const auto* old = options.markers.at(frame);
    const auto before = old ? std::optional(*old) : std::nullopt;
    if (m_playback->isPlaying()) m_playback->pause();
    QWidget* owner = isVideoFullScreen() ? static_cast<QWidget*>(m_videoFullscreenWindow) : this;
    auto* dialog = new FootageMarkerDialog(options, frame, rate, owner);
    m_footageDialog = dialog;
    m_footagePreviewSource = sourceId;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &FootageMarkerDialog::previewChanged, this, &MainWindow::refreshFootageCounter);
    connect(dialog, &QDialog::finished, this, [this, dialog, sourceId, before](int result) {
        m_footageDialog = nullptr;
        m_footagePreviewSource = {};
        if (result == QDialog::Accepted) changeFootageMarker(sourceId, before, dialog->marker());
        else if (result == FootageMarkerDialog::DeleteMarker) changeFootageMarker(sourceId, before, std::nullopt);
        refreshFootageCounter();
    });
    dialog->open();
}

void MainWindow::seekToBoundary(qint64 frame)
{
    if (frame < 0 || frame >= m_timeline->frameCount()) return;
    m_timelineWidget->followAuthoritativeFrame();
    m_timeline->ensureFrameVisible(frame);
    m_playback->seekFrame(frame);
}

void MainWindow::navigateBoundary(bool next)
{
    // Repeated keys can arrive while the last seek is still being decoded.
    const auto frame = m_playback->state() == playback::PlayerState::Seeking
        ? m_playback->navigationFrame() : m_timeline->currentFrame();
    if (m_project->playingSequence()) {
        // Playback can advance several frames between two presses of Up.
        // Walk back from the head we just chose instead of restarting it.
        const bool repeat = !next && m_playback->isPlaying() && m_lastCutBack.isValid()
            && m_lastCutBack.elapsed() <= QApplication::doubleClickInterval();
        const auto from = repeat ? std::min<qint64>(frame, m_lastCutBackFrame) : frame;
        const auto& edit = *m_project->sequence();
        const int cut = edit.adjacent(next ? 1 : -1, from, m_sequenceBar->latestOnly());
        if (cut < 0) return;
        const auto head = edit.cuts.at(cut).firstVisible;
        seekToBoundary(head);
        if (!next && m_playback->state() == playback::PlayerState::Seeking) {
            m_lastCutBackFrame = head;
            m_lastCutBack.start();
        }
        return;
    }
    // The timeline belongs to source A, including during A/B comparison.
    const auto& markers = m_timeline->footageMarkers();
    const auto* target = next ? markers.next(frame) : markers.previous(frame);
    while (target && target->silent)
        target = next ? markers.next(target->frame) : markers.previous(target->frame);
    if (target) seekToBoundary(target->frame);
}

} // namespace atk::ui
