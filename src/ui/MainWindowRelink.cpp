#include "ui/MainWindow.h"

#include "media/PlaylistProbeWorker.h"
#include "playback/CompareSession.h"
#include "project/MediaRelink.h"
#include "project/Project.h"
#include "ui/ApplicationSettings.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QStatusBar>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>

namespace atk::ui {

struct MainWindow::RelinkJob {
    std::atomic_bool canceled{false};
    QVector<project::RelinkTarget> targets;
    qsizetype next = 0;
    quint64 token = 0;
    QProgressDialog* progress = nullptr;
    QHash<QUuid, int> rows;

    bool current(const project::Project& project, const project::RelinkTarget& target) const
    {
        const auto& entries = project.entries();
        int row = rows.value(target.id, -1);
        if (row < 0 || row >= entries.size() || entries.at(row).id != target.id)
            row = project.indexForId(target.id); // reordered while the worker was running
        return row >= 0 && target.stillAppliesTo(entries.at(row));
    }
};

void MainWindow::offerMissingMedia()
{
    const auto& entries = m_project->entries();
    const auto count = std::count_if(entries.cbegin(), entries.cend(),
        [](const project::SourceEntry& entry) { return entry.source && entry.isMissing(); });
    if (!count) return;

    auto* dialog = new QDialog(this);
    m_relinkPrompt = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(QStringLiteral("MissingMediaDialog"));
    dialog->setWindowTitle(tr("Missing Media"));
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(12);
    auto* heading = new QLabel(tr("Missing media in this project: %1").arg(count), dialog);
    heading->setObjectName(QStringLiteral("MissingMediaCount"));
    QFont font = heading->font();
    font.setBold(true);
    heading->setFont(font);
    layout->addWidget(heading);
    auto* label = new QLabel(tr("Choose a clip to relink, or open the project and relink it later."), dialog);
    label->setWordWrap(true);
    layout->addWidget(label);
    auto* clips = new QComboBox(dialog);
    clips->setObjectName(QStringLiteral("MissingMediaList"));
    clips->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    clips->setMinimumContentsLength(32);
    clips->ensurePolished();
    const auto metrics = clips->fontMetrics();
    for (const auto& entry : entries) {
        if (!entry.source || !entry.isMissing()) continue;
        const QFileInfo file(entry.source->filePath());
        const QString folder = QDir::toNativeSeparators(file.absolutePath());
        const QString name = metrics.elidedText(entry.source->displayName(), Qt::ElideMiddle, 175);
        const int available = 310 - metrics.horizontalAdvance(name);
        clips->addItem(name + QStringLiteral("  —  ") + metrics.elidedText(folder, Qt::ElideMiddle, available),
                       entry.id);
        clips->setItemData(clips->count() - 1, QDir::toNativeSeparators(file.filePath()), Qt::ToolTipRole);
    }
    const auto showPath = [clips](int index) { clips->setToolTip(clips->itemData(index, Qt::ToolTipRole).toString()); };
    connect(clips, &QComboBox::currentIndexChanged, dialog, showPath);
    showPath(clips->currentIndex());
    layout->addWidget(clips);
    auto* buttons = new QDialogButtonBox(dialog);
    auto* relink = buttons->addButton(tr("Relink Media"), QDialogButtonBox::AcceptRole);
    auto* skip = buttons->addButton(tr("Open Anyway"), QDialogButtonBox::RejectRole);
    relink->setObjectName(QStringLiteral("RelinkMissing"));
    skip->setObjectName(QStringLiteral("OpenAnyway"));
    skip->setDefault(true);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(dialog, &QDialog::finished, this, [this, clips, dialog](int result) {
        if (m_relinkPrompt != dialog) return;
        m_relinkPrompt = nullptr;
        if (result != QDialog::Accepted) return;
        const auto id = clips->currentData().toUuid();
        const int index = m_project->indexForId(id);
        if (index >= 0 && m_project->entries().at(index).isMissing()) chooseRelinkFile(id);
    });
    dialog->resize(500, dialog->sizeHint().height());
    dialog->open();
}

void MainWindow::cancelRelink()
{
    if (m_relinkPrompt) {
        auto* dialog = m_relinkPrompt.data();
        m_relinkPrompt = nullptr;
        dialog->reject();
    }
    if (!m_relink) return;
    m_relink->canceled = true;
    m_relink->progress->disconnect(this);
    m_relink->progress->reset();
    m_relink->progress->deleteLater();
    m_relink.reset();
    statusBar()->clearMessage();
}

void MainWindow::beginRelink(int index, const QString& path)
{
    media::ImageSourceOptions defaults;
    defaults.holdFrames = m_settings->stillImageHoldFrames();
    defaults.frameRate = m_settings->imageSequenceFrameRate();
    auto plan = project::planRelink(m_project->entries(), index, path, defaults);
    if (plan.isEmpty()) {
        QMessageBox::warning(this, tr("Relink Media"),
            tr("Select a numbered image within the original sequence’s frame range."));
        return;
    }
    auto job = std::make_shared<RelinkJob>();
    m_relink = job;
    const auto& entries = m_project->entries();
    for (int i = 0; i < entries.size(); ++i) job->rows.insert(entries.at(i).id, i);
    job->progress = new QProgressDialog(tr("Checking matching file names…"), tr("Cancel"), 0, 0, this);
    job->progress->setObjectName(QStringLiteral("RelinkProgress"));
    job->progress->setWindowTitle(tr("Relink Media"));
    job->progress->setMinimumDuration(500);
    connect(job->progress, &QProgressDialog::canceled, this, &MainWindow::cancelRelink);
    if (plan.size() == 1) {
        job->targets = std::move(plan);
        probeNextRelink();
        return;
    }
    statusBar()->showMessage(job->progress->labelText());
    job->progress->setValue(0);
    // Only values go to the probe thread. This window cancels jobs and
    // joins the thread before its children or any queued recipients die.
    QMetaObject::invokeMethod(m_probeWorker, [this, job, plan = std::move(plan)] {
        auto matches = project::findRelinkMatches(plan, media::mediaFileExists, [&] { return job->canceled.load(); });
        if (job->canceled) return;
        QMetaObject::invokeMethod(this, [this, job, matches = std::move(matches)]() mutable {
            if (job != m_relink) return;
            job->targets = std::move(matches);
            offerRelinkMatches();
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void MainWindow::offerRelinkMatches()
{
    auto& targets = m_relink->targets;
    if (targets.isEmpty() || !m_relink->current(*m_project, targets.first())) { cancelRelink(); return; }
    targets.removeIf([this](const auto& target) { return !m_relink->current(*m_project, target); });
    if (targets.size() == 1) { probeNextRelink(); return; }
    m_relink->progress->reset();
    statusBar()->clearMessage();
    auto* prompt = new QMessageBox(QMessageBox::Question, tr("Relink Media"),
        tr("Found %1 more missing clips from the same original folder. Relink all %2 clips?")
            .arg(targets.size() - 1).arg(targets.size()), QMessageBox::NoButton, this);
    m_relinkPrompt = prompt;
    prompt->setAttribute(Qt::WA_DeleteOnClose);
    prompt->setObjectName(QStringLiteral("RelinkMatchesDialog"));
    prompt->setTextFormat(Qt::PlainText);
    prompt->ensurePolished();
    const QString folder = QDir::toNativeSeparators(QFileInfo(targets.first().path).absolutePath());
    prompt->setInformativeText(prompt->fontMetrics().elidedText(folder, Qt::ElideMiddle, 310));
    QStringList details{folder, QString()};
    for (const auto& target : std::as_const(targets)) {
        const auto& options = target.options;
        details << (options.isSequence()
            ? media::sequenceDisplayName(target.path, options.sequenceFirst, options.sequenceLast)
            : QFileInfo(target.path).fileName());
    }
    prompt->setDetailedText(details.join(QLatin1Char('\n')));
    auto* all = prompt->addButton(tr("Relink All"), QMessageBox::AcceptRole);
    auto* one = prompt->addButton(tr("Only This Clip"), QMessageBox::ActionRole);
    all->setObjectName(QStringLiteral("RelinkAll"));
    one->setObjectName(QStringLiteral("RelinkOne"));
    prompt->addButton(QMessageBox::Cancel);
    prompt->setDefaultButton(one);
    connect(prompt, &QDialog::finished, this, [this, prompt, all, one] {
        if (m_relinkPrompt != prompt || !m_relink) return;
        m_relinkPrompt = nullptr;
        if (prompt->clickedButton() == one) m_relink->targets.resize(1);
        else if (prompt->clickedButton() != all) { cancelRelink(); return; }
        probeNextRelink();
    });
    prompt->open();
}

void MainWindow::probeNextRelink()
{
    auto& job = *m_relink;
    if (!job.current(*m_project, job.targets.first())) {
        cancelRelink();
        return;
    }
    // Validate the chosen file first, then only the confirmed siblings.
    // One outstanding request keeps cancellation cheap on a slow share.
    while (job.next < job.targets.size()) {
        const auto& target = job.targets.at(job.next);
        if (!job.current(*m_project, target)) {
            ++job.next;
            continue;
        }
        job.progress->setLabelText(tr("Validating replacement media… %1 / %2")
                                       .arg(job.next + 1).arg(job.targets.size()));
        statusBar()->showMessage(job.progress->labelText());
        job.progress->setMaximum(int(job.targets.size()));
        job.progress->setValue(int(job.next));
        job.token = m_nextProbeToken++;
        QMetaObject::invokeMethod(m_probeWorker,
            [worker = m_probeWorker, job = m_relink, token = job.token, id = target.id,
             path = target.path, options = target.options,
             verifyTake = m_project->sequence() && m_project->sequence()->takes.contains(target.id)] {
                if (!job->canceled) worker->probe(id, path, token, options, verifyTake);
            }, Qt::QueuedConnection);
        return;
    }
    applyRelink();
}

bool MainWindow::handleRelinkProbe(const QUuid& id, const QString& path, quint64 token,
                                   const media::MediaMetadata& metadata, const QString& error, bool missing)
{
    if (!m_relink || m_relink->token != token) return false;
    auto& job = *m_relink;
    auto& target = job.targets[job.next];
    if (target.id != id || target.path != path) { cancelRelink(); return true; }
    job.token = 0;
    if (missing || !error.isEmpty() || !metadata.isValid() || metadata.effectiveFrameCount() <= 0) {
        if (job.next == 0) {
            cancelRelink();
            QMessageBox::critical(this, tr("Relink Media"),
                missing ? tr("The selected media file is missing.")
                        : tr("Could not open the replacement media: %1").arg(error));
            return true;
        }
    } else {
        target.metadata = metadata;
    }
    ++job.next;
    probeNextRelink();
    return true;
}

void MainWindow::applyRelink()
{
    auto targets = std::move(m_relink->targets);
    cancelRelink();
    const auto& first = targets.first();
    QSet<QUuid> changed;
    if (first.wasMissing) {
        changed = m_project->recoverMissingMedia(targets);
    } else {
        // Preserve the original single-row replace/trim operation for a
        // deliberate replacement of an already linked source.
        auto replacement = std::make_shared<media::MediaSource>(first.path);
        replacement->setMetadata(first.metadata);
        replacement->setImageOptions(first.options);
        if (m_project->relinkSource(first.id, replacement, first.metadata.effectiveFrameCount()))
            changed.insert(first.id);
    }
    if (changed.isEmpty()) {
        if (m_project->sequence() && m_project->sequence()->takes.contains(first.id))
            QMessageBox::warning(this, tr("Relink Media"),
                tr("The file does not match this take. Drop the new roll into the player to review it separately."));
        return;
    }
    if (m_project->playingSequence()) {
        saveActiveReviewState();
        openSequence();
    } else if (m_project->activeIndex() < 0 || changed.contains(m_project->currentSourceId())) {
        const auto id = m_project->activeIndex() < 0 ? first.id : m_project->currentSourceId();
        m_project->setActiveIndex(-1);
        activatePlaylistIndex(m_project->indexForId(id), false);
    } else if (isComparisonActive() && changed.contains(m_compare->sourceBId())) {
        openComparisonSourceB();
        if (m_compare->audioMode() == playback::CompareAudioMode::SourceB)
            applyComparisonAudioMode(playback::CompareAudioMode::SourceB);
    }
    const auto failed = targets.size() - changed.size();
    const auto& entries = m_project->entries();
    const auto remaining = std::count_if(entries.cbegin(), entries.cend(),
        [](const project::SourceEntry& entry) { return entry.isMissing(); });
    const auto summary = tr("Relinked: %1. Still missing: %2.").arg(changed.size()).arg(remaining);
    statusBar()->showMessage(summary, 8000);
    if (failed) {
        QMessageBox::warning(this, tr("Relink Media"), summary + QStringLiteral("\n")
            + tr("Could not validate %1 replacement(s). Their original links were kept.").arg(failed));
    }
}

} // namespace atk::ui
