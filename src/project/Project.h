#pragma once

#include "annotation/AnnotationTypes.h"
#include "export/ExportBurnIns.h"
#include "media/MediaSource.h"
#include "timeline/Bookmark.h"
#include "timeline/FootageMarkers.h"
#include "timeline/PlaybackRange.h"
#include "timeline/ReviewSequence.h"

#include <QHash>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <QVector>

#include <memory>
#include <optional>

namespace atk::review { struct SequenceImport; }

namespace atk::project {

struct RelinkTarget;
struct ReviewMergeChange;
using ClipLeaders = QHash<QUuid, std::optional<int>>;

enum class SourceAvailability { Unknown, Probing, Ready, Missing, Error };

/// Where a clip stands in the review. Saved with the project; a project with
/// any status other than NotReviewed is written as version 3, so older builds
/// refuse it rather than drop the statuses.
enum class ClipStatus { NotReviewed, InReview, NeedsChanges, Approved };

/// Stable keys used in the project file ("notReviewed", "inReview", ...).
QString clipStatusKey(ClipStatus status);
/// The status for a key; NotReviewed for an empty or unknown one.
ClipStatus clipStatusFromKey(const QString& key);

/// Note IDs are unique within a clip. Also keep the creation time so a
/// deleted note's reused ID cannot retarget an undo.
struct NoteAuthorTargets {
    QHash<QUuid, QHash<quint64, qint64>> notesByClip;
    QHash<QUuid, QHash<quint64, QUuid>> drawingsByClip;
    qsizetype drawingCount() const;
    qsizetype count() const;
};

/// Per-source review state. Bookmarks and the in/out range belong to the source
/// they were made against, not to the application, so switching between two
/// sources in a playlist restores each one's own notes.
struct SourceEntry {
    QUuid id = QUuid::createUuid();
    std::shared_ptr<media::MediaSource> source;
    QString displayName;
    QString storedPath;
    bool missing = false;
    /// Merged without local media or disconnected after an external change.
    /// Do not trust the path on future opens until explicitly relinked.
    bool reviewOffline = false;
    SourceAvailability availability = SourceAvailability::Unknown;
    QString availabilityError;
    quint64 probeToken = 0;
    timeline::PlaybackRange playbackRange;
    QVector<timeline::Bookmark> bookmarks;
    timeline::FootageMarkers footageMarkers;
    /// Source frames before the first sheet frame. Zero is an explicit 001
    /// start at frame one. Unset follows the application's counter settings.
    std::optional<int> leaderFrames;
    /// Drawn annotations, keyed by zero-based source frame. Review state like
    /// the bookmarks: saved with the project, trimmed when a relink shortens
    /// the media.
    annotation::SourceAnnotations annotations;
    /// Frames added to the master frame number for this source. Used by A/B
    /// comparison to line up takes with different handles.
    int64_t frameOffset = 0;
    /// Review status, set by the reviewer from the header bar.
    ClipStatus status = ClipStatus::NotReviewed;
    /// The playlist category the clip is filed under, one of the project's
    /// categories(), or empty for none.
    QString category;
    /// Folder supplied on import. This groups clips without moving the files
    /// or using the reviewer's category. Empty for individually added media.
    QString playlistFolder;

    bool isMissing() const { return missing || availability == SourceAvailability::Missing; }

    /// A clip can open before probing finishes. A known missing file stays
    /// unavailable while its link is being checked again.
    bool canOpen() const
    {
        return source && !isMissing() && availability != SourceAvailability::Error;
    }
};

/// Which viewer a source is bound to during A/B comparison.
enum class CompareSlot {
    None,
    A,
    B,
};

/// A review session that can be saved and reopened: the sources, their order,
/// their review state and the comparison layout.
///
/// PHASE 0 STATUS: the model is real; persistence is not. See ProjectSerializer
/// for the planned .atkproj format.
class Project : public QObject {
    Q_OBJECT

public:
    explicit Project(QObject* parent = nullptr);
    ~Project() override;

    const QString& name() const { return m_name; }
    void setName(const QString& name);

    /// Path this project was loaded from or last saved to. Empty when untitled.
    const QString& filePath() const { return m_filePath; }
    void setFilePath(const QString& path);

    /// Folder exports of this project are saved to by default, or empty to
    /// save them beside the project (or the clip). Saved in the project file.
    const QString& exportFolder() const { return m_exportFolder; }
    /// Sets the export folder and marks the project modified.
    void setExportFolder(const QString& folder);

