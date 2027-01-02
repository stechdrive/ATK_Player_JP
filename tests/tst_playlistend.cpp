#include "media/MediaSource.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "ui/MainWindow.h"

#include <QAction>
#include <QApplication>
#include <QDragEnterEvent>
#include <QDir>
#include "ui/ViewerWidget.h"
#include <QDropEvent>
#include <QFile>
#include <QImage>
#include <QMimeData>
#include <QPushButton>
#include <QUrl>
#include "ui/ApplicationSettings.h"
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>

using atk::playback::PlayerState;

namespace {

#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
constexpr QPointF kDragPosition(10, 10);
#else
constexpr QPoint kDragPosition(10, 10);
#endif

QString fixturePath()
{
    return QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_sync_10s.mkv");
}

QString writeProject(QTemporaryDir& directory, int sourceCount, int missingIndex = -1,
                     atk::timeline::PlaybackRange firstRange = {})
{
    atk::project::Project project;
    project.setName(QStringLiteral("Playlist end test"));
    for (int i = 0; i < sourceCount; ++i) {
        const QString path = i == missingIndex
            ? directory.filePath(QStringLiteral("missing-%1.mkv").arg(i))
            : fixturePath();
        project.addSource(std::make_shared<atk::media::MediaSource>(path));
        project.mutableEntries().last().displayName = QStringLiteral("Source %1").arg(i + 1);
        if (i == 0) project.mutableEntries().last().playbackRange = firstRange;
    }
    project.setActiveIndex(0);
    const QString path = directory.filePath(QStringLiteral("playlist.atkproj"));
    const auto result = atk::project::ProjectSerializer::save(project, path);
    return result.ok ? path : QString();
}

QAction* command(atk::ui::MainWindow& window, const char* key)
{
    return window.findChild<QAction*>(QString::fromLatin1(key));
}

bool sawFrame(const QSignalSpy& spy, qint64 frame)
{
    for (const auto& arguments : spy) {
        if (qvariant_cast<atk::media::VideoFrame>(arguments.at(0)).frameIndex == frame)
            return true;
    }
    return false;
}

} // namespace

class TestPlaylistEnd : public QObject {
    Q_OBJECT
private slots:
    void pausedJumpToEndIsNavigationOnly();
    void playingJumpToEndAdvancesExactlyOnce();
    void playingJumpToEndSkipsMissingSource();
    void playingJumpToReviewEndAdvances();
    void loopOnJumpToReviewEndWrapsCurrentSource();
    void finalAndSingleSourceStopAtEnd();
    void playFromExactEndAdvances_data();
    void playFromExactEndAdvances();
    void pausedExactSeekDoesNotAdvance();
    void naturalPlaybackStillAdvancesAndStops();
    void stopAfterEachClipReplaysDisplayedClip();
    void stopAfterEachClipReplaysRange_data();
    void stopAfterEachClipReplaysRange();
    void stopAfterEachClipResumesPausedPosition();
    void loopWholePlaylistWrapsToTheFirstClip();
    void loopButtonRemembersEachSidesChoice();
    void aboutDialogCreditsBothAuthors();
    void droppedStillPlaysHeldExtentAndStops();
    void droppedSequenceFramesOpenOneSequenceAtPreferenceRate();
    void flipCommandMirrorsAllViewersAndResetsOnOpen();
    void legacyStillProjectUsesPreferenceRate();
};

void TestPlaylistEnd::pausedJumpToEndIsNavigationOnly()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    const qint64 end = window.playbackController()->metadata().effectiveFrameCount() - 1;
    command(window, "playback.lastFrame")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), end, 5000);
    QCOMPARE(window.project()->activeIndex(), 0);
    QVERIFY(!window.playbackController()->isPlaying());
}

void TestPlaylistEnd::playingJumpToEndAdvancesExactlyOnce()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 3)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    const qint64 end = window.playbackController()->metadata().effectiveFrameCount() - 1;
    QSignalSpy frames(window.playbackController(), &atk::playback::PlaybackController::frameChanged);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    command(window, "playback.lastFrame")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 1, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 10000);
    QVERIFY(sawFrame(frames, end));
    QTest::qWait(300);
    QCOMPARE(window.project()->activeIndex(), 1);
}

