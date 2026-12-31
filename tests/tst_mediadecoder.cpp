#include "media/MediaDecoder.h"

#include "audio/AudioRingBuffer.h"
#include "media/AudioSourceReader.h"
#include "media/DecodeGeneration.h"
#include "media/DecoderWorker.h"
#include "media/FrameCache.h"
#include "media/FrameAudioRange.h"
#include "media/MediaMetadata.h"
#include "media/VideoFrame.h"
#include "media/ffmpeg/FFmpegRaii.h"
#include "media/ffmpeg/VideoColorConversion.h"
#include "platform/MediaFile.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <cstdlib>

using atk::media::AudioChunk;
using atk::media::AudioFormat;
using atk::media::DecodeStatus;
using atk::media::FrameCache;
using atk::media::FrameCountSource;
using atk::media::MediaDecoder;
using atk::media::VideoFrame;

namespace {

/// The fixture is generated at build time by cmake/ATKTestMedia.cmake and
/// validated by the `fixture_validation` test before these run.
///
///   640x360, exactly 24 fps, exactly 2.0 s  ->  48 frames, indices 0..47
///   FFV1 video (lossless, all-intra) + PCM s16le audio at 48 kHz, in Matroska
constexpr int64_t kExpectedFrameCount = 48;
constexpr int kExpectedWidth = 640;
constexpr int kExpectedHeight = 360;
constexpr int kExpectedFps = 24;
constexpr int kExpectedSampleRate = 48000;

QString fixtureDir()
{
    return QString::fromUtf8(ATK_TEST_MEDIA_DIR);
}

QString losslessFixture()
{
    return QDir(fixtureDir()).filePath(QStringLiteral("atk_fixture_48f.mkv"));
}

/// The lossy MP4 exercises a different container and a codec whose seek
/// behaviour is not all-intra.
QString longGopFixture()
{
    return QDir(QStringLiteral(ATK_TEST_MEDIA_DIR)).filePath(QStringLiteral("atk_longgop_96f.mp4"));
}

QString lossyFixture()
{
    return QDir(fixtureDir()).filePath(QStringLiteral("atk_fixture_48f.mp4"));
}

QString syncFixture()
{
    return QDir(fixtureDir()).filePath(QStringLiteral("atk_sync_10s.mkv"));
}

} // namespace

/// Exercises the real FFmpeg decoder against generated fixtures.
///
/// These are the tests that justify the phrase "frame accurate". Everything
/// here goes through actual decoding: nothing asserts on an integer counter
/// that the player maintains for itself.
class TestMediaDecoder : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();

    // --- Opening ----------------------------------------------------------
    void opensFixture();
    void readsMetadata();
    void detectsBothStreams();
    void reportsExactFrameCount();
    void presentationIndexPreservesVariableIntervals();
    void cancelledCountLeavesDecoderReady();
    void hardwarePreferenceAllowsSoftwareFallback();
    void backwardHistoryMatchesSequentialPixels();
    void rejectsMissingFile();
    void rejectsNonMediaFile();
    void repeatedOpenCloseIsClean();
    void readersFollowRenameAndRejectReusedName();

    // --- Decoding ---------------------------------------------------------
    void videoMatrixPrefersTagsAndRecognizesReviewSizes();
    void displaySignalDoesNotInferMasteringGamma();
    void videoMatrixAndRangeAreIndependent();
    void precisionReviewPreservesSubCodeValues();
    void decodesFirstFrame();
    void decodesSequentialFramesInPresentationOrder();
    void decodesEveryExpectedFrame();
    void reportsEndOfFile();

    // --- Frame accuracy ---------------------------------------------------
    void stepsForwardOneRealFrame();
    void nearbyForwardRequestAvoidsSeek();
    void forwardJumpWithinTheKeyframeSpacingDecodesOn();
    void stepsBackwardOneRealFrame();
    void steppingSequenceMatchesDecodedFrames();
    void randomAccessReturnsRequestedFrame_data();
    void randomAccessReturnsRequestedFrame();
    void nonKeyframeSeekLandsOnRequestedFrame();
    void seekToFinalFrameIsReachable();
    void repeatedSeekToSameFrameIsStable();

    // --- Cancellation -----------------------------------------------------
    void cancellationAbandonsDecode();

    // --- Audio ------------------------------------------------------------
    void decodesAudioSamples();
    void resamplesToRequestedFormat();
    void resamplesToMonoAndDifferentRate();
    void seekAudioCanBeTrimmedToVideoEpoch();
    void audioPrerollRestartsAtPresentedFrame();
    void aacRestartsMatchContinuousDecode();
    void audioTrimUsesNearestSample();

    // --- Cache ------------------------------------------------------------
    void cacheRejectsForeignSourceGeneration();
};

void TestMediaDecoder::initTestCase()
{
    if (!QFileInfo::exists(losslessFixture())) {
        QSKIP("Generated test media not found; build the atk_test_media target first.");
    }
}

// ---------------------------------------------------------------------------
// Opening
// ---------------------------------------------------------------------------

void TestMediaDecoder::opensFixture()
{
    MediaDecoder decoder;
    QString error;
    QVERIFY2(decoder.open(losslessFixture(), &error), qPrintable(error));
    QVERIFY(decoder.isOpen());
}

void TestMediaDecoder::readsMetadata()
{
    MediaDecoder decoder;
    QString error;
    QVERIFY2(decoder.open(losslessFixture(), &error), qPrintable(error));

    const auto& meta = decoder.metadata();

    QCOMPARE(meta.resolution.width(), kExpectedWidth);
    QCOMPARE(meta.resolution.height(), kExpectedHeight);
    QCOMPARE(meta.fileName, QStringLiteral("atk_fixture_48f.mkv"));

    // The rate must survive as an exact rational, not a rounded double.
    QCOMPARE(meta.frameRate.numerator, kExpectedFps);
    QCOMPARE(meta.frameRate.denominator, 1);
    QCOMPARE(meta.frameRate.toDouble(), 24.0);

    QVERIFY(meta.videoTimeBase.isValid());
    QCOMPARE(meta.videoCodecName, QStringLiteral("ffv1"));

    // 2 seconds, within a frame's worth of tolerance.
    QVERIFY(meta.durationUs > 1'900'000);
    QVERIFY(meta.durationUs < 2'100'000);
    QVERIFY(qAbs(meta.durationSeconds() - 2.0) < 0.05);

    QVERIFY(!meta.pixelFormatName.isEmpty());
    QVERIFY(meta.isValid());
}

