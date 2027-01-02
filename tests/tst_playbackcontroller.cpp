#include "playback/PlaybackClock.h"
#include "playback/PlaybackController.h"

#include "timeline/TimelineModel.h"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

using atk::media::FrameRate;
using atk::playback::PlaybackController;
using atk::playback::PlayerState;
using atk::timeline::TimelineModel;

/// Covers the Phase 0 transport behaviour: state transitions, frame stepping
/// against the placeholder extent, and the clamping that stops the placeholder
/// frame counter from ever going out of range.
class TestPlaybackController : public QObject {
    Q_OBJECT

private:
    struct Fixture {
        TimelineModel timeline;
        PlaybackController playback{ &timeline };

        /// Mirrors what MainWindow installs at startup.
        explicit Fixture(int64_t frames = 100, int fps = 24)
        {
            if (frames > 0) {
                timeline.setPlaceholderExtent(frames, FrameRate::fromInteger(fps));
            }
        }
    };

private slots:
    void startsReady();
    void playThenPauseTogglesState();
    void togglePlayPauseAlternates();
    void stateChangedIsNotEmittedTwice();

    void stepForwardAdvancesOneFrame();
    void stepBackwardRetreatsOneFrame();
    void stepBackwardCannotGoBelowZero();
    void stepForwardCannotPassLastFrame();
    void steppingLeavesPlayMode();
    void rapidStepsAccumulateLogicalTarget();
    void alternatingRapidStepsPreserveEveryInput();
    void scrubFinalTargetWins();
    void seekAndPlayResetLogicalTarget();

    void goToStartReturnsToFirstFrame();
    void goToEndJumpsToLastFrame();
    void seekClampsToExtent();

    void loopToggles();
    void loopEmitsOnlyOnChange();

    void rangeConstrainsStepping();
    void clearRangeRestoresFullExtent();
    void zoomDoesNotConstrainPlaybackOrNavigation();
    void reviewRangeStopsOnInclusiveEnd();
    void playOutsideRangeRestartsAtStart();
    void inOutMarksConfinePlayback();
    void loopWrapsWithoutEscapingRange();
    void activeRangeChangeWhilePlayingIsImmediate();

    void placeholderExtentIsMarkedAsSuch();
    void hasNoMediaInPhaseZero();
    void transportIsInertWithoutAnExtent();
    void frameStepAudioIsOffAndIndependentByDefault();
    void timestampSkipCrossesViewportAndClampsToSource();

    void playbackSpeedSnapsAndSteps();
    void playbackSpeedChangesTheClockRate();
    void audioPrerollDoesNotAdvancePictures();
    void audioClockFollowsDeviceDrift();
    void renderClockPreservesStartupAndFiltersTimestampNoise();
    void blockedDisplayDoesNotCountDeviceStarvationAsPlayback();
    void playbackUsesPresentationBoundaries();
    void variablePlaybackUsesRecordedIntervals();
};

