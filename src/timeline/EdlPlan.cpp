#include "timeline/Edl.h"

#include <QMap>
#include <QSet>
#include <algorithm>

namespace atk::timeline {
namespace {

struct Span {
    const EdlEvent* picture = nullptr;
    const EdlEvent* outgoing = nullptr;
};

bool countable(const EdlEvent* item)
{
    return item && !item->label.isEmpty() && !item->retimed;
}

} // namespace

EdlPlan Edl::plan(qint64 origin, qint64 frameCount, int board, bool oneBased,
                  const FootageMarkers& existing) const
{
    EdlPlan result;
    if (!m_error.isEmpty() || frameCount < 1 || frameCount > FootageMarker::kMaxNumber
        || origin < -FootageMarker::kMaxNumber || origin > FootageMarker::kMaxNumber
        || board < 0 || m_events.isEmpty()) return result;

    const auto end = origin + frameCount;
    const auto initial = oneBased ? 1 : 0;
    const auto number = [=](const EdlEvent* item, qint64 position) {
        return item->sourceIn + (position - item->in) - board + initial;
    };

    // Each track has at most one span at any instant. At a cut a new start
    // replaces the preceding end on the same track. Clip to the guide only
    // after resolving the outgoing handle, which can begin before frame 0.
    QMap<qint64, QMap<int, Span>> changes;
    changes[origin];
    const auto setSpan = [&](qint64 start, qint64 stop, const EdlEvent& event, const EdlEvent* tail = nullptr) {
        if (start >= stop || stop <= origin || start >= end) return;
        changes[std::max(origin, start)][event.track] = {&event, tail};
        if (stop < end) changes[stop][event.track] = {};
    };

    const EdlEvent* previous = nullptr;
    QSet<const EdlEvent*> fadeIns;
    const int base = m_events.first().track;
    for (const auto& item : m_events) {
        const auto* before = previous && previous->track == item.track && previous->out == item.in
            ? previous : nullptr;
        previous = &item;
        if (item.out <= origin || item.in >= end) {
            ++result.outside;
            continue;
        }
        const auto frame = std::max(origin, item.in) - origin;
        EdlRow row{frame, item.track, item.clip, item.label, {}, {}};
        if (item.title) {
            ++result.titles;
            row.categories |= EdlRow::Upper;
            row.notes << tr("Title · keep underlying count");
            result.rows.append(row);
            continue;
        }
        if (item.label.isEmpty() && !item.filler) {
            row.warning = true;
            row.notes << (item.track == base ? tr("Unknown clip · no counter") : tr("Unknown layer · keep underlying count"));
            result.rows.append(row);
            if (item.track != base) continue;
        } else if (!item.label.isEmpty() && item.retimed) {
            row.warning = true;
            row.notes << tr("Speed change · no counter");
            result.rows.append(row);
        }
        if (item.dissolve && item.in + item.dissolve > origin) {
            row.categories |= EdlRow::Transition;
            if (!before) {
                row.warning = true;
                row.notes << tr("Missing outgoing clip");
                result.rows.append(row);
            } else if (countable(before) && countable(&item)) {
                ++result.dissolves;
                setSpan(item.in, item.out, item, before);
                continue;
            } else {
                ++result.fades;
                if (countable(&item)) {
                    fadeIns.insert(&item);
                } else {
                    row.notes << tr("Fade · %1 frames").arg(item.dissolve);
                    result.rows.append(row);
                }
                if (countable(before)) {
                    // Dissolve to white or black: the last picture is still
                    // visible for the whole transition, then the counter stops.
                    const auto until = item.in + item.dissolve;
                    setSpan(item.in, until, *before);
                    setSpan(until, item.out, item);
                    continue;
                }
            }
        }
        setSpan(item.in, item.out, item);
    }

    // Resolve only at edit boundaries. Unrelated lower-track edits cannot
    // split an upper shot. Returning from a partial cover resumes its source IN.
    QMap<int, Span> active;
    QMap<qint64, EdlRow> boundaries;
    QSet<QString> labels;
    const EdlEvent* last = nullptr;
    bool started = false;
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const auto position = it.key();
        const auto frame = position - origin;
        const auto& changesHere = it.value();
        for (auto change = changesHere.cbegin(); change != changesHere.cend(); ++change) {
            if (change->picture) active.insert(change.key(), change.value());
            else active.remove(change.key());
        }
        const auto visible = active.isEmpty() ? Span{} : active.last();
        const auto* item = visible.picture;
        const auto* picture = countable(item) ? item : nullptr;
        if (started && last == picture) continue;
        const auto* preceding = last;
        started = true;
        last = picture;
        FootageMarker marker{frame, initial, {}, true};
        EdlRow row;
        row.frame = frame;
        if (item) {
            row.track = item->track;
            row.clip = item->clip;
        }
        if (!picture) {
            marker.silent = true;
            row.categories |= EdlRow::Off;
            ++result.silentRanges;
            row.notes << tr("Counter off");
        } else {
            marker.label = row.label = picture->label;
            marker.number = number(picture, position);
            ++result.placements;
            if (labels.contains(row.label)) {
                row.categories |= EdlRow::Reuse;
                const bool consecutive = preceding && preceding->label == picture->label && preceding->out == position;
                if (consecutive && picture->sourceIn > preceding->sourceOut)
                    row.notes << tr("Skipped %1 frames").arg(picture->sourceIn - preceding->sourceOut);
                else
                    row.notes << tr("Repeated cut");
            } else {
                labels.insert(row.label);
                if (picture->sourceIn > board) {
                    ++result.trimmed;
                    row.categories |= EdlRow::Trim;
                    row.notes << tr("Head trim +%1").arg(picture->sourceIn - board);
                }
            }
            if (position > picture->in) row.notes << tr("Resumes +%1").arg(position - picture->in);
            if (picture->sourceIn < board || (picture->sourceLength && picture->sourceOut > picture->sourceLength)) {
                row.warning = true;
                row.notes << tr("Check source IN and slate length");
            }
            if (active.size() > 1) {
                ++result.replacements;
                row.categories |= EdlRow::Upper;
                row.notes << tr("Upper track");
            }
            const auto remaining = picture->in + picture->dissolve - position;
            if (fadeIns.contains(picture) && remaining > 0) {
                row.categories |= EdlRow::Transition;
                row.notes << tr("Fade · %1 frames").arg(remaining);
            }
            if (visible.outgoing && remaining > 0) {
                row.categories |= EdlRow::Transition;
                const auto* from = visible.outgoing;
                marker.outgoing = FootageOverlap{std::min(remaining, end - position), number(from, position), from->label};
                row.notes << tr("Dissolve from %1 · %2 frames").arg(from->label).arg(marker.outgoing->frames);
                if (from->sourceLength && from->sourceOut + picture->dissolve > from->sourceLength) {
                    row.warning = true;
                    row.notes << tr("Check outgoing length");
                }
            }
        }
        result.markers.change(std::nullopt, marker);
        boundaries.insert(frame, row);
    }
    result.cuts = static_cast<int>(labels.size());

