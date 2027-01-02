#include "core/commands/CommandDefinitions.h"
#include "media/VideoFrame.h"
#include "timeline/TimelineModel.h"
#include "ui/ComparisonCompositeWidget.h"
#include "ui/DisplayTransform.h"
#include "ui/ViewerImagePainter.h"
#include "ui/ViewerTransform.h"
#include "ui/ViewerWidget.h"

#include <QApplication>
#include <QList>
#include <QPainter>
#include <QSignalSpy>
#include <QTest>
#include <QWheelEvent>

#include <cmath>

using atk::commands::CommandId;
using atk::media::VideoFrame;
using atk::timeline::TimelineModel;
using atk::ui::ViewerTransform;
using atk::ui::ViewerWidget;

namespace {

VideoFrame frame(int width, int height, int64_t index = 0)
{
    VideoFrame result;
    result.frameIndex = index;
    result.width = width;
    result.height = height;
    result.image = QImage(width, height, QImage::Format_RGB32);
    result.image.fill(Qt::black);
    return result;
}

/// Left half red, right half blue, so a mirror is unambiguous.
VideoFrame halves(int width, int height, QColor left = Qt::red, QColor right = Qt::blue)
{
    VideoFrame result = frame(width, height);
    result.image.fill(right);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width / 2; ++x) result.image.setPixelColor(x, y, left);
    return result;
}

/// Colour of the widget's rendered output at logical point (x, y).
QColor renderedAt(QWidget& widget, int x, int y)
{
    const QImage image = widget.grab().toImage();
    const qreal ratio = image.devicePixelRatio();
    return image.pixelColor(qRound(x * ratio), qRound(y * ratio));
}

void closeTo(qreal actual, qreal expected, qreal tolerance = 0.001)
{
    QVERIFY2(std::abs(actual - expected) <= tolerance,
             qPrintable(QStringLiteral("%1 is not within %2 of %3")
                            .arg(actual).arg(tolerance).arg(expected)));
}

} // namespace

class TestViewerTransform : public QObject {
    Q_OBJECT
private slots:
    void fitScaleAndCentre();
    void actualSizeHonoursDevicePixels();
    void zoomToARatio();
    void cursorAnchoredZoom();
    void panAndClamp();
    void smallImageAxesStayCentred();
    void fitReset();
    void viewerDoubleClickRequestsFullScreen();
    void middleClickAndPanAreExclusive();
    void fractionalVolumeWheelDoesNotZoomOrPlay();
    void sourceReplacementResetsToFit();
    void resizeRules();
    void reductionKeepsOnePixelLines();
    void reductionWeightsColourByArea();
    void manualZoomUsesDevicePixels();
    void enlargementOnlyBlendsAcrossPixelBoundaries();
    void precisionDithersAtOutputSize();
    void precisionTogglePreservesOriginal();
    void transformPersistsThroughFrameChange();
    void viewerNavigationDoesNotTouchTimeline();
    void timelineFRemainsIndependent();
    void flipMirrorsPictureWithoutTouchingNavigation();
    void flipMirrorsCompositeAndWipeDrag();
    void flipCommandIsCheckableWithHShortcut();
};

void TestViewerTransform::fitScaleAndCentre()
{
    ViewerTransform transform;
    transform.setViewportSize({1280, 720});
    transform.setSourceSize({1920, 1080}, true);
    closeTo(transform.scale(), 2.0 / 3.0);
    QCOMPARE(transform.imageRect(), QRectF(0, 0, 1280, 720));

    transform.setViewportSize({1000, 1000});
    closeTo(transform.scale(), 1000.0 / 1920.0);
    closeTo(transform.imageRect().top(), 218.75);
    closeTo(transform.imageRect().center().x(), 500.0);
    closeTo(transform.imageRect().center().y(), 500.0);
}

void TestViewerTransform::zoomToARatio()
{
    ViewerTransform transform;
    transform.setDevicePixelRatio(2.0);
    transform.setViewportSize({1000, 700});
    transform.setSourceSize({1920, 1080}, true);
    // 200% means two device pixels per picture pixel, whatever the DPR.
    transform.setZoomRatioAt(2.0, {500, 350});
    QVERIFY(!transform.isFit());
    closeTo(transform.zoomRatio(), 2.0);
    closeTo(transform.scale(), 1.0);
    // Clamped to the zoom limits; nonsense is ignored.
    transform.setZoomRatioAt(1000.0, {500, 350});
    closeTo(transform.zoomRatio(), ViewerTransform::kMaximumZoom);
    transform.setZoomRatioAt(-1.0, {500, 350});
    closeTo(transform.zoomRatio(), ViewerTransform::kMaximumZoom);
}

