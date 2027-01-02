#include "ui/MainWindow.h"

#include "project/ProjectSerializer.h"
#include "ui/ApplicationSettings.h"
#include "ui/EditReviewBar.h"

#include <QEventLoop>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPromise>
#include <QScopedValueRollback>
#include <QThreadPool>
#include <QTimer>

namespace atk::ui {
namespace {

struct OpenResult {
    project::ProjectDocument document;
    project::SerializerResult result;
    bool missingFile = false;
};

} // namespace

// Keep the synchronous success/failure contract of the menu, library and
// local API. Only value data crosses threads. A canceled read can outlive the
// window without ever touching a widget or installing its project.
std::optional<project::ProjectDocument> MainWindow::readProjectDocument(const QString& path, QString& error,
                                                                       bool* missingFile)
{
    media::ImageSourceOptions defaults;
    defaults.holdFrames = m_settings->stillImageHoldFrames();
    defaults.frameRate = m_settings->imageSequenceFrameRate();
    const auto promise = std::make_shared<QPromise<OpenResult>>();
    promise->start();
    auto future = promise->future();
    QFutureWatcher<OpenResult> watcher;
    QEventLoop quick;
    QPointer<QProgressDialog> pending;
    QObject::connect(&watcher, &QFutureWatcher<OpenResult>::finished, &quick, [&] {
        quick.quit();
        if (pending) pending->accept();
    });
    watcher.setFuture(future);
    QThreadPool::globalInstance()->start([promise, path, defaults, reportMissing = missingFile != nullptr] {
        OpenResult opened;
        opened.result = project::ProjectSerializer::read(opened.document, path, defaults,
            [&] { return promise->isCanceled(); });
        if (reportMissing && !opened.result.ok && !promise->isCanceled()) opened.missingFile = !QFileInfo::exists(path);
        promise->addResult(std::move(opened));
        promise->finish();
    });

    // Avoid flashing a dialog for local projects. Keep painting, timers and
    // network delivery alive while deferring input until Cancel is available.
    QTimer::singleShot(250, &quick, &QEventLoop::quit);
    if (!future.isFinished()) quick.exec(QEventLoop::ExcludeUserInputEvents);
    if (!future.isFinished()) {
        QProgressDialog progress(tr("Checking project media…"), tr("Cancel"), 0, 0, this);
        progress.setObjectName(QStringLiteral("ProjectOpenProgress"));
        progress.setWindowTitle(tr("Open Project"));
        pending = &progress;
        QObject::connect(&progress, &QProgressDialog::canceled, &progress, &QDialog::reject);
        if (progress.exec() != QDialog::Accepted || !future.isFinished()) {
            future.cancel();
            return std::nullopt;
        }
    }
    auto opened = future.takeResult();
    if (missingFile) *missingFile = opened.missingFile;
    if (!opened.result.ok) {
        error = opened.result.errorMessage;
        return std::nullopt;
    }
    return std::move(opened.document);
}

bool MainWindow::openProjectImpl(const QString& path, bool* missingProjectFile)
{
    if (m_openingProject || !cancelExportForProjectChange()) return false;
    const QScopedValueRollback opening(m_openingProject, true);
    cancelRelink();
    const auto generation = m_projectGeneration;
    QString error;
    auto document = readProjectDocument(path, error, missingProjectFile);
    if (generation != m_projectGeneration) return false;
    if (!document) {
        if (!m_suppressProjectOpenError && !error.isEmpty() && !(missingProjectFile && *missingProjectFile))
            QMessageBox::critical(this, tr("Open Project"), error);
        return false;
    }
    exitComparison();
    beginProjectChange();
    m_playback->closeMedia();
    std::move(*document).applyTo(*m_project);
    restoreDrafts();
    const auto& entries = m_project->entries();
    int current = m_project->activeIndex();
    if (current >= 0 && entries.at(current).isMissing()) {
        const int requested = current;
        current = -1;
        for (int i = requested + 1; i < entries.size(); ++i) {
            if (!entries.at(i).isMissing()) { current = i; break; }
        }
        if (current < 0) {
            for (int i = requested - 1; i >= 0; --i) {
                if (!entries.at(i).isMissing()) { current = i; break; }
            }
        }
    }
    m_project->setActiveIndex(-1);
    if (m_project->playingSequence()) openSequence();
    else {
        if (const auto* sequence = m_project->sequence()) m_editReview->setSequence(sequence);
        if (current >= 0) activatePlaylistIndex(current);
        refreshSequenceUi();
    }
    m_settings->addRecentProject(path);
    refreshRecentProjectsMenu();
    addOpenedProjectToReviewLibrary();
    startPlaylistProbes();
    showPlayer();
    updateWindowTitle();
    offerMissingMedia();
    return true;
}

} // namespace atk::ui
