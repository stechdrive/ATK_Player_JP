#include "StillFixture.h"
#include "timeline/TimelineModel.h"
#include "timeline/Timecode.h"
#include "ui/TimelineWidget.h"
#include "ui/FrameNumberInput.h"
#include "ui/MainWindow.h"
#include "ui/StatusInfoBar.h"
#include "api/ApiServer.h"

#include <QApplication>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QScrollBar>
#include <QToolButton>
#include <QLabel>
#include <QJsonObject>
#include <QLineEdit>
#include <QAbstractSpinBox>
#include <QFontMetrics>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>

#include <cstdlib>

using atk::media::FrameRate;
using atk::timeline::Bookmark;
using atk::timeline::TimelineModel;
using atk::ui::TimelineWidget;
using atk::ui::FrameNumberInput;
using atk::ui::MainWindow;

class TestTimelineWidgets : public QObject {
    Q_OBJECT
private slots:
    void directFrameNumberInput();
    void timeRulerLabelsAreRoundAndDistinct();
    void scrollBarOnlyAppearsWhenZoomed();
    void draggingScrollBarOnlyPans();
    void frameMappingIsExactAtReviewZoom();
    void bookmarkMarkerAndSnapStayAligned();
    void rationalRatesKeepIntegerFrameDisplay();
    void scrollBarDoubleClickFitsWithoutMovingPlayhead();
    void movingPlayheadRevealsOffscreenFrames();
    void statusUsesOneBasedFramesAndZeroOriginTimecode();
    void transientStatusMessagesKeepOneLineOfSpace();
    void releasedScrubFollowsSubsequentAuthoritativeNavigation();
    void activeAndFinalScrubPresentationRemainResponsive();
    void scrubShowsFrameNumberAbovePlayhead();
    void holdSpansStayVisibleWhenZoomedIn();
    void refusedGroupDropKeepsTheOriginalSelection();
};

void TestTimelineWidgets::timeRulerLabelsAreRoundAndDistinct()
{
    using atk::ui::TimelineWidget;
    // A 6-second clip across 1200 px used to read "0:00 0:00 0:01 0:01...":
    // labels went every 96 px and were cut to whole seconds.
    QCOMPARE(TimelineWidget::timeRulerStepSeconds(200.0), int64_t(1));
    QCOMPARE(TimelineWidget::timeRulerStepSeconds(60.0), int64_t(2));
    QCOMPARE(TimelineWidget::timeRulerStepSeconds(20.0), int64_t(5));
    QCOMPARE(TimelineWidget::timeRulerStepSeconds(1.0), int64_t(120)); // 2 min
    QCOMPARE(TimelineWidget::timeRulerStepSeconds(0.05), int64_t(1800));
    QVERIFY(TimelineWidget::timeRulerStepSeconds(0.0001) * 0.0001 >= 80.0);
    for (double pps = 0.01; pps < 5000.0; pps *= 1.37) {
        const int64_t step = TimelineWidget::timeRulerStepSeconds(pps);
        QVERIFY(step >= 1);
        QVERIFY(double(step) * pps >= 80.0 || step == 1); // never crowded
    }
}

