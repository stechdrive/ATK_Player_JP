#include "playback/PlaybackController.h"

#include "audio/AudioOutput.h"
#include "audio/AudioRingBuffer.h"
#include "core/Logging.h"
#include "audio/ScrubAudioEngine.h"
#include "media/DecoderWorker.h"
#include "media/FrameAudioRange.h"
#include "media/ScrubAudioWorker.h"
#include "media/CompareAudioWorker.h"
#include "media/WaveformWorker.h"
#include "media/ffmpeg/FFmpegUtil.h"
#include "timeline/TimelineModel.h"

extern "C" {
#include <libavutil/avutil.h>
}

#include <QElapsedTimer>
#include <QFileInfo>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace atk::playback {
namespace {

/// Display tick when no frame rate is known.
constexpr int kIdleDisplayIntervalMs = 33;

/// Never tick slower than this, so scrubbing stays responsive on low-rate media.
constexpr int kMaxDisplayIntervalMs = 40;

/// Allow a briefly late decoder to deliver the next picture. A picture
/// already in the playback queue can be recovered for the full lookahead.
constexpr int64_t kDecodeGraceUs = 100'000;

/// How far ahead of the playhead to keep decoded frames, in milliseconds.
///
/// Expressed as time rather than a frame count so the same figure means the
/// same thing at any frame rate, and so it does not silently become hundreds of
/// megabytes at 4K. Long enough to ride out a slow frame, short enough that a
/// seek throws away little work.
constexpr int64_t kLookaheadMs = 400;

/// Bounds on the derived lookahead, whatever the arithmetic produces.
constexpr int kMinLookaheadFrames = 3;
constexpr int kMaxLookaheadFrames = 24;
constexpr int kQueueReserveFrames = 6;

/// How often the playback performance summary is emitted.
constexpr int64_t kPerfReportIntervalNs = 1'000'000'000;

/// Interactive stepping is visually paced independently from normal playback.
/// Qt may coalesce paints above refresh rate, so retaining more than a handful
/// of decoded navigation frames only wastes full-resolution image memory.
constexpr int kNavigationPresentationIntervalMs = 16;
constexpr std::size_t kNavigationPresentationCapacity = 4;

const char* stateName(PlayerState state)
{
    switch (state) {
    case PlayerState::Empty:   return "Empty";
    case PlayerState::Loading: return "Loading";
    case PlayerState::Ready:   return "Ready";
    case PlayerState::Playing: return "Playing";
    case PlayerState::Paused:  return "Paused";
    case PlayerState::Seeking: return "Seeking";
    case PlayerState::Ended:   return "Ended";
    case PlayerState::Error:   return "Error";
    }
    return "Unknown";
}

} // namespace

int64_t PlaybackController::monotonicNowNs()
{
    static const auto timer = [] { QElapsedTimer clock; clock.start(); return clock; }();
    return timer.nsecsElapsed();
}

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

PlaybackController::PlaybackController(timeline::TimelineModel* timeline, QObject* parent)
    : QObject(parent)
    , m_timeline(timeline)
    , m_audioBuffer(std::make_shared<audio::AudioRingBuffer>())
    , m_generations(std::make_shared<media::DecodeGenerations>())
    , m_displayTimer(new QTimer(this))
    , m_navigationTimer(new QTimer(this))
{
    Q_ASSERT(m_timeline != nullptr);

    qRegisterMetaType<media::MediaMetadata>("atk::media::MediaMetadata");
    qRegisterMetaType<media::VideoFrame>("atk::media::VideoFrame");
    qRegisterMetaType<PlayerState>("atk::playback::PlayerState");

    m_audioOutput = std::make_unique<audio::AudioOutput>(m_audioBuffer, this);

    m_displayTimer->setTimerType(Qt::PreciseTimer);
    connect(m_displayTimer, &QTimer::timeout, this, &PlaybackController::onDisplayTick);
    m_navigationTimer->setSingleShot(true);
    m_navigationTimer->setTimerType(Qt::PreciseTimer);
    connect(m_navigationTimer, &QTimer::timeout,
            this, &PlaybackController::presentNextNavigationFrame);
    connect(m_timeline, &timeline::TimelineModel::playbackRangeChanged,
            this, [this] { onReviewRangeChanged(); });

    // --- Decode thread ----------------------------------------------------
    m_decodeThread = new QThread(this);
    m_decodeThread->setObjectName(QStringLiteral("ATK decode"));

    m_worker = new media::DecoderWorker(m_audioBuffer, m_generations);
    m_worker->moveToThread(m_decodeThread);

    // The worker is destroyed by its own thread, so the FFmpeg contexts it owns
    // are released by the thread that used them.
    connect(m_decodeThread, &QThread::finished, m_worker, &QObject::deleteLater);

    // Requests out. Queued because the worker lives on another thread.
    connect(this, &PlaybackController::requestOpen,
            m_worker, &media::DecoderWorker::openMedia);
    connect(this, &PlaybackController::requestVideoColorMode,
            m_worker, &media::DecoderWorker::setVideoColorMode);
    connect(this, &PlaybackController::requestClose,
            m_worker, &media::DecoderWorker::closeMedia);
    connect(this, &PlaybackController::requestFrame,
            m_worker, &media::DecoderWorker::requestFrame);
    connect(this, &PlaybackController::requestStartPlayback,
            m_worker, &media::DecoderWorker::startPlayback);
    connect(this, &PlaybackController::requestStopPlayback,
            m_worker, &media::DecoderWorker::stopPlayback);
    connect(this, &PlaybackController::requestPlayheadFrame,
            m_worker, &media::DecoderWorker::setPlayheadFrame);
    connect(this, &PlaybackController::requestConfigureAudio,
            m_worker, &media::DecoderWorker::configureAudio);
    connect(this, &PlaybackController::requestPrimaryAudioEnabled,
            m_worker, &media::DecoderWorker::setAudioEnabled);

    // Results back.
    connect(m_worker, &media::DecoderWorker::mediaOpened,
            this, &PlaybackController::onWorkerMediaOpened);
    connect(m_worker, &media::DecoderWorker::mediaOpenFailed,
            this, &PlaybackController::onWorkerMediaOpenFailed);
    connect(m_worker, &media::DecoderWorker::historyFrameReady, this,
            [this](const media::VideoFrame& frame, quint64 generation) {
                if (m_generations->isCurrentRequest(generation)
                    && m_generations->isCurrentSource(frame.sourceGeneration))
                    m_cache.insert(frame);
            });
    connect(m_worker, &media::DecoderWorker::frameReady,
            this, &PlaybackController::onWorkerFrameReady);
    connect(m_worker, &media::DecoderWorker::frameFailed,
            this, &PlaybackController::onWorkerFrameFailed);
    connect(m_worker, &media::DecoderWorker::endOfStream,
            this, &PlaybackController::onWorkerEndOfStream);
    connect(m_worker, &media::DecoderWorker::decodeError,
            this, &PlaybackController::onWorkerDecodeError);
    connect(m_worker, &media::DecoderWorker::audioPrimed,
            this, &PlaybackController::onAudioPrimed);
    connect(this, &PlaybackController::requestLookaheadFrames,
            m_worker, &media::DecoderWorker::setLookaheadFrames);

    connect(m_audioOutput.get(), &audio::AudioOutput::deviceError,
            this, [this](const QString& message) {
                qCWarning(log::playback).noquote() << message;
                emit errorOccurred(message);
            });

    m_decodeThread->start();

    m_compareAudioThread = new QThread(this);
    m_compareAudioThread->setObjectName(QStringLiteral("ATK comparison audio"));
    m_compareAudioWorker = new media::CompareAudioWorker(m_audioBuffer);
    m_compareAudioWorker->moveToThread(m_compareAudioThread);
    connect(m_compareAudioThread, &QThread::finished, m_compareAudioWorker, &QObject::deleteLater);
    connect(this, &PlaybackController::requestCompareAudioOpen,
            m_compareAudioWorker, &media::CompareAudioWorker::openSource);
    connect(this, &PlaybackController::requestCompareAudioClose,
            m_compareAudioWorker, &media::CompareAudioWorker::closeSource);
    connect(this, &PlaybackController::requestCompareAudioStart,
            m_compareAudioWorker, &media::CompareAudioWorker::startAt);
    connect(this, &PlaybackController::requestCompareAudioStop,
            m_compareAudioWorker, &media::CompareAudioWorker::stop);
    connect(m_compareAudioWorker, &media::CompareAudioWorker::sourceReady, this,
            [this](qint64, qint64, quint64 generation) {
                if (generation != m_compareAudioGeneration) return;
                m_compareAudioAvailable = true;
                if (m_state == PlayerState::Playing) restartSelectedAudioAt(masterPositionUs());
            });
    connect(m_compareAudioWorker, &media::CompareAudioWorker::sourceUnavailable, this,
            [this](const QString&, quint64 generation) {
                if (generation == m_compareAudioGeneration) m_compareAudioAvailable = false;
            });
    connect(m_compareAudioWorker, &media::CompareAudioWorker::audioPrimed, this,
            [this](int bufferedMs, qint64 masterEpochUs, quint64 generation) {
                if (!m_compareAudioOverride || generation != m_compareAudioGeneration
                    || m_state != PlayerState::Playing) return;
                m_lastAudioEpochUs = masterEpochUs;
                if (m_playbackSpeed != 1.0) return; // silent; video is already on the clock
                if (bufferedMs > 0 && m_audioActive) m_audioOutput->start(masterEpochUs);
                m_monotonicStartNs = monotonicNowNs();
                startDisplayTimer();
            });
    m_compareAudioThread->start();

    // --- Waveform analysis thread -----------------------------------------
    //
    // Separate from the decode thread on purpose. Waveform analysis is a linear
    // scan of the whole file; running it on the decode thread would drag the
    // playback decoder from one end of the media to the other while the user is
    // reviewing a shot. It owns its own AudioSourceReader and its own file
    // handle, so nothing is shared.
    qRegisterMetaType<QVector<media::WaveformPeak>>("QVector<atk::media::WaveformPeak>");

    m_waveformThread = new QThread(this);
    m_waveformThread->setObjectName(QStringLiteral("ATK waveform"));
    m_waveformWorker = new media::WaveformWorker;
    m_waveformWorker->moveToThread(m_waveformThread);
    connect(m_waveformThread, &QThread::finished, m_waveformWorker, &QObject::deleteLater);

    connect(this, &PlaybackController::requestWaveform,
            m_waveformWorker, &media::WaveformWorker::analyse);
    connect(this, &PlaybackController::requestEditAudio,
            m_waveformWorker, &media::WaveformWorker::readEditAudio);
    connect(m_waveformWorker, &media::WaveformWorker::editAudioReady,
            this, &PlaybackController::acceptEditAudio);
    connect(m_waveformWorker, &media::WaveformWorker::peaksReady,
            this, &PlaybackController::onWaveformPeaks);
    connect(m_waveformWorker, &media::WaveformWorker::analysisFinished,
            this, &PlaybackController::onWaveformFinished);
    connect(m_waveformWorker, &media::WaveformWorker::analysisUnavailable,
            this, &PlaybackController::onWaveformUnavailable);

    // Analysis must never compete with playback or scrubbing for the CPU.
    m_waveformThread->start(QThread::LowPriority);

    // --- Scrub audio thread -----------------------------------------------
    //
    // Also separate, and for a sharper reason: M1 ended by making the video
    // decoder keep its position so nearby scrub targets decode forward instead
    // of re-seeking, and that locality is what makes slow scrubbing usable.
    // Pulling audio grains through the same decoder would re-seek it on every
    // mouse move and undo exactly that.
    m_scrubAudioThread = new QThread(this);
    m_scrubAudioThread->setObjectName(QStringLiteral("ATK scrub audio"));
    m_scrubAudioWorker = new media::ScrubAudioWorker;
    m_scrubAudioWorker->moveToThread(m_scrubAudioThread);
    connect(m_scrubAudioThread, &QThread::finished, m_scrubAudioWorker, &QObject::deleteLater);

    connect(this, &PlaybackController::requestScrubSource,
            m_scrubAudioWorker, &media::ScrubAudioWorker::openSource);
    connect(this, &PlaybackController::requestScrubClose,
            m_scrubAudioWorker, &media::ScrubAudioWorker::closeSource);
    connect(this, &PlaybackController::requestStepSamples,
            m_scrubAudioWorker, &media::ScrubAudioWorker::requestSamples);
    connect(this, &PlaybackController::requestScrubGrain,
            m_scrubAudioWorker, &media::ScrubAudioWorker::requestGrain);
    connect(m_scrubAudioWorker, &media::ScrubAudioWorker::grainReady,
            this, &PlaybackController::onScrubGrain);

    m_scrubAudioThread->start();

    m_scrubAudio = std::make_unique<audio::ScrubAudioEngine>(this);

    // Keep the frame rate the display timer paces against current.
    connect(m_timeline, &timeline::TimelineModel::frameRateChanged,
            this, [this](media::FrameRate) {
                if (m_displayTimer->isActive()) {
                    m_displayTimer->setInterval(displayIntervalMs());
                }
            });

    // The extent can arrive after this constructor runs -- the window installs
    // the placeholder extent immediately afterwards, and real media later still.
    // Watching the model keeps the state honest instead of freezing whatever
    // happened to be true at construction time.
    connect(m_timeline, &timeline::TimelineModel::frameCountChanged,
            this, [this](int64_t) { reconcileIdleState(); });

    m_cache.setSourceGeneration(m_generations->currentSource());
    m_queue.setSourceGeneration(m_generations->currentSource());

    reconcileIdleState();
}

