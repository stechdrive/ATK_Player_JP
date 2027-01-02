#include "media/WaveformMatch.h"

#include "media/ffmpeg/FFmpegUtil.h"

#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <span>

extern "C" {
#include <libavutil/tx.h>
}

namespace atk::media {
namespace {

constexpr AVRational samples{1, 48000};
constexpr int window = 16384; // 341 ms, with 171 ms search space on each side.
constexpr int margin = window / 2;
constexpr int fftSize = window + 2 * margin;

qint64 length(const AudioSourceReader& reader)
{
    return ffmpeg::microsecondsToPts(reader.durationUs(), samples);
}

// Use the same preroll and sample positions as playback. Never linearly
// decode to the requested time, even if a demuxer cannot seek properly.
QVector<float> excerpt(AudioSourceReader& reader, qint64 start, int count,
                       const AudioSourceReader::CancelPredicate& cancelled)
{
    QString error;
    if (start < 0 || count < 1 || (cancelled && cancelled())) return {};
    const auto seek = std::max<qint64>(0, start - 4800);
    if (!reader.seekToMicroseconds(ffmpeg::ptsToMicroseconds(seek, samples), &error, true)) return {};
    QVector<float> pcm;
    pcm.reserve(count);
    AudioChunk chunk;
    for (int i = 0; i < 256 + count / 256 && reader.readChunk(chunk, &error); ++i) {
        if (cancelled && cancelled()) return {};
        const auto at = ffmpeg::microsecondsToPts(chunk.ptsUs, samples);
        const auto skip = start + pcm.size() - at;
        if (skip < 0 || skip > 48000) return {};
        const auto take = std::min<qint64>(count - pcm.size(), chunk.pcm.size() / 2 - skip);
        for (qint64 j = 0; j < take; ++j)
            pcm.append(float(qFromLittleEndian<qint16>(chunk.pcm.constData() + 2 * (skip + j))));
        if (pcm.size() == count) return pcm;
    }
    return {};
}

// Emphasise the transients shared by a stem and a full mix. Normalise
// each lag separately so that a louder section doesn't win by volume.
void emphasise(QVector<float>& signal)
{
    for (auto i = signal.size() - 1; i > 0; --i) signal[i] -= 0.9f * signal.at(i - 1);
    signal[0] = 0;
}

struct Correlator {
    AVTXContext *forward = nullptr, *inverse = nullptr;
    av_tx_fn transform = nullptr, invert = nullptr;
    QVector<AVComplexFloat> a, b;

    Correlator()
    {
        float scale = 1.f;
        if (av_tx_init(&forward, &transform, AV_TX_FLOAT_RDFT, 0, fftSize, &scale, AV_TX_UNALIGNED) < 0) return;
        scale = 1.f / fftSize;
        if (av_tx_init(&inverse, &invert, AV_TX_FLOAT_RDFT, 1, fftSize, &scale, AV_TX_UNALIGNED) < 0) return;
        a.resize(fftSize / 2 + 1);
        b.resize(a.size());
    }
    ~Correlator() { av_tx_uninit(&forward); av_tx_uninit(&inverse); }
    Correlator(const Correlator&) = delete;
    Correlator& operator=(const Correlator&) = delete;