void TestPlaylistEnd::playingJumpToEndSkipsMissingSource()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 3, 1)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    window.playbackController()->play();
    command(window, "playback.lastFrame")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 2, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 10000);
}

void TestPlaylistEnd::playingJumpToReviewEndAdvances()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 2, -1, {100, 150, true})));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QSignalSpy frames(window.playbackController(), &atk::playback::PlaybackController::frameChanged);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    frames.clear();
    command(window, "playback.lastFrame")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 1, 10000);
    QVERIFY(sawFrame(frames, 150));
}

void TestPlaylistEnd::loopOnJumpToReviewEndWrapsCurrentSource()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 2, -1, {100, 150, true})));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    window.playbackController()->setLoopEnabled(true);
    QSignalSpy frames(window.playbackController(), &atk::playback::PlaybackController::frameChanged);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    frames.clear();
    command(window, "playback.lastFrame")->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(sawFrame(frames, 150), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(sawFrame(frames, 100), 5000);
    QCOMPARE(window.project()->activeIndex(), 0);
    QCOMPARE(window.playbackController()->state(), PlayerState::Playing);
}

void TestPlaylistEnd::finalAndSingleSourceStopAtEnd()
{
    for (const int count : {1, 2}) {
        QTemporaryDir directory;
        atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
        QVERIFY(window.openProjectFile(writeProject(directory, count)));
        QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
        if (count == 2) {
            command(window, "playlist.next")->trigger();
            QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 1, 10000);
            QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
        }
        const qint64 end = window.playbackController()->metadata().effectiveFrameCount() - 1;
        window.playbackController()->play();
        command(window, "playback.lastFrame")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ended, 10000);
        QCOMPARE(window.playbackController()->currentFrame(), end);
        QCOMPARE(window.project()->activeIndex(), count - 1);
    }
}

void TestPlaylistEnd::playFromExactEndAdvances_data()
{
    QTest::addColumn<bool>("loopPlaylist");
    QTest::newRow("default") << false;
    QTest::newRow("loop-playlist-with-stop-remembered") << true;
}

void TestPlaylistEnd::playFromExactEndAdvances()
{
    QFETCH(bool, loopPlaylist);
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    if (loopPlaylist) {
        command(window, "playback.stopAfterEachClip")->trigger();
        command(window, "playback.loopPlaylist")->trigger();
        QCOMPARE(window.playlistMode(), atk::ui::MainWindow::PlaylistMode::LoopPlaylist);
    }
    command(window, "playback.lastFrame")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(),
                              window.playbackController()->metadata().effectiveFrameCount() - 1, 5000);
    command(window, "playback.playPause")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 1, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 10000);
}

void TestPlaylistEnd::pausedExactSeekDoesNotAdvance()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    const qint64 end = window.playbackController()->metadata().effectiveFrameCount() - 1;
    window.playbackController()->seekFrame(end);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), end, 5000);
    QCOMPARE(window.project()->activeIndex(), 0);
}

void TestPlaylistEnd::naturalPlaybackStillAdvancesAndStops()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 3, -1, {0, 2, true})));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 1, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 10000);
    window.playbackController()->activateReviewRange(0, 2);
    QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 2, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 10000);
    window.playbackController()->activateReviewRange(0, 2);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ended, 10000);
    QCOMPARE(window.project()->activeIndex(), 2);
}