PlaybackController::~PlaybackController()
{
    // Shutdown order is deliberate and must not be rearranged:
    //
    //   1. invalidate every outstanding request, so anything still in flight is
    //      already stale and long decode loops abandon their work;
    //   2. stop this side producing or consuming -- timer off, audio device
    //      stopped -- so no UI object is touched again;
    //   3. disconnect delivery, so a queued signal already posted cannot run a
    //      slot on a half-destroyed controller;
    //   4. release FFmpeg on the decode thread, synchronously;
    //   5. join the thread;
    //   6. only then let members be destroyed.
    //
    // Skipping (1) makes shutdown wait for a decode nobody wants. Skipping (3)
    // is a use-after-free waiting for the right timing.
    m_generations->bumpSource();

    haltPlaybackMachinery();

    // The analysis and scrub threads are torn down first: both are pure
    // producers, so silencing them before the decode thread means nothing can
    // deliver into a controller that is already unwinding. Each is cancelled,
    // disconnected, shut down on its own thread, then joined -- the same order
    // the decode thread uses below.
    if (m_scrubAudio) {
        m_scrubAudio->close();
    }

    if (m_scrubAudioThread != nullptr) {
        m_scrubAudioWorker->requestCancel();
        m_scrubAudioWorker->disconnect(this);
        disconnect(this, nullptr, m_scrubAudioWorker, nullptr);
        QMetaObject::invokeMethod(m_scrubAudioWorker, &media::ScrubAudioWorker::shutdown,
                                  Qt::BlockingQueuedConnection);
        m_scrubAudioThread->quit();
        if (!m_scrubAudioThread->wait(5000)) {
            qCWarning(log::playback) << "Scrub audio thread did not stop; terminating";
            m_scrubAudioThread->terminate();
            m_scrubAudioThread->wait(1000);
        }
    }

    if (m_compareAudioThread != nullptr) {
        m_compareAudioWorker->disconnect(this);
        disconnect(this, nullptr, m_compareAudioWorker, nullptr);
        QMetaObject::invokeMethod(m_compareAudioWorker, &media::CompareAudioWorker::shutdown,
                                  Qt::BlockingQueuedConnection);
        m_compareAudioThread->quit();
        if (!m_compareAudioThread->wait(5000)) {
            m_compareAudioThread->terminate(); m_compareAudioThread->wait(1000);
        }
    }

    if (m_waveformThread != nullptr) {
        // Cancelled before the blocking call, or shutdown would wait for a
        // full-file scan to finish.
        m_waveformWorker->requestCancel();
        m_waveformWorker->disconnect(this);
        disconnect(this, nullptr, m_waveformWorker, nullptr);
        QMetaObject::invokeMethod(m_waveformWorker, &media::WaveformWorker::shutdown,
                                  Qt::BlockingQueuedConnection);
        m_waveformThread->quit();
        if (!m_waveformThread->wait(5000)) {
            qCWarning(log::playback) << "Waveform thread did not stop; terminating";
            m_waveformThread->terminate();
            m_waveformThread->wait(1000);
        }
    }

    if (m_decodeThread != nullptr) {
        m_worker->disconnect(this);
        disconnect(this, nullptr, m_worker, nullptr);

        // Blocking so FFmpeg teardown finishes on the thread that owns it
        // before that thread is asked to exit.
        QMetaObject::invokeMethod(m_worker, &media::DecoderWorker::shutdown,
                                  Qt::BlockingQueuedConnection);

        m_decodeThread->quit();
        if (!m_decodeThread->wait(5000)) {
            qCWarning(log::playback) << "Decode thread did not stop in time; terminating";
            m_decodeThread->terminate();
            m_decodeThread->wait(1000);
        }
    }
}

// ---------------------------------------------------------------------------
// M2: waveform analysis and audio scrubbing
// ---------------------------------------------------------------------------

int64_t PlaybackController::mediaTimeForFrame(int64_t frame) const
{
    if (frame >= 0 && frame < m_metadata.presentationTicks.size()) {
        const auto base = m_metadata.videoTimeBase;
        return media::ffmpeg::ptsToMicroseconds(
            m_metadata.presentationTicks.at(frame) - m_metadata.videoStartTime,
            {base.numerator, base.denominator});
    }
    // Both the video preview and the scrub audio go through here. Deriving
    // audio position from a nominal fps while video used the real rational rate
    // would put the sound a frame or two off the picture on 23.976 material --
    // which for lip-sync review is the whole thing being wrong.
    const media::FrameRate rate = effectiveFrameRate();
    if (!rate.isValid()) {
        return 0;
    }
    const AVRational avRate{ rate.numerator, rate.denominator };
    return media::ffmpeg::frameIndexToMicroseconds(std::max<int64_t>(0, frame), avRate);
}

void PlaybackController::setAudioScrubEnabled(bool enabled)
{
    if (m_audioScrubEnabled == enabled) {
        return;
    }
    m_audioScrubEnabled = enabled;
    if (!enabled && m_reviewAudioForScrub) cancelReviewAudio();
    qCInfo(log::playback) << "Audio scrub" << (enabled ? "enabled" : "disabled");
}

void PlaybackController::setFrameStepAudioEnabled(bool enabled)
{
    if (m_frameStepAudioEnabled == enabled) return;
    m_frameStepAudioEnabled = enabled;
    if (!enabled && !m_reviewAudioForScrub) cancelReviewAudio();
    qCInfo(log::playback) << "Frame-step audio" << (enabled ? "enabled" : "disabled");
}

void PlaybackController::cancelReviewAudio()
{
    ++m_scrubAudioSequence; // invalidates any grain already crossing threads
    m_scrubAudioPlayedSequence = m_scrubAudioSequence;
    if (m_scrubAudioWorker) m_scrubAudioWorker->supersedeBefore(m_scrubAudioSequence);
    if (m_scrubAudio) m_scrubAudio->flush();
}

void PlaybackController::requestScrubAudioAt(int64_t frame)
{
    if (hasEditReview()) {
        if (m_lastScrubAudioFrame >= 0 && frame != m_lastScrubAudioFrame)
            m_scrubAudioReversed = frame < m_lastScrubAudioFrame;
        m_lastScrubAudioFrame = frame;
        reviewEditAudio(frame, m_scrubAudioReversed, true);
        return;
    }
    const bool selectedHasAudio = m_compareAudioOverride ? m_compareAudioAvailable : m_metadata.hasAudio;
    if (!m_audioScrubEnabled || !m_hasMedia || !selectedHasAudio) {
        qCDebug(log::playback) << "Scrub audio skipped: enabled" << m_audioScrubEnabled
                               << "hasMedia" << m_hasMedia
                               << "hasAudio" << m_metadata.hasAudio;
        return;
    }
    if (!m_scrubAudio || !m_scrubAudio->isOpen() || m_scrubAudio->isMuted()) {
        qCDebug(log::playback) << "Scrub audio skipped: engine"
                               << (m_scrubAudio != nullptr)
                               << "open" << (m_scrubAudio && m_scrubAudio->isOpen())
                               << "muted" << (m_scrubAudio && m_scrubAudio->isMuted());
        return;
    }

    // Direction comes from the pointer's own movement rather than from any
    // decoder state, so it is correct even when the picture is still catching up.
    if (m_lastScrubAudioFrame >= 0 && frame != m_lastScrubAudioFrame) {
        m_scrubAudioReversed = frame < m_lastScrubAudioFrame;
    }
    m_lastScrubAudioFrame = frame;

    const int64_t sourceAUs = mediaTimeForFrame(frame);
    const int64_t mediaUs = m_compareAudioOverride
        ? comparisonProviderTimeUs(sourceAUs) : sourceAUs + media::primaryAudioOffsetUs(m_metadata) + m_metadata.sequenceMixOffsetUs;
    if (mediaUs < 0) {
        // Do not preview the first sound while dragging through a silent lead-in.
        cancelReviewAudio();
        return;
    }
    const auto sequence = beginReviewAudio(mediaUs, m_scrubAudioReversed, true);
    emit requestScrubGrain(mediaUs, audio::ScrubAudioEngine::kGrainDurationUs,
                           sequence, m_generations->currentSource());
}

void PlaybackController::requestFrameStepAudioAt(const media::VideoFrame& frame, bool backwards)
{
    if (hasEditReview()) {
        reviewEditAudio(frame.frameIndex, backwards && m_reverseStepSound, false);
        return;
    }
    const bool hasAudio = m_compareAudioOverride ? m_compareAudioAvailable : m_metadata.hasAudio;
    if (!m_frameStepAudioEnabled || !m_hasMedia || !hasAudio || !m_scrubAudio
        || m_scrubAudio->isMuted() || m_scrubbing || isPlaying()) return;

    const int64_t offset = m_compareAudioOverride
        ? m_compareAudioProviderOriginUs - m_compareAudioMasterOriginUs
        : media::primaryAudioOffsetUs(m_metadata) + m_metadata.sequenceMixOffsetUs;
    const auto sequence = beginReviewAudio(frame.ptsUs + offset,
                                           backwards && m_reverseStepSound, false);
    if (!m_scrubAudio->isOpen()) return;
    const auto range = media::frameAudioRange(frame, m_metadata,
                                               m_scrubAudio->format().sampleRate, offset);
    if (range.end > range.first)
        emit requestStepSamples(range.first, range.end, sequence, m_generations->currentSource());
}

quint64 PlaybackController::beginReviewAudio(qint64 mediaUs, bool reversed, bool timelineScrub)
{
    m_reviewAudioForScrub = timelineScrub;
    m_scrubAudioReversed = reversed;
    m_scrubAudioRequestNs = monotonicNowNs();
    const quint64 sequence = ++m_scrubAudioSequence;
    m_scrubAudioWorker->supersedeBefore(sequence);
    emit reviewAudioRequested(mediaUs, reversed, sequence);
    return sequence;
}

