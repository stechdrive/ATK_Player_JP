#include "export/ExportJob.h"
#include "export/ExportBurnInRenderer.h"
#include "export/ExportRenderer.h"
#include "export/FFmpegExporter.h"
#include "media/MediaDecoder.h"
#include "playback/ComparisonCompositor.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "ui/MainWindow.h"
#include "ui/TimelineWidget.h"
#include "timeline/TimelineModel.h"
#include <QToolButton>
#include "api/ApiServer.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <vector>
extern "C" {
#include <libavformat/avformat.h>
}
using namespace atk;

namespace {
QString mediaFile(const char* name) { return QDir(QStringLiteral(ATK_TEST_MEDIA_DIR)).filePath(QString::fromLatin1(name)); }
QString fixture() { return mediaFile("atk_fixture_48f.mkv"); }
QString exportFixture() { return mediaFile("atk_export_120f.mkv"); }
QString fractionalFixture() { return mediaFile("atk_export_23976_120f.mkv"); }
QString longFixture() { return mediaFile("atk_sync_10s.mkv"); }
QString stillFixture() { return mediaFile("atk_still_320x180.png"); }

/// An export source for a still, opened with the hold the spec will carry.
exporter::ExportSource stillSource(const media::ImageSourceOptions& hold, qint64 first, qint64 last)
{
    media::MediaDecoder decoder; QString error;
    if (!decoder.open(stillFixture(), &error, hold)) return {};
    exporter::ExportSource source;
    source.path = stillFixture(); source.metadata = decoder.metadata(); source.still = hold;
    source.rangeStartFrame = first; source.rangeEndFrame = last;
    return source;
}

exporter::ExportSpec specFor(const QString& source, const QString& output, qint64 first, qint64 last)
{
    media::MediaDecoder decoder; QString error;
    if (!decoder.open(source, &error)) return {};
    exporter::ExportSpec spec;
    spec.sourceA.path = source; spec.sourceA.metadata = decoder.metadata();
    spec.sourceA.rangeStartFrame = first; spec.sourceA.rangeEndFrame = last;
    spec.outputPath = output; spec.videoEncoder = exporter::FFmpegExporter::availableH264Encoder();
    return spec;
}

bool runExport(const exporter::ExportSpec& spec, QString* failure = nullptr)
{
    exporter::ExportJob job(spec); QSignalSpy completed(&job, &exporter::ExportJob::completed);
    QSignalSpy failed(&job, &exporter::ExportJob::failed); job.start();
    QElapsedTimer timer; timer.start();
    while (completed.isEmpty() && failed.isEmpty() && timer.elapsed() < 60000) completed.wait(100);
    if (completed.isEmpty() && failed.isEmpty()) { if (failure) *failure = QStringLiteral("Export timed out"); return false; }
    if (!failed.isEmpty()) { if (failure) *failure = failed.first().first().toString(); return false; }
    return !completed.isEmpty();
}

struct OutputStats {
    AVRational timeBase{}, rFrameRate{}, avgFrameRate{};
    qint64 duration = 0, metadataFrames = 0, packets = 0, decodedFrames = 0;
    AVRational audioTimeBase{};
    qint64 audioDuration = -1;
    std::vector<qint64> pts;
    media::VideoColor videoColor;
    QImage firstImage, lastImage;
};

OutputStats inspectOutput(const QString& path, QString* error)
{
    OutputStats out; AVFormatContext* format = nullptr;
    const QByteArray encoded = QFile::encodeName(path);
    if (avformat_open_input(&format, encoded.constData(), nullptr, nullptr) < 0
        || avformat_find_stream_info(format, nullptr) < 0) {
        if (error) *error = QStringLiteral("Unable to inspect exported MP4");
        if (format) avformat_close_input(&format); return out;
    }
    const int streamIndex = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (streamIndex >= 0) {
        const AVStream* stream = format->streams[streamIndex];
        out.timeBase = stream->time_base; out.rFrameRate = stream->r_frame_rate;
        out.avgFrameRate = stream->avg_frame_rate; out.duration = stream->duration;
        out.metadataFrames = stream->nb_frames;
        AVPacket* packet = av_packet_alloc();
        while (av_read_frame(format, packet) >= 0) {
            if (packet->stream_index == streamIndex) ++out.packets;
            av_packet_unref(packet);
        }
        av_packet_free(&packet);
    }
    for (unsigned i = 0; i < format->nb_streams; ++i) {
        const AVStream* stream = format->streams[i];
        if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            out.audioTimeBase = stream->time_base; out.audioDuration = stream->duration; break;
        }
    }
    avformat_close_input(&format);
    media::MediaDecoder decoder;
    if (!decoder.open(path, error)) return {};
    media::VideoFrame frame;
    while (decoder.nextVideoFrame(frame, error) == media::DecodeStatus::Ok) {
        if (out.decodedFrames == 0) {
            out.firstImage = frame.image;
            out.videoColor = frame.videoColor;
        }
        out.lastImage = frame.image; out.pts.push_back(frame.ptsTicks); ++out.decodedFrames;
    }
    return out;
}

void verifyTiming(const OutputStats& stats, qint64 count, int rateNum, int rateDen)
{
    QCOMPARE(stats.metadataFrames, count); QCOMPARE(stats.packets, count); QCOMPARE(stats.decodedFrames, count);
    QCOMPARE(stats.rFrameRate.num, rateNum); QCOMPARE(stats.rFrameRate.den, rateDen);
    QCOMPARE(stats.avgFrameRate.num, rateNum); QCOMPARE(stats.avgFrameRate.den, rateDen);
    QCOMPARE(stats.pts.size(), static_cast<size_t>(count));
    for (qint64 i = 1; i < count; ++i)
        QCOMPARE((stats.pts[i] - stats.pts[i - 1]) * stats.timeBase.num * rateNum,
                 static_cast<qint64>(stats.timeBase.den) * rateDen);
    QCOMPARE(stats.duration * stats.timeBase.num * rateNum,
             count * static_cast<qint64>(stats.timeBase.den) * rateDen);
    if (stats.audioDuration >= 0)
        QCOMPARE(stats.audioDuration * stats.audioTimeBase.num * rateNum,
                 count * static_cast<qint64>(stats.audioTimeBase.den) * rateDen);
}

