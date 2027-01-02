#include "core/commands/CommandDefinitions.h"
#include "media/MediaSource.h"
#include "playback/CompareSession.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "timeline/TimelineModel.h"
#include "ui/ApplicationSettings.h"
#include "ui/ComparisonCompositeWidget.h"
#include "ui/DisplayColor.h"
#include "ui/MainWindow.h"
#include <QScrollBar>
#include "ui/TimelineWidget.h"
#include "ui/VideoFullscreenWindow.h"
#include "ui/ViewerWidget.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDockWidget>
#include <QEnterEvent>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QScreen>
#include <QSignalSpy>
#include <QSlider>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTimerEvent>
#include <QToolButton>
#include <QWheelEvent>
#include <QWindow>

using atk::commands::CommandId;
using atk::playback::PlayerState;

namespace {

QString fixturePath()
{
    return QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_sync_10s.mkv");
}

QString writeProject(QTemporaryDir& directory, int count)
{
    atk::project::Project project;
    project.setName(QStringLiteral("Video fullscreen test"));
    for (int i = 0; i < count; ++i) {
        project.addSource(std::make_shared<atk::media::MediaSource>(fixturePath()));
        project.mutableEntries().last().displayName = QStringLiteral("Source %1").arg(i + 1);
    }
    project.setActiveIndex(0);
    const QString path = directory.filePath(QStringLiteral("fullscreen.atkproj"));
    return atk::project::ProjectSerializer::save(project, path).ok ? path : QString();
}

QAction* command(atk::ui::MainWindow& window, const char* key)
{
    return window.findChild<QAction*>(QString::fromLatin1(key));
}

void doubleClickPicture(QWidget* surface, QPoint at = {})
{
    if (at.isNull()) at = surface->rect().center();
    QTest::mouseClick(surface, Qt::LeftButton, {}, at);
    QTest::mouseDClick(surface, Qt::LeftButton, {}, at);
    QTest::mouseRelease(surface, Qt::LeftButton, {}, at);
}

} // namespace

class TestVideoFullscreen : public QObject {
    Q_OBJECT

private slots:
    void commandDefinitionAndNoMediaState();
    void precisionStartsEnabledAfterTemporaryOverride();
    void enterExitPreservesPausedStateFrameSourceAndTransform();
    void repeatedDoubleClicksAndSeeksDuringPlayback();
    void pauseAndStepReturnToThePresentedPicture();
    void shortcutAndEscapeSynchronizeAction();
    void reviewCurveShortcutsFollowTheClipInWindowAndFullscreen();
    void mouseControlsSurviveFullscreenAndComparison();
    void shiftWheelControlsVolume();
    void mouseMovementRestoresIdleCursor();
    void reusedHostFollowsClickThenReturnsToViewerScreen();
    void playingPlaylistTransitionRemainsFullscreen();
    void loopAndLayoutRemainUnchanged();
    void shutdownWhileFullscreenIsSafe();
    void comparisonModesEnterAndExitWithoutPlaybackMutation();
    void cinemaModeWidensThePictureInTheWindow();
};

void TestVideoFullscreen::precisionStartsEnabledAfterTemporaryOverride()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString settingsPath = directory.filePath(QStringLiteral("settings.ini"));
    {
        atk::ui::MainWindow window(settingsPath);
        auto* precision = command(window, "view.precisionDither");
        QVERIFY(precision && precision->isChecked());
        precision->trigger();
        QVERIFY(!window.viewerA()->precisionDither());
        QVERIFY(!window.viewerB()->precisionDither());
        window.close();
    }
    atk::ui::MainWindow reopened(settingsPath);
    QVERIFY(command(reopened, "view.precisionDither")->isChecked());
    QVERIFY(reopened.viewerA()->precisionDither());
    QVERIFY(reopened.viewerB()->precisionDither());
}

void TestVideoFullscreen::commandDefinitionAndNoMediaState()
{
    const auto* application = atk::commands::find(CommandId::ToggleFullScreen);
    const auto* video = atk::commands::find(CommandId::ToggleVideoFullScreen);
    QVERIFY(application && video);
    QCOMPARE(QString::fromLatin1(application->defaultShortcut), QStringLiteral("F11"));
    QCOMPARE(QString::fromLatin1(video->key), QStringLiteral("view.toggleVideoFullScreen"));
    QCOMPARE(QString::fromLatin1(video->defaultShortcut), QStringLiteral("Ctrl+Shift+F"));
    QVERIFY(!atk::commands::find(CommandId::TimelineZoomFit)->defaultShortcut);
    QCOMPARE(QString::fromLatin1(atk::commands::find(CommandId::ZoomFit)->defaultShortcut),
             QStringLiteral("Ctrl+0"));
    QCOMPARE(QString::fromLatin1(atk::commands::find(CommandId::ZoomActualSize)->defaultShortcut),
             QStringLiteral("Ctrl+1"));

    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QAction* action = command(window, "view.toggleVideoFullScreen");
    QVERIFY(action);
    QVERIFY(!action->isEnabled());
    action->trigger();
    QVERIFY(!window.isVideoFullScreen());
    QVERIFY(!action->isChecked());
}

