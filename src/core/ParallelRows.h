#pragma once

#include <QRect>
#include <QThreadPool>

#include <algorithm>
#include <latch>

namespace atk {

// Synchronous row ranges over immutable input and disjoint output storage.
// Only use immediately available threads. Both playback and presentation can
// request work at the same time, so never wait on a queued task.
template<typename F>
void parallelRows(const QRect& area, F renderRows, int limit = 16)
{
    auto* pool = QThreadPool::globalInstance();
    const int bands = std::clamp(int(qint64(area.width()) * area.height() / 131072), 1,
                                 std::clamp(pool->maxThreadCount(), 1, limit));
    std::latch done(bands);
    const auto render = [&](int band) {
        const auto from = area.y() + area.height() * band / bands;
        const auto until = area.y() + area.height() * (band + 1) / bands;
        renderRows(from, until);
        done.count_down();
    };
    for (int i = 1; i < bands; ++i) {
        if (!pool->tryStart([&, i] { render(i); })) render(i);
    }
    render(0);
    done.wait();
}

} // namespace atk
