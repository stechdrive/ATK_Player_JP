#include "media/ScrubAudioWorker.h"

#include "audio/ScrubAudioEngine.h"
#include "media/AudioBuffer.h"
#include "media/AudioSourceReader.h"
#include "media/FrameAudioRange.h"
#include "media/MediaMetadata.h"
#include "media/VideoFrame.h"

#include <QDataStream>
#include <QTemporaryDir>

#include <QDir>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <cmath>

using atk::media::ScrubAudioWorker;

namespace {

constexpr int kSampleRate = 48000;
constexpr int kChannels = 1;
constexpr int64_t kGrainUs = 80'000;

/// Same fixture the audio review tests use: tones at known media positions.
constexpr int64_t kQuietToneStartUs = 500'000;
constexpr int64_t kLoudToneStartUs = 1'500'000;

QString reviewFixture()
{
    return QDir(QString::fromUtf8(ATK_TEST_MEDIA_DIR))
        .filePath(QStringLiteral("atk_review_10s.mkv"));
}

float peakAmplitude(const QByteArray& pcm)
{
    const auto* samples = reinterpret_cast<const int16_t*>(pcm.constData());
    const qsizetype count = pcm.size() / 2;
    int32_t peak = 0;
    for (qsizetype i = 0; i < count; ++i) {
        peak = std::max<int32_t>(peak, std::abs(static_cast<int32_t>(samples[i])));
    }
    return static_cast<float>(peak) / 32768.0f;
}

} // namespace

/// Covers grain extraction and request coalescing.
///
/// Runs the worker directly rather than through a QAudioSink, so it needs no
/// audio device and is deterministic in CI. What it cannot check is whether the
/// result *sounds* useful for review -- that needs a person.
class TestScrubAudio : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();

    void coversEachSampleExactlyOnce();
    void usesRealPresentationBoundaries();
    void frameStepsNeverIncludeAdjacentSamples();
    void firstAacStepMatchesContinuousAudio();
    void delayedTrackSharesPlaybackAndStepOrigin();
    void resampledStepsMatchContinuousPcmThroughEof();
    void deliversGrainForRequestedPosition();
    void grainContentMatchesThePosition();
    void grainIsRoughlyTheRequestedLength();
    void dropsRequestsOlderThanTheNewest();
    void newestRequestStillDelivers();
    void repeatedPositionsUseTheCache();
    void refusesGrainsFromAnotherSource();
    void unavailableAudioIsReportedNotFatal();

    void grainIsCentredOnTheRequestedPosition();
    void reversesSampleFramesNotBytes();
    void reversalPreservesChannelOrder();
    void reversalIsItsOwnInverse();
    void refusesToReverseATrivialBuffer();
};

void TestScrubAudio::initTestCase()
{
    if (!QFileInfo::exists(reviewFixture())) {
        QSKIP("Review fixture not found; build the atk_test_media target first.");
    }
    qRegisterMetaType<quint64>("quint64");
}

void TestScrubAudio::coversEachSampleExactlyOnce()
{
    using namespace atk::media;
    for (const FrameRate rate : {FrameRate{24, 1}, FrameRate{24000, 1001},
                                 FrameRate{30000, 1001}, FrameRate{60000, 1001}}) {
        MediaMetadata metadata;
        metadata.frameRate = rate;
        metadata.videoTimeBase = {1, 1000}; // deliberately coarse container ticks
        metadata.videoStartTime = 1234;
        for (const int hz : {44100, 48000}) {
            int64_t previousEnd = 0;
            const auto pts = [rate](int64_t i) {
                return (i * rate.denominator * 1000 + rate.numerator / 2) / rate.numerator;
            };
            for (int i = 0; i < 10000; ++i) {
                VideoFrame frame;
                frame.frameIndex = i;
                frame.ptsTicks = metadata.videoStartTime + pts(i);
                frame.durationTicks = pts(i + 1) - pts(i);
                frame.hasNextTimestamp = true;
                const auto range = frameAudioRange(frame, metadata, hz, 0);
                QCOMPARE(range.first, previousEnd);
                QCOMPARE(range.end, ((i + 1LL) * hz * rate.denominator + rate.numerator / 2)
                                    / rate.numerator);
                if (hz == 48000 && rate.numerator == 24) QCOMPARE(range.count(), 2000);
                if (hz == 48000 && rate.numerator == 24000) QCOMPARE(range.count(), 2002);
                previousEnd = range.end;
            }
        }
    }
}