void TestTimelineWidgets::directFrameNumberInput()
{
    const auto textFitsWithPadding = [](const QSpinBox* field, int maximum) {
        constexpr int minimumTextPadding = 20;
        return field->width() >= QFontMetrics(field->font()).horizontalAdvance(
            QString::number(maximum)) + minimumTextPadding;
    };
    FrameNumberInput input;
    auto* field = input.findChild<QSpinBox*>(QStringLiteral("CurrentFrameNumber"));
    auto* editor = field ? field->findChild<QLineEdit*>() : nullptr;
    QVERIFY(field && editor);
    QVERIFY(!field->isEnabled());
    QCOMPARE(field->buttonSymbols(), QAbstractSpinBox::NoButtons);
    QCOMPARE(input.visibleFrame(), 1);

    input.setFrameCount(160);
    QCOMPARE(input.maximumVisibleFrame(), 160);
    QVERIFY(!field->isEnabled());
    input.setMediaAvailable(true);
    QVERIFY(field->isEnabled());

    input.setCurrentFrame(0);
    QCOMPARE(input.visibleFrame(), 1);
    input.setCurrentFrame(1);
    QCOMPARE(input.visibleFrame(), 2);
    input.setCurrentFrame(159);
    QCOMPARE(input.visibleFrame(), 160);

    const int shortRangeWidth = field->width();
    input.setFrameCount(3229);
    QCOMPARE(input.maximumVisibleFrame(), 3229);
    QVERIFY(textFitsWithPadding(field, 3229));
    QVERIFY(field->width() >= shortRangeWidth);
    input.setCurrentFrame(3228);
    QCOMPARE(input.visibleFrame(), 3229);

    const int mediumRangeWidth = field->width();
    input.setFrameCount(12000);
    QCOMPARE(input.maximumVisibleFrame(), 12000);
    QVERIFY(textFitsWithPadding(field, 12000));
    QVERIFY(field->width() >= mediumRangeWidth);

    input.setFrameCount(160);
    QCOMPARE(field->width(), shortRangeWidth);
    input.setCurrentFrame(159);

    input.show();
    QCoreApplication::processEvents();
    input.activateWindow();
    QSignalSpy seeks(&input, &FrameNumberInput::seekFrameRequested);
    editor->setFocus();
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("121"));
    QTest::keyClick(editor, Qt::Key_Return);
    QTRY_COMPARE(seeks.count(), 1);
    QCOMPARE(seeks.takeFirst().at(0).toLongLong(), qint64(120));
    QTRY_VERIFY(!editor->hasFocus());
    QTest::qWait(1);

    editor->setFocus();
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("999"));
    QTest::keyClick(editor, Qt::Key_Return);
    QTRY_COMPARE(seeks.count(), 1);
    const auto constrainedFrame = seeks.takeFirst().at(0).toLongLong();
    QVERIFY(constrainedFrame >= 0);
    QVERIFY(constrainedFrame < 160);
    QTRY_VERIFY(!editor->hasFocus());
    QTest::qWait(1);

    input.setFrameCount(36);
    QCOMPARE(input.maximumVisibleFrame(), 36);
    QCOMPARE(input.visibleFrame(), 36);

    editor->setFocus();
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("12"));
    QTest::keyClick(editor, Qt::Key_Escape);
    QCOMPARE(seeks.count(), 0);
    QCOMPARE(input.visibleFrame(), 36);

    input.setMediaAvailable(false);
    QVERIFY(!field->isEnabled());
    input.setFrameCount(0);
    QCOMPARE(input.maximumVisibleFrame(), 1);

    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    auto* integratedTimeline = window.findChild<TimelineWidget*>(QStringLiteral("TimelineWidget"));
    auto* integratedField = window.findChild<QSpinBox*>(QStringLiteral("CurrentFrameNumber"));
    QVERIFY(integratedTimeline && integratedField);
    integratedTimeline->model()->setFrameCount(48);
    integratedTimeline->model()->setCurrentFrame(35);
    QCOMPARE(integratedField->maximum(), 48);
    QCOMPARE(integratedField->value(), 36);
    QVERIFY(!integratedField->isEnabled()); // Placeholder/no-media state is never seekable.
}

