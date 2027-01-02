#include "core/commands/CommandDefinitions.h"
#include "export/ReviewNotesPdf.h"
#include "media/MediaSource.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "timeline/Timecode.h"
#include "timeline/TimelineModel.h"
#include "ui/ApplicationSettings.h"
#include "ui/BatchRenameDialog.h"
#include "ui/ClipLeaderMenu.h"
#include "ui/ComparisonCompositeWidget.h"
#include "ui/EditReviewDialog.h"
#include "ui/ExportDialog.h"
#include "ui/FootageMarkerDialog.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/PreferencesDialog.h"
#include "ui/ReviewLibraryPage.h"
#include "ui/Theme.h"
#include "ui/TimelineWidget.h"
#include "ui/ViewerWidget.h"
#include "ui/WelcomeDialog.h"
#include "ui/UserGuideWindow.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QMessageBox>
#include <QStatusBar>
#include <QListWidget>
#include <QMenuBar>
#include <QPointer>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTextDocument>
#include <QToolButton>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QXmlStreamReader>
#include <limits>

using namespace atk;

namespace {
annotation::FrameAnnotation counterAnnotations()
{
    annotation::FrameAnnotation overlay;
    overlay.frame = 47;
    // A note just above the readout. The line, text and image below it
    // deliberately overlap the black background at three different places.
    annotation::AnnotationItem text;
    text.id = 1;
    text.tool = annotation::AnnotationTool::Text;
    text.text = QStringLiteral("目線を右へ");
    text.size = 0.005;
    text.color = Qt::magenta;
    text.points = {{0.90f, 0.925f}};
    overlay.items = {text};
    annotation::AnnotationItem pen;
    pen.id = 2;
    pen.size = 0.008;
    pen.color = Qt::red;
    pen.points = {{0.907f, 0.977f}, {0.93f, 0.977f}};
    overlay.items.append(pen);
    text.id = 3;
    text.text = QStringLiteral("R");
    text.color = Qt::blue;
    text.points = {{0.94f, 0.962f}};
    overlay.items.append(text);
    annotation::AnnotationItem sticker;
    sticker.id = 4;
    sticker.tool = annotation::AnnotationTool::Image;
    QImage tile(32, 20, QImage::Format_RGB32);
    tile.fill(Qt::green);
    sticker.image = annotation::AnnotationImage::fromImage(tile);
    sticker.points = {{0.97f, 0.968f}, {0.987f, 0.986f}};
    overlay.items.append(sticker);
    return overlay;
}

void capture(QWidget& widget, const QString& name)
{
    const QString path = qEnvironmentVariable("ATK_PROOF_DIR");
    if (!path.isEmpty()) {
        QVERIFY(QDir(path).exists());
        QVERIFY(widget.grab().save(QDir(path).filePath(name + QStringLiteral(".png"))));
    }
}
}

class TestReviewUi : public QObject {
    Q_OBJECT
private slots:
    void transportRequiresMedia();
    void libraryKeepsPlayerPaused();
    void compactReviewPanels_data();
    void compactReviewPanels();
    void startupUsesJapanese();
    void guideOpensBesidePlayer();
    void guideSearchAndNavigation();
    void guideTaskSearchAndBack();
    void guideUsesPlayerMenuPaths();
    void guideChaptersAndLinks();
    void guideShortcutTableMatchesDefaults();
    void renamePreviewUsesGuideExample();
    void japaneseHoldAndFreezeOptions();
    void imageExportOptions_data();
    void imageExportOptions();
    void translatedUiAndPreferences();
    void portableCopyReopensMovedProject();
    void waveformLeavesTimeRulerClear_data();
    void waveformLeavesTimeRulerClear();
    void assignSourceFrameNumber();
    void quickFootageMarker();
    void counterIsIndependentOfImageTransform();
    void notesStayInFrontOfCounter();
    void counterInNativePdfPictures();
    void counterFollowsDisplayedFrame_data();
    void counterFollowsDisplayedFrame();
};

void TestReviewUi::transportRequiresMedia()
{
    QTemporaryDir dir;
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.show();
    auto* player = window.playbackController();
    const auto check = [&](bool enabled) {
        for (const auto* key : {"playback.playPause", "playback.nextFrame", "playback.skipForward10",
                                "playback.speedUp", "playback.setRangeIn", "playback.setRangeOut",
                                "playback.addBookmark", "draw.annotateMode", "draw.clearFrame",
                                "view.timelineZoomIn", "file.exportReview", "file.exportCurrentFrame",
                                "file.exportImageSequence", "file.exportReviewNotes", "file.exportNotesVideo"}) {
            const auto* action = window.findChild<QAction*>(QString::fromLatin1(key));
            QVERIFY2(action && action->isEnabled() == enabled, key);
        }
        for (const auto* key : {"file.openMedia", "edit.configureReviewSequence", "edit.preferences", "help.userGuide",
                                "view.mediaInformation", "audio.toggleMute", "audio.volumeUp", "audio.volumeDown"}) {
            const auto* action = window.findChild<QAction*>(QString::fromLatin1(key));
            QVERIFY2(action && action->isEnabled(), key);
        }
        QCOMPARE(window.findChild<ui::TimelineWidget*>()->isEnabled(), enabled);
        QCOMPARE(window.findChild<QToolButton*>(QStringLiteral("TransportSpeedButton"))->isEnabled(), enabled);
    };
    check(false);
    window.findChild<QAction*>(QStringLiteral("playback.setRangeIn"))->trigger();
    QVERIFY(!window.findChild<ui::TimelineWidget*>()->model()->hasPlaybackMarks());
    window.openMediaFile(QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv"));
    if (player->state() == playback::PlayerState::Loading) check(false);
    QTRY_VERIFY(player->currentVideoFrame().isValid());
    check(true);
    window.findChild<QAction*>(QStringLiteral("file.closeSource"))->trigger();
    QTRY_VERIFY(!player->hasMedia());
    check(false);
}

void TestReviewUi::libraryKeepsPlayerPaused()
{
    QTemporaryDir dir;
    ui::MainWindow w(dir.filePath(QStringLiteral("settings.ini")));
    w.show();
    w.openMediaFile(QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv"));
    auto* pc = w.playbackController();
    auto* model = w.findChild<ui::TimelineWidget*>()->model();
    QTRY_VERIFY(pc->currentVideoFrame().isValid());
    pc->seekFrame(19);
    QTRY_COMPARE(pc->currentFrame(), 19);
    auto* play = w.findChild<QAction*>(QStringLiteral("playback.playPause"));
    auto* mark = w.findChild<QAction*>(QStringLiteral("playback.setRangeIn"));
    auto* undo = w.findChild<QAction*>(QStringLiteral("draw.undo"));
    QVERIFY(play->isEnabled() && mark->isEnabled() && !undo->isEnabled());
    w.showReviewLibrary();
    auto* conversion = w.findChild<QMenu*>(QStringLiteral("VideoColorMenu"));
    QVERIFY(conversion && !conversion->isEnabled());
    auto* sections = w.findChild<QListWidget*>(QStringLiteral("ReviewSections"));
    auto* search = w.findChild<QLineEdit*>(QStringLiteral("ReviewLibrarySearch"));
    QVERIFY(sections && search);
    QVERIFY(w.findChild<QAction*>(QStringLiteral("file.saveProject"))->isEnabled());
    QVERIFY(w.findChild<QAction*>(QStringLiteral("file.openProject"))->isEnabled());
    for (const auto* name : {"playback.playPause", "playback.nextFrame", "playback.setRangeIn",
                              "playback.addBookmark", "view.addFootageMarker", "view.toggleNotes", "draw.undo"}) {
        auto* action = w.findChild<QAction*>(QString::fromLatin1(name));
        QVERIFY2(action && !action->isEnabled(), name);
    }
    // Also exercise a refresh from the controller while this page is up.
    model->setFrameCount(121);
    QVERIFY(!play->isEnabled() && !mark->isEnabled());
    sections->setFocus();
    for (auto key : {Qt::Key_Space, Qt::Key_I, Qt::Key_B, Qt::Key_Right, Qt::Key_F6})
        QTest::keyClick(sections, key);
    search->setFocus();
    QTest::keyClicks(search, QStringLiteral("i b"));
    QCOMPARE(search->text(), QStringLiteral("i b"));
    QVERIFY(w.isShowingReviewLibrary() && !pc->isPlaying());
    QCOMPARE(pc->currentFrame(), 19);
    QVERIFY(!model->playbackRange().enabled && model->bookmarks().isEmpty());
    QVERIFY(w.project()->entries().first().annotations.isEmpty());
    auto* resume = w.findChild<QPushButton*>(QStringLiteral("ReviewLibraryBack"));
    QVERIFY(resume && resume->isVisible());
    resume->click();
    QVERIFY(!w.isShowingReviewLibrary());
    QCOMPARE(pc->currentFrame(), 19);
    QVERIFY(!pc->isPlaying());
    QVERIFY(conversion->isEnabled());
    QVERIFY(play->isEnabled() && mark->isEnabled() && !undo->isEnabled());
    mark->trigger();
    QCOMPARE(model->effectiveStartFrame(), 19);
}

void TestReviewUi::compactReviewPanels_data()
{
    QTest::addColumn<QSize>("size");
    QTest::addColumn<bool>("notesFirst");
    for (const auto size : {QSize(1280, 720), QSize(1366, 768), QSize(1536, 864)}) {
        QTest::addRow("notes-%d", size.width()) << size << true;
        QTest::addRow("bookmarks-%d", size.width()) << size << false;
    }
}

void TestReviewUi::compactReviewPanels()
{
    QFETCH(QSize, size);
    QFETCH(bool, notesFirst);
    QTemporaryDir dir;
    ui::MainWindow w(dir.filePath(QStringLiteral("settings.ini")));
    w.resize(size);
    w.show();
    w.showReviewLibrary();
    w.showPlayer();
    auto* notes = w.findChild<QDockWidget*>(QStringLiteral("NotesDock"));
    auto* marks = w.findChild<QDockWidget*>(QStringLiteral("BookmarksDock"));
    auto* showNotes = w.findChild<QAction*>(QStringLiteral("view.toggleNotes"));
    auto* showMarks = w.findChild<QAction*>(QStringLiteral("view.toggleBookmarks"));
    (notesFirst ? showNotes : showMarks)->trigger();
    (notesFirst ? showMarks : showNotes)->trigger();
    QTRY_VERIFY(w.tabifiedDockWidgets(notes).contains(marks));
    if (notesFirst) showNotes->trigger();
    QTRY_VERIFY(!notes->visibleRegion().isEmpty());
    const auto onScreen = [&w](QWidget* widget) {
        return widget && widget->isVisible() && !widget->visibleRegion().isEmpty()
            && w.rect().contains(QRect(widget->mapTo(&w, QPoint()), widget->size()));
    };
    QTRY_VERIFY(onScreen(w.findChild<QPushButton*>(QStringLiteral("NotesSubmit"))));
    for (const auto* name : {"playback.previousFrame", "playback.playPause", "playback.nextFrame"}) {
        auto* action = w.findChild<QAction*>(QString::fromLatin1(name));
        bool usable = false;
        for (auto* b : w.findChildren<QToolButton*>())
            if (action && b->defaultAction() == action && onScreen(b) && b->width() >= 24) usable = true;
        QVERIFY2(usable, name);
    }
    QCOMPARE(w.size(), size);
    auto* more = w.findChild<QToolButton*>(QStringLiteral("TransportMore"));
    if (more->isVisible()) {
        QVERIFY(onScreen(more));
        more->menu()->popup(more->mapToGlobal(QPoint()));
        QVERIFY(!more->menu()->actions().isEmpty());
        more->menu()->close();
    }
    notes->close();
    QTRY_VERIFY(!marks->visibleRegion().isEmpty());
    marks->close();
    QVERIFY(notes->isHidden() && marks->isHidden());
    QCOMPARE(w.size(), size);
}

void TestReviewUi::startupUsesJapanese()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("first-run.ini"));
    ui::ApplicationSettings prefs(path);
    QVERIFY(!prefs.apiEnabled());
    ui::Language language;
    QVERIFY(language.install(prefs.language()));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow window(path);
    window.show();
    window.showStartScreen();
    QTRY_VERIFY(window.isShowingReviewLibrary());
    auto* dropHint = window.findChild<QLabel*>(QStringLiteral("ReviewLibraryEmpty"));
    QVERIFY(dropHint && dropHint->isVisible() && dropHint->text().contains(QStringLiteral("ドロップ")));
    QVERIFY(!window.findChild<QPushButton*>(QStringLiteral("ReviewLibraryBack"))->isVisible());
    capture(window, QStringLiteral("library"));
    // "Open" is an action in the library, but a status in the notes filter.
    review::ReviewInfo entry;
    entry.name = QStringLiteral("第2話 原撮");
    entry.projectPath = dir.filePath(entry.name + QStringLiteral(".atkproj"));
    entry.folder = dir.path();
    window.reviewLibrary()->add(entry);
    window.reviewLibraryPage()->refresh();
    auto* open = window.findChild<QPushButton*>(QStringLiteral("ReviewRowOpen"));
    auto* filter = window.findChild<QComboBox*>(QStringLiteral("NotesFilter"));
    QVERIFY(open && filter);
    QCOMPARE(open->text(), QStringLiteral("開く"));
    QVERIFY(filter->findText(QStringLiteral("未解決")) >= 0);
    QTRY_VERIFY(open->isVisible());
    capture(window, QStringLiteral("library-open"));
    window.showWelcomeIfFirstRun();
    QTRY_VERIFY(window.findChild<ui::WelcomeDialog*>());
    auto* welcome = window.findChild<ui::WelcomeDialog*>();
    QVERIFY(window.windowTitle().endsWith(QStringLiteral("ATK Player JP")));
    QCOMPARE(welcome->windowTitle(), QStringLiteral("ATK Player JP へようこそ"));
    const auto* message = welcome->findChild<QLabel*>(QStringLiteral("WelcomeMessage"));
    QVERIFY(message && message->isVisible());
    QCOMPARE(message->text(), QStringLiteral("［使い始める］を押してから、このウィンドウに動画をドラッグ＆ドロップします。"));
    QStringList hints;
    for (const auto* label : welcome->findChildren<QLabel*>()) {
        QVERIFY(!label->text().contains(QStringLiteral("非公式")));
        hints.append(label->text());
    }
    for (const auto& hint : {"ホイールを押す", "再生・一時停止（Spaceでも可）", "ホイールを回す", "拡大・縮小",
                             "ホイールを押したままドラッグ", "映像の表示位置を移動", "Shift＋ホイールを回す",
                             "音量を調整（5%ずつ）", "コマ戻し・コマ送り（1コマ分の音を再生）", "5コマずつ戻す・進める",
                             "D", "映像に描き込む・描き込みを終了する", "F7", "尺カウンターの表示を切り替える"}) {
        QVERIFY2(hints.contains(QString::fromUtf8(hint)), hint);
    }
    QVERIFY(!hints.contains(QStringLiteral("Ctrl+O")));
    capture(*welcome, QStringLiteral("welcome"));
    auto* licenses = welcome->findChild<QPushButton*>(QStringLiteral("WelcomeLicenses"));
    QVERIFY(licenses && licenses->text() == QStringLiteral("ライセンス"));
    licenses->click();
    auto* about = welcome->findChild<ui::AboutDialog*>();
    QVERIFY(about && about->isVisible());
    QCOMPARE(about->windowTitle(), QStringLiteral("ATK Player JP について"));
    const auto* info = about->findChild<QLabel*>(QStringLiteral("AboutCredits"));
    QVERIFY(info && !info->text().contains(QStringLiteral("非公式")));
    QVERIFY(info->text().startsWith(QStringLiteral("アニメーション制作のための映像チェックプレイヤーです。")));
    QVERIFY(info->text().contains(QStringLiteral("開発・配布　stechdrive")));
    QVERIFY(info->text().indexOf(QStringLiteral("David Shepstone")) > info->text().indexOf(QStringLiteral("stechdrive")));
    QVERIFY(info->text().contains(QString::fromLatin1(qVersion())));
    QVERIFY(info->text().contains(QStringLiteral("FFmpeg ")));
    auto* selector = about->findChild<QComboBox*>(QStringLiteral("LicenseSelector"));
    auto* text = about->findChild<QPlainTextEdit*>(QStringLiteral("LicenseText"));
    QVERIFY(selector && text && text->isReadOnly());
    capture(*about, QStringLiteral("licenses"));
    const QStringList markers = {QStringLiteral("stechdrive (ATK Player JP modifications)"),
                                 QStringLiteral("THIRD-PARTY NOTICES"), QStringLiteral("Version 3, 29 June 2007"),
                                 QStringLiteral("GNU GENERAL PUBLIC LICENSE"), QStringLiteral("qtbase_ja.qm"),
                                 QStringLiteral("Version 2.1, February 1999"), QStringLiteral("Mark Adler"),
                                 QStringLiteral("Lucide Contributors")};
    QCOMPARE(selector->count(), markers.size());
    for (int i = 0; i < selector->count(); ++i) {
        selector->setCurrentIndex(i);
        QVERIFY2(text->toPlainText().contains(markers[i]), qPrintable(selector->currentText()));
    }
    about->reject();
    QVERIFY(welcome->isVisible());
    auto* start = welcome->findChild<QPushButton*>(QStringLiteral("WelcomeGetStarted"));
    QVERIFY(start && start->isDefault());
    auto* updates = welcome->findChild<QCheckBox*>(QStringLiteral("WelcomeUpdateChecks"));
    QVERIFY(updates && updates->isChecked());
    updates->setChecked(false); // Keep this UI test offline.
    start->click();
    QVERIFY(prefs.hasUpdateChoice() && !prefs.automaticUpdatesEnabled());
    QTRY_VERIFY(!window.findChild<ui::WelcomeDialog*>());
    auto* help = window.findChild<QAction*>(QStringLiteral("help.about"));
    QVERIFY(help && help->text() == QStringLiteral("ATK Player JP について"));
    help->trigger();
    auto* reopened = window.findChild<ui::AboutDialog*>();
    QVERIFY(reopened && reopened->isVisible());
    auto* mit = reopened->findChild<QPlainTextEdit*>(QStringLiteral("LicenseText"));
    QVERIFY(mit && mit->toPlainText().startsWith(QStringLiteral("MIT License")));
    reopened->reject();
}