void TestViewerTransform::actualSizeHonoursDevicePixels()
{
    ViewerTransform transform;
    transform.setDevicePixelRatio(2.0);
    transform.setViewportSize({1000, 700});
    transform.setSourceSize({1920, 1080}, true);
    transform.setActualSize();
    closeTo(transform.scale(), 0.5);
    closeTo(transform.zoomRatio(), 1.0);
    closeTo(transform.imageRect().width(), 960.0);
}

void TestViewerTransform::cursorAnchoredZoom()
{
    ViewerTransform transform;
    transform.setViewportSize({800, 600});
    transform.setSourceSize({800, 600}, true);
    const QPointF cursor(250, 180);
    const QPointF before = transform.viewerToImage(cursor);
    transform.zoomAt(2.0, cursor);
    const QPointF after = transform.viewerToImage(cursor);
    closeTo(after.x(), before.x());
    closeTo(after.y(), before.y());
}

void TestViewerTransform::panAndClamp()
{
    ViewerTransform transform;
    transform.setViewportSize({800, 600});
    transform.setSourceSize({800, 600}, true);
    transform.zoomAt(2.0, {400, 300});
    transform.panBy({100, -80});
    QCOMPARE(transform.pan(), QPointF(100, -80));
    transform.panBy({10000, -10000});
    QCOMPARE(transform.imageRect().left(), 0.0);
    QCOMPARE(transform.imageRect().bottom(), 600.0);
}

void TestViewerTransform::smallImageAxesStayCentred()
{
    ViewerTransform transform;
    transform.setViewportSize({1000, 600});
    transform.setSourceSize({400, 800}, true);
    transform.setActualSize();
    transform.panBy({200, 200});
    QCOMPARE(transform.imageRect().center().x(), 500.0);
    QVERIFY(transform.imageRect().center().y() > 300.0);
}

void TestViewerTransform::fitReset()
{
    ViewerTransform transform;
    transform.setViewportSize({1000, 600});
    transform.setSourceSize({1920, 1080}, true);
    transform.zoomAt(3.0, {300, 200});
    transform.panBy({50, 20});
    transform.fit();
    QVERIFY(transform.isFit());
    QCOMPARE(transform.pan(), QPointF());
    closeTo(transform.imageRect().center().x(), 500.0);
    closeTo(transform.imageRect().center().y(), 300.0);
}

void TestViewerTransform::viewerDoubleClickRequestsFullScreen()
{
    ViewerWidget viewer;
    QSignalSpy fullScreen(&viewer, &ViewerWidget::videoFullScreenRequested);
    QSignalSpy play(&viewer, &ViewerWidget::playPauseRequested);
    viewer.resize(800, 600);
    QTest::mouseClick(&viewer, Qt::MiddleButton);
    QTest::mouseDClick(&viewer, Qt::LeftButton);
    QTest::mouseRelease(&viewer, Qt::LeftButton);
    QCOMPARE(fullScreen.size(), 0);
    QCOMPARE(play.size(), 0);
    viewer.setFrame(frame(800, 600));
    viewer.showActualSize();
    viewer.zoomIn();
    QVERIFY(!viewer.transform().isFit());
    QTest::mouseClick(&viewer, Qt::LeftButton);
    QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::ControlModifier);
    QTest::mouseRelease(&viewer, Qt::LeftButton, Qt::ControlModifier);
    QCOMPARE(fullScreen.size(), 0);
    QTest::mouseDClick(&viewer, Qt::LeftButton, {}, viewer.rect().center());
    QTest::mouseRelease(&viewer, Qt::LeftButton);
    QCOMPARE(fullScreen.size(), 1);
    QCOMPARE(fullScreen.first().first().toPoint(), viewer.mapToGlobal(viewer.rect().center()));
    QCOMPARE(play.size(), 0);
    QVERIFY(!viewer.transform().isFit());
    viewer.fitImage();
    QVERIFY(viewer.transform().isFit());
}