double imageError(const QImage& one, const QImage& two)
{
    const QImage a = one.scaled(32, 18).convertToFormat(QImage::Format_RGB32);
    const QImage b = two.scaled(32, 18).convertToFormat(QImage::Format_RGB32);
    qint64 difference = 0;
    for (int y = 0; y < a.height(); ++y) for (int x = 0; x < a.width(); ++x) {
        const QColor ac = a.pixelColor(x, y), bc = b.pixelColor(x, y);
        difference += qAbs(ac.red() - bc.red()) + qAbs(ac.green() - bc.green()) + qAbs(ac.blue() - bc.blue());
    }
    return difference / static_cast<double>(a.width() * a.height() * 3);
}
}

class TestExport : public QObject {
    Q_OBJECT
private slots:
    void compositorModesAreDeterministic();
    void rendererUsesInclusiveRangeAndRelativePts();
    void exportRejectsReplacedSource();
    void exactCfrRanges_data(); void exactCfrRanges();
    void humanRangePreservesFirstAndLastImages();
    void fullLegacyClipHas48Frames();
    void reviewVideoPreservesRgbColours();
    void fractionalRatePreservesExactCadence();
    void comparisonModesKeepSourceAFrameCount_data(); void comparisonModesKeepSourceAFrameCount();
    void offsetsDoNotChangeSourceAFrameCount();
    void cancellationLeavesNoOutput();
    void failurePreservesExistingDestination();
    void singleFramePngUsesExactFrameAndContentDimensions();
    void annotatedFrameSupportsAdjustableJpeg();
    void jpegExportProtectsSourcesAndExistingFiles();
    void comparisonStillUsesExistingCompositorMapping();
    void imageSequenceUsesInclusiveVisibleFrameNames();
    void imageExportBoundariesCollisionFailureAndCancellation();
    void zoomPreservesSavedMarksAndExportBounds();
    void apiImageExportsValidateAndShareStatus();
    void burnInStringsActivationAndSnapshotAreDeterministic();
    void burnInRasterIsBoundedAndCleanPathIsIdentical();
    void stillAndComparisonBurnInsUseSourceAFrame();
    void manualPrivateMediaAcceptance();
    void stillSourceExportsHeldFramesWithoutAudio();
    void stillSourceImageSequenceIsLossless();
    void stillSourceBComposesOffline();
};

void TestExport::burnInStringsActivationAndSnapshotAreDeterministic()
{
    QCOMPARE(exporter::ExportBurnInRenderer::frameNumberText(0), QStringLiteral("FRAME 1"));
    QCOMPARE(exporter::ExportBurnInRenderer::frameNumberText(50), QStringLiteral("FRAME 51"));
    QCOMPARE(exporter::ExportBurnInRenderer::frameNumberText(74), QStringLiteral("FRAME 75"));
    exporter::ExportBookmark point{2, false, 50, 50, QStringLiteral("Pose Fix"), QStringLiteral("Note"), 0};
    exporter::ExportBookmark range{1, true, 44, 74, {}, {}, -1};
    QCOMPARE(exporter::ExportBurnInRenderer::bookmarkTitle(point), QStringLiteral("Pose Fix"));
    QCOMPARE(exporter::ExportBurnInRenderer::bookmarkFrameText(point), QStringLiteral("Frame 51"));
    QCOMPARE(exporter::ExportBurnInRenderer::bookmarkTitle(range), QStringLiteral("Bookmark"));
    QCOMPARE(exporter::ExportBurnInRenderer::bookmarkFrameText(range), QStringLiteral("Frames 45–75"));
    exporter::ExportSpec spec; spec.bookmarks = {point, range};
    QCOMPARE(exporter::ExportBurnInRenderer::activeBookmarks(spec, 43).size(), 0);
    QCOMPARE(exporter::ExportBurnInRenderer::activeBookmarks(spec, 44).size(), 1);
    QCOMPARE(exporter::ExportBurnInRenderer::activeBookmarks(spec, 50).size(), 2);
    QCOMPARE(exporter::ExportBurnInRenderer::activeBookmarks(spec, 74).size(), 1);
    QCOMPARE(exporter::ExportBurnInRenderer::activeBookmarks(spec, 75).size(), 0);
    auto snapshot = spec; spec.bookmarks[0].name = QStringLiteral("Changed"); spec.bookmarks.clear();
    QCOMPARE(snapshot.bookmarks.size(), 2); QCOMPARE(snapshot.bookmarks[0].name, QStringLiteral("Pose Fix"));
}

void TestExport::burnInRasterIsBoundedAndCleanPathIsIdentical()
{
    QImage original(640, 360, QImage::Format_ARGB32); original.fill(QColor(40, 80, 120));
    QImage clean = original; exporter::ExportSpec spec;
    exporter::ExportBurnInRenderer::apply(clean, spec, 50); QCOMPARE(clean, original);
    spec.burnIns.frameNumber = true;
    QImage painted = original; exporter::ExportBurnInRenderer::apply(painted, spec, 50);
    QCOMPARE(painted.size(), original.size()); QVERIFY(painted != original);
    const QRect expected = exporter::ExportBurnInRenderer::frameNumberBounds(original.size());
    for (int y = 0; y < painted.height(); ++y) for (int x = 0; x < painted.width(); ++x)
        if (painted.pixel(x, y) != original.pixel(x, y)) QVERIFY(expected.contains(x, y));
    spec.burnIns = {false, false, true};
    spec.bookmarks = {{1, true, 44, 74, {}, QStringLiteral("Line one\nA very long note that must wrap safely inside the bounded card area."), 999}};
    painted = original; exporter::ExportBurnInRenderer::apply(painted, spec, 50);
    const QRect area = exporter::ExportBurnInRenderer::bookmarkBounds(original.size());
    for (int y = 0; y < painted.height(); ++y) for (int x = 0; x < painted.width(); ++x)
        if (painted.pixel(x, y) != original.pixel(x, y)) QVERIFY(area.contains(x, y));
}