    /// The "Drawings, notes and burn-ins" choices this review was last
    /// exported with, which its next exports start from. Empty until one is
    /// kept; opening another review or clip starts again from the defaults.
    /// Saved in the project file.
    const std::optional<exporter::ExportBurnIns>& exportBurnIns() const { return m_exportBurnIns; }
    /// Keeps (or, with an empty value, forgets) the choices; marks the
    /// project modified when they change.
    void setExportBurnIns(const std::optional<exporter::ExportBurnIns>& burnIns);

    // --- Playlist categories ---------------------------------------------
    /// The category names clips can be filed under, in the order they were
    /// made. Saved in the project file.
    const QStringList& categories() const { return m_categories; }
    /// Replaces the category names (trimmed, blanks and repeats dropped).
    /// Clips filed under a name no longer in the list lose their category.
    void setCategories(const QStringList& categories);
    /// Files one clip under a category (added to categories() when new), or
    /// under none with an empty name. False for an unknown id or no change.
    bool setClipCategory(const QUuid& id, const QString& category);
    /// Puts the playlist in the order of `order`, which must name every clip
    /// once. The loaded clip stays loaded. False, with no change, otherwise.
    bool reorder(const QVector<QUuid>& order);

    /// True when there are unsaved changes.
    bool isModified() const { return m_modified; }
    void setModified(bool modified);

    const timeline::ReviewSequence* sequence() const { return m_sequence ? &*m_sequence : nullptr; }
    timeline::ReviewSequence* sequence() { return m_sequence ? &*m_sequence : nullptr; }
    void setSequence(std::optional<timeline::ReviewSequence> sequence);
    void markSequenceModified();
    timeline::ReviewSequence::Result applySequenceRoll(const review::SequenceImport& roll);
    bool playingSequence() const { return m_sequence && m_sequence->active; }

    /// True when closing the project should offer to save it.
    ///
    /// A saved project asks whenever it is modified. An untitled session asks
    /// only when it holds review work worth keeping -- bookmarks, or a playlist
    /// of more than one source -- so opening and closing a single video to
    /// watch it never prompts.
    bool needsSavePrompt() const;

    // --- Sources / playlist ----------------------------------------------
    const QVector<SourceEntry>& entries() const { return m_entries; }
    QVector<SourceEntry>& mutableEntries() { return m_entries; }
    /// Appends a source and returns its playlist index.
    int addSource(std::shared_ptr<media::MediaSource> source);
    /// Publish a batch in one change. Returns the first new index, or -1.
    int addSources(const QVector<std::shared_ptr<media::MediaSource>>& sources,
                   const QHash<QString, QString>& folders = {});
    void removeSourceAt(int index);
    /// Remove a selection in one change so observers never load a clip
    /// that is about to disappear. Surviving assignments follow their ids.
    struct RemovedSources {
        QVector<std::pair<int, SourceEntry>> rows;
        QUuid edit;
        QHash<QUuid, timeline::SequenceTake> takes;
        QVector<timeline::ReviewSequence::TakeChange> changes;
    };
    RemovedSources removeSources(const QSet<QUuid>& ids);
    bool restoreSources(const RemovedSources& removed);
    void moveSource(int fromIndex, int toIndex);
    void clear();

