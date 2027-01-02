#include "ui/SourcesPanel.h"

#include "ui/IconProvider.h"
#include "ui/ClipLeaderMenu.h"
#include "ui/PlaylistCardDelegate.h"
#include "ui/Theme.h"

#include "media/MediaSource.h"
#include "project/Project.h"
#include "timeline/ReviewSequence.h"

#include <QComboBox>
#include <QApplication>
#include <QDropEvent>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>

#include <algorithm>

namespace atk::ui {
namespace {

QString shortShotName(const QString& name)
{
    const auto shot = timeline::EditReview::shotKey(name).section(QLatin1Char('/'), -1);
    if (shot.isEmpty()) return {};
    const auto take = timeline::ReviewSequence::takeTag(name);
    return take.isEmpty() ? shot : shot + QLatin1Char(' ') + take;
}

void markDisplayed(QListWidgetItem* item, bool current)
{
    item->setData(playlistrole::Active, current);
    item->setData(Qt::AccessibleDescriptionRole, current ? SourcesPanel::tr("In viewer") : QString());
}

} // namespace

namespace {
QString durationText(qint64 durationUs)
{
    if (durationUs < 0) return {};
    const qint64 total = durationUs / 1'000'000;
    const qint64 hours = total / 3600, minutes = (total / 60) % 60, seconds = total % 60;
    return hours > 0 ? QStringLiteral("%1:%2:%3").arg(hours).arg(minutes, 2, 10, QLatin1Char('0')).arg(seconds, 2, 10, QLatin1Char('0'))
                     : QStringLiteral("%1:%2").arg(minutes, 2, 10, QLatin1Char('0')).arg(seconds, 2, 10, QLatin1Char('0'));
}

QString metadataText(const media::MediaMetadata& metadata)
{
    QStringList parts;
    if (metadata.resolution.isValid()) parts << QStringLiteral("%1×%2").arg(metadata.resolution.width()).arg(metadata.resolution.height());
    if (metadata.frameRate.isValid()) {
        QString fps = QString::number(metadata.frameRate.toDouble(), 'f',
                                      metadata.frameRate.denominator == 1 ? 0 : 3);
        while (fps.contains(QLatin1Char('.')) && fps.endsWith(QLatin1Char('0'))) fps.chop(1);
        if (fps.endsWith(QLatin1Char('.'))) fps.chop(1);
        parts << QStringLiteral("%1 fps").arg(fps);
    }
    if (metadata.durationUs >= 0) parts << durationText(metadata.durationUs);
    return parts.join(QStringLiteral(" · "));
}
}

SourcesPanel::SourcesPanel(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    setupFolderControls(layout);

    m_sequenceRow = new QPushButton(tr("Sequence Review"), this);
    m_sequenceRow->setObjectName(QStringLiteral("PlaylistSequence"));
    m_sequenceRow->setMinimumHeight(38);
    m_sequenceRow->setFocusPolicy(Qt::StrongFocus);
    m_sequenceRow->installEventFilter(this);
    m_sequenceRow->hide();
    layout->addWidget(m_sequenceRow);
    connect(m_sequenceRow, &QPushButton::clicked, this, [this] { emit sequenceRequested(false); });

    m_clipHeading = new QLabel(this);
    m_clipHeading->setObjectName(QStringLiteral("PlaylistIndividualClips"));
    m_clipHeading->setProperty("atkRole", "panelHeading");
    m_clipHeading->setToolTip(tr("Drop clips or folders here to add them without changing the sequence."));
    m_clipHeading->hide();
    layout->addWidget(m_clipHeading);
    layout->addWidget(m_scopeRow);

    // Category filter, shown once the playlist uses categories.
    m_filterRow = new QWidget(this);
    auto* filterLayout = new QHBoxLayout(m_filterRow);
    filterLayout->setContentsMargins(8, 0, 8, 4);
    filterLayout->setSpacing(6);
    auto* filterIcon = new QLabel(m_filterRow);
    filterIcon->setPixmap(icons::pixmap(QStringLiteral("tag"), QSize(theme::metrics::iconSmall, theme::metrics::iconSmall),
                                        theme::textSecondary(), devicePixelRatioF()));
    filterLayout->addWidget(filterIcon);
    m_filterBox = new QComboBox(m_filterRow);
    m_filterBox->setObjectName(QStringLiteral("PlaylistCategoryFilter"));
    m_filterBox->setAccessibleName(tr("Show category"));
    m_filterBox->setToolTip(tr("Show the clips in one category, or all of them"));
    filterLayout->addWidget(m_filterBox, 1);
    m_filterRow->hide();
    layout->addWidget(m_filterRow);
    connect(m_filterBox, &QComboBox::activated, this, [this](int index) {
        setCategoryFilter(m_filterBox->itemData(index).toString());
    });

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("PlaylistList"));
    m_list->setAccessibleName(tr("Playlist"));
    m_list->setItemDelegate(new PlaylistCardDelegate(m_list));
    // Not uniform: a card that starts a category group is taller, for its heading.
    m_list->setUniformItemSizes(false);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setAttribute(Qt::WA_Hover, true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setDragDropMode(QAbstractItemView::InternalMove);
    m_list->setDefaultDropAction(Qt::MoveAction);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->installEventFilter(this);
    m_list->viewport()->installEventFilter(this);
    layout->addWidget(m_list, 1);
    m_dropHint = new QLabel(tr("Drop clips or folders here"), this);
    m_dropHint->setToolTip(tr("Hold Shift to include subfolders"));
    m_dropHint->setObjectName(QStringLiteral("PlaylistDropHint"));
    m_dropHint->setProperty("atkRole", "placeholder");
    m_dropHint->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_dropHint);

