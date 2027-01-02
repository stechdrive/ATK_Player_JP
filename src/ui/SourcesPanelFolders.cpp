#include "ui/SourcesPanel.h"

#include "ui/IconProvider.h"
#include "ui/PlaylistCardDelegate.h"
#include "ui/Theme.h"

#include <QDir>
#include <QHelpEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

namespace atk::ui {

void SourcesPanel::setupFolderControls(QVBoxLayout* layout)
{
    auto* title = new QHBoxLayout;
    title->setContentsMargins(0, 0, 6, 0);
    auto* heading = new QLabel(tr("PLAYLIST"), this);
    heading->setProperty("atkRole", "panelHeading");
    title->addWidget(heading, 1);
    m_foldAll = new QToolButton(this);
    m_foldAll->setObjectName(QStringLiteral("PlaylistFoldAll"));
    m_foldAll->setText(tr("Collapse all"));
    m_foldAll->setStyleSheet(QStringLiteral("padding: 2px 6px; font-size: 11px;"));
    m_foldAll->hide();
    title->addWidget(m_foldAll);
    layout->addLayout(title);
    connect(m_foldAll, &QToolButton::clicked, this, [this] {
        if (m_collapsed.size() == m_folderTitles.size()) {
            m_collapsed.clear();
        } else {
            for (auto it = m_folderTitles.cbegin(); it != m_folderTitles.cend(); ++it)
                m_collapsed.insert(it.key());
        }
        applyCategoryLayout();
        m_list->scrollToTop();
    });

    m_scopeRow = new QWidget(this);
    m_scopeRow->setObjectName(QStringLiteral("PlaylistFolderScope"));
    auto* scope = new QHBoxLayout(m_scopeRow);
    scope->setContentsMargins(8, 3, 6, 5);
    scope->setSpacing(6);
    auto* icon = new QLabel(m_scopeRow);
    icon->setPixmap(icons::pixmap(QStringLiteral("play"), QSize(14, 14), theme::accent(), devicePixelRatioF()));
    scope->addWidget(icon);
    m_scopeLabel = new QLabel(m_scopeRow);
    m_scopeLabel->setTextFormat(Qt::PlainText);
    m_scopeLabel->installEventFilter(this);
    m_scopeLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    scope->addWidget(m_scopeLabel, 1);
    auto* clear = new QToolButton(m_scopeRow);
    clear->setObjectName(QStringLiteral("PlaylistClearFolder"));
    clear->setText(tr("Clear"));
    clear->setToolTip(tr("Resume normal playlist playback"));
    clear->setStyleSheet(QStringLiteral("padding: 2px 6px;"));
    scope->addWidget(clear);
    connect(clear, &QToolButton::clicked, this, [this] { emit playFolderRequested({}); });
    m_scopeRow->hide();
}

void SourcesPanel::resetFolders()
{
    m_folderTitles.clear();
    m_collapsed.clear();
    m_pressedFolder.clear();
    m_playbackFolder.clear();
    m_foldAll->hide();
    m_scopeRow->hide();
}

void SourcesPanel::updateFolders()
{
    QSet<QString> folders;
    for (int i = 0; i < m_list->count(); ++i) {
        const auto folder = m_list->item(i)->data(playlistrole::Folder).toString();
        if (!folder.isEmpty()) folders.insert(folder);
    }
    if (folders.size() == m_folderTitles.size()
        && std::all_of(folders.cbegin(), folders.cend(), [this](const QString& path) {
               return m_folderTitles.contains(path);
           })) return;
    QSet<QString> added;
    QHash<QString, int> names;
    for (const auto& path : folders) {
        if (!m_folderTitles.contains(path)) added.insert(path);
        ++names[QDir(path).dirName().toCaseFolded()];
    }
    m_folderTitles.clear();
    for (const auto& path : folders) {
        auto name = QDir(path).dirName();
        if (name.isEmpty()) name = path;
        else if (names.value(name.toCaseFolded()) > 1) {
            // Keep the distinguishing parent visible even in a narrow dock.
            int depth = 1;
            while (name != path) {
                name = path.section(QLatin1Char('/'), -(++depth));
                if (name.isEmpty()) { name = path; break; }
                const bool duplicate = std::any_of(folders.cbegin(), folders.cend(), [&](const QString& other) {
                    return other != path && other.section(QLatin1Char('/'), -depth)
                                               .compare(name, Qt::CaseInsensitive) == 0;
                });
                if (!duplicate) break;
            }
        }
        m_folderTitles.insert(path, QDir::toNativeSeparators(name));
    }
    updateFolderLabel();
    // Drop several folders together to get a compact overview. Subsequent
    // probe and thumbnail updates must never undo the user's fold choices.
    m_collapsed.intersect(folders);
    if (added.size() > 1) m_collapsed.unite(added);
    m_foldAll->setVisible(!folders.isEmpty());
}

void SourcesPanel::toggleFolder(const QString& folder)
{
    if (!m_folderTitles.contains(folder)) return;
    if (!m_collapsed.remove(folder)) m_collapsed.insert(folder);
    applyCategoryLayout();
}

void SourcesPanel::updateFolderPosition(int index)
{
    if (m_collapsed.isEmpty()) return;
    // Count the same clips as the header, including non-adjacent clips
    // after a manual reorder. Only a collapsed folder needs this cue.
    const auto* current = m_list->item(index);
    const auto folder = current && showsCategory(current->data(playlistrole::Category).toString())
        ? current->data(playlistrole::Folder).toString() : QString();
    QListWidgetItem* header = nullptr;
    int position = 0;
    for (int row = 0; row < m_list->count(); ++row) {
        auto* item = m_list->item(row);
        if (!item->data(playlistrole::FolderCollapsed).toBool()) continue;
        if (row <= index && item->data(playlistrole::Folder) == folder
            && showsCategory(item->data(playlistrole::Category).toString())) {
            if (!header) header = item;
            ++position;
        } else if (item->data(playlistrole::FolderPosition).toInt()) {
            item->setData(playlistrole::FolderPosition, 0);
        }
    }
    if (header) header->setData(playlistrole::FolderPosition, position);
}

void SourcesPanel::updateFolderLabel()
{
    if (m_playbackFolder.isEmpty()) return;
    const auto format = tr("Folder only  ·  %1");
    const auto metrics = m_scopeLabel->fontMetrics();
    const int width = m_scopeLabel->contentsRect().width() - metrics.horizontalAdvance(format.arg(QString()));
    const QString name = m_folderTitles.value(m_playbackFolder);
    m_scopeLabel->setText(format.arg(metrics.elidedText(name, Qt::ElideMiddle, std::max(0, width))));
    m_scopeLabel->setToolTip(QDir::toNativeSeparators(m_playbackFolder));
}

void SourcesPanel::setPlaybackFolder(const QString& folder)
{
    if (m_playbackFolder == folder) return;
    m_playbackFolder = folder;
    m_scopeRow->setVisible(!folder.isEmpty());
    updateFolderLabel();
    QListWidgetItem* first = nullptr;
    for (int i = 0; i < m_list->count(); ++i) {
        auto* item = m_list->item(i);
        if (item->data(playlistrole::FolderHeading).toString().isEmpty()) continue;
        const bool playing = !folder.isEmpty() && item->data(playlistrole::Folder) == folder;
        item->setData(playlistrole::FolderPlaying, playing);
        if (playing && !first) first = item;
    }
    if (first) {
        // The scope bar takes one row of space. Keep the play button and
        // count visible when the folder was at the bottom of the viewport.
        layout()->activate();
        m_list->scrollToItem(first, QAbstractItemView::EnsureVisible);
    }
}

bool SourcesPanel::onFolderHeader(const QListWidgetItem* item, QPoint point) const
{
    if (!item || item->data(playlistrole::FolderHeading).toString().isEmpty()) return false;
    const auto rect = m_list->visualItemRect(item);
    return rect.contains(point) && point.y() < rect.top() + PlaylistCardDelegate::kFolderHeight;
}

void SourcesPanel::showFolderMenu(const QString& folder, const QPoint& globalPosition)
{
    QMenu menu(this);
    auto* play = menu.addAction(icons::icon(QStringLiteral("play")), tr("Play only this folder"));
    auto* toggle = menu.addAction(m_collapsed.contains(folder) ? tr("Expand folder") : tr("Collapse folder"));
    const auto* action = menu.exec(globalPosition);
    if (!m_folderTitles.contains(folder)) return;
    if (action == play) emit playFolderRequested(folder);
    else if (action == toggle) toggleFolder(folder);
}

bool SourcesPanel::handleFolderEvent(QEvent* event)
{
    if (m_folderTitles.isEmpty()) return false;
    if (event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        auto* item = m_list->itemAt(help->pos());
        if (!onFolderHeader(item, help->pos())) return false;
        const auto folder = item->data(playlistrole::Folder).toString();
        const bool play = PlaylistCardDelegate::folderPlayRect(m_list->visualItemRect(item)).contains(help->pos());
        const auto text = play ? tr("Play only this folder")
            : (m_collapsed.contains(folder) ? tr("Expand folder") : tr("Collapse folder"));
        QToolTip::showText(help->globalPos(), text + QLatin1Char('\n') + QDir::toNativeSeparators(folder), m_list);
        return true;
    }
    if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseButtonDblClick
        && event->type() != QEvent::MouseButtonRelease) return false;
    const auto* mouse = static_cast<QMouseEvent*>(event);
    auto* item = m_list->itemAt(mouse->pos());
    const bool header = onFolderHeader(item, mouse->pos());
    if (mouse->button() != Qt::LeftButton) return header;
    const auto folder = header ? item->data(playlistrole::Folder).toString() : QString();
    const bool play = header && PlaylistCardDelegate::folderPlayRect(m_list->visualItemRect(item)).contains(mouse->pos());
    if (event->type() == QEvent::MouseButtonPress) {
        m_pressedFolder = folder;
        m_pressedPlay = play;
    } else if (event->type() == QEvent::MouseButtonRelease && !m_pressedFolder.isEmpty()) {
        const bool activate = folder == m_pressedFolder && play == m_pressedPlay;
        m_pressedFolder.clear();
        if (activate) {
            if (play) emit playFolderRequested(folder);
            else toggleFolder(folder);
        }
        return true;
    }
    return header;
}

} // namespace atk::ui