void TestViewerTransform::middleClickAndPanAreExclusive()
{
    ViewerWidget viewer;
    viewer.resize(600, 400);
    viewer.setFrame(frame(600, 400));
    atk::ui::ComparisonCompositeWidget composite;
    composite.resize(600, 400);
    composite.setFrameA(frame(600, 400));
    composite.setFrameB(frame(600, 400));
    auto check = []<typename Surface>(Surface* surface) {
        QSignalSpy play(surface, &Surface::playPauseRequested);
        QSignalSpy fullScreen(surface, &Surface::videoFullScreenRequested);
        const QPoint start(300, 200);
        const QPoint near = start + QPoint(QApplication::startDragDistance() / 2, 0);
        const QPoint far = start + QPoint(QApplication::startDragDistance() + 20, 0);
        QTest::mousePress(surface, Qt::MiddleButton, {}, start);
        QTest::mouseMove(surface, near);
        QCOMPARE(play.size(), 0);
        QVERIFY(surface->transform().isFit());
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, near);
        QCOMPARE(play.size(), 1);
        QVERIFY(surface->transform().isFit());

        // A clamped pan, returning to the origin or a coalesced move must
        // never be interpreted as a click.
        QTest::mousePress(surface, Qt::MiddleButton, {}, start);
        QTest::mouseMove(surface, far);
        QTest::mouseMove(surface, start);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, start);
        QTest::mousePress(surface, Qt::MiddleButton, {}, start);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, far);
        QCOMPARE(play.size(), 1);

        surface->zoomToPercent(200 * surface->devicePixelRatioF());
        const QPointF before = surface->transform().pan();
        QTest::mousePress(surface, Qt::MiddleButton, {}, start);
        QTest::mouseMove(surface, near);
        QCOMPARE(surface->transform().pan(), before);
        QTest::mouseMove(surface, far);
        QCOMPARE(surface->transform().pan(), before + (far - start));
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, far);
        QTest::mousePress(surface, Qt::MiddleButton, {}, far);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, start);
        QCOMPARE(surface->transform().pan(), before);
        QCOMPARE(play.size(), 1);

        // Holding the button while preparing a pan or turning the wheel is
        // not a transport command, even without any pointer movement.
        QTest::mousePress(surface, Qt::MiddleButton, {}, start);
        QTest::qWait(QApplication::startDragTime() + 10);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, start);
        QTest::mousePress(surface, Qt::MiddleButton, {}, start);
        QWheelEvent wheel(start, surface->mapToGlobal(start), {}, {0, 120},
                          Qt::MiddleButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(surface, &wheel);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, start);
        QCOMPARE(play.size(), 1);
        QTest::mouseClick(surface, Qt::MiddleButton, Qt::ControlModifier, start);
        QTest::mousePress(surface, Qt::MiddleButton, {}, start);
        QTest::mouseClick(surface, Qt::LeftButton, {}, start);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, start);
        QTest::mousePress(surface, Qt::MiddleButton, {}, start);
        QEvent deactivate(QEvent::WindowDeactivate);
        QApplication::sendEvent(surface, &deactivate);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, start);
        QCOMPARE(play.size(), 1);
        QCOMPARE(fullScreen.size(), 0);
        QTest::mouseClick(surface, Qt::MiddleButton, {}, start);
        QCOMPARE(play.size(), 2);
        QTest::mouseDClick(surface, Qt::MiddleButton, {}, start);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, start);
        QCOMPARE(play.size(), 3);
        QCOMPARE(fullScreen.size(), 0);
    };
    check(&viewer);
    check(&composite);
}