void PlaybackController::configureScrubOutput(const media::AudioFormat& format)
{
    if (!m_scrubAudio) return;
    if (!m_scrubAudio->isOpen() || m_scrubAudio->format() != format)
        m_scrubAudio->open(format);
    m_scrubAudio->setVolume(m_audioOutput->volume());
    m_scrubAudio->setMuted(m_audioOutput->isMuted());
}

void PlaybackController::onScrubGrain(const QByteArray& pcm, qint64 requestedUs,
                                      qint64 actualStartUs, quint64 sequence,
                                      quint64 sourceGeneration)
{
    if (!m_generations->isCurrentSource(sourceGeneration)) {
        return;
    }
    // A grain decoded before a newer one but delivered after it would be heard
    // out of order, so anything older than what has already played is dropped.
    if (sequence != m_scrubAudioSequence || sequence <= m_scrubAudioPlayedSequence) {
        return;
    }
    const bool allowed = m_reviewAudioForScrub
        ? (m_scrubbing && m_audioScrubEnabled)
        : (!m_scrubbing && m_frameStepAudioEnabled && m_state != PlayerState::Playing);
    if (!allowed || !m_scrubAudio) {
        return;
    }

    m_scrubAudioPlayedSequence = sequence;
    m_scrubAudio->submitGrain(pcm, m_scrubAudioReversed);

    // Reported per grain at debug level: the gap between the requested media
    // position and where the audio really begins is the number that says
    // whether what you hear belongs to the frame you are pointing at.
    const int64_t latencyMs = (monotonicNowNs() - m_scrubAudioRequestNs) / 1'000'000;
    const int64_t offsetUs = actualStartUs - requestedUs;
    qCDebug(log::playback).noquote()
        << QStringLiteral("Scrub grain seq %1 requested %2 us actual %3 us "
                          "offset %4 us latency %5 ms")
               .arg(sequence).arg(requestedUs).arg(actualStartUs)
               .arg(offsetUs).arg(latencyMs)
        << (m_scrubAudioReversed ? "reversed" : "forward");
}

void PlaybackController::startWaveformAnalysis(const QString& filePath, bool sourceHasAudio,
                                               qint64 timeOffsetUs,
                                               quint64 selectionGeneration,
                                               const QByteArray& expectedIdentity)
{
    const quint64 waveformGeneration = ++m_waveformGeneration;
    // Cancel whatever is running before the new source generation is announced,
    // so peaks from the previous file cannot be attributed to this one.
    if (m_waveformWorker != nullptr) {
        m_waveformWorker->requestAnalysis(waveformGeneration);
    }

    m_waveform.clear();
    m_waveform.setSourceGeneration(waveformGeneration);
    m_waveformSourcePath = filePath;
    m_waveformTimeOffsetUs = timeOffsetUs;
    m_waveformSelectionGeneration = selectionGeneration;
    emit waveformSourceChanged(timeOffsetUs, waveformGeneration);
    emit waveformChanged();

    if (m_waveformWorker != nullptr && sourceHasAudio && !filePath.isEmpty()) {
        emit waveformAnalysingChanged(true);
        emit requestWaveform(filePath, waveformGeneration, expectedIdentity);
    } else {
        emit waveformAnalysingChanged(false);
    }
}

void PlaybackController::setComparisonWaveformSource(const QString& path, bool sourceHasAudio,
                                                     qint64 providerOriginUs,
                                                     qint64 masterOriginUs,
                                                     quint64 selectionGeneration,
                                                     const QByteArray& expectedIdentity)
{
    startWaveformAnalysis(path, sourceHasAudio, providerOriginUs - masterOriginUs,
                          selectionGeneration, expectedIdentity);
}

void PlaybackController::clearComparisonWaveformSource(quint64 selectionGeneration)
{
    startWaveformAnalysis(m_metadata.isReviewSequence ? m_metadata.sequenceMix : m_metadata.filePath,
                          m_metadata.hasAudio, m_metadata.sequenceMixOffsetUs, selectionGeneration,
                          m_metadata.fileIdentity);
}

void PlaybackController::updateComparisonWaveformMapping(qint64 timeOffsetUs,
                                                         quint64 selectionGeneration)
{
    if (m_waveformTimeOffsetUs == timeOffsetUs
        && m_waveformSelectionGeneration == selectionGeneration) return;
    m_waveformTimeOffsetUs = timeOffsetUs;
    m_waveformSelectionGeneration = selectionGeneration;
    emit waveformSourceChanged(timeOffsetUs, m_waveformGeneration);
    emit waveformChanged();
}

void PlaybackController::onWaveformPeaks(const QVector<media::WaveformPeak>& peaks,
                                         quint64 sourceGeneration)
{
    // Peaks outstanding from a previous file must never be drawn under the
    // current one.
    if (m_waveform.sourceGeneration() != sourceGeneration
        || sourceGeneration != m_waveformGeneration) {
        return;
    }

    m_waveform.appendBaseBuckets(peaks);
    emit waveformChanged();
}

void PlaybackController::onWaveformFinished(qint64 totalUs, quint64 sourceGeneration)
{
    if (m_waveform.sourceGeneration() != sourceGeneration
        || sourceGeneration != m_waveformGeneration) {
        return;
    }

    m_waveform.setComplete(true);
    emit waveformAnalysingChanged(false);
    qCInfo(log::playback).noquote()
        << QStringLiteral("Waveform complete: %1 s covered, %2 KB held")
               .arg(totalUs / 1'000'000.0, 0, 'f', 2)
               .arg(m_waveform.memoryBytes() / 1024);
    emit waveformChanged();
}

void PlaybackController::onWaveformUnavailable(const QString& reason,
                                               quint64 sourceGeneration)
{
    if (m_waveform.sourceGeneration() != sourceGeneration
        || sourceGeneration != m_waveformGeneration) {
        return;
    }
    // Media without audio is ordinary; the timeline simply shows no waveform.
    qCDebug(log::playback).noquote() << "No waveform:" << reason;
    emit waveformAnalysingChanged(false);
    m_waveform.clear();
    m_waveform.setSourceGeneration(sourceGeneration);
    emit waveformChanged();
}

void PlaybackController::reconcileIdleState()
{
    const bool hasExtent = m_timeline->frameCount() > 0;

    // Only the two idle states are reconciled. Playing, Paused, Seeking,
    // Loading and Error are all mid-operation or user-visible outcomes, and
    // overwriting them from a model signal would lose information.
    if (hasExtent && m_state == PlayerState::Empty) {
        setState(PlayerState::Ready);
    } else if (!hasExtent && m_state == PlayerState::Ready) {
        setState(PlayerState::Empty);
    }
}

void PlaybackController::haltPlaybackMachinery()
{
    m_displayTimer->stop();
    emit requestStopPlayback();
    if (m_audioOutput) {
        m_audioOutput->stop();
    }
    if (m_compareAudioOverride) emit requestCompareAudioStop(++m_compareAudioGeneration);
}

// ---------------------------------------------------------------------------
// Media
// ---------------------------------------------------------------------------

void PlaybackController::closeAudioReaders()
{
    // A silent clip, a still, or a failed open will never send a replacement
    // scrub source. Explicitly close the old one even in those cases.
    emit requestScrubClose();
    startWaveformAnalysis({}, false, 0, 0);
    if (m_compareAudioOverride) {
        emit requestCompareAudioClose(++m_compareAudioGeneration);
        m_compareAudioOverride = false;
        m_compareAudioAvailable = false;
        m_compareAudioPath.clear();
        emit requestPrimaryAudioEnabled(true);
    }
}

void PlaybackController::openMedia(const QString& filePath,
                                   const media::ImageSourceOptions& still, media::VideoColorMode colorMode)
{
    qCInfo(log::playback).noquote() << "Opening media:" << filePath;
    const auto generation = beginOpen();
    emit requestOpen(filePath, generation, still, m_preferHardware, colorMode);
}

void PlaybackController::openSequence(std::shared_ptr<const media::SequenceSource> source)
{
    const auto generation = beginOpen();
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, generation, source = std::move(source)] {
        worker->openSequence(source, generation);
    }, Qt::QueuedConnection);
}

quint64 PlaybackController::beginOpen()
{
    detachEditReview(false);
    emit authoritativeNavigationStarted();
    cancelNavigation();
    cancelReviewAudio();

    // A new source invalidates every outstanding request and every cached
    // frame at once. Bumping first means results already in flight from the
    // previous file are stale before they can arrive.
    const quint64 sourceGeneration = m_generations->bumpSource();

    // Tear the previous session down completely before the new one starts, so
    // nothing from the old file survives into the new one.
    haltPlaybackMachinery();
    closeAudioReaders();
    m_audioActive = false;
    m_cache.setSourceGeneration(sourceGeneration);
    m_queue.setSourceGeneration(sourceGeneration);
    m_currentFrame = media::VideoFrame{};
    m_droppedFrames = 0;
    m_errorMessage.clear();
    m_pendingSeekFrame = -1;
    m_resumeAfterSeek = false;
    m_finishAfterSeek = false;
    m_playbackEpochDirty = false;
    m_playbackReanchorInProgress = false;
    m_scrubbing = false;
    m_scrubDecodeInFlight = false;
    m_scrubFinalPending = false;
    m_latestScrubFrame = -1;
    resetNavigationTarget();

    setState(PlayerState::Loading);
    emit loadingChanged(true);

    return sourceGeneration;
}

void PlaybackController::setVideoColorMode(media::VideoColorMode mode)
{
    if (!m_hasMedia || m_metadata.isStillImage || m_metadata.isImageSequence) return;
    // Reuse the exact-seek path so the old playback queue and any outstanding
    // decodes are superseded, without reopening the clip or losing its range.
    m_cache.clear();
    emit requestVideoColorMode(mode);
    seekFrame(m_pendingSeekFrame >= 0 ? m_pendingSeekFrame : m_timeline->currentFrame());
}

void PlaybackController::closeMedia()
{
    detachEditReview(false);
    cancelReviewAudio();
    emit authoritativeNavigationStarted();
    cancelNavigation();
    const quint64 sourceGeneration = m_generations->bumpSource();

    haltPlaybackMachinery();
    closeAudioReaders();
    emit requestClose();

    m_audioActive = false;
    m_cache.setSourceGeneration(sourceGeneration);
    m_queue.setSourceGeneration(sourceGeneration);
    m_currentFrame = media::VideoFrame{};
    m_hasMedia = false;
    m_metadata = media::MediaMetadata{};
    m_droppedFrames = 0;
    m_playbackEpochDirty = false;
    m_playbackReanchorInProgress = false;
    m_scrubbing = false;
    m_scrubDecodeInFlight = false;
    m_scrubFinalPending = false;
    resetNavigationTarget();

    m_timeline->reset();

    emit mediaClosed();
    setState(PlayerState::Empty);
}

void PlaybackController::updateMediaPath(const QString& oldPath, const QString& newPath)
{
    if (oldPath.isEmpty() || newPath.isEmpty()) return;
    if (!m_compareAudioOverride && m_waveformSourcePath == oldPath) m_waveformSourcePath = newPath;
    if (m_metadata.filePath == oldPath) {
        m_metadata.filePath = newPath;
        m_metadata.fileName = QFileInfo(newPath).fileName();
    }
}