void TestPlaylistEnd::stopAfterEachClipReplaysDisplayedClip()
{
    using Mode = atk::ui::MainWindow::PlaylistMode;
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    auto* player = window.playbackController();
    auto* play = command(window, "playback.playPause");
    play->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+P")));
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    command(window, "playback.stopAfterEachClip")->trigger();
    QCOMPARE(window.playlistMode(), Mode::StopAfterClip);
    QVERIFY(!command(window, "playback.toggleLoop")->isChecked());
    QVERIFY(!player->isLoopEnabled());

    player->play();
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Playing, 5000);
    command(window, "playback.lastFrame")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ended, 5000);
    QVERIFY(window.statusBar()->currentMessage().contains(play->shortcut().toString(QKeySequence::NativeText)));
    QTest::qWait(300);
    QCOMPARE(window.project()->activeIndex(), 0); // stopped on this clip
    QSignalSpy starts(player, &atk::playback::PlaybackController::requestStartPlayback);
    QSignalSpy frames(player, &atk::playback::PlaybackController::frameChanged);
    play->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Playing, 10000);
    QCOMPARE(window.project()->activeIndex(), 0);
    QCOMPARE(starts.size(), 1);
    QCOMPARE(starts.first().first().toLongLong(), 0);
    QVERIFY(sawFrame(frames, 0));
}

void TestPlaylistEnd::stopAfterEachClipReplaysRange_data()
{
    QTest::addColumn<bool>("middleClick");
    QTest::addColumn<bool>("multiSelect");
    QTest::newRow("space-other-row") << false << false;
    QTest::newRow("space-multiple-rows") << false << true;
    QTest::newRow("middle-click-multiple-rows") << true << true;
}

void TestPlaylistEnd::stopAfterEachClipReplaysRange()
{
    QFETCH(bool, middleClick);
    QFETCH(bool, multiSelect);
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    constexpr qint64 in = 30, out = 78;
    QVERIFY(window.openProjectFile(writeProject(directory, 3, -1, {in, out, true})));
    auto* player = window.playbackController();
    auto* list = window.findChild<QListWidget*>(QStringLiteral("PlaylistList"));
    QVERIFY(list);
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    command(window, "playback.stopAfterEachClip")->trigger();
    QSignalSpy changed(window.project(), &atk::project::Project::activeIndexChanged);

    // Run into the out point naturally, with another playable source after it.
    player->seekFrame(out - 3);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, out - 3);
    player->play();
    QTRY_COMPARE(player->state(), PlayerState::Ended);
    QCOMPARE(player->currentVideoFrame().frameIndex, out);
    list->setFocus();
    list->setCurrentRow(1, QItemSelectionModel::ClearAndSelect);
    if (multiSelect) list->item(2)->setSelected(true);
    QTRY_VERIFY(list->hasFocus());
    QVERIFY(!list->item(0)->isSelected());
    QSignalSpy starts(player, &atk::playback::PlaybackController::requestStartPlayback);
    QSignalSpy frames(player, &atk::playback::PlaybackController::frameChanged);
    if (middleClick)
        QTest::mouseClick(window.viewerA(), Qt::MiddleButton);
    else
        QTest::keyClick(list, Qt::Key_Space);
    QTRY_COMPARE(player->state(), PlayerState::Playing);
    QCOMPARE(changed.size(), 0);
    QCOMPARE(starts.size(), 1);
    QCOMPARE(starts.first().first().toLongLong(), in);
    QVERIFY(sawFrame(frames, in));
    QVERIFY(list->item(1)->isSelected());
    QCOMPARE(list->item(2)->isSelected(), multiSelect);
}

void TestPlaylistEnd::stopAfterEachClipResumesPausedPosition()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    constexpr qint64 in = 30, out = 78;
    QVERIFY(window.openProjectFile(writeProject(directory, 2, -1, {in, out, true})));
    auto* player = window.playbackController();
    auto* button = window.findChild<QToolButton*>(QStringLiteral("TransportPlayPauseButton"));
    QVERIFY(button);
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    command(window, "playback.stopAfterEachClip")->trigger();
    QSignalSpy starts(player, &atk::playback::PlaybackController::requestStartPlayback);
    // A paused seek resumes in place, except at the exact out point.
    for (const qint64 frame : {in + 9, out}) {
        player->seekFrame(frame);
        QTRY_COMPARE(player->currentVideoFrame().frameIndex, frame);
        starts.clear();
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_COMPARE(player->state(), PlayerState::Playing);
        QCOMPARE(starts.size(), 1);
        QCOMPARE(starts.first().first().toLongLong(), frame == out ? in : frame);
        QCOMPARE(window.project()->activeIndex(), 0);
        player->pause();
    }
}