void TestVideoFullscreen::enterExitPreservesPausedStateFrameSourceAndTransform()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    window.playbackController()->seekFrame(50);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), qint64(50), 5000);
    auto* viewer = window.findChild<atk::ui::ViewerWidget*>();
    viewer->showActualSize();
    viewer->zoomIn();
    const auto before = viewer->transform();
    const int source = window.project()->activeIndex();
    const PlayerState state = window.playbackController()->state();

    window.enterVideoFullScreen();
    QTRY_VERIFY(window.isVideoFullScreen());
    QVERIFY(viewer->transform().isFit());
    QCOMPARE(window.playbackController()->state(), state);
    QCOMPARE(window.playbackController()->currentFrame(), qint64(50));
    QCOMPARE(window.project()->activeIndex(), source);

    window.exitVideoFullScreen();
    QVERIFY(!window.isVideoFullScreen());
    QCOMPARE(window.playbackController()->state(), state);
    QCOMPARE(window.playbackController()->currentFrame(), qint64(50));
    QCOMPARE(window.project()->activeIndex(), source);
    QCOMPARE(viewer->transform().mode(), before.mode());
    QCOMPARE(viewer->transform().scale(), before.scale());
    QCOMPARE(viewer->transform().pan(), before.pan());
}

void TestVideoFullscreen::repeatedDoubleClicksAndSeeksDuringPlayback()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    auto* viewer = window.viewerA();
    auto* player = window.playbackController();
    player->setMuted(true);
    player->setFrameStepAudioEnabled(false);
    player->setAudioScrubEnabled(false);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.openProjectFile(writeProject(directory, 1)));
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    // A native central widget is the sibling the playback surface must clear
    // when the viewer comes back from its detached fullscreen host.
    window.centralWidget()->setAttribute(Qt::WA_NativeWindow);
    player->play();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->displayedFrameIndex() >= 4, 5000);

    for (const qint64 target : {86, 21, 145}) {
        doubleClickPicture(viewer);
        QTRY_VERIFY(window.isVideoFullScreen());
        QVERIFY(QTest::qWaitForWindowExposed(viewer->window()));
        const auto before = viewer->displayedFrameIndex();
        QTRY_VERIFY_WITH_TIMEOUT(viewer->displayedFrameIndex() > before, 2000);
        doubleClickPicture(viewer);
        QCOMPARE(viewer->window(), &window);
        QVERIFY(player->isPlaying());
        QSignalSpy frames(player, &atk::playback::PlaybackController::frameChanged);
        player->seekFrame(target);
        QTRY_VERIFY_WITH_TIMEOUT(!frames.isEmpty(), 5000);
        QCOMPARE(frames.first().first().value<atk::media::VideoFrame>().frameIndex, target);
        QTRY_VERIFY_WITH_TIMEOUT(player->isPlaying() && viewer->displayedFrameIndex() >= target + 3, 5000);
    }

    player->pause();
    player->seekFrame(42);
    QTRY_COMPARE_WITH_TIMEOUT(viewer->displayedFrameIndex(), qint64(42), 5000);
    player->stepForward();
    QTRY_COMPARE_WITH_TIMEOUT(viewer->displayedFrameIndex(), qint64(43), 5000);
}

