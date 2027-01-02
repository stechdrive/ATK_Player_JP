#include "media/EditAudioSync.h"

#include "media/EditAudioProbe.h"
#include "media/WaveformMatch.h"
#include "media/ffmpeg/FFmpegUtil.h"
#include "timeline/EditReview.h"
#include "timeline/Timecode.h"

#include <QFileInfo>
#include <algorithm>
#include <cmath>

namespace atk::media {
namespace {

constexpr AudioFormat probeFormat{48000, 1, 2};
constexpr AVRational samples{1, 48000};
constexpr int tolerance = 48; // 1 ms. Preserve small mastering delays.

qint64 duration(qint64 us)
{
    return us > 0 ? ffmpeg::microsecondsToPts(us, samples) : -1;
}

bool sameName(const QString& path, const timeline::EdlAudio& row)
{
    return QFileInfo(path).fileName().compare(QFileInfo(row.clip).fileName(), Qt::CaseInsensitive) == 0;
}

} // namespace

EditAudioSync EditAudioSync::align(const EditAudioSelection& wave, const timeline::EditReview& edit,
                                   const QString& movie, qint64 movieStart,
                                   const std::function<bool()>& cancelled, EditAudioProbe* cache)
{
    EditAudioSync result;
    const auto fps = edit.rate();
    if (!fps.isValid() || !wave.info.error.isEmpty() || !EditAudioInfo::isWave(wave.path)
        || (cancelled && cancelled())) return result;
    const AVRational frames{fps.denominator, fps.numerator};
    const auto at = [frames](qint64 frame) { return av_rescale_q(frame, frames, samples); };
    const auto place = [&](qint64 start, Origin origin) {
        if (start < 0) return;
        result.startFrame = av_rescale_q(start, samples, frames);
        result.offset48k = int(at(result.startFrame) - start);
        result.origin = origin;
    };
    qint64 first = -1, last = -1, firstShot = -1;
    for (const auto& e : edit.events()) {
        if (first < 0 || e.in < first) first = e.in;
        last = std::max(last, e.out);
        if (!e.label.isEmpty() && (firstShot < 0 || e.in < firstShot)) firstShot = e.in;
    }
    const auto& row = edit.audio();
    const auto size = duration(wave.info.durationUs);
    const auto sameLength = [&](qint64 count) {
        return row && count > 0 && std::abs(at(row->out - row->in) - count) <= 1;
    };
    // BWF is an absolute native-sample timestamp, not HH:MM:SS at
    // the nominal frame rate. Map source TC to record TC for an EDL trim.
    qint64 stamp = wave.info.broadcastStart48k;
    if (row && sameName(wave.path, *row)) {
        if (stamp >= 0 && stamp <= at(row->sourceIn) && stamp + size + 1 >= at(row->sourceIn + row->out - row->in))
            stamp += at(row->in) - at(row->sourceIn);
        else if (sameLength(size))
            place(at(row->in), Origin::Edl);
    }
    // Zero is a common uninitialised TimeReference. Ignore clocks which
    // cannot even overlap the picture, including mismatched time bases.
    if (stamp >= 0 && (stamp || first == 0) && (first < 0 || (stamp < at(last) && stamp + size > at(first))))
        place(stamp, Origin::Broadcast);
    if (first < 0 || size < 1 || (cancelled && cancelled())) return result;

    EditAudioProbe local;
    auto& probe = cache ? *cache : local;
    QString error;
    AudioSourceReader fallback;
    auto* mix = wave.aaf.isEmpty() ? nullptr : probe.open(wave.aaf, &error);
    qint64 base = -1;
    if (mix && mix->pictureRate() == fps) {
        const auto frame = wave.aafStart >= 0 ? wave.aafStart : timeline::timecode::toFrame(mix->startTimecode(), fps);
        if (frame >= 0) {
            base = at(frame) - wave.aafOffset48k;
            result.reference = wave.aaf;
        }
    }
    auto& reference = base >= 0 ? *mix : fallback;
    if (base < 0 && row && !sameName(wave.path, *row)) {
        // Never choose an arbitrary "FULL" filename. A unique literal
        // source in the EDL is usable when the whole file is placed.
        QString source;
        for (const auto& path : wave.candidates) {
            if (!sameName(path, *row) || !EditAudioInfo::isWave(path)) continue;
            if (!source.isEmpty()) { source.clear(); break; }
            source = path;
        }
        if (!source.isEmpty() && reference.open(source, probeFormat, &error)
            && sameLength(duration(reference.durationUs()))) {
            base = at(row->in);
            result.reference = source;
        }
    }
    if (base < 0 && movieStart >= 0 && !movie.isEmpty() && reference.open(movie, probeFormat, &error)) {
        base = at(movieStart) - ffmpeg::microsecondsToPts(reference.pictureOffsetUs(), samples);
        result.reference = movie;
    }

    // Use only placements implied by this edit. A matching length alone
    // never verifies a file, and the AAF and delivery may have different tails.
    QVector<qint64> guesses;
    const auto add = [&](qint64 start) {
        if (start < 0 || start >= at(last) || start + size <= at(first)) return;
        for (auto pos : std::as_const(guesses))
            if (std::abs(start - pos) <= tolerance) return;
        guesses.append(start);
    };
    if (result.startFrame >= 0) add(at(result.startFrame) - result.offset48k);
    if (row) add(at(row->in));
    if (base >= 0) add(base);
    const int nominal = qRound(fps.toDouble());
    const auto minute = nominal > 0 && firstShot >= 0
        ? firstShot / (nominal * 60) * nominal * 60 : -1;
    // A final delivery may start on programme TC after the countdown,
    // even when a short black leader precedes the first named shot.
    if (minute >= 0 && firstShot - minute <= nominal * 5) add(at(minute));
    if (row) add(at(row->out) - size);
    if (base >= 0) add(base + duration(reference.durationUs()) - size);
    add(at(first));
    add(at(last) - size);
    if (firstShot >= 0) add(at(firstShot));

    if (guesses.isEmpty() || (cancelled && cancelled())) return result;
    auto* stem = probe.open(wave.path, &error);
    if (!stem) return result;

    // A countdown is optional, particularly for effects and music.
    QVector<qint64> marks;
    if (minute >= 0 && firstShot - minute <= nominal * 5) {
        for (int seconds : {3, 2}) {
            const auto mark = at(minute - nominal * seconds);
            if (mark < 0) continue;
            marks.append(mark);
            const auto expected = mark - guesses.first();
            if (expected < 0) continue;
            const auto pop = WaveformMatch::syncPop(*stem, expected, cancelled);
            if (pop >= 0 && std::abs(pop - expected) <= tolerance) {
                result.syncPop = true;
                break;
            }
        }
    }
    if (base < 0) {
        if (result.startFrame < 0 && result.syncPop && sameLength(size)) place(at(row->in), Origin::Edl);
        return result;
    }
    result.check = Check::Inconclusive;
    int remaining = 24; // Across all hypotheses, not per file length.
    for (auto start : std::as_const(guesses)) {
        if (remaining <= 0 || (cancelled && cancelled())) break;
        const bool recorded = result.startFrame >= 0 && start == guesses.first();
        const auto match = WaveformMatch::compare(*stem, reference, start - base, remaining, cancelled, recorded);
        if (!match) continue;
        const auto verified = base + match->delta;
        if (match->conflict || verified < 0 || (result.startFrame >= 0
            && std::abs(verified - (at(result.startFrame) - result.offset48k)) > tolerance)) {
            result.check = Check::Conflict;
            return result;
        }
        if (result.startFrame < 0) {
            const bool onClock = (start == base || (row && start == at(row->in)) || start == at(minute))
                              && std::abs(verified - start) <= tolerance;
            place(onClock ? start : verified, Origin::Waveform);
            if (std::abs(verified - guesses.first()) > tolerance) result.syncPop = false;
        }
        result.check = Check::Confirmed;
        return result;
    }
    // Only if none of the edit placements worked, a pop in the timed
    // reference can identify a delivery with a nonstandard leader.
    // Repeated tones and a matching pop alone are never sufficient.
    if (result.startFrame >= 0 || result.syncPop || (cancelled && cancelled())) return result;
    for (const auto mark : std::as_const(marks)) {
        if (mark < base) continue;
        const auto ref = WaveformMatch::syncPop(reference, mark - base, cancelled);
        if (ref < 0 || std::abs(ref + base - mark) > tolerance) continue;
        const auto pop = WaveformMatch::syncPop(*stem, -1, cancelled);
        if (pop < 0) break;
        int probes = 8;
        const auto match = WaveformMatch::compare(*stem, reference, ref - pop, probes, cancelled);
        if (match && !match->conflict && std::abs(match->delta - (ref - pop)) <= tolerance) {
            const auto start = base + match->delta;
            if (start >= 0 && start < at(last) && start + size > at(first)) {
                place(start, Origin::Waveform);
                result.check = Check::Confirmed;
                result.syncPop = true;
            }
        }
        break;
    }
    return result;
}

} // namespace atk::media