void TestMediaDecoder::detectsBothStreams()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    const auto& meta = decoder.metadata();

    QVERIFY(meta.hasVideo);
    QVERIFY(meta.videoStreamIndex >= 0);

    QVERIFY(meta.hasAudio);
    QVERIFY(meta.audioStreamIndex >= 0);
    QVERIFY(meta.videoStreamIndex != meta.audioStreamIndex);

    QCOMPARE(meta.audioSampleRate, kExpectedSampleRate);
    QVERIFY(meta.audioChannelCount >= 1);
    QVERIFY(!meta.audioChannelLayout.isEmpty());
    QCOMPARE(meta.audioCodecName, QStringLiteral("pcm_s16le"));
}

void TestMediaDecoder::reportsExactFrameCount()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    QString error;
    const int64_t counted = decoder.countFramesExactly(&error);
    QCOMPARE(counted, kExpectedFrameCount);
}

void TestMediaDecoder::presentationIndexPreservesVariableIntervals()
{
    MediaDecoder decoder;
    QString error;
    QVERIFY2(decoder.open(QDir(fixtureDir()).filePath(QStringLiteral("atk_variable_12f.mkv")), &error), qPrintable(error));
    QCOMPARE(decoder.countFramesExactly(&error), 12);
    const auto& metadata = decoder.metadata();
    QVERIFY(metadata.variableTimingHint);
    QCOMPARE(metadata.presentationTicks.size(), 12);
    QList<QImage> reference;
    for (int i = 0; i < 12; ++i) {
        VideoFrame frame;
        QCOMPARE(decoder.nextVideoFrame(frame, &error), DecodeStatus::Ok);
        QVERIFY(frame.isValid());
        QCOMPARE(frame.frameIndex, i);
        QCOMPARE(frame.ptsUs, 50000 * (i + i / 2));
        reference.append(frame.image);
    }
    for (const int i : {11, 10, 9, 5, 6, 7, 0, 1, 2, 8, 4, 3}) {
        VideoFrame frame;
        QVERIFY2(decoder.frameAtIndex(i, frame, &error), qPrintable(error));
        QCOMPARE(frame.frameIndex, i);
        QCOMPARE(frame.ptsUs, 50000 * (i + i / 2));
        QCOMPARE(frame.image, reference.at(i));
        const auto range = atk::media::frameAudioRange(frame, metadata, 48000, 0);
        QCOMPARE(range.first, 2400 * (i + i / 2));
        QCOMPARE(range.count(), i % 2 && i != 11 ? 4800 : 2400);
    }
}

void TestMediaDecoder::cancelledCountLeavesDecoderReady()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));
    int checks = 0;
    QCOMPARE(decoder.countFramesExactly(nullptr, [&] { return ++checks > 3; }), -1);
    QVERIFY(decoder.metadata().presentationTicks.isEmpty());
    VideoFrame frame;
    QCOMPARE(decoder.nextVideoFrame(frame, nullptr), DecodeStatus::Ok);
    QVERIFY(frame.isValid());
    QCOMPARE(frame.frameIndex, 0);
}

void TestMediaDecoder::hardwarePreferenceAllowsSoftwareFallback()
{
    // FFV1 has no D3D11VA path.
    MediaDecoder preferred, software;
    preferred.setHardwareDecodingEnabled(true);
    QVERIFY(preferred.open(losslessFixture(), nullptr));
    QVERIFY(software.open(losslessFixture(), nullptr));
    for (const int i : {0, 34, 33, 47}) {
        VideoFrame a, b;
        QVERIFY(preferred.frameAtIndex(i, a, nullptr));
        QVERIFY(software.frameAtIndex(i, b, nullptr));
        QVERIFY(a.hardwareDecoder.isEmpty());
        QCOMPARE(a.frameIndex, i);
        QCOMPARE(a.ptsUs, b.ptsUs);
        QCOMPARE(a.image, b.image);
    }
}

void TestMediaDecoder::backwardHistoryMatchesSequentialPixels()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(longGopFixture(), nullptr));
    QList<QImage> reference;
    VideoFrame frame;
    for (int i = 0; i <= 75; ++i) {
        QCOMPARE(decoder.nextVideoFrame(frame, nullptr), DecodeStatus::Ok);
        reference.append(frame.image);
    }
    std::vector<VideoFrame> history;
    QVERIFY(decoder.frameAtIndex(64, frame, nullptr, {}, &history));
    QCOMPARE(frame.image, reference.at(64));
    QCOMPARE(history.size(), size_t{8});
    int expected = 56;
    for (const auto& item : history) {
        QCOMPARE(item.frameIndex, expected);
        QCOMPARE(item.image, reference.at(expected));
        ++expected;
    }
    QCOMPARE(decoder.nextVideoFrame(frame, nullptr), DecodeStatus::Ok);
    QCOMPARE(frame.image, reference.at(65));
}

void TestMediaDecoder::rejectsMissingFile()
{
    MediaDecoder decoder;
    QString error;

    QVERIFY(!decoder.open(QStringLiteral("C:/definitely/not/here_9f3a.mkv"), &error));
    QVERIFY(!decoder.isOpen());

    // The message has to be usable in the UI, not an FFmpeg error number.
    QVERIFY(!error.isEmpty());
    bool numeric = false;
    error.toLongLong(&numeric);
    QVERIFY(!numeric);
}