void TestVideoFullscreen::pauseAndStepReturnToThePresentedPicture()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    auto* viewer = window.viewerA();
    auto* player = window.playbackController();
    player->setMuted(true);
    player->setFrameStepAudioEnabled(false);
    QVERIFY(window.openProjectFile(writeProject(directory, 1)));
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    window.enterVideoFullScreen();
    QTRY_VERIFY(window.isVideoFullScreen());
    QSignalSpy preparations(viewer, &atk::ui::ViewerWidget::framePreparationRequested);
    player->play();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->displayedFrameIndex() >= 8, 5000);
    QVERIFY(player->isPlaying());
    const auto frame = player->currentVideoFrame();
    const auto picture = viewer->grab().toImage();
    QVERIFY(!picture.isNull());
    // A grab paints its own copy and can pass even if the window under
    // the playback surface still contains an earlier frame.
    struct PausePaint final : QObject {
        qint64 frame = -1;
        bool eventFilter(QObject* watched, QEvent* event) override
        {
            if (event->type() == QEvent::Paint)
                frame = static_cast<atk::ui::ViewerWidget*>(watched)->displayedFrameIndex();
            return false;
        }
    } paint;
    viewer->installEventFilter(&paint);
    player->pause();
    viewer->removeEventFilter(&paint);
    if (!preparations.isEmpty()) QCOMPARE(paint.frame, frame.frameIndex);
    QCOMPARE(viewer->displayedFrameIndex(), frame.frameIndex);
    QCOMPARE(player->currentVideoFrame().ptsTicks, frame.ptsTicks);
    QCOMPARE(viewer->grab().toImage(), picture);
    player->stepForward();
    QTRY_COMPARE_WITH_TIMEOUT(viewer->displayedFrameIndex(), frame.frameIndex + 1, 5000);
    player->stepBackward();
    QTRY_COMPARE_WITH_TIMEOUT(viewer->displayedFrameIndex(), frame.frameIndex, 5000);
    QCOMPARE(player->currentVideoFrame().ptsTicks, frame.ptsTicks);
    QCOMPARE(player->currentVideoFrame().image, frame.image);
    QCOMPARE(viewer->grab().toImage(), picture);
    window.exitVideoFullScreen();
    QCOMPARE(viewer->displayedFrameIndex(), frame.frameIndex);
    QVERIFY(!player->isPlaying());
}

void TestVideoFullscreen::shortcutAndEscapeSynchronizeAction()
{
    QTemporaryDir directory;
    const QString settingsPath = directory.filePath(QStringLiteral("settings.ini"));
    {
        atk::ui::ApplicationSettings settings(settingsPath);
        QVERIFY(settings.setShortcutOverride(QStringLiteral("view.toggleVideoFullScreen"),
                                             QStringLiteral("Ctrl+Alt+V")));
        settings.sync();
    }
    atk::ui::MainWindow window(settingsPath);
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 1)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QAction* action = command(window, "view.toggleVideoFullScreen");
    QVERIFY(action->isEnabled());
    QCOMPARE(action->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+V")));
    QTest::keySequence(&window, QKeySequence(QStringLiteral("Ctrl+Alt+V")));
    QTRY_VERIFY(window.isVideoFullScreen());
    QVERIFY(action->isChecked());
    auto* fullscreen = window.findChild<atk::ui::VideoFullscreenWindow*>();
    QVERIFY(fullscreen);
    auto* precision = command(window, "view.precisionDither");
    QVERIFY(precision && precision->isCheckable() && precision->isChecked());
    QVERIFY(window.viewerA()->precisionDither());
    QVERIFY(window.viewerB()->precisionDither());
    QVERIFY(!precision->autoRepeat());
    const auto index = window.playbackController()->currentFrame();
    const auto zoom = window.viewerA()->transform().zoomRatio();
    QTest::keyClick(fullscreen, Qt::Key_F8);
    QTRY_VERIFY(!precision->isChecked());
    QVERIFY(!window.viewerA()->precisionDither());
    QVERIFY(!window.viewerB()->precisionDither());
    QCOMPARE(window.playbackController()->currentFrame(), index);
    QCOMPARE(window.viewerA()->transform().zoomRatio(), zoom);
    QTest::keyClick(fullscreen, Qt::Key_F8);
    QTRY_VERIFY(precision->isChecked());
    QVERIFY(window.viewerA()->precisionDither());
    QVERIFY(window.viewerB()->precisionDither());
    QVERIFY(window.isVideoFullScreen());
    QTest::keyClick(fullscreen, Qt::Key_Escape);
    QTRY_VERIFY(!window.isVideoFullScreen());
    QVERIFY(!action->isChecked());
}

