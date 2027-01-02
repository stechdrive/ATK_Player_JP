#include "playback/PlaybackController.h"

#include "audio/AudioOutput.h"
#include "audio/AudioRingBuffer.h"
#include "audio/ScrubAudioEngine.h"
#include "media/WaveformWorker.h"
#include "media/ffmpeg/FFmpegUtil.h"
#include "playback/EditMix.h"
#include "timeline/TimelineModel.h"

#include <QTimer>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace atk::playback {

QByteArray editMixBlock(const media::EditAudio& audio, const timeline::EditPath& path,
                        bool editOnly, qint64 first, qint64 count)
{
    const auto stride = audio.request.format.bytesPerFrame();
    if (audio.pcm.isEmpty() || stride < 1 || count < 1 || count > 16 * 1024 * 1024 / stride)
        return {};
    QByteArray block(count * stride, '\0');
    const auto copy = [&](qint64 start, qint64 stop, qint64 mix) {
        const auto a = std::max(start, first);
        const auto b = std::min(stop, first + count);
        if (a >= b) return;
        std::memcpy(block.data() + (a - first) * stride,
                    audio.pcm.constData() + (mix + a - start) * stride,
                    static_cast<size_t>((b - a) * stride));
    };
    if (editOnly) {
        copy(0, audio.sampleCount(), 0);
    } else {
        for (auto it = path.spans.crbegin(); it != path.spans.crend(); ++it) {
            const auto start = audio.sampleAt(it->source);
            const auto mix = audio.sampleAt(it->offset);
            const auto available = std::min(audio.sampleCount(), audio.sampleAt(it->offset + it->length)) - mix;
            copy(start, std::min(start + available, audio.sampleAt(it->source + it->length)), mix);
        }
    }
    return block;
}

void PlaybackController::setEditReview(media::EditAudioRequest request,
                                       const timeline::EditPath& path, bool only, qint64 returningPosition,
                                       qint64 initialOffset)
{
    if (!m_hasMedia || m_state == PlayerState::Loading || m_compareAudioOverride
        || m_metadata.variableTimingHint || !m_metadata.hasExactFrameCount()
        || !path.validFor(0, m_metadata.frameCount) || request.frames != path.length()
        || !request.rate.isValid()
        || qint64(request.rate.numerator) * m_metadata.frameRate.denominator
            != qint64(m_metadata.frameRate.numerator) * request.rate.denominator) {
        clearEditReview();
        return;
    }

    const bool resume = isPlaying() || m_edit.playWhenReady || m_resumeAfterSeek;
    // A second shortcut can arrive before the previous candidate's picture.
    // Prefer the requested position so a rapid cycle keeps the record TC.
    const auto prior = m_pendingSeekFrame >= 0
        ? m_edit.path.offsetOf(m_pendingSeekFrame, m_edit.navigation) : editPosition();
    pause();
    cancelReviewAudio();
    cancelNavigation();
    m_resumeAfterSeek = false;
    m_finishAfterSeek = false;
    if (!hasEditReview()) {
        // All following frame requests are queued behind this command. The
        // primary decoder must neither write to nor clear the shared sink.
        emit requestPrimaryAudioEnabled(false);
    }
    // A picture-only edit still needs its record clock, skips and repeats.
    // Never fall back to the soundtrack embedded in one of the two takes.
    const bool silent = request.path.isEmpty();
    if (!hasEditReview() || silent != m_edit.audio.request.path.isEmpty()) {
        m_audioOutput->stop();
        m_audioActive = !silent && m_audioOutput->open(48000, 2);
    }
    request.format = m_audioActive ? m_audioOutput->actualFormat() : media::AudioFormat{48000, 2, 2};
    configureScrubOutput(request.format);

    const auto& previous = m_edit.audio.request;
    const bool sameInterval = previous == request && m_edit.audio.error.isEmpty();
    const bool keepPosition = hasEditReview() && previous.rate == request.rate
        && previous.firstFrame == request.firstFrame && prior >= 0 && prior < request.frames;
    // After monitoring A, B or an external file, rejoin the mix at the
    // displayed picture. The previous record position disambiguates repeats.
    const auto rejoin = !hasEditReview() && returningPosition >= 0
        ? path.offsetOf(currentFrame(), returningPosition) : -1;
    const auto offset = initialOffset >= 0 && initialOffset < path.length() ? initialOffset
                      : keepPosition ? prior : std::max<qint64>(0, rejoin);
    const auto target = only || keepPosition || rejoin >= 0
        ? path.sourceAt(offset) : m_timeline->effectiveStartFrame();
    m_edit.path = path;
    m_edit.only = only;
    m_edit.position = offset;
    m_edit.navigation = offset;
    m_edit.requested.clear();
    if (!sameInterval) {
        m_edit.audio = {};
        m_edit.audio.request = request;
        m_edit.loading = !silent;
        startWaveformAnalysis(request.path, false, 0, m_generations->currentSource());
        if (!silent) {
            emit waveformAnalysingChanged(true);
            emit requestEditAudio(request, m_waveformGeneration);
        }
    }
    emit editReviewChanged();
    seekFrame(target);
    if (resume) play();
}

