#pragma once

#include "timeline/Edl.h"
#include <QMap>

namespace atk::timeline {

// All positions below are zero based and OUT is exclusive. Source positions
// include the board. The record clock never jumps when the picture does.
struct EditSpan {
    qint64 source = 0;
    qint64 length = 0;
    qint64 offset = 0;
    bool operator==(const EditSpan&) const = default;
};

struct EditPath {
    QVector<EditSpan> spans;

    qint64 length() const;
    const EditSpan* spanAt(qint64 offset) const;
    qint64 sourceAt(qint64 offset) const;
    // A frame can occur more than once. Keep its occurrence when resuming.
    qint64 offsetOf(qint64 source, qint64 preferred = -1) const;
    bool validFor(qint64 first, qint64 end) const;
    QString label(int board) const;
    bool operator==(const EditPath&) const = default;
};

// Timings of previously selected sources, on the same record clock.
struct AudioPlacement {
    qint64 start = 0;
    int offset48k = 0;
    bool operator==(const AudioPlacement&) const = default;
};
using AudioPlacements = QMap<QString, AudioPlacement>;

struct EditOccurrence {
    qint64 in = 0;
    qint64 out = 0;
    qint64 underlyingOut = 0; // Same record IN, uninterrupted cut on a lower track.
    EditPath original;
    qint64 skipped = 0;
    bool repeated = false;
    bool retimed = false;
    bool transition = false;
    bool layered = false;
    bool mixed = false;
    bool unusualSource = false;
};

struct EditChoice {
    enum Kind { OriginalHead, Head, Tail, Offline, Underlying };
    Kind kind = Head;
    EditPath path;
};

struct EditMatch {
    QString cut;
    QVector<EditOccurrence> occurrences;
    QVector<EditChoice> choices;
    QStringList notes;
    QString error;
    int selected = -1;
    bool needsReview = false;
    qint64 body = 0;

    const EditOccurrence* occurrence() const;
    EditPath continuous(qint64 first, int board) const;
};

/// Ephemeral review data only. No playlist edits, media mutations or export ranges.
class EditReview {
    Q_DECLARE_TR_FUNCTIONS(EditReview)
public:
    static EditReview read(const QStringList& paths, media::FrameRate rate);
    const QString& error() const { return m_error; }
    static EditReview fromEvents(const QVector<EdlEvent>& events, media::FrameRate rate,
                                 const std::optional<EdlAudio>& audio = {});
    const std::optional<EdlAudio>& audio() const { return m_audio; }
    static QString shotKey(const QString& name);
    const QVector<EdlEvent>& events() const { return m_events; }
    const QMap<QString, QVector<EditOccurrence>>& shots() const { return m_index; }
    int count() const { return m_occurrences; }
    media::FrameRate rate() const { return m_rate; }
    static bool sameShot(const QString& a, const QString& b);
    EditMatch match(const media::MediaMetadata& movie, int board, int tail,
                    int occurrence = -1) const;
    EditPath companionPath(const media::MediaMetadata& a, const media::MediaMetadata& b,
                           const EditMatch& primary, const EditPath& selected, int board, int tail) const;

private:
    QVector<EdlEvent> m_events;
    std::optional<EdlAudio> m_audio;
    QMap<QString, QVector<EditOccurrence>> m_index;
    QString m_error;
    int m_occurrences = 0;
    media::FrameRate m_rate;
};

} // namespace atk::timeline