void TestTimelineWidgets::scrollBarOnlyAppearsWhenZoomed()
{
    TimelineModel model;
    TimelineWidget ruler;
    ruler.setModel(&model);
    ruler.resize(1000, ruler.sizeHint().height());
    ruler.show();
    auto* bar = ruler.findChild<QScrollBar*>(QStringLiteral("TimelineScrollBar"));
    QVERIFY(bar);
    QCOMPARE(bar->orientation(), Qt::Horizontal);
    QVERIFY(!bar->isVisible());
    model.setFrameCount(9);
    ruler.zoomIn();
    QVERIFY(!bar->isVisible());
    model.setFrameCount(1000);
    QVERIFY(!bar->isVisible());
    const QSize size = ruler.sizeHint();
    model.setViewportRange(200, 299);
    QTRY_VERIFY(bar->isVisible());
    QCOMPARE(ruler.sizeHint(), size);
    QCOMPARE(bar->minimum(), 0);
    QCOMPARE(bar->maximum(), 900);
    QCOMPARE(bar->pageStep(), 100);
    QCOMPARE(bar->value(), 200);
    bar->setValue(900);
    QCOMPARE(model.viewport().startFrame(), qint64(900));
    QCOMPARE(model.viewport().endFrame(), model.lastFrame());
    model.panViewport(-100);
    QCOMPARE(bar->value(), 800);
    model.zoomViewport(0.1, 855);
    QVERIFY(!bar->isVisible());
    QCOMPARE(bar->maximum(), 0);
    ruler.zoomIn();
    QVERIFY(bar->isVisible());

    // Very long image sequences exceed the integer range of QScrollBar.
    model.setFrameCount(5000000000LL);
    model.setViewportRange(100, 199);
    bar->setValue(bar->maximum());
    QCOMPARE(model.viewport().endFrame(), model.lastFrame());
    QCOMPARE(model.viewport().visibleFrameCount(), 100);
    bar->setValue(0);
    QCOMPARE(model.viewport().startFrame(), 0);
    model.setFrameCount(0);
    QVERIFY(!bar->isVisible());
}

void TestTimelineWidgets::draggingScrollBarOnlyPans()
{
    TimelineModel model;
    model.setFrameCount(1000);
    model.setCurrentFrame(120);
    model.setPlaybackRange({90, 150, true});
    TimelineWidget ruler;
    ruler.setModel(&model);
    ruler.resize(1000, ruler.sizeHint().height());
    ruler.show();
    auto* bar = ruler.findChild<QScrollBar*>();
    QVERIFY(bar);
    model.setViewportRange(400, 599);
    QTRY_VERIFY(bar->isVisible() && bar->width() > 600);

    QSignalSpy range(&model, &TimelineModel::playbackRangeChanged);
    QSignalSpy playhead(&model, &TimelineModel::currentFrameChanged);
    const QPoint from = bar->rect().center();
    const QPoint to = from + QPoint(140, 0);
    QTest::mousePress(bar, Qt::LeftButton, {}, from);
    QVERIFY(bar->isSliderDown());
    QTest::mouseMove(bar, to);
    QTest::mouseRelease(bar, Qt::LeftButton, {}, to);
    QVERIFY(model.viewport().startFrame() > 400);
    QCOMPARE(model.viewport().visibleFrameCount(), qint64(200));
    QCOMPARE(model.effectiveStartFrame(), qint64(90));
    QCOMPARE(model.effectiveEndFrame(), qint64(150));
    QCOMPARE(range.size(), 0);
    QCOMPARE(playhead.size(), 0);

    // Scrolling ahead during playback stays put. Once the playhead catches
    // up, the ruler follows it onto the next page.
    const auto start = model.viewport().startFrame();
    model.setCurrentFrame(121);
    QCOMPARE(model.viewport().startFrame(), start);
    model.setCurrentFrame(start + 199);
    model.setCurrentFrame(start + 200);
    QVERIFY(model.viewport().contains(start + 200));
    bar->setValue(0);
    ruler.followAuthoritativeFrame();
    model.setCurrentFrame(start + 201);
    QVERIFY(model.viewport().contains(start + 201));
}

void TestTimelineWidgets::frameMappingIsExactAtReviewZoom()
{
    TimelineModel model;
    model.setFrameCount(1000);
    model.setViewportRange(100, 119);
    TimelineWidget widget;
    widget.resize(1000, 110);
    widget.setModel(&model);
    for (qint64 frame = 100; frame <= 119; ++frame)
        QCOMPARE(widget.frameAtPosition(widget.positionForFrame(frame)), frame);
    QCOMPARE(widget.positionForFrame(100), 52);
    QCOMPARE(widget.positionForFrame(119), widget.width() - 53);
}

