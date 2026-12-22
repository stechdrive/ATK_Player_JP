#include "annotation/AnnotationRenderer.h"
#include "annotation/AnnotationStore.h"
#include "annotation/AnnotationTypes.h"
#include "annotation/BrushTip.h"
#include "media/VideoFrame.h"
#include "ui/ViewerWidget.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QInputMethodEvent>
#include <QPointingDevice>
#include <QSignalSpy>
#include <QTabletEvent>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextLayout>

#include <cmath>
#include <memory>

using namespace atk;
using annotation::AnnotationItem;
using annotation::AnnotationTool;
using ui::ViewerWidget;

Q_DECLARE_METATYPE(atk::annotation::AnnotationItem)

namespace {
media::VideoFrame frame(int64_t index = 12)
{
    media::VideoFrame result;
    result.frameIndex = index;
    result.width = 200;
    result.height = 100;
    result.image = QImage(200, 100, QImage::Format_RGB32);
    result.image.fill(Qt::black);
    return result;
}

std::unique_ptr<QPointingDevice> makeStylus(QPointingDevice::PointerType type)
{
    return std::make_unique<QPointingDevice>(
        type == QPointingDevice::PointerType::Eraser ? QStringLiteral("test-eraser")
                                                     : QStringLiteral("test-pen"),
        type == QPointingDevice::PointerType::Eraser ? 9002 : 9001, QInputDevice::DeviceType::Stylus,
        type, QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
}

/// Sends one tablet event and reports whether the viewer accepted it.
bool sendTablet(QWidget* target, const QPointingDevice* device, QEvent::Type type, const QPointF& pos,
                qreal pressure, Qt::MouseButton button = Qt::LeftButton)
{
    const Qt::MouseButtons buttons = type == QEvent::TabletRelease ? Qt::NoButton : Qt::MouseButtons(button);
    QTabletEvent event(type, device, pos, target->mapToGlobal(pos), pressure, 0.0f, 0.0f, 0.0f, 0.0, 0.0f,
                       Qt::NoModifier, button, buttons);
    event.setAccepted(false);
    QApplication::sendEvent(target, &event);
    return event.isAccepted();
}

struct Fixture {
    ViewerWidget viewer;
    Fixture()
    {
        viewer.resize(400, 300);
        viewer.show();
        QVERIFY(QTest::qWaitForWindowExposed(&viewer));
        viewer.setFrame(frame());
    }
    QPoint at(qreal nx, qreal ny) const { return viewer.normalizedToWidget({nx, ny}).toPoint(); }
};
/// Plays MainWindow's part for erase tests: applies the viewer's erase
/// requests to a store and shows the result, so the real geometry runs.
struct EraseOwner {
    annotation::AnnotationStore store;
    ViewerWidget& viewer;
    annotation::EraserMode mode = annotation::EraserMode::Area;
    explicit EraseOwner(ViewerWidget& v) : viewer(v)
    {
        QObject::connect(&viewer, &ViewerWidget::annotationEraseStarted, &store,
                         [this](qint64) { store.beginEditGroup(); });
        QObject::connect(&viewer, &ViewerWidget::annotationEraseFinished, &store,
                         [this] { store.endEditGroup(); });
        QObject::connect(&viewer, &ViewerWidget::annotationEraseRequested, &store,
                         [this](qint64 frame, const QVector<QPointF>& centers, qreal radius, const QSizeF& size) {
                             store.eraseDiscs(frame, centers, radius, size, mode);
                         });
        QObject::connect(&store, &annotation::AnnotationStore::frameChanged, &viewer,
                         [this](qint64 frame) { viewer.setAnnotationFrame(store.frame(frame)); });
    }
    void add(qint64 frame, const AnnotationItem& item)
    {
        store.addItem(frame, 0, item);
        store.clearHistory();
    }
};

AnnotationItem horizontalLine()
{
    AnnotationItem line;
    line.tool = AnnotationTool::Pen;
    line.size = 0.02; // 2 px of a 100 px tall image
    line.points = {{0.1f, 0.5f, 1, 0, 0}, {0.9f, 0.5f, 1, 0, 0}};
    return line;
}
} // namespace

class TestAnnotationViewer : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { qRegisterMetaType<atk::annotation::AnnotationItem>(); }
    void scrubbingReusesDrawnFramesAndDrawsQuickly();
    void mouseStrokeOutsideAnnotateModeDoesNothing();
    void mouseStrokeProducesNormalizedItemOnDisplayedFrame();
    void pressOnLetterboxDoesNotStartAStroke();
    void tabletPressureIsRecordedAndEventsAreAccepted();
    void stylusEraserEndErasesInsteadOfDrawing();
    void barrelButtonsFallThroughToMouseHandling();
    void drawingAndPanNeverTriggerTransport();
    void fastEraserDragCannotJumpALine();
    void wholeStrokeModeRemovesTouchedStrokes();
    void erasingOverTheCounterRestoresIt();
    void eraserHasItsOwnSize();
    void flippedViewStoresUnflippedCoordinates();
    void zoomedViewMapsToTheSameImagePoint();
    void shapeNeedsADrag();
    void textClickTypesInPlaceAndCommits();
    void addingStrokesPaintsOnlyTheNewOne();
    void textDragMakesAWrappingBox();
    void textEscapeAndEmptyTextAddNothing();
    void clickingExistingTextEditsIt();
    void textStyleOnlyEditKeepsOtherAttributes();
    void selectDragMovesAnItem();
    void deleteKeyRemovesTheSelection();
    void cornerHandleScalesTheSelection();
    void rotateKnobTurnsAShape();
    void lineEndsAreDraggedDirectly();
    void escapeMidTransformPutsItBack();
    void doublePressOnTextWithSelectEdits();
    void changingFrameFinishesText();
    void typedTextShowsAtItsFinalSize();
    void editingTextOnMatchingBackground_data();
    void editingTextOnMatchingBackground();
    void preeditTextIsVisibleBeforeCommit();
    void editingOutlineFollowsColorAndWrapping();
    void textBoxResizesAndMovesWhileTyping();
    void leavingAnnotateModeCancelsAStroke();
    void doubleClickDoesNotFitWhileAnnotating();
    void annotationsPaintOnlyOnTheirFrame();
    void addedStrokesExtendTheCacheExactly();
    void tracingPaperWashesThePictureButNotTheDrawings();
    void ghostsPaintTintedAndFadedUnderTheFrame();
    void liveInkShowsAcrossTheWholePicture_data();
    void liveInkShowsAcrossTheWholePicture();
    void fastPenSamplesShareRepaints();
};

void TestAnnotationViewer::mouseStrokeOutsideAnnotateModeDoesNothing()
{
    Fixture f;
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, f.at(0.2, 0.5));
    QTest::mouseMove(&f.viewer, f.at(0.6, 0.5));
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.6, 0.5));
    QCOMPARE(drawn.count(), 0);
    QVERIFY(!f.viewer.isDrawing());
}

void TestAnnotationViewer::mouseStrokeProducesNormalizedItemOnDisplayedFrame()
{
    Fixture f;
    annotation::AnnotationToolSettings tool;
    tool.tool = AnnotationTool::Pencil;
    tool.sizePixels = 10;
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);

    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, f.at(0.25, 0.5));
    QVERIFY(f.viewer.isDrawing());
    for (int i = 1; i <= 10; ++i) {
        QMouseEvent move(QEvent::MouseMove, f.at(0.25 + 0.05 * i, 0.5), f.viewer.mapToGlobal(f.at(0.25 + 0.05 * i, 0.5)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&f.viewer, &move);
    }
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.75, 0.5));

    QCOMPARE(drawn.count(), 1);
    QCOMPARE(drawn.at(0).at(0).toLongLong(), qint64(12)); // the displayed frame
    const auto item = drawn.at(0).at(1).value<AnnotationItem>();
    QCOMPARE(item.tool, AnnotationTool::Pencil);
    QVERIFY(item.points.size() >= 5);
    QVERIFY(std::abs(item.points.constFirst().x - 0.25f) < 0.02f);
    QVERIFY(std::abs(item.points.constLast().x - 0.75f) < 0.02f);
    QVERIFY(std::abs(item.points.constFirst().y - 0.5f) < 0.02f);
    for (const auto& p : item.points) QCOMPARE(p.pressure, 1.0f); // mouse = full pressure
    QVERIFY(std::abs(item.size - 10.0 / 100.0) < 1e-9);           // 10 source px of a 100 px tall image
    QVERIFY(!f.viewer.isDrawing());
}