void TestExport::stillAndComparisonBurnInsUseSourceAFrame()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    auto cleanSpec = specFor(exportFixture(), QDir(directory.path()).filePath(QStringLiteral("clean.png")), 0, 119);
    cleanSpec.kind = exporter::ExportKind::CurrentFrame; cleanSpec.firstFrame = cleanSpec.lastFrame = 50;
    QVERIFY2(runExport(cleanSpec, &error), qPrintable(error)); QImage clean(cleanSpec.outputPath);
    auto burned = cleanSpec; burned.outputPath = QDir(directory.path()).filePath(QStringLiteral("burned.png"));
    burned.burnIns.frameNumber = true; QVERIFY2(runExport(burned, &error), qPrintable(error));
    QImage overlay(burned.outputPath); QCOMPARE(overlay.size(), clean.size()); QVERIFY(overlay != clean);
    const QRect badge = exporter::ExportBurnInRenderer::frameNumberBounds(clean.size());
    QCOMPARE(overlay.copy(QRect(0, badge.bottom() + 1, overlay.width(), overlay.height() - badge.bottom() - 1)),
             clean.copy(QRect(0, badge.bottom() + 1, clean.width(), clean.height() - badge.bottom() - 1)));
    burned.outputPath = QDir(directory.path()).filePath(QStringLiteral("difference.png"));
    burned.comparison = true; burned.sourceB = burned.sourceA; burned.layout = playback::CompareLayout::Difference;
    QVERIFY2(runExport(burned, &error), qPrintable(error)); QImage difference(burned.outputPath);
    QCOMPARE(difference.size(), burned.contentSize()); QVERIFY(difference != clean);
    QCOMPARE(difference.pixelColor(difference.width() / 2, difference.height() / 2), QColor(Qt::black));
}

void TestExport::compositorModesAreDeterministic()
{
    QImage red(3, 3, QImage::Format_RGBA8888); red.fill(Qt::red);
    QImage blue(3, 3, QImage::Format_RGBA8888); blue.fill(Qt::blue);
    const QImage side = playback::ComparisonCompositor::compose(red, blue, playback::CompareLayout::SideBySide, 50);
    QCOMPARE(side.size(), QSize(6, 3)); QCOMPARE(side.pixelColor(1, 1), QColor(Qt::red));
    QCOMPARE(side.pixelColor(4, 1), QColor(Qt::blue));
    const QImage difference = playback::ComparisonCompositor::compose(red, red, playback::CompareLayout::Difference, 50);
    QCOMPARE(difference.pixelColor(1, 1), QColor(Qt::black));
}

void TestExport::rendererUsesInclusiveRangeAndRelativePts()
{
    exporter::ExportSpec spec = specFor(fixture(), QStringLiteral("unused.mp4"), 10, 12);
    QCOMPARE(spec.frameCount(), qint64(3));
    exporter::ExportRenderer renderer; QString error; QVERIFY2(renderer.open(spec, &error), qPrintable(error));
    exporter::RenderedExportFrame first, last;
    QVERIFY2(renderer.render(10, first, &error), qPrintable(error));
    QVERIFY2(renderer.render(12, last, &error), qPrintable(error));
    QCOMPARE(first.outputPtsTicks, qint64(0)); QVERIFY(last.outputPtsTicks > first.outputPtsTicks);
}

void TestExport::exportRejectsReplacedSource()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto spec = specFor(fixture(), directory.filePath(QStringLiteral("review.mp4")), 10, 10);
    QVERIFY(spec.sourceA.metadata.isValid());
    const auto original = spec.sourceA;
    // Also exercise platforms where the reopened decoder cannot supply an ID.
    spec.sourceA.metadata.fileIdentity.append('x');
    exporter::ExportRenderer renderer;
    QString error;
    QVERIFY(!renderer.open(spec, &error));
    QVERIFY2(error.contains(QFileInfo(fixture()).fileName()), qPrintable(error));

    spec.sourceB = spec.sourceA;
    spec.sourceA = original;
    spec.comparison = true;
    spec.kind = exporter::ExportKind::CurrentFrame;
    spec.outputPath = directory.filePath(QStringLiteral("comparison.png"));
    QVERIFY2(spec.validate().isEmpty(), qPrintable(spec.validate()));
    error.clear();
    QVERIFY(!runExport(spec, &error));
    QVERIFY2(error.contains(QFileInfo(fixture()).fileName()), qPrintable(error));
    QVERIFY(!QFileInfo::exists(spec.outputPath));
}

void TestExport::exactCfrRanges_data()
{
    QTest::addColumn<qint64>("first"); QTest::addColumn<qint64>("last"); QTest::addColumn<qint64>("count");
    QTest::newRow("one-frame") << qint64(10) << qint64(10) << qint64(1);
    QTest::newRow("two-frames") << qint64(10) << qint64(11) << qint64(2);
    QTest::newRow("three-frames") << qint64(10) << qint64(12) << qint64(3);
    QTest::newRow("human-30") << qint64(45) << qint64(74) << qint64(30);
    QTest::newRow("human-31") << qint64(45) << qint64(75) << qint64(31);
    QTest::newRow("full-clip") << qint64(0) << qint64(119) << qint64(120);
}

void TestExport::exactCfrRanges()
{
    if (!exporter::FFmpegExporter::isSupported()) QSKIP("No permitted H.264 encoder available");
    QFETCH(qint64, first); QFETCH(qint64, last); QFETCH(qint64, count);
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const QString output = QDir(directory.path()).filePath(QStringLiteral("review.mp4"));
    const auto spec = specFor(exportFixture(), output, first, last);
    QCOMPARE(spec.frameCount(), count); QString error; QVERIFY2(runExport(spec, &error), qPrintable(error));
    const OutputStats stats = inspectOutput(output, &error); QVERIFY2(error.isEmpty(), qPrintable(error));
    verifyTiming(stats, count, 24, 1);
}

void TestExport::humanRangePreservesFirstAndLastImages()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    const QString output = QDir(directory.path()).filePath(QStringLiteral("human.mp4"));
    const auto spec = specFor(exportFixture(), output, 45, 75); QVERIFY2(runExport(spec, &error), qPrintable(error));
    const OutputStats stats = inspectOutput(output, &error); QVERIFY2(error.isEmpty(), qPrintable(error));
    media::MediaDecoder source; QVERIFY2(source.open(exportFixture(), &error), qPrintable(error));
    media::VideoFrame first, last; QVERIFY(source.frameAtIndex(45, first, &error)); QVERIFY(source.frameAtIndex(75, last, &error));
    QVERIFY(imageError(stats.firstImage, first.image) < 12.0); QVERIFY(imageError(stats.lastImage, last.image) < 12.0);
}