void TestTimelineWidgets::bookmarkMarkerAndSnapStayAligned()
{
    TimelineModel model;
    model.setFrameCount(101);
    Bookmark bookmark;
    bookmark.frame = 50;
    model.addBookmark(bookmark);
    TimelineWidget widget;
    widget.resize(1000, 110);
    widget.setModel(&model);
    const int markerX = widget.positionForFrame(50);
    QCOMPARE(widget.frameAtPosition(markerX), qint64(50));

    QSignalSpy preview(&widget, &TimelineWidget::scrubPreviewRequested);
    QTest::mouseClick(&widget, Qt::LeftButton, {}, QPoint(markerX + 7, 80));
    QVERIFY(!preview.isEmpty());
    QCOMPARE(preview.last().at(0).toLongLong(), qint64(50));

    widget.setBookmarkSnapEnabled(false);
    preview.clear();
    QTest::mouseClick(&widget, Qt::LeftButton, {}, QPoint(markerX + 7, 80));
    QVERIFY(!preview.isEmpty());
    QVERIFY(preview.last().at(0).toLongLong() != qint64(50));
}

void TestTimelineWidgets::rationalRatesKeepIntegerFrameDisplay()
{
    for (const FrameRate rate : {FrameRate{24000, 1001}, FrameRate{30000, 1001}, FrameRate{60000, 1001}}) {
        TimelineModel model;
        model.setFrameRate(rate);
        model.setFrameCount(200);
        model.setViewportRange(100, 119);
        TimelineWidget widget;
        widget.resize(1000, 110);
        widget.setModel(&model);
        QCOMPARE(widget.frameAtPosition(widget.positionForFrame(107)), qint64(107));
        QCOMPARE(model.mediaTimeForFrame(107), static_cast<qint64>(
            static_cast<long double>(107) * 1'000'000.0L * rate.denominator / rate.numerator));
    }
}

void TestTimelineWidgets::scrollBarDoubleClickFitsWithoutMovingPlayhead()
{
    atk::test::StillFixture clip;
    QVERIFY(clip.prepare(100));
    MainWindow window(clip.settings);
    window.openMediaFile(clip.path);
    QTRY_VERIFY(window.playbackController()->currentVideoFrame().isValid());
    auto* ruler = window.findChild<TimelineWidget*>();
    QVERIFY(ruler);
    auto* bar = ruler->findChild<QScrollBar*>();
    QVERIFY(bar);
    QVERIFY(!window.findChild<QWidget*>(QStringLiteral("TimelineReviewRangeBar")));
    QVERIFY(!window.findChild<QSpinBox*>(QStringLiteral("ReviewRangeStartFrame")));
    QVERIFY(!window.findChild<QSpinBox*>(QStringLiteral("ReviewRangeEndFrame")));
    auto* model = ruler->model();
    QCOMPARE(model->frameCount(), qint64(100));
    model->setCurrentFrame(88);
    model->setPlaybackRange({10, 16, true});
    model->setViewportRange(20, 40);
    QVERIFY(!bar->isHidden());
    QVERIFY(window.inOutToggle()->isChecked());
    QTest::mouseDClick(bar, Qt::LeftButton, {}, bar->rect().center());
    QVERIFY(bar->isHidden());
    QCOMPARE(model->viewport().visibleFrameCount(), qint64(100));
    QCOMPARE(model->currentFrame(), qint64(88));
    QCOMPARE(model->effectiveStartFrame(), qint64(10));
    QCOMPARE(model->effectiveEndFrame(), qint64(16));
    QVERIFY(window.inOutToggle()->isChecked());
}