void PlaybackController::onWorkerMediaOpened(const media::MediaMetadata& metadata,
                                             quint64 sourceGeneration)
{
    // A newer open superseded this one while it was being probed.
    if (!m_generations->isCurrentSource(sourceGeneration)) {
        qCDebug(log::playback) << "Ignoring open result from superseded source generation";
        return;
    }

    m_metadata = metadata;
    m_hasMedia = true;
    // Wait for the video reader's actual identity before opening a second
    // handle. The original name may already refer to another take.
    if (!m_compareAudioOverride) clearComparisonWaveformSource(sourceGeneration);
    emit loadingChanged(false);

    // Real media replaces the placeholder extent entirely; setFrameCount()
    // clears the placeholder marking on the model.
    m_timeline->setFrameRate(metadata.frameRate);
    m_timeline->setFrameCount(std::max<int64_t>(metadata.frameCount, 0));
    m_timeline->fitViewport();
    m_timeline->clearPlaybackRange();
    m_timeline->setCurrentFrame(0);
    resetNavigationTarget();

    // Size the playback queue for this media. A fixed byte budget that suits
    // 1080p leaves 4K with room for only two frames of lookahead, which is not
    // enough to absorb any decode variation at all.
    m_decodedFrameBytes = metadata.resolution.isEmpty() ? 0
        : int64_t(metadata.resolution.width()) * metadata.resolution.height() * 4;
    m_queue.setBudgetBytes(std::max(media::PlaybackQueue::kDefaultBudgetBytes,
                                    m_decodedFrameBytes * kQueueReserveFrames));
    qCDebug(log::playback) << "Playback queue budget"
                           << (m_queue.budgetBytes() / (1024 * 1024)) << "MB";

    // Open the device now so the decoder can be told the exact format to
    // resample to. A machine with no audio device simply plays video.
    if (m_compareAudioOverride) {
        emit requestPrimaryAudioEnabled(false);
    } else if (metadata.hasAudio) {
        if (m_audioOutput->open(metadata.audioSampleRate, metadata.audioChannelCount)) {
            const media::AudioFormat format = m_audioOutput->actualFormat();
            m_audioActive = true;
            emit requestConfigureAudio(format.sampleRate, format.channelCount);
        } else {
            m_audioActive = false;
            qCInfo(log::playback) << "Playing without audio: no usable output device";
        }
    } else {
        m_audioActive = false;
    }

    // Scrub audio uses the same device format as playback, so cached grains
    // never need re-resampling and the two paths sound identical.
    if (!m_compareAudioOverride && metadata.hasAudio) {
        const media::AudioFormat scrubFormat = m_audioActive
            ? m_audioOutput->actualFormat()
            : media::AudioFormat{ 48000, 2, 2 };

        configureScrubOutput(scrubFormat);
        if (m_scrubAudio && m_scrubAudio->isOpen()) {
            emit requestScrubSource(metadata.isReviewSequence ? metadata.sequenceMix : metadata.filePath,
                                    scrubFormat.sampleRate,
                                    scrubFormat.channelCount, sourceGeneration, metadata.fileIdentity);
        }
    }

    qCInfo(log::playback).noquote()
        << "Media ready:" << metadata.fileName
        << "frames" << metadata.frameCount
        << (metadata.hasExactFrameCount() ? "(exact)" : "(estimated)")
        << "duration" << metadata.durationSeconds() << "s";

    setState(PlayerState::Ready);
    emit mediaOpened(metadata);
}

void PlaybackController::onWorkerMediaOpenFailed(const QString& message,
                                                 quint64 sourceGeneration)
{
    if (!m_generations->isCurrentSource(sourceGeneration)) {
        return;
    }

    emit loadingChanged(false);
    m_hasMedia = false;
    m_metadata = media::MediaMetadata{};
    m_currentFrame = media::VideoFrame{};
    m_cache.clear();
    m_timeline->reset();
    setError(message);
}

// ---------------------------------------------------------------------------
// Frame delivery
// ---------------------------------------------------------------------------

void PlaybackController::onWorkerFrameReady(const media::VideoFrame& frame,
                                            quint64 requestGeneration)
{
    if (!frame.isValid()) {
        return;
    }

    // Two independent checks, because they catch different things. The source
    // check rejects a frame from a file that is no longer open. The request
    // check rejects a frame that was correct for a seek the user has already
    // moved on from -- without it, releasing a drag can be followed by the
    // picture jumping back to an earlier position as late results land.
    if (!m_generations->isCurrentSource(frame.sourceGeneration)) {
        return;
    }
    if (!m_generations->isCurrentRequest(requestGeneration)) {
        qCDebug(log::playback) << "Dropping stale frame" << frame.frameIndex;
        return;
    }

    ++m_decodedFrames;
    const bool editLookahead = m_edit.requested.remove(frame.frameIndex) && isPlaying();
    m_cache.insert(frame);

    // The first real picture may carry an additional RGBX64 buffer. Include
    // it before inserting any lookahead, even if Play preceded frame zero.
    if (frame.sizeInBytes() > m_decodedFrameBytes) {
        m_decodedFrameBytes = frame.sizeInBytes();
        m_queue.setBudgetBytes(std::max(media::PlaybackQueue::kDefaultBudgetBytes,
                                        m_decodedFrameBytes * kQueueReserveFrames));
        if (isPlaying()) {
            m_lookaheadFrames = computeLookaheadFrames();
            emit requestLookaheadFrames(m_lookaheadFrames);
        }
    }

    // The displayed picture already has a strong reference in m_currentFrame.
    // Reserve every queue slot for the requested lookahead, especially at 4K.
    if (editLookahead || frame.frameIndex > m_timeline->currentFrame()) {
        m_queue.insert(frame);
    }

    if (m_scrubDecodeInFlight && requestGeneration == m_scrubRequestGeneration) {
        m_scrubDecodeInFlight = false;
        qCDebug(log::playback) << "Scrub decoded" << frame.frameIndex
                               << "target" << m_scrubDecodeTarget
                               << "latency ms"
                               << (monotonicNowNs() - m_scrubDecodeStartNs) / 1'000'000;

        // During a drag an intermediate result is useful unless a newer target
        // was already displayed from cache. On release only the exact final
        // target may settle the operation.
        if ((!m_scrubFinalPending || frame.frameIndex == m_latestScrubFrame)
            && m_currentFrame.frameIndex != m_latestScrubFrame) {
            presentFrame(frame);
        }

        if (frame.frameIndex != m_latestScrubFrame) {
            dispatchScrubDecode();
        } else {
            finishScrubIfReady();
        }
        return;
    }

    if (m_navigationDecodeInFlight
        && requestGeneration == m_navigationRequestGeneration) {
        m_navigationDecodeInFlight = false;
        qCDebug(log::playback) << "Navigation decoded" << frame.frameIndex
                               << "target" << m_navigationDecodeTarget
                               << "latency ms"
                               << (monotonicNowNs() - m_navigationRequestStartNs) / 1'000'000
                               << "outstanding" << m_navigationDecodeTargets.size();
        enqueueNavigationPresentation(frame);
        dispatchNavigationDecode();
        finishNavigationIfReady();
        return;
    }

    // A frame arriving for the position a seek asked for completes that seek.
    if (m_pendingSeekFrame >= 0 && frame.frameIndex == m_pendingSeekFrame) {
        m_pendingSeekFrame = -1;
        presentFrame(frame);

        if (m_finishAfterSeek) {
            m_finishAfterSeek = false;
            m_resumeAfterSeek = false;
            finishPlayback();
        } else if (m_resumeAfterSeek) {
            m_resumeAfterSeek = false;
            play();
        } else if (m_state == PlayerState::Seeking) {
            setState(PlayerState::Ready);
        }
        return;
    }

    // Outside playback, the first frame of a newly opened file is what the
    // viewer should show.
    if (m_state == PlayerState::Ready && !m_currentFrame.isValid()) {
        presentFrame(frame);
    }
}

void PlaybackController::onWorkerFrameFailed(qint64 frameIndex, const QString& message,
                                             quint64 requestGeneration)
{
    if (!m_generations->isCurrentRequest(requestGeneration)) {
        // Expected whenever a request was cancelled mid-decode; not an error.
        return;
    }

    if (m_edit.requested.remove(frameIndex) && hasEditReview() && isPlaying()) {
        pause();
        emit errorOccurred(message);
        return;
    }
    if (m_scrubDecodeInFlight && requestGeneration == m_scrubRequestGeneration) {
        m_scrubDecodeInFlight = false;
        if (frameIndex != m_latestScrubFrame) {
            dispatchScrubDecode();
        } else {
            finishScrubIfReady();
        }
        return;
    }
    if (m_navigationDecodeInFlight
        && requestGeneration == m_navigationRequestGeneration) {
        m_navigationDecodeInFlight = false;
        qCWarning(log::playback).noquote()
            << "Navigation frame" << frameIndex << "failed:" << message;
        dispatchNavigationDecode();
        finishNavigationIfReady();
        return;
    }

    qCWarning(log::playback).noquote()
        << "Frame" << frameIndex << "failed:" << message;

    if (m_pendingSeekFrame == frameIndex) {
        m_pendingSeekFrame = -1;
        m_resumeAfterSeek = false;
        m_finishAfterSeek = false;
        m_playbackReanchorInProgress = false;
        if (m_state == PlayerState::Seeking) {
            setState(PlayerState::Ready);
        }
    }
}

void PlaybackController::onWorkerEndOfStream(quint64 requestGeneration)
{
    if (!m_generations->isCurrentRequest(requestGeneration)) {
        return;
    }

    // The decoder having no more frames is NOT the end of playback. On a short
    // clip the worker decodes everything within milliseconds of pressing play,
    // long before the playhead has shown any of it. Ending here would cut a
    // two-second clip off after a fraction of a second.
    //
    // Playback ends when the *playhead* reaches the end, which the display tick
    // decides. All this does is record that no further frames are coming.
    qCDebug(log::playback) << "Decoder reached end of stream";
    m_decoderAtEnd = true;
}

void PlaybackController::finishPlayback()
{
    if (m_loopEnabled) {
        qCDebug(log::playback) << "Playhead reached the end; looping";
        m_decoderAtEnd = false;
        m_presentedFrames = 0;
        m_decodedFrames = 0;
        m_perfWindowStartNs = monotonicNowNs();
        m_cache.resetCounters();
        if (hasEditReview()) {
            m_edit.position = 0;
            haltPlaybackMachinery();
            m_queue.clear();
            m_navigationFrame = playbackFirstFrame();
            m_playbackReanchorInProgress = true;
            seekAndShow(m_navigationFrame, true);
        } else {
            restartPlaybackAtFrame(m_timeline->effectiveStartFrame());
        }
        return;
    }

    qCInfo(log::playback) << "Playback reached the end";
    haltPlaybackMachinery();
    m_generations->bumpRequest();

    const int64_t last = effectiveLastFrame();
    if (last >= 0 && m_currentFrame.frameIndex != last) {
        // Settle on the final frame, displaying it if it is still cached.
        if (const media::VideoFrame* cached = m_cache.find(last)) {
            presentFrame(*cached);
        } else {
            m_timeline->setCurrentFrame(last);
        }
    }
    resetNavigationTarget();
    setState(PlayerState::Ended);
}

void PlaybackController::restartPlaybackAtFrame(int64_t frame)
{
    const int64_t target = std::clamp(frame, m_timeline->effectiveStartFrame(),
                                     m_timeline->effectiveEndFrame());
    qCInfo(log::playback) << "Preparing synchronized playback restart"
                          << "logical" << m_timeline->currentFrame()
                          << "range" << m_timeline->effectiveStartFrame()
                          << m_timeline->effectiveEndFrame()
                          << "target" << target
                          << "generation" << m_generations->currentRequest();

    haltPlaybackMachinery();
    m_queue.clear();
    m_navigationFrame = target;
    m_playbackEpochDirty = true;
    m_playbackReanchorInProgress = true;

    if (inPlaceholderMode()) {
        m_timeline->setCurrentFrame(target);
        setState(PlayerState::Paused);
        play();
        return;
    }

    // keepPlaying=true deliberately bypasses the idle cache shortcut. The
    // worker returns the authoritative decoded PTS, then onWorkerFrameReady()
    // presents it and calls play(), which derives both video and audio from
    // that exact epoch.
    seekAndShow(target, true);
}

