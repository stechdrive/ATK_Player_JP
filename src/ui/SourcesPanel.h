#pragma once

#include <QHash>
#include <QImage>
#include <QSet>
#include <QUuid>
#include <QWidget>
#include <optional>

class QComboBox;
class QListWidget;
class QListWidgetItem;
class QLabel;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace atk::project { class Project; struct SourceEntry; }

namespace atk::ui {

/// Project playlist panel: one card per clip with a thumbnail, its details and
/// note/drawing counts (see PlaylistCardDelegate). Selection is independent
/// of playback. Enter opens the current row, double-click opens and plays.
///
/// It never decodes: it asks for thumbnails with thumbnailWanted() and shows
/// what the owner hands back through setThumbnail().
class SourcesPanel : public QWidget {
    Q_OBJECT

public:
    explicit SourcesPanel(QWidget* parent = nullptr);
    ~SourcesPanel() override;

    /// Observes a project; not owned. Passing nullptr detaches.
    void setProject(project::Project* project);

    /// Shows the single currently-loaded clip.
    ///
    /// M1 plays one source at a time, so this replaces whatever was listed
    /// rather than appending. Playlists arrive in M3.
    void setCurrentMedia(const QString& fileName, const QString& description);

    /// Returns to the empty state.
    void clearCurrentMedia();
    void refreshSequence();
    enum class DropTarget { None, Clips, Roll };
    /// On the panel the two destinations are explicit. Elsewhere use the active view.
    DropTarget mediaDropTarget(const QPoint& windowPosition) const;
    bool showingDropTarget() const { return m_dropTarget != DropTarget::None; }
    void showDropTarget(DropTarget target);
    /// Folding changes visibility only. Folder playback is explicit and
    /// independent of which folders are expanded.
    void resetFolders();
    void setPlaybackFolder(const QString& folder);
    const QString& playbackFolder() const { return m_playbackFolder; }
    /// Only for single-clip commands. The current item may be deselected.
    int selectedIndex() const;
    QSet<QUuid> selectedSourceIds() const;
    void restoreSelection(const QSet<QUuid>& ids, const QUuid& current);
    void moveSelected(int direction);

    /// Shows the picture for a clip; a null image clears it.
    void setThumbnail(const QUuid& sourceId, const QImage& image);
    QImage thumbnail(const QUuid& sourceId) const { return m_thumbnails.value(sourceId); }
    QListWidget* list() const { return m_list; }
    /// Shows only the clips in `category` (an empty name: clips with none),
    /// or every clip with a null string. Clips keep their place in the order.
    void setCategoryFilter(const QString& category);
    QString categoryFilter() const { return m_categoryFilter; }
    /// True when the filter shows clips in `category`.
    bool showsCategory(const QString& category) const
    {
        return m_categoryFilter.isNull() || category == m_categoryFilter;
    }
    QComboBox* categoryFilterBox() const { return m_filterBox; }

    /// Wide enough for a thumbnail card and a readable name. The dock starts
    /// at this width; a saved layout keeps whatever width the user chose.
    QSize sizeHint() const override { return QSize(300, QWidget::sizeHint().height()); }

signals:
    void sequenceRequested(bool play);
    void playFolderRequested(const QString& folder);
    /// Enter or "Activate" from the context menu.
    void sourceActivated(int playlistIndex);
    void sourcePlayRequested(int playlistIndex);
    void addMediaRequested();
    void addFolderRequested(bool recursive);
    void removeRequested();
    void reorderRequested(const QVector<QUuid>& order);
    /// The Arrange button: bulk reorder, sort and categories.
    void arrangeRequested();
    /// File a clip under a category (empty for none) from the context menu.
    void categoryRequested(int playlistIndex, const QString& category);
    void relinkRequested(int playlistIndex);
    /// Change the playback rate of an image sequence or still.
    void frameRateRequested(int playlistIndex);
    void clipLeaderRequested(const QSet<QUuid>& ids, std::optional<int> frames);
    void displayedFrameStartRequested(const QUuid& id);
    /// A readable clip needs a thumbnail. Asked once per clip and file path.
    void thumbnailWanted(const QUuid& sourceId);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QVector<QUuid> visibleOrder() const;
    void requestOrder(const QVector<QUuid>& visible);
    void refresh();
    void updateCounts(QListWidgetItem* item, const project::SourceEntry& entry);
    void updateCounts(const QUuid& sourceId);
    /// Hides the clips the filter leaves out and puts a heading above each
    /// run of clips in one category, when the playlist uses categories.
    void applyCategoryLayout();
    void requestCardThumbnail(int row);
    void refreshFilterChoices();
    void setupFolderControls(QVBoxLayout* layout);
    void updateFolders();
    void updateFolderLabel();
    void updateFolderPosition(int index);
    void toggleFolder(const QString& folder);
    bool handleFolderEvent(QEvent* event);
    bool onFolderHeader(const QListWidgetItem* item, QPoint point) const;
    void showFolderMenu(const QString& folder, const QPoint& globalPosition);
    QHash<QString, QString> m_folderTitles;
    QSet<QString> m_collapsed;
    QString m_playbackFolder;
    QToolButton* m_foldAll = nullptr;
    QWidget* m_scopeRow = nullptr;
    QLabel* m_scopeLabel = nullptr;
    QString m_pressedFolder;
    bool m_pressedPlay = false;

    project::Project* m_project = nullptr;
    /// Set while a single M1 source is loaded; overrides the project listing.
    bool m_showingSingleSource = false;
    QListWidget* m_list = nullptr;
    QPushButton* m_sequenceRow = nullptr;
    QLabel* m_clipHeading = nullptr;
    DropTarget m_dropTarget = DropTarget::None;
    QLabel* m_emptyHint = nullptr;
    QLabel* m_dropHint = nullptr;
    QHash<QUuid, QImage> m_thumbnails;
    /// Source id + path already asked for, so a refresh does not ask again but
    /// a relinked clip does.
    QSet<QString> m_thumbnailsRequested;
    bool m_reorderPending = false;
    bool m_waitingForDropRelease = false;
    QWidget* m_filterRow = nullptr;
    QComboBox* m_filterBox = nullptr;
    /// Null: all clips. Empty: clips with no category. Otherwise a category.
    QString m_categoryFilter;
};

} // namespace atk::ui