void TestVideoFullscreen::reviewCurveShortcutsFollowTheClipInWindowAndFullscreen()
{
    using atk::media::ReviewCurve;
    using atk::media::VideoCurvePolicy;
    if (!atk::platform::hasDisplayProfiles) QSKIP("Monitor colour management unavailable");

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    auto* toggle = command(window, "view.toggleReviewCurve");
    auto* reset = command(window, "view.resetReviewCurve");
    auto* precision = command(window, "view.precisionDither");
    auto* color = window.findChild<atk::ui::DisplayColor*>();
    QVERIFY(toggle && reset && precision && color && color->enabled());
    QVERIFY(!toggle->isCheckable() && !toggle->autoRepeat());
    QVERIFY(!reset->isCheckable() && !reset->autoRepeat());
    QCOMPARE(toggle->shortcut(), QKeySequence(QStringLiteral("F9")));
    QCOMPARE(reset->shortcut(), QKeySequence(QStringLiteral("Shift+F9")));
    QCOMPARE(color->defaultCurve(), VideoCurvePolicy::SRgb);

    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    auto* player = window.playbackController();
    auto* viewer = window.viewerA();
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    player->seekFrame(50);
    QTRY_COMPARE_WITH_TIMEOUT(viewer->displayedFrameIndex(), qint64(50), 5000);
    const auto active = window.project()->entries().at(0).source;
    const auto other = window.project()->entries().at(1).source;
    const auto signal = player->currentVideoFrame().reviewSignal;
    const auto imageKey = player->currentVideoFrame().image.cacheKey();
    const bool modified = window.project()->isModified();

    for (bool fullscreen : {false, true}) {
        if (fullscreen) {
            // Reverse the default and F8 state to catch hard-coded toggles.
            auto* gamma = command(window, "DefaultVideoGamma24");
            QVERIFY(gamma);
            gamma->trigger();
            QTest::keyClick(viewer, Qt::Key_F8);
            QTRY_VERIFY(!precision->isChecked());
            window.enterVideoFullScreen();
            QTRY_VERIFY(window.isVideoFullScreen());
        }
        QWidget* host = viewer->window();
        QVERIFY(QTest::qWaitForWindowExposed(host));
        const auto fallback = fullscreen ? ReviewCurve::Gamma24 : ReviewCurve::SRgb;
        const auto opposite = fullscreen ? ReviewCurve::SRgb : ReviewCurve::Gamma24;
        QCOMPARE(active->reviewCurve(), ReviewCurve::Default);
        QCOMPARE(color->curveFor(signal, false), fallback);
        QTest::keyClick(host, Qt::Key_F9);
        QTRY_COMPARE(active->reviewCurve(), opposite);
        QCOMPARE(color->curveFor(signal, false), opposite);
        QCOMPARE(other->reviewCurve(), ReviewCurve::Default);
        QTest::keyClick(host, Qt::Key_F9);
        QTRY_COMPARE(active->reviewCurve(), ReviewCurve::Default);
        QCOMPARE(color->curveFor(signal, false), fallback);
        QTest::keyClick(host, Qt::Key_F9);
        QTRY_COMPARE(active->reviewCurve(), opposite);
        QTest::keyClick(host, Qt::Key_F9, Qt::ShiftModifier);
        QTRY_COMPARE(active->reviewCurve(), ReviewCurve::Default);
        // A second reset must leave the clip following its default.
        QTest::keyClick(host, Qt::Key_F9, Qt::ShiftModifier);
        QCOMPARE(active->reviewCurve(), ReviewCurve::Default);
        QCOMPARE(color->curveFor(signal, false), fallback);
        QCOMPARE(precision->isChecked(), !fullscreen);
        QCOMPARE(viewer->precisionDither(), !fullscreen);
        QCOMPARE(window.isVideoFullScreen(), fullscreen);
        QCOMPARE(viewer->displayedFrameIndex(), qint64(50));
        QCOMPARE(player->currentVideoFrame().image.cacheKey(), imageKey);
        QCOMPARE(window.project()->isModified(), modified);
    }
}

void TestVideoFullscreen::playingPlaylistTransitionRemainsFullscreen()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    window.enterVideoFullScreen();
    command(window, "playback.lastFrame")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 1, 10000);
    QTRY_VERIFY(window.isVideoFullScreen());
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 10000);
}

