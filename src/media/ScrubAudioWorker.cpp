#include "media/ScrubAudioWorker.h"

#include "core/Logging.h"
#include "media/AudioSourceReader.h"

#include "media/ffmpeg/FFmpegUtil.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace atk::media {

ScrubAudioWorker::ScrubAudioWorker(QObject* parent)
    : QObject(parent)
    , m_reader(std::make_unique<AudioSourceReader>())
{
}

ScrubAudioWorker::~ScrubAudioWorker()
{
    m_reader.reset();
}

void ScrubAudioWorker::shutdown()
{
    m_shuttingDown = true;
    requestCancel();
    closeSource();
}

void ScrubAudioWorker::openSource(const QString& filePath, int sampleRate,
                                  int channelCount, quint64 sourceGeneration,
                                  const QByteArray& expectedIdentity)
{
    if (m_shuttingDown) {
        return;
    }

    closeSource();

    m_format.sampleRate = sampleRate;
    m_format.channelCount = channelCount;
    m_format.bytesPerSample = 2;
    m_sourceGeneration = sourceGeneration;

    QString error;
    if (!m_reader->open(filePath, m_format, &error, expectedIdentity)) {
        // Media without audio is ordinary, not a failure worth showing.
        qCDebug(log::media).noquote() << "Scrub audio unavailable:" << error;
        emit sourceUnavailable(sourceGeneration);
        return;
    }

    qCInfo(log::media).noquote()
        << "Scrub audio source ready:" << sampleRate << "Hz" << channelCount << "ch";
}

void ScrubAudioWorker::closeSource()
{
    m_stepWindow.clear();
    m_cache.clear();
    m_cacheOrder.clear();
    m_reader->close();
}

bool ScrubAudioWorker::cachedGrain(int64_t alignedUs, QByteArray& pcm) const
{
    const auto it = m_cache.find(alignedUs);
    if (it == m_cache.end()) {
        return false;
    }

    m_cacheOrder.remove(alignedUs);
    m_cacheOrder.push_front(alignedUs);
    pcm = it->second;
    return true;
}

void ScrubAudioWorker::cacheGrain(int64_t alignedUs, const QByteArray& pcm)
{
    if (m_cache.find(alignedUs) != m_cache.end()) {
        m_cacheOrder.remove(alignedUs);
    }
    m_cache[alignedUs] = pcm;
    m_cacheOrder.push_front(alignedUs);

    while (static_cast<int>(m_cacheOrder.size()) > kMaxCachedGrains) {
        const int64_t oldest = m_cacheOrder.back();
        m_cacheOrder.pop_back();
        m_cache.erase(oldest);
    }
}

void ScrubAudioWorker::supersedeBefore(quint64 sequence)
{
    quint64 newest = m_newestSequence.load(std::memory_order_acquire);
    while (sequence > newest
           && !m_newestSequence.compare_exchange_weak(newest, sequence,
                                                      std::memory_order_acq_rel)) {
    }
}

bool ScrubAudioWorker::fillStepWindow(int64_t first, int64_t end, quint64 sequence)
{
    const int64_t rate = m_format.sampleRate;
    const int64_t stride = m_format.bytesPerFrame();
    const int64_t margin = rate / 2;
    const int64_t start = first - margin;
    const int64_t stop = end + margin;
    // Keep silence before the track, in timestamp gaps, and beyond EOF.
    QByteArray window((stop - start) * stride, '\0');
    const AVRational samples{1, m_format.sampleRate};
    if (stop > 0) {
        QString error;
        // Give codecs and sample rate converters a short warm-up after seeking.
        // Choose a common input/output sample boundary for 32, 44.1 and 48 kHz.
        const auto grid = std::max<int64_t>(1, rate / 10);
        const int64_t seek = std::max<int64_t>(0, start - rate / 8) / grid * grid;
        if (!m_reader->seekToMicroseconds(ffmpeg::ptsToMicroseconds(seek, samples), &error))
            return false;

        AudioChunk chunk;
        while (m_reader->readChunk(chunk, &error)) {
            if (m_cancelled.load(std::memory_order_acquire) || isSuperseded(sequence))
                return false;
            const int64_t position = ffmpeg::microsecondsToPts(chunk.ptsUs, samples);
            if (position >= stop) break;
            const auto cursor = position + chunk.pcm.size() / stride;
            const auto left = std::max(start, position);
            const auto right = std::min(stop, cursor);
            if (right > left) {
                std::memcpy(window.data() + (left - start) * stride,
                            chunk.pcm.constData() + (left - position) * stride,
                            static_cast<size_t>((right - left) * stride));
            }
            if (cursor >= stop) break;
        }
        if (!error.isEmpty()) return false;
    }
    m_windowStart = start;
    m_stepWindow = std::move(window);
    return true;
}