void PlaybackController::onReviewRangeChanged()
{
    if (editOnly()) return;
    if (m_applyingReviewRange) return;
    if (m_state != PlayerState::Playing) {
        // Placeholder playback has no decoder or audio epoch to invalidate.
        if (inPlaceholderMode()) return;
        const bool mutableReviewState = m_state == PlayerState::Ready
            || m_state == PlayerState::Paused || m_state == PlayerState::Ended
            || m_state == PlayerState::Seeking;
        if (!mutableReviewState) return;
        m_playbackEpochDirty = true;
        m_playbackReanchorInProgress = false;
        qCInfo(log::playback) << "Review range changed; playback epoch dirty"
                              << m_timeline->effectiveStartFrame()
                              << m_timeline->effectiveEndFrame()
                              << "current" << m_timeline->currentFrame()
                              << "generation" << m_generations->currentRequest();
        return;
    }

    const int64_t current = m_timeline->currentFrame();
    const int64_t start = m_timeline->effectiveStartFrame();
    const int64_t end = m_timeline->effectiveEndFrame();
    if (hasEditReview() && current >= start && current <= end && m_edit.end != end + 1) {
        // Refill the sink too. It may already contain frames after the new OUT.
        pause();
        m_playbackReanchorInProgress = true;
        play();
        return;
    }
    if (current >= start && current <= end) return;

    if (m_loopEnabled || current < start) {
        seekFrame(start);
        return;
    }

    // Loop-off range contraction beyond the playhead settles on the new
    // inclusive final frame and stops there.
    haltPlaybackMachinery();
    m_generations->bumpRequest();
    m_navigationFrame = end;
    seekAndShow(end, false);
    setState(PlayerState::Ended);
}

void PlaybackController::activateReviewRange(int64_t startFrame, int64_t endFrame)
{
    const bool continuePlaying = isPlaying();
    m_applyingReviewRange = true;
    setPlaybackRange(startFrame, endFrame);
    m_applyingReviewRange = false;
    const int64_t start = m_timeline->effectiveStartFrame();
    if (continuePlaying) restartPlaybackAtFrame(start);
    else seekFrame(start);
}

void PlaybackController::skipBySeconds(int seconds)
{
    const media::FrameRate rate = effectiveFrameRate();
    if (!rate.isValid() || m_timeline->frameCount() <= 0) return;
    if (editOnly()) {
        const auto delta = qRound64(double(seconds) * rate.toDouble());
        const auto target = std::clamp<qint64>(std::max<qint64>(0, editPosition()) + delta,
                                              0, m_edit.path.length() - 1);
        m_edit.position = target;
        seekFrame(m_edit.path.sourceAt(target));
        return;
    }
    const int64_t currentUs = mediaTimeForFrame(m_timeline->currentFrame());
    const int64_t targetUs = currentUs + static_cast<int64_t>(seconds) * 1'000'000;
    const long double scaled = static_cast<long double>(targetUs) * rate.numerator
        / (1'000'000.0L * rate.denominator);
    const int64_t frame = static_cast<int64_t>(std::llround(scaled));
    seekFrame(frame);
}

void PlaybackController::onAudioPrimed(int bufferedMs, qint64 mediaOriginUs,
                                       quint64 requestGeneration)
{
    if (m_compareAudioOverride || hasEditReview()) return;
    if (!m_generations->isCurrentRequest(requestGeneration)
        || m_state != PlayerState::Playing) {
        return;
    }

    // The worker's preroll epoch is authoritative even on a headless machine
    // with no output device. Record it before the device guard so sync tests
    // verify decoded audio timing rather than the availability of QAudioSink.
    // Only an active device may alter the master playback clock or start audio.
    if (mediaOriginUs >= 0) {
        m_lastAudioEpochUs = mediaOriginUs;
    }
    // Away from normal speed video already runs on the monotonic clock (see
    // play()); the primed audio is not played.
    if (!m_audioActive || m_playbackSpeed != 1.0) return;

    qCInfo(log::playback).noquote()
        << QStringLiteral("Starting audio output with %1 ms primed").arg(bufferedMs);

    if (bufferedMs <= 0) {
        // Nothing to play. Video continues on the monotonic clock rather than
        // waiting on audio that is not coming.
        qCWarning(log::playback)
            << "Audio could not be primed; continuing with video-only timing";
        m_monotonicStartNs = monotonicNowNs();
        m_playbackEpochDirty = false;
        m_playbackReanchorInProgress = false;
        startDisplayTimer();
        return;
    }

    if (mediaOriginUs >= 0) {
        m_playbackStartUs = mediaOriginUs;
    }
    m_playbackEpochDirty = false;
    m_playbackReanchorInProgress = false;
    qCDebug(log::playback) << "Playback epoch media us" << m_playbackStartUs;
    m_audioOutput->start(m_playbackStartUs, m_prepareFrames);
    m_monotonicStartNs = monotonicNowNs();
    startDisplayTimer();
}

void PlaybackController::onWorkerDecodeError(const QString& message)
{
    qCWarning(log::playback).noquote() << "Decode error:" << message;
    emit errorOccurred(message);
}

void PlaybackController::presentFrame(media::VideoFrame frame, std::chrono::steady_clock::time_point deadline)
{
    m_currentFrame = frame;
    m_frameDeadline = deadline;
    ++m_presentedFrames;

    // Take the implicitly shared picture by value before releasing its slot.
    // The independent cache still serves backward steps.
    if (editOnly() && isPlaying()) m_queue.discardFrame(frame.frameIndex);
    else m_queue.discardUpTo(frame.frameIndex + 1);

    m_timeline->setCurrentFrame(frame.frameIndex);
    emit frameChanged(frame);
}

void PlaybackController::presentNextNavigationFrame()
{
    if (m_navigationPresentationFrames.empty()) {
        finishNavigationIfReady();
        return;
    }

    auto [frame, editOffset] = std::move(m_navigationPresentationFrames.front());
    m_navigationPresentationFrames.pop_front();
    const bool backwards = editOnly() ? editOffset < editPosition() : frame.frameIndex < m_currentFrame.frameIndex;
    const bool moved = editOnly() ? editOffset != editPosition() : frame.frameIndex != m_currentFrame.frameIndex;
    if (editOnly()) m_edit.position = editOffset;
    if (backwards && frame.frameIndex + 1 == m_currentFrame.frameIndex
        && m_currentFrame.ptsTicks > frame.ptsTicks && frame.ptsTicks != AV_NOPTS_VALUE) {
        frame.durationTicks = m_currentFrame.ptsTicks - frame.ptsTicks;
        frame.hasNextTimestamp = true;
    }
    presentFrame(frame);
    // Coalesced key repeats must never play audio for a picture we skipped.
    if (moved && frame.sourceGeneration == m_generations->currentSource())
        requestFrameStepAudioAt(frame, backwards);
    qCDebug(log::playback) << "Navigation presented" << frame.frameIndex
                           << "logical target" << m_navigationFrame
                           << "queued" << m_navigationPresentationFrames.size();

    if (!m_navigationPresentationFrames.empty()) {
        m_navigationTimer->start(kNavigationPresentationIntervalMs);
    } else {
        finishNavigationIfReady();
    }
}

void PlaybackController::resetNavigationTarget()
{
    m_navigationFrame = m_timeline ? m_timeline->currentFrame() : 0;
    if (editOnly()) m_edit.navigation = editPosition();
}

bool PlaybackController::navigationIsActive() const
{
    return m_navigationDecodeInFlight
        || !m_navigationDecodeTargets.empty()
        || !m_navigationPresentationFrames.empty()
        || (m_navigationTimer && m_navigationTimer->isActive());
}

void PlaybackController::anchorNavigationToCurrentFrameIfIdle()
{
    // A completed playback/seek/scrub sequence may have moved the presented
    // frame far from the last logical step target. An outstanding seek (e.g.
    // a marker jump) already set the logical target, even if the viewer still
    // shows the old picture. Keep that target for keys pressed in the meantime.
    const bool pendingSeek = m_state == PlayerState::Seeking && m_pendingSeekFrame >= 0;
    if (!pendingSeek && !navigationIsActive()) resetNavigationTarget();
}

int PlaybackController::computeLookaheadFrames() const
{
    const media::FrameRate rate = effectiveFrameRate();
    if (!rate.isValid()) {
        return kMinLookaheadFrames;
    }

    // Time-based target first: the same 400 ms at any frame rate.
    const int64_t timeBased = (kLookaheadMs * rate.numerator)
                            / (1000LL * std::max(1, rate.denominator));

    // Then bound by what the queue can actually hold. A 4K frame is ~33 MB, so
    // without this the lookahead alone would ask for hundreds of megabytes and
    // the queue would spend its life discarding what it just accepted.
    const int64_t byMemory = m_decodedFrameBytes > 0
        ? m_queue.budgetBytes() / m_decodedFrameBytes : kMaxLookaheadFrames;

    const int64_t target = std::min<int64_t>(std::max<int64_t>(timeBased, 1), byMemory);
    return static_cast<int>(std::clamp<int64_t>(target, kMinLookaheadFrames, kMaxLookaheadFrames));
}

void PlaybackController::reportPerformance(bool force)
{
    const int64_t now = monotonicNowNs();
    if (m_perfWindowStartNs == 0) {
        m_perfWindowStartNs = now;
        return;
    }

    const int64_t elapsedNs = now - m_perfWindowStartNs;
    if (!force && elapsedNs < kPerfReportIntervalNs) {
        return;
    }
    if (elapsedNs <= 0) {
        return;
    }

    const double seconds = static_cast<double>(elapsedNs) / 1'000'000'000.0;
    const double presentFps = static_cast<double>(m_presentedFrames) / seconds;
    const double decodeFps = static_cast<double>(m_decodedFrames) / seconds;

    qCDebug(log::playback).noquote()
        << QStringLiteral(
               "Playback perf: present %1 fps  decode %2 fps  queue %3 frames (%4 MB)  "
               "cache %5 MB hit %6 miss %7 evict %8  audio %9 ms  underruns %10  drops %11  clock %12")
               .arg(presentFps, 0, 'f', 2)
               .arg(decodeFps, 0, 'f', 2)
               .arg(m_queue.count())
               .arg(m_queue.usedBytes() / (1024 * 1024))
               .arg(m_cache.usedBytes() / (1024 * 1024))
               .arg(m_cache.hitCount())
               .arg(m_cache.missCount())
               .arg(m_cache.evictionCount())
               .arg(m_audioOutput ? m_audioOutput->bufferedMs() : 0)
               .arg(m_audioOutput ? m_audioOutput->underrunCount() : 0)
               .arg(m_droppedFrames)
               .arg(usingAudioClock() ? QStringLiteral("audio") : QStringLiteral("monotonic"));

    m_presentedFrames = 0;
    m_decodedFrames = 0;
    m_cache.resetCounters();
    m_perfWindowStartNs = now;
}

// ---------------------------------------------------------------------------
// Clock and display
// ---------------------------------------------------------------------------

bool PlaybackController::usingAudioClock() const
{
    if (!m_audioActive || !m_audioOutput || !m_audioOutput->isOpen()) {
        return false;
    }

    // A device fed silence still advances processedUSecs(), so trusting it
    // would let a starved audio path dictate video timing while producing no
    // sound at all. Only real consumed audio earns the clock.
    return m_audioOutput->isDeliveringAudio();
}