void TestTimelineWidgets::movingPlayheadRevealsOffscreenFrames()
{
    TimelineModel model;
    model.setFrameCount(400);
    TimelineWidget ruler;
    ruler.setModel(&model);
    model.setViewportRange(100, 119);
    model.setCurrentFrame(119);
    QCOMPARE(model.viewport().startFrame(), qint64(100));
    model.setCurrentFrame(120);
    QVERIFY(model.viewport().contains(120));
    QCOMPARE(model.viewport().visibleFrameCount(), qint64(20));
    model.setCurrentFrame(0);
    QCOMPARE(model.viewport().startFrame(), qint64(0));
    model.setCurrentFrame(399);
    QCOMPARE(model.viewport().endFrame(), qint64(399));
    QCOMPARE(model.viewport().visibleFrameCount(), qint64(20));
    QCOMPARE(model.effectiveStartFrame(), qint64(0));
    QCOMPARE(model.effectiveEndFrame(), qint64(399));
}

void TestTimelineWidgets::statusUsesOneBasedFramesAndZeroOriginTimecode()
{
    TimelineModel model;
    model.setFrameRate(FrameRate{24, 1});
    atk::ui::StatusInfoBar status;
    status.setModel(&model);

    auto* frame = status.findChild<QLabel*>(QStringLiteral("StatusFrameValue"));
    auto* timecode = status.findChild<QLabel*>(QStringLiteral("StatusTimecodeValue"));
    QVERIFY(frame && timecode);

    QCOMPARE(frame->text(), QStringLiteral("0 / 0"));
    model.setFrameCount(305);
    QCOMPARE(frame->text(), QStringLiteral("1 / 305"));
    QCOMPARE(timecode->text(), QStringLiteral("00:00:00:00"));

    model.setCurrentFrame(44);
    QCOMPARE(model.currentFrame(), qint64(44));
    QCOMPARE(frame->text(), QStringLiteral("45 / 305"));
    QCOMPARE(timecode->text(), QStringLiteral("00:00:01:20"));

    model.setCurrentFrame(304);
    QCOMPARE(frame->text(), QStringLiteral("305 / 305"));
    QCOMPARE(timecode->text(), QStringLiteral("00:00:12:16"));

    model.reset();
    QCOMPARE(frame->text(), QStringLiteral("0 / 0"));
    QCOMPARE(timecode->text(), atk::timeline::timecode::placeholder());
}

void TestTimelineWidgets::transientStatusMessagesKeepOneLineOfSpace()
{
    atk::ui::StatusInfoBar status;
    auto* message = status.findChild<QLabel*>(QStringLiteral("StatusMessage"));
    QVERIFY(message);
    status.setStyleSheet(QStringLiteral("QLabel[atkRole=\"statusValue\"] { font-family: Consolas; }"));
    status.ensurePolished();
    for (bool readout : {true, false}) {
        status.setReadoutVisible(readout);
        const int height = status.sizeHint().height();
        const int minimum = status.minimumSizeHint().height();
        QVERIFY(message->sizeHint().height() >= message->fontMetrics().size(
            Qt::TextSingleLine, QStringLiteral("再生中")).height());
        for (const auto& text : {QStringLiteral("再生中"), QStringLiteral("Playing"),
                                 QStringLiteral("一時停止中"), QStringLiteral("Line 1\nLine 2"), QString()}) {
            status.setMessage(text);
            QCOMPARE(message->text(), text);
            QCOMPARE(message->toolTip(), text);
            QCOMPARE(status.sizeHint().height(), height);
            QCOMPARE(status.minimumSizeHint().height(), minimum);
        }
    }
}

