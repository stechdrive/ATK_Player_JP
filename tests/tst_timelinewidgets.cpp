#include "timeline/TimelineModel.h"
#include "timeline/Timecode.h"
#include "ui/TimelineRangeSlider.h"
#include "ui/TimelineWidget.h"
#include "ui/FrameNumberInput.h"
#include "ui/MainWindow.h"
#include "ui/StatusInfoBar.h"
#include "api/ApiServer.h"

#include <QApplication>
#include <QMouseEvent>
#include <QSignalSpy>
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
using atk::ui::TimelineRangeSlider;
using atk::ui::TimelineWidget;
using atk::ui::FrameNumberInput;
using atk::ui::MainWindow;

class TestTimelineWidgets : public QObject {
    Q_OBJECT
private slots:
    void directFrameNumberInput();
    void timeRulerLabelsAreRoundAndDistinct();
    void sliderTracksModelBothWays();
    void sliderHandlesAndBodyEditViewport();
    void frameMappingIsExactAtReviewZoom();
    void bookmarkMarkerAndSnapStayAligned();
    void rationalRatesKeepIntegerFrameDisplay();
    void numericFieldsTrackEveryReviewRangeInput();
    void sliderDoubleClickFitsWithoutMovingPlayhead();
    void stoppedHandleResizeCentresButBodyPanDoesNot();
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

void TestTimelineWidgets::sliderTracksModelBothWays()
{
    TimelineModel model;
    model.setFrameCount(1000);
    TimelineRangeSlider slider;
    slider.resize(1000, 24);
    slider.setModel(&model);
    QCOMPARE(slider.selectionRect().left(), slider.positionForSourceFrame(0));
    QCOMPARE(slider.selectionRect().right(), slider.positionForSourceFrame(999));
    QCOMPARE(slider.sourceFrameAtPosition(slider.positionForSourceFrame(0)), qint64(0));
    QCOMPARE(slider.sourceFrameAtPosition(slider.positionForSourceFrame(999)), qint64(999));

    model.setViewportRange(200, 299);
    QCOMPARE(slider.selectionRect().left(), slider.positionForSourceFrame(200));
    QCOMPARE(slider.selectionRect().right(), slider.positionForSourceFrame(299));
}

void TestTimelineWidgets::sliderHandlesAndBodyEditViewport()
{
    TimelineModel model;
    model.setFrameCount(1000);
    TimelineRangeSlider slider;
    slider.resize(1000, 24);
    slider.setModel(&model);
    model.setViewportRange(200, 399);

    QPoint left(slider.selectionRect().left(), slider.selectionRect().center().y());
    QTest::mousePress(&slider, Qt::LeftButton, {}, left);
    QTest::mouseMove(&slider, left + QPoint(90, 0));
    QTest::mouseRelease(&slider, Qt::LeftButton, {}, left + QPoint(90, 0));
    QVERIFY(model.viewport().startFrame() > 200);
    QCOMPARE(model.viewport().endFrame(), qint64(399));

    model.setViewportRange(200, 399);
    QPoint right(slider.selectionRect().right(), slider.selectionRect().center().y());
    QTest::mousePress(&slider, Qt::LeftButton, {}, right);
    QTest::mouseMove(&slider, right - QPoint(90, 0));
    QTest::mouseRelease(&slider, Qt::LeftButton, {}, right - QPoint(90, 0));
    QCOMPARE(model.viewport().startFrame(), qint64(200));
    QVERIFY(model.viewport().endFrame() < 399);

    // Handles stop at the ten-frame minimum and never cross.
    model.setViewportRange(200, 399);
    left = QPoint(slider.selectionRect().left(), slider.selectionRect().center().y());
    QTest::mousePress(&slider, Qt::LeftButton, {}, left);
    QTest::mouseMove(&slider, QPoint(slider.selectionRect().right() + 200, left.y()));
    QTest::mouseRelease(&slider, Qt::LeftButton, {}, QPoint(slider.selectionRect().right() + 200, left.y()));
    QCOMPARE(model.viewport().visibleFrameCount(), qint64(10));
    QVERIFY(model.viewport().startFrame() < model.viewport().endFrame());

    model.setViewportRange(200, 399);
    const qint64 span = model.viewport().visibleFrameCount();
    QPoint body = slider.selectionRect().center();
    QTest::mousePress(&slider, Qt::LeftButton, {}, body);
    QTest::mouseMove(&slider, body + QPoint(90, 0));
    QTest::mouseRelease(&slider, Qt::LeftButton, {}, body + QPoint(90, 0));
    QVERIFY(model.viewport().startFrame() > 200);
    QCOMPARE(model.viewport().visibleFrameCount(), span);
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

void TestTimelineWidgets::numericFieldsTrackEveryReviewRangeInput()
{
    const auto textFitsWithPadding = [](const QSpinBox* field, int maximum) {
        constexpr int minimumTextPadding = 20;
        return field->width() >= QFontMetrics(field->font()).horizontalAdvance(
            QString::number(maximum)) + minimumTextPadding;
    };
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    atk::ui::MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    auto* slider = window.findChild<TimelineRangeSlider*>(QStringLiteral("TimelineReviewRangeSlider"));
    auto* start = window.findChild<QSpinBox*>(QStringLiteral("ReviewRangeStartFrame"));
    auto* end = window.findChild<QSpinBox*>(QStringLiteral("ReviewRangeEndFrame"));
    auto* statusFrame = window.findChild<QLabel*>(QStringLiteral("StatusFrameValue"));
    QVERIFY(slider && start && end && statusFrame);
    TimelineModel* model = slider->model();
    QCOMPARE(start->buttonSymbols(), QAbstractSpinBox::NoButtons);
    QCOMPARE(end->buttonSymbols(), QAbstractSpinBox::NoButtons);
    QCOMPARE(start->height(), 26);
    QCOMPARE(end->height(), 26);
    QCOMPARE(start->value(), 1);
    QCOMPARE(end->value(), 100);

    model->setViewportRange(19, 29);
    QCOMPARE(start->value(), 20);
    QCOMPARE(end->value(), 30);
    start->setValue(15);
    QCOMPARE(model->viewport().startFrame(), qint64(14));
    end->setValue(40);
    QCOMPARE(model->viewport().endFrame(), qint64(39));

    model->zoomViewport(2.0, 25);
    QCOMPARE(start->value(), int(model->viewport().startFrame() + 1));
    QCOMPARE(end->value(), int(model->viewport().endFrame() + 1));
    model->panViewport(5);
    QCOMPARE(start->value(), int(model->viewport().startFrame() + 1));
    QCOMPARE(end->value(), int(model->viewport().endFrame() + 1));
    QVERIFY(end->value() - start->value() + 1 >= 10);

    model->setViewportRange(44, 74);
    model->setCurrentFrame(44);
    QCOMPARE(start->value(), 45);
    QCOMPARE(end->value(), 75);
    QCOMPARE(statusFrame->text(), QStringLiteral("45 / 100"));

    const int shortRangeWidth = start->width();
    model->setFrameCount(122268);
    QVERIFY(textFitsWithPadding(start, 122268));
    QVERIFY(textFitsWithPadding(end, 122268));
    QVERIFY(start->width() >= shortRangeWidth);
    QCOMPARE(start->width(), end->width());
    const int largeRangeWidth = start->width();
    QCOMPARE(end->maximum(), 122268);
    model->setViewportRange(110706, 122267);
    QCOMPARE(start->value(), 110707);
    QCOMPARE(end->value(), 122268);

    start->setValue(110708);
    QCOMPARE(model->viewport().startFrame(), qint64(110707));
    QVERIFY(model->viewport().startFrame() < model->viewport().endFrame());
    end->setValue(122267);
    QCOMPARE(model->viewport().endFrame(), qint64(122266));
    QVERIFY(model->viewport().startFrame() < model->viewport().endFrame());

    model->setFrameCount(160);
    QVERIFY(textFitsWithPadding(start, 160));
    QVERIFY(textFitsWithPadding(end, 160));
    QVERIFY(start->width() < largeRangeWidth);
    QVERIFY(end->width() < largeRangeWidth);
    QCOMPARE(end->maximum(), 160);
}

void TestTimelineWidgets::sliderDoubleClickFitsWithoutMovingPlayhead()
{
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    atk::ui::MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    auto* slider = window.findChild<TimelineRangeSlider*>(QStringLiteral("TimelineReviewRangeSlider"));
    auto* start = window.findChild<QSpinBox*>(QStringLiteral("ReviewRangeStartFrame"));
    auto* end = window.findChild<QSpinBox*>(QStringLiteral("ReviewRangeEndFrame"));
    QVERIFY(slider && start && end);
    slider->resize(900, 24);
    TimelineModel* model = slider->model();
    model->setCurrentFrame(42);
    model->setViewportRange(20, 40);
    const qsizetype bookmarkCount = model->bookmarks().size();
    QSignalSpy playhead(model, &TimelineModel::currentFrameChanged);
    QTest::mouseDClick(slider, Qt::LeftButton, {}, slider->selectionRect().center());
    QCOMPARE(model->viewport().startFrame(), qint64(0));
    QCOMPARE(model->viewport().endFrame(), qint64(99));
    QCOMPARE(start->value(), 1);
    QCOMPARE(end->value(), 100);
    QCOMPARE(model->currentFrame(), qint64(42));
    QCOMPARE(playhead.count(), 0);
    QCOMPARE(model->bookmarks().size(), bookmarkCount);

    model->setViewportRange(20, 40);
    QTest::mouseDClick(slider, Qt::LeftButton, {},
                      QPoint(slider->positionForSourceFrame(80), slider->selectionRect().center().y()));
    QCOMPARE(model->viewport().startFrame(), qint64(0));
    QCOMPARE(model->viewport().endFrame(), qint64(99));

    model->setViewportRange(20, 40);
    QTest::mouseDClick(start, Qt::LeftButton, {}, start->rect().center());
    QCOMPARE(model->viewport().startFrame(), qint64(20));
    QCOMPARE(model->viewport().endFrame(), qint64(40));
}

void TestTimelineWidgets::stoppedHandleResizeCentresButBodyPanDoesNot()
{
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    atk::ui::MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    auto* slider = window.findChild<TimelineRangeSlider*>(QStringLiteral("TimelineReviewRangeSlider"));
    auto* startField = window.findChild<QSpinBox*>(QStringLiteral("ReviewRangeStartFrame"));
    auto* endField = window.findChild<QSpinBox*>(QStringLiteral("ReviewRangeEndFrame"));
    QVERIFY(slider && startField && endField);
    slider->resize(1000, 24);
    TimelineModel* model = slider->model();
    model->setFrameCount(400);

    model->setViewportRange(100, 148);
    model->setCurrentFrame(300);
    QPoint left(slider->selectionRect().left(), slider->selectionRect().center().y());
    const QPoint newLeft(slider->positionForSourceFrame(138), left.y());
    QTest::mousePress(slider, Qt::LeftButton, {}, left);
    QTest::mouseMove(slider, newLeft);
    QTest::mouseRelease(slider, Qt::LeftButton, {}, newLeft);
    QCOMPARE(model->viewport().startFrame(), qint64(138));
    QCOMPARE(model->viewport().endFrame(), qint64(148));
    QCOMPARE(model->currentFrame(), qint64(143));

    model->setViewportRange(138, 200);
    model->setCurrentFrame(300);
    QPoint right(slider->selectionRect().right(), slider->selectionRect().center().y());
    const QPoint newRight(slider->positionForSourceFrame(148), right.y());
    QTest::mousePress(slider, Qt::LeftButton, {}, right);
    QTest::mouseMove(slider, newRight);
    QTest::mouseRelease(slider, Qt::LeftButton, {}, newRight);
    QCOMPARE(model->viewport().startFrame(), qint64(138));
    QCOMPARE(model->viewport().endFrame(), qint64(148));
    QCOMPARE(model->currentFrame(), qint64(143));
    QCOMPARE(slider->positionForSourceFrame(model->currentFrame()),
             slider->selectionRect().center().x());

    startField->setValue(100);
    endField->setValue(120);
    QCOMPARE(model->currentFrame(), qint64(109)); // visible frame 110

    model->setViewportRange(99, 119);
    model->setCurrentFrame(109);
    const qint64 oldFrame = model->currentFrame();
    const QPoint body = slider->selectionRect().center();
    const int delta = slider->positionForSourceFrame(300)
                    - slider->positionForSourceFrame(99);
    QTest::mousePress(slider, Qt::LeftButton, {}, body);
    QTest::mouseMove(slider, body + QPoint(delta, 0));
    QTest::mouseRelease(slider, Qt::LeftButton, {}, body + QPoint(delta, 0));
    QCOMPARE(model->viewport().startFrame(), qint64(300));
    QCOMPARE(model->viewport().endFrame(), qint64(320));
    QCOMPARE(model->currentFrame(), oldFrame);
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
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    atk::ui::MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    auto* widget = window.findChild<TimelineWidget*>(QStringLiteral("TimelineWidget"));
    auto* status = window.findChild<QLabel*>(QStringLiteral("StatusFrameValue"));
    QVERIFY(widget && status);
    TimelineModel* model = widget->model();
    model->setFrameCount(264);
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
    QCOMPARE(model->currentFrame(), qint64(50));
    QCOMPARE(widget->displayedFrame(), qint64(50));
    QCOMPARE(status->text(), QStringLiteral("51 / 264"));
    QCOMPARE(widget->positionForFrame(widget->displayedFrame()), widget->positionForFrame(50));

    window.playbackController()->stepForward();
    QCOMPARE(model->currentFrame(), qint64(51));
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