namespace {
ui::UserGuideWindow* visibleGuide()
{
    for (auto* window : QApplication::topLevelWidgets()) {
        auto* guide = qobject_cast<ui::UserGuideWindow*>(window);
        if (guide && guide->isVisible()) return guide;
    }
    return nullptr;
}
}

void TestReviewUi::guideOpensBesidePlayer()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow window(dir.filePath(QStringLiteral("guide.ini")));
    window.show();
    window.showStartScreen();
    window.showWelcomeIfFirstRun();
    QTRY_VERIFY(window.findChild<ui::WelcomeDialog*>());
    auto* welcome = window.findChild<ui::WelcomeDialog*>();
    auto* button = welcome->findChild<QPushButton*>(QStringLiteral("WelcomeUserGuide"));
    QVERIFY(button && button->text() == QStringLiteral("操作マニュアル（F1）"));
    auto* updates = welcome->findChild<QCheckBox*>(QStringLiteral("WelcomeUpdateChecks"));
    QVERIFY(updates && updates->isChecked());
    updates->setChecked(false);
    button->click();
    ui::ApplicationSettings saved(dir.filePath(QStringLiteral("guide.ini")));
    QVERIFY(saved.hasUpdateChoice() && !saved.automaticUpdatesEnabled());
    QTRY_VERIFY(visibleGuide());
    QPointer<ui::UserGuideWindow> guide = visibleGuide();
    QTRY_VERIFY(!window.findChild<ui::WelcomeDialog*>());
    QVERIFY(!QApplication::activeModalWidget());
    QVERIFY(guide->isWindow() && !guide->isModal());
    QVERIFY(window.isEnabled() && window.isShowingReviewLibrary());
    auto* action = window.findChild<QAction*>(QStringLiteral("help.userGuide"));
    QVERIFY(action && action->text() == QStringLiteral("操作マニュアル"));
    QCOMPARE(action->shortcut(), QKeySequence(Qt::Key_F1));
    action->trigger();
    QCOMPARE(visibleGuide(), guide.data());
    guide->close();
    QTRY_VERIFY(!visibleGuide());
    window.activateWindow();
    QTRY_VERIFY(window.isActiveWindow());
    QTest::keyClick(&window, Qt::Key_F1);
    QTRY_COMPARE(visibleGuide(), guide.data());
    guide->close();
    auto* field = window.findChild<QLineEdit*>(QStringLiteral("ReviewLibrarySearch"));
    QVERIFY(field);
    window.activateWindow();
    field->setFocus();
    QTRY_VERIFY(field->hasFocus());
    QTest::keyClicks(field, "cut");
    QTest::keyClick(field, Qt::Key_F1);
    QTRY_COMPARE_WITH_TIMEOUT(visibleGuide(), guide.data(), 1200);
    QCOMPARE(field->text(), QStringLiteral("cut"));
    QVERIFY(window.isShowingReviewLibrary());
    window.close();
    QTRY_VERIFY(!guide);
}