    /// Index of the entry currently loaded in the main viewer, or -1.
    int activeIndex() const { return m_activeIndex; }
    QUuid currentSourceId() const;
    int indexForId(const QUuid& id) const;
    void setActiveIndex(int index);
    void replace(QString name, QString filePath, QVector<SourceEntry> entries,
                 const QUuid& currentSourceId, QString exportFolder = {},
                 std::optional<exporter::ExportBurnIns> exportBurnIns = {},
                 QStringList categories = {}, QSet<QString> lockedAuthors = {});
    const QSet<QString>& lockedAuthors() const { return m_lockedAuthors; }
    void setLockedAuthors(const QSet<QString>& names);
    bool applyReviewMerge(const ReviewMergeChange& change, bool forward);
    /// Replaces only the media descriptor for an existing stable source.
    /// Bookmarks outside the replacement extent are discarded; the review
    /// range is clamped. A still-image source's hold carries over to the
    /// replacement. Returns false without mutation for invalid input.
    bool relinkSource(const QUuid& id, std::shared_ptr<media::MediaSource> source,
                      int64_t replacementFrameCount);
    /// Recover validated missing files in place. A stale/invalid first row
    /// cancels the batch. Other failures keep the original link and review.
    QSet<QUuid> recoverMissingMedia(const QVector<RelinkTarget>& targets);
    /// Replaces one source's annotations (the editor writes its result back
    /// here), marks the project modified and emits annotationsChanged. Returns
    /// false for an unknown id; no change is made then.
    bool setAnnotations(const QUuid& id, annotation::SourceAnnotations annotations);
    /// Exact stored names (including anonymous), independent of panel filters.
    QMap<QString, NoteAuthorTargets> noteAuthors(bool includeDrawings = false) const;
    /// Apply only to the captured notes, in any clip order. Undo swaps the names.
    bool changeNoteAuthors(const NoteAuthorTargets& targets, const QString& from, const QString& to);
    /// Collect only referenced images. Paste and save enforce the same limits.
    bool collectAnnotationImages(annotation::AnnotationImages& images) const;
    bool changeFootageMarker(const QUuid& id, const std::optional<timeline::FootageMarker>& before,
                             const std::optional<timeline::FootageMarker>& after);
    bool replaceFootageMarkers(const QUuid& id, const timeline::FootageMarkers& before,
                               const timeline::FootageMarkers& after);
    bool replaceClipLeaders(const ClipLeaders& before, const ClipLeaders& after);
    /// Sets one clip's review status, marks the project modified and emits
    /// clipStatusChanged. Returns false for an unknown id or no change.
    bool setClipStatus(const QUuid& id, ClipStatus status);
    /// The name a clip is shown under (the file is not touched). Marks the
    /// project modified and emits entriesChanged. False for an unknown id or
    /// no change.
    bool setDisplayName(const QUuid& id, const QString& name);
    /// Update all references to a verified movie. An empty destination
    /// disconnects the link without discarding any review information.
    void updateMediaLocation(const QString& path, const QByteArray& identity, const QString& destination);
    bool beginProbe(const QUuid& id, const QString& path, quint64 token);
    bool applyProbeResult(const QUuid& id, const QString& path, quint64 token,
                          const media::MediaMetadata& metadata, const QString& error,
                          bool missing);

    // --- A/B comparison ---------------------------------------------------
    /// Playlist index bound to viewer A / B, or -1 when unassigned.
    int compareIndexA() const { return m_compareA; }
    int compareIndexB() const { return m_compareB; }
    void setCompareIndex(CompareSlot slot, int playlistIndex);

signals:
    void nameChanged(const QString& name);
    void modifiedChanged(bool modified);
    void entriesChanged();
    void annotationsChanged(const QUuid& sourceId);
    void authorLocksChanged();
    void footageMarkersChanged(const QUuid& sourceId);
    void clipStatusChanged(const QUuid& sourceId);
    void activeIndexChanged(int index);
    void compareAssignmentChanged();

private:
    bool isValidIndex(int index) const;
    int publishNewSources(int first);
    bool relinkSequenceTake(const QUuid& id, const media::MediaMetadata& file);

    /// What a save would keep that is worth asking about: the videos and
    /// their order, bookmarks, drawings and notes, comparison offsets. Not the
    /// timeline zoom or the frame on screen, which change just by watching.
    struct ReviewContent {
        QString path;
        QVector<timeline::Bookmark> bookmarks;
        timeline::FootageMarkers footageMarkers;
        annotation::SourceAnnotations annotations;
        int64_t frameOffset = 0;
        QString category;
        QString playlistFolder;
        int64_t sequenceReference = -1;
        std::optional<int> leaderFrames;
        bool reviewOffline = false;
        friend bool operator==(const ReviewContent&, const ReviewContent&) = default;
    };
    QVector<ReviewContent> reviewContent() const;

    QString m_name;
    QString m_filePath;
    QString m_exportFolder;
    std::optional<exporter::ExportBurnIns> m_exportBurnIns;
    QStringList m_categories;
    std::optional<timeline::ReviewSequence> m_sequence;
    QVector<SourceEntry> m_entries;
    int m_activeIndex = -1;
    int m_compareA = -1;
    int m_compareB = -1;
    bool m_modified = false;
    bool m_sequenceModified = false;
    /// reviewContent() when the project last matched its file (saved, loaded
    /// or new), so a save prompt only appears when something real changed.
    QVector<ReviewContent> m_savedContent;
    QString m_savedExportFolder;
    std::optional<exporter::ExportBurnIns> m_savedExportBurnIns;
    QStringList m_savedCategories;
    QSet<QString> m_lockedAuthors;
    QSet<QString> m_savedLockedAuthors;
};

} // namespace atk::project