void TestPlaylistEnd::loopWholePlaylistWrapsToTheFirstClip()
{
    using Mode = atk::ui::MainWindow::PlaylistMode;
    for (const int count : {2, 1}) {
        QTemporaryDir directory;
        atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
        QVERIFY(window.openProjectFile(writeProject(directory, count)));
        QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
        if (count == 2) {
            command(window, "playlist.next")->trigger();
            QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 1, 10000);
            QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
        }
        command(window, "playback.loopPlaylist")->trigger();
        QCOMPARE(window.playlistMode(), Mode::LoopPlaylist);
        QVERIFY(command(window, "playback.toggleLoop")->isChecked());
        QVERIFY(!window.playbackController()->isLoopEnabled()); // the window loops clip to clip

        QSignalSpy frames(window.playbackController(), &atk::playback::PlaybackController::frameChanged);
        window.playbackController()->play();
        QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
        command(window, "playback.lastFrame")->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 0, 10000);
        frames.clear();
        QTRY_VERIFY_WITH_TIMEOUT(sawFrame(frames, 0) || sawFrame(frames, 1), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 10000);
    }
}

void TestPlaylistEnd::loopButtonRemembersEachSidesChoice()
{
    using Mode = atk::ui::MainWindow::PlaylistMode;
    QTemporaryDir directory;
    const QString settingsFile = directory.filePath(QStringLiteral("settings.ini"));
    {
        atk::ui::MainWindow window(settingsFile);
        QCOMPARE(window.playlistMode(), Mode::PlayThrough); // the default
        QVERIFY(command(window, "playback.playThroughPlaylist")->isChecked());
        command(window, "playback.loopPlaylist")->trigger();
        command(window, "playback.stopAfterEachClip")->trigger();
        QAction* loop = command(window, "playback.toggleLoop");
        loop->trigger(); // on: the loop choice made earlier
        QCOMPARE(window.playlistMode(), Mode::LoopPlaylist);
        loop->trigger(); // off: the other choice
        QCOMPARE(window.playlistMode(), Mode::StopAfterClip);
        command(window, "playback.loopClip")->trigger();
        QVERIFY(window.playbackController()->isLoopEnabled());
        QVERIFY(loop->isChecked());
        // Loop switched on the player (as the API does) is followed.
        window.playbackController()->setLoopEnabled(false);
        QCOMPARE(window.playlistMode(), Mode::StopAfterClip);
        QVERIFY(!loop->isChecked());
    }
    // Both choices are kept; loop itself starts off.
    atk::ui::MainWindow window(settingsFile);
    QCOMPARE(window.playlistMode(), Mode::StopAfterClip);
    command(window, "playback.toggleLoop")->trigger();
    QCOMPARE(window.playlistMode(), Mode::LoopClip); // the last loop choice was this clip
}

void TestPlaylistEnd::droppedStillPlaysHeldExtentAndStops()
{
    QTemporaryDir directory;
    const QString settingsFile = directory.filePath(QStringLiteral("settings.ini"));
    {
        atk::ui::ApplicationSettings settings(settingsFile);
        settings.setStillImageHoldFrames(12);
        settings.sync();
    }
    atk::ui::MainWindow window(settingsFile);
    QVERIFY(window.acceptDrops());

    const QString still = QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_still_320x180.png");
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(still),
                  QUrl::fromLocalFile(directory.filePath(QStringLiteral("notes.txt"))),
                  QUrl(QStringLiteral("https://example.com/clip.mp4"))});
    QDragEnterEvent enter(kDragPosition, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QVERIFY(drop.isAccepted());

    // Only the supported local file was added, with the preference as its hold.
    QCOMPARE(window.project()->entries().size(), 1);
    const auto source = window.project()->entries().at(0).source;
    QCOMPARE(source->imageOptions().holdFrames, qint64(12));

    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QVERIFY(window.playbackController()->metadata().isStillImage);
    QCOMPARE(window.playbackController()->metadata().frameCount, qint64(12));
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ended, 10000);
    QCOMPARE(window.playbackController()->currentFrame(), qint64(11));

    // A drag with nothing usable is refused outright.
    QMimeData unsupported;
    unsupported.setUrls({QUrl::fromLocalFile(directory.filePath(QStringLiteral("notes.txt")))});
    QDragEnterEvent refused(kDragPosition, Qt::CopyAction, &unsupported, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &refused);
    QVERIFY(!refused.isAccepted());
}