void TestVideoFullscreen::mouseControlsSurviveFullscreenAndComparison()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* viewer = window.viewerA();
    auto* player = window.playbackController();
    auto* toggle = command(window, "view.toggleVideoFullScreen");
    QSignalSpy transport(command(window, "playback.playPause"), &QAction::triggered);
    doubleClickPicture(viewer);
    QTest::mouseClick(viewer, Qt::MiddleButton);
    QVERIFY(!window.isVideoFullScreen());
    QCOMPARE(transport.size(), 0);
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    QTRY_VERIFY_WITH_TIMEOUT(viewer->displayedFrameIndex() >= 0, 10000);
    viewer->zoomIn();
    const auto transform = viewer->transform();
    const auto frame = viewer->displayedFrameIndex();
    doubleClickPicture(viewer);
    QTRY_VERIFY(window.isVideoFullScreen());
    QVERIFY(toggle->isChecked());
    QCOMPARE(viewer->displayedFrameIndex(), frame);
    QCOMPARE(transport.size(), 0);
    QTest::mouseClick(viewer, Qt::MiddleButton);
    QTRY_VERIFY(player->isPlaying());
    doubleClickPicture(viewer);
    QTRY_VERIFY(!window.isVideoFullScreen());
    QVERIFY(player->isPlaying());
    QVERIFY(!toggle->isChecked());
    QCOMPARE(viewer->transform().scale(), transform.scale());
    QCOMPARE(transport.size(), 1);
    QTest::mouseClick(viewer, Qt::MiddleButton);
    QCOMPARE(player->state(), PlayerState::Paused);
    QCOMPARE(transport.size(), 2);
    command(window, "view.zoomFit")->trigger();
    QVERIFY(viewer->transform().isFit());

    // A drag on a fitted image cannot shift the picture, but it still
    // must not start playback. Drawing mode owns both mouse gestures.
    const QPoint center = viewer->rect().center();
    const QPoint edge = center + QPoint(QApplication::startDragDistance() + 4, 0);
    QTest::mousePress(viewer, Qt::MiddleButton, {}, center);
    QTest::mouseMove(viewer, edge);
    QTest::mouseRelease(viewer, Qt::MiddleButton, {}, center);
    command(window, "draw.annotateMode")->trigger();
    QVERIFY(viewer->annotateMode());
    QTest::mouseClick(viewer, Qt::MiddleButton);
    doubleClickPicture(viewer);
    QCOMPARE(transport.size(), 2);
    QVERIFY(!window.isVideoFullScreen());
    QCOMPARE(player->state(), PlayerState::Paused);
    command(window, "draw.annotateMode")->trigger();
    QVERIFY(!viewer->annotateMode());

    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.isComparisonActive());
    auto* b = window.viewerB();
    QTRY_VERIFY_WITH_TIMEOUT(b->displayedFrameIndex() >= 0, 10000);
    doubleClickPicture(b);
    QTRY_VERIFY(window.isVideoFullScreen());
    QTest::mouseClick(b, Qt::MiddleButton);
    QTRY_VERIFY(player->isPlaying());
    QTest::mouseClick(viewer, Qt::MiddleButton);
    QCOMPARE(player->state(), PlayerState::Paused);
    doubleClickPicture(viewer);
    QTRY_VERIFY(!window.isVideoFullScreen());
    QCOMPARE(transport.size(), 4);

    command(window, "view.compareWipe")->trigger();
    auto* composite = window.comparisonComposite();
    QTRY_VERIFY(composite->isVisible());
    const int split = composite->wipePosition();
    doubleClickPicture(composite, QPoint(composite->width() / 3, composite->height() / 2));
    QTRY_VERIFY(window.isVideoFullScreen());
    QCOMPARE(composite->wipePosition(), split);
    QCOMPARE(window.compareSession()->wipePosition(), split);
    QTest::mouseClick(composite, Qt::MiddleButton);
    QTRY_VERIFY(player->isPlaying());
    QTest::mouseClick(composite, Qt::MiddleButton);
    QCOMPARE(player->state(), PlayerState::Paused);
    doubleClickPicture(composite);
    QTRY_VERIFY(!window.isVideoFullScreen());
    QCOMPARE(transport.size(), 6);
    QVERIFY(window.isComparisonActive());
}