void TestExport::fullLegacyClipHas48Frames()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    const QString output = QDir(directory.path()).filePath(QStringLiteral("full48.mp4"));
    const auto spec = specFor(fixture(), output, 0, 47); QCOMPARE(spec.frameCount(), qint64(48));
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    const OutputStats stats = inspectOutput(output, &error); QVERIFY2(error.isEmpty(), qPrintable(error));
    verifyTiming(stats, 48, 24, 1);
    QCOMPARE(stats.videoColor.matrix, media::VideoMatrix::Bt709);
    QVERIFY(!stats.videoColor.inferred && !stats.videoColor.fullRange);
}

void TestExport::reviewVideoPreservesRgbColours()
{
    if (!exporter::FFmpegExporter::isSupported()) QSKIP("No permitted H.264 encoder available");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString input = directory.filePath(QStringLiteral("patches.png"));
    QImage patches(960, 540, QImage::Format_RGB32);
    const QColor green(38, 202, 91), blue(61, 113, 222);
    patches.fill(green);
    for (int y = 270; y < patches.height(); ++y)
        std::fill_n(reinterpret_cast<QRgb*>(patches.scanLine(y)), patches.width(), blue.rgb());
    QVERIFY(patches.save(input));
    auto spec = specFor(input, directory.filePath(QStringLiteral("review.mp4")), 0, 0);
    QString error;
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    const OutputStats stats = inspectOutput(spec.outputPath, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(stats.firstImage.size(), patches.size());
    QCOMPARE(stats.videoColor.matrix, media::VideoMatrix::Bt709);
    QVERIFY(!stats.videoColor.inferred && !stats.videoColor.fullRange);
    for (int y : {120, 420}) {
        const auto actual = stats.firstImage.pixelColor(480, y);
        const auto expected = patches.pixelColor(480, y);
        QVERIFY2(qAbs(actual.red() - expected.red()) <= 5 && qAbs(actual.green() - expected.green()) <= 5
                 && qAbs(actual.blue() - expected.blue()) <= 5, qPrintable(actual.name()));
    }
}

void TestExport::fractionalRatePreservesExactCadence()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    const QString output = QDir(directory.path()).filePath(QStringLiteral("fractional.mp4"));
    const auto spec = specFor(fractionalFixture(), output, 45, 75); QCOMPARE(spec.frameCount(), qint64(31));
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    const OutputStats stats = inspectOutput(output, &error); QVERIFY2(error.isEmpty(), qPrintable(error));
    verifyTiming(stats, 31, 24000, 1001);
}

void TestExport::comparisonModesKeepSourceAFrameCount_data()
{
    QTest::addColumn<int>("layout");
    for (int value = 0; value <= 4; ++value) QTest::newRow(qPrintable(QString::number(value))) << value;
}

void TestExport::comparisonModesKeepSourceAFrameCount()
{
    QFETCH(int, layout); QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    auto spec = specFor(exportFixture(), QDir(directory.path()).filePath(QStringLiteral("compare.mp4")), 45, 47);
    spec.comparison = true; spec.layout = static_cast<playback::CompareLayout>(layout);
    spec.sourceB = spec.sourceA; spec.sourceB.rangeStartFrame = 45; spec.sourceB.rangeEndFrame = 119;
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    const OutputStats stats = inspectOutput(spec.outputPath, &error); verifyTiming(stats, 3, 24, 1);
    if (spec.layout == playback::CompareLayout::Difference)
        QVERIFY(stats.firstImage.pixelColor(stats.firstImage.width() / 2, stats.firstImage.height() / 2).value() < 8);
}

void TestExport::offsetsDoNotChangeSourceAFrameCount()
{
    auto spec = specFor(exportFixture(), QStringLiteral("unused.mp4"), 45, 75);
    spec.comparison = true; spec.sourceB = spec.sourceA; spec.sourceB.rangeEndFrame = 119;
    for (qint64 offset : {-41'667LL, 0LL, 41'667LL}) { spec.sourceBOffsetUs = offset; QCOMPARE(spec.frameCount(), qint64(31)); }
    spec.audioMode = playback::CompareAudioMode::External; spec.externalAudioOffsetUs = 2'000'000;
    QCOMPARE(spec.frameCount(), qint64(31));
}

void TestExport::cancellationLeavesNoOutput()
{
    if (!exporter::FFmpegExporter::isSupported()) QSKIP("No permitted H.264 encoder available");
    QTemporaryDir directory; QVERIFY(directory.isValid());
    auto spec = specFor(longFixture(), QDir(directory.path()).filePath(QStringLiteral("cancelled.mp4")), 0, 239);
    exporter::ExportJob job(spec); QSignalSpy cancelled(&job, &exporter::ExportJob::cancelled);
    connect(&job, &exporter::ExportJob::progress, &job, [&job](int, qint64 frame, qint64) { if (frame >= 2) job.cancel(); });
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(!cancelled.isEmpty(), 30000);
    QVERIFY(!QFileInfo::exists(spec.outputPath));
    QCOMPARE(QDir(directory.path()).entryList({QStringLiteral("*.atkpart.*")}, QDir::Files).size(), 0);
}

void TestExport::failurePreservesExistingDestination()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const QString output = QDir(directory.path()).filePath(QStringLiteral("existing.mp4"));
    QFile original(output); QVERIFY(original.open(QIODevice::WriteOnly)); QCOMPARE(original.write("original"), qint64(8)); original.close();
    auto spec = specFor(fixture(), output, 10, 30); spec.videoEncoder = QStringLiteral("not_an_encoder");
    exporter::ExportJob job(spec); QSignalSpy failed(&job, &exporter::ExportJob::failed);
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(), 30000);
    QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(), QByteArray("original"));
}

void TestExport::singleFramePngUsesExactFrameAndContentDimensions()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const QString output = QDir(directory.path()).filePath(QStringLiteral("frame_0051.png"));
    auto spec = specFor(exportFixture(), output, 0, 119);
    spec.kind = exporter::ExportKind::CurrentFrame;
    spec.firstFrame = spec.lastFrame = 50;
    QString error; QVERIFY2(runExport(spec, &error), qPrintable(error));
    QImage png(output); QVERIFY(!png.isNull());
    QCOMPARE(png.size(), spec.contentSize());
    media::MediaDecoder decoder; QVERIFY(decoder.open(exportFixture(), &error));
    media::VideoFrame expected; QVERIFY(decoder.frameAtIndex(50, expected, &error));
    QCOMPARE(png, expected.image);

    spec.sourceA.videoColorMode = media::VideoColorMode::Bt601;
    spec.outputPath = directory.filePath(QStringLiteral("alternate.png"));
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    decoder.setVideoColorMode(spec.sourceA.videoColorMode);
    QVERIFY(decoder.frameAtIndex(50, expected, &error));
    QVERIFY(png != expected.image);
    QCOMPARE(QImage(spec.outputPath), expected.image);
}