void TestAnnotationViewer::pressOnLetterboxDoesNotStartAStroke()
{
    Fixture f;
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    // 200x100 in 400x300 fits as 400x200 with bars top and bottom.
    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, QPoint(200, 10));
    QVERIFY(!f.viewer.isDrawing());
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, QPoint(200, 10));
    QCOMPARE(drawn.count(), 0);
}

void TestAnnotationViewer::tabletPressureIsRecordedAndEventsAreAccepted()
{
    Fixture f;
    f.viewer.setAnnotateMode(true);
    auto pen = makeStylus(QPointingDevice::PointerType::Pen);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);

    QVERIFY(sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, f.at(0.1, 0.5), 0.1));
    for (int i = 1; i <= 8; ++i)
        QVERIFY(sendTablet(&f.viewer, pen.get(), QEvent::TabletMove, f.at(0.1 + 0.1 * i, 0.5), 0.1 + 0.1 * i));
    QVERIFY(sendTablet(&f.viewer, pen.get(), QEvent::TabletRelease, f.at(0.9, 0.5), 0.9));

    QCOMPARE(drawn.count(), 1);
    const auto item = drawn.at(0).at(1).value<AnnotationItem>();
    QVERIFY(item.points.size() >= 5);
    QVERIFY(item.points.constFirst().pressure < 0.2f);
    QVERIFY(item.points.constLast().pressure > 0.8f);
    for (int i = 1; i < item.points.size(); ++i)
        QVERIFY(item.points[i].pressure >= item.points[i - 1].pressure); // monotonic ramp kept

    // A mouse event arriving mid-tablet-stroke is ignored, not doubled up.
    QVERIFY(sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, f.at(0.2, 0.3), 0.5));
    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, f.at(0.8, 0.8));
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.8, 0.8));
    QVERIFY(f.viewer.isDrawing());
    QVERIFY(sendTablet(&f.viewer, pen.get(), QEvent::TabletRelease, f.at(0.3, 0.3), 0.5));
    QCOMPARE(drawn.count(), 2);
    for (const auto& p : drawn.at(1).at(1).value<AnnotationItem>().points) QVERIFY(p.y < 0.5f);

    // Outside annotate mode the tablet is left to Qt's mouse synthesis.
    f.viewer.setAnnotateMode(false);
    QVERIFY(!sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, f.at(0.5, 0.5), 0.5));
}

void TestAnnotationViewer::stylusEraserEndErasesInsteadOfDrawing()
{
    Fixture f;
    f.viewer.setAnnotateMode(true); // the Pen tool is selected...
    EraseOwner owner(f.viewer);
    owner.add(12, horizontalLine());

    auto eraser = makeStylus(QPointingDevice::PointerType::Eraser); // ...but the pen is flipped
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    QSignalSpy started(&f.viewer, &ViewerWidget::annotationEraseStarted);
    QSignalSpy finished(&f.viewer, &ViewerWidget::annotationEraseFinished);
    QVERIFY(sendTablet(&f.viewer, eraser.get(), QEvent::TabletPress, f.at(0.5, 0.3), 1.0));
    QVERIFY(sendTablet(&f.viewer, eraser.get(), QEvent::TabletMove, f.at(0.5, 0.7), 1.0)); // across the line
    QVERIFY(sendTablet(&f.viewer, eraser.get(), QEvent::TabletRelease, f.at(0.5, 0.7), 0.0));
    QCOMPARE(drawn.count(), 0);
    QCOMPARE(started.count(), 1);
    QCOMPARE(finished.count(), 1);

    // Area erase: the line is cut in two around x = 0.5, not deleted.
    const auto items = owner.store.frame(12).items;
    QCOMPARE(items.size(), 2);
    float leftMax = 0, rightMin = 1;
    for (const auto& p : items[0].points) leftMax = std::max(leftMax, p.x);
    for (const auto& p : items[1].points) rightMin = std::min(rightMin, p.x);
    QVERIFY2(leftMax < 0.5f && rightMin > 0.5f, qPrintable(QStringLiteral("%1 %2").arg(leftMax).arg(rightMin)));
    QVERIFY(leftMax > 0.35f && rightMin < 0.65f); // only a small gap was removed

    // The whole swipe is one undo step.
    QVERIFY(owner.store.undo());
    QCOMPARE(owner.store.frame(12).items.size(), 1);
    QVERIFY(!owner.store.canUndo());
}

void TestAnnotationViewer::wholeStrokeModeRemovesTouchedStrokes()
{
    Fixture f;
    annotation::AnnotationToolSettings tool;
    tool.tool = AnnotationTool::Eraser;
    tool.eraserMode = annotation::EraserMode::WholeStroke;
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    EraseOwner owner(f.viewer);
    owner.mode = annotation::EraserMode::WholeStroke;
    owner.add(12, horizontalLine());
    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.5));
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.5));
    QVERIFY(owner.store.frame(12).isEmpty());
}

void TestAnnotationViewer::erasingOverTheCounterRestoresIt()
{
    Fixture f;
    f.viewer.resize(960, 540);
    f.viewer.setFootageOverlay({}, {24, 1});
    f.viewer.setTracingPaper(75);
    const auto base = f.viewer.grab().toImage();
    EraseOwner owner(f.viewer);
    owner.mode = annotation::EraserMode::WholeStroke;
    auto line = horizontalLine();
    line.points = {{0.94f, 0.977f}, {0.985f, 0.977f}};
    owner.add(12, line);
    const auto drawn = f.viewer.grab().toImage();
    QVERIFY(drawn != base);
    annotation::AnnotationToolSettings tool;
    tool.tool = AnnotationTool::Eraser;
    tool.eraserMode = owner.mode;
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.96, 0.977));
    f.viewer.setAnnotateMode(false);
    QVERIFY(owner.store.frame(12).isEmpty());
    QCOMPARE(f.viewer.grab().toImage(), base);
    QVERIFY(owner.store.undo());
    QCOMPARE(f.viewer.grab().toImage(), drawn);
}

void TestAnnotationViewer::eraserHasItsOwnSize()
{
    annotation::AnnotationToolSettings tool;
    tool.sizePixels = 4;
    tool.eraserSizePixels = 40;
    QCOMPARE(tool.activeSizePixels(), 4.0);
    tool.tool = AnnotationTool::Eraser;
    QCOMPARE(tool.activeSizePixels(), 40.0);
    tool.setActiveSizePixels(60);
    QCOMPARE(tool.eraserSizePixels, 60.0);
    QCOMPARE(tool.sizePixels, 4.0);
    QCOMPARE(tool.eraserRadius(1.0f), 30.0);
    QVERIFY(tool.eraserRadius(0.1f) < tool.eraserRadius(1.0f)); // light touch, smaller eraser
    tool.usePressure = false;
    QCOMPARE(tool.eraserRadius(0.1f), 30.0);
}

void TestAnnotationViewer::fastEraserDragCannotJumpALine()
{
    Fixture f;
    annotation::AnnotationToolSettings tool;
    tool.tool = AnnotationTool::Eraser;
    tool.eraserSizePixels = 2; // a small eraser
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    EraseOwner owner(f.viewer);
    owner.add(12, horizontalLine());
    // One big jump from above the line to below it, with no sample on it.
    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.1));
    QMouseEvent move(QEvent::MouseMove, f.at(0.5, 0.9), f.viewer.mapToGlobal(f.at(0.5, 0.9)), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&f.viewer, &move);
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.9));
    QCOMPARE(owner.store.frame(12).items.size(), 2);
}

void TestAnnotationViewer::barrelButtonsFallThroughToMouseHandling()
{
    Fixture f;
    f.viewer.setAnnotateMode(true);
    auto pen = makeStylus(QPointingDevice::PointerType::Pen);
    QVERIFY(!sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, f.at(0.5, 0.5), 0.5, Qt::MiddleButton));
    QVERIFY(!sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, f.at(0.5, 0.5), 0.5, Qt::RightButton));
    QVERIFY(!f.viewer.isDrawing());
}