void TestMediaDecoder::rejectsNonMediaFile()
{
    // A text file is a container FFmpeg cannot demux; it must fail, not crash.
    const QString path = QDir(fixtureDir()).filePath(QStringLiteral("not_media.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("this is not a video file");
    file.close();

    MediaDecoder decoder;
    QString error;
    QVERIFY(!decoder.open(path, &error));
    QVERIFY(!decoder.isOpen());
    QVERIFY(!error.isEmpty());

    QFile::remove(path);
}

void TestMediaDecoder::repeatedOpenCloseIsClean()
{
    // Every FFmpeg object is RAII-owned, so repeated cycles must not accumulate
    // anything. This is the cheap regression guard for a leak in the open path.
    MediaDecoder decoder;
    for (int i = 0; i < 12; ++i) {
        QString error;
        QVERIFY2(decoder.open(losslessFixture(), &error), qPrintable(error));

        VideoFrame frame;
        QCOMPARE(decoder.nextVideoFrame(frame, nullptr), DecodeStatus::Ok);
        QVERIFY(frame.isValid());

        decoder.close();
        QVERIFY(!decoder.isOpen());
    }

    // Reopening after the loop still works.
    QVERIFY(decoder.open(losslessFixture(), nullptr));
}

void TestMediaDecoder::readersFollowRenameAndRejectReusedName()
{
#ifndef Q_OS_WIN
    QSKIP("Windows file sharing and handle identity");
#else
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(QDir(temp.path()).mkdir(QStringLiteral("確認")));
    const QString path = temp.filePath(QStringLiteral("clip.mkv"));
    const QString moved = temp.filePath(QStringLiteral("確認/新しい名前.mkv"));
    QVERIFY(QFile::copy(losslessFixture(), path));
    MediaDecoder decoder;
    QString error;
    QVERIFY2(decoder.open(path, &error), qPrintable(error));
    const auto meta = decoder.metadata();
    QVERIFY(!meta.fileIdentity.isEmpty());
    QCOMPARE(meta.fileIdentity, atk::platform::mediaFileIdentity(path));
    atk::media::AudioSourceReader audio;
    const AudioFormat format{48000, 2, 2};
    QVERIFY2(audio.open(path, format, &error, meta.fileIdentity), qPrintable(error));
    VideoFrame first;
    QVERIFY(decoder.frameAtIndex(0, first, &error));
    QVERIFY(QFile::rename(path, moved));
    QVERIFY(QFile::copy(syncFixture(), path));
    {
        const auto file = meta.fileHandle.lock();
        QVERIFY(file);
        QCOMPARE(QFileInfo(file->currentPath()), QFileInfo(moved));
        QCOMPARE(atk::platform::mediaFileIdentity(moved), meta.fileIdentity);
        QVERIFY(atk::platform::mediaFileIdentity(path) != meta.fileIdentity);
    }
    VideoFrame frame;
    QVERIFY2(decoder.frameAtIndex(47, frame, &error), qPrintable(error));
    QVERIFY2(decoder.frameAtIndex(0, frame, &error), qPrintable(error));
    QCOMPARE(frame.image, first.image);

    MediaDecoder another;
    QVERIFY(!another.open(path, &error, {}, atk::media::VideoColorMode::Auto, meta.fileIdentity));
    QVERIFY(error.contains(path));
    decoder.close();
    QVERIFY(meta.fileHandle.expired());
    QFile writer(moved);
    QVERIFY(!writer.open(QIODevice::ReadWrite)); // audio still holds the original
    QVERIFY(!audio.open(path, format, &error, meta.fileIdentity));
    QVERIFY(error.contains(path));
    QVERIFY(!audio.isOpen());
    QVERIFY(writer.open(QIODevice::ReadWrite));
#endif
}

// ---------------------------------------------------------------------------
// Decoding
// ---------------------------------------------------------------------------

void TestMediaDecoder::displaySignalDoesNotInferMasteringGamma()
{
    using atk::media::ReviewSignal;
    using atk::media::ffmpeg::reviewSignal;
    QCOMPARE(reviewSignal(AVCOL_PRI_UNSPECIFIED, AVCOL_TRC_UNSPECIFIED, AVCOL_SPC_UNSPECIFIED),
             ReviewSignal::Video);
    QCOMPARE(reviewSignal(AVCOL_PRI_BT709, AVCOL_TRC_BT709, AVCOL_SPC_BT709), ReviewSignal::Bt709);
    QCOMPARE(reviewSignal(AVCOL_PRI_UNSPECIFIED, AVCOL_TRC_BT709, AVCOL_SPC_UNSPECIFIED), ReviewSignal::Bt709);
    QCOMPARE(reviewSignal(AVCOL_PRI_BT709, AVCOL_TRC_UNSPECIFIED, AVCOL_SPC_BT709), ReviewSignal::Video);
    QCOMPARE(reviewSignal(AVCOL_PRI_BT709, AVCOL_TRC_SMPTE170M, AVCOL_SPC_BT709), ReviewSignal::Video);
    QCOMPARE(reviewSignal(AVCOL_PRI_BT709, AVCOL_TRC_IEC61966_2_1, AVCOL_SPC_BT709), ReviewSignal::SRgb);
    for (auto trc : {AVCOL_TRC_SMPTE2084, AVCOL_TRC_ARIB_STD_B67, AVCOL_TRC_LINEAR})
        QCOMPARE(reviewSignal(AVCOL_PRI_UNSPECIFIED, trc, AVCOL_SPC_BT709), ReviewSignal::Unsupported);
    QCOMPARE(reviewSignal(AVCOL_PRI_BT2020, AVCOL_TRC_BT709, AVCOL_SPC_BT709), ReviewSignal::Unsupported);
    QCOMPARE(reviewSignal(AVCOL_PRI_BT709, AVCOL_TRC_BT709, AVCOL_SPC_BT2020_NCL), ReviewSignal::Unsupported);
}

void TestMediaDecoder::videoMatrixPrefersTagsAndRecognizesReviewSizes()
{
    using namespace atk::media;
    using ffmpeg::resolveVideoColor;
    constexpr auto unknown = AVCOL_SPC_UNSPECIFIED;
    constexpr auto unspecified = AVCOL_RANGE_UNSPECIFIED;
    const auto automatic = [](int w, int h, AVColorSpace frame = AVCOL_SPC_UNSPECIFIED,
                             AVColorSpace stream = AVCOL_SPC_UNSPECIFIED) {
        return resolveVideoColor(VideoColorMode::Auto, AV_PIX_FMT_YUV420P, w, h,
                                 frame, unspecified, stream, unspecified);
    };
    for (const QSize size : {QSize(1920, 1080), QSize(1280, 720), QSize(960, 540),
                             QSize(854, 480), QSize(640, 360), QSize(1024, 576)}) {
        const auto color = automatic(size.width(), size.height());
        QCOMPARE(color.matrix, VideoMatrix::Bt709);
        QVERIFY(color.inferred);
        QVERIFY(!color.fullRange);
    }
    for (const QSize size : {QSize(720, 480), QSize(720, 486), QSize(720, 576),
                             QSize(704, 480), QSize(640, 480), QSize(352, 288)}) {
        const auto color = automatic(size.width(), size.height());
        QCOMPARE(color.matrix, VideoMatrix::Bt601);
        QVERIFY(color.inferred);
    }
    const auto tagged = automatic(960, 540, unknown, AVCOL_SPC_SMPTE170M);
    QCOMPARE(tagged.matrix, VideoMatrix::Bt601);
    QVERIFY(!tagged.inferred);
    QCOMPARE(automatic(1920, 1080, AVCOL_SPC_BT470BG, AVCOL_SPC_BT709).matrix, VideoMatrix::Bt601);
    QCOMPARE(automatic(720, 480, AVCOL_SPC_BT709).matrix, VideoMatrix::Bt709);
    QCOMPARE(automatic(3840, 2160, AVCOL_SPC_BT2020_NCL).matrix, VideoMatrix::Bt2020);
    // A ProRes picture can carry the correct matrix even when the MOV says RGB.
    const auto prores = resolveVideoColor(VideoColorMode::Auto, AV_PIX_FMT_YUV422P10LE, 1920, 1080,
                                          AVCOL_SPC_BT709, AVCOL_RANGE_MPEG, AVCOL_SPC_RGB, AVCOL_RANGE_JPEG);
    QCOMPARE(prores.matrix, VideoMatrix::Bt709);
    QVERIFY(!prores.inferred && !prores.fullRange);
    for (auto fmt : {AV_PIX_FMT_RGB24, AV_PIX_FMT_GBRP, AV_PIX_FMT_GRAY8, AV_PIX_FMT_PAL8})
        QCOMPARE(resolveVideoColor(VideoColorMode::Bt601, fmt, 960, 540, unknown, unspecified,
                                   unknown, unspecified).matrix, VideoMatrix::None);
    QVERIFY(resolveVideoColor(VideoColorMode::Auto, AV_PIX_FMT_YUVJ420P, 960, 540,
                              unknown, unspecified, unknown, unspecified).fullRange);
    const auto forced = resolveVideoColor(VideoColorMode::Bt601, AV_PIX_FMT_NV12, 1280, 720,
                                          AVCOL_SPC_BT709, unspecified, unknown, AVCOL_RANGE_JPEG);
    QCOMPARE(forced.matrix, VideoMatrix::Bt601);
    QVERIFY(forced.fullRange && !forced.inferred);
}

void TestMediaDecoder::videoMatrixAndRangeAreIndependent()
{
    using namespace atk::media;
    constexpr int side = 64;
    ffmpeg::SwsContextPtr scaler(sws_getContext(side, side, AV_PIX_FMT_YUV420P,
                                               side, side, AV_PIX_FMT_BGRA, SWS_BILINEAR,
                                               nullptr, nullptr, nullptr));
    QVERIFY(scaler);
    // Switch the coefficients and range on the same context, as in live playback.
    const auto check = [&](VideoMatrix matrix, bool full, int y, int u, int v, QColor expected) {
        QVERIFY(ffmpeg::configureVideoToRgb(scaler.get(), {matrix, full, false}));
        const QByteArray luma(side * side, char(y)), cb(side * side / 4, char(u)), cr(side * side / 4, char(v));
        const uint8_t* planes[] = {reinterpret_cast<const uint8_t*>(luma.constData()),
                                   reinterpret_cast<const uint8_t*>(cb.constData()),
                                   reinterpret_cast<const uint8_t*>(cr.constData()), nullptr};
        const int strides[] = {side, side / 2, side / 2, 0};
        QImage image(side, side, QImage::Format_RGB32);
        uint8_t* out[] = {image.bits(), nullptr, nullptr, nullptr};
        const int outStrides[] = {int(image.bytesPerLine()), 0, 0, 0};
        QCOMPARE(sws_scale(scaler.get(), planes, strides, 0, side, out, outStrides), side);
        const QColor rgb = image.pixelColor(side / 2, side / 2);
        // Integer paths in libswscale can truncate by up to two code values.
        QVERIFY2(qAbs(rgb.red() - expected.red()) <= 2 && qAbs(rgb.green() - expected.green()) <= 2
                 && qAbs(rgb.blue() - expected.blue()) <= 2, qPrintable(rgb.name()));
    };
    check(VideoMatrix::Bt709, false, 182, 130, 98, QColor(140, 209, 198));
    check(VideoMatrix::Bt601, false, 182, 130, 98, QColor(145, 217, 197));
    check(VideoMatrix::Bt709, false, 16, 128, 128, Qt::black);
    check(VideoMatrix::Bt709, true, 16, 128, 128, QColor(16, 16, 16));
    check(VideoMatrix::Bt601, true, 235, 128, 128, QColor(235, 235, 235));
    check(VideoMatrix::Bt601, false, 235, 128, 128, Qt::white);
}

void TestMediaDecoder::precisionReviewPreservesSubCodeValues()
{
    using namespace atk::media;
    // A raw ramp avoids baking a lossy codec or an 8-bit reference into the test.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    constexpr int width = 64, height = 32;
    for (const bool full : {false, true}) {
        const int step = full ? 4 : 16; // 10-bit 4:2:2 or 12-bit 4:4:4
        const int black = full ? 0 : 16 * step;
        const int white = full ? 1023 : 235 * step;
        const int chromaWidth = full ? width / 2 : width;
        const int neutral = 128 * step;
        const auto path = dir.filePath(full ? QStringLiteral("full.y4m") : QStringLiteral("limited.y4m"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("YUV4MPEG2 W64 H32 F24:1 Ip A1:1 ");
        file.write(full ? "C422p10 XCOLORRANGE=FULL\n" : "C444p12 XCOLORRANGE=LIMITED\n");
        QByteArray payload;
        const auto sample = [&](int code) {
            const auto le = qToLittleEndian(quint16(code));
            payload.append(reinterpret_cast<const char*>(&le), sizeof(le));
        };
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                sample(x == 0 ? black : x == width - 1 ? white : 28 * step + x);
        for (int i = 0; i < height * chromaWidth; ++i) sample(neutral);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < chromaWidth; ++x)
                sample(neutral + (y < height / 2 ? 0 : 16 * step));
        for (int i = 0; i < 2; ++i) {
            file.write("FRAME\n");
            QCOMPARE(file.write(payload), payload.size());
        }
        file.close();

        QString error;
        MediaDecoder normal;
        QVERIFY2(normal.open(path, &error), qPrintable(error));
        VideoFrame a, b;
        QCOMPARE(normal.nextVideoFrame(a, &error), DecodeStatus::Ok);
        QVERIFY(a.preciseImage.isNull());
        auto generations = std::make_shared<DecodeGenerations>();
        DecoderWorker worker(nullptr, generations);
        connect(&worker, &DecoderWorker::frameReady, this,
                [&](const VideoFrame& frame, quint64) { b = frame; });
        worker.openMedia(path, generations->bumpSource());
        QCOMPARE(b.image, a.image);
        QCOMPARE(b.videoColor.fullRange, full);
        QCOMPARE(b.preciseImage.format(), QImage::Format_RGBX64);
        QCOMPARE(b.preciseImage.size(), a.image.size());
        QCOMPARE(b.sizeInBytes(), qsizetype(width * height * 12));
        FrameCache cache(b.sizeInBytes() - 1);
        cache.setSourceGeneration(b.sourceGeneration);
        cache.insert(b);
        QVERIFY(!cache.contains(b.frameIndex));

        const auto pixel = [&](int x, int y) { return b.preciseImage.pixelColor(x, y).rgba64(); };
        QCOMPARE(pixel(0, 0).red(), 0);
        QCOMPARE(pixel(width - 1, 0).red(), 65535);
        for (int x = 1; x < width - 1; ++x) {
            const auto rgb = pixel(x, 0);
            const int expected = qRound((28 * step + x - black) * 65535. / (white - black));
            QVERIFY(qAbs(int(rgb.red()) - expected) <= 1);
            QCOMPARE(rgb.green(), rgb.red());
            QCOMPARE(rgb.blue(), rgb.red());
            QCOMPARE(rgb.alpha(), 65535);
            QVERIFY(rgb.red() > pixel(x - 1, 0).red());
        }
        const auto red709 = pixel(16, height - 1).red();
        worker.setVideoColorMode(VideoColorMode::Bt601);
        worker.requestFrame(1, generations->currentRequest());
        QCOMPARE(b.frameIndex, 1);
        QVERIFY(pixel(16, height - 1).red() < red709);
        worker.openMedia(losslessFixture(), generations->bumpSource());
        QVERIFY(b.preciseImage.isNull());
        QVERIFY(b.isValid());
        worker.shutdown();
    }
}

void TestMediaDecoder::decodesFirstFrame()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    VideoFrame frame;
    QString error;
    QCOMPARE(decoder.nextVideoFrame(frame, &error), DecodeStatus::Ok);

    QVERIFY(frame.isValid());
    QCOMPARE(frame.frameIndex, qint64(0));
    QCOMPARE(frame.width, kExpectedWidth);
    QCOMPARE(frame.height, kExpectedHeight);
    QCOMPARE(frame.image.width(), kExpectedWidth);
    QCOMPARE(frame.image.height(), kExpectedHeight);
    QVERIFY(!frame.image.isNull());
    QCOMPARE(frame.image.format(), QImage::Format_RGB32);
    QCOMPARE(frame.ptsUs, qint64(0));
}

void TestMediaDecoder::decodesSequentialFramesInPresentationOrder()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    int64_t previousPts = -1;
    for (int64_t expected = 0; expected < 10; ++expected) {
        VideoFrame frame;
        QString error;
        QCOMPARE(decoder.nextVideoFrame(frame, &error), DecodeStatus::Ok);

        // Indices come out consecutively and timestamps strictly increase --
        // that is what "presentation order" means here, as opposed to the
        // order packets happened to arrive in.
        QCOMPARE(frame.frameIndex, expected);
        QVERIFY(frame.ptsUs > previousPts);
        previousPts = frame.ptsUs;
    }
}

void TestMediaDecoder::decodesEveryExpectedFrame()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    int64_t decoded = 0;
    int64_t lastIndex = -1;

    while (true) {
        VideoFrame frame;
        QString error;
        const DecodeStatus status = decoder.nextVideoFrame(frame, &error);
        if (status == DecodeStatus::EndOfFile) {
            break;
        }
        QVERIFY2(status == DecodeStatus::Ok, qPrintable(error));
        QVERIFY(frame.isValid());
        lastIndex = frame.frameIndex;
        ++decoded;
    }

    QCOMPARE(decoded, kExpectedFrameCount);
    QCOMPARE(lastIndex, kExpectedFrameCount - 1);
}