int64_t PlaybackController::masterPositionUs()
{
    const int64_t elapsedNs = monotonicNowNs() - m_monotonicStartNs;
    // Away from normal speed the audio is silent, so it cannot be the clock.
    if (m_playbackSpeed != 1.0) {
        const double elapsedUs = double(elapsedNs) / 1000.0;
        return m_playbackStartUs + static_cast<int64_t>(std::llround(elapsedUs * m_playbackSpeed));
    }
    if (usingAudioClock()) {
        const int64_t audioPosition = m_audioOutput->positionUs();
        if (audioPosition >= 0) {
            if (m_audioOutput->hasRenderClock())
                return m_playbackStartUs + m_audioClock.renderedUs(elapsedNs / 1000,
                    audioPosition - m_playbackStartUs);
            return m_playbackStartUs + m_audioClock.elapsedUs(elapsedNs / 1000,
                audioPosition - m_playbackStartUs);
        }
        // Audio is configured but has not begun delivering yet -- the first
        // buffers are still being filled. Fall through to the monotonic clock
        // rather than stalling; audio takes over as soon as it is really
        // playing.
    }
    // No audio, or audio not yet running: a monotonic clock takes the role.
    return m_playbackStartUs + elapsedNs / 1000;
}

PlaybackController::UpcomingPicture PlaybackController::upcomingPicture()
{
    const auto rate = effectiveFrameRate();
    if (!m_prepareFrames || !isPlaying() || !m_displayTimer->isActive() || !rate.isValid()
        || !m_currentFrame.isValid() || m_playbackSpeed != 1.0 || m_compareAudioOverride)
        return {};

    // A processed block count can include queued samples. Without a
    // render clock, keep using the established on-time painting path.
    if (m_audioActive && m_audioOutput->isRunning() && !m_audioOutput->hasRenderClock())
        return {};
    const auto sample = std::chrono::steady_clock::now();
    const auto positionUs = masterPositionUs();
    if (positionUs <= m_playbackStartUs) return {};
    const auto current = hasEditReview() ? m_edit.position : m_currentFrame.frameIndex;
    const auto next = current + 1;
    const auto last = hasEditReview() ? m_edit.end - 1 : effectiveLastFrame();
    if (last >= 0 && next > last) return {};
    const auto due = presentationAt(positionUs, rate, m_metadata);
    if (current != due.frame || due.nextUs <= positionUs) return {};

    const auto source = editSourceAt(next);
    const auto* frame = m_queue.find(source);
    if (!frame && hasEditReview()) frame = m_cache.find(source);
    if (!frame) return {};
    return {*frame, sample + std::chrono::microseconds(due.nextUs - positionUs)};
}

media::FrameRate PlaybackController::effectiveFrameRate() const
{
    return m_timeline->frameRate();
}

int64_t PlaybackController::effectiveLastFrame() const
{
    if (editOnly()) return m_edit.path.sourceAt(m_edit.path.length() - 1);
    return m_timeline->effectiveEndFrame();
}

int64_t PlaybackController::navigationTarget(int64_t frame) const
{
    // A zoomed ruler and the playback marks never block manual navigation.
    return std::clamp<int64_t>(frame, 0, std::max<int64_t>(0, m_timeline->lastFrame()));
}

int PlaybackController::displayIntervalMs() const
{
    const media::FrameRate rate = effectiveFrameRate();
    if (!rate.isValid()) {
        return kIdleDisplayIntervalMs;
    }
    // Start half a frame in to sample the audio device. Subsequent ticks
    // schedule the next presentation boundary against the same clock.
    const double fps = rate.toDouble();
    if (fps <= 0.0) {
        return kIdleDisplayIntervalMs;
    }
    const int interval = static_cast<int>(500.0 / (fps * std::max(1.0, m_playbackSpeed)));
    return std::clamp(interval, 1, kMaxDisplayIntervalMs);
}

void PlaybackController::startDisplayTimer()
{
    m_audioClock = {};
    m_displayTimer->start(displayIntervalMs());
}

void PlaybackController::stopDisplayTimer()
{
    m_displayTimer->stop();
}

void PlaybackController::onDisplayTick()
{
    if (m_state != PlayerState::Playing) {
        return;
    }

    if (hasEditReview()) {
        tickEdit();
        return;
    }
    const media::FrameRate rate = effectiveFrameRate();
    if (!rate.isValid()) {
        return;
    }

    const auto sample = std::chrono::steady_clock::now();
    const int64_t positionUs = masterPositionUs();
    const auto due = presentationAt(positionUs, rate, m_metadata);
    const int64_t start = m_timeline->effectiveStartFrame();
    const int64_t end = effectiveLastFrame();
    const int64_t current = m_currentFrame.frameIndex;
    const int64_t next = current + 1;

    // A late UI wakeup or a briefly late decode need not lose a picture.
    // Give it a separate paint opportunity, then catch up against the same
    // absolute clock. Do not build an unbounded queue after a long stall.
    bool recover = false;
    if (m_playbackSpeed == 1.0 && m_currentFrame.isValid() && current >= start
        && (end < 0 || next <= end) && due.frame > next) {
        const auto lateUs = positionUs - mediaTimeForFrame(next);
        const bool ready = m_queue.find(next) || m_cache.contains(next);
        recover = (end < 0 || due.frame <= end)
            && (lateUs <= kDecodeGraceUs || (ready && lateUs <= kLookaheadMs * 1000));
        if (!recover && (ready || !m_decoderAtEnd)) {
            // Beyond the buffered window even the sink may have starved.
            // Resume both streams at the first unseen picture, as on a loop.
            restartPlaybackAtFrame(next);
            return;
        }
    }
    const int64_t target = recover ? next : std::max(start, due.frame);
    if (end >= 0 && target > end) {
        if (m_currentFrame.isValid() && current < end) {
            // finishPlayback still presents a cached last frame unless looping.
            const bool settleLast = !m_loopEnabled && m_cache.contains(end);
            m_droppedFrames += end - current - (settleLast ? 1 : 0);
        }
        finishPlayback();
        return;
    }

    // Re-arm before sending signals: a slot may pause, seek or close the clip.
    const double delayMs = double(due.nextUs - positionUs) / (1000.0 * m_playbackSpeed);
    // Give a recovered frame at least half a period before posting the next
    // one. An immediate second update can be coalesced into a single paint.
    const int minimumMs = target > current && m_playbackSpeed == 1.0
        && !m_metadata.variableTimingHint ? displayIntervalMs() : 1;
    const int interval = recover ? displayIntervalMs()
        : static_cast<int>(std::clamp(std::ceil(delayMs), double(minimumMs),
                                      double(kMaxDisplayIntervalMs)));
    m_displayTimer->start(interval);

    if (inPlaceholderMode()) {
        if (target != m_timeline->currentFrame()) {
            m_timeline->setCurrentFrame(target);
        }
        return;
    }

    if (target <= current) {
        return;
    }

    // Queue first: it protects the lookahead from ordinary cache eviction.
    const media::VideoFrame* frame = m_queue.find(target);
    if (!frame) {
        frame = m_cache.find(target);
    }
    if (frame) {
        // Count actual gaps once. Retrying a late frame is not a drop.
        if (m_currentFrame.isValid()) {
            m_droppedFrames += target - next;
        }
        presentFrame(*frame, target == due.frame ? due.deadline(sample, positionUs, m_playbackSpeed)
                                                 : std::chrono::steady_clock::time_point{});
    } else {
        // Keep the current picture and check again before the next deadline.
        m_displayTimer->start(std::min(interval, 4));
    }
    emit requestPlayheadFrame(target);
    reportPerformance(false);
}

// ---------------------------------------------------------------------------
// Transport
// ---------------------------------------------------------------------------

void PlaybackController::play()
{
    cancelNavigation();
    cancelReviewAudio();
    if (m_state == PlayerState::Playing || m_state == PlayerState::Error) {
        return;
    }
    if (m_timeline->frameCount() <= 0) {
        return;
    }

    if (hasEditReview()) {
        playEdit();
        return;
    }
    // Play can follow a seek in the same event (for example, starting a
    // folder from its first clip). An uncached target is still on the
    // decoder thread, so the currently displayed picture may be stale.
    const bool seeking = m_state == PlayerState::Seeking && m_pendingSeekFrame >= 0;
    if (seeking && m_resumeAfterSeek) return;
    const int64_t from = seeking ? m_pendingSeekFrame : m_timeline->currentFrame();
    const int64_t rangeStart = m_timeline->effectiveStartFrame();
    const int64_t rangeEnd = m_timeline->effectiveEndFrame();

    // An implicit jump must converge through the same exact decoded-frame
    // state as manual seek-then-Play. Merely changing the logical model frame
    // here left m_currentFrame and the audio preroll at the old epoch.
    const bool requiresRangeStart = from < rangeStart || from > rangeEnd
        || (from == rangeEnd && rangeEnd > rangeStart)
        || (m_state == PlayerState::Ended && rangeEnd > rangeStart);
    if (!m_playbackReanchorInProgress
        && (requiresRangeStart || seeking || m_playbackEpochDirty
            || (!inPlaceholderMode() && !m_currentFrame.isValid()))) {
        const int64_t target = requiresRangeStart ? rangeStart : from;
        restartPlaybackAtFrame(target);
        return;
    }

    m_playbackStartUs = (m_currentFrame.isValid() && m_currentFrame.frameIndex == from
                         && m_currentFrame.ptsUs >= 0)
        ? m_currentFrame.ptsUs
        : mediaTimeForFrame(from);
    m_navigationFrame = from;
    m_monotonicStartNs = monotonicNowNs();
    m_decoderAtEnd = false;
    m_lastAudioEpochUs = -1;

    if (!inPlaceholderMode()) {
        // Sized from the frame rate and the decoded frame size, so 4K does not
        // ask for the same frame count as 640x360 and blow the queue budget.
        m_lookaheadFrames = computeLookaheadFrames();
        qCDebug(log::playback) << "Lookahead target" << m_lookaheadFrames << "frames";

        // Playback repositions the decoder, so it supersedes any pending seek.
        const quint64 generation = m_generations->bumpRequest();
        emit requestLookaheadFrames(m_lookaheadFrames);
        emit requestStartPlayback(from, generation);
        emit requestPlayheadFrame(from);

        if (m_compareAudioOverride) {
            if (m_compareAudioAvailable) {
                m_lastCompareAudioTargetUs = comparisonProviderTimeUs(m_playbackStartUs);
                if (m_audioActive) {
                    emit requestCompareAudioStart(m_lastCompareAudioTargetUs, m_playbackStartUs,
                                                  m_compareAudioGeneration);
                }
            }
            if (!m_compareAudioAvailable || !m_audioActive) {
                m_playbackEpochDirty = false;
                m_playbackReanchorInProgress = false;
                startDisplayTimer();
            }
        }

        // With an active output at normal speed, the primed callback starts
        // the sink and the display clock together at the decoded epoch.
    }

    setState(PlayerState::Playing);
    if (inPlaceholderMode() || !m_audioActive || m_playbackSpeed != 1.0
        || (m_compareAudioOverride && !m_compareAudioAvailable)) {
        m_playbackEpochDirty = false;
        m_playbackReanchorInProgress = false;
        startDisplayTimer();
    }
}

void PlaybackController::pause()
{
    m_edit.playWhenReady = false;
    if (hasEditReview() && m_state == PlayerState::Seeking) {
        m_resumeAfterSeek = false;
        m_playbackReanchorInProgress = false;
    }
    if (m_state != PlayerState::Playing) {
        return;
    }

    // Stop rather than suspend: suspending leaves the device holding audio that
    // would play on resume even after a seek elsewhere.
    haltPlaybackMachinery();

    // Pausing ends the playback run, so frames still being decoded for it are
    // no longer wanted.
    m_generations->bumpRequest();

    // Playback presentation advances independently of frame navigation. Its
    // final presented frame is the origin of the next deliberate step run.
    resetNavigationTarget();

    setState(PlayerState::Paused);
}