void TestTimelineWidgets::releasedScrubFollowsSubsequentAuthoritativeNavigation()
{
    atk::test::StillFixture clip;
    QVERIFY(clip.prepare(264));
    MainWindow window(clip.settings);
    window.openMediaFile(clip.path);
    QTRY_VERIFY(window.playbackController()->currentVideoFrame().isValid());
    auto* widget = window.findChild<TimelineWidget*>(QStringLiteral("TimelineWidget"));
    auto* status = window.findChild<QLabel*>(QStringLiteral("StatusFrameValue"));
    QVERIFY(widget && status);
    TimelineModel* model = widget->model();
    QCOMPARE(model->frameCount(), qint64(264));
    model->fitViewport();
    widget->resize(1000, 130);

    const QPoint scrubPoint(widget->positionForFrame(13), widget->height() - 18);
    QTest::mousePress(widget, Qt::LeftButton, Qt::NoModifier, scrubPoint);
    QTest::mouseRelease(widget, Qt::LeftButton, Qt::NoModifier, scrubPoint);
    QCOMPARE(widget->displayedFrame(), qint64(13));

    const auto response = window.apiServer()->handleRequest(QJsonObject{
        {QStringLiteral("command"), QStringLiteral("seek_frame")},
        {QStringLiteral("params"), QJsonObject{{QStringLiteral("frame"), 50}}}});
    QVERIFY(response.ok);
    QTRY_COMPARE(model->currentFrame(), qint64(50));
    QCOMPARE(widget->displayedFrame(), qint64(50));
    QCOMPARE(status->text(), QStringLiteral("51 / 264"));
    QCOMPARE(widget->positionForFrame(widget->displayedFrame()), widget->positionForFrame(50));

    window.playbackController()->stepForward();
    QTRY_COMPARE(model->currentFrame(), qint64(51));
    QCOMPARE(widget->displayedFrame(), qint64(51));
}

void TestTimelineWidgets::activeAndFinalScrubPresentationRemainResponsive()
{
    TimelineModel model;
    model.setFrameCount(100);
    TimelineWidget widget;
    widget.resize(1000, 130);
    widget.setModel(&model);

    const QPoint target(widget.positionForFrame(40), widget.height() - 18);
    QTest::mousePress(&widget, Qt::LeftButton, Qt::NoModifier,
                      QPoint(widget.positionForFrame(10), target.y()));
    QTest::mouseMove(&widget, target);
    QCOMPARE(model.currentFrame(), qint64(0));
    QCOMPARE(widget.displayedFrame(), qint64(40));

    QTest::mouseRelease(&widget, Qt::LeftButton, Qt::NoModifier, target);
    model.setCurrentFrame(20);
    QCOMPARE(widget.displayedFrame(), qint64(40));
    model.setCurrentFrame(40);
    QCOMPARE(widget.displayedFrame(), qint64(40));

    model.setCurrentFrame(50);
    QCOMPARE(widget.displayedFrame(), qint64(50));
}

void TestTimelineWidgets::scrubShowsFrameNumberAbovePlayhead()
{
    TimelineModel model;
    model.setFrameCount(100);
    TimelineWidget widget;
    widget.resize(1000, 130);
    widget.setModel(&model);
    // Always shown over the playhead, outlined until a drag fills it.
    QCOMPARE(widget.scrubFrameLabelText(), QStringLiteral("1"));
    QVERIFY(!widget.scrubFrameLabelRect().isEmpty());
    QVERIFY(!widget.scrubFrameLabelHighlighted());

    const int y = widget.height() - 18;
    QTest::mousePress(&widget, Qt::LeftButton, Qt::NoModifier,
                      QPoint(widget.positionForFrame(10), y));
    QTest::mouseMove(&widget, QPoint(widget.positionForFrame(44), y));
    // One-based like the FRAME field, and following the pointer, not the decoder.
    QCOMPARE(widget.scrubFrameLabelText(), QStringLiteral("45"));
    QVERIFY(widget.scrubFrameLabelHighlighted());
    const QRect badge = widget.scrubFrameLabelRect();
    QVERIFY(!badge.isEmpty());
    QVERIFY(std::abs(badge.center().x() - widget.positionForFrame(44)) <= 1);
    QVERIFY(badge.bottom() < y);
    QVERIFY(widget.rect().contains(badge));

    // Clamped inside the widget at the ends of the ruler.
    QTest::mouseMove(&widget, QPoint(widget.positionForFrame(99), y));
    QCOMPARE(widget.scrubFrameLabelText(), QStringLiteral("100"));
    QVERIFY(widget.rect().contains(widget.scrubFrameLabelRect()));

    QTest::mouseRelease(&widget, Qt::LeftButton, Qt::NoModifier,
                        QPoint(widget.positionForFrame(99), y));
    QVERIFY(!widget.scrubFrameLabelHighlighted());
    QVERIFY(!widget.scrubFrameLabelRect().isEmpty());

    // Gone with no media.
    model.setFrameCount(0);
    QVERIFY(widget.scrubFrameLabelRect().isEmpty());
}

