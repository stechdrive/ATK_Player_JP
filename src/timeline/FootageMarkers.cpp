#include "timeline/FootageMarkers.h"

#include <algorithm>

namespace atk::timeline {

bool FootageMarker::isValid() const
{
    const auto validCount = [](qint64 first, const QString& name) {
        return first >= -kMaxNumber && first <= kMaxNumber && name.size() <= kMaxLabelLength
            && !name.contains(QLatin1Char('\n')) && !name.contains(QLatin1Char('\r'));
    };
    return frame >= 0 && frame <= kMaxNumber && validCount(number, label)
        && (!movedFrom || (!imported && *movedFrom >= 0 && *movedFrom <= kMaxNumber))
        && (!outgoing || (!silent && outgoing->frames > 0 && outgoing->frames <= kMaxNumber
                          && validCount(outgoing->number, outgoing->label)));
}

qsizetype FootageMarkers::lowerBound(qint64 frame) const
{
    return std::lower_bound(m_items.cbegin(), m_items.cend(), frame,
                            [](const FootageMarker& m, qint64 f) { return m.frame < f; }) - m_items.cbegin();
}

const FootageMarker* FootageMarkers::at(qint64 frame) const
{
    const auto i = lowerBound(frame);
    return i < m_items.size() && m_items[i].frame == frame ? &m_items[i] : nullptr;
}

const FootageMarker* FootageMarkers::active(qint64 frame) const
{
    const auto i = lowerBound(frame);
    if (i < m_items.size() && m_items[i].frame == frame) return &m_items[i];
    return i > 0 ? &m_items[i - 1] : nullptr;
}

const FootageMarker* FootageMarkers::previous(qint64 frame) const
{
    const auto i = lowerBound(frame);
    return i > 0 ? &m_items[i - 1] : nullptr;
}

const FootageMarker* FootageMarkers::next(qint64 frame) const
{
    auto i = lowerBound(frame);
    if (i < m_items.size() && m_items[i].frame == frame) ++i;
    return i < m_items.size() ? &m_items[i] : nullptr;
}

bool FootageMarkers::change(const std::optional<FootageMarker>& before, const std::optional<FootageMarker>& after)
{
    if (before == after || (after && !after->isValid())) return false;
    if (before) {
        const auto* original = at(before->frame);
        if (!original || *original != *before) return false;
    }
    if (after && (!before || before->frame != after->frame) && at(after->frame)) return false;
    if (before) m_items.removeAt(lowerBound(before->frame));
    if (after) m_items.insert(lowerBound(after->frame), *after);
    return true;
}

void FootageMarkers::trimTo(qint64 lastFrame)
{
    const auto firstOutside = std::upper_bound(m_items.cbegin(), m_items.cend(), lastFrame,
                                               [](qint64 f, const FootageMarker& m) { return f < m.frame; });
    if (firstOutside != m_items.cend()) m_items.resize(firstOutside - m_items.cbegin());
}

} // namespace atk::timeline