void TestAnnotationViewer::drawingAndPanNeverTriggerTransport()
{
    Fixture f;
    auto* viewer = &f.viewer;
    viewer->zoomToPercent(400 * viewer->devicePixelRatioF());
    const QPoint at = f.at(0.5, 0.5);
    QSignalSpy play(viewer, &ViewerWidget::playPauseRequested);
    QSignalSpy fullScreen(viewer, &ViewerWidget::videoFullScreenRequested);
    QSignalSpy drawn(viewer, &ViewerWidget::annotationItemDrawn);
    QTest::mousePress(viewer, Qt::MiddleButton, {}, at);
    viewer->setAnnotateMode(true);
    QTest::mouseRelease(viewer, Qt::MiddleButton, {}, at);
    QTest::mouseClick(viewer, Qt::MiddleButton, {}, at);
    auto pen = makeStylus(QPointingDevice::PointerType::Pen);
    QVERIFY(sendTablet(viewer, pen.get(), QEvent::TabletPress, at, 0.6));
    QTest::mouseClick(viewer, Qt::MiddleButton, {}, at);
    QVERIFY(viewer->isDrawing());
    QVERIFY(sendTablet(viewer, pen.get(), QEvent::TabletMove, at + QPoint(15, 0), 0.7));
    QVERIFY(sendTablet(viewer, pen.get(), QEvent::TabletRelease, at + QPoint(15, 0), 0.0));
    QCOMPARE(drawn.size(), 1);
    const QPointF pan = viewer->transform().pan();
    QTest::mousePress(viewer, Qt::MiddleButton, {}, at);
    QTest::mouseMove(viewer, at + QPoint(25, 0));
    QTest::mouseRelease(viewer, Qt::MiddleButton, {}, at + QPoint(25, 0));
    QCOMPARE(viewer->transform().pan(), pan + QPointF(25, 0));
    QCOMPARE(drawn.size(), 1);
    QTest::mouseDClick(viewer, Qt::LeftButton, {}, at);
    QTest::mouseRelease(viewer, Qt::LeftButton, {}, at);
    QCOMPARE(drawn.size(), 2);
    viewer->setAnnotateMode(false);
    // A barrel click delivered as a mouse event is not a playback command.
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent mouse(type, at, viewer->mapToGlobal(at), Qt::MiddleButton,
                          type == QEvent::MouseButtonPress ? Qt::MiddleButton : Qt::NoButton,
                          Qt::NoModifier, pen.get());
        QApplication::sendEvent(viewer, &mouse);
    }
    QCOMPARE(fullScreen.size(), 0);
    QCOMPARE(play.size(), 0);
    QTest::mouseClick(viewer, Qt::MiddleButton, {}, at);
    QCOMPARE(play.size(), 1);
}

void TestAnnotationViewer::flippedViewStoresUnflippedCoordinates()
{
    Fixture f;
    f.viewer.setFlipHorizontal(true);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    // Widget-left of the flipped picture is image-right.
    const QRectF target = f.viewer.transform().imageRect();
    const QPoint left(int(target.left() + target.width() * 0.1), int(target.center().y()));
    const QPoint right(int(target.left() + target.width() * 0.2), int(target.center().y()));
    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, left);
    QMouseEvent move(QEvent::MouseMove, right, f.viewer.mapToGlobal(right), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&f.viewer, &move);
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, right);
    QCOMPARE(drawn.count(), 1);
    const auto item = drawn.at(0).at(1).value<AnnotationItem>();
    QVERIFY(std::abs(item.points.constFirst().x - 0.9f) < 0.02f);
    QVERIFY(std::abs(item.points.constLast().x - 0.8f) < 0.02f);
}

void TestAnnotationViewer::zoomedViewMapsToTheSameImagePoint()
{
    Fixture f;
    const QPointF before = f.viewer.widgetToNormalized(f.viewer.normalizedToWidget({0.3, 0.6}));
    f.viewer.zoomIn();
    f.viewer.zoomIn();
    const QPointF widget = f.viewer.normalizedToWidget({0.3, 0.6});
    const QPointF after = f.viewer.widgetToNormalized(widget);
    QVERIFY(std::abs(before.x() - 0.3) < 1e-9 && std::abs(after.x() - 0.3) < 1e-9);
    QVERIFY(std::abs(after.y() - 0.6) < 1e-9);
}

void TestAnnotationViewer::shapeNeedsADrag()
{
    Fixture f;
    annotation::AnnotationToolSettings tool;
    tool.tool = AnnotationTool::Rectangle;
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);

    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.5));
    QCOMPARE(drawn.count(), 0);

    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, f.at(0.2, 0.2));
    QMouseEvent move(QEvent::MouseMove, f.at(0.6, 0.7), f.viewer.mapToGlobal(f.at(0.6, 0.7)), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&f.viewer, &move);
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.6, 0.7));
    QCOMPARE(drawn.count(), 1);
    const auto item = drawn.at(0).at(1).value<AnnotationItem>();
    QCOMPARE(item.tool, AnnotationTool::Rectangle);
    QCOMPARE(item.points.size(), 2);
    QVERIFY(std::abs(item.points[1].x - 0.6f) < 0.02f && std::abs(item.points[1].y - 0.7f) < 0.02f);
}

namespace {
void useTool(ViewerWidget& viewer, AnnotationTool tool)
{
    annotation::AnnotationToolSettings settings = viewer.annotationTool();
    settings.tool = tool;
    viewer.setAnnotationTool(settings);
}

void drag(ViewerWidget& viewer, QPoint from, QPoint to)
{
    QTest::mousePress(&viewer, Qt::LeftButton, {}, from);
    for (int i = 1; i <= 4; ++i) {
        const QPoint p = from + (to - from) * i / 4;
        QMouseEvent move(QEvent::MouseMove, p, viewer.mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&viewer, &move);
    }
    QTest::mouseRelease(&viewer, Qt::LeftButton, {}, to);
}

AnnotationItem textItem(quint64 id, const QString& text, float x = 0.3f, float y = 0.3f)
{
    AnnotationItem item;
    item.id = id;
    item.tool = AnnotationTool::Text;
    item.size = 0.03;
    item.text = text;
    item.points = {{x, y, 1, 0, 0}};
    return item;
}

// Inspect the viewer and its editor together, inside the dashed frame. Text
// on an identical background can only be seen if there is a contrasting edge.
int contrastPixels(ViewerWidget& viewer, const QRect& area, const QColor& background)
{
    const QImage image = viewer.grab(area).toImage();
    const int luminance = qGray(background.rgb());
    int count = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (std::abs(qGray(image.pixel(x, y)) - luminance) > 80) ++count;
    return qRound(count / (image.devicePixelRatio() * image.devicePixelRatio()));
}
} // namespace

void TestAnnotationViewer::textClickTypesInPlaceAndCommits()
{
    Fixture f;
    useTool(f.viewer, AnnotationTool::Text);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);

    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.4, 0.3));
    QVERIFY(f.viewer.isEditingText());
    QTextEdit* editor = f.viewer.textEditor();
    QVERIFY(editor && editor->isVisible());
    // The caret sits where the reviewer clicked.
    QVERIFY((editor->geometry().topLeft() - f.at(0.4, 0.3)).manhattanLength() <= 2);
    QTRY_VERIFY(editor->hasFocus());

    QTest::keyClicks(editor, QStringLiteral("fix the nose"));
    QTest::keyClick(editor, Qt::Key_Return); // Enter is a new line, not "done"
    QTest::keyClicks(editor, QStringLiteral("and the chin"));
    QVERIFY(f.viewer.isEditingText());
    QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier); // Ctrl+Enter finishes

    QVERIFY(!f.viewer.isEditingText());
    QCOMPARE(drawn.count(), 1);
    QCOMPARE(drawn.at(0).at(0).toLongLong(), qint64(12));
    const auto item = drawn.at(0).at(1).value<AnnotationItem>();
    QCOMPARE(item.tool, AnnotationTool::Text);
    QCOMPARE(item.text, QStringLiteral("fix the nose\nand the chin"));
    QCOMPARE(item.points.size(), 1); // point text
    QVERIFY(std::abs(item.points[0].x - 0.4f) < 0.02f && std::abs(item.points[0].y - 0.3f) < 0.02f);
}

void TestAnnotationViewer::textDragMakesAWrappingBox()
{
    Fixture f;
    useTool(f.viewer, AnnotationTool::Text);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);

    drag(f.viewer, f.at(0.2, 0.2), f.at(0.6, 0.5));
    QVERIFY(f.viewer.isEditingText());
    const int boxWidth = f.at(0.6, 0.2).x() - f.at(0.2, 0.2).x();
    QVERIFY(std::abs(f.viewer.textEditor()->width() - boxWidth) <= 4);
    QTest::keyClicks(f.viewer.textEditor(), QStringLiteral("a long note that should wrap inside the box"));
    // Clicking elsewhere on the picture finishes the text (and does nothing else).
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.9, 0.9));
    QVERIFY(!f.viewer.isEditingText());
    QCOMPARE(drawn.count(), 1);
    const auto item = drawn.at(0).at(1).value<AnnotationItem>();
    QVERIFY(annotation::isBoxText(item));
    QVERIFY(std::abs(item.points[0].x - 0.2f) < 0.02f && std::abs(item.points[1].x - 0.6f) < 0.02f);
}