void TestReviewUi::guideSearchAndNavigation()
{
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::UserGuideWindow guide(QGuiApplication::primaryScreen());
    guide.resize(990, 736);
    guide.present();
    QTRY_VERIFY(guide.isActiveWindow());
    auto* contents = guide.findChild<QListWidget*>(QStringLiteral("GuideContents"));
    auto* reader = guide.findChild<QTextBrowser*>(QStringLiteral("GuideReader"));
    auto* find = guide.findChild<QLineEdit*>(QStringLiteral("GuideSearch"));
    auto* count = guide.findChild<QLabel*>(QStringLiteral("GuideCount"));
    auto* next = guide.findChild<QToolButton*>(QStringLiteral("GuideNext"));
    auto* previous = guide.findChild<QToolButton*>(QStringLiteral("GuidePrevious"));
    auto* larger = guide.findChild<QToolButton*>(QStringLiteral("GuideLarger"));
    auto* scale = guide.findChild<QToolButton*>(QStringLiteral("GuideResetZoom"));
    auto* toggle = guide.findChild<QToolButton*>(QStringLiteral("GuideToggleContents"));
    QVERIFY(contents && reader && find && count && next && previous && larger && scale && toggle);
    QVERIFY(reader->isReadOnly() && !reader->openExternalLinks() && !reader->openLinks());
    QCoreApplication::processEvents();
    capture(guide, QStringLiteral("guide-start"));
    QVERIFY(contents->count() >= 3);
    QCOMPARE(contents->currentRow(), 0);
    const auto text = reader->toPlainText();
    QVERIFY(text.contains(QStringLiteral("024 / 01+00")));
    QVERIFY(text.contains(QStringLiteral("Ctrl+Shift+S")));
    QVERIFY(text.contains(QStringLiteral("手持ちの動画")));
    QVERIFY(text.contains(QStringLiteral("［イン］（I）")));
    QVERIFY(text.contains(QStringLiteral("［アウト］（O）")));
    QVERIFY(text.contains(QStringLiteral("［区間］をクリックして［全尺・区間保持］")));
    QVERIFY(text.contains(QStringLiteral("スクロールバーをドラッグ")));
    QVERIFY(!text.contains(QStringLiteral("ATK_24fps_116F.mov")));
    auto link = reader->document()->find(QStringLiteral("尺の読み方"));
    QVERIFY(!link.isNull());
    link.setPosition(link.selectionStart() + 2);
    reader->setTextCursor(link);
    reader->ensureCursorVisible();
    const auto point = reader->cursorRect(link).center();
    QCOMPARE(reader->anchorAt(point), QStringLiteral("#counter"));
    QTest::mouseClick(reader->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    QTRY_COMPARE(contents->currentRow(), 2);
    contents->setCurrentRow(1);
    contents->setCurrentRow(2);
    QCoreApplication::processEvents();
    auto* bar = reader->verticalScrollBar();
    const auto top = bar->value();
    bar->setValue(top + 120);
    QTest::mouseClick(contents->viewport(), Qt::LeftButton, Qt::NoModifier,
                      contents->visualItemRect(contents->item(2)).center());
    QCOMPARE(bar->value(), top);
    capture(guide, QStringLiteral("guide-counter"));
    QVERIFY(reader->verticalScrollBar()->value() > 0);
    QCOMPARE(contents->currentRow(), 2);
    QTest::keyClick(reader, Qt::Key_F, Qt::ControlModifier);
    QTRY_VERIFY(find->hasFocus());
    find->setText(QStringLiteral("０２４ / ０１+００"));
    const auto match = [reader] {
        const auto marks = reader->extraSelections();
        return marks.isEmpty() ? QTextCursor() : marks.first().cursor;
    };
    QCOMPARE(match().selectedText(), QStringLiteral("024 / 01+00"));
    QVERIFY(previous->isEnabled() && next->isEnabled());
    const auto pos = match().position();
    QTest::keyClick(find, Qt::Key_F3);
    QVERIFY(match().position() > pos);
    QTest::keyClick(find, Qt::Key_F3, Qt::ShiftModifier);
    QCOMPARE(match().position(), pos);
    previous->click();
    QVERIFY(match().position() > pos);
    next->click();
    QCOMPARE(match().position(), pos);
    QTest::keyClick(find, Qt::Key_Return);
    QVERIFY(match().position() > pos);
    const int result = match().position();
    larger->click();
    QCOMPARE(scale->text(), QStringLiteral("110%"));
    QCOMPARE(match().position(), result);
    QCOMPARE(reader->toPlainText(), text);
    capture(guide, QStringLiteral("guide-search"));
    contents->setCurrentRow(4);
    scale->click();
    QCOMPARE(contents->currentRow(), 4);
    QCOMPARE(match().position(), result);
    QCOMPARE(scale->text(), QStringLiteral("100%"));
    find->setText(QStringLiteral("該当する箇所が存在しない検索語"));
    QVERIFY(!next->isEnabled() && !previous->isEnabled());
    QCOMPARE(count->text(), QStringLiteral("該当なし"));
    QVERIFY(reader->extraSelections().isEmpty());
    QTest::keyClick(find, Qt::Key_Escape);
    QVERIFY(find->text().isEmpty());
    QVERIFY(guide.isVisible());
    toggle->click();
    QVERIFY(!contents->isVisible());
    guide.resize(590, 510);
    QCoreApplication::processEvents();
    capture(guide, QStringLiteral("guide-small"));
    toggle->click();
    QVERIFY(contents->isVisible());
    reader->anchorClicked(QUrl(QStringLiteral("#play")));
    QCOMPARE(contents->currentRow(), 1);
    const int scroll = reader->verticalScrollBar()->value();
    reader->anchorClicked(QUrl(QStringLiteral("https://invalid.example/#counter")));
    QCOMPARE(reader->verticalScrollBar()->value(), scroll);
    QCOMPARE(reader->toPlainText(), text);
    QTest::keyClick(reader, Qt::Key_W, Qt::ControlModifier);
    QTRY_VERIFY(!guide.isVisible());
}

void TestReviewUi::guideTaskSearchAndBack()
{
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::UserGuideWindow guide(QGuiApplication::primaryScreen());
    guide.resize(990, 736);
    guide.present();
    QTRY_VERIFY(guide.isActiveWindow());
    auto* reader = guide.findChild<QTextBrowser*>(QStringLiteral("GuideReader"));
    auto* contents = guide.findChild<QListWidget*>(QStringLiteral("GuideContents"));
    auto* field = guide.findChild<QLineEdit*>(QStringLiteral("GuideSearch"));
    auto* topics = guide.findChild<QComboBox*>(QStringLiteral("GuideTopics"));
    auto* back = guide.findChild<QToolButton*>(QStringLiteral("GuideBack"));
    QVERIFY(reader && contents && field && topics && back);
    QVERIFY(!back->isEnabled() && !topics->isVisible());
    auto* bar = reader->verticalScrollBar();
    reader->anchorClicked(QUrl(QStringLiteral("#pdf-batch")));
    QTRY_VERIFY(contents->currentItem()->text().contains(QStringLiteral("PDF")));
    QVERIFY(back->isEnabled());
    const auto batch = reader->document()->find(QStringLiteral("複数カットのメモをPDFに一括書き出しする"));
    QVERIFY(!batch.isNull());
    QVERIFY(reader->viewport()->rect().intersects(reader->cursorRect(batch)));
    const int before = bar->value();
    reader->anchorClicked(QUrl(QStringLiteral("#leader")));
    QTRY_VERIFY(contents->currentItem()->text().contains(QStringLiteral("本編開始位置")));
    QTest::keyClick(reader, Qt::Key_Left, Qt::AltModifier);
    QTRY_COMPARE(bar->value(), before);
    back->click();
    QTRY_COMPARE(bar->value(), 0);
    QVERIFY(!back->isEnabled());

    for (const auto& query : {"バラチェック", "ばらちぇっく", "編集音声", "ＥＤＬ　音声", "音声 EDL"}) {
        field->setText(QString::fromUtf8(query));
        QVERIFY(topics->isVisible() && topics->count() > 1);
        QVERIFY2(topics->currentText().endsWith(QStringLiteral("音付きでバラチェックする")), query);
        const auto entry = reader->document()->find(QStringLiteral("［編集］→［編集音声チェックの設定…］"),
                                                   reader->cursorForPosition(QPoint(0, 0)));
        QVERIFY(!entry.isNull() && reader->viewport()->rect().intersects(reader->cursorRect(entry)));
    }
    capture(guide, QStringLiteral("guide-task-search"));
    for (const auto& query : {"通しチェック", "ロール 差し替え", "同名の動画", "採用テイク"}) {
        field->setText(QString::fromUtf8(query));
        QVERIFY2(topics->isVisible() && topics->count() > 0, query);
        QVERIFY2(contents->currentItem()->text().contains(QStringLiteral("通しチェック")), query);
        if (QString::fromUtf8(query) == QStringLiteral("通しチェック")) {
            const auto entry = reader->document()->find(QStringLiteral("［編集］→［通しチェックの設定…］"),
                                                       reader->cursorForPosition(QPoint(0, 0)));
            QVERIFY(!entry.isNull() && reader->viewport()->rect().intersects(reader->cursorRect(entry)));
        }
    }
    for (const auto& query : {"マウス", "マウス操作", "中ボタン", "ホイール", "中クリック", "ホイールクリック"}) {
        field->setText(QString::fromUtf8(query));
        QVERIFY2(topics->currentText().contains(QStringLiteral("マウスで操作する")), query);
    }
    capture(guide, QStringLiteral("guide-mouse-search"));
    for (const auto& query : {"Shift+ホイール", "Shift＋ホイール", "音量 ホイール"}) {
        field->setText(QString::fromUtf8(query));
        QVERIFY2(topics->currentText().contains(QStringLiteral("音量を変える")), query);
    }
    capture(guide, QStringLiteral("guide-wheel-volume"));
    for (const auto& query : {"スレート", "ボールド", "頭ボールド"}) {
        field->setText(QString::fromUtf8(query));
        QVERIFY2(topics->currentText().contains(QStringLiteral("スレートを除いて")), query);
    }
    field->setText(QStringLiteral("ＰＤＦ　一括"));
    QCOMPARE(reader->extraSelections().size(), 2);
    QVERIFY(topics->currentText().contains(QStringLiteral("PDFに一括書き出し")));
    QVERIFY(reader->viewport()->rect().intersects(reader->cursorRect(batch)));
    QVERIFY(topics->count() > 1);
    const int previous = bar->value();
    topics->activated(1);
    QCOMPARE(topics->currentIndex(), 1);
    QVERIFY(bar->value() != previous);
    back->click();
    QTRY_COMPARE(bar->value(), previous);
    QCOMPARE(topics->currentIndex(), 0);
    QCOMPARE(reader->extraSelections().size(), 2);
    field->setText(QStringLiteral("Ctrl+S"));
    QVERIFY(topics->currentText().contains(QStringLiteral("［ファイル］メニューのショートカット")));
    QCOMPARE(reader->extraSelections().first().cursor.selectedText(), QStringLiteral("Ctrl+S"));
    field->setText(QStringLiteral("F1"));
    QVERIFY(topics->currentText().contains(QStringLiteral("［ヘルプ］メニューのショートカット")));
    field->setText(QStringLiteral("動画 書き出し"));
    QVERIFY(topics->currentText().contains(QStringLiteral("レビュー動画・メモ付き動画")));
    field->setText(QStringLiteral("A/B比較"));
    QVERIFY(topics->currentText().endsWith(QStringLiteral("A/B比較と外部音声")));
    field->setText(QStringLiteral("メモ"));
    guide.resize(620, 500);
    QCoreApplication::processEvents();
    QTRY_VERIFY(contents->currentItem()->text().contains(QStringLiteral("メモとレビュー状況")));
    QCOMPARE(reader->extraSelections().size(), 1);
    QTRY_VERIFY(reader->viewport()->rect().intersects(reader->cursorRect(reader->extraSelections().first().cursor)));
    QTRY_COMPARE(reader->horizontalScrollBar()->maximum(), 0);
    capture(guide, QStringLiteral("guide-task-narrow"));
    guide.resize(990, 736);
    QCoreApplication::processEvents();
    QTRY_VERIFY(contents->currentItem()->text().contains(QStringLiteral("メモとレビュー状況")));
    field->setText(QStringLiteral("コマ送り 音が出ない"));
    QVERIFY(topics->currentText().contains(QStringLiteral("コマ送り・コマ戻しで音が出ない")));
    field->clear();
    QVERIFY(!topics->isVisible() && reader->extraSelections().isEmpty());
}

void TestReviewUi::guideUsesPlayerMenuPaths()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    ui::MainWindow window(dir.filePath(QStringLiteral("menus.ini")));
    window.show();
    window.showStartScreen();
    ui::UserGuideWindow guide(QGuiApplication::primaryScreen());
    const auto* reader = guide.findChild<QTextBrowser*>(QStringLiteral("GuideReader"));
    QVERIFY(reader);
    // A shortcut reference alone cannot tell someone where to start.
    const auto article = reader->toPlainText().section(QStringLiteral("ショートカット早見表"), 0, 0);
    for (const auto& cmd : commands::allCommands()) {
        auto* action = window.findChild<QAction*>(QString::fromLatin1(cmd.key));
        QVERIFY2(action, cmd.key);
        QString menu;
        for (auto* top : window.menuBar()->actions()) {
            if (top->menu() && top->menu()->actions().contains(action))
                menu = top->text().section(QStringLiteral("(&"), 0, 0);
        }
        QVERIFY2(!menu.isEmpty(), cmd.key);
        const auto path = QStringLiteral("［%1］→［%2］").arg(menu, action->text());
        QVERIFY2(article.contains(path), qPrintable(path));
    }

    // The setup entry must work before a take is opened, even from the library.
    auto* setup = window.findChild<QAction*>(QStringLiteral("edit.configureEditReview"));
    QVERIFY(setup && setup->isEnabled() && setup->text() == QStringLiteral("編集音声チェックの設定…"));
    setup->trigger();
    auto* dialog = window.findChild<ui::EditReviewDialog*>();
    QTRY_VERIFY(dialog && dialog->isVisible());
    QCOMPARE(dialog->windowTitle(), QStringLiteral("編集音声チェック"));
    for (auto* button : dialog->findChildren<QPushButton*>()) {
        if (button->objectName().isEmpty()) continue;
        QVERIFY2(article.contains(QStringLiteral("［%1］").arg(button->text())), qPrintable(button->text()));
    }
    QStringList labels;
    for (auto* label : dialog->findChildren<QLabel*>()) labels.append(label->text());
    QVERIFY(labels.contains(QStringLiteral("スレート（コマ）")));
    capture(*dialog, QStringLiteral("guide-setup-dialog"));
    dialog->reject();
    QCOMPARE(ui::ClipLeaderMenu::description(0), QStringLiteral("スレートなし"));
    QCOMPARE(ui::ClipLeaderMenu::description(8), QStringLiteral("スレート8コマ"));
    QCOMPARE(ui::ClipLeaderMenu::description(12), QStringLiteral("スレート12コマ"));
    exporter::ReviewNotesSource source;
    source.spec.sourceA.metadata.frameRate = {24, 1};
    source.counter.leaderFrames = 8;
    QCOMPARE(source.animationLabel(2), QStringLiteral("スレート 3/8"));
    QCOMPARE(source.animationLabel(8), QStringLiteral("001 / 00+01"));
}