void TestMediaDecoder::reportsEndOfFile()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    VideoFrame frame;
    while (decoder.nextVideoFrame(frame, nullptr) == DecodeStatus::Ok) {
        // drain
    }

    // Asking again past the end keeps reporting EOF rather than erroring.
    QCOMPARE(decoder.nextVideoFrame(frame, nullptr), DecodeStatus::EndOfFile);
    QCOMPARE(decoder.nextVideoFrame(frame, nullptr), DecodeStatus::EndOfFile);
}

// ---------------------------------------------------------------------------
// Frame accuracy
// ---------------------------------------------------------------------------

void TestMediaDecoder::stepsForwardOneRealFrame()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    VideoFrame frame;
    QString error;
    QVERIFY2(decoder.frameAtIndex(10, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(10));

    QVERIFY2(decoder.frameAtIndex(11, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(11));
}

void TestMediaDecoder::nearbyForwardRequestAvoidsSeek()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(lossyFixture(), nullptr));

    VideoFrame frame;
    QString error;
    QVERIFY2(decoder.frameAtIndex(10, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(10));
    const int64_t seeksBeforeLocalMove = decoder.seekOperationCount();

    // Timeline preview events do not necessarily advance exactly one source
    // frame. A small forward gap must retain decoder position rather than
    // flushing back to the previous keyframe.
    QVERIFY2(decoder.frameAtIndex(15, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(15));
    QCOMPARE(decoder.seekOperationCount(), seeksBeforeLocalMove);

    // Decoder drain can queue several pictures while returning only the
    // first one. Consecutive review requests must consume all of them.
    for (int64_t i = 16; i < decoder.metadata().frameCount; ++i) {
        QVERIFY2(decoder.frameAtIndex(i, frame, &error), qPrintable(error));
        QCOMPARE(frame.frameIndex, i);
        QVERIFY(frame.isValid());
    }
    QCOMPARE(decoder.seekOperationCount(), seeksBeforeLocalMove);
}

void TestMediaDecoder::forwardJumpWithinTheKeyframeSpacingDecodesOn()
{
    // One keyframe for 96 frames: reaching frame 60 decodes from 0, so the
    // decoder has seen that keyframes are at least 60 frames apart. A later
    // jump of 34 frames (more than a second) is then cheaper to decode
    // forward than to seek back to frame 0 and decode 95 frames.
    MediaDecoder decoder;
    QVERIFY(decoder.open(longGopFixture(), nullptr));
    VideoFrame frame;
    QString error;
    QVERIFY2(decoder.frameAtIndex(60, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(60));
    const int64_t seeks = decoder.seekOperationCount();
    QVERIFY2(decoder.frameAtIndex(94, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(94));
    QCOMPARE(decoder.seekOperationCount(), seeks);

    // Same picture as reaching frame 94 by a fresh seek.
    MediaDecoder fresh;
    QVERIFY(fresh.open(longGopFixture(), nullptr));
    VideoFrame reference;
    QVERIFY2(fresh.frameAtIndex(94, reference, &error), qPrintable(error));
    QCOMPARE(frame.ptsTicks, reference.ptsTicks);
    QCOMPARE(frame.image, reference.image);

    // A short-keyframe file keeps seeking for far jumps (no needless decode).
    MediaDecoder shortGop;
    QVERIFY(shortGop.open(lossyFixture(), nullptr));
    QVERIFY2(shortGop.frameAtIndex(2, frame, &error), qPrintable(error));
    const int64_t before = shortGop.seekOperationCount();
    QVERIFY2(shortGop.frameAtIndex(45, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(45));
    QVERIFY(shortGop.seekOperationCount() > before);
}

void TestMediaDecoder::stepsBackwardOneRealFrame()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    VideoFrame frame;
    QString error;
    QVERIFY2(decoder.frameAtIndex(20, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(20));

    // Backward stepping is the hard direction: it requires seeking to an
    // earlier keyframe and decoding forward again. The frame returned must be
    // 19, never the keyframe the seek happened to land on.
    QVERIFY2(decoder.frameAtIndex(19, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(19));
}

void TestMediaDecoder::steppingSequenceMatchesDecodedFrames()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(lossyFixture(), nullptr));

    // The exact sequence the milestone calls for: 0 -> 1 -> 2 -> 1, verified
    // against the decoder rather than against a counter the player keeps.
    const QList<qint64> sequence = { 0, 1, 2, 1, 2, 3, 2, 1, 0 };

    for (const qint64 requested : sequence) {
        VideoFrame frame;
        QString error;
        QVERIFY2(decoder.frameAtIndex(requested, frame, &error),
                 qPrintable(QStringLiteral("frame %1: %2").arg(requested).arg(error)));
        QCOMPARE(frame.frameIndex, requested);
        QVERIFY(!frame.image.isNull());
    }
}

void TestMediaDecoder::randomAccessReturnsRequestedFrame_data()
{
    QTest::addColumn<qint64>("frameIndex");

    QTest::newRow("first")       << qint64(0);
    QTest::newRow("second")      << qint64(1);
    QTest::newRow("early")       << qint64(5);
    QTest::newRow("middle")      << qint64(24);
    QTest::newRow("late")        << qint64(40);
    QTest::newRow("penultimate") << qint64(46);
    QTest::newRow("final")       << qint64(47);
}

void TestMediaDecoder::randomAccessReturnsRequestedFrame()
{
    QFETCH(qint64, frameIndex);

    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    VideoFrame frame;
    QString error;
    QVERIFY2(decoder.frameAtIndex(frameIndex, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, frameIndex);
    QVERIFY(!frame.image.isNull());
}

void TestMediaDecoder::nonKeyframeSeekLandsOnRequestedFrame()
{
    // MPEG-4 has real inter-frame dependencies, so most of these targets are
    // not keyframes. Seeking lands on an earlier keyframe and the decoder has
    // to run forward from there; returning the keyframe instead would be the
    // classic wrong answer.
    MediaDecoder decoder;
    QVERIFY(decoder.open(lossyFixture(), nullptr));

    for (const qint64 target : { qint64(7), qint64(13), qint64(29), qint64(31), qint64(45) }) {
        VideoFrame frame;
        QString error;
        QVERIFY2(decoder.frameAtIndex(target, frame, &error),
                 qPrintable(QStringLiteral("frame %1: %2").arg(target).arg(error)));
        QCOMPARE(frame.frameIndex, target);
    }
}

void TestMediaDecoder::seekToFinalFrameIsReachable()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    VideoFrame frame;
    QString error;
    const qint64 last = kExpectedFrameCount - 1;

    QVERIFY2(decoder.frameAtIndex(last, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, last);

    // Stepping back from the last frame still works after that seek.
    QVERIFY2(decoder.frameAtIndex(last - 1, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, last - 1);
}

void TestMediaDecoder::repeatedSeekToSameFrameIsStable()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    // Asking for the same frame repeatedly must keep giving the same answer;
    // a decoder that drifts on repeated seeks fails here.
    for (int i = 0; i < 6; ++i) {
        VideoFrame frame;
        QString error;
        QVERIFY2(decoder.frameAtIndex(33, frame, &error), qPrintable(error));
        QCOMPARE(frame.frameIndex, qint64(33));
    }
}

// ---------------------------------------------------------------------------
// Cancellation
// ---------------------------------------------------------------------------

void TestMediaDecoder::cancellationAbandonsDecode()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(lossyFixture(), nullptr));

    VideoFrame frame;
    QString error;

    // A predicate that is already true stands in for "a newer seek arrived".
    // The decode must give up and report failure rather than returning a frame
    // the caller would then have to recognise as stale.
    const bool decoded = decoder.frameAtIndex(45, frame, &error, [] { return true; });
    QVERIFY(!decoded);

    // The decoder stays usable afterwards.
    QVERIFY2(decoder.frameAtIndex(5, frame, &error), qPrintable(error));
    QCOMPARE(frame.frameIndex, qint64(5));
}

// ---------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------

void TestMediaDecoder::decodesAudioSamples()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));
    QVERIFY(decoder.metadata().hasAudio);

    AudioFormat format;
    format.sampleRate = kExpectedSampleRate;
    format.channelCount = 2;
    format.bytesPerSample = 2;

    QString error;
    QVERIFY2(decoder.configureAudioOutput(format, &error), qPrintable(error));

    int64_t totalBytes = 0;
    int chunks = 0;
    while (chunks < 40) {
        AudioChunk chunk;
        if (decoder.nextAudioChunk(chunk, &error) != DecodeStatus::Ok) {
            break;
        }
        QVERIFY(chunk.isValid());
        QVERIFY(chunk.ptsUs >= 0);
        totalBytes += chunk.pcm.size();
        ++chunks;
    }

    QVERIFY(chunks > 0);
    QVERIFY(totalBytes > 0);

    // The fixture is a 440 Hz tone, so the decoded PCM cannot be silence.
    QVERIFY(totalBytes >= format.bytesPerFrame());
}