void TestAnnotationViewer::textEscapeAndEmptyTextAddNothing()
{
    Fixture f;
    useTool(f.viewer, AnnotationTool::Text);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.4, 0.3));
    QTest::keyClicks(f.viewer.textEditor(), QStringLiteral("never mind"));
    QTest::keyClick(f.viewer.textEditor(), Qt::Key_Escape);
    QVERIFY(!f.viewer.isEditingText());
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.5));
    f.viewer.commitTextEdit(); // nothing typed
    QCOMPARE(drawn.count(), 0);
}

void TestAnnotationViewer::textStyleOnlyEditKeepsOtherAttributes()
{
    Fixture f;
    auto label = textItem(9, QStringLiteral("Keep\u00a0this text  "));
    label.size = 0.043;
    label.opacity = 0.42;
    label.textureSeed = 91;
    annotation::FrameAnnotation existing;
    existing.frame = 12;
    existing.items = {label};
    f.viewer.setAnnotationFrame(existing);
    useTool(f.viewer, AnnotationTool::Text);
    f.viewer.setAnnotateMode(true);
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);
    const auto bounds = annotation::AnnotationRenderer::itemBounds(f.viewer.transform().imageRect(), label);
    const auto edit = [&] {
        QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, bounds.center().toPoint());
        QVERIFY(f.viewer.isEditingText());
    };
    edit();
    auto style = f.viewer.annotationTool();
    style.color = QColor(18, 129, 217);
    f.viewer.setAnnotationTool(style);
    QCOMPARE(changed.size(), 0); // a live draft
    f.viewer.commitTextEdit();
    QCOMPARE(changed.size(), 1);
    auto expected = label;
    expected.color = style.color;
    QCOMPARE(changed.takeFirst().at(1).value<AnnotationItem>(), expected);

    edit();
    style.opacity = 0.7;
    f.viewer.setAnnotationTool(style);
    f.viewer.commitTextEdit();
    QCOMPARE(changed.size(), 1);
    expected = label;
    expected.opacity = style.opacity;
    QCOMPARE(changed.takeFirst().at(1).value<AnnotationItem>(), expected);

    edit();
    style.color = Qt::green;
    f.viewer.setAnnotationTool(style);
    f.viewer.cancelTextEdit();
    edit();
    f.viewer.commitTextEdit();
    QCOMPARE(changed.size(), 0); // cancel and untouched text are not undo steps
}

void TestAnnotationViewer::clickingExistingTextEditsIt()
{
    Fixture f;
    annotation::FrameAnnotation existing;
    existing.frame = 12;
    existing.items = {textItem(9, QStringLiteral("old note"))};
    f.viewer.setAnnotationFrame(existing);
    useTool(f.viewer, AnnotationTool::Text);
    f.viewer.setAnnotateMode(true);
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);
    QSignalSpy deleted(&f.viewer, &ViewerWidget::annotationItemDeleteRequested);

    const QRectF bounds = annotation::AnnotationRenderer::itemBounds(f.viewer.transform().imageRect(),
                                                                     existing.items[0]);
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, bounds.center().toPoint());
    QVERIFY(f.viewer.isEditingText());
    QCOMPARE(f.viewer.textEditor()->toPlainText(), QStringLiteral("old note"));
    f.viewer.textEditor()->setPlainText(QStringLiteral("new note"));
    f.viewer.commitTextEdit();
    QCOMPARE(changed.count(), 1);
    const auto item = changed.at(0).at(1).value<AnnotationItem>();
    QCOMPARE(item.id, quint64(9));
    QCOMPARE(item.text, QStringLiteral("new note"));
    QCOMPARE(item.points, existing.items[0].points); // edited in place

    // Emptying the text deletes the label.
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, bounds.center().toPoint());
    f.viewer.textEditor()->clear();
    f.viewer.commitTextEdit();
    QCOMPARE(deleted.count(), 1);
    QCOMPARE(deleted.at(0).at(1).toULongLong(), quint64(9));
}

void TestAnnotationViewer::selectDragMovesAnItem()
{
    Fixture f;
    annotation::FrameAnnotation existing;
    existing.frame = 12;
    AnnotationItem line = horizontalLine();
    line.id = 5;
    existing.items = {line};
    f.viewer.setAnnotationFrame(existing);
    useTool(f.viewer, AnnotationTool::Select);
    f.viewer.setAnnotateMode(true);
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);

    drag(f.viewer, f.at(0.5, 0.5), f.at(0.5, 0.7));
    QCOMPARE(f.viewer.selectedItemId(), quint64(5));
    QCOMPARE(changed.count(), 1);
    const auto moved = changed.at(0).at(1).value<AnnotationItem>();
    QCOMPARE(moved.id, quint64(5));
    for (int i = 0; i < moved.points.size(); ++i) {
        QVERIFY(std::abs(moved.points[i].y - 0.7f) < 0.02f);
        QVERIFY(std::abs(moved.points[i].x - line.points[i].x) < 0.01f);
    }

    // Dragging far off the picture stops at its edge.
    drag(f.viewer, f.at(0.5, 0.5), QPoint(f.viewer.width() - 1, f.at(0.5, 0.5).y()));
    const auto clamped = changed.last().at(1).value<AnnotationItem>();
    for (const auto& p : clamped.points) QVERIFY(p.x <= 1.0f);
    QVERIFY(std::abs(clamped.points[1].x - 1.0f) < 0.001f);

    // A click on empty picture clears the selection; a plain click selects without moving.
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.1));
    QCOMPARE(f.viewer.selectedItemId(), quint64(0));
    const int before = changed.count();
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.5));
    QCOMPARE(f.viewer.selectedItemId(), quint64(5));
    QCOMPARE(changed.count(), before);
}

namespace {
AnnotationItem rectangleItem(quint64 id)
{
    AnnotationItem rect;
    rect.id = id;
    rect.tool = AnnotationTool::Rectangle;
    rect.size = 0.01;
    rect.points = {{0.25f, 0.25f, 1, 0, 0}, {0.75f, 0.75f, 1, 0, 0}};
    return rect;
}

/// Shows `item` alone on the fixture's frame and selects it by clicking `at`.
void showAndSelect(Fixture& f, const AnnotationItem& item, QPoint at)
{
    annotation::FrameAnnotation existing;
    existing.frame = 12;
    existing.items = {item};
    f.viewer.setAnnotationFrame(existing);
    useTool(f.viewer, AnnotationTool::Select);
    f.viewer.setAnnotateMode(true);
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, at);
    QCOMPARE(f.viewer.selectedItemId(), item.id);
}

bool nearPoint(QPointF a, QPointF b, qreal tolerance = 1.5)
{
    return std::abs(a.x() - b.x()) <= tolerance && std::abs(a.y() - b.y()) <= tolerance;
}
} // namespace

void TestAnnotationViewer::cornerHandleScalesTheSelection()
{
    Fixture f;
    const AnnotationItem rect = rectangleItem(7);
    showAndSelect(f, rect, f.at(0.25, 0.5));
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);

    // Handles sit on the outline; the bottom-right one drags that corner only.
    const auto corner = f.viewer.transformHandlePosition(4);
    QVERIFY(corner);
    QVERIFY(nearPoint(*corner, f.at(0.75, 0.75)));
    QCOMPARE(f.viewer.transformHandleAt(*corner), 4);
    QVERIFY(f.viewer.transformHandlePosition(1)); // edges too, for a shape
    drag(f.viewer, corner->toPoint(), f.at(0.85, 0.85));
    QCOMPARE(changed.count(), 1);
    const auto scaled = changed.at(0).at(1).value<AnnotationItem>();
    QCOMPARE(scaled.id, quint64(7));
    QCOMPARE(scaled.points[0], rect.points[0]);
    QVERIFY(std::abs(scaled.points[1].x - 0.85f) < 0.01f && std::abs(scaled.points[1].y - 0.85f) < 0.01f);
    QCOMPARE(scaled.size, rect.size); // the line weight is kept

    // A press inside the box but on no ink (the middle of the outline) still
    // grabs the selection and moves it.
    drag(f.viewer, f.at(0.5, 0.5), f.at(0.5, 0.6));
    QCOMPARE(changed.count(), 2);
    const auto moved = changed.at(1).at(1).value<AnnotationItem>();
    QVERIFY(std::abs(moved.points[0].y - 0.35f) < 0.01f && std::abs(moved.points[1].y - 0.85f) < 0.01f);
    QCOMPARE(f.viewer.selectedItemId(), quint64(7));
}