    // A hand edit always wins, including when its original imported boundary
    // was dragged to a different frame. The dialog previews this exact merge.
    for (const auto& manual : existing.items()) {
        if (manual.imported) continue;
        if (manual.movedFrom) {
            const auto* prior = result.markers.at(*manual.movedFrom);
            if (prior && prior->imported) {
                result.markers.change(*prior, std::nullopt);
                boundaries.remove(*manual.movedFrom);
            }
        }
        const auto* at = result.markers.at(manual.frame);
        result.markers.change(at ? std::optional(*at) : std::nullopt, manual);
        ++result.preserved;
        EdlRow row{manual.frame, 0, {}, manual.label, {}, {tr("Manual marker kept")}};
        row.categories |= EdlRow::Manual;
        boundaries.insert(manual.frame, row);
    }
    // Titles and fades may have no boundary of their own. Report the
    // resolved counter at that position, including protected corrections.
    result.rows.append(boundaries.values());
    for (auto& row : result.rows) {
        const auto* activeMarker = result.markers.active(row.frame);
        if (activeMarker && !activeMarker->silent) {
            row.label = activeMarker->label;
            row.number = activeMarker->number + (row.frame - activeMarker->frame);
        } else {
            row.label.clear();
        }
    }
    std::stable_sort(result.rows.begin(), result.rows.end(),
                     [](const auto& left, const auto& right) { return left.frame < right.frame; });
    result.warnings = static_cast<int>(std::count_if(result.rows.cbegin(), result.rows.cend(),
                                                     [](const auto& row) { return row.warning; }));
    return result;
}

} // namespace atk::timeline