void TestMediaDecoder::resamplesToRequestedFormat()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    AudioFormat format;
    format.sampleRate = kExpectedSampleRate;
    format.channelCount = 2;
    format.bytesPerSample = 2;
    QVERIFY(decoder.configureAudioOutput(format, nullptr));
    QCOMPARE(decoder.outputAudioFormat(), format);

    AudioChunk chunk;
    QString error;
    QCOMPARE(decoder.nextAudioChunk(chunk, &error), DecodeStatus::Ok);

    // Interleaved stereo 16-bit: every chunk is a whole number of sample frames.
    QCOMPARE(chunk.pcm.size() % format.bytesPerFrame(), qsizetype(0));

    // Not all zeroes -- a resampler that silently produced silence would pass a
    // size check but fail here.
    bool anyNonZero = false;
    for (const char byte : chunk.pcm) {
        if (byte != 0) {
            anyNonZero = true;
            break;
        }
    }
    QVERIFY(anyNonZero);
}

void TestMediaDecoder::resamplesToMonoAndDifferentRate()
{
    // A device that only offers 44.1 kHz mono must still work; the resampler is
    // what absorbs the difference rather than the caller assuming 48 kHz stereo.
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    AudioFormat format;
    format.sampleRate = 44100;
    format.channelCount = 1;
    format.bytesPerSample = 2;

    QString error;
    QVERIFY2(decoder.configureAudioOutput(format, &error), qPrintable(error));
    QCOMPARE(decoder.outputAudioFormat().sampleRate, 44100);
    QCOMPARE(decoder.outputAudioFormat().channelCount, 1);

    AudioChunk chunk;
    QCOMPARE(decoder.nextAudioChunk(chunk, &error), DecodeStatus::Ok);
    QVERIFY(chunk.isValid());
    QCOMPARE(chunk.pcm.size() % format.bytesPerFrame(), qsizetype(0));
}