void TestAnnotationViewer::rotateKnobTurnsAShape()
{
    Fixture f;
    const AnnotationItem rect = rectangleItem(8);
    showAndSelect(f, rect, f.at(0.25, 0.5));
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);

    const auto knob = f.viewer.transformHandlePosition(annotation::kRotateHandle);
    QVERIFY(knob);
    QVERIFY(knob->y() < f.at(0.5, 0.25).y()); // above the box
    QCOMPARE(f.viewer.transformHandleAt(*knob), int(annotation::kRotateHandle));
    // Just outside a corner rotates too.
    QCOMPARE(f.viewer.transformHandleAt(*f.viewer.transformHandlePosition(0) + QPointF(-14, -6)),
             int(annotation::kRotateHandle));

    // From straight above the centre round to straight right of it: a quarter turn.
    const QPointF center = f.viewer.normalizedToWidget({0.5, 0.5});
    drag(f.viewer, knob->toPoint(), (center + QPointF(90, 0)).toPoint());
    QCOMPARE(changed.count(), 1);
    const auto turned = changed.at(0).at(1).value<AnnotationItem>();
    QVERIFY2(std::abs(turned.rotation - 90.0) < 1.5, qPrintable(QString::number(turned.rotation)));
    QCOMPARE(turned.points, rect.points);

    // Once the owner applies it, the handles follow the turned outline: the
    // top-left corner of a 200 x 100 px box turned a quarter sits up and right.
    annotation::FrameAnnotation applied;
    applied.frame = 12;
    applied.items = {turned};
    f.viewer.setAnnotationFrame(applied);
    QCOMPARE(f.viewer.selectedItemId(), quint64(8));
    QVERIFY(nearPoint(*f.viewer.transformHandlePosition(0), center + QPointF(50, -100), 3.0));
}

void TestAnnotationViewer::lineEndsAreDraggedDirectly()
{
    Fixture f;
    AnnotationItem line;
    line.id = 9;
    line.tool = AnnotationTool::Arrow;
    line.size = 0.01;
    line.points = {{0.2f, 0.5f, 1, 0, 0}, {0.6f, 0.5f, 1, 0, 0}};
    showAndSelect(f, line, f.at(0.4, 0.5));
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);

    QVERIFY(!f.viewer.transformHandlePosition(0)); // ends, not a box
    QVERIFY(!f.viewer.transformHandlePosition(annotation::kRotateHandle));
    QCOMPARE(f.viewer.transformHandleAt(f.at(0.6, 0.5)), int(annotation::kEndPointHandle));
    drag(f.viewer, f.at(0.6, 0.5), f.at(0.6, 0.8));
    QCOMPARE(changed.count(), 1);
    const auto moved = changed.at(0).at(1).value<AnnotationItem>();
    QCOMPARE(moved.points[0], line.points[0]);
    QVERIFY(std::abs(moved.points[1].x - 0.6f) < 0.01f && std::abs(moved.points[1].y - 0.8f) < 0.01f);
}

void TestAnnotationViewer::escapeMidTransformPutsItBack()
{
    Fixture f;
    showAndSelect(f, rectangleItem(10), f.at(0.25, 0.5));
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);
    const QPoint corner = f.viewer.transformHandlePosition(4)->toPoint();
    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, corner);
    const QPoint far = f.at(0.9, 0.9);
    QMouseEvent move(QEvent::MouseMove, far, f.viewer.mapToGlobal(far), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&f.viewer, &move);
    QVERIFY(f.viewer.isDrawing());
    QTest::keyClick(&f.viewer, Qt::Key_Escape);
    QVERIFY(!f.viewer.isDrawing());
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, far);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(f.viewer.selectedItemId(), quint64(10));
}

void TestAnnotationViewer::deleteKeyRemovesTheSelection()
{
    Fixture f;
    annotation::FrameAnnotation existing;
    existing.frame = 12;
    AnnotationItem line = horizontalLine();
    line.id = 5;
    existing.items = {line};
    f.viewer.setAnnotationFrame(existing);
    useTool(f.viewer, AnnotationTool::Select);
    f.viewer.setAnnotateMode(true);
    QSignalSpy deleted(&f.viewer, &ViewerWidget::annotationItemDeleteRequested);
    QTest::keyClick(&f.viewer, Qt::Key_Delete); // nothing selected
    QCOMPARE(deleted.count(), 0);
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.5));
    QTest::keyClick(&f.viewer, Qt::Key_Delete);
    QCOMPARE(deleted.count(), 1);
    QCOMPARE(deleted.at(0).at(1).toULongLong(), quint64(5));
}

void TestAnnotationViewer::doublePressOnTextWithSelectEdits()
{
    Fixture f;
    annotation::FrameAnnotation existing;
    existing.frame = 12;
    existing.items = {textItem(9, QStringLiteral("note"))};
    f.viewer.setAnnotationFrame(existing);
    useTool(f.viewer, AnnotationTool::Select);
    f.viewer.setAnnotateMode(true);
    const QPoint on = annotation::AnnotationRenderer::itemBounds(f.viewer.transform().imageRect(),
                                                                 existing.items[0]).center().toPoint();
    // Mouse double-click.
    QTest::mouseDClick(&f.viewer, Qt::LeftButton, {}, on);
    QVERIFY(f.viewer.isEditingText());
    f.viewer.cancelTextEdit();

    // Two quick pen taps (tablets do not produce mouse double-clicks).
    auto pen = makeStylus(QPointingDevice::PointerType::Pen);
    QTest::qWait(QApplication::doubleClickInterval() + 50); // start a fresh double-press window
    sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, on, 0.5);
    sendTablet(&f.viewer, pen.get(), QEvent::TabletRelease, on, 0.0);
    QVERIFY(!f.viewer.isEditingText());
    sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, on, 0.5);
    sendTablet(&f.viewer, pen.get(), QEvent::TabletRelease, on, 0.0);
    QVERIFY(f.viewer.isEditingText());
}

void TestAnnotationViewer::changingFrameFinishesText()
{
    Fixture f;
    useTool(f.viewer, AnnotationTool::Text);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.4, 0.3));
    QTest::keyClicks(f.viewer.textEditor(), QStringLiteral("keep me"));
    f.viewer.setFrame(frame(13));
    QVERIFY(!f.viewer.isEditingText());
    QCOMPARE(drawn.count(), 1);
    QCOMPARE(drawn.at(0).at(0).toLongLong(), qint64(12)); // landed on the frame it was typed on
}

void TestAnnotationViewer::typedTextShowsAtItsFinalSize()
{
    // The application stylesheet sets a small pixel font on every widget, as
    // ATK Player's theme does; the editor must still show the real size.
    const QString previousStyle = qApp->styleSheet();
    qApp->setStyleSheet(QStringLiteral("QWidget { font-size: 12px; }"));
    Fixture f;
    annotation::AnnotationToolSettings tool;
    tool.tool = AnnotationTool::Text;
    tool.sizePixels = 9;
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.2, 0.2));
    QTextEdit* editor = f.viewer.textEditor();
    QTest::keyClicks(editor, QStringLiteral("Big"));

    const QRectF target = f.viewer.transform().imageRect();
    auto expectedPx = [&](qreal sizePixels) {
        AnnotationItem probe;
        probe.size = sizePixels / 100.0; // 100 px tall source image
        return annotation::AnnotationRenderer::textFont(target, probe).pixelSize();
    };
    QVERIFY(expectedPx(9) > 40); // far from the 12 px the stylesheet asks for
    QCOMPARE(QFontInfo(editor->font()).pixelSize(), expectedPx(9));
    QCOMPARE(QFontInfo(editor->document()->defaultFont()).pixelSize(), expectedPx(9));

    // Changing the size while typing updates the text on screen immediately...
    tool.sizePixels = 5;
    f.viewer.setAnnotationTool(tool);
    QVERIFY(f.viewer.isEditingText());
    QCOMPARE(QFontInfo(editor->font()).pixelSize(), expectedPx(5));
    // ...and is what gets committed.
    f.viewer.commitTextEdit();
    QCOMPARE(drawn.count(), 1);
    QVERIFY(std::abs(drawn.at(0).at(1).value<AnnotationItem>().size - 0.05) < 1e-9);
    qApp->setStyleSheet(previousStyle);
}

void TestAnnotationViewer::editingTextOnMatchingBackground_data()
{
    QTest::addColumn<QColor>("color");
    QTest::addColumn<bool>("existing");
    QTest::newRow("white-on-white") << QColor(Qt::white) << false;
    QTest::newRow("black-on-black") << QColor(20, 20, 20) << false;
    QTest::newRow("edit-white") << QColor(Qt::white) << true;
    QTest::newRow("edit-black") << QColor(20, 20, 20) << true;
}

