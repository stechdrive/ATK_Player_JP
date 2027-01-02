#pragma once

#include "timeline/Bookmark.h"
#include "timeline/EditReview.h"
#include "timeline/PlaybackRange.h"

#include <QHash>
#include <QSet>
#include <QUuid>

namespace atk::timeline {

/// One immutable version of a shot in the playlist. The id, not its name
/// or playlist position, binds review notes and an edit to a particular take.
struct SequenceTake {
    QUuid id;
    QString name;
    QString roll;
    qint64 frames = 0;
    media::FrameRate rate;
    media::MovieStamp stamp;
    bool variableRate = false;
    int batch = 0;

    media::MediaMetadata metadata() const;
};

struct SequenceCut {
    QString key;
    int occurrence = 0;
    qint64 in = 0, out = 0; // Record TC, OUT exclusive, including dissolve handles.
    QUuid source;
    QUuid previous;
    EditPath path;
    bool locked = false;
    int lastChange = 0;
    bool check = false;
    qint64 firstVisible = -1; // Sequence-relative. A completely covered lower shot has no stop.

    QString label() const { return key.section(QLatin1Char('/'), -1); }
};

struct SequenceEvent {
    EdlEvent edit;
    int cut = -1;
    enum Kind { Picture, Black, White, Reference } kind = Reference;
    Kind fadeFrom = Reference; // A replacement can cover a lower fade from a solid.
};

/// A sequence occupies one pinned row outside the source list. It contains
/// no open media and can be copied cheaply into a decoder-thread snapshot.
class ReviewSequence {
    Q_DECLARE_TR_FUNCTIONS(ReviewSequence)
public:
    QString name;
    QStringList edls;
    QString mix, reference;
    AudioPlacements otherAudio;
    qint64 mixStart = 0, referenceStart = 0;
    int offset48k = 0;
    int board = 8, tail = 0;
    int batch = 0;
    qint64 position = 0;
    PlaybackRange range;
    QVector<Bookmark> bookmarks;
    bool active = false;

    EditReview index;
    QVector<SequenceCut> cuts;
    QVector<int> visibleCuts;
    QMap<int, QVector<SequenceEvent>> tracks;
    QHash<QUuid, SequenceTake> takes;
    qint64 first = 0, end = 0;
    qint64 length() const { return end - first; }
    media::FrameRate rate() const { return index.rate(); }
    bool build(const EditReview& review);
    bool canKeepAssignments(const EditReview& review, int slate, int trimTail) const;
    int visibleEvent(const QVector<SequenceEvent>& track, qint64 record) const;
    int cutAt(qint64 frame) const;
    int adjacent(int direction, qint64 frame, bool latest) const;
    EditMatch match(int cut, const QUuid& id) const;
    /// A playlist take can be used at several record TCs. An empty path
    /// asks the normal edit matcher to choose a trim for this version.
    struct PlaylistMatch {
        int occurrence = -1;
        QHash<int, EditPath> paths;
    };
    PlaylistMatch playlistMatch(const QUuid& id, const media::MediaMetadata& movie) const;
    bool assign(int cut, const QUuid& id, const EditPath& path, bool pin);
    // Undo changes only to the affected occurrences. Never replace the
    // current mix, bookmarks, position or a later manual take decision.
    struct TakeChange {
        int row;
        SequenceCut before, after;
    };
    QUuid editId; // in-memory identity, renewed when the edit is rebuilt
    QVector<TakeChange> takeChanges(const QVector<SequenceCut>& before) const;
    int replayTakes(const QVector<TakeChange>& changes, bool forward);
    void forget(const QSet<QUuid>& ids);
    int assignedCount() const;
    static QString takeTag(const QString& name);
    static bool acceptsReference(const media::MediaMetadata& movie, media::FrameRate rate);

    // Only named shots that reach the screen require a reference picture.
    // All intervals are in record frames, with OUT exclusive.
    struct PictureSpan {
        int cut;
        qint64 in, out;
    };
    struct Coverage {
        qint64 end = -1;
        bool overlaps = false;
        int affected = 0;
        QVector<PictureSpan> gaps;
    };
    Coverage referenceCoverage(qint64 start, qint64 frames) const;

    /// Evaluates a complete drop before applying changes. A tie must never
    /// be resolved by filesystem enumeration order.
    struct Result {
        int added = 0, changed = 0, kept = 0;
        QVector<int> check, applied, retained;
        QHash<int, QString> reasons; // Only for the import report, never saved into a project.
    };
    Result addRoll(const QVector<SequenceTake>& incoming);

private:
    void updateVisibleCuts();
    QVector<PictureSpan> m_pictureSpans;
};

} // namespace atk::timeline