void TestReviewUi::guideShortcutTableMatchesDefaults()
{
    QFile file(QStringLiteral(":/help/USER_GUIDE_JA.html"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QString html = QString::fromUtf8(file.readAll());
    const auto start = html.indexOf(QStringLiteral("<main>"));
    const auto end = html.indexOf(QStringLiteral("</main>"));
    QVERIFY(start >= 0 && end > start);
    QXmlStreamReader xml(html.mid(start, end + 7 - start));

    // Only the tables list player shortcuts. The paragraph below describes
    // keys local to the manual window, e.g. Ctrl+F for search.
    QStringList documented;
    bool keys = false;
    bool cell = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement() && xml.name() == u"h2")
            keys = xml.attributes().value(u"id") == u"keys";
        if (xml.name() == u"td") cell = xml.isStartElement();
        if (keys && cell && xml.isStartElement() && xml.name() == u"code") {
            QString key = xml.readElementText();
            key.replace(u'←', QStringLiteral("Left")).replace(u'→', QStringLiteral("Right"))
                .replace(u'↑', QStringLiteral("Up")).replace(u'↓', QStringLiteral("Down"));
            documented.append(key);
        }
    }
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QStringList defaults;
    for (const auto& command : commands::allCommands())
        if (command.defaultShortcut) defaults.append(QString::fromLatin1(command.defaultShortcut));
    defaults.sort();
    documented.sort();
    QCOMPARE(documented, defaults);
}

void TestReviewUi::guideChaptersAndLinks()
{
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::UserGuideWindow guide(QGuiApplication::primaryScreen());
    guide.present();
    QTRY_VERIFY(guide.isActiveWindow());
    auto* contents = guide.findChild<QListWidget*>(QStringLiteral("GuideContents"));
    auto* reader = guide.findChild<QTextBrowser*>(QStringLiteral("GuideReader"));
    auto* field = guide.findChild<QLineEdit*>(QStringLiteral("GuideSearch"));
    QVERIFY(contents && reader && field);
    const QStringList chapters = {QStringLiteral("start"), QStringLiteral("play"), QStringLiteral("counter"),
        QStringLiteral("edit-audio"), QStringLiteral("sequence"),
        QStringLiteral("audio"), QStringLiteral("range"), QStringLiteral("images"), QStringLiteral("library"),
        QStringLiteral("playlist"), QStringLiteral("rename"), QStringLiteral("notes"), QStringLiteral("merge"),
        QStringLiteral("retake"), QStringLiteral("draw"),
        QStringLiteral("move"), QStringLiteral("compare"), QStringLiteral("export"), QStringLiteral("settings"),
        QStringLiteral("portable"), QStringLiteral("keys"), QStringLiteral("faq")};
    QCOMPARE(contents->count(), chapters.size());
    const QString text = reader->toPlainText();
    for (const auto& word : {"音付きでバラチェックする", "編集音声チェック", "AAF内蔵のMIX", "A/B同期",
                             "Bは編集に未同期", "旧編集を再現", ".atkmix", "音声スクラブ",
                             "担当者リストで一括リネーム", "01_山田_葵.mov",
                             "レビュー統合と記入者管理", "レビュー情報を統合", "C001_T1.mp4", "記入者ごとにPDFを分ける",
                             "リテイク表用にコピー", "次の未判定へ", "C023_T02.mp4", "R内容だけコピー",
                             "このカットの異なるtakeを1行にまとめる", "表示中の記入者", "記入者別の配置",
                             "オニオンスキン", "描き込みをホールド", "0始まり", "23.976", "D3D11VA", "portable.flag",
                             "A/B比較", "Shift+F3", "stechdrive", "David Shepstone", "USER_GUIDE.md"})
        QVERIFY2(text.contains(QString::fromUtf8(word)), word);
    int last = -1;
    for (int i = 0; i < contents->count(); ++i) {
        contents->setCurrentRow(i);
        QCoreApplication::processEvents();
        QCOMPARE(contents->currentRow(), i);
        const int y = reader->verticalScrollBar()->value();
        QVERIFY2(y > last, qPrintable(chapters.at(i)));
        if (chapters.at(i) == QStringLiteral("rename") || chapters.at(i) == QStringLiteral("draw")
            || chapters.at(i) == QStringLiteral("merge") || chapters.at(i) == QStringLiteral("retake"))
            capture(guide, QStringLiteral("guide-") + chapters.at(i));
        last = y;
    }
    for (int i = 0; i < contents->count(); ++i) {
        reader->anchorClicked(QUrl(QLatin1Char('#') + chapters.at(i)));
        QCoreApplication::processEvents();
        QCOMPARE(contents->currentRow(), i);
    }
    field->setText(QStringLiteral("ｄ３ｄ１１ｖａ"));
    QCOMPARE(reader->extraSelections().size(), 1);
    QCOMPARE(reader->extraSelections().first().cursor.selectedText(), QStringLiteral("D3D11VA"));
    field->clear();
    guide.resize(620, 500);
    contents->setCurrentRow(chapters.indexOf(QStringLiteral("keys")));
    QCoreApplication::processEvents();
    QTRY_COMPARE(reader->horizontalScrollBar()->maximum(), 0);
    capture(guide, QStringLiteral("guide-keys-narrow"));
    auto example = reader->document()->find(QStringLiteral("貼り付け先を選ぶ"));
    QVERIFY(!example.isNull());
    reader->verticalScrollBar()->setValue(0);
    reader->verticalScrollBar()->setValue(reader->cursorRect(example).top() - 10);
    QTRY_COMPARE(reader->horizontalScrollBar()->maximum(), 0);
    capture(guide, QStringLiteral("guide-retake-narrow"));

    // Every default shortcut needs a corresponding entry, even if the
    // editable shortcut preferences have been changed on this machine.
    const auto keys = text.section(QStringLiteral("ショートカット早見表"), 1, 1)
                          .section(QStringLiteral("うまくいかないとき"), 0, 0)
                          .simplified().split(QLatin1Char(' '));
    for (const auto& command : commands::allCommands()) {
        if (!command.defaultShortcut) continue;
        auto key = QString::fromLatin1(command.defaultShortcut);
        key.replace(QStringLiteral("Left"), QStringLiteral("←"));
        key.replace(QStringLiteral("Right"), QStringLiteral("→"));
        key.replace(QStringLiteral("Up"), QStringLiteral("↑"));
        key.replace(QStringLiteral("Down"), QStringLiteral("↓"));
        QVERIFY2(keys.contains(key), command.defaultShortcut);
    }
    QTest::keyClick(reader, Qt::Key_Escape);
    QTRY_VERIFY(!guide.isVisible());
}

void TestReviewUi::renamePreviewUsesGuideExample()
{
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile csv(dir.filePath(QStringLiteral("担当者.csv")));
    QVERIFY(csv.open(QIODevice::WriteOnly));
    const auto entries = QStringLiteral("ID,Last Name,First Name\nC101,山田,葵\n").toUtf8();
    QCOMPARE(csv.write(entries), entries.size());
    csv.close();

    const auto source = QStringLiteral("C101_walk.mov");
    const auto expected = QStringLiteral("01_山田_葵");
    QFile file(dir.filePath(source));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();
    ui::BatchRenameDialog dialog({{QUuid::createUuid(), file.fileName(), source}},
                                 QStringLiteral("原撮"), QStringLiteral("{order:02}_{last}_{first}"));
    QVERIFY(dialog.loadRoster(csv.fileName()));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCOMPARE(dialog.windowTitle(), QStringLiteral("担当者リストで一括リネーム"));
    auto* pattern = dialog.findChild<QLineEdit*>(QStringLiteral("BatchRenameTemplate"));
    auto* table = dialog.findChild<QTableWidget*>(QStringLiteral("BatchRenameTable"));
    auto* apply = dialog.findChild<QPushButton*>(QStringLiteral("BatchRenameApply"));
    auto* onDisk = dialog.findChild<QRadioButton*>(QStringLiteral("BatchRenameOnDisk"));
    QVERIFY(pattern && table && apply && onDisk);
    QCOMPARE(pattern->accessibleName(), QStringLiteral("名前のテンプレート"));
    bool labelled = false;
    for (auto* label : dialog.findChildren<QLabel*>())
        if (label->buddy() == pattern && label->text() == pattern->accessibleName()) labelled = true;
    QVERIFY(labelled);
    QCOMPARE(table->horizontalHeaderItem(4)->text(), QStringLiteral("変更後の名前"));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("ID一致"));
    QCOMPARE(table->item(0, 4)->text(), expected);
    QCOMPARE(apply->text(), QStringLiteral("表示名を変更"));
    QVERIFY(apply->isEnabled());
    QVERIFY(!dialog.renameOnDisk());
    QVERIFY(dialog.decisions().first().newPath.isEmpty());
    capture(dialog, QStringLiteral("rename"));

    // Switching to the file option only previews the new path. Don't run the rename.
    onDisk->click();
    QCOMPARE(apply->text(), QStringLiteral("ファイルをリネーム"));
    QCOMPARE(QFileInfo(dialog.decisions().first().newPath).fileName(), expected + QStringLiteral(".mov"));
    QVERIFY(file.exists());
}

void TestReviewUi::japaneseHoldAndFreezeOptions()
{
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    exporter::ExportSpec spec;
    spec.sourceA.metadata.resolution = QSize(1280, 720);
    spec.sourceA.rangeEndFrame = 115;
    spec.outputPath = QStringLiteral("原撮チェック.mp4");
    spec.burnIns.annotations = true;
    ui::ExportDialog dialog(spec);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* mode = dialog.findChild<QComboBox*>(QStringLiteral("BurnInAfterNote"));
    auto* frames = dialog.findChild<QSpinBox*>(QStringLiteral("BurnInAfterFrames"));
    QVERIFY(mode && frames);
    QCOMPARE(mode->currentText(), QStringLiteral("そのまま再生"));
    mode->setCurrentText(QStringLiteral("描き込み・メモをホールド"));
    QVERIFY(frames->isEnabled());
    frames->setValue(2);
    QCOMPARE(dialog.burnIns().annotationHoldFrames, 2);
    QCOMPARE(dialog.burnIns().annotationFreezeFrames, 0);
    capture(dialog, QStringLiteral("export-hold"));
    mode->setCurrentText(QStringLiteral("映像をフリーズ"));
    QCOMPARE(dialog.burnIns().annotationHoldFrames, 0);
    QCOMPARE(dialog.burnIns().annotationFreezeFrames, 2);
}

void TestReviewUi::imageExportOptions_data()
{
    QTest::addColumn<bool>("sequence");
    QTest::addColumn<bool>("jpeg");
    QTest::addColumn<QString>("typedSuffix");
    QTest::newRow("single-png") << false << false << QString();
    QTest::newRow("single-jpg") << false << true << QString();
    QTest::newRow("explicit-jpeg") << false << true << QStringLiteral(".JPEG");
    QTest::newRow("sequence-png") << true << false << QString();
    QTest::newRow("sequence-jpg") << true << true << QString();
}

