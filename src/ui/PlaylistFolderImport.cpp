#include "ui/PlaylistFolderImport.h"

#include "project/Project.h"
#include "review/PlaylistImport.h"

#include <QElapsedTimer>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>

namespace atk::ui {
namespace {

QSet<QString> playlistKeys(const project::Project& project)
{
    QSet<QString> keys;
    for (const auto& entry : project.entries()) {
        if (entry.source) keys.insert(review::playlistPathKey(entry.source->filePath()));
    }
    return keys;
}

} // namespace

PlaylistFolderImport::PlaylistFolderImport(project::Project* project, QObject* worker, QWidget* window)
    : QObject(window), m_project(project), m_worker(worker), m_window(window)
{
    setObjectName(QStringLiteral("PlaylistFolderImport"));
}

void PlaylistFolderImport::enqueue(const QStringList& paths, bool recursive,
                                   const media::ImageSourceOptions& options)
{
    m_pending.enqueue({paths, recursive, options});
    if (!m_cancel) startNext();
}

void PlaylistFolderImport::clearActive()
{
    if (!m_cancel) return;
    m_cancel->store(true);
    m_cancel.reset();
    if (m_prompt) {
        m_prompt->disconnect(this);
        m_prompt->close();
        m_prompt = nullptr;
    }
    m_progress->disconnect(this);
    m_progress->hide();
    m_progress->deleteLater();
    m_progress = nullptr;
    m_pending.dequeue();
}

void PlaylistFolderImport::cancelAll()
{
    clearActive();
    m_pending.clear();
}

void PlaylistFolderImport::startNext()
{
    if (m_cancel || m_pending.isEmpty()) return;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    m_progress = new QProgressDialog(tr("Looking for media…"), tr("Cancel"), 0, 0, m_window);
    m_progress->setObjectName(QStringLiteral("PlaylistFolderProgress"));
    m_progress->setWindowTitle(tr("Add Folder to Playlist"));
    m_progress->setAutoClose(false);
    m_progress->setMinimumDuration(500);
    connect(m_progress, &QProgressDialog::canceled, this, [this] {
        clearActive();
        startNext();
    });
    m_progress->setValue(0);
    QMetaObject::invokeMethod(m_worker, [this, job = m_pending.head(), cancel = m_cancel] {
        auto clips = review::scanPlaylistPaths(job.paths, job.recursive, [cancel] { return cancel->load(); });
        if (cancel->load()) return;
        QMetaObject::invokeMethod(this, [this, cancel, clips = std::move(clips)] () mutable {
            if (!cancel->load()) scanned(std::move(clips));
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void PlaylistFolderImport::scanned(review::PlaylistScan scan)
{
    if (scan.sequenceCount == 0) {
        check(std::move(scan), false);
        return;
    }
    m_progress->reset();
    m_progress->hide();
    auto* box = new QMessageBox(m_window);
    m_prompt = box;
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setObjectName(QStringLiteral("FolderSequencePrompt"));
    box->setWindowTitle(tr("Numbered Images"));
    box->setTextFormat(Qt::PlainText);
    box->setText(tr("Found %1 numbered image groups, including %2.").arg(scan.sequenceCount).arg(scan.example));
    box->setInformativeText(tr("Use each group as one sequence at %1, or add each image separately?")
                                .arg(media::frameRateLabel(m_pending.head().options.frameRate)));
    auto* sequence = box->addButton(tr("Image Sequences"), QMessageBox::AcceptRole);
    auto* stills = box->addButton(tr("Individual Images"), QMessageBox::ActionRole);
    sequence->setObjectName(QStringLiteral("FolderAsSequences"));
    stills->setObjectName(QStringLiteral("FolderAsStills"));
    box->addButton(QMessageBox::Cancel);
    box->setDefaultButton(sequence);
    connect(box, &QMessageBox::finished, this,
            [this, box, sequence, stills, scan = std::move(scan)] (int) mutable {
        m_prompt = nullptr;
        if (box->clickedButton() != sequence && box->clickedButton() != stills) {
            clearActive();
            startNext();
            return;
        }
        check(std::move(scan), box->clickedButton() == stills);
    });
    box->open();
}

void PlaylistFolderImport::check(review::PlaylistScan scan, bool asStills)
{
    m_progress->setLabelText(tr("Checking media…"));
    m_progress->setRange(0, 0);
    m_progress->setValue(0);
    QMetaObject::invokeMethod(m_worker, [this, scan = std::move(scan), asStills, cancel = m_cancel,
                                         options = m_pending.head().options, known = playlistKeys(*m_project)] {
        QElapsedTimer clock;
        clock.start();
        auto progress = [this, cancel, &clock](int done, int total) {
            if (done && clock.elapsed() < 100) return;
            clock.restart();
            QMetaObject::invokeMethod(this, [this, cancel, done, total] {
                if (cancel->load()) return;
                m_progress->setRange(0, total);
                m_progress->setValue(done);
            }, Qt::QueuedConnection);
        };
        auto result = review::checkPlaylistClips(scan, asStills, options, known,
                                                [cancel] { return cancel->load(); }, progress);
        if (cancel->load()) return;
        QMetaObject::invokeMethod(this, [this, cancel, result = std::move(result)] () mutable {
            if (!cancel->load()) finish(std::move(result));
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void PlaylistFolderImport::finish(review::PlaylistImportResult result)
{
    // The user may have added single files while the folder was being read.
    const auto now = playlistKeys(*m_project);
    result.duplicates += int(result.sources.removeIf([&now](const auto& source) {
        return now.contains(review::playlistPathKey(source->filePath()));
    }));
    const bool wasEmpty = m_project->entries().isEmpty();
    clearActive();
    m_project->addSources(result.sources, result.folders);
    emit completed(int(result.sources.size()), result.duplicates, result.unreadable, wasEmpty);
    startNext();
}

} // namespace atk::ui