void TestVideoFullscreen::shiftWheelControlsVolume()
{
    QTemporaryDir directory;
    const auto file = directory.filePath(QStringLiteral("settings.ini"));
    atk::ui::ApplicationSettings settings(file);
    settings.setVolume(0.5);
    settings.setMuted(true);
    settings.sync();
    atk::ui::MainWindow window(file);
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    auto* viewer = window.viewerA();
    auto* player = window.playbackController();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->displayedFrameIndex() >= 0, 10000);
    auto* button = window.findChild<QToolButton*>(QStringLiteral("TransportVolumeButton"));
    QVERIFY(button && button->menu());
    auto* popup = button->menu()->findChild<QSlider*>();
    auto* menu = window.menuBar()->findChild<QSlider*>();
    QVERIFY(popup && menu && menu != popup);

    const auto wheel = [](QWidget* target, int angle, Qt::KeyboardModifiers mods = Qt::ShiftModifier) {
        const QPoint pos = target->rect().center();
        QWheelEvent event(pos, target->mapToGlobal(pos), {}, {0, angle},
                          Qt::NoButton, mods, Qt::NoScrollPhase, false);
        QApplication::sendEvent(target, &event);
        QVERIFY(event.isAccepted());
    };
    const auto check = [&](int percent) {
        QCOMPARE(qRound(player->volume() * 100), percent);
        QCOMPARE(menu->value(), percent);
        QCOMPARE(popup->value(), percent);
        QCOMPARE(qRound(settings.volume() * 100), percent);
        QVERIFY(player->isMuted());
    };
    const auto zoom = viewer->transform().zoomRatio();
    const auto state = player->state();
    QVERIFY(!player->isPlaying());
    QSignalSpy notice(viewer->volumeControl(), &atk::ui::ViewerVolume::noticeChanged);
    wheel(viewer, 120);
    check(55);
    QCOMPARE(notice.size(), 1);
    wheel(viewer, -240);
    check(45);
    QCOMPARE(viewer->transform().zoomRatio(), zoom);
    QCOMPARE(player->state(), state);
    QCOMPARE(notice.size(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(notice.size(), 3, 2500); // The last level disappears even on a still frame.
    wheel(viewer, 120, Qt::NoModifier);
    QVERIFY(viewer->transform().zoomRatio() > zoom);
    check(45);
    wheel(viewer, 2400);
    check(100);
    const auto shown = notice.size();
    auto* mute = command(window, "audio.toggleMute");
    QVERIFY(mute);
    mute->trigger();
    QVERIFY(!player->isMuted());
    QCOMPARE(notice.size(), shown + 1); // Clear the old "muted" indicator.
    mute->trigger();
    wheel(viewer, -3000);
    check(0);
    menu->setValue(37);
    check(37);
    popup->setValue(54);
    check(54);
    command(window, "audio.volumeDown")->trigger();
    check(44);
    command(window, "audio.volumeUp")->trigger();
    check(54);

    // Shift-wheel pans the timeline, including over its scroll bar.
    auto* ruler = window.findChild<atk::ui::TimelineWidget*>();
    auto* bar = window.findChild<QScrollBar*>(QStringLiteral("TimelineScrollBar"));
    QVERIFY(ruler && bar && ruler->model());
    auto* model = ruler->model();
    model->setViewportRange(20, 119);
    wheel(ruler, 120);
    QCOMPARE(model->viewport().startFrame(), 10);
    wheel(bar, -120);
    QCOMPARE(model->viewport().startFrame(), 20);
    check(54);
    model->fitViewport();

    window.enterVideoFullScreen();
    QTRY_VERIFY(window.isVideoFullScreen());
    const auto fit = viewer->transform().zoomRatio();
    wheel(viewer, 120);
    check(59);
    QCOMPARE(viewer->transform().zoomRatio(), fit);
    window.exitVideoFullScreen();
    command(window, "view.toggleComparison")->trigger();
    auto* other = window.viewerB();
    QTRY_VERIFY_WITH_TIMEOUT(other->displayedFrameIndex() >= 0, 10000);
    wheel(other, -120);
    check(54);
    command(window, "view.compareWipe")->trigger();
    auto* composite = window.comparisonComposite();
    QTRY_VERIFY(composite->isVisible());
    window.enterVideoFullScreen();
    QTRY_VERIFY(window.isVideoFullScreen());
    const auto compositeZoom = composite->transform().zoomRatio();
    wheel(composite, 120);
    check(59);
    QCOMPARE(composite->transform().zoomRatio(), compositeZoom);
    window.exitVideoFullScreen();
    settings.sync();
    atk::ui::ApplicationSettings reopened(file);
    QCOMPARE(reopened.volume(), 0.59);
}

void TestVideoFullscreen::mouseMovementRestoresIdleCursor()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    auto* a = window.viewerA();
    auto* b = window.viewerB();
    QTRY_VERIFY_WITH_TIMEOUT(a->displayedFrameIndex() >= 0, 10000);
    const bool trackingA = a->hasMouseTracking();
    const bool trackingB = b->hasMouseTracking();

    window.enterVideoFullScreen();
    auto* host = window.findChild<atk::ui::VideoFullscreenWindow*>();
    QVERIFY(host && QTest::qWaitForWindowExposed(host));
    auto* idle = host->findChild<QTimer*>(QString(), Qt::FindDirectChildrenOnly);
    QVERIFY(idle);
    auto expireCursor = [&](QWidget* viewer) {
        QCOMPARE(viewer->window(), host);
        QVERIFY(idle->isActive());
        QCOMPARE(idle->interval(), 2500);
        // Expire the actual single-shot timer without waiting 2.5 s per cycle.
        QTimerEvent timeout(idle->timerId());
        QApplication::sendEvent(idle, &timeout);
        QCOMPARE(viewer->cursor().shape(), Qt::BlankCursor);
        QVERIFY(!idle->isActive());
    };
    auto checkMovement = [&](QWidget* viewer, int offset) {
        expireCursor(viewer);
        // Go through the window so Qt applies buttonless mouse tracking rules.
        const QPoint point = viewer->mapTo(host, viewer->rect().center() + QPoint(offset, 0));
        QTest::mouseMove(host->windowHandle(), point);
        QCOMPARE(viewer->cursor().shape(), Qt::ArrowCursor);
        QVERIFY(idle->isActive());
    };
    checkMovement(a, -20);
    expireCursor(a);
    const QPoint center = a->rect().center();
    QEnterEvent enter(center, a->mapTo(host, center), a->mapToGlobal(center));
    QApplication::sendEvent(a, &enter);
    QCOMPARE(a->cursor().shape(), Qt::ArrowCursor);
    QVERIFY(idle->isActive());

    command(window, "draw.annotateMode")->trigger();
    QVERIFY(a->annotateMode());
    command(window, "draw.annotateMode")->trigger();
    QVERIFY(!a->annotateMode());
    checkMovement(a, 20);
    window.exitVideoFullScreen();
    QVERIFY(!idle->isActive());
    QCOMPARE(a->hasMouseTracking(), trackingA);

    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(b->displayedFrameIndex() >= 0, 10000);
    window.enterVideoFullScreen();
    QVERIFY(QTest::qWaitForWindowExposed(host));
    checkMovement(a, 0);
    checkMovement(b, 0);
    window.exitVideoFullScreen();
    QCOMPARE(a->hasMouseTracking(), trackingA);
    QCOMPARE(b->hasMouseTracking(), trackingB);
}