void TestTimelineWidgets::holdSpansStayVisibleWhenZoomedIn()
{
    TimelineModel model;
    model.setFrameCount(100);
    TimelineWidget widget;
    widget.resize(1000, 130);
    widget.setModel(&model);
    // A marker finds the line under the track, where the hold bars sit.
    widget.setAnnotatedFrames({45});
    int trackBottom = -1;
    for (int y = 0; y < widget.height() && trackBottom < 0; ++y)
        if (widget.annotatedFrameAtPosition(QPoint(widget.positionForFrame(45), y)) == 45) trackBottom = y;
    QVERIFY(trackBottom >= 0);

    // A held drawing from 10 to 90, viewed zoomed in to 40-60: both ends are
    // off screen, and the bar still crosses the view.
    widget.setHoldSpans({{10, 90}});
    model.setViewportRange(40, 60);
    // grab() is in device pixels; sample the middle of the 2 px bar.
    const auto sample = [&] {
        const QImage image = widget.grab().toImage();
        const qreal dpr = image.devicePixelRatio();
        return image.pixelColor(qRound((widget.positionForFrame(55) + 0.5) * dpr), qRound((trackBottom + 2) * dpr));
    };
    const QColor bar = sample();
    QVERIFY2(bar.red() > bar.green() + 40, qPrintable(bar.name()));
    // Nothing is drawn where nothing is held.
    widget.setHoldSpans({});
    const QColor empty = sample();
    QVERIFY2(empty.red() <= empty.green() + 40, qPrintable(empty.name()));
}

void TestTimelineWidgets::refusedGroupDropKeepsTheOriginalSelection()
{
    TimelineModel model;
    model.setFrameCount(100);
    TimelineWidget widget;
    widget.resize(1000, 130);
    widget.setModel(&model);
    widget.setAnnotatedFrames({10, 20, 30});
    widget.setSelectedMarkerFrames({10, 20});
    QCOMPARE(widget.selectedMarkerFrames(), QVector<int64_t>({10, 20}));
    const auto range = widget.markerSelectionRange();

    // The owner refuses the move (a frame limit, say): frames stay put.
    QSignalSpy drops(&widget, &TimelineWidget::annotatedFramesDropped);
    connect(&widget, &TimelineWidget::annotatedFramesDropped, &widget, [&] { widget.revertGroupDrop(); });
    const int y = widget.height() - 14; // the marker row, just under the track
    const QPoint start(widget.positionForFrame(15), y);
    QTest::mousePress(&widget, Qt::LeftButton, {}, start);
    for (int i = 1; i <= 4; ++i) {
        const QPoint p(widget.positionForFrame(15 + 5 * i), y);
        QMouseEvent move(QEvent::MouseMove, p, widget.mapToGlobal(p), Qt::NoButton, Qt::LeftButton, {});
        QApplication::sendEvent(&widget, &move);
    }
    QCOMPARE(widget.groupDragOffset(), int64_t(20));
    QTest::mouseRelease(&widget, Qt::LeftButton, {}, QPoint(widget.positionForFrame(35), y));
    QCOMPARE(drops.size(), 1);

    // Frame 30, where the group would have landed, is not picked up.
    QCOMPARE(widget.selectedMarkerFrames(), QVector<int64_t>({10, 20}));
    QCOMPARE(widget.markerSelectionRange(), range);
}

QTEST_MAIN(TestTimelineWidgets)
#include "tst_timelinewidgets.moc"