void TestPlaylistEnd::droppedSequenceFramesOpenOneSequenceAtPreferenceRate()
{
    QTemporaryDir directory;
    const QString settingsFile = directory.filePath(QStringLiteral("settings.ini"));
    {
        atk::ui::ApplicationSettings settings(settingsFile);
        settings.setImageSequenceFrameRate({25, 1});
        settings.sync();
    }
    QStringList frames;
    for (int number = 1001; number <= 1012; ++number) {
        QImage image(64, 36, QImage::Format_RGB32);
        image.fill(QColor(number % 256, 0, 0));
        const QString path = QDir(directory.path()).filePath(QStringLiteral("shot.%1.png").arg(number));
        QVERIFY(image.save(path, "PNG"));
        frames << path;
    }
    atk::ui::MainWindow window(settingsFile);

    // Every frame is dropped at once; the prompt appears once and the answer
    // covers the whole sequence.
    int prompts = 0;
    QTimer answer;
    answer.setInterval(20);
    QObject::connect(&answer, &QTimer::timeout, &window, [&prompts] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            box && box->objectName() == QStringLiteral("ImageSequencePrompt")) {
            ++prompts;
            box->findChild<QPushButton*>(QStringLiteral("ImageSequencePromptSequence"))->click();
        }
    });
    answer.start();
    QMimeData mime;
    QList<QUrl> urls;
    for (const QString& frame : frames) urls << QUrl::fromLocalFile(frame);
    mime.setUrls(urls);
    // Qt delivers a drop only to a widget that accepted the drag's entry.
    QDragEnterEvent enter(kDragPosition, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    answer.stop();
    QCOMPARE(prompts, 1);

    QCOMPARE(window.project()->entries().size(), 1);
    const auto source = window.project()->entries().at(0).source;
    QVERIFY(source->isImageSequence());
    QCOMPARE(source->displayName(), QStringLiteral("shot.[1001-1012].png"));
    QCOMPARE(source->imageOptions().frameRate, (atk::media::FrameRate{25, 1}));

    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QVERIFY(window.playbackController()->metadata().isImageSequence);
    QCOMPARE(window.playbackController()->metadata().frameCount, qint64(12));
    window.playbackController()->seekFrame(5);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), qint64(5), 5000);

    // Re-timing keeps frame indices (and so bookmarks) and reopens the source.
    QVERIFY(window.setSourceFrameRate(0, {24000, 1001}));
    QVERIFY(window.project()->isModified());
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->metadata().frameRate,
                              (atk::media::FrameRate{24000, 1001}), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QCOMPARE(window.playbackController()->metadata().frameCount, qint64(12));
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ended, 10000);
    QCOMPARE(window.playbackController()->currentFrame(), qint64(11));

    // Choosing "Single Image" adds just that file as a still.
    answer.disconnect();
    QObject::connect(&answer, &QTimer::timeout, &window, [] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            box->findChild<QPushButton*>(QStringLiteral("ImageSequencePromptStill"))->click();
    });
    answer.start();
    QMimeData one;
    one.setUrls({QUrl::fromLocalFile(frames.at(3))});
    QDragEnterEvent enterOne(kDragPosition, Qt::CopyAction, &one, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enterOne);
    QDropEvent single(QPointF(10, 10), Qt::CopyAction, &one, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &single);
    answer.stop();
    QCOMPARE(window.project()->entries().size(), 2);
    QVERIFY(window.project()->entries().at(1).source->isStillImage());
}