void PlaybackController::togglePlayPause()
{
    // While a loop returns to its first picture the decoder is seeking,
    // but the user's next Space still means pause.
    if (m_state == PlayerState::Playing || m_edit.playWhenReady
        || (hasEditReview() && m_state == PlayerState::Seeking && m_resumeAfterSeek)) {
        pause();
    } else {
        play();
    }
}

void PlaybackController::stop()
{
    m_edit.playWhenReady = false;
    m_edit.position = 0;
    emit authoritativeNavigationStarted();
    cancelNavigation();
    haltPlaybackMachinery();
    m_generations->bumpRequest();

    m_resumeAfterSeek = false;
    m_finishAfterSeek = false;
    m_scrubbing = false;
    m_scrubFinalPending = false;
    m_scrubDecodeInFlight = false;

    const int64_t start = playbackFirstFrame();
    m_navigationFrame = start;

    if (inPlaceholderMode()) {
        m_timeline->setCurrentFrame(start);
        m_cache.setSourceGeneration(m_generations->currentSource());
        m_queue.setSourceGeneration(m_generations->currentSource());

    setState(m_timeline->frameCount() > 0 ? PlayerState::Ready : PlayerState::Empty);
        return;
    }

    // Stop returns to the first frame and shows it, but keeps the media loaded.
    setState(PlayerState::Ready);
    seekAndShow(start, false);
}

void PlaybackController::seekAndShow(int64_t frame, bool keepPlaying)
{
    const int64_t target = navigationTarget(frame);

    if (inPlaceholderMode()) {
        m_timeline->setCurrentFrame(target);
        return;
    }

    // A cached frame makes stepping instant, which is what the cache is for:
    // review scrubs back and forth over the same few seconds constantly.
    const media::VideoFrame* cached = m_cache.find(target);
    if (cached != nullptr && !keepPlaying) {
        m_generations->bumpRequest();
        m_pendingSeekFrame = -1;
        presentFrame(*cached);
        emit requestPlayheadFrame(target);
        if (m_state == PlayerState::Seeking || (hasEditReview() && m_state == PlayerState::Ended)) {
            setState(PlayerState::Ready);
        }
        return;
    }

    m_pendingSeekFrame = target;
    m_resumeAfterSeek = keepPlaying;

    if (m_state != PlayerState::Seeking) {
        setState(PlayerState::Seeking);
    }

    // Bumping here is what makes the previous in-flight decode stale: the
    // worker sees the change mid-loop and abandons it, and any result that
    // still arrives is rejected on receipt.
    emit requestFrame(target, m_generations->bumpRequest());
}

void PlaybackController::seekFrame(int64_t frame)
{
    cancelReviewAudio();
    emit authoritativeNavigationStarted();
    m_finishAfterSeek = false;
    cancelNavigation();
    const bool wasPlaying = isPlaying() || (m_state == PlayerState::Seeking && m_resumeAfterSeek);

    if (!wasPlaying && !inPlaceholderMode()) {
        // An exact review seek establishes the displayed frame, but it does not
        // preroll normal playback audio. Re-anchor that epoch on the next Play.
        m_playbackEpochDirty = true;
        m_playbackReanchorInProgress = false;
    }

    if (wasPlaying) {
        haltPlaybackMachinery();
    }

    // The queue holds the future of the *old* position, so it goes. The cache
    // deliberately does not -- see below.
    m_queue.clear();
    m_navigationFrame = navigationTarget(frame);
    if (editOnly()) m_edit.navigation = m_edit.path.offsetOf(m_navigationFrame, m_edit.position);

    // The cache is deliberately *not* cleared here. Its frames still belong to
    // the open source, so they stay valid across a seek -- that is what makes
    // stepping back and forth over the same few seconds instant. Correctness
    // after a seek comes from the request generation, not from discarding work.


    seekAndShow(frame, wasPlaying);
}

void PlaybackController::beginScrub()
{
    cancelReviewAudio();
    cancelNavigation();
    m_pendingSeekFrame = -1;
    m_edit.playWhenReady = false;
    m_resumeAfterSeek = (m_state == PlayerState::Playing);
    haltPlaybackMachinery();
    m_generations->bumpRequest();
    m_queue.clear();
    m_scrubbing = true;
    m_scrubFinalPending = false;
    m_scrubDecodeInFlight = false;
    m_latestScrubFrame = m_timeline->currentFrame();
    m_scrubAudioPlayedSequence = 0;
    m_lastScrubAudioFrame = -1;
    m_scrubAudioReversed = false;
    setState(PlayerState::Seeking);
}

void PlaybackController::scrubToFrame(int64_t frame)
{
    if (!m_scrubbing) {
        beginScrub();
    }
    m_latestScrubFrame = navigationTarget(frame);
    m_navigationFrame = m_latestScrubFrame;

    // Audio follows the pointer, not the decoder: the grain is requested for
    // wherever the cursor now is, whether or not the picture has caught up.
    // Waiting for the frame would make the sound lag behind the drag.
    requestScrubAudioAt(m_latestScrubFrame);

    if (inPlaceholderMode()) {
        m_timeline->setCurrentFrame(m_latestScrubFrame);
        return;
    }
    if (const media::VideoFrame* cached = m_cache.find(m_latestScrubFrame)) {
        if (m_scrubDecodeInFlight) {
            m_generations->bumpRequest();
            m_scrubDecodeInFlight = false;
        }
        presentFrame(*cached);
        qCDebug(log::playback) << "Scrub cache hit" << m_latestScrubFrame;
        return;
    }
    qCDebug(log::playback) << "Scrub target" << m_latestScrubFrame << "cache miss";

    // Keep nearby motion sequential: the current decode is useful visual
    // progress and MediaDecoder can continue without another seek. A distant
    // cursor jump is different -- cancel obsolete GOP work immediately so the
    // viewer converges on the new region instead of carrying stale backlog.
    const int64_t localWindow = std::max<int64_t>(
        2, static_cast<int64_t>(std::ceil(effectiveFrameRate().toDouble())));
    const int64_t scrubDecodeAgeNs = monotonicNowNs() - m_scrubDecodeStartNs;
    constexpr int64_t kOneDisplayIntervalNs = 16'000'000;
    constexpr int64_t kMaximumStaleWorkNs = 100'000'000;
    if (m_scrubDecodeInFlight
        && std::abs(m_latestScrubFrame - m_scrubDecodeTarget) > localWindow
        && (scrubDecodeAgeNs < kOneDisplayIntervalNs
            || scrubDecodeAgeNs > kMaximumStaleWorkNs)) {
        m_generations->bumpRequest();
        m_scrubDecodeInFlight = false;
        qCDebug(log::playback) << "Scrub cancelled distant target"
                               << m_scrubDecodeTarget << "for" << m_latestScrubFrame;
    }
    dispatchScrubDecode();
}

void PlaybackController::endScrub(int64_t frame)
{
    scrubToFrame(frame);
    m_scrubbing = false;

    // The gesture is over, so no grain outlives it. Doing this before the exact
    // seek also guarantees no scrub audio is still sounding when normal
    // playback resumes and takes back the clock.
    if (m_scrubAudio) {
        m_scrubAudio->flush();
    }
    m_scrubFinalPending = true;

    if (inPlaceholderMode()) {
        m_scrubFinalPending = false;
        const bool resume = m_resumeAfterSeek;
        m_resumeAfterSeek = false;
        if (resume) {
            play();
        } else {
            setState(PlayerState::Ready);
        }
        return;
    }

    if (m_currentFrame.isValid() && m_currentFrame.frameIndex == m_latestScrubFrame) {
        finishScrubIfReady();
    } else {
        dispatchScrubDecode();
    }
}

void PlaybackController::dispatchScrubDecode()
{
    if (m_scrubDecodeInFlight || m_latestScrubFrame < 0 || inPlaceholderMode()) {
        return;
    }
    m_scrubRequestGeneration = m_generations->bumpRequest();
    m_scrubDecodeInFlight = true;
    m_scrubDecodeTarget = m_latestScrubFrame;
    m_scrubDecodeStartNs = monotonicNowNs();
    qCDebug(log::playback) << "Scrub decode target" << m_latestScrubFrame;
    emit requestFrame(m_latestScrubFrame, m_scrubRequestGeneration);
}

void PlaybackController::enqueueNavigationTarget(int64_t frame)
{
    if (inPlaceholderMode()) {
        m_timeline->setCurrentFrame(frame);
        return;
    }

    if (m_navigationDecodeTargets.empty() && !m_navigationDecodeInFlight
        && m_navigationPresentationFrames.empty()) {
        m_navigationRequestGeneration = m_generations->bumpRequest();
        m_pendingSeekFrame = -1;
        if (m_state != PlayerState::Seeking) {
            setState(PlayerState::Seeking);
        }
    }

    m_navigationDecodeTargets.push_back({frame, editOnly() ? m_edit.navigation : -1});
    qCDebug(log::playback) << "Navigation accepted target" << frame
                           << "generation" << m_navigationRequestGeneration
                           << "outstanding" << m_navigationDecodeTargets.size()
                                                + (m_navigationDecodeInFlight ? 1 : 0);
    dispatchNavigationDecode();
}

void PlaybackController::dispatchNavigationDecode()
{
    if (m_navigationDecodeInFlight || m_navigationDecodeTargets.empty()
        || inPlaceholderMode()) {
        return;
    }

    while (!m_navigationDecodeTargets.empty()) {
        const auto [target, editOffset] = m_navigationDecodeTargets.front();
        m_navigationEditOffset = editOffset;
        m_navigationDecodeTargets.pop_front();
        if (const media::VideoFrame* cached = m_cache.find(target)) {
            qCDebug(log::playback) << "Navigation cache hit" << target;
            emit requestPlayheadFrame(target);
            enqueueNavigationPresentation(*cached);
            continue;
        }

        m_navigationDecodeInFlight = true;
        m_navigationDecodeTarget = target;
        m_navigationRequestStartNs = monotonicNowNs();
        qCDebug(log::playback) << "Navigation decode target" << target
                               << "generation" << m_navigationRequestGeneration
                               << "outstanding" << m_navigationDecodeTargets.size() + 1;
        emit requestFrame(target, m_navigationRequestGeneration, true);
        return;
    }

    finishNavigationIfReady();
}

void PlaybackController::enqueueNavigationPresentation(const media::VideoFrame& frame)
{
    if (!frame.isValid()) {
        return;
    }
    if (m_navigationPresentationFrames.size() >= kNavigationPresentationCapacity) {
        // Preserve the next frame already promised to the viewer and the most
        // recent progress. Dropping the second-oldest paint is preferable to
        // building latency; the logical/final target is never discarded.
        m_navigationPresentationFrames.erase(
            std::next(m_navigationPresentationFrames.begin()));
    }
    m_navigationPresentationFrames.push_back({frame, m_navigationEditOffset});
    if (!m_navigationTimer->isActive()) {
        m_navigationTimer->start(kNavigationPresentationIntervalMs);
    }
}

void PlaybackController::finishNavigationIfReady()
{
    if (m_navigationDecodeInFlight || !m_navigationDecodeTargets.empty()
        || !m_navigationPresentationFrames.empty() || m_navigationTimer->isActive()) {
        return;
    }
    if (m_state == PlayerState::Seeking) {
        setState(PlayerState::Ready);
    }
}