    auto* controls = new QHBoxLayout;
    controls->setContentsMargins(4, 4, 4, 4);
    auto* add = new QPushButton(icons::icon(QStringLiteral("plus")), QString(), this); add->setToolTip(tr("Add media to playlist"));
    auto* folder = new QPushButton(icons::icon(QStringLiteral("atk-folder-plus")), QString(), this);
    folder->setObjectName(QStringLiteral("PlaylistAddFolder"));
    folder->setToolTip(tr("Add folder to playlist (Shift to include subfolders)"));
    auto* remove = new QPushButton(icons::icon(QStringLiteral("minus")), QString(), this); remove->setToolTip(tr("Remove selected playlist item"));
    auto* up = new QPushButton(icons::icon(QStringLiteral("arrow-up")), QString(), this); up->setToolTip(tr("Move selected item up"));
    auto* down = new QPushButton(icons::icon(QStringLiteral("arrow-down")), QString(), this); down->setToolTip(tr("Move selected item down"));
    auto* arrange = new QPushButton(icons::icon(QStringLiteral("list-ordered")), QString(), this);
    arrange->setObjectName(QStringLiteral("PlaylistArrangeButton"));
    arrange->setToolTip(tr("Arrange the playlist: move several clips at once, sort by name, date or length, "
                           "and file clips under categories"));
    for (QPushButton* button : {add, folder, remove, up, down, arrange}) {
        button->setProperty("atkRole", "iconButton");
        button->setAccessibleName(button->toolTip());
        button->setIconSize(QSize(theme::metrics::iconSmall, theme::metrics::iconSmall));
        button->setFixedWidth(30);
        controls->addWidget(button);
    }
    controls->insertStretch(controls->indexOf(arrange), 1);
    layout->addLayout(controls);
    connect(add, &QPushButton::clicked, this, &SourcesPanel::addMediaRequested);
    connect(folder, &QPushButton::clicked, this, [this] {
        emit addFolderRequested(QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier));
    });
    connect(remove, &QPushButton::clicked, this, &SourcesPanel::removeRequested);
    connect(up, &QPushButton::clicked, this, [this] { moveSelected(-1); });
    connect(down, &QPushButton::clicked, this, [this] { moveSelected(1); });
    connect(arrange, &QPushButton::clicked, this, &SourcesPanel::arrangeRequested);

    // The hint replaces the list rather than sitting beneath it, so the empty
    // state reads as one panel instead of an empty box with a caption below it.
    m_emptyHint = new QLabel(tr("Drop clips or folders here.\nHold Shift to include subfolders."), this);
    m_emptyHint->setObjectName(QStringLiteral("PlaylistEmptyHint"));
    m_emptyHint->setProperty("atkRole", "placeholder");
    m_emptyHint->setWordWrap(true);
    m_emptyHint->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(m_emptyHint, 1);

    // Qt emits one rowsMoved per dragged row. Only publish the final order,
    // after the drop has finished using the list's persistent model indexes.
    connect(m_list->model(), &QAbstractItemModel::rowsMoved, this, [this] {
        if (m_reorderPending) return;
        m_reorderPending = true;
        QTimer::singleShot(0, this, [this] {
            requestOrder(visibleOrder());
            m_reorderPending = false;
            refresh();
        });
    });
    connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        auto* item = m_list->itemAt(position);
        if (!item) return;
        if (onFolderHeader(item, position)) {
            showFolderMenu(item->data(playlistrole::Folder).toString(), m_list->viewport()->mapToGlobal(position));
            return;
        }
        if (!item->isSelected()) m_list->setCurrentItem(item, QItemSelectionModel::ClearAndSelect);
        const auto ids = selectedSourceIds();
        if (ids.isEmpty()) return;
        const int index = selectedIndex();
        QMenu menu(this);
        QAction* activate = menu.addAction(tr("Activate"));
        const auto folderPath = item->data(playlistrole::Folder).toString();
        QAction* playFolder = folderPath.isEmpty() ? nullptr
            : menu.addAction(icons::icon(QStringLiteral("play")), tr("Play only this folder"));
        QAction* relink = menu.addAction(tr("Relink Media..."));
        activate->setEnabled(index >= 0);
        relink->setEnabled(index >= 0);
        // Only image sources have a rate of their own; a video's comes from the file.
        QAction* frameRate = nullptr;
        if (m_project && index >= 0 && index < m_project->entries().size()) {
            const auto& source = m_project->entries().at(index).source;
            if (source && (source->isImageSequence() || source->isStillImage()))
                frameRate = menu.addAction(tr("Frame Rate..."));
        }
        QList<std::optional<int>> leaders;
        if (m_project) {
            for (const auto& entry : m_project->entries())
                if (ids.contains(entry.id)) leaders.append(entry.leaderFrames);
        }
        ClipLeaderMenu leaderMenu(leaders, m_project && index >= 0 && index == m_project->activeIndex(), this);
        if (!leaders.isEmpty()) menu.addMenu(&leaderMenu);
        // Category: none, one of the project's, or a new one.
        QMenu* category = nullptr;
        QAction* newCategory = nullptr;
        if (m_project && index >= 0 && index < m_project->entries().size()) {
            const QString current = m_project->entries().at(index).category;
            category = menu.addMenu(icons::icon(QStringLiteral("tag")), tr("Category"));
            category->setObjectName(QStringLiteral("PlaylistCategoryMenu"));
            const auto addChoice = [category, &current](const QString& text, const QString& name) {
                QAction* choice = category->addAction(text);
                choice->setData(name);
                choice->setCheckable(true);
                choice->setChecked(name == current);
            };
            addChoice(tr("None"), QString());
            if (!m_project->categories().isEmpty()) category->addSeparator();
            for (const QString& name : m_project->categories()) addChoice(name, name);
            category->addSeparator();
            newCategory = category->addAction(tr("New Category…"));
        }
        QAction* arrangeAction = menu.addAction(icons::icon(QStringLiteral("list-ordered")), tr("Arrange Playlist…"));
        menu.addSeparator();
        QAction* remove = menu.addAction(ids.size() > 1 ? tr("Remove %1 clips from playlist").arg(ids.size()) : tr("Remove"));
        QAction* selected = menu.exec(m_list->viewport()->mapToGlobal(position));
        if (!selected || ids != selectedSourceIds()) return;
        if (leaderMenu.isCurrentFrame(selected)) {
            emit displayedFrameStartRequested(*ids.cbegin());
            return;
        }
        if (selected->parent() == &leaderMenu) {
            std::optional<int> frames;
            if (leaderMenu.readChoice(selected, frames) && ids == selectedSourceIds())
                emit clipLeaderRequested(ids, frames);
            return;
        }
        if (selected == newCategory) {
            bool ok = false;
            const QString name = QInputDialog::getText(this, tr("New Category"), tr("Category name:"),
                                                       QLineEdit::Normal, QString(), &ok).trimmed();
            if (ok && !name.isEmpty()) emit categoryRequested(selectedIndex(), name);
            return;
        }
        if (category && selected->parent() == category) {
            emit categoryRequested(selectedIndex(), selected->data().toString());
            return;
        }
        if (selected == arrangeAction) { emit arrangeRequested(); return; }
        if (selected == playFolder) emit playFolderRequested(folderPath);
        else if (selected == activate) emit sourceActivated(selectedIndex());
        else if (selected == relink) emit relinkRequested(selectedIndex());
        else if (selected == frameRate) emit frameRateRequested(selectedIndex());
        else if (selected == remove) emit removeRequested();
    });

    setMinimumWidth(200);
    refresh();
}

