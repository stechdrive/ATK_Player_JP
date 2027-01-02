#include "playback/CompareVideoLane.h"
#include "media/DecoderWorker.h"
#include "media/MediaSource.h"
#include "playback/CompareSession.h"
#include "timeline/EditReview.h"
#include <QFileInfo>
#include <QMetaObject>
#include <QThread>
#include <algorithm>

namespace atk::playback {
CompareVideoLane::CompareVideoLane(QObject* parent)
    : QObject(parent), m_thread(new QThread(this)), m_generations(std::make_shared<media::DecodeGenerations>())
{
    m_thread->setObjectName(QStringLiteral("ATK comparison video B"));
    m_worker = new media::DecoderWorker(nullptr, m_generations);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(this, &CompareVideoLane::requestOpen, m_worker, &media::DecoderWorker::openMedia);
    connect(this, &CompareVideoLane::requestVideoColorMode, m_worker, &media::DecoderWorker::setVideoColorMode);
    connect(this, &CompareVideoLane::requestClose, m_worker, &media::DecoderWorker::closeMedia);
    connect(this, &CompareVideoLane::requestFrame, m_worker, &media::DecoderWorker::requestFrame);
    connect(m_worker, &media::DecoderWorker::mediaOpened, this, &CompareVideoLane::onOpened);
    connect(m_worker, &media::DecoderWorker::mediaOpenFailed, this, &CompareVideoLane::onOpenFailed);
    connect(m_worker, &media::DecoderWorker::frameReady, this, &CompareVideoLane::onFrameReady);
    connect(m_worker, &media::DecoderWorker::frameFailed, this, [this](qint64 frame, const QString& message, quint64 generation) {
        if (!m_generations->isCurrentRequest(generation)) return;
        m_requested.remove(frame);
        if (frame == m_pendingFrame) emit errorOccurred(message);
    });
    m_thread->start();
}
CompareVideoLane::~CompareVideoLane()
{
    m_generations->bumpSource();
    disconnect(m_worker, nullptr, this, nullptr);
    QMetaObject::invokeMethod(m_worker, &media::DecoderWorker::shutdown, Qt::BlockingQueuedConnection);
    m_thread->quit();
    if (!m_thread->wait(5000)) { m_thread->terminate(); m_thread->wait(1000); }
}
void CompareVideoLane::open(const QUuid& id, const std::shared_ptr<media::MediaSource>& source,
                            qint64 start, qint64 end)
{
    close();
    if (id.isNull() || !source) return;
    m_sourceId = id; m_rangeStartFrame = std::max<qint64>(0, start); m_rangeEndFrame = std::max(m_rangeStartFrame, end);
    m_rangeToLastFrame = end < 0;
    m_heldEdge = 0;
    const quint64 generation = m_generations->bumpSource();
    m_cache.setSourceGeneration(generation);
    emit loadingChanged(true);
    emit requestOpen(source->filePath(), generation, source->imageOptions(), false, source->videoColorMode());
}
void CompareVideoLane::updateMediaPath(const QString& oldPath, const QString& newPath)
{
    if (!m_ready || m_metadata.filePath != oldPath || newPath.isEmpty()) return;
    m_metadata.filePath = newPath;
    m_metadata.fileName = QFileInfo(newPath).fileName();
}
void CompareVideoLane::setVideoColorMode(media::VideoColorMode mode)
{
    if (!m_ready || m_metadata.isStillImage || m_metadata.isImageSequence) return;
    const qint64 target = m_pendingFrame;
    m_cache.clear();
    m_requested.clear();
    m_pendingFrame = -1;
    emit requestVideoColorMode(mode);
    if (target >= 0) requestTargetFrame(target);
}
void CompareVideoLane::close()
{
    m_overlapKey = {};
    m_overlap = {-1, -1};
    m_heldEdge = 0;
    m_generations->bumpSource(); emit requestClose(); m_cache.clear(); m_metadata = {}; m_sourceId = {};
    m_presentedPtsUs = -1; m_presentedFrameIndex = -1; m_presentedFrame = {};
    m_pendingFrame = -1; m_requested.clear();
    if (m_ready) { m_ready = false; emit readyChanged(false); }
}
void CompareVideoLane::onOpened(const media::MediaMetadata& metadata, quint64 sourceGeneration)
{
    if (!m_generations->isCurrentSource(sourceGeneration)) return;
    m_metadata = metadata;
    const qint64 last = std::max<qint64>(0, metadata.effectiveFrameCount() - 1);
    m_rangeStartFrame = std::clamp(m_rangeStartFrame, qint64(0), last);
    m_rangeEndFrame = m_rangeToLastFrame ? last : std::clamp(m_rangeEndFrame, m_rangeStartFrame, last);
    m_ready = true;
    emit loadingChanged(false);
    emit readyChanged(true);
    // A readyChanged handler can already have mapped the paused A picture
    // to an exact B frame. Use the time fallback only if no frame was chosen.
    if (m_pendingFrame < 0 && m_generations->isCurrentSource(sourceGeneration))
        synchronizeTo(m_latestTargetUs);
}
void CompareVideoLane::onOpenFailed(const QString& message, quint64 generation)
{
    if (!m_generations->isCurrentSource(generation)) return;
    emit loadingChanged(false); emit errorOccurred(message);
}
qint64 CompareVideoLane::targetFrame(qint64 targetUs) const
{
    return CompareSession::constantRateFrameForTime(targetUs, m_metadata.frameRate, m_rangeStartFrame, m_rangeEndFrame);
}
void CompareVideoLane::synchronizeTo(qint64 targetUs)
{
    m_latestTargetUs = std::max<qint64>(0, targetUs);
    if (!m_ready) return;
    requestTargetFrame(targetFrame(m_latestTargetUs));
}

bool CompareVideoLane::synchronizeToEdit(const timeline::EditPath& path, qint64 position, int offsetFrames)
{
    if (!m_ready || position < 0 || position >= path.length() || m_metadata.frameCount <= 0) return false;
    // The edit path includes the leader and trim already. Applying the
    // playlist's IN here would introduce a second, unrelated offset.
    const auto frameAt = [&](qint64 offset) {
        return std::clamp<qint64>(path.sourceAt(offset) + offsetFrames, 0, m_metadata.frameCount - 1);
    };
    const auto target = frameAt(position);
    const qint64 original = path.sourceAt(position) + offsetFrames;
    m_heldEdge = original < 0 ? -1 : original >= m_metadata.frameCount ? 1 : 0;
    m_latestTargetUs = CompareSession::frameTimeUs(target, m_metadata.frameRate);
    requestTargetFrame(target);
    // Pre-decode the next pictures on B's own edit path. They go into the
    // existing bounded cache, never onto the screen ahead of A. This also
    // primes the first step when the comparison opens paused.
    const auto bytes = m_presentedFrame.isValid() ? m_presentedFrame.sizeInBytes()
        : qint64(m_metadata.resolution.width()) * m_metadata.resolution.height() * 8;
    const auto ahead = bytes > 0 ? std::min<qint64>(2, m_cache.budgetBytes() / bytes) : 0;
    for (int i = 1; i <= ahead && position + i < path.length() && m_requested.size() < 3; ++i) {
        const auto next = frameAt(position + i);
        // Touch in presentation order. With RGB32 + RGBX64 only two HD
        // pictures fit: keep the next one newer than the one just shown.
        if (next == target || m_requested.contains(next) || m_cache.find(next)) continue;
        m_requested.insert(next);
        emit requestFrame(next, m_generations->currentRequest());
    }
    return true;
}

void CompareVideoLane::synchronizeToSourceFrame(
    const media::VideoFrame& sourceAFrame, const media::MediaMetadata& sourceAMetadata,
    qint64 sourceARangeStartFrame, qint64 sourceBOffsetUs)
{
    if (!m_ready || !sourceAFrame.isValid()) return;
    requestTargetFrame(CompareSession::constantRateFrameForSourcePts(
        sourceAFrame.ptsTicks, sourceAMetadata.videoTimeBase,
        sourceAMetadata.videoStartTime,
        sourceARangeStartFrame, sourceAMetadata.frameRate,
        m_rangeStartFrame, m_rangeEndFrame, m_metadata.frameRate, sourceBOffsetUs, &m_heldEdge));
}

QPair<qint64, qint64> CompareVideoLane::overlap(const media::FrameRate& rateA, qint64 firstA,
                                                qint64 lastA, qint64 offsetUs)
{
    if (!m_ready || !rateA.isValid() || !m_metadata.frameRate.isValid() || lastA < firstA)
        return {-1, -1};
    const OverlapKey key{rateA, firstA, lastA, offsetUs};
    if (key == m_overlapKey) return m_overlap;
    // Search on A's rational frame grid, using the same rounding and sign
    // as decoding. An empty intersection has first > last.
    const auto boundary = [&](int edge) {
        qint64 low = firstA, high = lastA + 1;
        while (low < high) {
            const qint64 mid = low + (high - low) / 2;
            int side = 0;
            CompareSession::constantRateFrameForSourcePts(mid, {rateA.denominator, rateA.numerator},
                0, firstA, rateA, m_rangeStartFrame, m_rangeEndFrame, m_metadata.frameRate, offsetUs, &side);
            if (side < edge) low = mid + 1;
            else high = mid;
        }
        return low;
    };
    m_overlapKey = key;
    m_overlap = {boundary(0), boundary(1) - 1};
    return m_overlap;
}

void CompareVideoLane::requestTargetFrame(qint64 frame)
{
    if (frame == m_pendingFrame && frame == m_presentedFrameIndex) return;
    m_pendingFrame = frame;
    if (m_requested.contains(frame)) return;
    if (const media::VideoFrame* cached = m_cache.find(frame)) {
        m_presentedPtsUs = cached->ptsUs;
        m_presentedFrameIndex = cached->frameIndex; m_presentedFrame = *cached;
        emit frameChanged(*cached); return;
    }
    // An uncached seek or offset change supersedes speculative work.
    m_requested.clear();
    m_requested.insert(frame);
    emit requestFrame(frame, m_generations->bumpRequest());
}
void CompareVideoLane::onFrameReady(const media::VideoFrame& frame, quint64 requestGeneration)
{
    if (!m_generations->isCurrentSource(frame.sourceGeneration)
        || !m_generations->isCurrentRequest(requestGeneration) || !m_requested.remove(frame.frameIndex)) return;
    m_cache.insert(frame);
    if (frame.frameIndex != m_pendingFrame) return;
    m_presentedPtsUs = frame.ptsUs;
    m_presentedFrameIndex = frame.frameIndex; m_presentedFrame = frame; emit frameChanged(frame);
}
} // namespace atk::playback