void PlaybackController::clearEditReview()
{
    detachEditReview(true);
}

void PlaybackController::detachEditReview(bool restorePrimary)
{
    if (!hasEditReview()) return;
    pause();
    cancelReviewAudio();
    cancelNavigation();
    m_resumeAfterSeek = false;
    m_edit = {};
    m_waveformWorker->requestAnalysis(++m_waveformGeneration);
    m_audioOutput->stop();
    m_audioActive = false;
    emit requestPrimaryAudioEnabled(true);
    if (restorePrimary && m_hasMedia) {
        if (m_metadata.hasAudio) {
            m_audioActive = m_audioOutput->open(m_metadata.audioSampleRate, m_metadata.audioChannelCount);
            const auto format = m_audioActive ? m_audioOutput->actualFormat() : media::AudioFormat{48000, 2, 2};
            if (m_audioActive) emit requestConfigureAudio(format.sampleRate, format.channelCount);
            configureScrubOutput(format);
            emit requestScrubSource(m_metadata.filePath, format.sampleRate, format.channelCount,
                                    m_generations->currentSource(), m_metadata.fileIdentity);
        }
        clearComparisonWaveformSource(m_generations->currentSource());
        m_playbackEpochDirty = true;
    }
    emit editReviewChanged();
}

void PlaybackController::acceptEditAudio(const media::EditAudio& audio, quint64 generation)
{
    if (!hasEditReview() || generation != m_waveformGeneration || audio.request != m_edit.audio.request)
        return;
    m_edit.audio = audio;
    m_edit.loading = false;
    const bool resume = std::exchange(m_edit.playWhenReady, false);
    m_waveform.appendBaseBuckets(audio.peaks);
    m_waveform.setComplete(audio.error.isEmpty());
    emit waveformAnalysingChanged(false);
    emit waveformChanged();
    emit editReviewChanged();
    // A missing guide is reported in the review bar. Keep the playlist
    // moving in silence without falling back to another take's sound.
    if (resume) play();
}

int64_t PlaybackController::playbackFirstFrame() const
{
    return editOnly() ? m_edit.path.sourceAt(0) : m_timeline->effectiveStartFrame();
}

qint64 PlaybackController::editSourceAt(qint64 position) const
{
    return editOnly() ? m_edit.path.sourceAt(position) : position;
}

void PlaybackController::playEdit()
{
    if (m_edit.loading) {
        m_edit.playWhenReady = true;
        return;
    }
    if (m_pendingSeekFrame >= 0) {
        m_resumeAfterSeek = true;
        return;
    }
    const auto first = m_edit.only ? 0 : m_timeline->effectiveStartFrame();
    m_edit.end = m_edit.only ? m_edit.path.length() : m_timeline->effectiveEndFrame() + 1;
    auto position = m_edit.only ? editPosition() : currentFrame();
    if (position < first || position >= m_edit.end || m_state == PlayerState::Ended
        || (position == m_edit.end - 1 && position > first && !m_playbackReanchorInProgress))
        position = first;
    m_edit.position = position;
    const auto source = editSourceAt(position);
    if (!m_currentFrame.isValid() || m_currentFrame.frameIndex != source) {
        m_playbackReanchorInProgress = true;
        seekAndShow(source, true);
        return;
    }
    m_playbackEpochDirty = false;
    m_playbackReanchorInProgress = false;
    m_navigationFrame = source;
    m_generations->bumpRequest();
    m_queue.clear();
    m_edit.requested.clear();
    m_lookaheadFrames = computeLookaheadFrames();
    prefetchEdit();

    // The edit clock is continuous even at an offline jump or repeat.
    m_playbackStartUs = media::ffmpeg::frameIndexToMicroseconds(
        position, {m_metadata.frameRate.numerator, m_metadata.frameRate.denominator});
    m_lastAudioEpochUs = -1;
    m_audioOutput->stop();
    if (m_audioActive && m_playbackSpeed == 1.0 && !m_edit.audio.pcm.isEmpty()) {
        m_edit.audioCursor = m_edit.audio.sampleAt(position);
        fillEditAudio();
        m_lastAudioEpochUs = m_playbackStartUs;
        m_audioOutput->start(m_playbackStartUs, m_prepareFrames);
    }
    m_monotonicStartNs = monotonicNowNs();
    setState(PlayerState::Playing);
    startDisplayTimer();
}

