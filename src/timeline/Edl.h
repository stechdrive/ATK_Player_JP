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
    int dissolve = 0;
    bool title = false;
    bool filler = false;
    bool retimed = false;
    bool composite = false;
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
    static Edl read(const QStringList& paths, media::FrameRate rate);
    const QString& error() const { return m_error; }
    const QStringList& files() const { return m_files; }
    const QVector<EdlEvent>& events() const { return m_events; }
    qint64 firstCut() const;
    EdlPlan plan(qint64 origin, qint64 frameCount, int board, bool oneBased,
                 const FootageMarkers& existing) const;

private:
    bool parseTrack(const QString& text, int track, const QString& name, media::FrameRate rate);
    QString m_error;
    QStringList m_files;
    QVector<EdlEvent> m_events;
};

} // namespace atk::timeline