void TestVideoFullscreen::reusedHostFollowsClickThenReturnsToViewerScreen()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    auto* viewer = window.viewerA();
    QTRY_VERIFY_WITH_TIMEOUT(viewer->displayedFrameIndex() >= 0, 10000);
    const auto frame = viewer->displayedFrameIndex();
    auto* toggle = command(window, "view.toggleVideoFullScreen");
    QVERIFY(toggle);
    auto* home = QGuiApplication::screenAt(viewer->mapToGlobal(viewer->rect().center()));
    QVERIFY(home);
    auto checkScreen = [&](QScreen* expected) {
        QTRY_VERIFY(window.isVideoFullScreen());
        auto* host = window.findChild<atk::ui::VideoFullscreenWindow*>();
        QVERIFY(host && host->windowHandle());
        QTRY_VERIFY(host->isFullScreen());
        QTRY_COMPARE(host->windowHandle()->screen(), expected);
        // A native host can still be on the previous monitor even when
        // QWindow::screen() reports the newly requested screen.
        QTRY_COMPARE(host->windowHandle()->geometry(), expected->geometry());
        QTRY_COMPARE(viewer->geometry(), host->rect());
        QCOMPARE(viewer->transform().viewportSize(), QSizeF(host->size()));
        QCOMPARE(viewer->transform().zoomRatio(),
                 viewer->transform().scale() * host->devicePixelRatioF());
        QCOMPARE(viewer->displayedFrameIndex(), frame);
        QVERIFY(toggle->isChecked());
        window.exitVideoFullScreen();
        QVERIFY(!toggle->isChecked());
        QCOMPARE(viewer->window(), &window);
    };

    doubleClickPicture(viewer);
    checkScreen(home);
    for (auto* screen : home->virtualSiblings()) {
        // Model a click in the part of a spanning viewer on another display
        // without moving the system pointer or rearranging the desktop.
        QMouseEvent event(QEvent::MouseButtonDblClick, viewer->rect().center(),
                          screen->geometry().center(), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(viewer, &event);
        checkScreen(screen);
        toggle->trigger();
        checkScreen(home);
    }
}

void TestVideoFullscreen::loopAndLayoutRemainUnchanged()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 1)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    const QByteArray geometry = window.saveGeometry();
    const QByteArray layout = window.saveState();
    const bool modified = window.project()->isModified();
    window.playbackController()->setLoopEnabled(true);
    window.enterVideoFullScreen();
    QVERIFY(window.isVideoFullScreen());
    QVERIFY(window.playbackController()->isLoopEnabled());
    window.exitVideoFullScreen();
    QCOMPARE(window.saveGeometry(), geometry);
    QCOMPARE(window.saveState(), layout);
    QCOMPARE(window.project()->isModified(), modified);
}