void TestViewerTransform::precisionDithersAtOutputSize()
{
    // The same 16-bit plateau must have sub-code detail on screen, regardless
    // of viewport, fit, split position or fractional desktop scaling.
    atk::ui::ViewerImagePainter painter;
    for (const int w : {40, 72, 80, 96, 160}) {
        QImage src(w, w, QImage::Format_RGBX64);
        const auto grey = quint16(19 * 257 + 128);
        src.fill(QColor::fromRgba64(grey, grey, grey));
        QImage dst(120, 100, QImage::Format_RGB32);
        dst.setDevicePixelRatio(1.25);
        dst.fill(Qt::magenta);
        atk::ui::DisplayMapping mapping;
        mapping.regions.append({QRect(0, 0, 120, 53), {}});
        QPainter p(&dst);
        painter.drawForDisplay(p, QRectF(16, 8, 64, 64), src, 80.0 / w, false, QSize(96, 80), mapping);
        p.end();
        QImage full(80, 80, QImage::Format_RGBX64);
        full.fill(QColor::fromRgba64(grey, grey, grey));
        QImage expected(80, 80, QImage::Format_RGB32);
        QVERIFY(atk::ui::DisplayTransform::convertPrecise(full, expected, expected.rect(), false,
                                                          nullptr, QPoint(20, 10)));
        int high = 0;
        for (int y = 0; y < 100; ++y) {
            for (int x = 0; x < 120; ++x) {
                if (QRect(20, 10, 80, 80).contains(x, y)) {
                    QCOMPARE(dst.pixel(x, y), expected.pixel(x - 20, y - 10));
                    high += qRed(dst.pixel(x, y)) == 20;
                } else {
                    QCOMPARE(dst.pixel(x, y), qRgb(255, 0, 255));
                }
            }
        }
        QVERIFY(high > 2900 && high < 3500);
    }
}

void TestViewerTransform::precisionTogglePreservesOriginal()
{
    ViewerWidget viewer;
    viewer.resize(640, 360);
    auto video = frame(320, 180, 11);
    video.preciseImage = QImage(video.image.size(), QImage::Format_RGBX64);
    video.preciseImage.fill(Qt::white);
    viewer.setFrame(video);
    QVERIFY(viewer.precisionDither());
    QCOMPARE(renderedAt(viewer, 320, 180), QColor(Qt::white));
    QCOMPARE(viewer.displayedFrameIndex(), 11);
    viewer.setPrecisionDither(false);
    QCOMPARE(renderedAt(viewer, 320, 180), QColor(Qt::black));
    viewer.setPrecisionDither(true);
    QCOMPARE(renderedAt(viewer, 320, 180), QColor(Qt::white));
    video.reviewSignal = atk::media::ReviewSignal::Unsupported;
    viewer.setFrame(video);
    QCOMPARE(renderedAt(viewer, 320, 180), QColor(Qt::black));
    video.reviewSignal = atk::media::ReviewSignal::Video;
    video.preciseImage = {};
    viewer.setFrame(video);
    QCOMPARE(renderedAt(viewer, 320, 180), QColor(Qt::black));
}

void TestViewerTransform::fractionalVolumeWheelDoesNotZoomOrPlay()
{
    ViewerWidget viewer;
    viewer.setFrame(frame(600, 400));
    atk::ui::ComparisonCompositeWidget composite;
    composite.setFrameA(frame(600, 400));
    composite.setFrameB(frame(600, 400));
    const auto check = []<typename Surface>(Surface* surface) {
        QSignalSpy play(surface, &Surface::playPauseRequested);
        QSignalSpy steps(surface->volumeControl(), &atk::ui::ViewerVolume::stepsRequested);
        const auto zoom = surface->transform().zoomRatio();
        const auto pos = surface->rect().center();
        const auto send = [&](int angle, int pixels = 0, Qt::ScrollPhase phase = Qt::NoScrollPhase) {
            QWheelEvent wheel(pos, surface->mapToGlobal(pos), {0, pixels}, {0, angle},
                              Qt::MiddleButton, Qt::ShiftModifier, phase, false);
            QApplication::sendEvent(surface, &wheel);
            QVERIFY(wheel.isAccepted());
        };
        QTest::mousePress(surface, Qt::MiddleButton, {}, pos);
        send(60);
        QCOMPARE(steps.size(), 0);
        send(60);
        QCOMPARE(steps.size(), 1);
        QCOMPARE(steps.takeFirst().first().toInt(), 1);
        send(-60);
        send(0, -50, Qt::ScrollBegin);
        QCOMPARE(steps.size(), 0);
        send(0, -50, Qt::ScrollUpdate);
        QCOMPARE(steps.size(), 1);
        QCOMPARE(steps.takeFirst().first().toInt(), -1);
        send(0, 80, Qt::ScrollEnd);
        send(0, 40, Qt::ScrollBegin);
        QCOMPARE(steps.size(), 0);
        QTest::mouseRelease(surface, Qt::MiddleButton, {}, pos);
        QCOMPARE(play.size(), 0);
        QCOMPARE(surface->transform().zoomRatio(), zoom);
    };
    check(&viewer);
    check(&composite);
}