void TestPlaylistEnd::legacyStillProjectUsesPreferenceRate()
{
    // A v1 project saved before a still carried its own "still" object takes
    // both the hold and the rate from the current preferences.
    QTemporaryDir directory;
    const QString settingsFile = directory.filePath(QStringLiteral("settings.ini"));
    {
        atk::ui::ApplicationSettings settings(settingsFile);
        settings.setStillImageHoldFrames(30);
        settings.setImageSequenceFrameRate({25, 1});
        settings.sync();
    }
    QFile project(directory.filePath(QStringLiteral("legacy.atkproj")));
    QVERIFY(project.open(QIODevice::WriteOnly));
    project.write(QStringLiteral(R"({"format":"ATKProject","version":1,"name":"Legacy","sources":[)"
        R"({"id":"6f1c2a52-6a8f-4d4e-9b8e-0d1f0e2a3b4c","path":"%1"}]})")
        .arg(QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_still_320x180.png")).toUtf8());
    project.close();

    atk::ui::MainWindow window(settingsFile);
    QVERIFY(window.openProjectFile(project.fileName()));
    const auto options = window.project()->entries().at(0).source->imageOptions();
    QCOMPARE(options.holdFrames, qint64(30));
    QCOMPARE(options.frameRate, (atk::media::FrameRate{25, 1}));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->metadata().frameRate,
                              (atk::media::FrameRate{25, 1}), 10000);
}

void TestPlaylistEnd::flipCommandMirrorsAllViewersAndResetsOnOpen()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory, 2)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);

    QAction* flip = command(window, "view.flipHorizontal");
    QVERIFY(flip && flip->isCheckable());
    flip->trigger();
    QVERIFY(window.isFlippedHorizontally());
    QVERIFY(flip->isChecked());
    const auto viewers = window.findChildren<atk::ui::ViewerWidget*>();
    QVERIFY(!viewers.isEmpty());
    for (auto* viewer : viewers) QVERIFY(viewer->isFlippedHorizontally());
    QCOMPARE(window.playbackController()->currentFrame(), qint64(0)); // no seek, no reopen
    QVERIFY(!window.project()->isModified());                        // never saved

    // A newly opened source starts unflipped.
    QVERIFY(window.isFlippedHorizontally());
    window.playbackController()->openMedia(fixturePath());
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFlippedHorizontally(), 10000);
    QVERIFY(!flip->isChecked());
    for (auto* viewer : viewers) QVERIFY(!viewer->isFlippedHorizontally());
}

void TestPlaylistEnd::aboutDialogCreditsBothAuthors()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    command(window, "help.about")->trigger();
    auto* dialog = window.findChild<QDialog*>(QStringLiteral("AboutDialog"));
    QVERIFY(dialog && dialog->isVisible());
    QCOMPARE(dialog->windowTitle(), QStringLiteral("About ATK Player JP"));
    const auto* title = dialog->findChild<QLabel*>(QStringLiteral("AboutVersion"));
    QVERIFY(title && title->text().contains(QStringLiteral(ATK_VERSION_STRING)));
    const auto* credits = dialog->findChild<QLabel*>(QStringLiteral("AboutCredits"));
    QVERIFY(credits && credits->text().contains(QStringLiteral("Developed and distributed by stechdrive")));
    QVERIFY(credits->text().contains(QStringLiteral("ATK Player by David Shepstone")));
    QVERIFY(!credits->text().contains(QStringLiteral("Unofficial")));
    const auto* license = dialog->findChild<QPlainTextEdit*>(QStringLiteral("LicenseText"));
    QVERIFY(license && license->isReadOnly());
    QVERIFY(license->toPlainText().contains(QStringLiteral("Copyright (c) 2026 David Shepstone")));
    QVERIFY(license->toPlainText().contains(QStringLiteral("Copyright (c) 2026 stechdrive")));
    dialog->reject();
}

QTEST_MAIN(TestPlaylistEnd)
#include "tst_playlistend.moc"