void TestReviewUi::imageExportOptions()
{
    QFETCH(bool, sequence);
    QFETCH(bool, jpeg);
    QFETCH(QString, typedSuffix);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    const bool previous = qApp->testAttribute(Qt::AA_DontUseNativeDialogs);
    qApp->setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard([previous] { qApp->setAttribute(Qt::AA_DontUseNativeDialogs, previous); });

    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(
        QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv")));
    project.setActiveIndex(0);
    auto& entry = project.mutableEntries().first();
    const qint64 first = sequence ? 20 : 0;
    entry.playbackRange = {first, first + 2, true};
    annotation::FrameAnnotation mark;
    mark.frame = first;
    mark.notes = {{1, QStringLiteral("ここで目を開く"), QStringLiteral("チェック"), 0, false}};
    entry.annotations.setFrame(mark);
    const QString projectPath = dir.filePath(QStringLiteral("チェック.atkproj"));
    QVERIFY(project::ProjectSerializer::save(project, projectPath).ok);
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(projectPath));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), playback::PlayerState::Ready, 10000);
    auto* action = window.findChild<QAction*>(sequence ? QStringLiteral("file.exportImageSequence")
                                                       : QStringLiteral("file.exportCurrentFrame"));
    QVERIFY(action && action->isEnabled());
    const QString stem = QStringLiteral("atk_export_120f");
    const QString folder = dir.filePath(stem + (jpeg ? QStringLiteral("_frames_jpg") : QStringLiteral("_frames")));
    const QString filename = QStringLiteral("修正指示") + typedSuffix;
    const QString extension = jpeg ? QStringLiteral(".jpg") : QStringLiteral(".png");
    const QString path = sequence ? folder : dir.filePath(typedSuffix.isEmpty() ? filename + extension : filename);

    // Exercise the menu, picker and actual export worker together. Always
    // dismiss unexpected modal dialogs so a failed check cannot strand CI.
    int stage = 0;
    QTimer driver;
    connect(&driver, &QTimer::timeout, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto close = qScopeGuard([dialog] { dialog->reject(); });
        if (stage == 0) {
            auto* picker = qobject_cast<QFileDialog*>(dialog);
            QVERIFY(picker);
            if (sequence) {
                QCOMPARE(picker->fileMode(), QFileDialog::Directory);
                picker->setDirectory(dir.path());
            } else {
                QCOMPARE(picker->selectedNameFilter(), QStringLiteral("PNG画像 (*.png)"));
                const auto jpg = QStringLiteral("JPG画像 (*.jpg *.jpeg)");
                QVERIFY(picker->nameFilters().contains(jpg));
                if (jpeg && typedSuffix.isEmpty()) {
                    picker->selectNameFilter(jpg);
                    QCOMPARE(picker->selectedNameFilter(), jpg);
                }
                auto* edit = picker->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
                QVERIFY(edit);
                edit->setText(filename);
                QCOMPARE(picker->selectedFiles(), QStringList{dir.filePath(filename)});
            }
        } else {
            QCOMPARE(stage, 1);
            QCOMPARE(dialog->objectName(), QStringLiteral("ImageExportDialog"));
            auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("ImageExportFormat"));
            auto* quality = dialog->findChild<QSpinBox*>(QStringLiteral("JpegQuality"));
            auto* slider = dialog->findChild<QSlider*>(QStringLiteral("JpegQualitySlider"));
            auto* notes = dialog->findChild<QCheckBox*>(QStringLiteral("BurnInNotes"));
            auto* summary = dialog->findChild<QLabel*>(QStringLiteral("ExportSummary"));
            QVERIFY(notes && notes->isChecked() && summary);
            QCOMPARE(combo != nullptr, sequence);
            if (sequence) {
                QCOMPARE(combo->currentText(), QStringLiteral("PNG"));
                QVERIFY(quality && !quality->isVisible());
                combo->setCurrentText(QStringLiteral("JPG"));
                QVERIFY(quality->isVisible());
                if (!jpeg) combo->setCurrentText(QStringLiteral("PNG"));
                QVERIFY(summary->text().startsWith(jpeg ? QStringLiteral("21〜23コマ目　JPG画像　3枚")
                                                        : QStringLiteral("21〜23コマ目　PNG画像　3枚")));
            }
            QVERIFY2(summary->text().contains(QDir::toNativeSeparators(path)), qPrintable(summary->text()));
            QCOMPARE(quality && quality->isVisible(), jpeg);
            if (jpeg) {
                QVERIFY(slider);
                QCOMPARE(quality->minimum(), 1);
                QCOMPARE(quality->maximum(), 100);
                QCOMPARE(quality->value(), 90);
                slider->setValue(72);
                QCOMPARE(quality->value(), 72);
                quality->setValue(85);
                QCOMPARE(slider->value(), 85);
            }
            QCoreApplication::processEvents();
            auto* tracing = dialog->findChild<QComboBox*>(QStringLiteral("BurnInTracingPaper"));
            QVERIFY(tracing && tracing->height() >= tracing->minimumSizeHint().height());
            QVERIFY(notes->height() >= notes->minimumSizeHint().height());
            capture(*dialog, QStringLiteral("export-") + QString::fromLatin1(QTest::currentDataTag()));
        }
        ++stage;
        close.dismiss();
        dialog->accept();
    });
    driver.start(30);
    action->trigger();
    driver.stop();
    QCOMPARE(stage, 2);
    QTRY_VERIFY_WITH_TIMEOUT(!window.exportInProgress(), 15000);
    const QString file = sequence ? QDir(folder).filePath(stem + QStringLiteral("_0021") + extension) : path;
    if (sequence) QCOMPARE(QDir(folder).entryList(QDir::Files).size(), 3);
    QVERIFY2(QFileInfo::exists(file), qPrintable(file));
    QCOMPARE(QImageReader::imageFormat(file), jpeg ? QByteArray("jpeg") : QByteArray("png"));
    QVERIFY(!QImage(file).isNull());
}

void TestReviewUi::translatedUiAndPreferences()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("review.ini"));
    ui::ApplicationSettings prefs(path);
    QCOMPARE(prefs.language(), QStringLiteral("ja"));
    QVERIFY(prefs.frameStepAudioEnabled());
    QVERIFY(!prefs.reverseStepSound());
    QVERIFY(!prefs.hardwareDecodingEnabled());
    QVERIFY(prefs.footageOverlay().visible && prefs.footageOverlay().oneBased);
    QCOMPARE(prefs.footageOverlay().offset, 0);
    ui::Language language;
    QVERIFY(language.install(prefs.language()));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    {
        ui::MainWindow window(path);
        window.resize(1280, 760);
        window.show();
        auto* action = window.findChild<QAction*>(QStringLiteral("view.footageCounter"));
        auto* settings = window.findChild<QAction*>(QStringLiteral("edit.preferences"));
        auto* rename = window.findChild<QAction*>(QStringLiteral("file.renameFromRoster"));
        auto* onion = window.findChild<QAction*>(QStringLiteral("draw.ghosting"));
        auto* hold = window.findChild<QAction*>(QStringLiteral("draw.holdDrawings"));
        QVERIFY(action && settings && rename && onion && hold);
        QCOMPARE(rename->text(), QStringLiteral("担当者リストで一括リネーム…"));
        QCOMPARE(onion->text(), QStringLiteral("オニオンスキン"));
        QCOMPARE(hold->text(), QStringLiteral("描き込みをホールド"));
        QCOMPARE(action->text(), QStringLiteral("尺カウンター"));
        QCOMPARE(settings->text(), QStringLiteral("環境設定…"));
        QCOMPARE(action->shortcut(), QKeySequence(Qt::Key_F7));
        QVERIFY(action->isChecked());
        QCOMPARE(QCoreApplication::translate("atk::ui::MainWindow", "%n new clip(s) in the review folder:", nullptr, 3),
                 QStringLiteral("レビューのフォルダーに新しいクリップが3本あります。"));
        bool applied = false;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = window.findChild<ui::PreferencesDialog*>();
            QVERIFY(dialog);
            const auto close = qScopeGuard([&] { if (!applied) dialog->reject(); });
            QCOMPARE(dialog->windowTitle(), QStringLiteral("環境設定"));
            auto* tabs = dialog->findChild<QTabWidget*>();
            auto* base = dialog->findChild<QComboBox*>(QStringLiteral("FootageBase"));
            auto* offset = dialog->findChild<QSpinBox*>(QStringLiteral("FootageOffset"));
            auto* lang = dialog->findChild<QComboBox*>(QStringLiteral("InterfaceLanguage"));
            auto* reverse = dialog->findChild<QCheckBox*>(QStringLiteral("ReverseStepSound"));
            auto* hardware = dialog->findChild<QCheckBox*>(QStringLiteral("HardwareDecoding"));
            QVERIFY(tabs && base && offset && lang && reverse && hardware);
            QCOMPARE(base->currentText(), QStringLiteral("1始まり"));
            QCOMPARE(offset->value(), 0);
            for (int i = 0; i < tabs->count(); ++i) {
                tabs->setCurrentIndex(i);
                QCoreApplication::processEvents();
                capture(*dialog, QStringLiteral("preferences-%1").arg(i));
            }
            auto* query = dialog->findChild<QLineEdit*>(QStringLiteral("ShortcutSearch"));
            auto* table = dialog->findChild<QTableWidget*>(QStringLiteral("ShortcutTable"));
            auto* editor = dialog->findChild<QKeySequenceEdit*>(QStringLiteral("ShortcutEditor"));
            auto* reset = dialog->findChild<QPushButton*>(QStringLiteral("ResetSelectedShortcut"));
            QVERIFY(query && table && editor && reset);
            query->setText(QStringLiteral("再生／一時停止"));
            const int row = table->currentRow();
            QVERIFY(row >= 0 && !table->isRowHidden(row));
            QCOMPARE(table->item(row, 0)->data(Qt::UserRole).toString(), QStringLiteral("playback.playPause"));
            editor->setKeySequence(QKeySequence(Qt::Key_F12));
            query->setText(QStringLiteral("Ｆ１２"));
            QCOMPARE(table->currentRow(), row);
            query->setText(QStringLiteral("no matches here"));
            QVERIFY(!editor->isEnabled() && !reset->isEnabled());
            query->setText(QStringLiteral("space"));
            QCOMPARE(table->currentRow(), row);
            QCOMPARE(editor->keySequence(), QKeySequence(Qt::Key_F12));
            QTimer::singleShot(0, dialog, [] {
                if (auto* conflict = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    conflict->done(QMessageBox::Cancel);
            });
            editor->setKeySequence(QKeySequence(Qt::Key_F7));
            QCOMPARE(editor->keySequence(), QKeySequence(Qt::Key_F12));
            reset->click();
            QCOMPARE(editor->keySequence(), QKeySequence(Qt::Key_Space));
            query->clear();
            base->setCurrentIndex(1);
            offset->setValue(-35);
            reverse->setChecked(true);
            hardware->setChecked(true);
            lang->setCurrentIndex(lang->findData(QStringLiteral("en")));
            applied = true;
            dialog->accept();
        });
        settings->trigger();
        QVERIFY(applied);
        QVERIFY(window.playbackController()->reverseStepSound());
        QVERIFY(window.playbackController()->hardwareDecodingEnabled());
    }
    ui::ApplicationSettings reopened(path);
    QCOMPARE(reopened.language(), QStringLiteral("en"));
    QVERIFY(reopened.reverseStepSound());
    QVERIFY(reopened.hardwareDecodingEnabled());
    QVERIFY(!reopened.footageOverlay().oneBased);
    QCOMPARE(reopened.footageOverlay().offset, -35);
    QVERIFY(language.install(reopened.language()));
    ui::MainWindow english(path);
    QCOMPARE(english.findChild<QAction*>(QStringLiteral("view.footageCounter"))->text(),
             QStringLiteral("Footage Counter"));
}

void TestReviewUi::waveformLeavesTimeRulerClear_data()
{
    QTest::addColumn<QString>("file");
    QTest::addColumn<int>("width");
    QTest::newRow("fixture") << QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv") << 640;
    const auto sample = qEnvironmentVariable("ATK_LONG_TEST_MEDIA");
    if (!sample.isEmpty()) QTest::newRow("long") << sample << 0;
}