void TestViewerTransform::sourceReplacementResetsToFit()
{
    ViewerWidget viewer;
    viewer.resize(800, 600);
    viewer.setFrame(frame(800, 600));
    viewer.showActualSize();
    viewer.zoomIn();
    viewer.resetNavigationToFit();
    viewer.setFrame(frame(1920, 1080));
    QVERIFY(viewer.transform().isFit());
    closeTo(viewer.transform().imageRect().center().x(), 400.0);
    closeTo(viewer.transform().imageRect().center().y(), 300.0);
}

void TestViewerTransform::resizeRules()
{
    ViewerTransform transform;
    transform.setViewportSize({800, 600});
    transform.setSourceSize({1920, 1080}, true);
    const qreal fitBefore = transform.scale();
    transform.setViewportSize({1000, 700});
    QVERIFY(transform.scale() != fitBefore);

    transform.setActualSize();
    transform.zoomAt(2.0, {500, 350});
    const qreal customBefore = transform.scale();
    const QPointF focusBefore = transform.viewerToImage({500, 350});
    transform.setViewportSize({1200, 800});
    QCOMPARE(transform.scale(), customBefore);
    const QPointF focusAfter = transform.viewerToImage({600, 400});
    closeTo(focusAfter.x(), focusBefore.x());
    closeTo(focusAfter.y(), focusBefore.y());
}

void TestViewerTransform::reductionKeepsOnePixelLines()
{
    ViewerWidget viewer;
    atk::ui::ComparisonCompositeWidget comparison;
    viewer.resize(384, 216);
    comparison.resize(viewer.size());
    const QSize pixels = viewer.size() * viewer.devicePixelRatioF();
    const QPoint sample(pixels.width() / 4, pixels.height() / 2);
    const QPoint mirrored(pixels.width() - 1 - sample.x(), sample.y());
    VideoFrame f = frame(pixels.width() * 3, pixels.height() * 3);
    // One black column in a group of three must give the same grey for
    // every phase, even when the picture is replaced at the same frame index.
    for (int phase = 0; phase < 3; ++phase) {
        f.image.fill(Qt::white);
        for (int y = 0; y < f.height; ++y)
            f.image.setPixel(3 * sample.x() + phase, y, qRgb(0, 0, 0));
        viewer.setFrame(f);
        const auto plain = viewer.grab().toImage();
        QCOMPARE(plain.size(), pixels);
        closeTo(plain.pixelColor(sample).red(), 170, 2);
        QCOMPARE(plain.pixelColor(mirrored), QColor(Qt::white));
        viewer.setAnnotateMode(true);
        QCOMPARE(viewer.grab().toImage().pixelColor(sample), plain.pixelColor(sample));
        viewer.setFlipHorizontal(true);
        QCOMPARE(viewer.grab().toImage().pixelColor(mirrored), plain.pixelColor(sample));
        viewer.setFlipHorizontal(false);
        viewer.setAnnotateMode(false);

        comparison.setFrameA(f);
        comparison.setFrameB(f);
        closeTo(comparison.grab().toImage().pixelColor(sample).red(), 170, 2);
    }

    // Resizing and replacing the underlying image must both invalidate the
    // reduction. The same frame now occupies a different number of pixels.
    viewer.resize(viewer.size() * 2);
    closeTo(viewer.grab().toImage().pixelColor(sample * 2 + QPoint(1, 0)).red(), 85, 3);
    f.image.fill(Qt::red);
    viewer.setFrame(f);
    QCOMPARE(viewer.grab().toImage().pixelColor(sample * 2), QColor(Qt::red));
}