void TestVideoFullscreen::shutdownWhileFullscreenIsSafe()
{
    QTemporaryDir directory;
    auto* window = new atk::ui::MainWindow(directory.filePath(QStringLiteral("settings.ini")));
    window->show();
    QVERIFY(window->openProjectFile(writeProject(directory, 1)));
    QTRY_COMPARE_WITH_TIMEOUT(window->playbackController()->state(), PlayerState::Ready, 10000);
    window->enterVideoFullScreen();
    QVERIFY(window->isVideoFullScreen());
    delete window;
}

void TestVideoFullscreen::comparisonModesEnterAndExitWithoutPlaybackMutation()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    auto* view = window.findChild<QComboBox*>(QStringLiteral("CompareViewMode"));
    QVERIFY(view);
    for (auto mode : {atk::playback::CompareLayout::SideBySide,
                      atk::playback::CompareLayout::Stacked,
                      atk::playback::CompareLayout::Wipe,
                      atk::playback::CompareLayout::Blend,
                      atk::playback::CompareLayout::Difference}) {
        view->setCurrentIndex(view->findData(static_cast<int>(mode)));
        const qint64 frame = window.playbackController()->currentFrame();
        const PlayerState state = window.playbackController()->state();
        window.enterVideoFullScreen();
        QTRY_VERIFY(window.isVideoFullScreen());
        QCOMPARE(window.compareSession()->layout(), mode);
        QCOMPARE(window.playbackController()->state(), state);
        QCOMPARE(window.playbackController()->currentFrame(), frame);
        window.exitVideoFullScreen();
        QVERIFY(!window.isVideoFullScreen());
        QVERIFY(window.isComparisonActive());
        QCOMPARE(window.compareSession()->layout(), mode);
    }
}

QTEST_MAIN(TestVideoFullscreen)
void TestVideoFullscreen::cinemaModeWidensThePictureInTheWindow()
{
    QCOMPARE(QString::fromLatin1(atk::commands::find(CommandId::ToggleCinemaMode)->defaultShortcut),
             QStringLiteral("C"));
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.resize(1400, 900);
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory, 1)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);

    auto* playlist = window.findChild<QDockWidget*>(QStringLiteral("SourcesDock"));
    auto* bar = window.findChild<QScrollBar*>(QStringLiteral("TimelineScrollBar"));
    auto* timeline = window.findChild<atk::ui::TimelineWidget*>(QStringLiteral("TimelineWidget"));
    auto* viewer = window.findChild<atk::ui::ViewerWidget*>();
    QAction* action = command(window, "view.toggleCinemaMode");
    QVERIFY(playlist && bar && timeline && viewer && action);
    QVERIFY(action->isCheckable());
    QTRY_VERIFY(playlist->isVisible());
    QVERIFY(!bar->isVisible());
    timeline->zoomIn();
    QVERIFY(bar->isVisible());
    QVERIFY(window.setInButton()->isVisible());
    const int timelineHeight = timeline->sizeHint().height();
    QTRY_VERIFY(viewer->width() > 0);
    const QSize viewerBefore = viewer->size();

    action->trigger();
    QVERIFY(window.isCinemaMode());
    QVERIFY(!window.isFullScreen());
    QVERIFY(!window.isVideoFullScreen());
    QVERIFY(!playlist->isVisible());
    QVERIFY(bar->isVisible());
    QVERIFY(window.setInButton()->isVisible());
    timeline->fitEntire();
    QVERIFY(!bar->isVisible());
    timeline->zoomIn();
    QVERIFY(timeline->isCompact());
    QVERIFY(timeline->sizeHint().height() < timelineHeight);
    QTRY_VERIFY(viewer->width() > viewerBefore.width());
    QTRY_VERIFY(viewer->height() > viewerBefore.height());

    action->trigger();
    QVERIFY(!window.isCinemaMode());
    QVERIFY(!action->isChecked());
    QVERIFY(playlist->isVisible());
    QVERIFY(bar->isVisible());
    QVERIFY(window.setInButton()->isVisible());
    QVERIFY(!timeline->isCompact());
    QCOMPARE(timeline->sizeHint().height(), timelineHeight);

    // A playlist already closed stays closed afterwards.
    playlist->hide();
    window.setCinemaMode(true);
    QVERIFY(action->isChecked());
    window.setCinemaMode(false);
    QVERIFY(!playlist->isVisible());
}

#include "tst_videofullscreen.moc"