void TestReviewUi::waveformLeavesTimeRulerClear()
{
    QFETCH(QString, file);
    QFETCH(int, width);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow window(dir.filePath(QStringLiteral("waveform.ini")));
    window.resize(1280, 760);
    window.show();
    window.openMediaFile(file);
    auto* playback = window.playbackController();
    QTRY_VERIFY_WITH_TIMEOUT(playback->waveform().isComplete(), 10000);
    QVERIFY(!playback->waveform().isEmpty());
    auto* timeline = window.findChild<ui::TimelineWidget*>();
    QVERIFY(timeline);
    // At fit zoom even the short 120-frame fixture needs to show the time ruler.
    if (width) timeline->setFixedWidth(width);
    QCoreApplication::processEvents();
    const auto size = timeline->sizeHint();
    const auto badge = timeline->scrubFrameLabelRect();
    QVERIFY(!badge.isEmpty());
    capture(*timeline, width ? QStringLiteral("time-ruler-short") : QStringLiteral("time-ruler"));
    const auto withAudio = timeline->grab().toImage();
    timeline->setWaveform(nullptr);
    const auto withoutAudio = timeline->grab().toImage();
    QCOMPARE(timeline->sizeHint(), size);
    QCOMPARE(timeline->scrubFrameLabelRect(), badge);

    // All ink above the playhead badge with audio hidden is time text.
    // Find its actual bottom at this font and scale. Even loud peaks must
    // start below the last row, without hiding the waveform altogether.
    int lastText = -1;
    int firstPeak = withAudio.height();
    const int limit = qFloor(badge.top() * withAudio.devicePixelRatio());
    for (int y = 0; y < limit; ++y) {
        for (int x = 0; x < withAudio.width(); ++x) {
            if (withoutAudio.pixel(x, y) != ui::theme::panelBackground().rgb()) lastText = y;
            if (withAudio.pixel(x, y) != withoutAudio.pixel(x, y)) firstPeak = qMin(firstPeak, y);
        }
    }
    QVERIFY(lastText >= 0);
    QVERIFY(firstPeak < limit);
    QCOMPARE_GT(firstPeak, lastText);

    timeline->setWaveform(&playback->waveform());
    timeline->model()->setViewportRange(0, 47);
    QCOMPARE(timeline->sizeHint(), size);
    QCOMPARE(timeline->scrubFrameLabelRect(), badge);
    timeline->setCompact(true);
    const auto compact = timeline->grab().toImage();
    timeline->setWaveform(nullptr);
    QCOMPARE(timeline->grab().toImage(), compact);
}

void TestReviewUi::assignSourceFrameNumber()
{
    // The 12,345th picture in a check movie is frame 53 of the source.
    // Previous adjustments must not be added to the new number.
    ui::FootageOverlay options;
    options.offset = 37;
    ui::FootageMarkerDialog dialog(options, 12344, {24, 1}, nullptr);
    auto* number = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("QuickFootageNumber"));
    auto* preview = dialog.findChild<QLabel*>(QStringLiteral("QuickFootagePreview"));
    QVERIFY(number && preview);
    QCOMPARE(number->value(), 12382.0);
    number->setValue(53);
    QCOMPARE(dialog.marker().frame, 12344);
    QCOMPARE(dialog.marker().number, 53);
    QCOMPARE(preview->text(), QStringLiteral("053 / 02+05"));
    number->setValue(4);
    QCOMPARE(dialog.marker().number, 4);
    QCOMPARE(preview->text(), QStringLiteral("004 / 00+04"));
    number->setValue(-1);
    QCOMPARE(preview->text(), QStringLiteral("-001 / -00+01"));

    for (const auto offset : {std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}) {
        options.offset = offset;
        ui::FootageMarkerDialog limit(options, 12344, {24, 1}, nullptr);
        QCOMPARE(limit.marker().number, 12345LL + offset);
    }
}

void TestReviewUi::quickFootageMarker()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("quick-offset.ini"));
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow window(path);
    window.resize(1280, 760);
    window.show();
    auto* action = window.findChild<QAction*>(QStringLiteral("view.adjustFootageOffset"));
    QVERIFY(action && !action->isEnabled());
    window.openMediaFile(QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv"));
    auto* playback = window.playbackController();
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 0, 5000);
    playback->seekFrame(23);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 23, 5000);
    QVERIFY(action->isEnabled() && action->text().contains(QStringLiteral("Nコマ目")));
    QCOMPARE(action->shortcut(), QKeySequence(QStringLiteral("Shift+F")));
    auto* viewer = window.viewerA();
    const auto image = viewer->grab().toImage();
    const auto picture = playback->currentVideoFrame();
    const auto saved = [&] { return ui::ApplicationSettings(path).footageOverlay(); };
    const auto editor = [&] { return window.findChild<ui::FootageMarkerDialog*>(); };
    const auto spin = [&] { return editor()->findChild<QDoubleSpinBox*>(QStringLiteral("QuickFootageNumber")); };

    window.activateWindow();
    QTRY_VERIFY(window.isActiveWindow());
    QTest::keyClick(&window, Qt::Key_F, Qt::ShiftModifier);
    QTRY_VERIFY(editor());
    QTRY_VERIFY(spin() && spin()->hasFocus());
    auto* preview = editor()->findChild<QLabel*>(QStringLiteral("QuickFootagePreview"));
    QVERIFY(preview && preview->text() == QStringLiteral("024 / 01+00"));
    QCOMPARE(spin()->value(), 24.0);
    QTest::keyClicks(spin(), "53");
    QCOMPARE(spin()->value(), 53.0);
    QCOMPARE(editor()->marker().number, 53);
    auto* label = editor()->findChild<QLineEdit*>(QStringLiteral("FootageMarkerLabel"));
    QVERIFY(label);
    label->setText(QStringLiteral("C101"));
    QCOMPARE(preview->text(), QStringLiteral("053 / 02+05"));
    QVERIFY(viewer->grab().toImage() != image);
    QCOMPARE(saved().offset, 0);
    QTest::keyClick(spin(), Qt::Key_Up);
    QCOMPARE(spin()->value(), 54.0);
    QTest::keyClick(spin(), Qt::Key_Down);
    QCOMPARE(spin()->value(), 53.0);
    const auto markers = [&]() -> const timeline::FootageMarkers& {
        return window.project()->entries().at(window.project()->activeIndex()).footageMarkers;
    };
    QVERIFY(markers().isEmpty());
    capture(*editor(), QStringLiteral("quick-marker"));
    QTest::keyClick(spin(), Qt::Key_Escape);
    QTRY_VERIFY(!editor());
    QCOMPARE(saved().offset, 0);
    QCOMPARE(viewer->grab().toImage(), image);
    QVERIFY(markers().isEmpty());

    const auto visible = viewer->transform().imageRect().intersected(viewer->rect());
    const auto inside = visible.bottomRight() - QPointF(54, 24) * (visible.height() / 1080.0);
    QTest::mouseDClick(viewer, Qt::LeftButton, Qt::NoModifier, inside.toPoint());
    QTRY_VERIFY(editor());
    QTRY_VERIFY(spin() && spin()->hasFocus());
    QTest::keyClicks(spin(), "4");
    QCOMPARE(spin()->value(), 4.0);
    QCOMPARE(editor()->findChild<QLabel*>(QStringLiteral("QuickFootagePreview"))->text(),
             QStringLiteral("004 / 00+04"));
    QTest::keyClick(spin(), Qt::Key_Return);
    QTRY_VERIFY(!editor());
    QCOMPARE(saved().offset, 0);
    QVERIFY(markers().at(23));
    QCOMPARE(markers().at(23)->number, 4);
    QCOMPARE(playback->currentVideoFrame().ptsUs, picture.ptsUs);
    QCOMPARE(playback->currentVideoFrame().image, picture.image);

    auto* full = window.findChild<QAction*>(QStringLiteral("view.toggleVideoFullScreen"));
    QVERIFY(full);
    window.activateWindow();
    QTRY_COMPARE_WITH_TIMEOUT(QApplication::activeWindow(), &window, 1500);
    QTest::keyClick(&window, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
    QTRY_VERIFY(window.isVideoFullScreen());
    auto* screen = viewer->window();
    QCOMPARE(screen->objectName(), QStringLiteral("VideoFullscreenWindow"));
    QTRY_COMPARE_WITH_TIMEOUT(QApplication::activeWindow(), screen, 1500);
    QTest::keyClick(viewer, Qt::Key_F, Qt::ShiftModifier);
    QTRY_VERIFY(editor());
    QCOMPARE(editor()->parentWidget(), screen);
    QVERIFY(editor()->findChild<QPushButton*>(QStringLiteral("DeleteFootageMarker")));
    QCOMPARE(spin()->value(), 4.0);
    spin()->setValue(24);
    QTest::keyClick(spin(), Qt::Key_Escape);
    QTRY_VERIFY(!editor());
    QVERIFY(window.isVideoFullScreen());
    QCOMPARE(saved().offset, 0);
    QVERIFY(markers().at(23));
    QCOMPARE(markers().at(23)->number, 4);
    full->trigger();
    QTRY_VERIFY(!window.isVideoFullScreen());
    auto* toggle = window.findChild<QAction*>(QStringLiteral("view.footageCounter"));
    QVERIFY(toggle && toggle->isChecked());
    toggle->trigger();
    action->trigger();
    QTRY_VERIFY(editor());
    QTest::keyClicks(spin(), "12");
    QTest::keyClick(spin(), Qt::Key_Return);
    QTRY_VERIFY(!editor());
    QCOMPARE(saved().offset, 0);
    QCOMPARE(markers().at(23)->number, 12);
    QVERIFY(!saved().visible && !toggle->isChecked());
    QCOMPARE(playback->currentVideoFrame().frameIndex, 23);

    // A neighbouring picture increments the assigned number even when hidden.
    // It starts a new interval, leaving the previous boundary untouched.
    playback->seekFrame(24);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 24, 5000);
    action->trigger();
    QTRY_VERIFY(editor());
    QCOMPARE(spin()->value(), 13.0);
    QVERIFY(!editor()->findChild<QPushButton*>(QStringLiteral("DeleteFootageMarker")));
    spin()->setValue(1);
    QTest::keyClick(spin(), Qt::Key_Return);
    QTRY_VERIFY(!editor());
    QCOMPARE(markers().items().size(), 2);
    QCOMPARE(markers().at(23)->number, 12);
    QCOMPARE(markers().at(24)->number, 1);
    action->trigger();
    QTRY_VERIFY(editor());
    auto* remove = editor()->findChild<QPushButton*>(QStringLiteral("DeleteFootageMarker"));
    QVERIFY(remove);
    remove->click();
    QTRY_VERIFY(!editor());
    QCOMPARE(markers().items().size(), 1);
    QCOMPARE(markers().active(24)->number, 12);
    QCOMPARE(saved().offset, 0);

    // Shift+F must still type a letter while entering review notes.
    auto* notes = window.findChild<QToolButton*>(QStringLiteral("NotesToggleButton"));
    auto* composer = window.findChild<QPlainTextEdit*>(QStringLiteral("NotesComposer"));
    QVERIFY(notes && composer);
    window.activateWindow();
    notes->click();
    composer->setFocus();
    QTRY_VERIFY(composer->hasFocus());
    QTest::keyClick(composer, Qt::Key_F, Qt::ShiftModifier);
    QVERIFY(!editor());
    QCOMPARE(composer->toPlainText().toUpper(), QStringLiteral("F"));
    QTest::keyClick(composer, Qt::Key_Left, Qt::ShiftModifier);
    QCOMPARE(composer->textCursor().selectedText().toUpper(), QStringLiteral("F"));
    QCOMPARE(playback->navigationFrame(), 24);
    QTest::keyClick(composer, Qt::Key_Right, Qt::ShiftModifier);
    QVERIFY(!composer->textCursor().hasSelection());
    QCOMPARE(playback->navigationFrame(), 24);
    const auto range = window.project()->entries().first().playbackRange;
    QTest::keyClicks(composer, "io[]");
    QCOMPARE(composer->toPlainText().toUpper(), QStringLiteral("FIO[]"));
    QCOMPARE(window.project()->entries().first().playbackRange, range);
}

