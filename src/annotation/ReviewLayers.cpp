#include "annotation/ReviewLayers.h"

#include <algorithm>
#include <utility>

namespace atk::annotation {

void countAuthors(AuthorCounts& counts, const SourceAnnotations& source)
{
    for (const auto& frame : source.frames()) {
        for (const auto& note : frame.notes) ++counts[note.author].notes;
        for (const auto& item : frame.items) ++counts[item.author].drawings;
    }
}

SourceAnnotations filterAuthors(const SourceAnnotations& source, const AuthorFilter& filter)
{
    if (filter.all()) return source;
    SourceAnnotations filtered;
    const auto excluded = [&](const auto& entry) { return !filter.accepts(entry.author); };
    for (auto frame : source.frames()) {
        frame.items.removeIf(excluded);
        frame.notes.removeIf(excluded);
        if (!frame.isEmpty()) filtered.setFrame(std::move(frame));
    }
    return filtered;
}

int64_t DisplayAnnotations::originOf(quint64 itemId) const
{
    for (const auto& item : frame.items)
        if (item.id == itemId) return origins.value(item.author, frame.frame);
    return -1;
}

void AnnotationView::reset(const SourceAnnotations& source, const AuthorFilter& filter)
{
    m_visible = filterAuthors(source, filter);
    m_drawings.clear();
    for (const auto& frame : m_visible.frames()) {
        for (const auto& item : frame.items) {
            auto& frames = m_drawings[item.author];
            if (frames.isEmpty() || frames.last() != frame.frame) frames.append(frame.frame);
        }
    }
}

DisplayAnnotations AnnotationView::at(int64_t frame, bool hold) const
{
    DisplayAnnotations shown{m_visible.frame(frame), {}};
    if (frame < 0) return shown;
    if (!hold) {
        for (const auto& item : std::as_const(shown.frame.items)) shown.origins.insert(item.author, frame);
        return shown;
    }
    // Paint older holds underneath later drawings and preserve the original
    // stacking order for authors who drew on the same source frame.
    QSet<int64_t> distinct;
    for (auto it = m_drawings.cbegin(); it != m_drawings.cend(); ++it) {
        const auto end = std::upper_bound(it->cbegin(), it->cend(), frame);
        if (end == it->cbegin()) continue;
        const auto source = *std::prev(end);
        shown.origins.insert(it.key(), source);
        distinct.insert(source);
    }
    if (distinct.isEmpty() || (distinct.size() == 1 && distinct.contains(frame))) return shown;
    auto times = distinct.values();
    std::sort(times.begin(), times.end());
    shown.frame.items.clear();
    for (auto time : times)
        for (const auto& item : m_visible.find(time)->items)
            if (shown.origins.value(item.author, -1) == time) shown.frame.items.append(item);
    return shown;
}

} // namespace atk::annotation