void TestAnnotationViewer::editingTextOnMatchingBackground()
{
    QFETCH(QColor, color);
    QFETCH(bool, existing);
    Fixture f;
    auto background = frame();
    background.image.fill(color);
    f.viewer.setFrame(background);
    auto label = textItem(9, QStringLiteral("メモ ABC"), 0.2f, 0.25f);
    label.color = color;
    auto tool = f.viewer.annotationTool();
    tool.tool = AnnotationTool::Text;
    tool.sizePixels = 3;
    tool.color = existing ? QColor(Qt::yellow) : color;
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    if (existing) {
        annotation::FrameAnnotation saved;
        saved.frame = 12;
        saved.items = {label};
        f.viewer.setAnnotationFrame(saved);
    }
    const auto before = f.viewer.grab().toImage();
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.22, 0.3));
    auto* editor = f.viewer.textEditor();
    QVERIFY(editor);
    if (!existing) editor->setPlainText(label.text);
    QCOMPARE(editor->toPlainText(), label.text);
    QVERIFY(contrastPixels(f.viewer, editor->geometry(), color) > 150);
    if (existing) f.viewer.commitTextEdit();
    else f.viewer.cancelTextEdit();
    QCOMPARE(changed.size(), 0);
    QCOMPARE(drawn.size(), 0);
    QCOMPARE(f.viewer.grab().toImage(), before);
}

void TestAnnotationViewer::preeditTextIsVisibleBeforeCommit()
{
    Fixture f;
    auto tool = f.viewer.annotationTool();
    tool.tool = AnnotationTool::Text;
    tool.color = Qt::black;
    tool.sizePixels = 3;
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    QTest::mouseClick(&f.viewer, Qt::LeftButton, {}, f.at(0.15, 0.2));
    auto* editor = f.viewer.textEditor();
    QVERIFY(editor);
    const int initialWidth = editor->width();
    const QString pending = QStringLiteral("口パクを遅らせる");
    QTextCharFormat underline;
    underline.setUnderlineStyle(QTextCharFormat::SingleUnderline);
    QInputMethodEvent composition(pending, {
        {QInputMethodEvent::TextFormat, 0, int(pending.size()), underline},
        {QInputMethodEvent::Cursor, int(pending.size()), 1, {}}});
    QApplication::sendEvent(editor, &composition);
    QTRY_VERIFY(editor->width() > initialWidth * 2);
    QVERIFY(editor->toPlainText().isEmpty());
    const QRect area = editor->geometry();
    QVERIFY(contrastPixels(f.viewer, area.adjusted(0, 0, -area.width() / 2, 0), Qt::black) > 150);
    QVERIFY(contrastPixels(f.viewer, area.adjusted(area.width() / 2, 0, 0, 0), Qt::black) > 150);
    QInputMethodEvent cancel;
    QApplication::sendEvent(editor, &cancel);
    QTRY_COMPARE(editor->width(), initialWidth);
    QVERIFY(contrastPixels(f.viewer, area, Qt::black) < 150);
    QCOMPARE(drawn.size(), 0);

    QInputMethodEvent commit;
    commit.setCommitString(pending);
    QApplication::sendEvent(editor, &commit);
    QCOMPARE(editor->toPlainText(), pending);
    editor->undo();
    QVERIFY(editor->toPlainText().isEmpty());
    editor->redo();
    QCOMPARE(editor->toPlainText(), pending);
    QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(drawn.size(), 1);
    QCOMPARE(drawn.first().at(1).value<AnnotationItem>().text, pending);
}

void TestAnnotationViewer::editingOutlineFollowsColorAndWrapping()
{
    Fixture f;
    auto label = textItem(8, QStringLiteral("テキストの再編集\n二行目"), 0.15f, 0.15f);
    label.points.append({0.52f, 0.75f, 1, 0, 0});
    label.color = Qt::white;
    annotation::FrameAnnotation saved;
    saved.frame = 12;
    saved.items = {label};
    f.viewer.setAnnotationFrame(saved);
    useTool(f.viewer, AnnotationTool::Select);
    f.viewer.setAnnotateMode(true);
    QSignalSpy changed(&f.viewer, &ViewerWidget::annotationItemChanged);
    QTest::mouseDClick(&f.viewer, Qt::LeftButton, {}, f.at(0.25, 0.25));
    auto* editor = f.viewer.textEditor();
    QVERIFY(editor);
    const QRect area = editor->geometry();
    f.viewer.setSelectedColor(Qt::black);
    QCOMPARE(editor->geometry(), area);
    const auto checkLines = [&] {
        // A soft wrap and a hard return must both use the editor's line positions.
        QVERIFY(editor->document()->firstBlock().layout()->lineCount() > 1);
        for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
            const auto* layout = block.layout();
            for (int i = 0; i < layout->lineCount(); ++i) {
                const QRectF line = layout->lineAt(i).rect().translated(layout->position() + editor->pos());
                QVERIFY(contrastPixels(f.viewer, line.toAlignedRect(), Qt::black) > 100);
            }
        }
    };
    checkLines();
    f.viewer.zoomIn();
    f.viewer.setFlipHorizontal(true);
    QVERIFY(editor->width() > area.width());
    checkLines();
    QCOMPARE(changed.size(), 0);
    f.viewer.commitTextEdit();
    QCOMPARE(changed.size(), 1);
    label.color = Qt::black;
    QCOMPARE(changed.first().at(1).value<AnnotationItem>(), label);
}

void TestAnnotationViewer::textBoxResizesAndMovesWhileTyping()
{
    Fixture f;
    annotation::AnnotationToolSettings tool;
    tool.tool = AnnotationTool::Text;
    tool.sizePixels = 2; // one line is shorter than the box, so the box sets the height
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    drag(f.viewer, f.at(0.2, 0.2), f.at(0.5, 0.4));
    QVERIFY(f.viewer.isEditingText());
    QTextEdit* editor = f.viewer.textEditor();
    const QRect before = editor->geometry();
    // The box keeps the height that was dragged out, not just one line.
    QVERIFY(std::abs(before.height() - (f.at(0.5, 0.4).y() - f.at(0.2, 0.2).y())) <= 4);

    // Bottom-right handle: just outside the text field's corner.
    const QPoint corner = before.bottomRight() + QPoint(7, 7);
    drag(f.viewer, corner, corner + QPoint(40, 30));
    QVERIFY(f.viewer.isEditingText()); // resizing does not finish the text
    QVERIFY(std::abs(editor->width() - (before.width() + 40)) <= 3);
    QVERIFY(std::abs(editor->height() - (before.height() + 30)) <= 3);

    // The border band moves the whole box.
    const QRect resized = editor->geometry();
    const QPoint border(resized.left() + resized.width() / 4, resized.top() - 4); // between handles
    drag(f.viewer, border, border + QPoint(-30, 20));
    QVERIFY(f.viewer.isEditingText());
    QVERIFY(std::abs(editor->x() - (resized.x() - 30)) <= 3);
    QVERIFY(std::abs(editor->y() - (resized.y() + 20)) <= 3);
    QCOMPARE(editor->size(), resized.size());

    QTest::keyClicks(editor, QStringLiteral("note"));
    QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(drawn.count(), 1);
    const auto item = drawn.at(0).at(1).value<AnnotationItem>();
    QVERIFY(annotation::isBoxText(item));
    const QRectF box = annotation::AnnotationRenderer::itemBounds(f.viewer.transform().imageRect(), item);
    QVERIFY(std::abs(box.width() - editor->width()) <= 4 || std::abs(box.width() - (resized.width() - 2)) <= 4);
    QVERIFY(std::abs(box.height() - (resized.height() - 2)) <= 4);
}

void TestAnnotationViewer::leavingAnnotateModeCancelsAStroke()
{
    Fixture f;
    f.viewer.setAnnotateMode(true);
    QSignalSpy drawn(&f.viewer, &ViewerWidget::annotationItemDrawn);
    QTest::mousePress(&f.viewer, Qt::LeftButton, {}, f.at(0.2, 0.5));
    QVERIFY(f.viewer.isDrawing());
    f.viewer.setAnnotateMode(false);
    QVERIFY(!f.viewer.isDrawing());
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.6, 0.5));
    QCOMPARE(drawn.count(), 0);
}

void TestAnnotationViewer::doubleClickDoesNotFitWhileAnnotating()
{
    Fixture f;
    f.viewer.zoomIn();
    QVERIFY(!f.viewer.transform().isFit());
    f.viewer.setAnnotateMode(true);
    QSignalSpy fullScreen(&f.viewer, &ViewerWidget::videoFullScreenRequested);
    QTest::mouseDClick(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.5));
    QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.5, 0.5));
    QCOMPARE(fullScreen.size(), 0);
    QVERIFY(!f.viewer.transform().isFit());
}

