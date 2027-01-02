#include "ui/MainWindow.h"

#include "annotation/AnnotationStore.h"
#include "media/SequenceDecoder.h"
#include "playback/CompareSession.h"
#include "project/Project.h"
#include "review/SequenceImport.h"
#include "timeline/Timecode.h"
#include "timeline/TimelineModel.h"
#include "ui/EditReviewBar.h"
#include "ui/SequenceBar.h"
#include "ui/SequenceTakeDialog.h"
#include "ui/SourcesPanel.h"
#include "ui/TimelineWidget.h"
#include "ui/ViewerWidget.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPromise>
#include <QStatusBar>
#include <QThreadPool>

#include <algorithm>
#include <utility>

namespace atk::ui {
namespace {

bool available(const project::Project& project, const QUuid& id)
{
    if (id.isNull()) return false;
    const int row = project.indexForId(id);
    return row >= 0 && project.entries().at(row).canOpen() && !project.entries().at(row).reviewOffline;
}

} // namespace

void MainWindow::connectSequenceControls()
{
    m_sequencePool = new QThreadPool(this);
    m_sequencePool->setMaxThreadCount(1);
    connect(m_editReview, &EditReviewBar::sequenceRequested, this,
        [this](const EditReviewProfile& profile) { configureSequence(profile); });
    connect(m_sources, &SourcesPanel::sequenceRequested, this, [this](bool play) {
        if (!m_project->playingSequence() || !m_playback->hasMedia()) {
            openSequence(play);
        } else if (play) {
            if (m_playback->state() == playback::PlayerState::Loading) m_playAfterSourceOpen = true;
            else m_playback->play();
        }
    });
    connect(m_sequenceBar, &SequenceBar::returnToSequence, this, [this] { openSequence(); });
    connect(m_sequenceBar, &SequenceBar::pictureChanged, this, &MainWindow::refreshReviewHeader);
    connect(m_sequenceBar, &SequenceBar::filterChanged, this, &MainWindow::refreshSequenceUi);
    connect(m_sequenceBar, &SequenceBar::navigate, this, &MainWindow::jumpToCut);
    connect(m_sequenceBar, &SequenceBar::openShot, this, &MainWindow::reviewSequenceShot);
    connect(m_sequenceBar, &SequenceBar::chooseTake, this, &MainWindow::selectSequenceTake);
    connect(m_sequenceBar, &SequenceBar::importRoll, this, [this] {
        const auto dir = QFileDialog::getExistingDirectory(this, tr("Import a roll folder"), m_lastMediaDirectory);
        if (!dir.isEmpty()) importSequenceRoll({dir}, false);
    });
    connect(m_sequenceBar, &SequenceBar::switchAudio, this, [this](const QString& path) {
        auto* edit = m_project->sequence();
        if (!edit || m_sequenceDialog || m_viewer->isDrawing() || m_restoringSourceState) return;
        auto next = EditReviewProfile::fromSequence(*edit);
        if (!next.switchAudio(path)) return;
        if (edit->active) saveActiveReviewState();
        edit->mix = next.guide;
        edit->mixStart = timeline::timecode::toFrame(next.startTC, next.rate);
        edit->offset48k = next.offset48k;
        edit->otherAudio = next.otherAudio;
        m_project->markSequenceModified();
        if (edit->active) openSequence(m_playback->isPlaying());
        else {
            m_editReview->updateSequenceAudio(*edit);
            refreshSequenceUi();
        }
    });
    connect(m_sequenceBar, &SequenceBar::configure, this, [this] {
        if (const auto* s = m_project->sequence()) configureSequence(EditReviewProfile::fromSequence(*s));
    });
}

void MainWindow::configureSequence(const EditReviewProfile& profile, const QStringList& supplied)
{
    if (m_viewer->isDrawing()) return;
    if (m_sequenceDialog) { m_sequenceDialog->raise(); return; }
    m_playback->pause();
    auto* dialog = new EditReviewDialog(profile, this, true, m_project->sequence());
    dialog->setObjectName(QStringLiteral("SequenceSetup"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_sequenceDialog = dialog;
    if (!supplied.isEmpty()) dialog->selectEdit(profile.edls, supplied);
    connect(dialog, &QDialog::accepted, this, [this, dialog, generation = m_projectGeneration] {
        if (generation != m_projectGeneration) return;
        const auto p = dialog->profile();
        const auto& index = dialog->index();
        const auto* previous = m_project->sequence();
        const bool keep = previous && previous->canKeepAssignments(index, p.board, p.tail);
        if (previous && !keep) {
            if (QMessageBox::question(this, tr("Replace the edit?"),
                tr("Changing the edit, frame rate or handles will rebuild shot assignments. The playlist and notes are retained."),
                QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Ok
                || generation != m_projectGeneration) return;
        }
        saveActiveReviewState();
        timeline::ReviewSequence next;
        if (keep) {
            next = *m_project->sequence();
            next.index = index; // Identical picture may have a new audio row.
        } else if (!next.build(index)) return;
        if (!keep) next.name = QFileInfo(p.edls.first()).completeBaseName().left(256);
        next.edls = p.edls;
        next.mix = dialog->silent() ? QString() : p.guide;
        next.mixStart = dialog->silent() ? next.first : timeline::timecode::toFrame(p.startTC, p.rate);
        next.reference = dialog->referencePath();
        next.referenceStart = next.reference.isEmpty() ? next.first : dialog->referenceStart();
        next.offset48k = dialog->silent() ? 0 : p.offset48k;
        next.otherAudio = p.otherAudio;
        if (dialog->silent() && !p.guide.isEmpty() && next.otherAudio.size() < 64) {
            const auto start = timeline::timecode::toFrame(p.startTC, p.rate);
            if (start >= 0) next.otherAudio.insert(p.guide, {start, p.offset48k});
        }
        next.board = p.board;
        next.tail = p.tail;
        next.active = true;

        cancelSequenceImport();
        exitComparison();
        m_project->setSequence(std::move(next));
        openSequence();
        if (!keep) {
            m_sequenceBar->setRollReport({}, {});
            QStringList paths;
            for (const auto& entry : m_project->entries()) {
                if (entry.canOpen() && !entry.reviewOffline && !entry.source->isStillImage()
                    && !entry.source->isImageSequence()) paths.append(entry.source->filePath());
            }
            if (!paths.isEmpty()) importSequenceRoll(paths, false);
        }
    });
    dialog->open();
}

void MainWindow::cancelSequenceImport()
{
    m_queuedRolls.clear();
    m_rollNotice.clear();
    if (m_sequenceImport) {
        m_sequenceImport->cancel();
        m_sequenceImport = nullptr;
    }
    if (m_sequenceProgress) {
        m_sequenceProgress->hide();
        m_sequenceProgress->deleteLater();
        m_sequenceProgress = nullptr;
    }
}

void MainWindow::importSequenceRoll(const QStringList& paths, bool recursive)
{
    const auto* edit = m_project->sequence();
    if (!edit || paths.isEmpty()) return;
    const QFileInfo first(paths.first());
    m_lastMediaDirectory = first.isDir() ? first.absoluteFilePath() : first.absolutePath();
    if (m_sequenceImport) {
        m_queuedRolls.append({paths, recursive});
        return;
    }
    QVector<review::SequenceFile> playlist;
    for (const auto& entry : m_project->entries()) {
        if (!entry.source || entry.reviewOffline) continue;
        playlist.append({entry.id, entry.source->filePath(), entry.source->metadata().fileIdentity});
    }
    auto* progress = new QProgressDialog(tr("Checking movies against the edit…"), tr("Cancel"), 0, 0, this);
    progress->setObjectName(QStringLiteral("SequenceImport"));
    progress->setWindowTitle(tr("Sequence Review"));
    progress->setMinimumDuration(500);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    progress->setValue(0);
    m_sequenceProgress = progress;
    using Watcher = QFutureWatcher<review::SequenceImport>;
    auto* watcher = new Watcher(this);
    m_sequenceImport = watcher;
    connect(progress, &QProgressDialog::canceled, watcher, &Watcher::cancel);
    connect(watcher, &Watcher::progressRangeChanged, progress, &QProgressDialog::setRange);
    connect(watcher, &Watcher::progressValueChanged, progress, &QProgressDialog::setValue);
    connect(watcher, &Watcher::finished, this, [this, watcher, generation = m_projectGeneration] {
        watcher->deleteLater();
        if (watcher != m_sequenceImport || generation != m_projectGeneration) return;
        m_sequenceImport = nullptr;
        if (m_sequenceProgress) {
            m_sequenceProgress->hide();
            m_sequenceProgress->deleteLater();
            m_sequenceProgress = nullptr;
        }
        if (m_project->sequence() && !watcher->isCanceled() && watcher->future().resultCount()) {
            const auto roll = watcher->result();
            const bool through = m_project->playingSequence();
            const bool resume = m_playback->isPlaying();
            const bool replacedCurrent = roll.overwritten.contains(m_project->currentSourceId());
            if (isComparisonActive() && roll.overwritten.contains(m_compare->sourceBId())) exitComparison();
            if (through || replacedCurrent) saveActiveReviewState();
            const auto before = m_project->sequence()->cuts;
            const auto result = m_project->applySequenceRoll(roll);
            const auto changes = m_project->sequence()->takeChanges(before);
            if (!changes.isEmpty()) {
                // Keep the new candidates in the playlist. Undo touches only
                // assignments that still match the result of this import.
                const auto id = m_project->sequence()->editId;
                m_annotations->pushProjectEdit(tr("Roll assignments"),
                    [this, generation, id, changes, initial = true](bool forward) mutable {
                        if (std::exchange(initial, false)) return true;
                        auto* edit = m_project->sequence();
                        if (generation != m_projectGeneration || !edit || edit->editId != id) return false;
                        const bool active = edit->active;
                        const bool play = m_playback->isPlaying();
                        if (active) saveActiveReviewState();
                        const int applied = edit->replayTakes(changes, forward);
                        const auto notice = (forward ? tr("Reapplied %1 of %2 take assignments.")
                                                      : tr("Restored %1 of %2 take assignments."))
                            .arg(applied).arg(changes.size());
                        if (applied) {
                            m_project->markSequenceModified();
                            m_sequenceBar->setRollReport({}, {});
                            if (active) {
                                m_rollNotice = notice;
                                openSequence(play);
                            } else refreshSequenceUi();
                            updateWindowTitle();
                        }
                        statusBar()->showMessage(notice, 6000);
                        return applied > 0;
                    });
            }
            const bool reload = replacedCurrent || (through && (result.changed || result.added || !roll.overwritten.isEmpty()));
            const auto& s = *m_project->sequence();
            QVector<int> pending, covered;
            for (int i : result.check)
                (s.cuts.at(i).firstVisible < 0 ? covered : pending).append(i);
            const auto unresolved = std::count_if(s.visibleCuts.cbegin(), s.visibleCuts.cend(),
                                                   [&s](int i) { return s.cuts.at(i).check; });
            QString message = tr("Roll  ·  %1 added  ·  %2 replaced  ·  %3 retained  ·  %4 to check this time  ·  %5 pending in total")
                .arg(result.added).arg(result.changed).arg(result.kept).arg(pending.size()).arg(unresolved);
            if (!roll.duplicates.isEmpty() || !roll.unreadable.isEmpty() || !roll.unmatched.isEmpty())
                message += tr("  ·  %1 duplicates, %2 unreadable, %3 unmatched")
                    .arg(roll.duplicates.size()).arg(roll.unreadable.size()).arg(roll.unmatched.size());
            if (!roll.overwritten.isEmpty()) message += tr("  ·  Previous files overwritten on disk are offline.");
            QStringList details;
            const auto section = [&](const QString& title, const QStringList& rows) {
                if (rows.isEmpty()) return;
                if (!details.isEmpty()) details.append(QString());
                details.append(title);
                for (const auto& row : rows) details.append(QDir::toNativeSeparators(row));
            };
            const auto describe = [&](const QVector<int>& cuts, bool before) {
                QStringList rows;
                for (int i : cuts) {
                    const auto& cut = s.cuts.at(i);
                    auto text = timeline::timecode::fromFrame(cut.in, s.rate()) + QStringLiteral("  ")
                        + cut.label() + QStringLiteral("   ");
                    if (before && !cut.previous.isNull())
                        text += s.takes.value(cut.previous).name + QStringLiteral("  →  ");
                    const auto take = s.takes.value(cut.source);
                    text += cut.source.isNull() ? tr("No adopted take") : take.name;
                    if (!take.roll.isEmpty()) text += QStringLiteral("  (") + take.roll + QLatin1Char(')');
                    if (const auto reason = result.reasons.value(i); !reason.isEmpty())
                        text += QStringLiteral("  ·  ") + reason;
                    rows.append(text);
                }
                return rows;
            };
            section(tr("Check this import in Choose take"), describe(pending, false));
            section(tr("Covered by other shots (not in Choose take)"), describe(covered, false));
            section(tr("New and replaced shots"), describe(result.applied, true));
            section(tr("Retained shots"), describe(result.retained, false));
            section(tr("Could not read"), roll.unreadable);
            section(tr("No match in this edit"), roll.unmatched);
            section(tr("Already imported (skipped)"), roll.duplicates);
            m_sequenceBar->setRollReport(message, details);
            if (reload) {
                m_rollNotice = message;
                openSequence(resume && !replacedCurrent);
            } else {
                refreshSequenceUi();
                statusBar()->showMessage(message, 12000);
            }
            updateWindowTitle();
        }
        if (!m_queuedRolls.isEmpty()) {
            const auto next = m_queuedRolls.takeFirst();
            importSequenceRoll(next.first, next.second);
        }
    });
    QPromise<review::SequenceImport> promise;
    watcher->setFuture(promise.future());
    m_sequencePool->start([edit = *edit, paths, recursive, playlist = std::move(playlist),
                           promise = std::move(promise)]() mutable {
        promise.start();
        auto result = review::scanSequenceRoll(edit, playlist, paths, recursive,
            [&] { return promise.isCanceled(); }, [&](int done, int count) {
                if (done == 0) promise.setProgressRange(0, count);
                promise.setProgressValue(done + 1);
            });
        if (!promise.isCanceled()) promise.addResult(std::move(result));
        promise.finish();
    });
}

void MainWindow::openSequence(bool play)
{
    auto* edit = m_project->sequence();
    if (!edit || m_viewer->isDrawing()) return;
    clearFolderPlayback();
    m_viewer->commitTextEdit();
    if (!edit->active) saveActiveReviewState();
    exitComparison();
    if (!m_reviewOfflineId.isNull()) inspectOfflineClip({});
    m_editReview->setSequence(edit);
    m_shotPreview = {};
    m_shownTake = {};
    m_restoringSourceState = true;
    m_playAfterSourceOpen = play;
    edit->active = true;
    m_project->setActiveIndex(-1);
    bindAnnotationsToActiveSource();
    auto source = std::make_shared<media::SequenceSource>();
    source->edit = *edit;
    for (const auto& entry : m_project->entries()) {
        if (!entry.canOpen() || entry.reviewOffline || !edit->takes.contains(entry.id)) continue;
        source->clips.insert(entry.id, {entry.source->filePath(), entry.source->metadata().fileIdentity,
                                       entry.source->videoColorMode()});
    }
    m_playback->openSequence(std::move(source));
    showPlayer();
    refreshSequenceUi();
}

void MainWindow::restoreSequence()
{
    const auto* edit = m_project->sequence();
    if (!edit || !edit->active) return;
    m_timeline->clearBookmarks();
    for (const auto& b : edit->bookmarks) m_timeline->addBookmark(b);
    refreshFootageCounter();
    m_timeline->fitViewport();
    m_timeline->setPlaybackRange(edit->range);
    m_restoringSourceState = false;
    m_playback->seekFrame(edit->position);
}

void MainWindow::refreshSequenceUi()
{
    m_lastCutBack.invalidate();
    const auto* edit = m_project->sequence();
    m_sources->refreshSequence();
    m_sequenceBar->setSequence(edit);
    refreshReviewHeader();
    updateBoundaryActions();
    refreshSequenceAudio();
    m_sequenceBar->setVisible(edit && !m_cinemaMode);
    QVector<qint64> heads, changed;
    if (edit && edit->active) {
        for (const int i : std::as_const(edit->visibleCuts)) {
            const auto& cut = edit->cuts.at(i);
            heads.append(cut.firstVisible);
            if (edit->batch > 0 && cut.lastChange == edit->batch) changed.append(cut.firstVisible);
        }
        showSequenceFrame();
    }
    m_timelineWidget->setSequenceCuts(std::move(heads), std::move(changed));
}

void MainWindow::refreshSequenceAudio()
{
    const auto* s = m_project->sequence();
    if (!s) return;
    const auto& meta = m_playback->metadata();
    const bool loading = m_playback->state() == playback::PlayerState::Loading;
    if (s->active) {
        m_sequenceBar->setAudioState(loading, meta.isReviewSequence && meta.hasAudio && meta.sequenceMix == s->mix);
    } else if (isComparisonActive() && m_compare->audioMode() != playback::CompareAudioMode::EditMix) {
        m_sequenceBar->setAudioState(false, false, tr("Comparison audio"));
    } else if (m_playback->hasEditReview()) {
        m_sequenceBar->setAudioState(loading || m_playback->editAudioPending(), m_playback->editAudio().error.isEmpty());
    } else {
        m_sequenceBar->setAudioState(loading, false, !loading && meta.hasAudio ? tr("Clip audio") : QString());
    }
}

void MainWindow::showSequenceFrame()
{
    if (!m_project->playingSequence() || !m_playback->metadata().isReviewSequence) return;
    auto& s = *m_project->sequence();
    const auto& frame = m_playback->currentVideoFrame();
    if (!frame.isValid()) return;
    const int i = s.cutAt(frame.frameIndex);
    const auto* shot = i >= 0 ? &s.cuts.at(i) : nullptr;
    const bool canOpen = shot && available(*m_project, shot->source);
    const bool canCompare = canOpen && available(*m_project, shot->previous);
    m_sequenceBar->showFrame(s, frame, canOpen, canCompare, m_playback->metadata().hasAudio);
}

void MainWindow::jumpToCut(int cut)
{
    auto* s = m_project->sequence();
    if (!s || cut < 0 || cut >= s->cuts.size()) return;
    const auto frame = s->cuts.at(cut).firstVisible;
    if (frame < 0) return;
    if (!s->active) {
        s->position = frame;
        openSequence();
        return;
    }
    seekToBoundary(frame);
}

void MainWindow::reviewSequenceShot(bool compare)
{
    const auto* s = m_project->sequence();
    if (!s || !s->active) return;
    const int i = s->cutAt(m_playback->currentFrame());
    if (i < 0) return;
    const auto& shot = s->cuts.at(i);
    if (compare && !available(*m_project, shot.previous)) return;
    previewSequenceShot(i, shot.source, compare ? shot.previous : QUuid{}, shot.path);
}

void MainWindow::previewSequenceShot(int cut, const QUuid& a, const QUuid& b, const timeline::EditPath& path)
{
    const auto* s = m_project->sequence();
    if (!s || cut < 0 || cut >= s->cuts.size() || !available(*m_project, a)
        || (!b.isNull() && !available(*m_project, b)) || !path.length()) return;
    m_playback->pause();
    saveActiveReviewState();
    const auto offset = s->position + s->first - s->cuts.at(cut).in;
    m_shotPreview = {cut, a, b, path, offset >= 0 && offset < path.length() ? offset : 0};
    openPlaylistSelection(m_project->indexForId(a), false);
}

void MainWindow::restoreSequenceShot()
{
    const auto preview = std::exchange(m_shotPreview, {});
    const auto* s = m_project->sequence();
    if (!s || preview.a != m_project->currentSourceId() || preview.cut < 0 || preview.cut >= s->cuts.size()) return;
    m_editReview->openSequenceShot(*s, preview.cut, preview.path, preview.offset);
    if (!preview.b.isNull() && available(*m_project, preview.b)) enterComparison(preview.b);
}

void MainWindow::selectSequenceTake()
{
    auto* s = m_project->sequence();
    if (!s || !s->active || m_sequenceDialog || m_viewer->isDrawing()) return;
    m_playback->pause();
    saveActiveReviewState();
    QHash<QUuid, QString> paths;
    for (const auto& entry : m_project->entries())
        if (entry.canOpen() && !entry.reviewOffline) paths.insert(entry.id, entry.source->filePath());
    auto* dialog = new SequenceTakeDialog(*s, paths, s->cutAt(s->position), this);
    m_sequenceDialog = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::finished, this, [this, dialog, generation = m_projectGeneration, batch = s->batch](int result) {
        auto* edit = m_project->sequence();
        if (!edit || !result || generation != m_projectGeneration) return;
        if (batch != edit->batch) {
            statusBar()->showMessage(tr("The roll changed. Open the take list again."), 6000);
            return;
        }
        const auto i = dialog->cutIndex();
        if (i < 0 || i >= edit->cuts.size()) return;
        if (result == SequenceTakeDialog::Locate) {
            jumpToCut(i);
        } else if (result == SequenceTakeDialog::Preview || result == SequenceTakeDialog::Compare) {
            const auto b = result == SequenceTakeDialog::Compare ? dialog->companion() : QUuid{};
            previewSequenceShot(i, dialog->source(), b, dialog->path());
        } else if (result == QDialog::Accepted && available(*m_project, dialog->source())) {
            const bool here = edit->cutAt(edit->position) == i;
            if (edit->assign(i, dialog->source(), dialog->path(), dialog->locked())) {
                if (!here) edit->position = std::max<qint64>(0, edit->cuts.at(i).firstVisible);
                m_project->markSequenceModified();
                openSequence();
            }
        }
    });
    dialog->open();
}

bool MainWindow::sequenceContextMenu(const QPoint& globalPos)
{
    auto* edit = m_project->sequence();
    if (!edit || m_viewer->annotateMode()) return false;
    QMenu menu(this);
    if (edit->active) {
        const int i = edit->cutAt(m_playback->currentFrame());
        const bool canOpen = i >= 0 && available(*m_project, edit->cuts.at(i).source);
        menu.addAction(tr("Review this shot"), this, [this] { reviewSequenceShot(false); })->setEnabled(canOpen);
        menu.addAction(tr("Compare with previous take"), this, [this] { reviewSequenceShot(true); })
            ->setEnabled(canOpen && available(*m_project, edit->cuts.at(i).previous));
        menu.addAction(tr("Choose a take and trim…"), this, &MainWindow::selectSequenceTake);
    } else {
        menu.addAction(tr("Back to sequence"), this, [this] { openSequence(); });
    }
    menu.exec(globalPos);
    return true;
}

} // namespace atk::ui
