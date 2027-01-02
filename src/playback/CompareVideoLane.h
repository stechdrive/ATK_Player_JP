#pragma once
#include "media/DecodeGeneration.h"
#include "media/FrameCache.h"
#include "media/MediaMetadata.h"
#include "media/ImageSource.h"
#include <QObject>
#include <QSet>
#include <QUuid>
#include <memory>
class QThread;
namespace atk::media { class DecoderWorker; class MediaSource; }
namespace atk::timeline { struct EditPath; }
namespace atk::playback {

class CompareVideoLane final : public QObject {
    Q_OBJECT
public:
    explicit CompareVideoLane(QObject* parent = nullptr);
    ~CompareVideoLane() override;
    /// A negative `rangeEndFrame` means the clip's last frame, taken from the
    /// file once it is open: the playlist's own probe may not have finished.
    void open(const QUuid& sourceId, const std::shared_ptr<media::MediaSource>& source,
              qint64 rangeStartFrame, qint64 rangeEndFrame);
    void close();
    void updateMediaPath(const QString& oldPath, const QString& newPath);
    void setVideoColorMode(media::VideoColorMode mode);
    void synchronizeTo(qint64 targetUs);
    /// Negative at B's held first frame, positive at its held last frame.
    /// At the actual first and last frames this is zero.
    int heldEdge() const { return m_heldEdge; }
    QPair<qint64, qint64> overlap(const media::FrameRate& rateA, qint64 firstA,
                                  qint64 lastA, qint64 offsetUs);
    bool synchronizeToEdit(const timeline::EditPath& path, qint64 position, int offsetFrames);
    void synchronizeToSourceFrame(const media::VideoFrame& sourceAFrame,
                                  const media::MediaMetadata& sourceAMetadata,
                                  qint64 sourceARangeStartFrame,
                                  qint64 sourceBOffsetUs);
    bool isReady() const { return m_ready; }
    QUuid sourceId() const { return m_sourceId; }
    const media::MediaMetadata& metadata() const { return m_metadata; }
    qint64 requestedTargetUs() const { return m_latestTargetUs; }
    qint64 requestedFrame() const { return m_pendingFrame; }
    qint64 presentedPtsUs() const { return m_presentedPtsUs; }
    qint64 presentedFrameIndex() const { return m_presentedFrameIndex; }
    const media::VideoFrame& presentedFrame() const { return m_presentedFrame; }
    qint64 cacheBytes() const { return m_cache.usedBytes(); }
    qint64 cacheBudgetBytes() const { return m_cache.budgetBytes(); }
signals:
    void requestOpen(const QString& path, quint64 sourceGeneration,
                     const atk::media::ImageSourceOptions& still, bool preferHardware,
                     atk::media::VideoColorMode colorMode);
    void requestVideoColorMode(atk::media::VideoColorMode mode);
    void requestClose();
    void requestFrame(qint64 frameIndex, quint64 requestGeneration, bool keepHistory = false);
    void loadingChanged(bool loading);
    void readyChanged(bool ready);
    void frameChanged(const atk::media::VideoFrame& frame);
    void errorOccurred(const QString& message);
private:
    void onOpened(const media::MediaMetadata& metadata, quint64 sourceGeneration);
    void onOpenFailed(const QString& message, quint64 sourceGeneration);
    void onFrameReady(const media::VideoFrame& frame, quint64 requestGeneration);
    qint64 targetFrame(qint64 targetUs) const;
    void requestTargetFrame(qint64 frame);
    QThread* m_thread = nullptr;
    media::DecoderWorker* m_worker = nullptr;
    std::shared_ptr<media::DecodeGenerations> m_generations;
    media::FrameCache m_cache{64LL * 1024 * 1024};
    media::MediaMetadata m_metadata;
    QUuid m_sourceId;
    qint64 m_rangeStartFrame = 0;
    qint64 m_rangeEndFrame = 0;
    bool m_rangeToLastFrame = false;
    int m_heldEdge = 0;
    struct OverlapKey {
        media::FrameRate rate;
        qint64 first, last, offset;
        bool operator==(const OverlapKey&) const = default;
    };
    OverlapKey m_overlapKey{};
    QPair<qint64, qint64> m_overlap{-1, -1};
    qint64 m_latestTargetUs = 0;
    qint64 m_presentedPtsUs = -1;
    qint64 m_presentedFrameIndex = -1;
    media::VideoFrame m_presentedFrame;
    qint64 m_pendingFrame = -1;
    QSet<qint64> m_requested;
    bool m_ready = false;
};
} // namespace atk::playback