void TestExport::annotatedFrameSupportsAdjustableJpeg()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // A gradient with light grain makes the effect of the quality control
    // observable even when the usual flat-colour fixture compresses well as PNG.
    QImage plate(1280, 720, QImage::Format_RGB32);
    QRandomGenerator noise(42);
    for (int y = 0; y < plate.height(); ++y) {
        auto* pixels = reinterpret_cast<QRgb*>(plate.scanLine(y));
        for (int x = 0; x < plate.width(); ++x) {
            const int grain = noise.bounded(13) - 6;
            pixels[x] = qRgb(35 + x / 8 + grain, 75 + y / 5 + grain, 220 - x / 10 + grain);
        }
    }
    const QString compact = dir.filePath(QStringLiteral("メモ_70.jpg"));
    const QString lossless = dir.filePath(QStringLiteral("素材.png"));
    QVERIFY(plate.save(lossless));
    auto spec = specFor(lossless, dir.filePath(QStringLiteral("メモ.png")), 0, 0);
    spec.kind = exporter::ExportKind::CurrentFrame;
    annotation::FrameAnnotation mark;
    mark.frame = 0;
    mark.notes = {{1, QStringLiteral("口パクを1コマ早く"), QStringLiteral("チェック"), 0, false}};
    spec.annotations.setFrame(mark);
    spec.burnIns.annotationNotes = true;
    QCOMPARE(spec.imageFormat, exporter::ImageFormat::Png);
    QCOMPARE(spec.jpegQuality, 90);
    QString error;
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    const QImage png(spec.outputPath);
    QCOMPARE(png.size(), plate.size());
    const auto pngSize = QFileInfo(spec.outputPath).size();
    QVERIFY(pngSize < plate.width() * plate.height() * 3); // actually compress this plate

    spec.imageFormat = exporter::ImageFormat::Jpeg;
    QVERIFY(!spec.validate().isEmpty()); // reject a mismatched .png, never mislabel the file
    spec.outputPath = dir.filePath(QStringLiteral("メモ.JPEG"));
    for (int quality : {0, 101, 1, 100}) {
        spec.jpegQuality = quality;
        QCOMPARE(spec.validate().isEmpty(), quality == 1 || quality == 100);
    }
    spec.jpegQuality = 90;
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    QCOMPARE(QImageReader::imageFormat(spec.outputPath), QByteArray("jpeg"));
    const QImage jpg(spec.outputPath);
    QCOMPARE(jpg.size(), plate.size());
    QVERIFY(imageError(jpg, png) < 6);
    const auto card = exporter::ExportBurnInRenderer::noteBounds(jpg.size());
    QVERIFY(imageError(jpg.copy(card), png.copy(card)) < 8);
    QVERIFY(imageError(jpg.copy(card), plate.copy(card)) > 15);
    const auto jpgSize = QFileInfo(spec.outputPath).size();

    spec.outputPath = compact;
    spec.jpegQuality = 70;
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    const auto compactSize = QFileInfo(spec.outputPath).size();
    QVERIFY(compactSize > 0 && compactSize < jpgSize);
    qInfo() << "1280x720 annotated gradient (bytes), PNG / JPG 90 / JPG 70:"
            << pngSize << jpgSize << compactSize;
    QVERIFY(QDir(dir.path()).entryList({QStringLiteral("*.atkpart.*")}).isEmpty());
}

void TestExport::jpegExportProtectsSourcesAndExistingFiles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString first = dir.filePath(QStringLiteral("cut_1001.jpg"));
    const QString last = dir.filePath(QStringLiteral("cut_1003.jpg"));
    QVERIFY(QFile::copy(mediaFile("atk_still_320x180.jpg"), first));
    QVERIFY(QFile::copy(first, last));
    auto spec = specFor(first, first, 0, 0);
    spec.kind = exporter::ExportKind::CurrentFrame;
    spec.imageFormat = exporter::ImageFormat::Jpeg;
    QVERIFY(!spec.validate().isEmpty());

    spec.sourceA.path = dir.filePath(QStringLiteral("cut_%04d.jpg"));
    spec.sourceA.still.sequenceFirst = 1001;
    spec.sourceA.still.sequenceLast = 1003;
    for (int frame : {1001, 1002, 1003}) {
        spec.outputPath = dir.filePath(QStringLiteral("cut_%1.jpg").arg(frame));
        QVERIFY(!spec.validate().isEmpty()); // including the gap between source images
    }
    spec.outputPath = dir.filePath(QStringLiteral("cut_1004.jpg"));
    QVERIFY2(spec.validate().isEmpty(), qPrintable(spec.validate()));
    QVERIFY(QDir().mkdir(spec.outputPath));
    QVERIFY(!spec.validate().isEmpty());

    // Replacing a regular JPG must leave any previous recovery file alone.
    spec = specFor(exportFixture(), dir.filePath(QStringLiteral("check.jpg")), 0, 0);
    spec.kind = exporter::ExportKind::CurrentFrame;
    spec.imageFormat = exporter::ImageFormat::Jpeg;
    QVERIFY(QFile::copy(first, spec.outputPath));
    QFile backup(spec.outputPath + QStringLiteral(".atkbackup"));
    QVERIFY(backup.open(QIODevice::WriteOnly));
    backup.write("keep");
    backup.close();
    QString error;
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    QCOMPARE(QImage(spec.outputPath).size(), spec.contentSize());
    QVERIFY(backup.open(QIODevice::ReadOnly));
    QCOMPARE(backup.readAll(), QByteArray("keep"));
    QVERIFY(QDir(dir.path()).entryList({QStringLiteral("*.atkpart.*")}).isEmpty());
}