void PlaybackController::fillEditAudio()
{
    const auto& audio = m_edit.audio;
    if (!m_audioActive || m_playbackSpeed != 1.0 || audio.pcm.isEmpty()) return;
    const auto format = audio.request.format;
    const int stride = format.bytesPerFrame();
    // Decoding and peak extraction have already completed off-thread. Keep
    // a short runway of PCM, never read or seek the guide on the GUI thread.
    const auto limit = std::min<qint64>(m_audioBuffer->capacity() / stride, format.sampleRate / 2);
    const auto need = limit - m_audioBuffer->bytesAvailable() / stride;
    if (need < limit / 2) return;
    const auto count = std::min(need, audio.sampleAt(m_edit.end) - m_edit.audioCursor);
    if (count <= 0) return;
    const auto data = editMixBlock(audio, m_edit.path, m_edit.only, m_edit.audioCursor, count);
    const auto pts = media::ffmpeg::ptsToMicroseconds(m_edit.audioCursor, {1, format.sampleRate});
    m_edit.audioCursor += m_audioBuffer->write(data.constData(), data.size(), pts) / stride;
}

void PlaybackController::prefetchEdit()
{
    // Request only pictures on the chosen path. frameAtIndex retains the
    // sequential decoder position and seeks at discontinuities when needed.
    const auto end = std::min(m_edit.end, m_edit.position + m_lookaheadFrames + 1);
    for (auto i = m_edit.position + 1; i < end; ++i) {
        const auto source = editSourceAt(i);
        if (m_edit.requested.contains(source) || m_queue.find(source) || m_cache.contains(source)) continue;
        m_edit.requested.insert(source);
        emit requestFrame(source, m_generations->currentRequest());
    }
}

void PlaybackController::tickEdit()
{
    fillEditAudio();
    const auto sample = std::chrono::steady_clock::now();
    const auto now = masterPositionUs();
    const auto due = presentationAt(now, effectiveFrameRate(), m_metadata);
    const auto next = m_edit.position + 1;
    if (due.frame >= m_edit.end && next >= m_edit.end) {
        finishPlayback();
        return;
    }
    const auto delay = double(due.nextUs - now) / (1000.0 * m_playbackSpeed);
    m_displayTimer->start(static_cast<int>(std::clamp(std::ceil(delay), 1.0, 40.0)));
    if (due.frame < next) return;
    const auto target = m_playbackSpeed == 1.0 ? next
        : std::min<qint64>({due.frame, m_edit.end - 1, next + m_lookaheadFrames - 1});
    const auto source = editSourceAt(target);
    const auto* frame = m_queue.find(source);
    if (!frame) frame = m_cache.find(source);
    if (m_playbackSpeed == 1.0 && due.frame > next) {
        const auto nextUs = media::ffmpeg::frameIndexToMicroseconds(
            next, {m_metadata.frameRate.numerator, m_metadata.frameRate.denominator});
        if (now - nextUs > (frame ? 400'000 : 100'000)) {
            // Stop the guide during a slow read. Re-anchor both clocks on
            // the first unseen edit frame, including a backwards reuse.
            haltPlaybackMachinery();
            m_queue.clear();
            m_edit.requested.clear();
            m_edit.position = next;
            m_navigationFrame = source;
            m_playbackReanchorInProgress = true;
            seekAndShow(source, true);
            return;
        }
    }
    if (!frame) {
        prefetchEdit();
        m_displayTimer->start(3);
        return;
    }
    m_droppedFrames += target - next;
    if (editOnly()) {
        for (auto i = next; i < target; ++i) {
            const auto skipped = editSourceAt(i);
            if (skipped != source) m_queue.discardFrame(skipped);
        }
    }
    m_edit.position = target;
    presentFrame(*frame, target == due.frame ? due.deadline(sample, now, m_playbackSpeed)
                                             : std::chrono::steady_clock::time_point{});
    if (!hasEditReview() || !isPlaying()) return;
    prefetchEdit();
    if (due.frame > target) m_displayTimer->start(m_playbackSpeed == 1.0 ? displayIntervalMs() : 1);
}

void PlaybackController::reviewEditAudio(qint64 frame, bool backwards, bool scrub)
{
    if ((scrub ? !m_audioScrubEnabled : !m_frameStepAudioEnabled)
        || !m_scrubAudio || m_scrubAudio->isMuted() || isPlaying()) return;
    const auto& audio = m_edit.audio;
    const auto offset = m_edit.path.offsetOf(frame, m_edit.only ? m_edit.position : -1);
    if (offset < 0 || audio.pcm.isEmpty()) {
        cancelReviewAudio();
        return;
    }
    const auto sample = audio.sampleAt(offset);
    const auto format = audio.request.format;
    const auto at = media::ffmpeg::ptsToMicroseconds(audio.firstSample + sample, {1, format.sampleRate});
    const auto sequence = beginReviewAudio(at, backwards, scrub);
    if (!m_scrubAudio->isOpen()) return;
    const auto clockFrame = m_edit.only ? offset : frame;
    const auto first = audio.sampleAt(clockFrame);
    const auto count = scrub ? qint64(audio::ScrubAudioEngine::kGrainDurationUs) * format.sampleRate / 1'000'000
                             : audio.sampleAt(clockFrame + 1) - first;
    const auto pcm = editMixBlock(audio, m_edit.path, m_edit.only, scrub ? first - count / 2 : first, count);
    onScrubGrain(pcm, at, at, sequence, m_generations->currentSource());
}

} // namespace atk::playback