    struct Peak { int lag = 0; double score = 0; };
    Peak peak(QVector<float> wave, QVector<float> mix)
    {
        if (!inverse || wave.size() != window || mix.size() != fftSize) return {};
        emphasise(wave);
        emphasise(mix);
        double energy = 0;
        for (const auto v : std::as_const(wave)) energy += double(v) * v;
        if (energy < window * 4) return {};
        wave.resize(fftSize);
        transform(forward, a.data(), wave.data(), sizeof(float));
        transform(forward, b.data(), mix.data(), sizeof(float));
        for (int i = 0; i < a.size(); ++i) {
            const auto x = a.at(i), y = b.at(i);
            a[i] = {x.re * y.re + x.im * y.im, x.re * y.im - x.im * y.re};
        }
        invert(inverse, wave.data(), a.data(), sizeof(AVComplexFloat));

        double power = 0;
        for (int i = 0; i < window; ++i) power += double(mix.at(i)) * mix.at(i);
        Peak best;
        for (int i = 0; i <= 2 * margin; ++i) {
            if (i) {
                const double add = mix.at(i + window - 1), remove = mix.at(i - 1);
                power += add * add - remove * remove;
            }
            const double score = power < window * 4 ? 0 : std::abs(wave.at(i)) / std::sqrt(energy * power);
            wave[i] = float(score);
            if (score > best.score) best = {i - margin, score};
        }
        // Reject pure tones and repeated patterns with equally good
        // matches elsewhere. A leader pop has its own detector below.
        if (best.score < 0.08 || best.score > 1.01) return {};
        for (int i = 0; i <= 2 * margin; ++i)
            if (std::abs(i - margin - best.lag) > 96 && wave.at(i) >= best.score * 0.9) return {};
        return best;
    }
};

} // namespace

std::optional<WaveformMatch> WaveformMatch::compare(AudioSourceReader& wave, AudioSourceReader& reference,
                                                    qint64 predicted, int& remaining,
                                                    const AudioSourceReader::CancelPredicate& cancelled, bool recorded)
{
    const qint64 begin = std::max<qint64>(0, margin - predicted);
    const qint64 end = std::min(length(wave), length(reference) - predicted - margin);
    if (end - begin < 2 * window) return {};
    Correlator fft;
    struct Hit { qint64 position; Correlator::Peak peak; };
    QVector<Hit> hits;
    int tries = 0;
    bool promising = recorded;
    // Spread probes over the common interval. A silent stem is common.
    for (int percent : {18, 76, 47, 33, 64, 88, 9, 55, 40, 71}) {
        if (remaining <= 0 || (cancelled && cancelled())) break;
        if (tries >= 4 && !promising && hits.isEmpty()) break;
        const qint64 start = begin + (end - begin - window) * percent / 100;
        if (std::any_of(hits.cbegin(), hits.cend(), [=](const Hit& h) {
                return std::abs(h.position - start) < window;
            })) continue;
        --remaining;
        ++tries;
        auto part = excerpt(wave, start, window, cancelled);
        if (part.isEmpty() || std::none_of(part.cbegin(), part.cend(), [](float x) { return std::abs(x) > 8; }))
            continue;
        const auto peak = fft.peak(std::move(part), excerpt(reference, start + predicted - margin, fftSize, cancelled));
        // An effect under loud dialogue may only hint at a peak. Spend a
        // few more probes on that placement, without counting it as a vote.
        if (peak.score && std::abs(peak.lag) <= 48) promising = true;
        if (peak.score < 0.16) continue;
        for (const auto& hit : std::as_const(hits)) {
            const auto& other = hit.peak;
            const auto distance = std::abs(peak.lag - other.lag);
            if (distance > 48 && std::min(peak.score, other.score) > 0.6)
                return WaveformMatch{0, true};
            if (distance <= 3 && peak.score + other.score >= 0.52)
                return WaveformMatch{predicted + (peak.score > other.score ? peak.lag : other.lag)};
        }
        hits.append({start, peak});
    }
    return {};
}

namespace {
constexpr int block = 480; // Ten cycles of 1 kHz at 48 kHz.
constexpr int popWindow = 36 * block;

int toneOnset(std::span<const float, popWindow> pcm)
{
    const double coefficient = 2 * std::cos(2 * std::acos(-1.) / 48);
    int first = -1, last = -1;
    float peak = 0;
    for (auto value : pcm) peak = std::max(peak, std::abs(value));
    if (peak < 64) return -1;
    int toneBlocks = 0;
    for (int i = 0; i < popWindow; i += block) {
        double prev = 0, older = 0, energy = 0;
        for (int j = i; j < i + block; ++j) {
            const double v = pcm[j];
            if (std::abs(v) > peak * 0.05) {
                if (first < 0) first = j;
                last = j;
            }
            const double next = v + coefficient * prev - older;
            older = prev;
            prev = next;
            energy += v * v;
        }
        const double power = prev * prev + older * older - coefficient * prev * older;
        if (energy > block * 16 && 2 * power > 0.85 * block * energy) ++toneBlocks;
    }
    if (first < 2 * block || last >= popWindow - 2 * block || last - first > 14 * block
        || toneBlocks < 2 || (toneBlocks + 2) * block < last - first) return -1;
    return first;
}
} // namespace

qint64 WaveformMatch::syncPop(AudioSourceReader& reader, qint64 expected,
                              const AudioSourceReader::CancelPredicate& cancelled)
{
    // First try just 360 ms at the predicted mark. Search a bounded head
    // only for an untimed delivery with a different length of countdown.
    const auto start = expected < 0 ? 0 : expected - 12 * block;
    const auto available = length(reader) - start;
    if (start < 0 || available < popWindow) return -1;
    const auto count = expected < 0 ? int(std::min<qint64>(12 * 48000, available)) : popWindow;
    const auto pcm = excerpt(reader, start, count, cancelled);
    qint64 found = -1;
    for (int pos = 0; pos + popWindow <= pcm.size(); pos += 12 * block) {
        if (cancelled && cancelled()) return -1;
        const int index = toneOnset(std::span<const float, popWindow>(pcm.constData() + pos, popWindow));
        if (index < 0) continue;
        const auto onset = start + pos + index;
        if (found >= 0 && found != onset) return -1; // Ambiguous countdown.
        found = onset;
    }
    return found;
}

} // namespace atk::media