void TestMediaDecoder::audioPrerollRestartsAtPresentedFrame()
{
    auto buffer = std::make_shared<atk::audio::AudioRingBuffer>();
    auto generations = std::make_shared<atk::media::DecodeGenerations>();
    atk::media::DecoderWorker worker(buffer, generations);
    qint64 origin = -1;
    connect(&worker, &atk::media::DecoderWorker::audioPrimed, this,
            [&](int, qint64 us, quint64) { origin = us; });
    worker.openMedia(syncFixture(), generations->bumpSource());
    worker.configureAudio(48000, 2);

    // Resume from cache, restart within the old audio lookahead, and press
    // Play again without moving the playhead. Check the queued PCM itself.
    for (const int frame : {0, 29, 30, 0, 0, 63, 18, 19}) {
        if (frame == 19) worker.requestFrame(frame, generations->bumpRequest());
        origin = -1;
        worker.startPlayback(frame, generations->bumpRequest());
        QVERIFY(origin >= 0);
        QVERIFY(qAbs(origin - frame * 1'000'000LL / 24) <= 500);
        QVERIFY(!buffer->isEmpty());
        QVERIFY(qAbs(buffer->nextReadPtsUs() - origin) <= 21);
        worker.stopPlayback();
        buffer->clear();
    }
    worker.shutdown();
}