void TestViewerTransform::reductionWeightsColourByArea()
{
    atk::ui::ViewerImagePainter picture;
    auto shrink = [&](const QImage& input, int side) {
        QImage output(side, side, QImage::Format_RGB32);
        output.fill(Qt::yellow);
        QPainter painter(&output);
        picture.drawForDisplay(painter, output.rect(), input, qreal(side) / input.width(),
                               false, output.size(), {});
        painter.end();
        return output;
    };
    QImage input(5, 5, QImage::Format_RGB32);
    input.fill(Qt::black);
    input.setPixelColor(2, 2, Qt::red);
    input.setPixelColor(1, 2, Qt::green);
    input.setPixelColor(3, 3, Qt::blue);
    input.setPixelColor(4, 4, Qt::white);
    const QImage reduced = shrink(input, 3);
    // The middle output pixel covers 1/5, 3/5, 1/5 along each axis.
    const QColor middle = reduced.pixelColor(1, 1);
    closeTo(middle.red(), 255 * 9.0 / 25, 1);
    closeTo(middle.green(), 255 * 3.0 / 25, 1);
    closeTo(middle.blue(), 255 * 1.0 / 25, 1);
    const QColor corner = reduced.pixelColor(2, 2);
    closeTo(corner.red(), 255 * 9.0 / 25, 1);
    closeTo(corner.green(), 255 * 9.0 / 25, 1);
    closeTo(corner.blue(), 255 * 13.0 / 25, 1);

    // At exactly half size every 2x2 block contributes equally.
    input.fill(Qt::black);
    input.setPixelColor(0, 0, Qt::red);
    input.setPixelColor(1, 0, Qt::green);
    input.setPixelColor(0, 1, Qt::blue);
    input.setPixelColor(1, 1, Qt::white);
    const QImage half = shrink(input.copy(0, 0, 4, 4), 2);
    QCOMPARE(half.pixelColor(0, 0), QColor(128, 128, 128));
    QCOMPARE(half.pixelColor(1, 1), QColor(Qt::black));
}

void TestViewerTransform::manualZoomUsesDevicePixels()
{
    ViewerWidget viewer;
    viewer.resize(384, 216);
    const QSize pixels = viewer.size() * viewer.devicePixelRatioF();
    VideoFrame f = frame(pixels.width(), pixels.height());
    for (int y = 0; y < f.height; ++y)
        for (int x = 0; x < f.width; x += 2)
            f.image.setPixel(x, y, qRgb(255, 255, 255));
    viewer.setFrame(f);
    viewer.zoomToPercent(50);
    closeTo(viewer.grab().toImage().pixelColor(pixels.width() / 2, pixels.height() / 2).red(), 128, 2);
    viewer.showActualSize();
    const QImage actual = viewer.grab().toImage();
    for (int x = 0; x < pixels.width(); ++x)
        QCOMPARE(actual.pixelColor(x, pixels.height() / 2), f.image.pixelColor(x, f.height / 2));

    // At 110% the boundary between the two halves bisects the middle
    // device pixel. At 200% all twenty columns must be solid.
    const auto split = halves(10, 10);
    viewer.setFrame(split);
    viewer.zoomToPercent(110);
    const QImage zoomed = viewer.grab().toImage();
    const auto origin = [&viewer] {
        return (viewer.transform().imageRect().topLeft() * viewer.devicePixelRatioF()).toPoint();
    };
    const QPoint centre = origin() + QPoint(5, 5);
    const auto boundary = zoomed.pixelColor(centre);
    closeTo(boundary.red(), 127.5, 0.5);
    closeTo(boundary.blue(), 127.5, 0.5);
    QCOMPARE(zoomed.pixelColor(centre - QPoint(1, 0)), QColor(Qt::red));
    QCOMPARE(zoomed.pixelColor(centre + QPoint(1, 0)), QColor(Qt::blue));

    viewer.zoomToPercent(200);
    const QImage twice = viewer.grab().toImage();
    const QPoint row = origin() + QPoint(0, 10);
    for (int x = 0; x < 20; ++x)
        QCOMPARE(twice.pixelColor(row + QPoint(x, 0)), split.image.pixelColor(x / 2, 5));
}