bool SourcesPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_scopeLabel) {
        if (event->type() == QEvent::Resize) updateFolderLabel();
        return QWidget::eventFilter(watched, event);
    }
    if (watched == m_sequenceRow) {
        if (event->type() == QEvent::MouseButtonDblClick
            && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            emit sequenceRequested(true);
            return true;
        }
        if (event->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent*>(event)->key();
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                emit sequenceRequested(false);
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }
    // Some platforms post a final mouse release after a drop. Over the blank
    // space below the list Qt would treat it as a click to clear selection.
    if (watched == m_list->viewport()) {
        if (event->type() == QEvent::Drop)
            m_waitingForDropRelease = static_cast<QDropEvent*>(event)->source() == m_list;
        else if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)
            m_waitingForDropRelease = false;
        else if (event->type() == QEvent::MouseButtonRelease && m_waitingForDropRelease) {
            m_waitingForDropRelease = false;
            return true;
        }
    }
    if (watched == m_list->viewport() && handleFolderEvent(event)) return true;
    // itemActivated conflates Enter, mouse activation and (on some styles)
    // single clicks. Only an unmodified left double-click starts playback.
    if (watched == m_list->viewport() && event->type() == QEvent::MouseButtonDblClick) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::NoModifier) {
            auto* item = m_list->itemAt(mouse->pos());
            if (item && m_project && !m_showingSingleSource) {
                const int index = m_project->indexForId(item->data(Qt::UserRole).toUuid());
                m_list->setCurrentItem(item, QItemSelectionModel::ClearAndSelect);
                if (index >= 0) emit sourcePlayRequested(index);
            }
            return true;
        }
    }
    if (watched == m_list && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            auto* current = m_list->currentItem();
            if (current && current->data(playlistrole::FolderCollapsed).toBool()) {
                toggleFolder(current->data(playlistrole::Folder).toString());
                return true;
            }
            if (current && current->isSelected() && !current->isHidden() && m_project)
                emit sourceActivated(m_project->indexForId(current->data(Qt::UserRole).toUuid()));
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

QSet<QUuid> SourcesPanel::selectedSourceIds() const
{
    QSet<QUuid> ids;
    if (m_showingSingleSource) return ids;
    for (auto* item : m_list->selectedItems())
        if (!item->isHidden() && !item->data(playlistrole::FolderCollapsed).toBool())
            ids.insert(item->data(Qt::UserRole).toUuid());
    return ids;
}

void SourcesPanel::restoreSelection(const QSet<QUuid>& ids, const QUuid& current)
{
    m_list->clearSelection();
    QListWidgetItem* focus = nullptr;
    for (int row = 0; row < m_list->count(); ++row) {
        auto* item = m_list->item(row);
        const auto id = item->data(Qt::UserRole).toUuid();
        if (!ids.contains(id) || item->isHidden() || item->data(playlistrole::FolderCollapsed).toBool()) continue;
        item->setSelected(true);
        if (!focus || id == current) focus = item;
    }
    if (focus) {
        m_list->setCurrentItem(focus, QItemSelectionModel::NoUpdate);
        m_list->scrollToItem(focus);
    }
}

int SourcesPanel::selectedIndex() const
{
    const auto ids = selectedSourceIds();
    return m_project && ids.size() == 1 ? m_project->indexForId(*ids.cbegin()) : -1;
}

QVector<QUuid> SourcesPanel::visibleOrder() const
{
    QVector<QUuid> visible;
    for (int row = 0; row < m_list->count(); ++row) {
        const auto* item = m_list->item(row);
        if (showsCategory(item->data(playlistrole::Category).toString())
            && !m_collapsed.contains(item->data(playlistrole::Folder).toString()))
            visible.append(item->data(Qt::UserRole).toUuid());
    }
    return visible;
}

void SourcesPanel::moveSelected(int direction)
{
    const auto ids = selectedSourceIds();
    if (ids.isEmpty() || (direction != -1 && direction != 1)) return;
    auto visible = visibleOrder();
    // Work from the leading edge so disjoint selections move one place
    // without overtaking each other or crossing the beginning/end.
    const int count = int(visible.size());
    for (int i = 1; i < count; ++i) {
        const int row = direction < 0 ? i : count - i - 1;
        if (ids.contains(visible[row]) && !ids.contains(visible[row + direction]))
            visible.swapItemsAt(row, row + direction);
    }
    requestOrder(visible);
}

void SourcesPanel::requestOrder(const QVector<QUuid>& visible)
{
    if (!m_project || m_showingSingleSource) return;
    // Leave filtered and folded clips in their original slots.
    QVector<QUuid> order;
    int next = 0;
    for (const auto& entry : m_project->entries()) {
        if (showsCategory(entry.category) && !m_collapsed.contains(entry.playlistFolder)) {
            if (next >= visible.size()) return;
            order.append(visible.at(next++));
        } else {
            order.append(entry.id);
        }
    }
    if (next == visible.size()) emit reorderRequested(order);
}

SourcesPanel::~SourcesPanel() = default;

void SourcesPanel::setProject(project::Project* project)
{
    if (m_project == project) {
        return;
    }

    if (m_project != nullptr) {
        m_project->disconnect(this);
    }

    resetFolders();
    m_project = project;

    if (m_project != nullptr) {
        connect(m_project, &project::Project::entriesChanged,
                this, &SourcesPanel::refresh);
        connect(m_project, &project::Project::activeIndexChanged, this, [this](int index) {
            if (m_showingSingleSource || m_reorderPending) return;
            for (int row = 0; row < m_list->count(); ++row)
                markDisplayed(m_list->item(row), row == index);
            updateFolderPosition(index);
        });
        // Drawing and notes change only the counts: update the card in place
        // rather than rebuilding the list (which would lose the scroll position).
        connect(m_project, &project::Project::annotationsChanged,
                this, [this](const QUuid& id) { updateCounts(id); });
        connect(m_project, &project::Project::clipStatusChanged, this, [this](const QUuid& id) {
            const int index = m_project->indexForId(id);
            if (index >= 0 && index < m_list->count() && m_list->item(index)->data(Qt::UserRole).toUuid() == id)
                m_list->item(index)->setData(playlistrole::Status, int(m_project->entries().at(index).status));
        });
    }

    refresh();
}

void SourcesPanel::setCurrentMedia(const QString& fileName, const QString& description)
{
    m_showingSingleSource = true;

    m_list->clear();

    auto* item = new QListWidgetItem(fileName, m_list);
    item->setData(playlistrole::Order, 1);
    item->setData(playlistrole::ShotLabel, shortShotName(fileName));
    markDisplayed(item, true);
    item->setData(playlistrole::Subtitle, description);
    item->setToolTip(description.isEmpty() ? fileName : fileName + QLatin1Char('\n') + description);
    m_list->setCurrentRow(0);
    updateFolders();
    refreshFilterChoices();

    m_emptyHint->setVisible(false);
    m_dropHint->setVisible(false);
    m_list->setVisible(true);
}

void SourcesPanel::clearCurrentMedia()
{
    m_showingSingleSource = false;
    refresh();
}

SourcesPanel::DropTarget SourcesPanel::mediaDropTarget(const QPoint& windowPosition) const
{
    if (!m_project || !m_project->sequence()) return DropTarget::Clips;
    const auto panelPosition = mapFrom(window(), windowPosition);
    if (isVisible() && rect().contains(panelPosition))
        return m_sequenceRow->geometry().contains(panelPosition) ? DropTarget::Roll : DropTarget::Clips;
    return m_project->playingSequence() ? DropTarget::Roll : DropTarget::Clips;
}

void SourcesPanel::showDropTarget(DropTarget target)
{
    if (m_dropTarget == target) return;
    m_dropTarget = target;
    refreshSequence();
}

void SourcesPanel::refreshSequence()
{
    const auto* sequence = m_project ? m_project->sequence() : nullptr;
    m_sequenceRow->setVisible(sequence != nullptr);
    m_clipHeading->setVisible(sequence != nullptr);
    if (!sequence) {
        m_dropTarget = DropTarget::None;
        return;
    }
    const bool clips = m_dropTarget == DropTarget::Clips;
    const bool roll = m_dropTarget == DropTarget::Roll;
    m_clipHeading->setText(clips ? tr("Drop to add clips")
                                : tr("Individual clips  ·  %1").arg(m_project->entries().size()));
    m_clipHeading->setStyleSheet(clips
        ? QStringLiteral("background: %1; color: %2;").arg(theme::accentMuted().name(), theme::textPrimary().name())
        : QString{});
    m_sequenceRow->setText(roll ? tr("Drop to update takes")
        : tr("Sequence  ·  %1 / %2").arg(sequence->assignedCount()).arg(sequence->visibleCuts.size()));
    m_sequenceRow->setToolTip(sequence->name + QLatin1Char('\n')
        + tr("Assigned shots / all edits. Click to return, double-click to play.") + QLatin1Char('\n')
        + tr("Drop a roll here to update takes in the sequence."));
    const bool current = sequence->active && !clips;
    const auto background = roll ? theme::accentMuted()
                                 : (current ? theme::cardSelected() : theme::cardBackground());
    const auto edge = roll || current ? theme::accent() : theme::controlPressed();
    m_sequenceRow->setStyleSheet(QStringLiteral("QPushButton { text-align: left; padding-left: 10px;"
        " background: %1; border: none; border-left: 3px solid %2; font-weight: 600; }"
        "QPushButton:hover, QPushButton:focus { background: %3; }")
        .arg(background.name(), edge.name(), roll ? background.name() : theme::controlHover().name()));
}

void SourcesPanel::refresh()
{
    refreshSequence();
    // A queued drop publishes the complete order and then refreshes once,
    // including any probe results that arrived during the move.
    if (m_showingSingleSource || m_reorderPending) return;

    // A probe completing must not discard the shift anchor, the selection or
    // a drag in progress. Reuse cards unless the actual order has changed.
    const int oldCount = m_list->count();
    const int scroll = m_list->verticalScrollBar()->value();
    const QUuid currentId = m_list->currentIndex().data(Qt::UserRole).toUuid();
    bool rebuild = !m_project || oldCount > m_project->entries().size();
    for (int row = 0; !rebuild && row < oldCount; ++row)
        rebuild = m_list->item(row)->data(Qt::UserRole).toUuid() != m_project->entries().at(row).id;
    const auto selected = rebuild ? selectedSourceIds() : QSet<QUuid>{};
    if (rebuild) m_list->clear();

    if (m_project != nullptr) {
        int order = 1;
        for (const project::SourceEntry& entry : m_project->entries()) {
            if (entry.source) {
                const QString name = entry.displayName.isEmpty() ? entry.source->displayName() : entry.displayName;
                QString state;
                switch (entry.availability) {
                case project::SourceAvailability::Unknown: state = tr("Unknown"); break;
                case project::SourceAvailability::Probing: state = tr("Probing…"); break;
                case project::SourceAvailability::Ready: state = metadataText(entry.source->metadata()); break;
                case project::SourceAvailability::Missing: state = tr("Missing"); break;
                case project::SourceAvailability::Error: state = tr("Unreadable"); break;
                }
                const bool current = m_project->activeIndex() == order - 1;
                const bool unavailable = entry.availability == project::SourceAvailability::Missing
                    || entry.availability == project::SourceAvailability::Error;
                auto* item = m_list->item(order - 1);
                if (!item) item = new QListWidgetItem(m_list);
                item->setText(name);
                item->setData(Qt::UserRole, entry.id);
                if (selected.contains(entry.id)) item->setSelected(true);
                item->setData(playlistrole::Order, order);
                item->setData(playlistrole::Subtitle, state);
                item->setData(playlistrole::ShotLabel, shortShotName(name));
                markDisplayed(item, current);
                item->setData(playlistrole::Unavailable, unavailable);
                item->setData(playlistrole::FrameCount,
                              entry.availability == project::SourceAvailability::Ready
                                  ? qint64(entry.source->metadata().effectiveFrameCount()) : qint64(0));
                item->setData(playlistrole::Thumbnail, m_thumbnails.value(entry.id));
                item->setData(playlistrole::Status, int(entry.status));
                item->setData(playlistrole::Category, entry.category);
                item->setData(playlistrole::Folder, entry.playlistFolder);
                item->setToolTip(entry.availabilityError.isEmpty() ? entry.source->filePath()
                    : QStringLiteral("%1\n%2").arg(entry.source->filePath(), entry.availabilityError));
                updateCounts(item, entry);
                ++order;
            }
        }
        if (!oldCount && m_list->count()) m_list->setCurrentRow(std::max(0, m_project->activeIndex()));
        else if (rebuild) m_list->setCurrentRow(m_project->indexForId(currentId), QItemSelectionModel::NoUpdate);
    }
    updateFolders();
    refreshFilterChoices();
    if (rebuild) m_list->verticalScrollBar()->setValue(scroll);

    const bool empty = m_list->count() == 0;
    m_emptyHint->setVisible(empty);
    m_list->setVisible(!empty);
    m_dropHint->setVisible(!empty);
}

void SourcesPanel::setCategoryFilter(const QString& category)
{
    m_categoryFilter = category;
    if (m_filterBox) {
        for (int i = 0; i < m_filterBox->count(); ++i) {
            const QString itemCategory = m_filterBox->itemData(i).toString();
            if (itemCategory == category && itemCategory.isNull() == category.isNull()) {
                m_filterBox->setCurrentIndex(i);
                break;
            }
        }
    }
    applyCategoryLayout();
}

void SourcesPanel::refreshFilterChoices()
{
    // The project's categories in its order, then any a clip uses that the
    // list lacks; "No category" when some clips have none.
    QStringList names;
    bool uncategorized = false;
    if (m_project != nullptr && !m_showingSingleSource) {
        names = m_project->categories();
        for (const project::SourceEntry& entry : m_project->entries()) {
            if (entry.category.isEmpty()) uncategorized = true;
            else if (!names.contains(entry.category)) names.append(entry.category);
        }
    }
    const bool used = std::any_of(names.cbegin(), names.cend(), [this](const QString& name) {
        return std::any_of(m_project->entries().cbegin(), m_project->entries().cend(),
                           [&name](const project::SourceEntry& entry) { return entry.category == name; });
    });
    m_filterRow->setVisible(used);
    // A filter on a category that has gone shows everything again.
    if (!m_categoryFilter.isNull()
        && (m_categoryFilter.isEmpty() ? !uncategorized : !names.contains(m_categoryFilter)))
        m_categoryFilter = QString();
    const QSignalBlocker blocker(m_filterBox);
    m_filterBox->clear();
    m_filterBox->addItem(tr("All categories"), QString());
    for (const QString& name : std::as_const(names)) m_filterBox->addItem(name, name);
    if (used && uncategorized) m_filterBox->addItem(tr("No category"), QStringLiteral(""));
    setCategoryFilter(m_categoryFilter);
}

void SourcesPanel::applyCategoryLayout()
{
    if (m_list == nullptr) return;
    // Headings only once some clip has a category; until then the playlist
    // looks as it always did.
    bool categorized = false;
    for (int row = 0; row < m_list->count() && !categorized; ++row)
        categorized = !m_list->item(row)->data(playlistrole::Category).toString().isEmpty();
    const bool filtering = !m_categoryFilter.isNull() && !m_showingSingleSource;
    QHash<QString, int> folderCounts;
    if (!m_folderTitles.isEmpty()) {
        m_foldAll->setText(m_collapsed.size() == m_folderTitles.size() ? tr("Expand all") : tr("Collapse all"));
        for (int row = 0; row < m_list->count(); ++row) {
            const auto* item = m_list->item(row);
            if (showsCategory(item->data(playlistrole::Category).toString()))
                ++folderCounts[item->data(playlistrole::Folder).toString()];
        }
    }

    QListWidgetItem* groupStart = nullptr;
    int groupCount = 0;
    const auto closeGroup = [&] {
        if (groupStart) groupStart->setData(playlistrole::GroupCount, groupCount);
    };
    QString previous, previousFolder;
    QSet<QString> foldedHeaders;
    bool first = true;
    for (int row = 0; row < m_list->count(); ++row) {
        QListWidgetItem* item = m_list->item(row);
        const QString category = item->data(playlistrole::Category).toString();
        const bool matches = !filtering || category == m_categoryFilter;
        const auto folder = item->data(playlistrole::Folder).toString();
        const bool folded = m_collapsed.contains(folder);
        const bool shown = matches && !folded;
        const bool header = matches && !folder.isEmpty() &&
            (folded ? !foldedHeaders.contains(folder) : folder != previousFolder);
        if (header && folded) foldedHeaders.insert(folder);
        if ((!shown || item->isHidden()) && item->isSelected()) item->setSelected(false);
        if (item->data(playlistrole::FolderCollapsed).toBool() != folded) {
            item->setData(playlistrole::FolderCollapsed, folded);
            auto flags = item->flags();
            flags.setFlag(Qt::ItemIsSelectable, !folded);
            flags.setFlag(Qt::ItemIsDragEnabled, !folded);
            item->setFlags(flags);
        }
        if (header || !item->data(playlistrole::FolderHeading).toString().isEmpty()) {
            item->setData(playlistrole::FolderHeading, header ? m_folderTitles.value(folder) : QString());
            item->setData(playlistrole::FolderCount, header ? folderCounts.value(folder) : 0);
            item->setData(playlistrole::FolderPlaying, header && folder == m_playbackFolder);
        }
        m_list->setRowHidden(row, !shown && !header);
        if (header && folded) {
            item->setData(Qt::AccessibleTextRole,
                          tr("Folder %1, %2 clips").arg(m_folderTitles.value(folder)).arg(folderCounts.value(folder)));
        } else if (shown) {
            const QString state = item->data(playlistrole::Subtitle).toString();
            item->setData(Qt::AccessibleTextRole, QStringLiteral("%1. %2%3").arg(row + 1).arg(
                item->text(), state.isEmpty() ? QString() : QStringLiteral(", ") + state));
            requestCardThumbnail(row);
        }
        QString heading;
        if (shown && categorized) {
            if (first || category != previous || previousFolder != folder) {
                closeGroup();
                heading = category.isEmpty() ? tr("No category") : category;
                groupStart = item;
                groupCount = 0;
            }
            ++groupCount;
            previous = category;
            first = false;
        }
        if (shown || header) previousFolder = folder;
        if (item->data(playlistrole::GroupHeading).toString() != heading)
            item->setData(playlistrole::GroupHeading, heading);
    }
    closeGroup();
    updateFolderPosition(m_project && !m_showingSingleSource ? m_project->activeIndex() : -1);
    m_list->doItemsLayout();
}

void SourcesPanel::requestCardThumbnail(int row)
{
    // Defer folded or filtered cards until they are shown. Relinking the
    // same clip to a different path should request a fresh picture.
    if (!m_project || m_showingSingleSource || m_reorderPending || row >= m_project->entries().size()) return;
    const auto& entry = m_project->entries().at(row);
    if (entry.availability != project::SourceAvailability::Ready || !entry.source
        || entry.id != m_list->item(row)->data(Qt::UserRole).toUuid()) return;
    const QString key = entry.id.toString() + entry.source->filePath();
    if (m_thumbnailsRequested.contains(key)) return;
    m_thumbnailsRequested.insert(key);
    emit thumbnailWanted(entry.id);
}

void SourcesPanel::updateCounts(QListWidgetItem* item, const project::SourceEntry& entry)
{
    int notes = 0;
    int drawn = 0;
    for (const annotation::FrameAnnotation& frame : entry.annotations.frames()) {
        notes += int(frame.notes.size());
        if (frame.hasDrawings()) ++drawn;
    }
    item->setData(playlistrole::NoteCount, notes);
    item->setData(playlistrole::DrawnFrames, drawn);
}

void SourcesPanel::updateCounts(const QUuid& sourceId)
{
    if (m_showingSingleSource || m_project == nullptr) return;
    const int index = m_project->indexForId(sourceId);
    if (index < 0 || index >= m_list->count()) return;
    QListWidgetItem* item = m_list->item(index);
    if (item->data(Qt::UserRole).toUuid() != sourceId) return;
    updateCounts(item, m_project->entries().at(index));
}

void SourcesPanel::setThumbnail(const QUuid& sourceId, const QImage& image)
{
    if (image.isNull()) m_thumbnails.remove(sourceId);
    else m_thumbnails.insert(sourceId, image);
    for (int row = 0; row < m_list->count(); ++row) {
        QListWidgetItem* item = m_list->item(row);
        if (item->data(Qt::UserRole).toUuid() == sourceId) item->setData(playlistrole::Thumbnail, image);
    }
}

} // namespace atk::ui