void TestAnnotationViewer::annotationsPaintOnlyOnTheirFrame()
{
    Fixture f;
    annotation::FrameAnnotation existing;
    existing.frame = 12;
    AnnotationItem dot;
    dot.id = 1;
    dot.tool = AnnotationTool::Marker;
    dot.color = QColor(0, 255, 0);
    dot.size = 0.3;
    dot.points = {{0.5f, 0.5f, 1, 0, 0}};
    existing.items = {dot};
    f.viewer.setAnnotationFrame(existing);
    const QPoint centre = f.at(0.5, 0.5);
    QCOMPARE(f.viewer.grab().toImage().pixelColor(centre * f.viewer.devicePixelRatioF()).green(), 255);

    f.viewer.setFrame(frame(13)); // a different frame: its annotation must not show
    QCOMPARE(f.viewer.grab().toImage().pixelColor(centre * f.viewer.devicePixelRatioF()).green(), 0);

    f.viewer.setFrame(frame(12));
    f.viewer.setAnnotationsVisible(false);
    QCOMPARE(f.viewer.grab().toImage().pixelColor(centre * f.viewer.devicePixelRatioF()).green(), 0);
}

void TestAnnotationViewer::addedStrokesExtendTheCacheExactly()
{
    // A finished stroke is painted on top of the cached drawings instead of
    // redrawing them all; the result must match a full redraw, and any other
    // change (an edit, an undo) must still redraw from scratch.
    auto dot = [](quint64 id, qreal x, QColor color) {
        AnnotationItem item;
        item.id = id;
        item.tool = AnnotationTool::Pencil; // grainy: sensitive to where it is drawn
        item.color = color;
        item.size = 0.2;
        item.points = {{float(x), 0.5f, 1, 0, 0}, {float(x + 0.1), 0.6f, 1, 0, 0}};
        return item;
    };
    annotation::FrameAnnotation one;
    one.frame = 12;
    one.items = {dot(1, 0.2, Qt::red)};
    annotation::FrameAnnotation two = one;
    two.items.append(dot(2, 0.45, Qt::green));
    annotation::FrameAnnotation three = two;
    three.items.append(dot(3, 0.6, Qt::blue));

    Fixture extended;
    extended.viewer.setAnnotationFrame(one);
    extended.viewer.grab();
    extended.viewer.setAnnotationFrame(two);
    extended.viewer.setAnnotationFrame(three); // two additions before one repaint
    Fixture redrawn;
    redrawn.viewer.setAnnotationFrame(three);
    QCOMPARE(extended.viewer.grab().toImage(), redrawn.viewer.grab().toImage());

    // Editing an earlier stroke is not an addition: the old ink must go.
    annotation::FrameAnnotation edited = three;
    edited.items[0].color = Qt::white;
    extended.viewer.setAnnotationFrame(edited);
    redrawn.viewer.setAnnotationFrame(edited);
    QCOMPARE(extended.viewer.grab().toImage(), redrawn.viewer.grab().toImage());

    // Undo removes the newest stroke.
    edited.items.removeLast();
    extended.viewer.setAnnotationFrame(edited);
    redrawn.viewer.setAnnotationFrame(edited);
    QCOMPARE(extended.viewer.grab().toImage(), redrawn.viewer.grab().toImage());
    const QPoint gone = extended.at(0.65, 0.55) * extended.viewer.devicePixelRatioF();
    QCOMPARE(extended.viewer.grab().toImage().pixelColor(gone).blue(), 0);
}

void TestAnnotationViewer::tracingPaperWashesThePictureButNotTheDrawings()
{
    Fixture f; // black picture
    annotation::FrameAnnotation existing;
    existing.frame = 12;
    AnnotationItem dot;
    dot.id = 1;
    dot.tool = AnnotationTool::Marker;
    dot.color = QColor(0, 0, 255);
    dot.size = 0.2;
    dot.opacity = 1.0;
    dot.points = {{0.7f, 0.5f, 1, 0, 0}};
    existing.items = {dot};
    f.viewer.setAnnotationFrame(existing);
    const qreal dpr = f.viewer.devicePixelRatioF();
    const QPoint picture = f.at(0.2, 0.5) * dpr;
    const QPoint ink = f.at(0.7, 0.5) * dpr;
    QCOMPARE(f.viewer.grab().toImage().pixelColor(picture).red(), 0);

    f.viewer.setTracingPaper(50);
    QImage shot = f.viewer.grab().toImage();
    QVERIFY(qAbs(shot.pixelColor(picture).red() - 128) <= 2); // half-white over black
    QCOMPARE(shot.pixelColor(ink).blue(), 255); // drawings sit on the paper, unfaded
    QVERIFY(shot.pixelColor(ink).red() < 60);

    f.viewer.setTracingPaper(100);
    QCOMPARE(f.viewer.grab().toImage().pixelColor(picture).red(), 255); // blank paper
    f.viewer.setTracingPaper(0);
    QCOMPARE(f.viewer.grab().toImage().pixelColor(picture).red(), 0);
}

void TestAnnotationViewer::ghostsPaintTintedAndFadedUnderTheFrame()
{
    Fixture f; // frame 12, black
    auto drawingAt = [](int64_t frameIndex, float x) {
        annotation::FrameAnnotation a;
        a.frame = frameIndex;
        AnnotationItem dot;
        dot.id = quint64(frameIndex + 1);
        dot.tool = AnnotationTool::Marker;
        dot.color = QColor(255, 255, 255);
        dot.size = 0.15;
        dot.opacity = 1.0;
        dot.points = {{x, 0.5f, 1, 0, 0}};
        a.items = {dot};
        return a;
    };
    annotation::SourceAnnotations set;
    set.setFrame(drawingAt(10, 0.2f)); // two frames earlier
    set.setFrame(drawingAt(11, 0.4f)); // one frame earlier
    set.setFrame(drawingAt(13, 0.8f)); // one frame later
    annotation::GhostSettings ghost;
    ghost.enabled = true;
    ghost.before = 2;
    ghost.after = 2;
    f.viewer.setGhostFrames(12, annotation::ghostFramesFor(set, 12, ghost));

    const qreal dpr = f.viewer.devicePixelRatioF();
    QImage shot = f.viewer.grab().toImage();
    const QColor far = shot.pixelColor(f.at(0.2, 0.5) * dpr);
    const QColor near = shot.pixelColor(f.at(0.4, 0.5) * dpr);
    const QColor later = shot.pixelColor(f.at(0.8, 0.5) * dpr);
    // Earlier frames ghost red, later green; nearer ghosts are stronger.
    QVERIFY2(near.red() > near.green() + 40, qPrintable(near.name()));
    QVERIFY2(later.green() > later.red() + 40, qPrintable(later.name()));
    QVERIFY2(near.red() > far.red() + 20, qPrintable(near.name() + far.name()));
    QVERIFY(near.red() < 230); // faded, never full strength
    QCOMPARE(shot.pixelColor(f.at(0.6, 0.5) * dpr).red(), 0); // nothing drawn there

    // Untinted ghosts keep their own colour; ghosts only show on their frame.
    ghost.tint = false;
    f.viewer.setGhostFrames(12, annotation::ghostFramesFor(set, 12, ghost));
    const QColor plain = f.viewer.grab().toImage().pixelColor(f.at(0.4, 0.5) * dpr);
    QVERIFY(qAbs(plain.red() - plain.green()) <= 3 && plain.red() > 60);
    f.viewer.setFrame(frame(20));
    QCOMPARE(f.viewer.grab().toImage().pixelColor(f.at(0.4, 0.5) * dpr).red(), 0);
    f.viewer.setFrame(frame(12));
    f.viewer.setGhostFrames(12, {});
    QCOMPARE(f.viewer.grab().toImage().pixelColor(f.at(0.4, 0.5) * dpr).red(), 0);
}

