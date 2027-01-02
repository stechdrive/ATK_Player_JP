#include "ui/MainWindow.h"

#include "platform/MediaFile.h"
#include "playback/CompareSession.h"
#include "playback/CompareVideoLane.h"
#include "project/Project.h"
#include "review/SequenceImport.h"
#include "ui/StatusInfoBar.h"
#include "ui/ViewerWidget.h"

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QThreadPool>
#include <QTimer>

namespace atk::ui {
namespace {

struct MovieCheck {
    QUuid id;
    QString path;
    QByteArray identity;
    std::weak_ptr<const platform::MediaFile> handle;
    QString destination;
    bool replaced = false;

    // Only inspect the file already open in the viewer. Do not search nearby
    // folders or infer a match from a similar name, duration or file size.
    bool changed()
    {
        auto file = handle.lock();
        if (!file) return false;
        const QString current = file->currentPath();
        file.reset();
        const auto original = platform::mediaFileIdentity(path);
        // Preserve drive aliases and the spelling of parent directories.
        // A case-only rename of the file itself still changes the label.
        if (original == identity) {
            if (current == path || current.compare(path, Qt::CaseInsensitive) != 0
                || QFileInfo(current).fileName() == QFileInfo(path).fileName()) return false;
        }
        replaced = !original.isEmpty() && original != identity;
        if (!current.isEmpty() && current != path && platform::mediaFileIdentity(current) == identity)
            destination = current;
        // A rename may have happened between the two queries above. Wait
        // for the next check instead of reporting a transient missing file.
        if (destination.isEmpty()) {
            file = handle.lock();
            if (!file || file->currentPath() != current) return false;
        }
        return true;
    }
};

} // namespace

void MainWindow::closeCurrentMedia()
{
    clearFolderPlayback();
    m_viewer->commitTextEdit();
    saveActiveReviewState();
    exitComparison();
    // The timeline reset must not write empty bookmarks and marks back to
    // the card the user just closed.
    m_restoringSourceState = true;
    if (m_project->playingSequence()) {
        m_project->sequence()->active = false;
        refreshSequenceUi();
    }
    m_shotPreview = {};
    m_project->setActiveIndex(-1);
    m_playback->closeMedia();
    m_restoringSourceState = false;
}

bool MainWindow::acceptOpenedMovie(const QUuid& id, const media::MediaMetadata& metadata)
{
    const int index = m_project->indexForId(id);
    if (index < 0) return true;
    auto& entry = m_project->mutableEntries()[index];
    const auto& expected = entry.source->metadata().fileIdentity;
    const auto* edit = m_project->sequence();
    const bool changedTake = edit && edit->takes.contains(id)
        && !edit->takes.value(id).stamp.matches(metadata.movieStamp);
    if (changedTake || (!expected.isEmpty() && metadata.fileIdentity != expected)) {
        // A card may have been closed for a while. Never attach its review
        // to a new file that appeared under the old name.
        if (id == m_project->currentSourceId()) {
            disconnectMovie(id, true);
        } else if (m_compareLane) {
            // Don't destroy the B lane from its own readyChanged handler.
            m_compareLane->close();
            QTimer::singleShot(0, this, [this, id, source = entry.source] {
                const int row = m_project->indexForId(id);
                if (row >= 0 && m_project->entries().at(row).source == source)
                    disconnectMovie(id, true);
            });
        }
        return false;
    }
    if (!metadata.fileIdentity.isEmpty()) {
        // A slower playlist probe must not overwrite the viewer's identity.
        entry.probeToken = 0;
        entry.source->setMetadata(metadata);
        if (entry.availability != project::SourceAvailability::Ready)
            m_project->applyProbeResult(id, metadata.filePath, 0, metadata, {}, false);
        if (!m_mediaCheckTimer->isActive()) m_mediaCheckTimer->start();
    }
    return true;
}

void MainWindow::checkOpenMovies()
{
    if (m_checkingMedia) return;
    QVector<MovieCheck> checks;
    const auto add = [&checks](const QUuid& id, const media::MediaMetadata& movie) {
        if (!id.isNull() && !movie.fileIdentity.isEmpty() && !movie.fileHandle.expired())
            checks.append(MovieCheck{id, movie.filePath, movie.fileIdentity, movie.fileHandle, {}, false});
    };
    if (m_playback->hasMedia()) add(m_project->currentSourceId(), m_playback->metadata());
    if (m_compareLane && m_compareLane->isReady()) add(m_compareLane->sourceId(), m_compareLane->metadata());
    if (checks.isEmpty()) {
        m_mediaCheckTimer->stop();
        return;
    }
    m_checkingMedia = true;
    // Network-backed paths can be slow. The window joins this pool before
    // destruction. Neither the job nor the project keeps a decoder alive.
    m_imagePool->start([this, checks = std::move(checks)]() mutable {
        QVector<MovieCheck> changed;
        for (auto& check : checks) {
            if (!check.changed()) continue;
            // Apply verified moves before closing either lane.
            if (check.destination.isEmpty()) changed.append(std::move(check));
            else changed.prepend(std::move(check));
        }
        QMetaObject::invokeMethod(this, [this, checks = std::move(changed)] {
            m_checkingMedia = false;
            for (const auto& check : checks) {
                const int row = m_project->indexForId(check.id);
                if (row < 0 || check.handle.expired()) continue;
                const auto& entry = m_project->entries().at(row);
                if (!entry.source || entry.source->filePath() != check.path || entry.isMissing()
                    || entry.source->metadata().fileIdentity != check.identity) continue;
                const auto& handle = entry.source->metadata().fileHandle;
                if (handle.owner_before(check.handle) || check.handle.owner_before(handle)) continue;
                if (check.destination.isEmpty()) {
                    disconnectMovie(check.id, check.replaced);
                    continue;
                }
                if (m_playback->metadata().fileIdentity == check.identity)
                    m_playback->updateMediaPath(check.path, check.destination);
                if (m_compareLane && m_compareLane->metadata().fileIdentity == check.identity)
                    m_compareLane->updateMediaPath(check.path, check.destination);
                m_project->updateMediaLocation(check.path, check.identity, check.destination);
                if (m_playback->hasMedia()) {
                    const auto& metadata = m_playback->metadata();
                    m_statusInfo->setMediaInfo(metadata.fileName, metadata.hasExactFrameCount());
                    refreshMediaInformation();
                }
                if (m_compareLane && m_compareLane->sourceId() == check.id)
                    m_viewerB->setCornerLabel(tr("B\n%1").arg(m_project->entries().at(row).displayName));
                statusBar()->showMessage(tr("Following the original file at %1")
                    .arg(QDir::toNativeSeparators(check.destination)), 6000);
            }
        }, Qt::QueuedConnection);
    });
}

void MainWindow::disconnectMovie(const QUuid& id, bool replaced)
{
    const int row = m_project->indexForId(id);
    if (row < 0) return;
    const auto source = m_project->entries().at(row).source;
    const bool take = m_project->sequence() && m_project->sequence()->takes.contains(id);
    if (!source || (source->metadata().fileIdentity.isEmpty() && !take)) return;
    if (m_project->currentSourceId() == id) closeCurrentMedia();
    else if (isComparisonActive() && m_compare->sourceBId() == id) exitComparison();
    const QString path = source->filePath();
    if (take) {
        review::SequenceImport change;
        change.overwritten.insert(id);
        m_project->applySequenceRoll(change);
        refreshSequenceUi();
        statusBar()->showMessage(tr("This take is offline. Drop the roll again to check the new file."), 8000);
        return;
    }
    m_project->updateMediaLocation(path, source->metadata().fileIdentity, {});
    if (m_relinkPrompt || m_relink) return;
    auto* prompt = new QMessageBox(QMessageBox::Warning, tr("Relink Media"),
        replaced ? tr("The file at this location has changed. Load the replacement with the existing review?")
                 : tr("The original file is no longer available. Your notes and drawings are preserved."),
        QMessageBox::Cancel, this);
    m_relinkPrompt = prompt;
    prompt->setTextFormat(Qt::PlainText);
    prompt->setInformativeText(QDir::toNativeSeparators(path));
    prompt->setAttribute(Qt::WA_DeleteOnClose);
    prompt->setObjectName(QStringLiteral("MediaChangedDialog"));
    auto* reload = replaced ? prompt->addButton(tr("Load Replacement"), QMessageBox::AcceptRole) : nullptr;
    if (reload) reload->setObjectName(QStringLiteral("LoadReplacement"));
    auto* relink = prompt->addButton(tr("Relink Media"), QMessageBox::ActionRole);
    prompt->setDefaultButton(QMessageBox::Cancel);
    connect(prompt, &QDialog::finished, this, [this, id, source, prompt, reload, relink] {
        if (m_relinkPrompt != prompt) return;
        m_relinkPrompt = nullptr;
        const int index = m_project->indexForId(id);
        if (index < 0 || m_project->entries().at(index).source != source
            || !m_project->entries().at(index).isMissing()) return;
        if (reload && prompt->clickedButton() == reload) beginRelink(index, source->filePath());
        else if (prompt->clickedButton() == relink) chooseRelinkFile(id);
    });
    prompt->open();
}

} // namespace atk::ui