void TestReviewUi::counterIsIndependentOfImageTransform()
{
    media::VideoFrame frame;
    frame.image = QImage(640, 360, QImage::Format_RGB32);
    frame.image.fill(Qt::white);
    frame.width = 640;
    frame.height = 360;
    frame.frameIndex = 23;
    const auto pixels = frame.image.copy();
    ui::ViewerWidget viewer;
    viewer.resize(640, 360);
    viewer.setFrame(frame);
    viewer.show();
    viewer.setVideoOnlyPresentation(true);
    const auto clean = viewer.grab().toImage();
    const media::FrameRate rate{24, 1};
    viewer.setFootageOverlay({}, rate);
    const auto visible = viewer.grab().toImage();
    QVERIFY(clean != visible);
    const QRect leftHalf(0, 0, clean.width() / 2, clean.height());
    QCOMPARE(clean.copy(leftHalf), visible.copy(leftHalf));
    viewer.setFlipHorizontal(true);
    // Zoom is measured in physical pixels. Keep the white picture larger
    // than the viewport even for a 200% or higher desktop scale.
    viewer.zoomToPercent(180 * viewer.devicePixelRatioF());
    QCOMPARE(viewer.grab().toImage(), visible);
    ui::FootageOverlay options;
    options.left = true;
    viewer.setFootageOverlay(options, rate);
    const auto left = viewer.grab().toImage();
    QVERIFY(left != visible && left != clean);
    QCOMPARE(frame.image, pixels);
    QSignalSpy requests(&viewer, &ui::ViewerWidget::footageOffsetRequested);
    QSignalSpy fullScreen(&viewer, &ui::ViewerWidget::videoFullScreenRequested);
    const QPoint corner(18, viewer.height() - 8); // inside the scaled 640 × 360 readout
    QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::NoModifier, corner);
    QTest::mouseRelease(&viewer, Qt::LeftButton, Qt::NoModifier, corner);
    QCOMPARE(requests.count(), 1);
    QVERIFY(!viewer.transform().isFit());
    viewer.setAnnotateMode(true);
    QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::NoModifier, corner);
    QTest::mouseRelease(&viewer, Qt::LeftButton, Qt::NoModifier, corner);
    viewer.setAnnotateMode(false);
    QCOMPARE(requests.count(), 1);
    QCOMPARE(fullScreen.count(), 0);
    QVERIFY(!viewer.transform().isFit());
    QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::NoModifier, viewer.rect().center());
    QTest::mouseRelease(&viewer, Qt::LeftButton);
    QCOMPARE(fullScreen.count(), 1);
    QVERIFY(!viewer.transform().isFit());
    // The old fixed-pixel box extended above today's small readout.
    QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::NoModifier, QPoint(26, viewer.height() - 22));
    QTest::mouseRelease(&viewer, Qt::LeftButton);
    QCOMPARE(requests.count(), 1);
    QCOMPARE(fullScreen.count(), 2);
    options.visible = false;
    viewer.setFootageOverlay(options, rate);
    viewer.zoomToPercent(180 * viewer.devicePixelRatioF());
    QTest::mouseDClick(&viewer, Qt::LeftButton, Qt::NoModifier, corner);
    QTest::mouseRelease(&viewer, Qt::LeftButton, Qt::NoModifier, corner);
    QCOMPARE(requests.count(), 1);
    QCOMPARE(fullScreen.count(), 3);
    QVERIFY(!viewer.transform().isFit());
    options.visible = true;
    options.oneBased = false;
    ui::FootageMarkerDialog zero(options, 8, {24000, 1001}, &viewer);
    auto* number = zero.findChild<QDoubleSpinBox*>(QStringLiteral("QuickFootageNumber"));
    QVERIFY(number);
    number->setValue(0);
    QCOMPARE(zero.marker().number, 0);
    QCOMPARE(zero.findChild<QLabel*>(QStringLiteral("QuickFootagePreview"))->text(),
             QStringLiteral("000 / 00+00"));
    ui::ComparisonCompositeWidget composite;
    composite.resize(640, 360);
    composite.setFrameA(frame);
    composite.setFrameB(frame);
    composite.setMode(playback::CompareLayout::Blend);
    composite.show();
    const auto comparisonClean = composite.grab().toImage();
    composite.setFootageOverlay({}, rate);
    QVERIFY(comparisonClean != composite.grab().toImage());
    composite.setFrameA({});
    composite.setFrameB({});
    QVERIFY(comparisonClean != composite.grab().toImage());
}

void TestReviewUi::notesStayInFrontOfCounter()
{
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    media::VideoFrame frame;
    frame.width = 1920;
    frame.height = 1080;
    frame.frameIndex = 47;
    frame.image = QImage(frame.width, frame.height, QImage::Format_RGB32);
    frame.image.fill(Qt::white);

    exporter::ReviewNotesSource source;
    source.spec.sourceA.metadata.frameRate = {24, 1};
    auto& counter = source.counter;
    QVERIFY(counter.markers.change({}, timeline::FootageMarker{0, 1, "C023"}));
    QCOMPARE(source.animationLabel(47), QStringLiteral("C023  048 / 02+00"));

    annotation::FrameAnnotation overlay;
    overlay.frame = frame.frameIndex;
    QImage plain = frame.image;
    source.paintReview(plain, overlay, true);
    auto ink = [](const QImage& image, QRgb color) {
        int pixels = 0;
        for (int y = image.height() * 9 / 10; y < image.height(); ++y)
            for (int x = image.width() * 4 / 5; x < image.width(); ++x)
                if (image.pixel(x, y) == color) ++pixels;
        return pixels;
    };
    auto darkBox = [](const QImage& image) {
        QRect rect;
        for (int y = image.height() * 4 / 5; y < image.height(); ++y)
            for (int x = image.width() * 3 / 4; x < image.width(); ++x)
                if (qGray(image.pixel(x, y)) < 160) rect |= QRect(x, y, 1, 1);
        return rect;
    };
    const auto full = darkBox(plain);
    QCOMPARE(counter.fontSize, 20);
    // At 1920 x 1080 retain the original player's 20 px text, 10 px
    // outer margin and 8 px total vertical padding.
    QVERIFY(full.height() >= 25 && full.height() < 40);
    QVERIFY(qAbs(full.right() + 11 - frame.width) <= 1);
    QVERIFY(qAbs(full.bottom() + 11 - frame.height) <= 1);
    ui::ViewerWidget viewer;
    viewer.setFrame(frame);
    viewer.setVideoOnlyPresentation(true);
    viewer.setFootageOverlay(counter, source.spec.sourceA.metadata.frameRate);
    viewer.setAnnotationsVisible(true);
    viewer.show();
    for (int width : {640, 960, 1280, 1920}) {
        viewer.resize(width, width * 9 / 16);
        viewer.resetNavigationToFit();
        auto shot = viewer.grab().toImage();
        const qreal scale = double(shot.width()) / frame.width;
        const auto box = darkBox(shot);
        QVERIFY(qAbs(box.left() - full.left() * scale) <= 1.5);
        QVERIFY(qAbs(box.top() - full.top() * scale) <= 1.5);
        QVERIFY(qAbs(box.width() - full.width() * scale) <= 1.5);
        QVERIFY(qAbs(box.height() - full.height() * scale) <= 1.5);
        capture(viewer, QStringLiteral("readout-%1").arg(width));
    }

    overlay = counterAnnotations();
    viewer.setAnnotationFrame(overlay);
    for (bool show : {true, false}) {
        counter.visible = show;
        viewer.setFootageOverlay(counter, source.spec.sourceA.metadata.frameRate);
        QImage picture = frame.image;
        source.paintReview(picture, overlay, show);
        const auto key = show ? QStringLiteral("on") : QStringLiteral("off");
        const auto path = qEnvironmentVariable("ATK_PROOF_DIR");
        if (!path.isEmpty()) QVERIFY(picture.save(QDir(path).filePath("picture-" + key + ".png")));
        const auto check = [&](const QImage& image) {
            for (auto color : {Qt::red, Qt::magenta, Qt::blue, Qt::green})
                QVERIFY(ink(image, QColor(color).rgb()) >= 10);
            const int x = qRound(image.width() * 0.96);
            int band = 0;
            for (int y = qRound(image.height() * 0.965); y < image.height(); ++y)
                if (qGray(image.pixel(x, y)) < 160) ++band;
            QCOMPARE(band > 0, show);
        };
        check(picture);
        viewer.setAnnotateMode(false);
        capture(viewer, "viewer-" + key);
        check(viewer.grab().toImage());
        viewer.setAnnotateMode(true);
        viewer.setTracingPaper(100);
        check(viewer.grab().toImage());
        viewer.setTracingPaper(0);
    }
    // Removing the ink restores the identical counter in the cached path.
    counter.visible = true;
    viewer.setFootageOverlay(counter, source.spec.sourceA.metadata.frameRate);
    viewer.setAnnotationFrame({});
    if (qFuzzyCompare(viewer.devicePixelRatioF(), 1.0))
        QCOMPARE(darkBox(viewer.grab().toImage()), full);
}