void TestViewerTransform::enlargementOnlyBlendsAcrossPixelBoundaries()
{
    // Alternate columns in red, rows in green, and their intersections
    // in blue. 192 is divisible by 8*8 so all expected codes are exact.
    QImage pattern(8, 8, QImage::Format_RGB32);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const int red = x % 2 ? 0 : 192;
            const int green = y % 2 ? 0 : 192;
            pattern.setPixel(x, y, qRgb(red, green, red && green ? 192 : 0));
        }
    }

    atk::ui::ViewerImagePainter picture;
    constexpr qreal dpr = 1.5;
    const QSize viewport(8, 6);
    for (auto format : {QImage::Format_RGB32, QImage::Format_ARGB32, QImage::Format_RGBX64}) {
        const QImage source = pattern.convertToFormat(format);
        const auto check = [&](qreal zoom, QPointF origin, const QList<int>& eighths) {
            const int side = qRound(source.width() * zoom);
            const QRectF target(origin / dpr, QSizeF(side / dpr, side / dpr));
            const QRect bounds(origin.toPoint(), QSize(side, side));
            for (bool flipped : {false, true}) {
                QImage output(viewport * dpr, QImage::Format_RGB32);
                output.setDevicePixelRatio(dpr);
                output.fill(Qt::magenta);
                QPainter p(&output);
                picture.drawForDisplay(p, target, source, zoom, flipped, viewport, {});
                p.end();
                for (int y = 0; y < output.height(); ++y) {
                    for (int x = 0; x < output.width(); ++x) {
                        if (!bounds.contains(x, y)) {
                            QCOMPARE(output.pixel(x, y), qRgb(255, 0, 255));
                            continue;
                        }
                        const int column = flipped ? bounds.right() - x : x - bounds.left();
                        const int u = eighths[column % eighths.size()];
                        const int v = eighths[(y - bounds.top()) % eighths.size()];
                        QCOMPARE(output.pixel(x, y), qRgb(24 * u, 24 * v, 3 * u * v));
                    }
                }
            }
        };
        // Fit 8x8 into 12x9 physical pixels. Each successive boundary
        // advances another eighth of a device pixel across the nine cells.
        check(1.125, {1.5, 0}, {8, 1, 6, 3, 4, 5, 2, 7, 0});
        // A panned crop must keep the phase of the full enlarged picture.
        check(2.5, {-3, -6}, {8, 8, 4, 0, 0});
        check(3.0, {-3, -6}, {8, 8, 8, 0, 0, 0});
    }

    // The centre covers four pixels equally. Rounding each scanline
    // separately would push the red channel from 0.25 up to 1.
    QImage corner(2, 2, QImage::Format_RGB32);
    corner.fill(Qt::black);
    corner.setPixel(0, 0, qRgb(1, 2, 255));
    QImage output(3, 3, QImage::Format_RGB32);
    QPainter p(&output);
    picture.drawForDisplay(p, output.rect(), corner, 1.5, false, output.size(), {});
    p.end();
    QCOMPARE(output.pixel(1, 1), qRgb(0, 1, 64));
}

void TestViewerTransform::transformPersistsThroughFrameChange()
{
    ViewerWidget viewer;
    viewer.resize(800, 600);
    viewer.setFrame(frame(800, 600, 0));
    viewer.showActualSize();
    viewer.zoomIn();
    const qreal scale = viewer.transform().scale();
    const QPointF pan = viewer.transform().pan();
    viewer.setFrame(frame(800, 600, 1));
    QCOMPARE(viewer.transform().scale(), scale);
    QCOMPARE(viewer.transform().pan(), pan);
}

void TestViewerTransform::viewerNavigationDoesNotTouchTimeline()
{
    TimelineModel timeline;
    timeline.setFrameCount(500);
    timeline.setViewportRange(100, 199);
    QSignalSpy viewportChanged(&timeline, &TimelineModel::viewportChanged);
    QSignalSpy frameChanged(&timeline, &TimelineModel::currentFrameChanged);
    ViewerWidget viewer;
    viewer.resize(800, 600);
    viewer.setFrame(frame(1920, 1080));
    viewer.zoomIn();
    viewer.transform();
    viewer.fitImage();
    QCOMPARE(timeline.viewport().startFrame(), qint64(100));
    QCOMPARE(timeline.viewport().endFrame(), qint64(199));
    QCOMPARE(viewportChanged.count(), 0);
    QCOMPARE(frameChanged.count(), 0);
}

void TestViewerTransform::timelineFRemainsIndependent()
{
    const auto* timelineFit = atk::commands::find(CommandId::TimelineZoomFit);
    const auto* viewerFit = atk::commands::find(CommandId::ZoomFit);
    QVERIFY(timelineFit && viewerFit);
    QVERIFY(!timelineFit->defaultShortcut);
    QCOMPARE(QString::fromLatin1(viewerFit->defaultShortcut), QStringLiteral("Ctrl+0"));
}