void ScrubAudioWorker::requestSamples(qint64 first, qint64 end, quint64 sequence,
                                      quint64 sourceGeneration)
{
    if (m_shuttingDown || !m_reader->isOpen() || sourceGeneration != m_sourceGeneration)
        return;
    supersedeBefore(sequence);
    // Reject impossible and unbounded allocations from corrupt timestamps.
    const int64_t rate = m_format.sampleRate;
    const int64_t stride = m_format.bytesPerFrame();
    constexpr int64_t kMaxWindowBytes = 16 * 1024 * 1024;
    if (isSuperseded(sequence) || first >= end || rate <= 0 || stride <= 0
        || first < std::numeric_limits<int64_t>::min() / 2
        || end > std::numeric_limits<int64_t>::max() / 2
        || end - first > kMaxWindowBytes / stride - rate) return;
    if (m_stepWindow.isEmpty() || first < m_windowStart
        || end > m_windowStart + m_stepWindow.size() / stride) {
        if (!fillStepWindow(first, end, sequence)) return;
    }
    if (isSuperseded(sequence)) return;
    const auto pcm = m_stepWindow.mid((first - m_windowStart) * stride, (end - first) * stride);
    const auto startUs = ffmpeg::ptsToMicroseconds(first, AVRational{1, m_format.sampleRate});
    emit grainReady(pcm, startUs, startUs, sequence, sourceGeneration);
}

void ScrubAudioWorker::requestGrain(qint64 mediaUs, qint64 durationUs, quint64 sequence,
                                    quint64 sourceGeneration)
{
    if (m_shuttingDown || !m_reader->isOpen()) {
        return;
    }

    if (sourceGeneration != m_sourceGeneration) return;
    supersedeBefore(sequence);
    if (isSuperseded(sequence)) {
        // The pointer has already moved on; decoding this would only produce
        // audio for a position the user has left.
        return;
    }

    // Centre the grain on the requested position -- see requestGrain() in the
    // header for why. Clamped at zero so a request near the start of the media
    // still yields a full grain rather than a truncated one.
    const int64_t centredStart = std::max<int64_t>(0, mediaUs - durationUs / 2);
    const int64_t aligned = (centredStart / kGrainAlignUs) * kGrainAlignUs;

    QByteArray pcm;
    if (cachedGrain(aligned, pcm)) {
        emit grainReady(pcm, mediaUs, aligned, sequence, sourceGeneration);
        return;
    }

    int64_t actualStartUs = aligned;
    QString error;
    if (!m_reader->readRange(aligned, durationUs, pcm, &actualStartUs, &error)) {
        qCDebug(log::media).noquote()
            << "Scrub grain unavailable at" << aligned << "us:" << error;
        return;
    }

    // Checked again: decoding can take long enough for the pointer to move.
    if (isSuperseded(sequence) || sourceGeneration != m_sourceGeneration) {
        // Still worth caching -- the user is dragging through this region and
        // will very likely ask for it again a moment later.
        cacheGrain(aligned, pcm);
        return;
    }

    cacheGrain(aligned, pcm);
    emit grainReady(pcm, mediaUs, actualStartUs, sequence, sourceGeneration);
}

} // namespace atk::media