void TestExport::comparisonStillUsesExistingCompositorMapping()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    auto spec = specFor(exportFixture(), QDir(directory.path()).filePath(QStringLiteral("difference.png")), 0, 119);
    spec.kind = exporter::ExportKind::CurrentFrame;
    spec.firstFrame = spec.lastFrame = 50;
    spec.comparison = true; spec.sourceB = spec.sourceA;
    spec.layout = playback::CompareLayout::Difference;
    QString error; QVERIFY2(runExport(spec, &error), qPrintable(error));
    QImage png(spec.outputPath); QVERIFY(!png.isNull());
    QCOMPARE(png.size(), spec.contentSize());
    QCOMPARE(png.pixelColor(png.width() / 2, png.height() / 2), QColor(Qt::black));
}

void TestExport::imageSequenceUsesInclusiveVisibleFrameNames()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const QString output = QDir(directory.path()).filePath(QStringLiteral("sequence"));
    auto spec = specFor(exportFixture(), output, 20, 40);
    spec.kind = exporter::ExportKind::ImageSequence;
    spec.imagePrefix = QStringLiteral("shot");
    QString error; QVERIFY2(runExport(spec, &error), qPrintable(error));
    const QStringList files = QDir(output).entryList({QStringLiteral("*.png")}, QDir::Files, QDir::Name);
    QCOMPARE(files.size(), 21);
    QCOMPARE(files.first(), QStringLiteral("shot_0021.png"));
    QCOMPARE(files.last(), QStringLiteral("shot_0041.png"));
    for (int visible = 21; visible <= 41; ++visible)
        QVERIFY(QFileInfo::exists(QDir(output).filePath(
            QStringLiteral("shot_%1.png").arg(visible, 4, 10, QLatin1Char('0')))));
    QImage first(QDir(output).filePath(files.first()));
    QImage last(QDir(output).filePath(files.last()));
    QVERIFY(!first.isNull() && !last.isNull());
    QCOMPARE(first.size(), spec.contentSize()); QCOMPARE(last.size(), spec.contentSize());
}

void TestExport::imageExportBoundariesCollisionFailureAndCancellation()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    for (qint64 frame : {qint64(0), qint64(119)}) {
        auto spec = specFor(exportFixture(), QDir(directory.path()).filePath(
            QStringLiteral("boundary_%1.png").arg(frame)), 0, 119);
        spec.kind = exporter::ExportKind::CurrentFrame;
        spec.firstFrame = spec.lastFrame = frame;
        QVERIFY2(runExport(spec, &error), qPrintable(error));
        QVERIFY(!QImage(spec.outputPath).isNull());
    }

    const QString collision = QDir(directory.path()).filePath(QStringLiteral("existing_sequence"));
    QVERIFY(QDir().mkpath(collision));
    QFile marker(QDir(collision).filePath(QStringLiteral("keep.txt")));
    QVERIFY(marker.open(QIODevice::WriteOnly)); marker.write("keep"); marker.close();
    auto collisionSpec = specFor(exportFixture(), collision, 0, 2);
    collisionSpec.kind = exporter::ExportKind::ImageSequence;
    collisionSpec.imagePrefix = QStringLiteral("shot");
    QVERIFY(!runExport(collisionSpec, &error));
    collisionSpec.imageFormat = exporter::ImageFormat::Jpeg;
    QVERIFY(!runExport(collisionSpec, &error));
    QVERIFY(QFileInfo::exists(marker.fileName()));
    QCOMPARE(QDir(collision).entryList(QDir::Files).size(), 1);

    const QString preserved = QDir(directory.path()).filePath(QStringLiteral("preserved.png"));
    QFile original(preserved); QVERIFY(original.open(QIODevice::WriteOnly));
    original.write("original"); original.close();
    auto failed = specFor(exportFixture(), preserved, 0, 119);
    failed.kind = exporter::ExportKind::CurrentFrame;
    failed.firstFrame = failed.lastFrame = 9999;
    QVERIFY(!runExport(failed, &error));
    QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(), QByteArray("original"));

    const QString cancelledPath = QDir(directory.path()).filePath(QStringLiteral("cancelled_sequence"));
    auto cancelledSpec = specFor(longFixture(), cancelledPath, 0, 239);
    cancelledSpec.kind = exporter::ExportKind::ImageSequence;
    cancelledSpec.imagePrefix = QStringLiteral("cancel");
    exporter::ExportJob job(cancelledSpec);
    QSignalSpy cancelled(&job, &exporter::ExportJob::cancelled);
    connect(&job, &exporter::ExportJob::progress, &job,
            [&job](int, qint64 frame, qint64) { if (frame >= 2) job.cancel(); });
    job.start(); QTRY_VERIFY_WITH_TIMEOUT(!cancelled.isEmpty(), 20000); job.wait();
    QVERIFY(!QFileInfo::exists(cancelledPath));
    QVERIFY(QDir(directory.path()).entryList({QStringLiteral("cancelled_sequence.atkpart.*")},
                                             QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
}

void TestExport::zoomPreservesSavedMarksAndExportBounds()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(exportFixture()));
    project.setActiveIndex(0);
    project.mutableEntries()[0].playbackRange = {24, 26, true};
    const auto file = directory.filePath(QStringLiteral("marks.atkproj"));
    QVERIFY(project::ProjectSerializer::save(project, file).ok);
    ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(file));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentVideoFrame().frameIndex, 24, 10000);
    auto* ruler = window.findChild<ui::TimelineWidget*>();
    QVERIFY(ruler && ruler->model());
    auto* model = ruler->model();
    QCOMPARE(model->viewport().visibleFrameCount(), model->frameCount());
    const bool modified = window.project()->isModified();
    model->setViewportRange(45, 54);
    model->panViewport(15);
    QCOMPARE(window.project()->isModified(), modified);
    QCOMPARE(model->currentFrame(), 24);
    QVERIFY(!model->viewport().contains(24));
    const auto marked = window.exportSnapshot();
    QCOMPARE(marked.sourceA.rangeStartFrame, 24);
    QCOMPARE(marked.sourceA.rangeEndFrame, 26);

    const auto request = [&](const QString& command, const QJsonObject& params = {}) {
        return window.apiServer()->handleRequest(QJsonObject{
            {QStringLiteral("command"), command}, {QStringLiteral("params"), params}});
    };
    const auto range = request(QStringLiteral("get_status")).result.value(QStringLiteral("reviewRange")).toObject();
    QCOMPARE(range.value(QStringLiteral("start")).toInt(-1), 24);
    QCOMPARE(range.value(QStringLiteral("end")).toInt(-1), 26);
    const auto output = directory.filePath(QStringLiteral("selection"));
    QVERIFY(request(QStringLiteral("export_image_sequence"), {
        {QStringLiteral("directory"), output}, {QStringLiteral("prefix"), QStringLiteral("cut")}}).ok);
    QTRY_COMPARE_WITH_TIMEOUT(request(QStringLiteral("get_export_status")).result.value(QStringLiteral("state")).toString(),
                              QStringLiteral("completed"), 20000);
    QCOMPARE(QDir(output).entryList(QDir::Files, QDir::Name),
             QStringList({QStringLiteral("cut_0025.png"), QStringLiteral("cut_0026.png"), QStringLiteral("cut_0027.png")}));

    window.inOutToggle()->click();
    const auto full = window.exportSnapshot();
    QCOMPARE(full.sourceA.rangeStartFrame, 0);
    QCOMPARE(full.sourceA.rangeEndFrame, model->lastFrame());
    QCOMPARE(model->viewport().startFrame(), 60);
    window.inOutToggle()->click();
    QCOMPARE(window.exportSnapshot().sourceA.rangeStartFrame, 24);
    QCOMPARE(window.exportSnapshot().sourceA.rangeEndFrame, 26);
}

