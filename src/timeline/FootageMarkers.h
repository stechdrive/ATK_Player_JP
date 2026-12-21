#pragma once

#include <QString>
#include <QVector>
#include <optional>

namespace atk::timeline {

/// Outgoing picture during the first frames of an incoming dissolve.
struct FootageOverlap {
    qint64 frames = 0;
    qint64 number = 1;
    QString label;
    friend bool operator==(const FootageOverlap&, const FootageOverlap&) = default;
};

/// A boundary in decoded presentation order. The number is the literal count
/// requested at this picture, independent of the viewer's default offset.
struct FootageMarker {
    qint64 frame = -1;
    qint64 number = 1;
    QString label;
    bool imported = false; ///< Only unchanged EDL boundaries may be replaced on reimport.
    bool silent = false;   ///< Hold the counter off until the next boundary.
    std::optional<FootageOverlap> outgoing = std::nullopt;
    std::optional<qint64> movedFrom = std::nullopt; ///< Suppress a moved EDL boundary on reimport.

    // Integers editable without rounding in both the JSON and the spin box.
    static constexpr qint64 kMaxNumber = 9'007'199'254'740'991LL;
    static constexpr int kMaxLabelLength = 64;
    bool isValid() const;
    friend bool operator==(const FootageMarker&, const FootageMarker&) = default;
};

/// One source's ordered, non-overlapping counter intervals. Each runs up to
/// (but not including) the next marker. Lookups do not depend on seek direction.
class FootageMarkers {
public:
    const QVector<FootageMarker>& items() const { return m_items; }
    bool isEmpty() const { return m_items.isEmpty(); }
    const FootageMarker* at(qint64 frame) const;
    const FootageMarker* active(qint64 frame) const;
    const FootageMarker* previous(qint64 frame) const;
    const FootageMarker* next(qint64 frame) const;

    /// Insert, remove, update or move one marker atomically. A stale source
    /// marker or occupied destination cannot overwrite another edit.
    bool change(const std::optional<FootageMarker>& before, const std::optional<FootageMarker>& after);
    void trimTo(qint64 lastFrame);
    friend bool operator==(const FootageMarkers&, const FootageMarkers&) = default;

private:
    qsizetype lowerBound(qint64 frame) const;
    QVector<FootageMarker> m_items;
};

} // namespace atk::timeline
