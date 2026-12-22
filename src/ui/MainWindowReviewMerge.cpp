#include "ui/MainWindow.h"

#include "annotation/AnnotationStore.h"
#include "project/ReviewMerge.h"
#include "ui/ApplicationSettings.h"
#include "ui/NotesPanel.h"
#include "ui/ReviewMergeDialog.h"
#include "ui/ViewerWidget.h"

#include <QDockWidget>
#include <QEventLoop>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPromise>
#include <QScopedValueRollback>
#include <QStatusBar>
#include <QThreadPool>
#include <QTimer>

namespace atk::ui {
namespace {

struct Inputs {
    QVector<project::ReviewInput> files;
    project::SerializerResult result;
};

} // namespace

void MainWindow::mergeReviewDialog()
{
    const auto files = QFileDialog::getOpenFileNames(this, tr("Merge Reviews"), {},
                                                      project::ProjectSerializer::fileDialogFilter());
    if (!files.isEmpty()) mergeReviewFiles(files);
}

bool MainWindow::mergeReviewFiles(const QStringList& paths)
{
    if (paths.isEmpty() || m_openingProject || m_viewer->isDrawing()) return false;
    const QScopedValueRollback opening(m_openingProject, true);
    m_viewer->commitTextEdit();
    const auto generation = m_projectGeneration;
    media::ImageSourceOptions defaults;
    defaults.holdFrames = m_settings->stillImageHoldFrames();
    defaults.frameRate = m_settings->imageSequenceFrameRate();

    // The reader owns no GUI objects. Closing the progress window cancels
    // delivery even while an explicitly selected project is still being read.
    const auto promise = std::make_shared<QPromise<Inputs>>();
    promise->start();
    auto future = promise->future();
    QFutureWatcher<Inputs> watcher;
    QEventLoop wait;
    QProgressDialog progress(tr("Reading review projects…"), tr("Cancel"), 0, 0, this);
    progress.setObjectName(QStringLiteral("ReviewMergeProgress"));
    progress.setWindowTitle(tr("Merge Reviews"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(250);
    connect(&progress, &QProgressDialog::canceled, &wait, &QEventLoop::quit);
    connect(&watcher, &QFutureWatcher<Inputs>::finished, &wait, &QEventLoop::quit);
    watcher.setFuture(future);
    QThreadPool::globalInstance()->start([promise, paths, defaults] {
        Inputs inputs;
        const auto canceled = [&] { return promise->isCanceled(); };
        inputs.result = project::readReviewInputs(inputs.files, paths, defaults, canceled);
        if (inputs.result.ok) project::checkLocalReviewPaths(inputs.files, canceled);
        promise->addResult(std::move(inputs));
        promise->finish();
    });
    QTimer::singleShot(250, &wait, &QEventLoop::quit);
    if (!future.isFinished()) wait.exec(QEventLoop::ExcludeUserInputEvents);
    if (!future.isFinished()) {
        progress.show();
        if (!future.isFinished()) wait.exec();
        progress.hide();
    }
    if (progress.wasCanceled() || !future.isFinished() || generation != m_projectGeneration) {
        future.cancel();
        return false;
    }
    auto inputs = future.takeResult();
    if (!inputs.result.ok) {
        QMessageBox::warning(this, tr("Merge Reviews"), inputs.result.errorMessage);
        return false;
    }
    ReviewMergeDialog dialog(*m_project, std::move(inputs.files), m_notesPanel->reviewerName(), this);
    if (dialog.exec() != QDialog::Accepted || !dialog.plan().ready()) return false;
    if (generation != m_projectGeneration || !dialog.stillMatches(*m_project)) {
        QMessageBox::warning(this, tr("Merge Reviews"), tr("The project changed. Review the merge again."));
        return false;
    }

    const auto change = std::make_shared<const project::ReviewMergeChange>(dialog.plan().change);
    const auto applied = std::make_shared<bool>(false);
    m_annotations->pushProjectEdit(tr("Merge Reviews"), [this, change, generation, applied](bool forward) {
        if (generation != m_projectGeneration) return false;
        // Binding to a newly added or removed clip must not change the undo
        // stack from inside the command that is applying this project edit.
        const QScopedValueRollback applying(m_applyingReviewMerge, true);
        const auto previous = m_project->currentSourceId();
        m_authorCounts.clear();
        if (!m_project->applyReviewMerge(*change, forward)) {
            statusBar()->showMessage(tr("A merged clip has changed. Its current reviews were kept."), 6000);
            return false;
        }
        *applied = forward;
        if (!previous.isNull() && m_project->indexForId(previous) < 0) {
            if (isComparisonActive()) exitComparison();
            m_playAfterSourceOpen = false;
            m_restoringSourceState = false;
            m_playback->closeMedia();
            m_displayedFrameIndex = -1;
        }
        if (forward) {
            showPlayer();
            // Only after confirmation may the usual player and probe workers
            // open new, verified local clips. Never probe a collected NAS path.
            for (const auto& addition : change->additions) {
                if (!addition.canOpen()) continue;
                const int index = m_project->indexForId(addition.id);
                if (m_project->activeIndex() < 0) activatePlaylistIndex(index);
                startProbe(addition.id, addition.source->filePath());
            }
        }
        bindAnnotationsToActiveSource();
        refreshReviewSources();
        refreshAnnotationView();
        updateWindowTitle();
        return true;
    });
    if (!*applied) return false;
    m_notesDock->show();
    m_notesDock->raise();
    m_notesPanel->focusList();
    statusBar()->showMessage(tr("Merged %1 clips. Added %2. Offline %3. Duplicates skipped %4.")
        .arg(dialog.plan().merged).arg(change->additions.size()).arg(dialog.plan().offline)
        .arg(dialog.plan().duplicates), 7000);
    return true;
}

} // namespace atk::ui