void TestReviewUi::counterInNativePdfPictures()
{
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir target(qEnvironmentVariable("ATK_PROOF_DIR", dir.path()));
    exporter::ReviewNotesSource source;
    auto& input = source.spec.sourceA;
    input.path = QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_sync_10s.mkv");
    input.metadata.frameRate = {24, 1};
    input.metadata.resolution = {1920, 1080};
    input.rangeEndFrame = 239;
    auto overlay = counterAnnotations();
    overlay.notes = {{5, QStringLiteral("カウンター付近の指示を確認"), QStringLiteral("演出"), 1}};
    source.spec.annotations.setFrame(overlay);
    QVERIFY(source.counter.markers.change({}, timeline::FootageMarker{0, 1, "C023"}));

    auto write = [&](const QString& name, const QVector<exporter::ReviewNotesSource>& sources,
                     bool show, bool animation, bool timecode) {
        exporter::ReviewNotesOptions options;
        options.includeFootage = show;
        options.animationFrames = animation;
        options.includeSourceTimecode = timecode;
        // Compare the single-frame pixels on white, then check the
        // counter and EDL clearance on actual decoded pictures in the list.
        options.tracingPaperPercent = sources.size() > 1 ? 25 : 100;
        options.imagePriority = options.combineClips = sources.size() > 1;
        options.outputPath = target.filePath(name + ".pdf");
        exporter::ReviewNotesDocument header;
        header.projectName = QStringLiteral("尺カウンターの確認");
        header.clipName = name;
        exporter::ReviewNotesJob job(sources, header, options);
        QSignalSpy complete(&job, &exporter::ReviewNotesJob::completed);
        QSignalSpy failed(&job, &exporter::ReviewNotesJob::failed);
        job.start();
        QTRY_VERIFY_WITH_TIMEOUT(!complete.isEmpty() || !failed.isEmpty(), 30000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
        QFile file(options.outputPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QString error;
        QVERIFY2(exporter::ReviewNotesPdfWriter::verifyBytes(file.readAll(), &error, {QSize(1920, 1080)}),
                 qPrintable(error));
    };
    source.counter.visible = false;
    write("counter-on", {source}, true, true, true);
    source.counter.visible = true;
    write("counter-off", {source}, false, true, false);
    write("counter-source", {source}, false, false, false);

    source.clipLabel = "C023";
    auto guide = source;
    guide.clipLabel = "ALL01";
    guide.counter = {};
    guide.counter.reserveBurnIn = true;
    timeline::FootageMarker incoming{47, 1, "C025", true};
    incoming.outgoing = timeline::FootageOverlap{4, 81, "C024"};
    QVERIFY(guide.counter.markers.change({}, incoming));
    auto plain = source;
    plain.counter = {};
    plain.clipLabel = "C026";
    auto leader = plain;
    leader.clipLabel = "C027";
    leader.counter.leaderFrames = 56;
    auto silent = plain;
    silent.clipLabel = "ALL02";
    QVERIFY(silent.counter.markers.change({}, timeline::FootageMarker{0, 1, {}, true, true}));
    write("counter-list", {source, guide, plain, leader, silent}, true, true, true);
}

void TestReviewUi::portableCopyReopensMovedProject()
{
    const auto sample = qEnvironmentVariable("ATK_PROOF_MEDIA",
                                            QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv"));
    if (!QFileInfo::exists(sample)) QSKIP("Build atk_test_media first.");
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir base(dir.path());
    const QDir original(base.filePath(QStringLiteral("ATK JP")));
    const QDir moved(base.filePath(QStringLiteral("移動先 JP")));
    const auto clip = QStringLiteral("作品/素材/カット 01.") + QFileInfo(sample).suffix();
    const auto projectFile = QStringLiteral("作品/確認.atkproj");
    QVERIFY(original.mkpath(QStringLiteral("作品/素材")));
    QVERIFY(QFile(original.filePath(QStringLiteral("portable.flag"))).open(QIODevice::WriteOnly));
    QVERIFY(QFile::copy(sample, original.filePath(clip)));
    {
        const auto ini = ui::ApplicationSettings::portableIniPath(original.path());
        QVERIFY(ui::ApplicationSettings::preparePortableStorage(ini));
        project::Project review;
        review.addSource(std::make_shared<media::MediaSource>(original.filePath(clip)));
        QVERIFY(project::ProjectSerializer::save(review, original.filePath(projectFile)).ok);
        ui::ApplicationSettings settings(ini);
        settings.addRecentProject(original.filePath(projectFile));
        settings.setReopenLastProject(true);
        settings.sync();
    }
    QVERIFY(base.rename(original.path(), moved.path()));
    const auto ini = ui::ApplicationSettings::portableIniPath(moved.path());
    ui::MainWindow window(ini);
    window.show();
    QVERIFY(window.reopenLastProjectIfEnabled());
    QCOMPARE(window.project()->entries().size(), 1);
    QCOMPARE(window.project()->entries().first().source->filePath(), moved.filePath(clip));
    auto* playback = window.playbackController();
    QTRY_VERIFY_WITH_TIMEOUT(playback->currentVideoFrame().isValid(), 5000);
    playback->seekFrame(23);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 23, 5000);
    QCOMPARE(ui::ApplicationSettings(ini).lastProjectPath(), moved.filePath(projectFile));
}

void TestReviewUi::counterFollowsDisplayedFrame_data()
{
    QTest::addColumn<QString>("file");
    QTest::newRow("fixture") << QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv");
    QTest::newRow("30fps") << QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_compare_30fps.mkv");
    // Optional proof clip with audio and at least 53 pictures.
    const auto sample = qEnvironmentVariable("ATK_PROOF_MEDIA");
    if (!sample.isEmpty()) QTest::newRow("sample") << sample;
}

void TestReviewUi::counterFollowsDisplayedFrame()
{
    QFETCH(QString, file);
    if (!QFileInfo::exists(file)) QSKIP("Build atk_test_media first.");
    QTemporaryDir dir;
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.resize(1280, 760);
    window.show();
    window.openMediaFile(file);
    auto* playback = window.playbackController();
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 0, 5000);
    auto* counter = window.findChild<QAction*>(QStringLiteral("view.footageCounter"));
    auto* full = window.findChild<QAction*>(QStringLiteral("view.toggleVideoFullScreen"));
    QVERIFY(counter && full);
    QVERIFY(counter->isChecked());
    // Even a one-frame trim must be apparent in the transport.
    auto* rangeToggle = window.inOutToggle();
    QCOMPARE(rangeToggle->text(), QStringLiteral("全尺"));
    const auto last = playback->metadata().frameCount - 1;
    playback->setPlaybackRange(0, last - 1);
    QCOMPARE(rangeToggle->text(), QStringLiteral("区間"));
    QVERIFY(rangeToggle->isChecked());
    rangeToggle->click();
    QCOMPARE(rangeToggle->text(), QStringLiteral("全尺・区間保持"));
    rangeToggle->click();
    QCOMPARE(rangeToggle->text(), QStringLiteral("区間"));
    rangeToggle->click();
    QVERIFY(rangeToggle->isEnabled());
    playback->clearPlaybackRange();
    QCOMPARE(rangeToggle->text(), QStringLiteral("全尺"));
    QVERIFY(!rangeToggle->isEnabled());
    QVERIFY(!playback->isPlaying());
    playback->setPlaybackSpeed(0.5);
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("0.5倍")));
    QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("音声なし")));
    QVERIFY(!window.statusBar()->currentMessage().contains(QStringLiteral("再生中")));
    playback->setPlaybackSpeed(1.0);
    // Check the real frame-number field against the 24 fps counter example.
    auto* number = window.findChild<QSpinBox*>(QStringLiteral("CurrentFrameNumber"));
    QVERIFY(number && number->isEnabled());
    window.activateWindow();
    number->setFocus();
    QTRY_VERIFY(number->hasFocus());
    QTest::keyClick(number, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClicks(number, "23");
    QTest::keyClick(number, Qt::Key_Return);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 22, 5000);
    QTRY_VERIFY(!number->hasFocus());
    QTest::keyClick(&window, Qt::Key_Right);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 23, 5000);
    QCOMPARE(number->value(), 24);
    QVERIFY(playback->isFrameStepAudioEnabled());
    QSignalSpy requests(playback, &atk::playback::PlaybackController::reviewAudioRequested);
    QTest::keyClick(&window, Qt::Key_Right);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 24, 5000);
    QTest::keyClick(&window, Qt::Key_Left);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 23, 5000);
    QCOMPARE(requests.count(), 2);
    QVERIFY(!requests.last().at(1).toBool());
    QCOMPARE(requests.last().at(0).toLongLong(), playback->currentVideoFrame().ptsUs);
    // The player can be reparented after styling. Both the localized "Fit"
    // and the rate must still have room for their text, icon and menu arrow.
    for (const auto& buttonName : {"TransportSpeedButton", "TransportZoomButton"}) {
        const auto* button = window.findChild<QToolButton*>(QString::fromLatin1(buttonName));
        QVERIFY(button);
        QVERIFY2(button->width() >= button->sizeHint().width(), buttonName);
    }
    capture(window, QStringLiteral("player-024"));
    auto* back = window.findChild<QAction*>(QStringLiteral("playback.stepBackFive"));
    auto* forward = window.findChild<QAction*>(QStringLiteral("playback.stepForwardFive"));
    QVERIFY(back && forward && back->isEnabled() && forward->isEnabled());
    QCOMPARE(back->text(), QStringLiteral("5コマ戻す"));
    QCOMPARE(forward->text(), QStringLiteral("5コマ進める"));
    QVERIFY(back->autoRepeat() && forward->autoRepeat());
    requests.clear();
    QTest::keyClick(&window, Qt::Key_Right, Qt::ShiftModifier);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 28, 5000);
    QCOMPARE(number->value(), 29);
    QCOMPARE(requests.size(), 1);
    QCOMPARE(requests.last().at(0).toLongLong(), playback->currentVideoFrame().ptsUs);
    capture(window, QStringLiteral("player-029"));
    QTest::keyClick(&window, Qt::Key_Left, Qt::ShiftModifier);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 23, 5000);
    QCOMPARE(number->value(), 24);
    QCOMPARE(requests.size(), 2);
    QCOMPARE(requests.last().at(0).toLongLong(), playback->currentVideoFrame().ptsUs);
    window.findChild<QAction*>(QStringLiteral("help.userGuide"))->trigger();
    QTRY_VERIFY(visibleGuide());
    QCOMPARE(playback->currentVideoFrame().frameIndex, 23);
    window.activateWindow();
    QTRY_VERIFY(window.isActiveWindow());
    QTest::keyClick(&window, Qt::Key_Right);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 24, 5000);
    QVERIFY(visibleGuide());
    QTest::keyClick(&window, Qt::Key_Left);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 23, 5000);
    visibleGuide()->close();
    const auto frame = playback->currentVideoFrame();
    const auto withOverlay = window.grab().toImage();
    QTest::keyClick(&window, Qt::Key_F7);
    QTRY_VERIFY(!counter->isChecked());
    QVERIFY(window.grab().toImage() != withOverlay);
    QCOMPARE(playback->currentVideoFrame().frameIndex, 23);
    QCOMPARE(playback->currentVideoFrame().ptsUs, frame.ptsUs);
    QCOMPARE(playback->currentVideoFrame().image, frame.image);
    counter->trigger();
    playback->seekFrame(52);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 52, 5000);
    capture(window, QStringLiteral("player-053"));
    auto* settings = window.findChild<QAction*>(QStringLiteral("edit.preferences"));
    QVERIFY(settings);
    bool previewed = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = window.findChild<ui::PreferencesDialog*>();
        QVERIFY(dialog);
        const auto close = qScopeGuard([&] { dialog->reject(); });
        auto* tabs = dialog->findChild<QTabWidget*>();
        auto* preview = dialog->findChild<QWidget*>(QStringLiteral("FootagePreview"));
        auto* offset = dialog->findChild<QSpinBox*>(QStringLiteral("FootageOffset"));
        auto* base = dialog->findChild<QComboBox*>(QStringLiteral("FootageBase"));
        QVERIFY(tabs && preview && offset && base);
        tabs->setCurrentIndex(2);
        QCoreApplication::processEvents();
        capture(*dialog, QStringLiteral("counter-preview"));
        const auto initial = preview->grab().toImage();
        auto* title = dialog->findChild<QLabel*>(QStringLiteral("FootagePreviewTitle"));
        const auto count = [&](qint64 n) { return timeline::timecode::footageCount(n, playback->metadata().frameRate); };
        QVERIFY(title && title->text().endsWith(count(53)));
        base->setCurrentIndex(1);
        QVERIFY(title->text().endsWith(count(52)));
        QVERIFY(preview->grab().toImage() != initial);
        offset->setValue(1);
        QVERIFY(title->text().endsWith(count(53)));
        QCOMPARE(preview->grab().toImage(), initial);
        offset->setValue(-70);
        QVERIFY(preview->grab().toImage() != initial);
        previewed = true;
    });
    settings->trigger();
    QVERIFY(previewed);
    QCOMPARE(playback->currentVideoFrame().frameIndex, 52);
    QCOMPARE(ui::ApplicationSettings(dir.filePath(QStringLiteral("settings.ini"))).footageOverlay().offset, 0);
    // Let the closing Preferences dialog hand keyboard focus back to the
    // player before entering the video-only window via its shortcut.
    window.activateWindow();
    QTRY_COMPARE_WITH_TIMEOUT(QApplication::activeWindow(), &window, 1500);
    QTest::keyClick(&window, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
    QTRY_VERIFY(window.isVideoFullScreen());
    auto* video = window.findChild<QWidget*>(QStringLiteral("VideoFullscreenWindow"));
    QVERIFY(video);
    const auto before = video->grab().toImage();
    counter->trigger();
    QVERIFY(video->grab().toImage() != before);
    counter->trigger();
    QCOMPARE(playback->currentVideoFrame().frameIndex, 52);
    QTRY_COMPARE_WITH_TIMEOUT(QApplication::activeWindow(), video, 1500);
    QTest::keyClick(window.viewerA(), Qt::Key_Left, Qt::ShiftModifier);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 47, 5000);
    QTest::keyClick(window.viewerA(), Qt::Key_Right, Qt::ShiftModifier);
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 52, 5000);
    QVERIFY(window.isVideoFullScreen());
    full->trigger();
    QTRY_VERIFY(!window.isVideoFullScreen());
}

QTEST_MAIN(TestReviewUi)
#include "tst_reviewui.moc"