void TestExport::apiImageExportsValidateAndShareStatus()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(exportFixture()));
    project.setActiveIndex(0);
    const QString projectPath = QDir(directory.path()).filePath(QStringLiteral("api.atkproj"));
    QVERIFY(project::ProjectSerializer::save(project, projectPath).ok);
    ui::MainWindow window(QDir(directory.path()).filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(projectPath));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), playback::PlayerState::Ready, 10000);
    auto request = [&](const QString& command, const QJsonObject& params = {}) {
        return window.apiServer()->handleRequest(QJsonObject{
            {QStringLiteral("command"), command}, {QStringLiteral("params"), params}});
    };
    QVERIFY(!request(QStringLiteral("export_frame"),
                     {{QStringLiteral("path"), QStringLiteral("relative.png")}}).ok);
    QVERIFY(!request(QStringLiteral("export_image_sequence"),
                     {{QStringLiteral("directory"), QStringLiteral("relative")}}).ok);
    QVERIFY(!request(QStringLiteral("export_frame"), {{QStringLiteral("path"),
        QDir(directory.path()).filePath(QStringLiteral("invalid.png"))},
        {QStringLiteral("burnIns"), true}}).ok);
    QVERIFY(!request(QStringLiteral("export_frame"), {{QStringLiteral("path"),
        QDir(directory.path()).filePath(QStringLiteral("invalid2.png"))},
        {QStringLiteral("burnIns"), QJsonObject{{QStringLiteral("frameNumber"), 1}}}}).ok);

    const QString framePath = QDir(directory.path()).filePath(QStringLiteral("api_0051.png"));
    const auto frame = request(QStringLiteral("export_frame"), {
        {QStringLiteral("path"), framePath}, {QStringLiteral("frame"), 50},
        {QStringLiteral("burnIns"), QJsonObject{{QStringLiteral("frameNumber"), true}}}});
    QVERIFY(frame.ok); QVERIFY(!frame.result.value(QStringLiteral("jobId")).toString().isEmpty());
    QJsonObject status;
    QTRY_VERIFY_WITH_TIMEOUT((status = request(QStringLiteral("get_export_status")).result)
                                 .value(QStringLiteral("state")).toString() == QStringLiteral("completed"), 20000);
    QCOMPARE(status.value(QStringLiteral("totalFrames")).toInt(), 1);
    QVERIFY(!QImage(framePath).isNull());

    const QString sequencePath = QDir(directory.path()).filePath(QStringLiteral("api_sequence"));
    const auto sequence = request(QStringLiteral("export_image_sequence"), {
        {QStringLiteral("directory"), sequencePath}, {QStringLiteral("prefix"), QStringLiteral("api")},
        {QStringLiteral("startFrame"), 20}, {QStringLiteral("endFrame"), 40}});
    QVERIFY(sequence.ok);
    QTRY_VERIFY_WITH_TIMEOUT(request(QStringLiteral("get_export_status")).result
                                 .value(QStringLiteral("state")).toString() == QStringLiteral("completed"), 20000);
    QCOMPARE(QDir(sequencePath).entryList({QStringLiteral("*.png")}, QDir::Files).size(), 21);
    QVERIFY(QFileInfo::exists(QDir(sequencePath).filePath(QStringLiteral("api_0021.png"))));
    QVERIFY(QFileInfo::exists(QDir(sequencePath).filePath(QStringLiteral("api_0041.png"))));
    QVERIFY(!request(QStringLiteral("export_image_sequence"),
                     {{QStringLiteral("directory"), sequencePath}}).ok);

    const QString jpgPath = directory.filePath(QStringLiteral("api.jpeg"));
    const QString jpgDir = directory.filePath(QStringLiteral("api_jpg"));
    for (const auto& value : QJsonArray{0, 101, 42.5, QStringLiteral("90"), true}) {
        QVERIFY(!request(QStringLiteral("export_frame"), {{QStringLiteral("path"), jpgPath},
            {QStringLiteral("jpegQuality"), value}}).ok);
    }
    QVERIFY(!request(QStringLiteral("export_frame"), {
        {QStringLiteral("path"), directory.filePath(QStringLiteral("bad.png"))},
        {QStringLiteral("jpegQuality"), 90}}).ok);
    QVERIFY(!request(QStringLiteral("export_frame"), {
        {QStringLiteral("path"), directory.filePath(QStringLiteral("bad.gif"))}}).ok);
    QVERIFY(!request(QStringLiteral("export_image_sequence"), {
        {QStringLiteral("directory"), jpgDir}, {QStringLiteral("format"), QStringLiteral("webp")}}).ok);
    QVERIFY(!QFileInfo::exists(jpgPath) && !QFileInfo::exists(jpgDir));
    QVERIFY(request(QStringLiteral("export_frame"), {{QStringLiteral("path"), jpgPath},
        {QStringLiteral("frame"), 20}, {QStringLiteral("jpegQuality"), 82}}).ok);
    QTRY_VERIFY_WITH_TIMEOUT(request(QStringLiteral("get_export_status")).result
                                 .value(QStringLiteral("state")).toString() == QStringLiteral("completed"), 20000);
    QCOMPARE(QImageReader::imageFormat(jpgPath), QByteArray("jpeg"));
    QVERIFY(!request(QStringLiteral("export_frame"), {{QStringLiteral("path"), jpgPath}}).ok);
    QVERIFY(request(QStringLiteral("export_image_sequence"), {
        {QStringLiteral("directory"), jpgDir}, {QStringLiteral("prefix"), QStringLiteral("cut")},
        {QStringLiteral("format"), QStringLiteral("JPG")}, {QStringLiteral("jpegQuality"), 82},
        {QStringLiteral("startFrame"), 20}, {QStringLiteral("endFrame"), 21}}).ok);
    QTRY_VERIFY_WITH_TIMEOUT(request(QStringLiteral("get_export_status")).result
                                 .value(QStringLiteral("state")).toString() == QStringLiteral("completed"), 20000);
    QCOMPARE(QDir(jpgDir).entryList(QDir::Files, QDir::Name),
             QStringList({QStringLiteral("cut_0021.jpg"), QStringLiteral("cut_0022.jpg")}));
    QCOMPARE(QImage(QDir(jpgDir).filePath(QStringLiteral("cut_0021.jpg"))), QImage(jpgPath));
}

