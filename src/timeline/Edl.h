#pragma once

#include "media/MediaMetadata.h"
#include "timeline/FootageMarkers.h"
#include <QCoreApplication>
#include <QStringList>

namespace atk::timeline {

/// All times in a parsed event are absolute, non-drop timecode frame numbers.
/// Source and record OUT are exclusive. The origin is applied only in plan().
struct EdlEvent {
    int track = 0;
    QString clip;
    QString label;
    qint64 in = 0;
    qint64 out = 0;
    qint64 sourceIn = 0;
    qint64 sourceOut = 0;
    qint64 sourceLength = 0;
    int dissolve = 0; // Incoming overlap including both source handles.
    int wipe = 0;     // Zero for a blend, negative for a reversed SMPTE pattern.
    bool title = false;
    bool filler = false;
    bool retimed = false;
    bool composite = false;
    friend bool operator==(const EdlEvent&, const EdlEvent&) = default;
};

/// One continuous, unretimed audio placement. Independent of picture
/// events and optional, even when the picture edit is fully usable.
struct EdlAudio {
    QString clip;
    qint64 sourceIn = 0;
    qint64 in = 0;
    qint64 out = 0;
    bool operator==(const EdlAudio&) const = default;
};

struct EdlRow {
    enum Category {
        Trim = 1, Reuse = 2, Transition = 4, Upper = 8, Off = 16, Manual = 32
    };
    qint64 frame = 0;
    int track = 0;
    QString clip;
    QString label;
    std::optional<qint64> number;
    QStringList notes;
    bool warning = false;
    int categories = 0;
};

struct EdlPlan {
    FootageMarkers markers;
    QVector<EdlRow> rows;
    int cuts = 0;
    int placements = 0;
    int trimmed = 0;
    int dissolves = 0;
    int fades = 0;
    int replacements = 0;
    int titles = 0;
    int silentRanges = 0;
    int preserved = 0;
    int outside = 0;
    int warnings = 0;
};

/// Read the selected tracks once. Rebuilding the preview never reads the
/// media, mutates the project, or allocates a table the length of the movie.
class Edl {
    Q_DECLARE_TR_FUNCTIONS(Edl)
public:
    static Edl read(const QStringList& paths, media::FrameRate rate, bool acceptWipes = false);
    const QString& error() const { return m_error; }
    const QStringList& files() const { return m_files; }
    const QVector<EdlEvent>& events() const { return m_events; }
    const std::optional<EdlAudio>& audio() const { return m_audio; }
    qint64 firstCut() const;
    EdlPlan plan(qint64 origin, qint64 frameCount, int board, bool oneBased,
                 const FootageMarkers& existing) const;

private:
    bool parseTrack(const QString& text, int track, const QString& name, media::FrameRate rate, bool acceptWipes);
    QString m_error;
    QStringList m_files;
    QVector<EdlEvent> m_events;
    std::optional<EdlAudio> m_audio;
    bool m_multipleAudio = false;
};

} // namespace atk::timeline
