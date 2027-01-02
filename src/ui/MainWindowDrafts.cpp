#include "ui/MainWindow.h"

#include "project/Project.h"
#include "ui/NotesPanel.h"
#include "ui/ViewerWidget.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStatusBar>

namespace atk::ui {

// Drafts belong to the local user. Neither an .atkproj file nor a merged
// review, the API, a handoff sheet or an export should ever contain them.
QString MainWindow::draftFile(const QString& projectPath) const
{
    QString key = QDir::cleanPath(QFileInfo(projectPath).absoluteFilePath());
#ifdef Q_OS_WIN
    key = key.toCaseFolded();
#endif
    const auto name = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex();
    const QString directory = m_settingsIniPath.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : QFileInfo(m_settingsIniPath).absolutePath();
    if (directory.isEmpty()) return {};
    return QDir(directory).filePath(QStringLiteral("drafts/%1.json").arg(QString::fromLatin1(name)));
}

bool MainWindow::finishNoteEdit()
{
    if (!m_notesPanel->hasUnfinishedEdit()) return true;
    m_lastProjectSaveError = tr("Finish editing the note with Save or Cancel in the Notes panel first.");
    showPlayer();
    showReviewDock(m_notesDock);
    m_notesPanel->composer()->setFocus();
    statusBar()->showMessage(m_lastProjectSaveError, 8000);
    return false;
}

bool MainWindow::saveDrafts(const QString& projectPath)
{
    const auto& drafts = m_notesPanel->drafts();
    if (drafts == m_savedDrafts && (drafts.isEmpty() || projectPath == m_project->filePath())) return true;
    const auto path = draftFile(projectPath);
    if (path.isEmpty()) return false;
    if (drafts.isEmpty()) {
        if (QFile::exists(path) && !QFile::remove(path)) return false;
    } else {
        QJsonArray entries;
        for (auto it = drafts.cbegin(); it != drafts.cend(); ++it) {
            entries.append(QJsonObject{{QStringLiteral("clip"), it.key().first.toString()},
                                       {QStringLiteral("frame"), it.key().second},
                                       {QStringLiteral("text"), it.value()}});
        }
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
        const auto payload = QJsonDocument(entries).toJson(QJsonDocument::Compact);
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(payload) != payload.size() || !file.commit()) return false;
    }
    m_savedDrafts = drafts;
    return true;
}

void MainWindow::restoreDrafts()
{
    if (m_project->filePath().isEmpty()) return;
    QFile file(draftFile(m_project->filePath()));
    if (!file.exists()) return;
    if (!file.open(QIODevice::ReadOnly)) {
        statusBar()->showMessage(tr("Could not open local drafts."), 8000);
        return;
    }
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isArray()) {
        statusBar()->showMessage(tr("Could not open local drafts."), 8000);
        return;
    }
    NotesPanel::Drafts drafts;
    const auto entries = doc.array();
    for (const auto& value : entries) {
        const auto entry = value.toObject();
        const QUuid clip(entry.value(QStringLiteral("clip")).toString());
        const auto frame = entry.value(QStringLiteral("frame")).toInteger(-1);
        const auto text = entry.value(QStringLiteral("text")).toString();
        if (!clip.isNull() && m_project->indexForId(clip) >= 0 && frame >= 0 && !text.trimmed().isEmpty())
            drafts.insert({clip, frame}, text);
    }
    m_savedDrafts = drafts;
    m_notesPanel->setDrafts(std::move(drafts));
    m_draftNoticePending = !m_savedDrafts.isEmpty();
    if (!m_savedDrafts.isEmpty())
        statusBar()->showMessage(tr("Restored %1 local drafts. Open Drafts in the Notes panel.").arg(m_savedDrafts.size()), 7000);
}

void MainWindow::populateDraftMenu(QMenu* menu)
{
    menu->clear();
    const auto& drafts = m_notesPanel->drafts();
    for (auto it = drafts.cbegin(); it != drafts.cend(); ++it) {
        const auto [id, frame] = it.key();
        const int index = m_project->indexForId(id);
        if (index < 0) continue;
        const auto& entry = m_project->entries().at(index);
        const auto label = tr("%1 · frame %2 · %3").arg(entry.displayName).arg(frame + 1)
                               .arg(it.value().simplified().left(32));
        auto* action = menu->addAction(QString(label).replace(QLatin1Char('&'), QStringLiteral("&&")));
        action->setEnabled(entry.canOpen());
        action->setToolTip(it.value());
        connect(action, &QAction::triggered, this, [this, id, frame] {
            const int row = m_project->indexForId(id);
            if (row < 0 || m_viewer->isDrawing() || !finishNoteEdit()) return;
            m_playback->pause();
            if (isComparisonActive()) exitComparison();
            if (id == m_project->currentSourceId() && m_playback->hasMedia()) {
                m_playback->seekFrame(frame);
            } else {
                m_restoreClipFrame = {id, frame};
                openPlaylistSelection(row, false);
            }
            m_notesPanel->composer()->setFocus();
        });
    }
}

} // namespace atk::ui