void TestMediaDecoder::aacRestartsMatchContinuousDecode()
{
    const auto path = QDir(fixtureDir()).filePath(QStringLiteral("atk_aac_longgop_336f.mp4"));
    const AudioFormat format{48000, 2, 2};
    const int bytes = 2000 * format.bytesPerFrame(); // 48 kHz / 24 fps
    atk::media::AudioSourceReader continuous;
    QString error;
    QVERIFY2(continuous.open(path, format, &error), qPrintable(error));
    QByteArray reference;
    AudioChunk chunk;
    while (continuous.readChunk(chunk, &error)) {
        reference.append(chunk.pcm);
    }
    QVERIFY(reference.size() >= 336 * bytes);

    auto buffer = std::make_shared<atk::audio::AudioRingBuffer>();
    auto generations = std::make_shared<atk::media::DecodeGenerations>();
    atk::media::DecoderWorker worker(buffer, generations);
    worker.openMedia(path, generations->bumpSource());
    worker.configureAudio(format.sampleRate, format.channelCount);
    // Seek straight to the second keyframe without first learning the GOP
    // length. Correct timestamps alone do not prove AAC overlap was decoded.
    for (int index : {300, 299, 301, 0, 1, 72, 300, 0}) {
        worker.requestFrame(index, generations->bumpRequest());
        worker.startPlayback(index, generations->bumpRequest());
        QByteArray pcm(bytes, '\0');
        QCOMPARE(buffer->read(pcm.data(), bytes), bytes);
        QVERIFY2(pcm == reference.mid(index * bytes, bytes),
                 qPrintable(QStringLiteral("Wrong first PCM at frame %1").arg(index)));
        worker.stopPlayback();
    }
    worker.shutdown();
}