void PlaybackController::cancelNavigation()
{
    const bool active = navigationIsActive();
    if (m_navigationTimer) {
        m_navigationTimer->stop();
    }
    m_navigationDecodeTargets.clear();
    m_navigationPresentationFrames.clear();
    m_navigationDecodeInFlight = false;
    m_navigationDecodeTarget = -1;
    if (active) {
        m_generations->bumpRequest();
    }
}

void PlaybackController::finishScrubIfReady()
{
    if (!m_scrubFinalPending || m_scrubDecodeInFlight
        || !m_currentFrame.isValid()
        || m_currentFrame.frameIndex != m_latestScrubFrame) {
        return;
    }

    m_scrubFinalPending = false;
    const bool resume = m_resumeAfterSeek;
    m_resumeAfterSeek = false;
    qCDebug(log::playback) << "Scrub final frame" << m_latestScrubFrame
                           << "pts us" << m_currentFrame.ptsUs;
    if (resume) {
        play();
    } else {
        setState(PlayerState::Ready);
    }
}

void PlaybackController::stepForward()
{
    stepByFrames(1);
}

void PlaybackController::stepBackward()
{
    stepByFrames(-1);
}

void PlaybackController::stepByFrames(int delta)
{
    if (delta == 0 || m_timeline->frameCount() <= 0) return;
    m_edit.playWhenReady = false;
    if (m_state == PlayerState::Playing) pause();
    anchorNavigationToCurrentFrameIfIdle();
    if (editOnly()) {
        const auto& path = m_edit.path;
        const auto from = path.offsetOf(m_navigationFrame, m_edit.navigation);
        qint64 to = from + delta;
        if (from < 0) {
            // Jump to the next used picture when parked in a source gap.
            to = delta > 0 ? path.length() - 1 : 0;
            for (const auto& span : path.spans) {
                if (delta > 0 && span.source > m_navigationFrame) {
                    to = span.offset;
                    break;
                }
                if (delta < 0 && span.source + span.length <= m_navigationFrame)
                    to = span.offset + span.length - 1;
            }
        }
        to = std::clamp<qint64>(to, 0, path.length() - 1);
        if (from == to) return;
        emit authoritativeNavigationStarted();
        m_edit.navigation = to;
        m_navigationFrame = path.sourceAt(to);
        m_resumeAfterSeek = m_finishAfterSeek = false;
        if (delta < -1 || delta > 1) m_navigationDecodeTargets.clear();
        enqueueNavigationTarget(m_navigationFrame);
        return;
    }

    // Clamp the distance before adding it. Near an edge a five-frame step
    // reaches the last available picture, and a further press stays silent.
    const auto distance = std::clamp<int64_t>(delta, -m_navigationFrame,
                                              m_timeline->lastFrame() - m_navigationFrame);
    if (distance == 0 || (distance > 0) != (delta > 0)) return;

    emit authoritativeNavigationStarted();
    m_navigationFrame += distance;
    m_resumeAfterSeek = false;
    m_finishAfterSeek = false;
    if (delta < -1 || delta > 1) {
        // A held fast-step key can outpace a long-GOP decoder. Accumulate all
        // key presses in the logical target, but only queue the latest one
        // behind the in-flight decode so the viewer can keep making progress.
        m_navigationDecodeTargets.clear();
    }
    qCDebug(log::playback) << "Step input ns" << monotonicNowNs()
                           << "delta" << delta << "displayed" << m_timeline->currentFrame()
                           << "logical target" << m_navigationFrame;
    enqueueNavigationTarget(m_navigationFrame);
}

void PlaybackController::goToStart()
{
    m_edit.position = 0;
    seekFrame(playbackFirstFrame());
}

void PlaybackController::goToEnd()
{
    if (editOnly()) m_edit.position = m_edit.path.length() - 1;
    // Play can still be preparing the first picture when End is pressed.
    const bool completePlayback = isPlaying() || (m_state == PlayerState::Seeking && m_resumeAfterSeek);
    seekFrame(effectiveLastFrame());
    m_finishAfterSeek = completePlayback;
    if (completePlayback && inPlaceholderMode()) {
        m_finishAfterSeek = false;
        finishPlayback();
    }
}

// ---------------------------------------------------------------------------
// Options
// ---------------------------------------------------------------------------

void PlaybackController::setLoopEnabled(bool enabled)
{
    if (m_loopEnabled == enabled) {
        return;
    }
    m_loopEnabled = enabled;
    qCInfo(log::playback) << "Loop" << (enabled ? "enabled" : "disabled");
    emit loopEnabledChanged(m_loopEnabled);
}

const QVector<double>& PlaybackController::playbackSpeeds()
{
    static const QVector<double> speeds{0.1, 0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 2.0};
    return speeds;
}

void PlaybackController::setPlaybackSpeed(double speed)
{
    if (!std::isfinite(speed) || speed <= 0.0) speed = 1.0;
    const QVector<double>& speeds = playbackSpeeds();
    const double snapped = *std::min_element(speeds.cbegin(), speeds.cend(), [speed](double a, double b) {
        return std::abs(a - speed) < std::abs(b - speed);
    });
    if (snapped == m_playbackSpeed) return;

    // Re-anchor a running transport at the frame on screen, so the change
    // takes effect from here and audio starts or stops cleanly with it.
    const bool playing = isPlaying();
    if (playing) pause();
    m_playbackSpeed = snapped;
    qCInfo(log::playback) << "Playback speed" << m_playbackSpeed;
    emit playbackSpeedChanged(m_playbackSpeed);
    if (playing) play();
}

void PlaybackController::increasePlaybackSpeed()
{
    const QVector<double>& speeds = playbackSpeeds();
    const auto it = std::upper_bound(speeds.cbegin(), speeds.cend(), m_playbackSpeed);
    if (it != speeds.cend()) setPlaybackSpeed(*it);
}

void PlaybackController::decreasePlaybackSpeed()
{
    const QVector<double>& speeds = playbackSpeeds();
    const auto it = std::lower_bound(speeds.cbegin(), speeds.cend(), m_playbackSpeed);
    if (it != speeds.cbegin()) setPlaybackSpeed(*(it - 1));
}

void PlaybackController::setPlaybackRange(int64_t startFrame, int64_t endFrame)
{
    timeline::PlaybackRange range;
    range.startFrame = startFrame;
    range.endFrame = endFrame;
    range.enabled = true;
    m_timeline->setPlaybackRange(range);
}

void PlaybackController::clearPlaybackRange()
{
    m_timeline->clearPlaybackRange();
}

void PlaybackController::setMuted(bool muted)
{
    if (muted) cancelReviewAudio();
    m_audioOutput->setMuted(muted);
    if (m_scrubAudio) {
        m_scrubAudio->setMuted(muted);
    }
}

bool PlaybackController::isMuted() const
{
    return m_audioOutput->isMuted();
}

void PlaybackController::setVolume(qreal volume)
{
    m_audioOutput->setVolume(volume);
    if (m_scrubAudio) {
        m_scrubAudio->setVolume(volume);
    }
}

qreal PlaybackController::volume() const
{
    return m_audioOutput->volume();
}

bool PlaybackController::hasAudioOutput() const
{
    return m_audioActive;
}

qint64 PlaybackController::comparisonProviderTimeUs(qint64 sourceATimeUs) const
{
    return std::max<qint64>(0, m_compareAudioProviderOriginUs
        + std::max<qint64>(0, sourceATimeUs - m_compareAudioMasterOriginUs));
}

void PlaybackController::restartSelectedAudioAt(qint64 sourceATimeUs)
{
    if (!m_compareAudioOverride || !m_compareAudioAvailable) return;
    m_lastCompareAudioTargetUs = comparisonProviderTimeUs(sourceATimeUs);
    if (!m_audioActive || m_playbackSpeed != 1.0) return;
    m_audioOutput->stop();
    m_playbackStartUs = sourceATimeUs;
    m_monotonicStartNs = monotonicNowNs();
    emit requestCompareAudioStart(m_lastCompareAudioTargetUs, sourceATimeUs,
                                  m_compareAudioGeneration);
}

void PlaybackController::setComparisonAudioSource(const QString& path, qint64 providerOriginUs,
                                                  qint64 compareOriginUs, bool sourceHasAudio,
                                                  const QByteArray& expectedIdentity)
{
    clearEditReview();
    const bool playing = isPlaying();
    const qint64 currentUs = playing ? masterPositionUs() : mediaTimeForFrame(currentFrame());
    if (m_audioOutput) m_audioOutput->stop();
    QMetaObject::invokeMethod(m_worker, [this] { m_worker->setAudioEnabled(false); },
                              Qt::BlockingQueuedConnection);
    m_compareAudioOverride = true;
    m_compareAudioAvailable = false;
    m_compareAudioPath = path;
    m_compareAudioProviderOriginUs = providerOriginUs;
    m_compareAudioMasterOriginUs = compareOriginUs;
    ++m_compareAudioGeneration;
    m_audioActive = m_audioOutput->open(48000, 2);
    const media::AudioFormat format = m_audioActive
        ? m_audioOutput->actualFormat() : media::AudioFormat{48000, 2, 2};
    configureScrubOutput(format);
    emit requestCompareAudioOpen(sourceHasAudio ? path : QString(), format.sampleRate,
                                 format.channelCount, m_compareAudioGeneration, expectedIdentity);
    emit requestScrubSource(sourceHasAudio ? path : QString(), format.sampleRate,
                            format.channelCount, m_generations->currentSource(), expectedIdentity);
    cancelReviewAudio();
    if (playing) {
        m_playbackStartUs = currentUs;
        m_monotonicStartNs = monotonicNowNs();
        startDisplayTimer();
    }
}

void PlaybackController::clearComparisonAudioSource()
{
    if (!m_compareAudioOverride) return;
    const bool playing = isPlaying();
    const qint64 currentUs = playing ? masterPositionUs() : mediaTimeForFrame(currentFrame());
    if (m_audioOutput) m_audioOutput->stop();
    ++m_compareAudioGeneration;
    QMetaObject::invokeMethod(m_compareAudioWorker,
        [this] { m_compareAudioWorker->closeSource(m_compareAudioGeneration); },
        Qt::BlockingQueuedConnection);
    m_compareAudioOverride = false;
    m_compareAudioAvailable = false;
    m_compareAudioPath.clear();
    QMetaObject::invokeMethod(m_worker, [this] { m_worker->setAudioEnabled(true); },
                              Qt::BlockingQueuedConnection);
    m_audioActive = false;
    if (m_metadata.hasAudio && m_audioOutput->open(m_metadata.audioSampleRate,
                                                   m_metadata.audioChannelCount)) {
        m_audioActive = true;
        const auto format = m_audioOutput->actualFormat();
        emit requestConfigureAudio(format.sampleRate, format.channelCount);
        configureScrubOutput(format);
        emit requestScrubSource(m_metadata.filePath, format.sampleRate, format.channelCount,
                                m_generations->currentSource(), m_metadata.fileIdentity);
    } else emit requestScrubClose();
    cancelReviewAudio();
    if (playing) {
        m_playbackStartUs = currentUs;
        m_monotonicStartNs = monotonicNowNs();
        if (m_audioActive) {
            emit requestStartPlayback(currentFrame(), m_generations->currentRequest());
        } else startDisplayTimer();
    }
}

int64_t PlaybackController::currentFrame() const
{
    return m_timeline->currentFrame();
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

void PlaybackController::setState(PlayerState state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    qCInfo(log::playback) << "State ->" << stateName(state);
    emit stateChanged(m_state);
}

void PlaybackController::setError(const QString& message)
{
    m_errorMessage = message;
    qCWarning(log::playback).noquote() << "Error:" << message;
    setState(PlayerState::Error);
    emit errorOccurred(message);
}

} // namespace atk::playback