// Lifting the pen adds one stroke to the frame. The viewer must paint just
// that stroke onto its cache instead of re-rendering every earlier one (the
// cost that used to grow with each line), and the result must be exactly what
// a full re-render gives.
void TestAnnotationViewer::addingStrokesPaintsOnlyTheNewOne()
{
    Fixture f;
    annotation::AnnotationStore store;
    QObject::connect(&f.viewer, &ViewerWidget::annotationItemDrawn, &store,
                     [&](qint64 frame, const AnnotationItem& item) { store.addItem(frame, 0, item); });
    QObject::connect(&store, &annotation::AnnotationStore::frameChanged, &f.viewer,
                     [&](qint64 frame) { f.viewer.setAnnotationFrame(store.frame(frame)); });
    annotation::AnnotationToolSettings tool;
    tool.tool = AnnotationTool::Pencil;
    tool.sizePixels = 6;
    f.viewer.setAnnotationTool(tool);
    f.viewer.setAnnotateMode(true);

    auto stroke = [&](qreal y) {
        QTest::mousePress(&f.viewer, Qt::LeftButton, {}, f.at(0.2, y));
        for (int i = 1; i <= 12; ++i) {
            const QPoint p = f.at(0.2 + 0.05 * i, y + 0.04 * std::sin(i));
            QMouseEvent move(QEvent::MouseMove, p, f.viewer.mapToGlobal(p), Qt::NoButton, Qt::LeftButton,
                             Qt::NoModifier);
            QApplication::sendEvent(&f.viewer, &move);
        }
        QTest::mouseRelease(&f.viewer, Qt::LeftButton, {}, f.at(0.8, y));
        f.viewer.grab(); // paint, so the cache catches up
    };
    stroke(0.2);
    const quint64 rebuilds = f.viewer.annotationCacheRebuilds();
    for (qreal y : {0.35, 0.5, 0.65, 0.8}) stroke(y);
    QCOMPARE(store.frame(12).items.size(), 5);
    QCOMPARE(f.viewer.annotationCacheRebuilds(), rebuilds);

    // A note changes the frame but not its drawings: still no re-render.
    annotation::FrameNote note;
    note.text = QStringLiteral("timing");
    store.addNote(12, 0, note);
    f.viewer.grab();
    QCOMPARE(f.viewer.annotationCacheRebuilds(), rebuilds);

    const QImage incremental = f.viewer.grab().toImage();
    // Force a full re-render of the same drawings and compare every pixel.
    f.viewer.forgetRecentDrawings();
    f.viewer.setAnnotationFrame({});
    f.viewer.setAnnotationFrame(store.frame(12));
    const QImage full = f.viewer.grab().toImage();
    QVERIFY(f.viewer.annotationCacheRebuilds() > rebuilds);
    QCOMPARE(incremental, full);

    // Undo is not an append: it must re-render, and show one stroke fewer.
    store.undo(); // the note
    store.undo(); // the last stroke
    QCOMPARE(store.frame(12).items.size(), 4);
    const quint64 beforeUndoPaint = f.viewer.annotationCacheRebuilds();
    QVERIFY(f.viewer.grab().toImage() != full);
    QCOMPARE(f.viewer.annotationCacheRebuilds(), beforeUndoPaint + 1);
}

void TestAnnotationViewer::scrubbingReusesDrawnFramesAndDrawsQuickly()
{
    Fixture f;
    auto drawnFrame = [](qint64 index, float y) {
        annotation::FrameAnnotation annotation;
        annotation.frame = index;
        AnnotationItem line = horizontalLine();
        line.id = quint64(index + 1);
        for (auto& point : line.points) point.y = y;
        annotation.items = {line};
        return annotation;
    };
    const annotation::FrameAnnotation first = drawnFrame(12, 0.3f);
    const annotation::FrameAnnotation second = drawnFrame(13, 0.7f);
    auto show = [&](const annotation::FrameAnnotation& annotation) {
        f.viewer.setFrame(frame(annotation.frame));
        f.viewer.setAnnotationFrame(annotation);
        return f.viewer.grab().toImage();
    };
    const QImage firstImage = show(first);
    show(second);
    const quint64 rebuilds = f.viewer.annotationCacheRebuilds();

    // Back to a frame drawn a moment ago: its layer is reused, not redrawn.
    QCOMPARE(show(first), firstImage);
    QCOMPARE(f.viewer.annotationCacheRebuilds(), rebuilds);

    // While scrubbing, a frame not seen recently is drawn quickly (at half
    // resolution); on release it is drawn again at full detail.
    f.viewer.forgetRecentDrawings();
    f.viewer.setScrubbing(true);
    QVERIFY(f.viewer.isScrubbing());
    const QImage quick = show(second);
    const quint64 quickRebuilds = f.viewer.annotationCacheRebuilds();
    QCOMPARE(quickRebuilds, rebuilds + 1);
    f.viewer.setScrubbing(false);
    const QImage full = f.viewer.grab().toImage();
    QCOMPARE(f.viewer.annotationCacheRebuilds(), quickRebuilds + 1);
    QVERIFY(quick != firstImage && full != firstImage);
    // Full detail matches a plain render of the same drawing.
    f.viewer.forgetRecentDrawings();
    f.viewer.setAnnotationFrame({});
    QCOMPARE(show(second), full);
}

void TestAnnotationViewer::liveInkShowsAcrossTheWholePicture_data()
{
    QTest::addColumn<int>("tool");
    QTest::newRow("pen") << int(AnnotationTool::Pen);
    QTest::newRow("pencil") << int(AnnotationTool::Pencil);
    QTest::newRow("brush") << int(AnnotationTool::Brush);
    QTest::newRow("marker") << int(AnnotationTool::Marker);
    QTest::newRow("stamp") << int(AnnotationTool::Stamp);
}

/// On a scaled display the stroke being drawn used to stop partway across the
/// viewer (halfway at 200%) and appear only once the pen lifted. CTest runs
/// this suite at 200% as well (tst_annotationviewer_hidpi), where it matters.
void TestAnnotationViewer::liveInkShowsAcrossTheWholePicture()
{
    QFETCH(int, tool);
    annotation::BrushTip tip;
    tip.id = QStringLiteral("live-ink-tip");
    tip.mask = QImage(16, 16, QImage::Format_Grayscale8);
    tip.mask.fill(255);
    tip.spacing = 0.1;
    annotation::BrushTipRegistry::instance().add(tip);

    Fixture f;
    annotation::AnnotationToolSettings settings;
    settings.tool = AnnotationTool(tool);
    settings.color = Qt::red;
    settings.sizePixels = 8;
    settings.usePressure = false;
    settings.brushTipId = tip.id;
    f.viewer.setAnnotationTool(settings);
    f.viewer.setAnnotateMode(true);
    auto pen = makeStylus(QPointingDevice::PointerType::Pen);

    // Corner to corner, and still down: only live ink is on show.
    QVERIFY(sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, f.at(0.05, 0.05), 1.0));
    for (int i = 1; i <= 90; ++i)
        QVERIFY(sendTablet(&f.viewer, pen.get(), QEvent::TabletMove, f.at(0.05 + 0.01 * i, 0.05 + 0.01 * i), 1.0));
    QVERIFY(f.viewer.isDrawing());
    const QImage shown = f.viewer.grab().toImage();
    const qreal dpr = shown.devicePixelRatio();
    for (int percent = 10; percent <= 90; percent += 10) {
        const QPoint spot = (QPointF(f.at(percent / 100.0, percent / 100.0)) * dpr).toPoint();
        QVERIFY2(qRed(shown.pixel(spot)) > 60, qPrintable(QStringLiteral("no live ink at %1%").arg(percent)));
    }
}

/// Pen samples arrive faster than a heavy brush can be repainted. They must
/// share repaints, or the ink falls further behind the pen the longer the
/// stroke -- and the last of them must still reach the screen on its own.
void TestAnnotationViewer::fastPenSamplesShareRepaints()
{
    struct PaintCounter : QObject {
        int paints = 0;
        bool eventFilter(QObject*, QEvent* event) override
        {
            if (event->type() == QEvent::Paint) ++paints;
            return false;
        }
    } counter;
    Fixture f;
    f.viewer.setAnnotateMode(true);
    auto pen = makeStylus(QPointingDevice::PointerType::Pen);
    QVERIFY(sendTablet(&f.viewer, pen.get(), QEvent::TabletPress, f.at(0.1, 0.5), 0.5));
    QCoreApplication::processEvents();
    f.viewer.installEventFilter(&counter);

    QElapsedTimer clock;
    clock.start();
    constexpr int kSamples = 400;
    for (int i = 1; i <= kSamples; ++i) {
        sendTablet(&f.viewer, pen.get(), QEvent::TabletMove, f.at(0.1 + 0.8 * i / kSamples, 0.5), 0.5);
        QCoreApplication::processEvents();
    }
    // At most one per pacing interval, plus the first; a slow machine gets more time.
    const int allowed = int(clock.elapsed() / 5) + 3;
    QVERIFY2(counter.paints <= allowed,
             qPrintable(QStringLiteral("%1 repaints, %2 allowed").arg(counter.paints).arg(allowed)));
    QVERIFY(counter.paints > 0);

    // One more pair with no event after it: the second is held back, then painted.
    QTest::qWait(60);
    sendTablet(&f.viewer, pen.get(), QEvent::TabletMove, f.at(0.92, 0.5), 0.5);
    QCoreApplication::processEvents();
    const int before = counter.paints;
    sendTablet(&f.viewer, pen.get(), QEvent::TabletMove, f.at(0.95, 0.5), 0.5);
    QTRY_VERIFY(counter.paints > before);
}

QTEST_MAIN(TestAnnotationViewer)
#include "tst_annotationviewer.moc"