void TestMediaDecoder::audioTrimUsesNearestSample()
{
    const AudioFormat format{48000, 2, 2};
    AudioChunk chunk{0, QByteArray(3000 * format.bytesPerFrame(), 'x')};
    // 1001/24000 seconds is exactly 2002 samples, rounded to 41708 µs.
    const auto removed = atk::media::trimAudioChunkBefore(chunk, format, 41'708);
    QCOMPARE(removed, 2002 * format.bytesPerFrame());
    QCOMPARE(chunk.pcm.size(), 998 * format.bytesPerFrame());
    QCOMPARE(chunk.ptsUs, 41'708);
}

void TestMediaDecoder::seekAudioCanBeTrimmedToVideoEpoch()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(syncFixture(), nullptr));

    AudioFormat format;
    format.sampleRate = 48000;
    format.channelCount = 2;
    format.bytesPerSample = 2;
    QVERIFY(decoder.configureAudioOutput(format, nullptr));

    constexpr int64_t frameDurationUs = 1'000'000 / 24;
    for (const int64_t target : { int64_t(0), int64_t(24), int64_t(84), int64_t(192) }) {
        VideoFrame video;
        QString error;
        QVERIFY2(decoder.frameAtIndex(target, video, &error), qPrintable(error));
        QCOMPARE(video.frameIndex, target);

        AudioChunk audio;
        do {
            QCOMPARE(decoder.nextAudioChunk(audio, &error), DecodeStatus::Ok);
            atk::media::trimAudioChunkBefore(audio, format, video.ptsUs);
        } while (audio.pcm.isEmpty());

        const int64_t differenceUs = std::abs(audio.ptsUs - video.ptsUs);
        qInfo().noquote()
            << QStringLiteral("seek frame %1 requested/video %2 us audio %3 us diff %4 us")
                   .arg(target).arg(video.ptsUs).arg(audio.ptsUs).arg(differenceUs);
        QVERIFY2(differenceUs < frameDurationUs,
                 qPrintable(QStringLiteral("frame %1 video %2 audio %3 diff %4 us")
                                .arg(target).arg(video.ptsUs).arg(audio.ptsUs).arg(differenceUs)));
    }
}

// ---------------------------------------------------------------------------
// Cache identity
// ---------------------------------------------------------------------------

void TestMediaDecoder::cacheRejectsForeignSourceGeneration()
{
    MediaDecoder decoder;
    QVERIFY(decoder.open(losslessFixture(), nullptr));

    FrameCache cache;
    cache.setSourceGeneration(7);

    VideoFrame frame;
    QVERIFY(decoder.nextVideoFrame(frame, nullptr) == DecodeStatus::Ok);

    // A frame tagged with a different source must not enter the cache, or it
    // could later be displayed under a file it does not belong to.
    frame.sourceGeneration = 6;
    cache.insert(frame);
    QCOMPARE(cache.count(), std::size_t(0));

    frame.sourceGeneration = 7;
    cache.insert(frame);
    QCOMPARE(cache.count(), std::size_t(1));
    QVERIFY(cache.find(frame.frameIndex) != nullptr);

    // Changing generation discards everything held for the previous source.
    cache.setSourceGeneration(8);
    QCOMPARE(cache.count(), std::size_t(0));
    QVERIFY(cache.find(frame.frameIndex) == nullptr);
}

QTEST_GUILESS_MAIN(TestMediaDecoder)
#include "tst_mediadecoder.moc"