void TestViewerTransform::flipMirrorsPictureWithoutTouchingNavigation()
{
    ViewerWidget viewer;
    viewer.resize(400, 200);
    viewer.setFrame(halves(400, 200));
    const QRectF before = viewer.transform().imageRect();
    QCOMPARE(renderedAt(viewer, 50, 150), QColor(Qt::red));
    QCOMPARE(renderedAt(viewer, 350, 150), QColor(Qt::blue));

    viewer.setFlipHorizontal(true);
    QVERIFY(viewer.isFlippedHorizontally());
    QCOMPARE(renderedAt(viewer, 50, 150), QColor(Qt::blue));
    QCOMPARE(renderedAt(viewer, 350, 150), QColor(Qt::red));
    // Presentation only: zoom/pan geometry is identical.
    QCOMPARE(viewer.transform().imageRect(), before);

    // Navigation snapshot/restore (Video Full Screen) does not carry or clear it.
    viewer.zoomIn();
    const ViewerTransform zoomed = viewer.transform();
    viewer.fitImage();
    viewer.restoreTransform(zoomed);
    QVERIFY(viewer.isFlippedHorizontally());

    // A flipped, zoomed picture still mirrors about its own centre.
    viewer.fitImage();
    viewer.setFlipHorizontal(false);
    QCOMPARE(renderedAt(viewer, 50, 150), QColor(Qt::red));
}

void TestViewerTransform::flipMirrorsCompositeAndWipeDrag()
{
    atk::ui::ComparisonCompositeWidget composite;
    composite.resize(400, 200);
    composite.setMode(atk::playback::CompareLayout::Wipe);
    composite.setWipePosition(25);
    VideoFrame a = frame(400, 200); a.image.fill(Qt::red);
    VideoFrame b = frame(400, 200); b.image.fill(Qt::blue);
    composite.setFrameA(a);
    composite.setFrameB(b);
    // Unflipped: the left quarter is A.
    QCOMPARE(renderedAt(composite, 40, 150), QColor(Qt::red));
    QCOMPARE(renderedAt(composite, 360, 150), QColor(Qt::blue));

    composite.setFlipHorizontal(true);
    QCOMPARE(renderedAt(composite, 40, 150), QColor(Qt::blue));
    QCOMPARE(renderedAt(composite, 360, 150), QColor(Qt::red));

    // Dragging maps through the mirror: 100 px from the left edge on screen is
    // 75% across the composite.
    QSignalSpy wipe(&composite, &atk::ui::ComparisonCompositeWidget::wipePositionChanged);
    QTest::mousePress(&composite, Qt::LeftButton, {}, QPoint(100, 100));
    QTest::mouseRelease(&composite, Qt::LeftButton, {}, QPoint(100, 100));
    QCOMPARE(composite.wipePosition(), 75);
    QCOMPARE(wipe.size(), 1);

    // The composite shows the same FLIPPED H indicator as the dual viewers.
    // A uniform picture makes the badge the only difference flipping makes.
    VideoFrame grey = frame(400, 200); grey.image.fill(QColor(90, 90, 90));
    composite.setFrameA(grey);
    composite.setFrameB(grey);
    composite.setFlipHorizontal(false);
    const QImage plain = composite.grab().toImage();
    composite.setFlipHorizontal(true);
    const QImage flipped = composite.grab().toImage();
    const qreal ratio = plain.devicePixelRatio();
    const QRect badge(qRound(250 * ratio), 0, qRound(150 * ratio), qRound(30 * ratio));
    QVERIFY(plain.copy(badge) != flipped.copy(badge));
}

void TestViewerTransform::flipCommandIsCheckableWithHShortcut()
{
    const auto* flip = atk::commands::find(CommandId::FlipHorizontal);
    QVERIFY(flip);
    QCOMPARE(QString::fromLatin1(flip->key), QStringLiteral("view.flipHorizontal"));
    QVERIFY(flip->checkable);
    QCOMPARE(QKeySequence(QString::fromLatin1(flip->defaultShortcut)), QKeySequence(QStringLiteral("H")));
}

QTEST_MAIN(TestViewerTransform)
#include "tst_viewertransform.moc"