void TestPlaybackController::audioPrerollDoesNotAdvancePictures()
{
    using namespace atk::playback;
    const FrameRate rate{24000, 1001};
    const atk::media::MediaMetadata metadata;
    for (const int64_t lead : {0, 10'000, 46'625, 90'000}) {
        AudioPlaybackClock clock;
        QCOMPARE(clock.elapsedUs(5'000, 0), 5'000);
        // Even when the first device block includes several frames of
        // lookahead, the second picture must have its own display interval.
        const auto first = clock.elapsedUs(20'000, 20'000 + lead);
        QCOMPARE(presentationAt(first, rate, metadata).frame, 0);
        const auto second = clock.elapsedUs(43'000, 40'000 + lead);
        QCOMPARE(presentationAt(second, rate, metadata).frame, 1);
        const auto third = clock.elapsedUs(85'000, 80'000 + lead);
        QCOMPARE(presentationAt(third, rate, metadata).frame, 2);
        // A short audio track must not pin the rest of the video at EOF.
        QCOMPARE(clock.elapsedUs(1'085'000, 80'000 + lead) - third, 1'000'000);
    }
}

void TestPlaybackController::renderClockPreservesStartupAndFiltersTimestampNoise()
{
    for (int64_t start : {3'000, 13'000, 47'000}) {
        atk::playback::AudioPlaybackClock clock;
        QCOMPARE(clock.renderedUs(start - 1, 0), 0);
        QCOMPARE(clock.renderedUs(start + 5'000, 5'000), 5'000);
        // A 200 ppm device-rate difference and sub-ms timestamp noise.
        // Asking again at one instant must not drag the clock forwards.
        for (int64_t n = 1; n < 30'000; ++n) {
            const auto wall = start + 5'000 + n * 20'000;
            const auto played = wall - start + n * 4;
            const auto jitter = n % 2 ? -550 : 550;
            const auto now = clock.renderedUs(wall, played + jitter);
            QVERIFY(qAbs(now - played) < 150);
            QCOMPARE(clock.renderedUs(wall, played + jitter), now);
        }
        QCOMPARE(clock.renderedUs(start + 600'250'000, 600'140'000), 600'140'000);
    }
}

void TestPlaybackController::audioClockFollowsDeviceDrift()
{
    for (const int drift : {-1, 1}) {
        atk::playback::AudioPlaybackClock clock;
        int64_t lastUs = 0;
        // A device running 1 ms per second slow/fast differs from the host by
        // over a second after 20 minutes. It reports progress in 10 ms blocks.
        constexpr int64_t durationUs = 1'200'000'000;
        for (int64_t wall = 20'000; wall <= durationUs; wall += 20'000) {
            const int64_t device = wall + drift * (wall / 1000);
            const int64_t processed = 46'625 + device / 10'000 * 10'000;
            const int64_t now = clock.elapsedUs(wall, processed);
            QVERIFY(now > lastUs);
            QVERIFY(qAbs(now - device) < 12'000);
            lastUs = now;
        }
        clock = {};
        QCOMPARE(clock.elapsedUs(20'000, 66'625), 20'000);
    }
}

void TestPlaybackController::blockedDisplayDoesNotCountDeviceStarvationAsPlayback()
{
    atk::playback::AudioPlaybackClock clock;
    for (int64_t wall = 20'000; wall <= 500'000; wall += 20'000)
        QCOMPARE(clock.elapsedUs(wall, wall + 46'625), wall);
    // 700 ms elapsed but the sink ran out after processing 260 ms.
    QCOMPARE(clock.elapsedUs(1'200'000, 806'625), 760'000);
    QCOMPARE(clock.elapsedUs(1'240'000, 846'625), 800'000);
    // Once sound ends, a repeated report must not freeze the remaining video.
    QCOMPARE(clock.elapsedUs(2'240'000, 846'625), 1'800'000);
}

void TestPlaybackController::playbackUsesPresentationBoundaries()
{
    using atk::playback::presentationAt;
    const atk::media::MediaMetadata metadata;
    for (const FrameRate rate : {FrameRate{24000, 1001}, FrameRate{30000, 1001},
                                 FrameRate{60000, 1001}, FrameRate{24, 1}}) {
        for (const int64_t frame : {1, 2, 3, 84, 100000}) {
            const int64_t pts = (frame * 1'000'000 * rate.denominator + rate.numerator / 2)
                / rate.numerator;
            const auto before = presentationAt(pts - 1, rate, metadata);
            QCOMPARE(before.frame, frame - 1);
            QCOMPARE(before.nextUs, pts);
            QCOMPARE(presentationAt(pts, rate, metadata).frame, frame);
            QCOMPARE(presentationAt(pts, rate, metadata).startUs, pts);
        }
    }
}

void TestPlaybackController::variablePlaybackUsesRecordedIntervals()
{
    using atk::playback::presentationAt;
    atk::media::MediaMetadata metadata;
    metadata.videoStartTime = 500;
    metadata.videoTimeBase = {1, 1000};
    metadata.presentationTicks = {500, 550, 650, 670};
    metadata.variableTimingHint = true;
    metadata.durationUs = 250'000;
    const auto at = [&](int64_t us) { return presentationAt(us, {24, 1}, metadata); };
    QCOMPARE(at(49'999).frame, 0);
    QCOMPARE(at(50'000).frame, 1);
    QCOMPARE(at(149'999).nextUs, 150'000);
    QCOMPARE(at(150'000).frame, 2);
    QCOMPARE(at(169'999).frame, 2);
    QCOMPARE(at(170'000).frame, 3);
    QCOMPARE(at(249'999).nextUs, 250'000);
    QCOMPARE(at(250'000).frame, 4);

    using namespace std::chrono;
    const auto sample = steady_clock::time_point{} + seconds(5);
    QCOMPARE(at(49'999).startUs, 0);
    QCOMPARE(at(149'999).startUs, 50'000);
    QCOMPARE(at(249'999).startUs, 170'000);
    QVERIFY(at(157'000).deadline(sample, 157'000, 1.0) == sample - 7ms);
    QVERIFY(at(157'000).deadline(sample, 157'000, 0.5) == sample - 14ms);
    QVERIFY(at(157'000).deadline(sample, 157'000, 2.0) == sample - 3500us);
}

void TestPlaybackController::playbackSpeedSnapsAndSteps()
{
    Fixture fixture;
    QSignalSpy changed(&fixture.playback, &PlaybackController::playbackSpeedChanged);
    QCOMPARE(fixture.playback.playbackSpeed(), 1.0);

    // Values snap to the offered speeds; repeating one emits nothing.
    fixture.playback.setPlaybackSpeed(0.49);
    QCOMPARE(fixture.playback.playbackSpeed(), 0.5);
    fixture.playback.setPlaybackSpeed(0.5);
    QCOMPARE(changed.count(), 1);
    fixture.playback.setPlaybackSpeed(-3.0); // invalid: normal speed
    QCOMPARE(fixture.playback.playbackSpeed(), 1.0);

    // Faster and slower walk the list and stop at its ends.
    fixture.playback.increasePlaybackSpeed();
    QCOMPARE(fixture.playback.playbackSpeed(), 1.25);
    for (int i = 0; i < 10; ++i) fixture.playback.increasePlaybackSpeed();
    QCOMPARE(fixture.playback.playbackSpeed(), PlaybackController::playbackSpeeds().constLast());
    for (int i = 0; i < 20; ++i) fixture.playback.decreasePlaybackSpeed();
    QCOMPARE(fixture.playback.playbackSpeed(), PlaybackController::playbackSpeeds().constFirst());
    QVERIFY(PlaybackController::playbackSpeeds().contains(1.0));
}

void TestPlaybackController::playbackSpeedChangesTheClockRate()
{
    // The placeholder extent runs on the monotonic clock, as media without
    // sound does: at 2x it covers twice the frames in the same time.
    const auto framesAfter = [](double speed, int waitMs, qint64* elapsedMs) {
        Fixture fixture(100000, 24);
        fixture.playback.setPlaybackSpeed(speed);
        QElapsedTimer timer;
        timer.start();
        fixture.playback.play();
        QTest::qWait(waitMs);
        const qint64 frame = fixture.playback.currentFrame();
        *elapsedMs = timer.elapsed();
        fixture.playback.pause();
        return frame;
    };
    qint64 elapsed = 0;
    const qint64 fast = framesAfter(2.0, 500, &elapsed);
    // At least the frames due 500 ms in at 48 fps, give or take a tick.
    QVERIFY2(fast >= 500 * 48 / 1000 - 2, qPrintable(QString::number(fast)));
    QVERIFY2(fast <= elapsed * 48 / 1000 + 2, qPrintable(QString::number(fast)));
    const qint64 slow = framesAfter(0.25, 500, &elapsed);
    QVERIFY2(slow <= elapsed * 6 / 1000 + 2, qPrintable(QString::number(slow)));

    // Changing speed while playing keeps playing from the same frame.
    Fixture fixture(100000, 24);
    fixture.playback.seekFrame(100);
    fixture.playback.play();
    QTest::qWait(100);
    fixture.playback.setPlaybackSpeed(0.5);
    QVERIFY(fixture.playback.isPlaying());
    QVERIFY(fixture.playback.currentFrame() >= 100);
}

void TestPlaybackController::timestampSkipCrossesViewportAndClampsToSource()
{
    Fixture fixture(1000, 24);
    fixture.timeline.setViewportRange(100, 500);
    fixture.playback.seekFrame(300);
    fixture.playback.skipBySeconds(10);
    QCOMPARE(fixture.playback.navigationFrame(), qint64(540));
    fixture.playback.skipBySeconds(-10);
    QCOMPARE(fixture.playback.navigationFrame(), qint64(300));
    fixture.playback.skipBySeconds(-100);
    QCOMPARE(fixture.playback.navigationFrame(), qint64(0));
    fixture.playback.skipBySeconds(100);
    QCOMPARE(fixture.playback.navigationFrame(), qint64(999));
}

void TestPlaybackController::startsReady()
{
    Fixture fixture;
    // A placeholder extent is a real extent to move along, so the transport is
    // Ready even though no file is open. hasMedia() is what distinguishes them.
    QCOMPARE(fixture.playback.state(), PlayerState::Ready);
    QVERIFY(!fixture.playback.isPlaying());
    QVERIFY(!fixture.playback.hasMedia());
    QCOMPARE(fixture.playback.currentFrame(), qint64(0));
}

void TestPlaybackController::frameStepAudioIsOffAndIndependentByDefault()
{
    Fixture fixture;
    QVERIFY(fixture.playback.isAudioScrubEnabled());
    QVERIFY(!fixture.playback.isFrameStepAudioEnabled());
    fixture.playback.setFrameStepAudioEnabled(true);
    QVERIFY(fixture.playback.isFrameStepAudioEnabled());
    QVERIFY(fixture.playback.isAudioScrubEnabled());
    fixture.playback.setAudioScrubEnabled(false);
    QVERIFY(fixture.playback.isFrameStepAudioEnabled());
}

void TestPlaybackController::playThenPauseTogglesState()
{
    Fixture fixture;

    fixture.playback.play();
    QCOMPARE(fixture.playback.state(), PlayerState::Playing);
    QVERIFY(fixture.playback.isPlaying());

    fixture.playback.pause();
    QCOMPARE(fixture.playback.state(), PlayerState::Paused);
    QVERIFY(!fixture.playback.isPlaying());
}

void TestPlaybackController::togglePlayPauseAlternates()
{
    Fixture fixture;

    fixture.playback.togglePlayPause();
    QVERIFY(fixture.playback.isPlaying());

    fixture.playback.togglePlayPause();
    QVERIFY(!fixture.playback.isPlaying());

    fixture.playback.togglePlayPause();
    QVERIFY(fixture.playback.isPlaying());
}

void TestPlaybackController::stateChangedIsNotEmittedTwice()
{
    Fixture fixture;
    QSignalSpy spy(&fixture.playback, &PlaybackController::stateChanged);

    fixture.playback.play();
    QCOMPARE(spy.count(), 1);

    // Already playing: no transition, so no signal.
    fixture.playback.play();
    QCOMPARE(spy.count(), 1);
}

void TestPlaybackController::stepForwardAdvancesOneFrame()
{
    Fixture fixture;
    fixture.playback.seekFrame(10);

    fixture.playback.stepForward();
    QCOMPARE(fixture.playback.currentFrame(), qint64(11));
}

void TestPlaybackController::stepBackwardRetreatsOneFrame()
{
    Fixture fixture;
    fixture.playback.seekFrame(10);

    fixture.playback.stepBackward();
    QCOMPARE(fixture.playback.currentFrame(), qint64(9));
}

void TestPlaybackController::stepBackwardCannotGoBelowZero()
{
    Fixture fixture;
    QCOMPARE(fixture.playback.currentFrame(), qint64(0));

    // Holding the left arrow at frame 0 must not produce a negative frame.
    fixture.playback.stepBackward();
    fixture.playback.stepBackward();
    QCOMPARE(fixture.playback.currentFrame(), qint64(0));
}

void TestPlaybackController::stepForwardCannotPassLastFrame()
{
    Fixture fixture;
    fixture.playback.goToEnd();
    QCOMPARE(fixture.playback.currentFrame(), qint64(99));

    fixture.playback.stepForward();
    fixture.playback.stepForward();
    QCOMPARE(fixture.playback.currentFrame(), qint64(99));
}

void TestPlaybackController::steppingLeavesPlayMode()
{
    Fixture fixture;
    fixture.playback.play();
    QVERIFY(fixture.playback.isPlaying());

    // Stepping is a deliberate single-frame move, so it stops playback rather
    // than fighting the clock for the playhead.
    fixture.playback.stepForward();
    QCOMPARE(fixture.playback.state(), PlayerState::Paused);
}

void TestPlaybackController::rapidStepsAccumulateLogicalTarget()
{
    Fixture fixture;
    fixture.playback.seekFrame(10);

    for (int i = 0; i < 10; ++i) {
        fixture.playback.stepForward();
    }

    QCOMPARE(fixture.playback.navigationFrame(), qint64(20));
    QCOMPARE(fixture.playback.currentFrame(), qint64(20));
}

void TestPlaybackController::alternatingRapidStepsPreserveEveryInput()
{
    Fixture fixture;
    fixture.playback.seekFrame(10);

    for (int i = 0; i < 10; ++i) {
        fixture.playback.stepForward();
    }
    for (int i = 0; i < 3; ++i) {
        fixture.playback.stepBackward();
    }

    QCOMPARE(fixture.playback.navigationFrame(), qint64(17));
    QCOMPARE(fixture.playback.currentFrame(), qint64(17));
}

void TestPlaybackController::scrubFinalTargetWins()
{
    Fixture fixture;
    fixture.playback.beginScrub();
    for (const int64_t frame : { 20, 30, 45, 70 }) {
        fixture.playback.scrubToFrame(frame);
    }
    fixture.playback.endScrub(63);

    QCOMPARE(fixture.playback.navigationFrame(), qint64(63));
    QCOMPARE(fixture.playback.currentFrame(), qint64(63));
    QCOMPARE(fixture.playback.state(), PlayerState::Ready);
}

void TestPlaybackController::seekAndPlayResetLogicalTarget()
{
    Fixture fixture;
    fixture.playback.seekFrame(10);
    fixture.playback.stepForward();
    fixture.playback.stepForward();
    QCOMPARE(fixture.playback.navigationFrame(), qint64(12));

    fixture.playback.seekFrame(50);
    QCOMPARE(fixture.playback.navigationFrame(), qint64(50));

    fixture.playback.play();
    QCOMPARE(fixture.playback.navigationFrame(), qint64(50));
}

void TestPlaybackController::goToStartReturnsToFirstFrame()
{
    Fixture fixture;
    fixture.playback.seekFrame(42);
    QCOMPARE(fixture.playback.currentFrame(), qint64(42));

    fixture.playback.goToStart();
    QCOMPARE(fixture.playback.currentFrame(), qint64(0));
}

void TestPlaybackController::goToEndJumpsToLastFrame()
{
    Fixture fixture;
    fixture.playback.goToEnd();
    QCOMPARE(fixture.playback.currentFrame(), qint64(99));
}

void TestPlaybackController::seekClampsToExtent()
{
    Fixture fixture;

    fixture.playback.seekFrame(5000);
    QCOMPARE(fixture.playback.currentFrame(), qint64(99));

    fixture.playback.seekFrame(-5000);
    QCOMPARE(fixture.playback.currentFrame(), qint64(0));
}

void TestPlaybackController::loopToggles()
{
    Fixture fixture;
    QVERIFY(!fixture.playback.isLoopEnabled());

    fixture.playback.setLoopEnabled(true);
    QVERIFY(fixture.playback.isLoopEnabled());

    fixture.playback.setLoopEnabled(false);
    QVERIFY(!fixture.playback.isLoopEnabled());
}

void TestPlaybackController::loopEmitsOnlyOnChange()
{
    Fixture fixture;
    QSignalSpy spy(&fixture.playback, &PlaybackController::loopEnabledChanged);

    fixture.playback.setLoopEnabled(true);
    QCOMPARE(spy.count(), 1);

    fixture.playback.setLoopEnabled(true);
    QCOMPARE(spy.count(), 1);
}

void TestPlaybackController::rangeConstrainsStepping()
{
    Fixture fixture;
    fixture.playback.setPlaybackRange(10, 20);

    fixture.playback.goToStart();
    QCOMPARE(fixture.playback.currentFrame(), qint64(10));

    fixture.playback.goToEnd();
    QCOMPARE(fixture.playback.currentFrame(), qint64(20));

    // The marks confine playback, not the playhead: stepping or seeking past
    // the out point goes there, so a new out point can be set later on.
    fixture.playback.stepForward();
    QCOMPARE(fixture.playback.currentFrame(), qint64(21));
    fixture.playback.seekFrame(80);
    QCOMPARE(fixture.playback.currentFrame(), qint64(80));
    fixture.playback.seekFrame(5);
    QCOMPARE(fixture.playback.currentFrame(), qint64(5));
}

void TestPlaybackController::clearRangeRestoresFullExtent()
{
    Fixture fixture;
    fixture.playback.setPlaybackRange(10, 20);
    fixture.playback.clearPlaybackRange();

    fixture.playback.goToEnd();
    QCOMPARE(fixture.playback.currentFrame(), qint64(99));
}

void TestPlaybackController::zoomDoesNotConstrainPlaybackOrNavigation()
{
    Fixture fixture(100, 100);
    auto& player = fixture.playback;
    fixture.timeline.setViewportRange(20, 30);
    player.goToEnd();
    QCOMPARE(player.currentFrame(), qint64(99));
    player.goToStart();
    QCOMPARE(player.currentFrame(), qint64(0));
    player.seekFrame(30);
    player.stepForward();
    QCOMPARE(player.currentFrame(), qint64(31));
    player.play();
    fixture.timeline.setViewportRange(0, 9);
    QVERIFY(player.isPlaying());
    QTRY_COMPARE_WITH_TIMEOUT(player.state(), PlayerState::Ended, 2000);
    QCOMPARE(player.currentFrame(), qint64(99));
}

void TestPlaybackController::reviewRangeStopsOnInclusiveEnd()
{
    Fixture fixture(100, 100);
    fixture.playback.setPlaybackRange(20, 30);
    fixture.timeline.setViewportRange(60, 79);
    fixture.playback.seekFrame(25);
    QSignalSpy frames(&fixture.timeline, &TimelineModel::currentFrameChanged);
    fixture.playback.play();
    QTRY_COMPARE_WITH_TIMEOUT(fixture.playback.state(), PlayerState::Ended, 1500);
    QCOMPARE(fixture.playback.currentFrame(), qint64(30));
    bool presentedEnd = false;
    for (const auto& change : frames) {
        const qint64 frame = change.at(0).toLongLong();
        QVERIFY2(frame <= 30, "Playback escaped the inclusive review end");
        presentedEnd |= frame == 30;
    }
    QVERIFY(presentedEnd);

    fixture.playback.play();
    QCOMPARE(fixture.playback.currentFrame(), qint64(20));
    QTRY_COMPARE_WITH_TIMEOUT(fixture.playback.state(), PlayerState::Ended, 1500);
    QCOMPARE(fixture.playback.currentFrame(), qint64(30));
}

void TestPlaybackController::playOutsideRangeRestartsAtStart()
{
    Fixture fixture(100, 100);
    fixture.playback.setPlaybackRange(20, 30);
    fixture.timeline.setViewportRange(60, 79);
    fixture.timeline.setCurrentFrame(80);
    fixture.playback.play();
    QCOMPARE(fixture.playback.currentFrame(), qint64(20));
    QTRY_COMPARE_WITH_TIMEOUT(fixture.playback.state(), PlayerState::Ended, 1500);
}

void TestPlaybackController::inOutMarksConfinePlayback()
{
    Fixture fixture(100, 100);
    fixture.playback.setPlaybackRange(20, 30);
    // The whole clip stays on the timeline and the playhead can sit outside
    // the marks; Play starts from the in point and stops on the out point.
    QCOMPARE(fixture.timeline.viewport().startFrame(), qint64(0));
    QCOMPARE(fixture.timeline.viewport().endFrame(), qint64(99));
    fixture.playback.seekFrame(80);
    QCOMPARE(fixture.playback.currentFrame(), qint64(80));
    fixture.playback.play();
    QCOMPARE(fixture.playback.currentFrame(), qint64(20));
    QTRY_COMPARE_WITH_TIMEOUT(fixture.playback.state(), PlayerState::Ended, 1500);
    QCOMPARE(fixture.playback.currentFrame(), qint64(30));
}

void TestPlaybackController::loopWrapsWithoutEscapingRange()
{
    Fixture fixture(100, 100);
    fixture.playback.setPlaybackRange(20, 30);
    fixture.timeline.setViewportRange(60, 79);
    fixture.timeline.setCurrentFrame(20);
    fixture.playback.setLoopEnabled(true);
    QSignalSpy frames(&fixture.timeline, &TimelineModel::currentFrameChanged);
    fixture.playback.play();
    QTRY_VERIFY_WITH_TIMEOUT([&] {
        int starts = 0;
        for (const auto& change : frames) starts += change.at(0).toLongLong() == 20;
        return starts >= 3;
    }(), 2500);
    fixture.playback.pause();
    bool presentedEnd = false;
    for (const auto& change : frames) {
        const qint64 frame = change.at(0).toLongLong();
        QVERIFY(frame >= 20 && frame <= 30);
        presentedEnd |= frame == 30;
    }
    QVERIFY(presentedEnd);
}

void TestPlaybackController::activeRangeChangeWhilePlayingIsImmediate()
{
    Fixture loopOff(100, 50);
    loopOff.playback.setPlaybackRange(10, 60);
    loopOff.timeline.setCurrentFrame(40);
    loopOff.playback.play();
    loopOff.playback.setPlaybackRange(10, 30);
    QTRY_COMPARE_WITH_TIMEOUT(loopOff.playback.currentFrame(), qint64(30), 500);
    QCOMPARE(loopOff.playback.state(), PlayerState::Ended);

    Fixture loopOn(100, 50);
    loopOn.playback.setPlaybackRange(10, 60);
    loopOn.timeline.setCurrentFrame(40);
    loopOn.playback.setLoopEnabled(true);
    loopOn.playback.play();
    loopOn.playback.setPlaybackRange(10, 30);
    QTRY_VERIFY_WITH_TIMEOUT(loopOn.playback.currentFrame() >= 10
                            && loopOn.playback.currentFrame() <= 30, 500);
    QVERIFY(loopOn.playback.isPlaying());
    loopOn.playback.pause();
}

void TestPlaybackController::placeholderExtentIsMarkedAsSuch()
{
    Fixture fixture;
    // The UI relies on this flag to say "no media" while still showing frame
    // numbers, so it must survive ordinary transport use.
    QVERIFY(fixture.timeline.isPlaceholder());

    fixture.playback.stepForward();
    fixture.playback.setLoopEnabled(true);
    QVERIFY(fixture.timeline.isPlaceholder());

    // A real extent clears it.
    fixture.timeline.setFrameCount(240);
    QVERIFY(!fixture.timeline.isPlaceholder());
}

void TestPlaybackController::hasNoMediaInPhaseZero()
{
    Fixture fixture;
    // A placeholder extent must never be mistaken for an open file.
    QVERIFY(!fixture.playback.hasMedia());
}

void TestPlaybackController::transportIsInertWithoutAnExtent()
{
    Fixture fixture(0);
    QCOMPARE(fixture.timeline.frameCount(), qint64(0));
    QCOMPARE(fixture.playback.state(), PlayerState::Empty);

    // Nothing to play and nothing to step to: play() must not claim otherwise.
    fixture.playback.play();
    QCOMPARE(fixture.playback.state(), PlayerState::Empty);

    fixture.playback.stepForward();
    QCOMPARE(fixture.playback.currentFrame(), qint64(0));
}

QTEST_GUILESS_MAIN(TestPlaybackController)
#include "tst_playbackcontroller.moc"
