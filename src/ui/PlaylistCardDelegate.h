#pragma once

#include <QStyledItemDelegate>

namespace atk::ui {

/// Item data the playlist card reads. Qt::DisplayRole is the clip's name and
/// Qt::UserRole its source id, as before.
namespace playlistrole {
enum : int {
    Order = Qt::UserRole + 1, ///< 1-based position, as shown
    ShotLabel,               ///< Cut and take, for a name too long to fit
    Subtitle,                 ///< resolution, rate and length, or the clip's state
    Thumbnail,                ///< QImage; empty until the thumbnail arrives
    Active,                   ///< bool: the clip loaded in the viewer
    NoteCount,                ///< int: notes written on the clip
    DrawnFrames,              ///< int: frames with drawings
    Unavailable,              ///< bool: missing or unreadable
    FrameCount,               ///< qint64: frames in the clip; 0 when unknown
    Status,                   ///< int (project::ClipStatus)
    Category,                 ///< QString: the clip's category; empty for none
    GroupHeading,             ///< QString: heading drawn above this card; empty for none
    GroupCount,               ///< int: clips under that heading
    Folder,                   ///< QString: imported folder, independent of category
    FolderHeading,            ///< QString: visible header above this card
    FolderCount,              ///< int: clips matching the category in this folder
    FolderCollapsed,          ///< bool: show the folder header alone
    FolderPlaying,            ///< bool: playback limited to this folder
    FolderPosition,           ///< int: current clip in a folded folder, or zero
};
} // namespace playlistrole

/// Paints one playlist entry as a card: a numbered gutter, a 16:9 thumbnail
/// with the frame count over it, the name, a details line, and small badges
/// for notes and drawn frames. The loaded clip's gutter takes the accent
/// colour, like SyncSketch; the selected card gets the selection fill.
/// Colours come from the theme.
class PlaylistCardDelegate final : public QStyledItemDelegate {
    Q_OBJECT

public:
    using QStyledItemDelegate::QStyledItemDelegate;

    static constexpr int kCardHeight = 74;
    /// Extra height of a card that starts a category group, for its heading.
    static constexpr int kHeadingHeight = 24;
    static constexpr int kFolderHeight = 36;
    static QRect folderPlayRect(const QRect& itemRect);

    /// Width of the numbered gutter for `font`: room for three digits.
    static int numberGutterWidth(const QFont& font);

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

} // namespace atk::ui