void TestExport::manualPrivateMediaAcceptance()
{
    const QString source = qEnvironmentVariable("ATK_PRIVATE_EXPORT_MEDIA");
    if (source.isEmpty()) QSKIP("Set ATK_PRIVATE_EXPORT_MEDIA for local acceptance media");
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    const QList<QPair<qint64, qint64>> ranges{{45, 75}, {45, 74}, {10, 10}};
    for (const auto& range : ranges) {
        const QString output = QDir(directory.path()).filePath(
            QStringLiteral("private_%1_%2.mp4").arg(range.first).arg(range.second));
        const auto spec = specFor(source, output, range.first, range.second);
        QCOMPARE(spec.sourceA.metadata.frameRate, (media::FrameRate{24, 1}));
        QVERIFY2(runExport(spec, &error), qPrintable(error));
        verifyTiming(inspectOutput(output, &error), spec.frameCount(), 24, 1);
    }
    for (const auto layout : {playback::CompareLayout::SideBySide, playback::CompareLayout::Difference}) {
        auto spec = specFor(source, QDir(directory.path()).filePath(
            QStringLiteral("private_compare_%1.mp4").arg(static_cast<int>(layout))), 45, 75);
        spec.comparison = true; spec.layout = layout; spec.sourceB = spec.sourceA;
        spec.sourceB.rangeStartFrame = 45; spec.sourceB.rangeEndFrame = spec.sourceA.metadata.effectiveFrameCount() - 1;
        QVERIFY2(runExport(spec, &error), qPrintable(error));
        const OutputStats stats = inspectOutput(spec.outputPath, &error); verifyTiming(stats, 31, 24, 1);
        if (layout == playback::CompareLayout::Difference)
            QVERIFY(stats.firstImage.pixelColor(stats.firstImage.width() / 2, stats.firstImage.height() / 2).value() < 8);
    }
}

void TestExport::stillSourceExportsHeldFramesWithoutAudio()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    exporter::ExportSpec spec;
    spec.sourceA = stillSource({30, {24, 1}}, 0, 29);
    QVERIFY(spec.sourceA.metadata.isStillImage);
    spec.outputPath = QDir(directory.path()).filePath(QStringLiteral("still.mp4"));
    spec.videoEncoder = exporter::FFmpegExporter::availableH264Encoder();
    QCOMPARE(spec.frameCount(), qint64(30));
    QCOMPARE(spec.audioSummary(), QStringLiteral("None"));
    QVERIFY2(runExport(spec, &error), qPrintable(error));

    const OutputStats stats = inspectOutput(spec.outputPath, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    verifyTiming(stats, 30, 24, 1);
    QCOMPARE(stats.audioDuration, qint64(-1)); // no audio stream at all
    const QImage reference(stillFixture());
    QVERIFY(imageError(stats.firstImage, reference) < 12.0);
    QVERIFY(imageError(stats.lastImage, reference) < 12.0);
}

void TestExport::stillSourceImageSequenceIsLossless()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    exporter::ExportSpec spec;
    spec.kind = exporter::ExportKind::ImageSequence;
    spec.sourceA = stillSource({48, {24000, 1001}}, 5, 9);
    spec.outputPath = QDir(directory.path()).filePath(QStringLiteral("held"));
    spec.imagePrefix = QStringLiteral("board");
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    const QStringList files = QDir(spec.outputPath).entryList({QStringLiteral("*.png")}, QDir::Files, QDir::Name);
    QCOMPARE(files.size(), 5);
    QCOMPARE(files.first(), QStringLiteral("board_0006.png"));
    QCOMPARE(files.last(), QStringLiteral("board_0010.png"));
    const QImage reference = QImage(stillFixture()).convertToFormat(QImage::Format_RGB32);
    for (const QString& file : files)
        QCOMPARE(QImage(QDir(spec.outputPath).filePath(file)).convertToFormat(QImage::Format_RGB32), reference);
}

void TestExport::stillSourceBComposesOffline()
{
    QTemporaryDir directory; QVERIFY(directory.isValid()); QString error;
    auto spec = specFor(exportFixture(), QDir(directory.path()).filePath(QStringLiteral("wipe.png")), 0, 119);
    spec.kind = exporter::ExportKind::CurrentFrame;
    spec.firstFrame = spec.lastFrame = 50;
    spec.comparison = true;
    spec.sourceB = stillSource({120, {24, 1}}, 0, 119);
    spec.layout = playback::CompareLayout::Wipe;
    spec.wipePosition = 0; // all Source B
    spec.audioMode = playback::CompareAudioMode::SourceB;
    QCOMPARE(spec.audioSummary(), QStringLiteral("None"));
    QVERIFY2(runExport(spec, &error), qPrintable(error));
    const QImage png(spec.outputPath); QVERIFY(!png.isNull());
    QCOMPARE(png.size(), spec.contentSize());
    QVERIFY(imageError(png, QImage(stillFixture())) < 4.0);
}

QTEST_MAIN(TestExport)
#include "tst_export.moc"