void TestScrubAudio::usesRealPresentationBoundaries()
{
    using namespace atk::media;
    MediaMetadata metadata;
    metadata.frameRate = {24, 1};
    metadata.videoTimeBase = {1, 1000};
    metadata.videoStartTime = 501;
    VideoFrame frame;
    frame.frameIndex = 1;
    frame.ptsTicks = 551;
    frame.durationTicks = 75;
    frame.hasNextTimestamp = true;
    const auto range = frameAudioRange(frame, metadata, 48000, -10000);
    QCOMPARE(range.first, 1920);
    QCOMPARE(range.end, 5520);
    frame.ptsTicks = 543;
    QCOMPARE(frameAudioRange(frame, metadata, 48000, 250000).count(), 3600);
    QCOMPARE(frameAudioRange(frame, metadata, 0, 0).count(), 0);
    frame.frameIndex = 0;
    frame.ptsTicks = 501;
    frame.durationTicks = 41;
    frame.hasNextTimestamp = false;
    QCOMPARE(frameAudioRange(frame, metadata, 48000, 0).count(), 2000);
    metadata.variableTimingHint = true;
    frame.durationTicks = 42;
    frame.hasNextTimestamp = true;
    const auto before = frameAudioRange(frame, metadata, 48000, 0);
    frame.frameIndex = 1;
    frame.ptsTicks = 543;
    frame.durationTicks = 75;
    const auto after = frameAudioRange(frame, metadata, 48000, 0);
    QCOMPARE(before.end, 2016);
    QCOMPARE(before.end, after.first);
}

void TestScrubAudio::frameStepsNeverIncludeAdjacentSamples()
{
    // A deterministic PCM ramp makes even a one-sample leak observable.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    constexpr int count = 4 * kSampleRate;
    const auto sample = [](int i) { return qint16((i % 30000) + 1); };
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    quint64 sequence = 0;
    for (int sign : {1, -1}) {
        const quint64 generation = sign == 1 ? 1 : 2;
        QFile wav(dir.filePath(QString::number(generation) + QStringLiteral(".wav")));
        QVERIFY(wav.open(QIODevice::WriteOnly));
        QDataStream stream(&wav);
        stream.setByteOrder(QDataStream::LittleEndian);
        stream.writeRawData("RIFF", 4);
        stream << quint32(36 + count * 2);
        stream.writeRawData("WAVEfmt ", 8);
        stream << quint32(16) << quint16(1) << quint16(1) << quint32(kSampleRate)
               << quint32(kSampleRate * 2) << quint16(2) << quint16(16);
        stream.writeRawData("data", 4);
        stream << quint32(count * 2);
        for (int i = 0; i < count; ++i) stream << qint16(sign * sample(i));
        wav.close();

        worker.openSource(wav.fileName(), kSampleRate, 1, generation);
        worker.supersedeBefore(sequence + 2);
        worker.requestSamples(0, 2000, ++sequence, generation);
        QVERIFY(spy.isEmpty());
        for (int first : {2000, 0, 4000, 2000, -400, 100123, count - 1000, 2000}) {
            worker.requestSamples(first, first + 2000, ++sequence, generation);
            QCOMPARE(spy.size(), 1);
            const QByteArray pcm = spy.takeFirst().at(0).toByteArray();
            QCOMPARE(pcm.size(), 4000);
            const auto* samples = reinterpret_cast<const qint16*>(pcm.constData());
            for (int i = 0; i < 2000; ++i) {
                const int n = first + i;
                QCOMPARE(samples[i], n < 0 || n >= count ? 0 : sign * sample(n));
            }
        }
    }
}

void TestScrubAudio::firstAacStepMatchesContinuousAudio()
{
    using namespace atk::media;
    const QString path = QDir(QString::fromUtf8(ATK_TEST_MEDIA_DIR))
                             .filePath(QStringLiteral("atk_fixture_48f.mp4"));
    const AudioFormat format{48000, 1, 2};
    AudioSourceReader reader;
    QString error;
    QVERIFY2(reader.open(path, format, &error), qPrintable(error));
    AudioChunk chunk;
    QByteArray reference;
    constexpr int samples = 2000; // 48 kHz, 24 fps fixture
    while (reference.size() < samples * format.bytesPerFrame()) {
        QVERIFY2(reader.readChunk(chunk, &error), qPrintable(error));
        reference.append(chunk.pcm);
    }

    ScrubAudioWorker worker;
    worker.openSource(path, format.sampleRate, format.channelCount, 1);
    QSignalSpy ready(&worker, &ScrubAudioWorker::grainReady);
    worker.requestSamples(0, samples, 1, 1);
    QCOMPARE(ready.size(), 1);
    QCOMPARE(ready.constFirst().at(0).toByteArray(), reference.left(samples * format.bytesPerFrame()));
}

void TestScrubAudio::delayedTrackSharesPlaybackAndStepOrigin()
{
    using namespace atk::media;
    MediaMetadata metadata;
    metadata.frameRate = {24000, 1001};
    metadata.videoTimeBase = {1, 24000};
    metadata.videoStartTime = 48000;
    metadata.audioStartTimeUs = 2'250'000;
    const auto offset = primaryAudioOffsetUs(metadata);
    QCOMPARE(offset, -250'000);
    VideoFrame frame;
    frame.frameIndex = 5;
    frame.ptsTicks = metadata.videoStartTime + 5 * 1001;
    const auto range = frameAudioRange(frame, metadata, 48000, offset);
    QCOMPARE(range.first, -1990);
    QCOMPARE(range.end, 12);
    QCOMPARE(range.count(), 2002);
}

void TestScrubAudio::resampledStepsMatchContinuousPcmThroughEof()
{
    using namespace atk::media;
    const QString path = QDir(QString::fromUtf8(ATK_TEST_MEDIA_DIR))
                             .filePath(QStringLiteral("atk_external_32k.wav"));
    AudioSourceReader continuous;
    AudioFormat format;
    format.sampleRate = kSampleRate;
    format.channelCount = 1;
    format.bytesPerSample = 2;
    QString error;
    QVERIFY2(continuous.open(path, format, &error), qPrintable(error));
    AudioChunk chunk;
    QByteArray reference;
    while (continuous.readChunk(chunk, &error)) {
        const auto first = (chunk.ptsUs * kSampleRate + 500000) / 1000000;
        QCOMPARE(first, reference.size() / 2);
        reference.append(chunk.pcm);
    }
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(reference.size(), 3 * kSampleRate * 2);
    ScrubAudioWorker worker;
    worker.openSource(path, kSampleRate, 1, 7);
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    quint64 sequence = 0;
    for (const int first : {0, 74201, 142000, 140000, 2000}) {
        worker.requestSamples(first, first + 2000, ++sequence, 7);
        QCOMPARE(spy.size(), 1);
        const auto step = spy.takeFirst().at(0).toByteArray();
        QCOMPARE(step, reference.mid(first * 2, 4000));
    }
}

void TestScrubAudio::deliversGrainForRequestedPosition()
{
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);

    worker.openSource(reviewFixture(), kSampleRate, kChannels, 1);
    worker.requestGrain(kLoudToneStartUs + 100'000, kGrainUs, 1, 1);

    QCOMPARE(spy.count(), 1);

    const QList<QVariant> args = spy.at(0);
    const auto actualStartUs = args.at(2).toLongLong();

    // Grains are centred on the request, so the position under the pointer sits
    // in the middle of what is heard. The audible centre is what must line up;
    // it is snapped to the 20 ms grid, which stays well inside a frame at
    // 24 fps so the alignment is never audible as a timing error.
    const int64_t requested = kLoudToneStartUs + 100'000;
    const int64_t centreUs = actualStartUs + kGrainUs / 2;
    QVERIFY2(std::abs(centreUs - requested) <= ScrubAudioWorker::kGrainAlignUs,
             qPrintable(QStringLiteral("grain centre was %1 us from the request")
                            .arg(centreUs - requested)));
}

void TestScrubAudio::grainContentMatchesThePosition()
{
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    worker.openSource(reviewFixture(), kSampleRate, kChannels, 1);

    // A position the fixture makes loud, and one it makes silent. This is the
    // property that matters for review: what you hear belongs to where you are
    // pointing.
    worker.requestGrain(kLoudToneStartUs + 200'000, kGrainUs, 1, 1);
    QCOMPARE(spy.count(), 1);
    QVERIFY(peakAmplitude(spy.at(0).at(0).toByteArray()) > 0.025f);

    spy.clear();
    worker.requestGrain(5'000'000, kGrainUs, 2, 1);
    QCOMPARE(spy.count(), 1);
    QVERIFY(peakAmplitude(spy.at(0).at(0).toByteArray()) < 0.02f);
}

void TestScrubAudio::grainIsRoughlyTheRequestedLength()
{
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    worker.openSource(reviewFixture(), kSampleRate, kChannels, 1);
    worker.requestGrain(2'000'000, kGrainUs, 1, 1);

    QCOMPARE(spy.count(), 1);

    atk::media::AudioFormat format;
    format.sampleRate = kSampleRate;
    format.channelCount = kChannels;
    format.bytesPerSample = 2;

    const QByteArray pcm = spy.at(0).at(0).toByteArray();
    const int64_t durationUs = format.bytesToMicroseconds(pcm.size());
    QVERIFY2(std::abs(durationUs - kGrainUs) < 10'000,
             qPrintable(QStringLiteral("grain was %1 us").arg(durationUs)));
}

void TestScrubAudio::dropsRequestsOlderThanTheNewest()
{
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    worker.openSource(reviewFixture(), kSampleRate, kChannels, 1);

    // Dragging fast queues several positions. Only the newest is worth
    // decoding; the rest describe places the pointer has already left.
    worker.requestGrain(3'000'000, kGrainUs, 10, 1);
    QCOMPARE(spy.count(), 1);

    spy.clear();
    worker.requestGrain(1'000'000, kGrainUs, 5, 1); // older sequence
    QCOMPARE(spy.count(), 0);
}

void TestScrubAudio::newestRequestStillDelivers()
{
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    worker.openSource(reviewFixture(), kSampleRate, kChannels, 1);

    // Coalescing must not silence scrubbing altogether: each newer request is
    // still served.
    for (quint64 sequence = 1; sequence <= 5; ++sequence) {
        worker.requestGrain(1'000'000 + static_cast<qint64>(sequence) * 100'000,
                            kGrainUs, sequence, 1);
    }
    QCOMPARE(spy.count(), 5);
}

void TestScrubAudio::repeatedPositionsUseTheCache()
{
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    worker.openSource(reviewFixture(), kSampleRate, kChannels, 1);

    // Review scrubbing goes back and forth over the same moment repeatedly, so
    // the same position must give the same audio without re-decoding.
    worker.requestGrain(kQuietToneStartUs + 200'000, kGrainUs, 1, 1);
    QCOMPARE(spy.count(), 1);
    const QByteArray first = spy.at(0).at(0).toByteArray();

    spy.clear();
    worker.requestGrain(kQuietToneStartUs + 200'000, kGrainUs, 2, 1);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toByteArray(), first);
}

void TestScrubAudio::refusesGrainsFromAnotherSource()
{
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    worker.openSource(reviewFixture(), kSampleRate, kChannels, 7);

    // A request tagged with a file that is no longer open must produce nothing,
    // or audio from the previous clip would be heard under the new one.
    worker.requestGrain(1'000'000, kGrainUs, 1, 6);
    QCOMPARE(spy.count(), 0);

    worker.requestGrain(1'000'000, kGrainUs, 2, 7);
    QCOMPARE(spy.count(), 1);
}

void TestScrubAudio::unavailableAudioIsReportedNotFatal()
{
    ScrubAudioWorker worker;
    QSignalSpy unavailable(&worker, &ScrubAudioWorker::sourceUnavailable);
    QSignalSpy grains(&worker, &ScrubAudioWorker::grainReady);

    worker.openSource(QStringLiteral("C:/definitely/not/here_c3d4.mkv"),
                      kSampleRate, kChannels, 1);
    QCOMPARE(unavailable.count(), 1);

    // Requests afterwards are ignored quietly; visual scrubbing carries on.
    worker.requestGrain(1'000'000, kGrainUs, 1, 1);
    QCOMPARE(grains.count(), 0);
}

void TestScrubAudio::grainIsCentredOnTheRequestedPosition()
{
    ScrubAudioWorker worker;
    QSignalSpy spy(&worker, &ScrubAudioWorker::grainReady);
    worker.openSource(reviewFixture(), kSampleRate, kChannels, 1);

    const qint64 requested = 4'000'000;
    worker.requestGrain(requested, kGrainUs, 1, 1);
    QCOMPARE(spy.count(), 1);

    const auto actualStartUs = spy.at(0).at(2).toLongLong();

    // The grain starts about half its length before the request, so its audible
    // middle sits on the frame being pointed at. A start-aligned grain would
    // make every position sound half a grain late.
    const qint64 expectedStart = requested - kGrainUs / 2;
    QVERIFY2(std::abs(actualStartUs - expectedStart) <= ScrubAudioWorker::kGrainAlignUs,
             qPrintable(QStringLiteral("grain started at %1, expected near %2")
                            .arg(actualStartUs).arg(expectedStart)));
}

void TestScrubAudio::reversesSampleFramesNotBytes()
{
    // Mono, so frames and samples coincide and the order is unambiguous.
    QByteArray pcm(8, Qt::Uninitialized);
    auto* samples = reinterpret_cast<int16_t*>(pcm.data());
    samples[0] = 100; samples[1] = 200; samples[2] = 300; samples[3] = 400;

    const QByteArray reversed = atk::audio::ScrubAudioEngine::reverseFrames(pcm, 1);
    const auto* out = reinterpret_cast<const int16_t*>(reversed.constData());

    // Sample values survive intact and only their order changes. Reversing at
    // byte level would corrupt every sample into noise.
    QCOMPARE(reversed.size(), pcm.size());
    QCOMPARE(out[0], int16_t(400));
    QCOMPARE(out[1], int16_t(300));
    QCOMPARE(out[2], int16_t(200));
    QCOMPARE(out[3], int16_t(100));
}

void TestScrubAudio::reversalPreservesChannelOrder()
{
    // Stereo: frames are (L,R) pairs. Frame order reverses; L and R must not
    // swap, or backward scrubbing would flip the stereo image.
    QByteArray pcm(12, Qt::Uninitialized);
    auto* samples = reinterpret_cast<int16_t*>(pcm.data());
    samples[0] = 1; samples[1] = -1;   // frame 0: L=1,  R=-1
    samples[2] = 2; samples[3] = -2;   // frame 1
    samples[4] = 3; samples[5] = -3;   // frame 2

    const QByteArray reversed = atk::audio::ScrubAudioEngine::reverseFrames(pcm, 2);
    const auto* out = reinterpret_cast<const int16_t*>(reversed.constData());

    QCOMPARE(out[0], int16_t(3));  QCOMPARE(out[1], int16_t(-3));
    QCOMPARE(out[2], int16_t(2));  QCOMPARE(out[3], int16_t(-2));
    QCOMPARE(out[4], int16_t(1));  QCOMPARE(out[5], int16_t(-1));
}

void TestScrubAudio::reversalIsItsOwnInverse()
{
    QByteArray pcm(64, Qt::Uninitialized);
    auto* samples = reinterpret_cast<int16_t*>(pcm.data());
    for (int i = 0; i < 32; ++i) {
        samples[i] = static_cast<int16_t>(i * 37 - 500);
    }

    const QByteArray once = atk::audio::ScrubAudioEngine::reverseFrames(pcm, 2);
    const QByteArray twice = atk::audio::ScrubAudioEngine::reverseFrames(once, 2);
    QCOMPARE(twice, pcm);
}

void TestScrubAudio::refusesToReverseATrivialBuffer()
{
    // Too short to have a meaningful order; returned unchanged rather than
    // reinterpreted through a bad frame count.
    const QByteArray tiny(2, char(0));
    QCOMPARE(atk::audio::ScrubAudioEngine::reverseFrames(tiny, 2), tiny);
    QCOMPARE(atk::audio::ScrubAudioEngine::reverseFrames(QByteArray(), 2), QByteArray());
}

QTEST_GUILESS_MAIN(TestScrubAudio)
#include "tst_scrubaudio.moc"
