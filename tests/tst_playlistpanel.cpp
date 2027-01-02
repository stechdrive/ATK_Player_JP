#include "annotation/AnnotationTypes.h"
#include "media/MediaSource.h"
#include "playback/CompareSession.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "ui/AnnotationToolbar.h"
#include "ui/ArrangePlaylistDialog.h"
#include "ui/MainWindow.h"
#include "ui/NotesPanel.h"
#include "ui/PlaylistCardDelegate.h"
#include "ui/PlaylistFolderImport.h"
#include "ui/Language.h"
#include "ui/Theme.h"
#include "ui/ReviewHeaderBar.h"
#include "ui/SourcesPanel.h"
#include "ui/TimelineWidget.h"
#include "ui/commands/CommandRegistry.h"
#include "core/commands/CommandId.h"
#include "timeline/TimelineModel.h"

#include <QApplication>
#include <QComboBox>
#include <QToolButton>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTimer>
#include <QStatusBar>
#include <QStyle>
#include <QDir>
#include <QDragEnterEvent>
#include <QFile>
#include <QMessageBox>
#include <QMimeData>
#include <QListWidget>
#include <QPushButton>
#include <QProgressDialog>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTreeWidget>
#include <QMenu>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace atk;
namespace role = ui::playlistrole;

namespace {
QString fixture(const char* name)
{
    return QStringLiteral(ATK_TEST_MEDIA_DIR "/") + QString::fromLatin1(name);
}

std::shared_ptr<media::MediaSource> readySource(const QString& path, int64_t frames)
{
    auto source = std::make_shared<media::MediaSource>(path);
    media::MediaMetadata metadata;
    metadata.hasVideo = true;
    metadata.resolution = QSize(640, 360);
    metadata.frameRate = media::FrameRate{24000, 1001};
    metadata.frameCount = frames;
    metadata.frameCountSource = media::FrameCountSource::StreamMetadata;
    metadata.durationUs = frames * 1001000 / 24;
    source->setMetadata(metadata);
    return source;
}

bool dropFolders(QWidget* target, const QStringList& paths, Qt::KeyboardModifiers modifiers = {})
{
    QList<QUrl> urls;
    for (const QString& path : paths) urls.append(QUrl::fromLocalFile(path));
    QMimeData mime;
    mime.setUrls(urls);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF point = target->rect().center();
#else
    const QPoint point = target->rect().center();
#endif
    const auto actions = Qt::CopyAction | Qt::MoveAction;
    QDragEnterEvent enter(point, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &enter);
    if (!enter.isAccepted()) return false;
    QDragMoveEvent move(point, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &move);
    if (!move.isAccepted()) return false;
    QDropEvent drop(point, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &drop);
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

void clickClip(QListWidget* list, int row, Qt::KeyboardModifiers modifiers = {}, bool twice = false)
{
    auto* item = list->item(row);
    list->scrollToItem(item);
    const QPoint point = list->visualItemRect(item).center();
    QCOMPARE(list->itemAt(point), item);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, modifiers, point);
    if (twice) {
        QTest::mouseDClick(list->viewport(), Qt::LeftButton, modifiers, point);
        QTest::mouseRelease(list->viewport(), Qt::LeftButton, modifiers, point);
    }
}
} // namespace

class TestPlaylistPanel : public QObject {
    Q_OBJECT
private slots:
    void cardsCarryTheClipDetails();
    void thumbnailsAreAskedForOnceAndShown();
    void drawingAndNotesUpdateTheCardInPlace();
    void mainWindowFillsInThumbnails();
    void headerShowsTheClipAndSetsItsStatus();
    void arrangeSortsMovesAndFilesClips();
    void arrangeMovesClipsToATypedNumber();
    void arrangingKeepsTheLoadedClipAndShowsCategories();
    void inOutButtonsMarkTheTimeline();
    void categoryHeadingsAndFilter();
    void extendedSelectionSurvivesRefreshAndReorder();
    void multiRowDropAndFilteredCommandsKeepClipIds();
    void doubleClickPlaysOnlyTheRequestedClip();
    void folderDropsAppendOnlyPlayableClips();
    void multiFolderDropAndFold();
    void keepLastFolderInView();
    void playJustOneFolder();
    void loopFolderOrWholePlaylist();
    void removeAndRestoreReview_data();
    void removeAndRestoreReview();
    void draftsAreLocalToProjectAndFrame();
    void chooseImageGroupsOnceAndCancelOnProjectChange();
    void cancelFolderThenImportAnother();
};

void TestPlaylistPanel::folderDropsAppendOnlyPlayableClips()
{
    QTemporaryDir dir;
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("撮影/old")));
    QVERIFY(root.mkpath(QStringLiteral("empty")));
    QVERIFY(root.mkpath(QStringLiteral("second")));
    for (const auto* relative : {"撮影/C10.MP4", "撮影/C2.mp4", "撮影/old/prior.mp4", "second/b.mp4",
                                 "direct.mp4", "撮影/ignored.txt"})
        QVERIFY(QFile::copy(fixture("atk_fixture_48f.mp4"), root.filePath(QString::fromUtf8(relative))));
    QFile broken(root.filePath(QStringLiteral("撮影/broken.mov")));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    broken.write("not a movie");
    broken.close();
    QVERIFY(QFile::copy(fixture("atk_external_32k.wav"), root.filePath(QStringLiteral("撮影/audio.mp4"))));
    ui::MainWindow window(root.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* panel = window.findChild<ui::SourcesPanel*>();
    QVERIFY(!panel->findChild<QPushButton*>(QStringLiteral("PlaylistAddFolder"))->icon().isNull());
    auto* importer = window.findChild<ui::PlaylistFolderImport*>();
    QSignalSpy done(importer, &ui::PlaylistFolderImport::completed);
    auto* project = window.project();
    QSignalSpy changed(project, &project::Project::entriesChanged);
    const QString folder = root.filePath(QStringLiteral("撮影"));
    QVERIFY(dropFolders(panel, {folder}));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 10000);
    QCOMPARE(done.at(0).at(2).toInt(), 2);
    QCOMPARE(changed.size(), 1);
    QCOMPARE(project->entries().size(), 2);
    QCOMPARE(project->entries()[0].displayName, QStringLiteral("C2.mp4"));
    QCOMPARE(project->entries()[1].displayName, QStringLiteral("C10.MP4"));
    auto* player = window.playbackController();
    QTRY_COMPARE(player->state(), playback::PlayerState::Ready);
    const auto id = project->currentSourceId();
    clickClip(panel->list(), 0);
    clickClip(panel->list(), 1, Qt::ControlModifier);
    const auto selected = panel->selectedSourceIds();
    QSignalSpy opened(player, &playback::PlaybackController::mediaOpened);
    QVERIFY(dropFolders(panel->list()->viewport(),
                        {folder, root.filePath(QStringLiteral("direct.mp4")), root.filePath(QStringLiteral("second"))},
                        Qt::ShiftModifier));
    QVERIFY(dropFolders(&window, {root.filePath(QStringLiteral("empty"))}));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 3, 10000);
    QCOMPARE(done.at(1).at(1).toInt(), 2);
    QCOMPARE(done.at(2).at(0).toInt(), 0);
    QCOMPARE(project->entries().size(), 5);
    QCOMPARE(project->entries()[2].displayName, QStringLiteral("prior.mp4"));
    QCOMPARE(project->entries()[3].displayName, QStringLiteral("direct.mp4"));
    QCOMPARE(project->entries()[4].displayName, QStringLiteral("b.mp4"));
    QCOMPARE(project->currentSourceId(), id);
    QCOMPARE(panel->selectedSourceIds(), selected);
    QCOMPARE(opened.size(), 0);
    QVERIFY(QFile::exists(root.filePath(QStringLiteral("撮影/old/prior.mp4"))));
}

namespace {

void clickFolder(QListWidget* list, int row, bool play = false)
{
    auto* item = list->item(row);
    QVERIFY(item && !item->isHidden() && !item->data(role::FolderHeading).toString().isEmpty());
    list->scrollToItem(item);
    const auto rect = list->visualItemRect(item);
    const auto point = play ? ui::PlaylistCardDelegate::folderPlayRect(rect).center()
                            : rect.topLeft() + QPoint(30, ui::PlaylistCardDelegate::kFolderHeight / 2);
    QCOMPARE(list->itemAt(point), item);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, point);
}

} // namespace

void TestPlaylistPanel::multiFolderDropAndFold()
{
    QTemporaryDir dir;
    QDir root(dir.path());
    const auto a = root.filePath(QStringLiteral("A/ロール"));
    const auto b = root.filePath(QStringLiteral("B/ロール"));
    const auto loose = root.filePath(QStringLiteral("loose.mp4"));
    QVERIFY(root.mkpath(a + QStringLiteral("/sub")) && root.mkpath(b));
    for (const auto& file : QStringList{a + "/C10.mp4", a + "/C2.mp4", a + "/sub/C35.mp4",
                                         b + "/C2.mp4", b + "/C4.mp4", loose})
        QVERIFY(QFile::copy(fixture("atk_fixture_48f.mp4"), file));
    ui::MainWindow w(root.filePath(QStringLiteral("settings.ini")));
    w.resize(1280, 800);
    w.show();
    w.playbackController()->setVolume(0);
    auto* panel = w.findChild<ui::SourcesPanel*>();
    auto* list = panel->list();
    auto* fold = panel->findChild<QToolButton*>(QStringLiteral("PlaylistFoldAll"));
    QSignalSpy wanted(panel, &ui::SourcesPanel::thumbnailWanted);
    QVERIFY(fold && !fold->isVisible() && !fold->text().isEmpty());
    QVERIFY(dropFolders(panel, {a, b, loose}, Qt::ShiftModifier));
    QTRY_COMPARE(list->count(), 6);
    QVERIFY(fold->isVisible());
    auto* p = w.project();
    QCOMPARE(p->entries()[0].displayName, QStringLiteral("C2.mp4"));
    QCOMPARE(p->entries()[1].displayName, QStringLiteral("C10.mp4"));
    QCOMPARE(p->entries()[2].playlistFolder, a);
    QCOMPARE(p->entries()[3].playlistFolder, b);
    QVERIFY(p->entries()[5].playlistFolder.isEmpty());
    QVERIFY(p->categories().isEmpty() && !panel->categoryFilterBox()->isVisible());
    QCOMPARE(list->item(0)->data(role::FolderCount).toInt(), 3);
    QCOMPARE(list->item(3)->data(role::FolderCount).toInt(), 2);
    QVERIFY(list->item(0)->data(role::FolderHeading) != list->item(3)->data(role::FolderHeading));
    QVERIFY(list->item(0)->data(role::FolderCollapsed).toBool());
    QCOMPARE(list->visualItemRect(list->item(0)).height(), ui::PlaylistCardDelegate::kFolderHeight);
    QVERIFY(list->item(1)->isHidden() && list->item(4)->isHidden() && !list->item(5)->isHidden());
    const auto label = list->item(0)->data(Qt::AccessibleTextRole).toString();
    QVERIFY(label.contains(QStringLiteral("ロール")) && label.contains(QLatin1Char('3')));
    QVERIFY(!label.contains(QStringLiteral("C2.mp4")));
    QCOMPARE(wanted.count(), 1); // Just the loose clip.
    QCOMPARE(wanted.first().first().toUuid(), p->entries()[5].id);
    clickFolder(list, 0);
    QCOMPARE(wanted.count(), 4);
    QVERIFY(list->item(0)->data(Qt::AccessibleTextRole).toString().contains(QStringLiteral("C2.mp4")));
    QVERIFY(!list->item(1)->isHidden() && list->item(4)->isHidden());
    clickClip(list, 1);
    QCOMPARE(panel->selectedIndex(), 1);
    clickFolder(list, 0);
    QVERIFY(panel->selectedSourceIds().isEmpty());
    list->selectAll();
    QCOMPARE(panel->selectedSourceIds(), QSet<QUuid>{p->entries()[5].id});
    list->clearSelection();
    fold->click();
    QCOMPARE(wanted.count(), 6);
    QVERIFY(!list->item(1)->isHidden() && !list->item(4)->isHidden());
    QVERIFY(p->setClipCategory(p->entries()[1].id, QStringLiteral("原撮")));
    panel->setCategoryFilter(QStringLiteral("原撮"));
    QVERIFY(list->item(0)->isHidden() && !list->item(1)->isHidden());
    QCOMPARE(list->item(1)->data(role::FolderCount).toInt(), 1);
    clickFolder(list, 1);
    panel->setCategoryFilter({});
    QVERIFY(list->item(0)->data(role::FolderCollapsed).toBool());
    QVERIFY(list->item(1)->isHidden() && !list->item(4)->isHidden());
    const auto file = root.filePath(QStringLiteral("folders.atkproj"));
    QVERIFY(project::ProjectSerializer::save(*p, file).ok);
    project::Project restored;
    QVERIFY(project::ProjectSerializer::load(restored, file).ok);
    QCOMPARE(restored.entries().size(), 6);
    for (int row = 0; row < 6; ++row) {
        QCOMPARE(restored.entries()[row].playlistFolder, p->entries()[row].playlistFolder);
        QCOMPARE(restored.entries()[row].category, p->entries()[row].category);
    }

    // A later drop into an existing group leaves the active clip and A/B
    // assignments intact, even when their playlist indices shift.
    clickClip(list, 3, Qt::NoModifier, true);
    QTRY_VERIFY(p->activeIndex() == 3 && w.playbackController()->isPlaying());
    w.playbackController()->pause();
    const auto active = p->currentSourceId();
    p->setCompareIndex(project::CompareSlot::A, 1);
    p->setCompareIndex(project::CompareSlot::B, 3);
    QVERIFY(QFile::copy(fixture("atk_fixture_48f.mp4"), a + "/C45.mp4"));
    QVERIFY(dropFolders(panel, {a}));
    QTRY_COMPARE(list->count(), 7);
    QCOMPARE(p->entries()[3].displayName, QStringLiteral("C45.mp4"));
    QCOMPARE(p->entries()[3].playlistFolder, a);
    QCOMPARE(p->activeIndex(), 4);
    QCOMPARE(p->currentSourceId(), active);
    QCOMPARE(p->compareIndexA(), 1);
    QCOMPARE(p->compareIndexB(), 4);
    QCOMPARE(list->item(0)->data(role::FolderCount).toInt(), 4);
    QVERIFY(list->item(0)->data(role::FolderCollapsed).toBool());
    QCOMPARE(wanted.count(), 6);
    clickFolder(list, 0);
    QCOMPARE(wanted.count(), 7);
    QVERIFY(list->item(3)->data(role::FolderHeading).toString().isEmpty());
    QCOMPARE(list->item(4)->data(role::FolderCount).toInt(), 2);
}

void TestPlaylistPanel::keepLastFolderInView()
{
    project::Project project;
    QVector<std::shared_ptr<media::MediaSource>> clips;
    QHash<QString, QString> folders;
    for (int i = 0; i < 20; ++i) {
        const auto folder = QStringLiteral("/rolls/%1").arg(i);
        const auto file = folder + QStringLiteral("/clip.mp4");
        clips.append(readySource(file, 48));
        folders.insert(file, folder);
    }
    project.addSources(clips, folders);
    ui::SourcesPanel panel;
    panel.resize(300, 340);
    panel.setProject(&project);
    connect(&panel, &ui::SourcesPanel::playFolderRequested, &panel, &ui::SourcesPanel::setPlaybackFolder);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* list = panel.list();
    list->scrollToBottom();
    auto* last = list->item(19);
    QVERIFY(list->viewport()->rect().contains(list->visualItemRect(last)));
    const int oldHeight = list->viewport()->height();
    clickFolder(list, 19, true);
    QCOMPARE(panel.playbackFolder(), QStringLiteral("/rolls/19"));
    QTRY_VERIFY(list->viewport()->height() < oldHeight);
    QVERIFY(list->viewport()->rect().contains(list->visualItemRect(last)));
}

void TestPlaylistPanel::playJustOneFolder()
{
    QTemporaryDir dir;
    QDir root(dir.path());
    const auto a = root.filePath(QStringLiteral("one"));
    const auto b = root.filePath(QStringLiteral("two"));
    QVERIFY(root.mkpath(a) && root.mkpath(b));
    for (const auto& file : QStringList{a + "/C1.mp4", a + "/C2.mp4", b + "/C3.mp4", b + "/C4.mp4"})
        QVERIFY(QFile::copy(fixture("atk_fixture_48f.mp4"), file));
    ui::MainWindow w(root.filePath(QStringLiteral("settings.ini")));
    w.resize(1280, 800);
    w.show();
    auto* pc = w.playbackController();
    pc->setVolume(0);
    auto* p = w.project();
    auto* panel = w.findChild<ui::SourcesPanel*>();
    auto* list = panel->list();
    auto* clear = panel->findChild<QToolButton*>(QStringLiteral("PlaylistClearFolder"));
    auto* next = w.findChild<QAction*>(QStringLiteral("playlist.next"));
    auto* prev = w.findChild<QAction*>(QStringLiteral("playlist.previous"));
    QVERIFY(clear && next && prev);
    QVERIFY(dropFolders(panel, {a, b}));
    QTRY_VERIFY(list->count() == 4 && pc->state() == playback::PlayerState::Ready);
    using Mode = ui::MainWindow::PlaylistMode;
    w.setPlaylistMode(Mode::StopAfterClip);
    pc->seekFrame(23);
    QTRY_COMPARE(pc->currentFrame(), 23);
    QSignalSpy firstFrames(pc, &playback::PlaybackController::frameChanged);
    clickFolder(list, 0, true);
    QTRY_VERIFY(pc->isPlaying() && !firstFrames.isEmpty());
    QCOMPARE(p->activeIndex(), 0);
    QCOMPARE(qvariant_cast<media::VideoFrame>(firstFrames.first().at(0)).frameIndex, qint64(0));
    QCOMPARE(panel->playbackFolder(), a);
    QCOMPARE(list->item(0)->data(role::FolderPosition).toInt(), 1);
    QVERIFY(clear->isVisible() && list->item(0)->data(role::FolderCollapsed).toBool());
    QCOMPARE(w.playlistMode(), Mode::PlayThrough);
    QTRY_VERIFY_WITH_TIMEOUT(p->activeIndex() == 1 && pc->isPlaying(), 6000);
    QTRY_COMPARE_WITH_TIMEOUT(pc->state(), playback::PlayerState::Ended, 6000);
    QCOMPARE(p->activeIndex(), 1);
    QCOMPARE(list->item(0)->data(role::FolderPosition).toInt(), 2);
    next->trigger();
    QCOMPARE(p->activeIndex(), 1);
    clear->click();
    QVERIFY(panel->playbackFolder().isEmpty());
    QCOMPARE(w.playlistMode(), Mode::StopAfterClip);
    next->trigger();
    QTRY_VERIFY(p->activeIndex() == 2 && pc->state() == playback::PlayerState::Ready);

    w.setPlaylistMode(Mode::LoopClip);
    clickFolder(list, 2, true);
    QTRY_VERIFY(pc->isPlaying() && !pc->isLoopEnabled());
    prev->trigger();
    QCOMPARE(p->activeIndex(), 2);
    QCOMPARE(panel->playbackFolder(), b);
    QCOMPARE(list->item(0)->data(role::FolderPosition).toInt(), 0);
    QCOMPARE(list->item(2)->data(role::FolderPosition).toInt(), 1);
    clickFolder(list, 0);
    clickClip(list, 0, Qt::NoModifier, true);
    QTRY_VERIFY(p->activeIndex() == 0 && pc->isPlaying());
    QVERIFY(!clear->isVisible() && panel->playbackFolder().isEmpty());
    QCOMPARE(w.playlistMode(), Mode::LoopClip);
    QVERIFY(pc->isLoopEnabled());
    pc->pause();

    // The category filter narrows the folder scope even if the other
    // folder also contains a matching clip.
    QVERIFY(p->setClipCategory(p->entries()[0].id, QStringLiteral("原撮")));
    QVERIFY(p->setClipCategory(p->entries()[2].id, QStringLiteral("原撮")));
    panel->setCategoryFilter(QStringLiteral("原撮"));
    clickFolder(list, 0, true);
    QTRY_VERIFY(pc->isPlaying() && !pc->isLoopEnabled());
    QTRY_COMPARE_WITH_TIMEOUT(pc->state(), playback::PlayerState::Ended, 6000);
    QCOMPARE(p->activeIndex(), 0);
    clear->click();
    QCOMPARE(w.playlistMode(), Mode::LoopClip);
}

void TestPlaylistPanel::loopFolderOrWholePlaylist()
{
    QTemporaryDir dir;
    const auto a = dir.filePath(QStringLiteral("one"));
    const auto b = dir.filePath(QStringLiteral("two"));
    QVERIFY(QDir().mkdir(a) && QDir().mkdir(b));
    for (const auto& file : QStringList{a + "/C1.mp4", a + "/C2.mp4", b + "/C3.mp4", b + "/C4.mp4"})
        QVERIFY(QFile::copy(fixture("atk_fixture_48f.mp4"), file));
    ui::MainWindow w(dir.filePath(QStringLiteral("settings.ini")));
    w.show();
    auto* pc = w.playbackController();
    pc->setVolume(0);
    auto* p = w.project();
    auto* panel = w.findChild<ui::SourcesPanel*>();
    auto* folder = w.findChild<QAction*>(QStringLiteral("PlaylistLoopFolder"));
    auto* all = w.findChild<QAction*>(QStringLiteral("playback.loopPlaylist"));
    auto* scope = w.findChild<QToolButton*>(QStringLiteral("TransportClearFolder"));
    auto* toggle = w.findChild<QAction*>(QStringLiteral("view.toggleSources"));
    QVERIFY(dropFolders(panel, {a, b}));
    QTRY_VERIFY(panel->list()->count() == 4 && pc->state() == playback::PlayerState::Ready);
    const auto advance = [&](int row) {
        pc->seekFrame(45);
        QTRY_VERIFY_WITH_TIMEOUT(p->activeIndex() == row && pc->isPlaying(), 4000);
    };
    clickFolder(panel->list(), 0, true);
    QTRY_VERIFY(pc->isPlaying());
    QVERIFY(folder->isVisible() && scope->isVisible() && scope->text().contains(QStringLiteral("one")));
    folder->trigger();
    QVERIFY(folder->isChecked() && !all->isChecked());
    toggle->trigger();
    QVERIFY(!panel->isVisible() && scope->isVisible());
    advance(1);
    advance(0);
    QCOMPARE(panel->playbackFolder(), a);
    all->trigger();
    QVERIFY(panel->playbackFolder().isEmpty() && !scope->isVisible());
    QVERIFY(all->isChecked() && !folder->isVisible());
    for (int row : {1, 2, 3, 0}) advance(row);
    toggle->trigger();
    clickFolder(panel->list(), 0, true);
    QTRY_VERIFY(scope->isVisible());
    scope->click();
    QVERIFY(panel->playbackFolder().isEmpty() && all->isChecked());
}

void TestPlaylistPanel::removeAndRestoreReview_data()
{
    QTest::addColumn<int>("count");
    QTest::newRow("active") << 1;
    QTest::newRow("disjoint") << 2;
    QTest::newRow("all") << 3;
}

void TestPlaylistPanel::removeAndRestoreReview()
{
    QFETCH(int, count);
    QTemporaryDir dir;
    project::Project initial;
    QList<QUuid> order;
    for (const auto* movie : {"atk_fixture_48f.mp4", "atk_fixture_48f.mkv", "atk_longgop_96f.mp4"}) {
        initial.addSource(std::make_shared<media::MediaSource>(fixture(movie)));
        order << initial.entries().last().id;
    }
    initial.setActiveIndex(0);
    annotation::FrameAnnotation frame;
    frame.frame = 8;
    annotation::AnnotationItem stroke;
    stroke.id = 1;
    stroke.points = {{0.1f, 0.1f, 1, 0, 0}, {0.2f, 0.2f, 1, 0, 0}};
    frame.items = {stroke};
    annotation::FrameNote note;
    note.id = 2;
    note.text = QStringLiteral("hold longer");
    note.author = QStringLiteral("Review A");
    frame.notes = {note};
    annotation::SourceAnnotations annotations;
    annotations.setFrame(frame);
    QVERIFY(initial.setAnnotations(order[0], annotations));
    const auto path = dir.filePath(QStringLiteral("restore.atkproj"));
    QVERIFY(project::ProjectSerializer::save(initial, path).ok);
    ui::MainWindow w(dir.filePath(QStringLiteral("settings.ini")));
    w.show();
    QVERIFY(w.openProjectFile(path));
    auto* list = w.findChild<ui::SourcesPanel*>()->list();
    auto* p = w.project();
    auto* pc = w.playbackController();
    QTRY_VERIFY(pc->currentVideoFrame().isValid() && list->count() == 3);
    pc->seekFrame(8);
    QTRY_COMPARE(pc->currentFrame(), 8);
    list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
    if (count >= 2) list->item(2)->setSelected(true);
    if (count == 3) list->item(1)->setSelected(true);
    auto* remove = w.findChild<QAction*>(QStringLiteral("playlist.remove"));
    const auto respond = [&](QMessageBox::StandardButton answer) {
        bool asked = false;
        QTimer::singleShot(0, &w, [&] {
            auto* box = w.findChild<QMessageBox*>(QStringLiteral("ConfirmClipRemoval"));
            if (!box) return;
            asked = box->defaultButton() == box->button(QMessageBox::Cancel)
                && !box->informativeText().isEmpty();
            box->button(answer)->click();
        });
        remove->trigger();
        QVERIFY(asked);
    };
    respond(QMessageBox::Cancel);
    QCOMPARE(p->entries().size(), 3);
    respond(QMessageBox::Ok);
    for (int n = 0; n < 2; ++n) {
        QTRY_COMPARE(list->count(), 3 - count);
        if (count < 3) QTRY_VERIFY(pc->currentVideoFrame().isValid());
        auto* undo = w.findChild<QAction*>(QStringLiteral("draw.undo"));
        QVERIFY(undo->isEnabled());
        undo->trigger();
        QTRY_VERIFY(pc->currentFrame() == 8 && p->currentSourceId() == order[0]);
        QCOMPARE(list->count(), 3);
        QCOMPARE(list->currentRow(), 0);
        QCOMPARE(list->selectedItems().size(), count);
        if (!n) w.findChild<QAction*>(QStringLiteral("draw.redo"))->trigger();
    }
    w.findChild<QAction*>(QStringLiteral("file.saveProject"))->trigger();
    QVERIFY(w.openProjectFile(path));
    QTRY_VERIFY(pc->currentVideoFrame().isValid());
    for (int i = 0; i < 3; ++i) QCOMPARE(p->entries().at(i).id, order[i]);
    const auto restored = p->entries().first().annotations.frame(8);
    QCOMPARE(restored.items.size(), 1);
    QCOMPARE(restored.notes.size(), 1);
    QCOMPARE(restored.notes.first().author, note.author);
    QCOMPARE(restored.notes.first().text, note.text);
}

void TestPlaylistPanel::draftsAreLocalToProjectAndFrame()
{
    QTemporaryDir dir;
    const auto settings = dir.filePath(QStringLiteral("settings.ini"));
    const auto file = dir.filePath(QStringLiteral("notes.atkproj"));
    project::Project initial;
    for (const auto* media : {"atk_fixture_48f.mp4", "atk_fixture_48f.mkv"})
        initial.addSource(std::make_shared<atk::media::MediaSource>(fixture(media)));
    initial.setActiveIndex(0);
    QVERIFY(project::ProjectSerializer::save(initial, file).ok);
    {
        ui::MainWindow w(settings);
        w.show();
        QVERIFY(w.openProjectFile(file));
        auto* pc = w.playbackController();
        auto* notes = w.findChild<ui::NotesPanel*>();
        w.findChild<QAction*>(QStringLiteral("view.toggleNotes"))->trigger();
        QTRY_VERIFY(pc->currentVideoFrame().isValid());
        notes->setReviewerName(QStringLiteral("Reviewer"));
        notes->composer()->setPlainText(QStringLiteral("draft-one"));
        pc->seekFrame(12);
        QTRY_COMPARE(pc->currentFrame(), 12);
        notes->composer()->setPlainText(QStringLiteral("draft-two"));
        w.findChild<QAction*>(QStringLiteral("playlist.next"))->trigger();
        QTRY_VERIFY(w.project()->activeIndex() == 1 && pc->currentVideoFrame().isValid());
        notes->composer()->setPlainText(QStringLiteral("draft-three"));
        QCOMPARE(notes->drafts().size(), 3);
        notes->composer()->setFocus();
        QTest::keyClick(notes->composer(), Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(w.statusBar()->currentMessage().contains(QLatin1Char('3')));
        QFile project(file);
        QVERIFY(project.open(QIODevice::ReadOnly));
        QVERIFY(!project.readAll().contains("draft-"));
        for (const auto& entry : w.project()->entries()) QVERIFY(entry.annotations.isEmpty());
        QVERIFY(w.exportSnapshot().annotations.isEmpty());
        QVERIFY(w.close());
    }
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    const auto restoreStyle = qScopeGuard([style = qApp->styleSheet()] { qApp->setStyleSheet(style); });
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow w(settings);
    w.resize(1280, 720);
    w.show();
    QVERIFY(w.openProjectFile(file));
    QTRY_VERIFY(w.playbackController()->currentVideoFrame().isValid());
    auto* notes = w.findChild<ui::NotesPanel*>();
    QCOMPARE(notes->drafts().size(), 3);
    w.findChild<QAction*>(QStringLiteral("view.toggleNotes"))->trigger();
    auto* drafts = w.findChild<QToolButton*>(QStringLiteral("NotesDrafts"));
    QTRY_VERIFY(drafts->isVisible() && !drafts->visibleRegion().isEmpty());
    const auto textWidth = drafts->fontMetrics().horizontalAdvance(drafts->text());
    const int arrow = drafts->style()->pixelMetric(QStyle::PM_MenuButtonIndicator, nullptr, drafts);
    QVERIFY(drafts->width() >= textWidth + arrow + 2 * 6);
    QCOMPARE(w.size(), QSize(1280, 720));
    auto* menu = drafts->menu();
    menu->popup(drafts->mapToGlobal(QPoint()));
    QCOMPARE(menu->actions().size(), 3);
    menu->close();
    for (auto* action : menu->actions())
        if (action->toolTip() == QStringLiteral("draft-two")) action->trigger();
    QTRY_COMPARE(w.playbackController()->currentFrame(), 12);
    QCOMPARE(w.project()->activeIndex(), 0);
    QTRY_COMPARE(notes->composer()->toPlainText(), QStringLiteral("draft-two"));
    w.findChild<QPushButton*>(QStringLiteral("NotesSubmit"))->click();
    QCOMPARE(notes->drafts().size(), 2);
    w.findChild<QAction*>(QStringLiteral("file.saveProject"))->trigger();
    QVERIFY(w.openProjectFile(file));
    QTRY_VERIFY(w.playbackController()->currentVideoFrame().isValid());
    QCOMPARE(notes->drafts().size(), 2);
    QCOMPARE(w.project()->entries().first().annotations.frame(12).notes.size(), 1);
}

void TestPlaylistPanel::cancelFolderThenImportAnother()
{
    QTemporaryDir dir;
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("skip")));
    QVERIFY(root.mkpath(QStringLiteral("keep")));
    for (const auto* path : {"skip/a.mp4", "skip/b.mp4", "keep/c.mp4"})
        QVERIFY(QFile::copy(fixture("atk_fixture_48f.mp4"), root.filePath(QString::fromLatin1(path))));
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.show();
    auto* importer = window.findChild<ui::PlaylistFolderImport*>();
    QSignalSpy done(importer, &ui::PlaylistFolderImport::completed);
    QVERIFY(dropFolders(&window, {dir.filePath(QStringLiteral("skip"))}));
    QVERIFY(dropFolders(&window, {dir.filePath(QStringLiteral("keep"))}));
    auto* dialog = window.findChild<QProgressDialog*>(QStringLiteral("PlaylistFolderProgress"));
    QVERIFY(dialog && dialog->findChild<QPushButton*>());
    dialog->findChild<QPushButton*>()->click();
    QTRY_COMPARE(done.size(), 1);
    QTRY_COMPARE(window.playbackController()->state(), playback::PlayerState::Ready);
    QCOMPARE(window.project()->entries().size(), 1);
    QCOMPARE(window.project()->entries().first().displayName, QStringLiteral("c.mp4"));
}

void TestPlaylistPanel::chooseImageGroupsOnceAndCancelOnProjectChange()
{
    QTemporaryDir dir;
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    const auto restoreStyle = qScopeGuard([style = qApp->styleSheet()] { qApp->setStyleSheet(style); });
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    QDir root(dir.path());
    QImage image(40, 24, QImage::Format_ARGB32);
    image.fill(Qt::red);
    for (const auto* name : {"a.0001.png", "a.0003.png", "b2.png", "b10.png"})
        QVERIFY(image.save(root.filePath(QString::fromLatin1(name))));
    for (const bool grouped : {true, false}) {
        ui::MainWindow window(root.filePath(QStringLiteral("settings.ini")));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* importer = window.findChild<ui::PlaylistFolderImport*>();
        QSignalSpy done(importer, &ui::PlaylistFolderImport::completed);
        QVERIFY(dropFolders(&window, {root.path()}));
        const auto button = grouped ? QStringLiteral("FolderAsSequences") : QStringLiteral("FolderAsStills");
        QTRY_VERIFY(window.findChild<QPushButton*>(button));
        auto* prompt = window.findChild<QMessageBox*>(QStringLiteral("FolderSequencePrompt"));
        QVERIFY(prompt);
        QCOMPARE(prompt->windowTitle(), QStringLiteral("連番画像の読み込み"));
        const auto output = qEnvironmentVariable("ATK_PROOF_DIR");
        if (grouped && !output.isEmpty())
            QVERIFY(prompt->grab().save(QDir(output).filePath(QStringLiteral("folder-sequences.png"))));
        window.findChild<QPushButton*>(button)->click();
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 10000);
        const auto& entries = window.project()->entries();
        QCOMPARE(entries.size(), grouped ? 2 : 4);
        QCOMPARE(entries[0].source->isImageSequence(), grouped);
        if (grouped) {
            QCOMPARE(entries[0].source->imageOptions().sequenceLength(), 3);
        } else {
            QCOMPARE(entries[1].displayName, QStringLiteral("a.0003.png"));
            QCOMPARE(entries[2].displayName, QStringLiteral("b2.png"));
        }
    }
    ui::MainWindow window(root.filePath(QStringLiteral("other.ini")));
    window.show();
    QVERIFY(dropFolders(&window, {root.path()}));
    QTRY_VERIFY(window.findChild<QMessageBox*>(QStringLiteral("FolderSequencePrompt")));
    window.openMediaFile(fixture("atk_fixture_48f.mp4"));
    QTRY_COMPARE(window.playbackController()->state(), playback::PlayerState::Ready);
    QCOMPARE(window.project()->entries().size(), 1);
    QVERIFY(!window.findChild<QMessageBox*>(QStringLiteral("FolderSequencePrompt")));
}

void TestPlaylistPanel::extendedSelectionSurvivesRefreshAndReorder()
{
    project::Project project;
    QVector<QUuid> ids;
    for (int i = 0; i < 6; ++i) {
        project.addSource(readySource(fixture("atk_fixture_48f.mp4"), 48));
        ids.append(project.entries().last().id);
    }
    ui::SourcesPanel panel;
    panel.resize(300, 700);
    panel.setProject(&project);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* list = panel.list();
    QSignalSpy opened(&panel, &ui::SourcesPanel::sourceActivated);
    QSignalSpy played(&panel, &ui::SourcesPanel::sourcePlayRequested);
    clickClip(list, 1);
    clickClip(list, 3, Qt::ShiftModifier);
    QCOMPARE(panel.selectedSourceIds(), (QSet<QUuid>{ids[1], ids[2], ids[3]}));
    auto* first = list->item(1);
    project.setDisplayName(ids[1], QStringLiteral("Renamed"));
    project.setActiveIndex(4);
    QCOMPARE(list->item(1), first);
    QVERIFY(list->item(4)->data(role::Active).toBool());
    clickClip(list, 4, Qt::ShiftModifier);
    QCOMPARE(panel.selectedSourceIds(), (QSet<QUuid>{ids[1], ids[2], ids[3], ids[4]}));
    clickClip(list, 3, Qt::ControlModifier);
    clickClip(list, 0, Qt::ControlModifier);
    const QSet<QUuid> picked{ids[0], ids[1], ids[2], ids[4]};
    QCOMPARE(panel.selectedSourceIds(), picked);
    QCOMPARE(panel.selectedIndex(), -1);
    QCOMPARE(project.currentSourceId(), ids[4]);
    project.moveSource(0, 5);
    QCOMPARE(panel.selectedSourceIds(), picked);
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toUuid(), ids[0]);
    clickClip(list, 2);
    QCOMPARE(panel.selectedIndex(), 2);
    clickClip(list, 2, Qt::ControlModifier);
    QVERIFY(panel.selectedSourceIds().isEmpty());
    QCOMPARE(panel.selectedIndex(), -1);
    emit project.entriesChanged();
    QVERIFY(panel.selectedSourceIds().isEmpty());
    QTest::keyClick(list, Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(panel.selectedSourceIds().size(), 6);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, QPoint(20, list->viewport()->height() - 10));
    QVERIFY(panel.selectedSourceIds().isEmpty());
    QCOMPARE(opened.size(), 0);
    QCOMPARE(played.size(), 0);
    clickClip(list, 2, {}, true);
    QCOMPARE(played.size(), 1);
    QCOMPARE(played.first().first().toInt(), 2);
    QCOMPARE(opened.size(), 0);
    clickClip(list, 1, Qt::ControlModifier, true);
    QCOMPARE(played.size(), 1);
    QCOMPARE(opened.size(), 0);
    clickClip(list, 0);
    clickClip(list, 2, Qt::ControlModifier);
    clickClip(list, 4, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(panel.selectedSourceIds(), (QSet<QUuid>{ids[1], ids[3], ids[4], ids[5]}));
}

void TestPlaylistPanel::multiRowDropAndFilteredCommandsKeepClipIds()
{
    QTemporaryDir dir;
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    auto* project = window.project();
    QVector<QUuid> ids;
    for (int i = 0; i < 6; ++i) {
        project->addSource(readySource(fixture("atk_fixture_48f.mp4"), 48));
        ids.append(project->entries().last().id);
    }
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* panel = window.findChild<ui::SourcesPanel*>();
    auto* list = panel->list();
    const auto order = [project] {
        QVector<QUuid> result;
        for (const auto& e : project->entries()) result.append(e.id);
        return result;
    };
    clickClip(list, 1);
    clickClip(list, 3, Qt::ControlModifier);
    const QSet<QUuid> picked{ids[1], ids[3]};
    QCOMPARE(panel->selectedSourceIds(), picked);
    // The two moveRow calls made during a drop must reach the project once.
    QSignalSpy changed(project, &project::Project::entriesChanged);
    QVERIFY(list->model()->moveRow({}, 1, {}, 6));
    QVERIFY(list->model()->moveRow({}, 2, {}, 6));
    // A probe result can follow the last row move before the queued update.
    project->setDisplayName(ids[3], QStringLiteral("New metadata"));
    changed.clear();
    QTRY_COMPARE(changed.size(), 1);
    QCOMPARE(order(), (QVector<QUuid>{ids[0], ids[2], ids[4], ids[5], ids[1], ids[3]}));
    QCOMPARE(list->item(5)->text(), QStringLiteral("New metadata"));
    QCOMPARE(panel->selectedSourceIds(), picked);
    project->setClipCategory(ids[4], QStringLiteral("Shown"));
    project->setClipCategory(ids[1], QStringLiteral("Shown"));
    project->setClipCategory(ids[3], QStringLiteral("Shown"));
    clickClip(list, 1, Qt::ControlModifier);
    panel->setCategoryFilter(QStringLiteral("Shown"));
    QCOMPARE(panel->selectedSourceIds(), picked);
    QTest::keyClick(list, Qt::Key_A, Qt::ControlModifier);
    panel->setCategoryFilter({});
    QCOMPARE(panel->selectedSourceIds(), (QSet<QUuid>{ids[1], ids[3], ids[4]}));
    panel->setCategoryFilter(QStringLiteral("Shown"));
    clickClip(list, 2, Qt::ControlModifier);
    QCOMPARE(panel->selectedSourceIds(), picked);
    window.findChild<QAction*>(QStringLiteral("playlist.moveUp"))->trigger();
    QCOMPARE(order(), (QVector<QUuid>{ids[0], ids[2], ids[1], ids[5], ids[3], ids[4]}));
    QCOMPARE(panel->selectedSourceIds(), picked);
    window.findChild<QAction*>(QStringLiteral("playlist.moveDown"))->trigger();
    QCOMPARE(order(), (QVector<QUuid>{ids[0], ids[2], ids[4], ids[5], ids[1], ids[3]}));
    QCOMPARE(panel->selectedSourceIds(), picked);
    // Reordering under the filter keeps the three hidden slots unchanged.
    QVERIFY(list->model()->moveRow({}, 4, {}, 2));
    QVERIFY(list->model()->moveRow({}, 5, {}, 3));
    QTRY_COMPARE(order(), (QVector<QUuid>{ids[0], ids[2], ids[1], ids[5], ids[3], ids[4]}));
    QCOMPARE(panel->selectedSourceIds(), picked);
    changed.clear();
    window.findChild<QAction*>(QStringLiteral("playlist.remove"))->trigger();
    QCOMPARE(changed.size(), 1);
    QCOMPARE(order(), (QVector<QUuid>{ids[0], ids[2], ids[5], ids[4]}));
    QCOMPARE(project->currentSourceId(), ids[0]);
    QVERIFY(panel->selectedSourceIds().isEmpty());
    window.findChild<QAction*>(QStringLiteral("playlist.remove"))->trigger();
    QCOMPARE(project->entries().size(), 4);
}

void TestPlaylistPanel::doubleClickPlaysOnlyTheRequestedClip()
{
    using playback::PlayerState;
    QTemporaryDir dir;
    project::Project saved;
    for (const auto* name : {"atk_fixture_48f.mp4", "atk_sync_10s.mkv", "missing.mp4", "atk_review_10s.mkv"})
        saved.addSource(std::make_shared<media::MediaSource>(fixture(name)));
    saved.mutableEntries()[1].playbackRange = {12, 180, true};
    const QString path = dir.filePath(QStringLiteral("play.atkproj"));
    QVERIFY(project::ProjectSerializer::save(saved, path).ok);
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.openProjectFile(path));
    auto* player = window.playbackController();
    auto* list = window.findChild<ui::SourcesPanel*>()->list();
    auto* project = window.project();
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    QTRY_VERIFY(list->item(2)->data(role::Unavailable).toBool());
    QSignalSpy opened(player, &playback::PlaybackController::mediaOpened);
    clickClip(list, 1);
    clickClip(list, 3, Qt::ControlModifier);
    QCOMPARE(player->state(), PlayerState::Ready);
    QCOMPARE(project->activeIndex(), 0);
    QVERIFY(list->item(0)->data(role::Active).toBool());
    QCOMPARE(list->item(0)->data(Qt::AccessibleDescriptionRole).toString(), QStringLiteral("In viewer"));
    QVERIFY(!list->item(1)->data(role::Active).toBool());
    clickClip(list, 1, {}, true);
    QTRY_VERIFY_WITH_TIMEOUT(player->isPlaying(), 10000);
    QCOMPARE(project->activeIndex(), 1);
    QCOMPARE(opened.size(), 1);
    QVERIFY(player->currentFrame() >= 12);
    clickClip(list, 1, {}, true);
    QVERIFY(player->isPlaying());
    player->pause();
    player->seekFrame(50);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 50);
    clickClip(list, 1, {}, true);
    QTRY_VERIFY(player->isPlaying());
    QVERIFY(player->currentFrame() >= 50);
    player->pause();
    player->seekFrame(180);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 180);
    clickClip(list, 1, {}, true);
    QTRY_VERIFY(player->isPlaying());
    QCOMPARE(project->activeIndex(), 1);
    QVERIFY(player->currentFrame() >= 12 && player->currentFrame() < 180);
    QCOMPARE(opened.size(), 1);
    player->pause();
    clickClip(list, 2, {}, true);
    QCOMPARE(project->activeIndex(), 1);
    QVERIFY(!list->item(0)->data(role::Active).toBool());
    QVERIFY(list->item(1)->data(role::Active).toBool());
    QVERIFY(!list->item(2)->data(role::Active).toBool());
    QVERIFY(!player->isPlaying());
    clickClip(list, 3);
    QTest::keyClick(list, Qt::Key_Return);
    QTRY_COMPARE(project->activeIndex(), 3);
    QTRY_COMPARE(player->state(), PlayerState::Ready);
    QCOMPARE(opened.size(), 2);
    clickClip(list, 0, {}, true);
    clickClip(list, 3, {}, true);
    QTRY_VERIFY_WITH_TIMEOUT(player->isPlaying(), 10000);
    QCOMPARE(project->activeIndex(), 3);
    QCOMPARE(player->metadata().fileName, QStringLiteral("atk_review_10s.mkv"));

    // In a comparison the clicked clip must be the master, including when
    // the choice was the old B. Removing a selection must open only one survivor.
    player->pause();
    window.findChild<QAction*>(QStringLiteral("view.toggleComparison"))->trigger();
    QTRY_VERIFY(window.isComparisonActive());
    const auto a = project->entries().at(3).id;
    const auto b = project->entries().at(1).id;
    QCOMPARE(window.compareSession()->sourceBId(), b);
    clickClip(list, 1, {}, true);
    QTRY_VERIFY(player->isPlaying());
    QCOMPARE(window.compareSession()->sourceAId(), b);
    QCOMPARE(window.compareSession()->sourceBId(), a);
    QCOMPARE(project->currentSourceId(), b);
    player->pause();
    clickClip(list, 3);
    QTest::keyClick(list, Qt::Key_Return);
    QTRY_COMPARE(player->state(), PlayerState::Ready);
    QCOMPARE(window.compareSession()->sourceAId(), a);
    QCOMPARE(window.compareSession()->sourceBId(), b);
    QCOMPARE(project->currentSourceId(), a);
    clickClip(list, 1, {}, true);
    QTRY_VERIFY(player->isPlaying());
    QCOMPARE(window.compareSession()->sourceAId(), b);
    player->pause();
    opened.clear();
    clickClip(list, 0);
    clickClip(list, 2, Qt::ShiftModifier);
    window.findChild<QAction*>(QStringLiteral("playlist.remove"))->trigger();
    QTRY_COMPARE(player->state(), PlayerState::Ready);
    QCOMPARE(opened.size(), 1);
    QCOMPARE(project->entries().size(), 1);
    QCOMPARE(project->currentSourceId(), a);
    QVERIFY(!window.isComparisonActive());
    QTest::keyClick(list, Qt::Key_A, Qt::ControlModifier);
    window.findChild<QAction*>(QStringLiteral("playlist.remove"))->trigger();
    QVERIFY(project->entries().isEmpty());
    QVERIFY(!player->hasMedia());
}

void TestPlaylistPanel::cardsCarryTheClipDetails()
{
    project::Project project;
    project.addSource(readySource(fixture("atk_fixture_48f.mp4"), 48));
    project.addSource(readySource(fixture("missing.mov"), 0));
    project.mutableEntries()[0].availability = project::SourceAvailability::Ready;
    project.mutableEntries()[1].availability = project::SourceAvailability::Missing;
    project.setActiveIndex(0);

    ui::SourcesPanel panel;
    panel.resize(300, 400);
    panel.setProject(&project);
    QListWidget* list = panel.list();
    QCOMPARE(list->count(), 2);
    QVERIFY(qobject_cast<ui::PlaylistCardDelegate*>(list->itemDelegate()));

    QListWidgetItem* first = list->item(0);
    QCOMPARE(first->text(), QStringLiteral("atk_fixture_48f.mp4"));
    QCOMPARE(first->data(role::Order).toInt(), 1);
    QVERIFY(first->data(role::Active).toBool());
    QVERIFY(!first->data(role::Unavailable).toBool());
    QCOMPARE(first->data(role::FrameCount).toLongLong(), qint64(48));
    // The details line keeps the rational rate, never a rounded 24.
    QVERIFY2(first->data(role::Subtitle).toString().contains(QStringLiteral("23.976 fps")),
             qPrintable(first->data(role::Subtitle).toString()));

    QListWidgetItem* second = list->item(1);
    QVERIFY(second->data(role::Unavailable).toBool());
    QVERIFY(!second->data(role::Active).toBool());
    QCOMPARE(second->data(role::Subtitle).toString(), QStringLiteral("Missing"));

    const auto name = QStringLiteral("A_long_production_name-11_007_T23_F048.mov");
    QVERIFY(project.setDisplayName(project.entries().first().id, name));
    QCOMPARE(list->item(0)->text(), name);
    QCOMPARE(list->item(0)->data(role::ShotLabel).toString(), QStringLiteral("C007 T23"));
    QVERIFY(list->item(1)->data(role::ShotLabel).toString().isEmpty());

    // Cards are a fixed height and the list never scrolls sideways.
    QCOMPARE(list->sizeHintForRow(0), ui::PlaylistCardDelegate::kCardHeight);
    QCOMPARE(list->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    QVERIFY(!panel.grab().isNull()); // paints, including the missing card
    QVERIFY(panel.findChild<QLabel*>(QStringLiteral("PlaylistDropHint")));
}

void TestPlaylistPanel::thumbnailsAreAskedForOnceAndShown()
{
    project::Project project;
    project.addSource(readySource(fixture("atk_fixture_48f.mp4"), 48));
    project.addSource(readySource(fixture("atk_review_10s.mkv"), 240));
    project.mutableEntries()[0].availability = project::SourceAvailability::Ready;
    project.mutableEntries()[1].availability = project::SourceAvailability::Probing;

    ui::SourcesPanel panel;
    QSignalSpy wanted(&panel, &ui::SourcesPanel::thumbnailWanted);
    panel.setProject(&project);
    // Only readable clips are asked for; one still being probed waits.
    QCOMPARE(wanted.count(), 1);
    const QUuid firstId = project.entries()[0].id;
    QCOMPARE(wanted.at(0).at(0).toUuid(), firstId);

    // Probed: now it is asked for, and the first is not asked for again.
    project.mutableEntries()[1].availability = project::SourceAvailability::Ready;
    emit project.entriesChanged();
    QCOMPARE(wanted.count(), 2);
    QCOMPARE(wanted.at(1).at(0).toUuid(), project.entries()[1].id);
    emit project.entriesChanged();
    QCOMPARE(wanted.count(), 2);

    QImage picture(160, 90, QImage::Format_RGB32);
    picture.fill(Qt::red);
    panel.setThumbnail(firstId, picture);
    QCOMPARE(panel.list()->item(0)->data(role::Thumbnail).value<QImage>(), picture);
    // It survives the list being rebuilt (reorder, probe results...).
    project.moveSource(0, 1);
    QCOMPARE(panel.list()->item(1)->data(Qt::UserRole).toUuid(), firstId);
    QCOMPARE(panel.list()->item(1)->data(role::Thumbnail).value<QImage>(), picture);
}

void TestPlaylistPanel::drawingAndNotesUpdateTheCardInPlace()
{
    project::Project project;
    for (int i = 0; i < 30; ++i) project.addSource(readySource(fixture("atk_fixture_48f.mp4"), 48));
    ui::SourcesPanel panel;
    panel.resize(300, 300);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.setProject(&project);
    QListWidget* list = panel.list();
    list->scrollToBottom();
    const int scrolled = list->verticalScrollBar()->value();
    QVERIFY(scrolled > 0);
    QListWidgetItem* last = list->item(29);

    annotation::SourceAnnotations annotations;
    annotation::FrameAnnotation frame;
    frame.frame = 3;
    annotation::AnnotationItem stroke;
    stroke.id = 1;
    stroke.points = {{0.1f, 0.1f, 1, 0, 0}, {0.2f, 0.2f, 1, 0, 0}};
    frame.items = {stroke};
    annotation::FrameNote note;
    note.id = 2;
    note.text = QStringLiteral("hold longer");
    frame.notes = {note, note};
    annotations.setFrame(frame);
    QVERIFY(project.setAnnotations(project.entries()[29].id, annotations));

    QCOMPARE(list->item(29), last); // updated in place, not rebuilt
    QCOMPARE(last->data(role::NoteCount).toInt(), 2);
    QCOMPARE(last->data(role::DrawnFrames).toInt(), 1);
    QCOMPARE(list->verticalScrollBar()->value(), scrolled);
}

void TestPlaylistPanel::mainWindowFillsInThumbnails()
{
    QTemporaryDir directory;
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(fixture("atk_fixture_48f.mp4")));
    project.addSource(std::make_shared<media::MediaSource>(fixture("atk_review_10s.mkv")));
    project.setActiveIndex(0);
    const QString path = directory.filePath(QStringLiteral("thumbs.atkproj"));
    QVERIFY(project::ProjectSerializer::save(project, path).ok);

    ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openProjectFile(path);
    auto* panel = window.findChild<ui::SourcesPanel*>();
    QVERIFY(panel);
    QTRY_COMPARE_WITH_TIMEOUT(panel->list()->count(), 2, 5000);
    for (int row = 0; row < 2; ++row) {
        QTRY_VERIFY_WITH_TIMEOUT(!panel->list()->item(row)->data(role::Thumbnail).value<QImage>().isNull(), 15000);
        const QImage thumb = panel->list()->item(row)->data(role::Thumbnail).value<QImage>();
        QVERIFY(thumb.width() <= 320 && thumb.height() <= 180);
    }
    // Kept on disk beside the settings, so the next session shows them at once.
    QVERIFY(!QDir(directory.filePath(QStringLiteral("thumbnails"))).entryList({QStringLiteral("*.png")}).isEmpty());
}

void TestPlaylistPanel::headerShowsTheClipAndSetsItsStatus()
{
    QTemporaryDir directory;
    project::Project project;
    project.setName(QStringLiteral("Week 13 Capstone"));
    project.addSource(std::make_shared<media::MediaSource>(fixture("atk_fixture_48f.mp4")));
    project.addSource(std::make_shared<media::MediaSource>(fixture("atk_review_10s.mkv")));
    project.mutableEntries()[1].displayName = QStringLiteral("Smith_Jane");
    project.setActiveIndex(1);
    const QString path = directory.filePath(QStringLiteral("status.atkproj"));
    QVERIFY(project::ProjectSerializer::save(project, path).ok);

    ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* header = window.findChild<ui::ReviewHeaderBar*>();
    auto* status = window.findChild<QComboBox*>(QStringLiteral("ClipStatusCombo"));
    auto* clip = window.findChild<QLabel*>(QStringLiteral("ReviewHeaderClip"));
    QVERIFY(header && status && clip);
    QVERIFY(header->isVisible());
    QVERIFY(!status->isEnabled()); // nothing loaded yet

    window.openProjectFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(window.project()->activeIndex(), 1, 5000);
    QTRY_COMPARE(clip->text(), QStringLiteral("Smith_Jane"));
    QCOMPARE(window.findChild<QLabel*>(QStringLiteral("ReviewHeaderProject"))->text(),
             QStringLiteral("Week 13 Capstone"));
    QVERIFY(status->isEnabled());
    QCOMPARE(header->status(), project::ClipStatus::NotReviewed);

    // Choosing a status sets it on the loaded clip and shows on its card.
    status->setCurrentIndex(status->findData(int(project::ClipStatus::Approved)));
    QCOMPARE(window.project()->entries()[1].status, project::ClipStatus::Approved);
    QCOMPARE(window.project()->entries()[0].status, project::ClipStatus::NotReviewed);
    auto* panel = window.findChild<ui::SourcesPanel*>();
    QCOMPARE(panel->list()->item(1)->data(role::Status).toInt(), int(project::ClipStatus::Approved));
    QVERIFY(window.project()->isModified());
    QCOMPARE(ui::clipStatusLabel(project::ClipStatus::Approved), QStringLiteral("Approved"));

    // The export button offers the window's own export commands.
    auto* exportButton = window.findChild<QToolButton*>(QStringLiteral("ReviewHeaderExport"));
    QVERIFY(exportButton && exportButton->menu());
    QVERIFY(exportButton->menu()->actions().contains(window.findChild<QAction*>(QStringLiteral("file.exportReviewNotes"))));

    // Save and Save As sit beside it, backed by the File menu's own commands.
    auto* save = window.findChild<QToolButton*>(QStringLiteral("ReviewHeaderSave"));
    auto* saveAs = window.findChild<QToolButton*>(QStringLiteral("ReviewHeaderSaveAs"));
    QVERIFY(save && saveAs);
    QVERIFY(save->isVisible() && saveAs->isVisible());
    QCOMPARE(save->defaultAction(), window.findChild<QAction*>(QStringLiteral("file.saveProject")));
    QCOMPARE(saveAs->defaultAction(), window.findChild<QAction*>(QStringLiteral("file.saveProjectAs")));
    QVERIFY(save->toolTip().contains(QStringLiteral("Ctrl+S")));
    save->click();
    QTRY_VERIFY(!window.project()->isModified()); // saved to the file it came from
}

void TestPlaylistPanel::arrangeSortsMovesAndFilesClips()
{
    using Dialog = ui::ArrangePlaylistDialog;
    const auto clip = [](const char* name, int day, qint64 seconds, const char* category) {
        Dialog::Clip c;
        c.id = QUuid::createUuid();
        c.name = QString::fromLatin1(name);
        c.modified = QDateTime(QDate(2026, 10, day), QTime(9, 0));
        c.durationUs = seconds * 1'000'000;
        c.category = QString::fromLatin1(category);
        return c;
    };
    const QVector<Dialog::Clip> clips{clip("shot10.mp4", 3, 8, "B"), clip("Shot2.mp4", 1, 3, ""),
                                      clip("shot1.mp4", 2, 20, "A")};
    const auto names = [](const QVector<Dialog::Clip>& list) {
        QStringList result;
        for (const Dialog::Clip& c : list) result << c.name;
        return result;
    };
    QVector<Dialog::Clip> sorted = clips;
    // Natural, case-blind name order: 1, 2, 10.
    Dialog::sortClips(sorted, Dialog::SortKey::NameAscending, {});
    QCOMPARE(names(sorted), (QStringList{"shot1.mp4", "Shot2.mp4", "shot10.mp4"}));
    Dialog::sortClips(sorted, Dialog::SortKey::DateNewestFirst, {});
    QCOMPARE(names(sorted), (QStringList{"shot10.mp4", "shot1.mp4", "Shot2.mp4"}));
    Dialog::sortClips(sorted, Dialog::SortKey::LengthShortestFirst, {});
    QCOMPARE(names(sorted), (QStringList{"Shot2.mp4", "shot10.mp4", "shot1.mp4"}));
    // Categories in the list's order; none last.
    Dialog::sortClips(sorted, Dialog::SortKey::Category, {QStringLiteral("B"), QStringLiteral("A")});
    QCOMPARE(names(sorted), (QStringList{"shot10.mp4", "shot1.mp4", "Shot2.mp4"}));
    Dialog::sortClips(sorted, Dialog::SortKey::Reverse, {});
    QCOMPARE(names(sorted), (QStringList{"Shot2.mp4", "shot1.mp4", "shot10.mp4"}));

    Dialog dialog(clips, {QStringLiteral("B"), QStringLiteral("A")});
    QCOMPARE(dialog.list()->topLevelItemCount(), 3);
    QCOMPARE(dialog.list()->topLevelItem(2)->text(0), QStringLiteral("3"));
    // Two picked clips move together, keeping their own order.
    dialog.selectRows({1, 2});
    dialog.moveSelected(-1);
    QCOMPARE(names(dialog.clips()), (QStringList{"Shot2.mp4", "shot1.mp4", "shot10.mp4"}));
    dialog.moveSelected(-1); // already at the top: stays
    QCOMPARE(names(dialog.clips()), (QStringList{"Shot2.mp4", "shot1.mp4", "shot10.mp4"}));
    dialog.selectRows({0});
    dialog.moveSelected(1'000'000);
    QCOMPARE(names(dialog.clips()), (QStringList{"shot1.mp4", "shot10.mp4", "Shot2.mp4"}));
    dialog.moveSelected(-1);
    QCOMPARE(names(dialog.clips()), (QStringList{"shot1.mp4", "Shot2.mp4", "shot10.mp4"}));
    // A new category name is added to the list.
    dialog.selectRows({0, 1});
    dialog.setSelectedCategory(QStringLiteral("Late"));
    QCOMPARE(dialog.categories(), (QStringList{"B", "A", "Late"}));
    QCOMPARE(dialog.clips().at(1).category, QStringLiteral("Late"));
    dialog.sortBy(Dialog::SortKey::Category);
    QCOMPARE(names(dialog.clips()), (QStringList{"shot10.mp4", "shot1.mp4", "Shot2.mp4"}));
    QCOMPARE(dialog.list()->topLevelItem(0)->text(0), QStringLiteral("1"));
}

void TestPlaylistPanel::arrangeMovesClipsToATypedNumber()
{
    using Dialog = ui::ArrangePlaylistDialog;
    QVector<Dialog::Clip> clips;
    for (const char* name : {"a", "b", "c", "d", "e"}) {
        Dialog::Clip clip;
        clip.id = QUuid::createUuid();
        clip.name = QString::fromLatin1(name);
        clips.append(clip);
    }
    const auto names = [](const Dialog& dialog) {
        QString result;
        for (const Dialog::Clip& c : dialog.clips()) result += c.name;
        return result;
    };
    Dialog dialog(clips, {});
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));

    // Move to a number: the first picked clip lands there, the rest follow.
    dialog.selectRows({4});
    dialog.moveSelectedTo(2);
    QCOMPARE(names(dialog), QStringLiteral("aebcd"));
    dialog.selectRows({0, 1});
    dialog.moveSelectedTo(99); // past the end: to the bottom
    QCOMPARE(names(dialog), QStringLiteral("bcdae"));

    // The Move to # box, with Enter moving rather than closing the window.
    auto* number = dialog.findChild<QSpinBox*>(QStringLiteral("ArrangeMoveToNumber"));
    QVERIFY(number);
    dialog.selectRows({2});
    QCOMPARE(number->value(), 3); // starts at where the clip is
    number->setFocus();
    number->setValue(1);
    QTest::keyClick(number, Qt::Key_Return);
    QCOMPARE(names(dialog), QStringLiteral("dbcae"));
    QVERIFY(dialog.isVisible());

    // Typing a number on the list moves the current clip there.
    QTreeWidget* list = dialog.list();
    list->setFocus();
    list->setCurrentItem(list->topLevelItem(4));
    dialog.selectRows({4});
    QTest::keyClick(list, Qt::Key_2);
    QTRY_VERIFY(list->findChild<QSpinBox*>(QStringLiteral("ArrangePositionEditor")));
    QTest::keyClick(list->findChild<QSpinBox*>(QStringLiteral("ArrangePositionEditor")), Qt::Key_Return);
    QTRY_COMPARE(names(dialog), QStringLiteral("debca"));
    QVERIFY(dialog.isVisible());
    QCOMPARE(list->topLevelItem(1)->text(0), QStringLiteral("2"));
}

void TestPlaylistPanel::arrangingKeepsTheLoadedClipAndShowsCategories()
{
    QTemporaryDir directory;
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(fixture("atk_fixture_48f.mp4")));
    project.addSource(std::make_shared<media::MediaSource>(fixture("atk_review_10s.mkv")));
    project.setActiveIndex(0);
    const QString path = directory.filePath(QStringLiteral("arrange.atkproj"));
    QVERIFY(project::ProjectSerializer::save(project, path).ok);

    ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openProjectFile(path);
    auto* panel = window.findChild<ui::SourcesPanel*>();
    QVERIFY(panel);
    QVERIFY(panel->findChild<QPushButton*>(QStringLiteral("PlaylistArrangeButton")));
    QTRY_COMPARE_WITH_TIMEOUT(panel->list()->count(), 2, 5000);
    const QUuid first = window.project()->entries().at(0).id;
    const QUuid second = window.project()->entries().at(1).id;

    ui::ArrangePlaylistDialog::Clip a, b;
    a.id = first;
    a.category = QStringLiteral("Needs work");
    b.id = second;
    window.applyPlaylistArrangement({b, a}, {QStringLiteral("Needs work"), QStringLiteral("Done")});
    QCOMPARE(window.project()->entries().at(0).id, second);
    QCOMPARE(window.project()->currentSourceId(), first); // still the loaded clip
    QCOMPARE(window.project()->activeIndex(), 1);
    QCOMPARE(window.project()->categories(), (QStringList{"Needs work", "Done"}));
    QTRY_COMPARE(panel->list()->item(1)->data(role::Category).toString(), QStringLiteral("Needs work"));
    QVERIFY(panel->list()->item(0)->data(role::Category).toString().isEmpty());
    QCOMPARE(panel->list()->item(1)->data(role::Order).toInt(), 2);
    QVERIFY(window.project()->needsSavePrompt());
}

void TestPlaylistPanel::inOutButtonsMarkTheTimeline()
{
    QTemporaryDir directory;
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(fixture("atk_fixture_48f.mp4")));
    project.setActiveIndex(0);
    const QString path = directory.filePath(QStringLiteral("range.atkproj"));
    QVERIFY(project::ProjectSerializer::save(project, path).ok);

    ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.openProjectFile(path);
    auto* timelineWidget = window.findChild<ui::TimelineWidget*>();
    timeline::TimelineModel* model = timelineWidget->model();
    QTRY_COMPARE_WITH_TIMEOUT(model->frameCount(), qint64(48), 10000);
    QToolButton* setIn = window.setInButton();
    QToolButton* setOut = window.setOutButton();
    QVERIFY(setIn && setIn->isVisible() && setIn->isEnabled());
    QVERIFY(setOut && setOut->isVisible() && setOut->isEnabled());
    QCOMPARE(timelineWidget->inMarkX(), -1);

    // A shortcut change must update the visible hints immediately.
    auto* commands = window.findChild<ui::CommandRegistry*>();
    QVERIFY(commands);
    QCOMPARE(commands->action(commands::CommandId::SetRangeIn)->shortcut(), QKeySequence(QStringLiteral("I")));
    QCOMPARE(commands->action(commands::CommandId::SetRangeOut)->shortcut(), QKeySequence(QStringLiteral("O")));
    QVERIFY(setIn->toolTip().contains(QStringLiteral("(I)")));
    QVERIFY(setOut->toolTip().contains(QStringLiteral("(O)")));
    commands->setShortcut(commands::CommandId::SetRangeIn, QKeySequence(QStringLiteral("Alt+I")));
    QVERIFY(setIn->toolTip().contains(QStringLiteral("Alt+I")));
    QVERIFY(window.inOutToggle()->toolTip().contains(QStringLiteral("Alt+I")));
    commands->resetShortcutsToDefaults();
    QVERIFY(setIn->toolTip().contains(QStringLiteral("(I)")));

    // In on frame 11, out on frame 30: two marks on the timeline, which still
    // shows the whole clip, saved with the clip.
    window.playbackController()->seekFrame(10);
    QTRY_COMPARE_WITH_TIMEOUT(model->currentFrame(), qint64(10), 5000);
    window.activateWindow();
    QTRY_VERIFY(window.isActiveWindow());
    window.setFocus();
    auto* brush = window.findChild<ui::AnnotationToolbar*>();
    QVERIFY(brush);
    const auto initialSize = brush->settings().activeSizePixels();
    QTest::keyClick(&window, Qt::Key_BracketLeft);
    QCOMPARE(brush->settings().activeSizePixels(), initialSize);
    QTest::keyClick(&window, Qt::Key_BracketRight);
    QCOMPARE(brush->settings().activeSizePixels(), initialSize);
    QVERIFY(!model->hasPlaybackMarks());
    QTest::keyClick(&window, Qt::Key_I);
    QCOMPARE(model->playbackRange().startFrame, qint64(10));
    window.playbackController()->seekFrame(29);
    QTRY_COMPARE_WITH_TIMEOUT(model->currentFrame(), qint64(29), 5000);
    QTest::keyClick(&window, Qt::Key_O);
    QCOMPARE(model->playbackRange(), (timeline::PlaybackRange{10, 29, true}));
    QCOMPARE(model->viewport().startFrame(), qint64(0));
    QCOMPARE(model->viewport().endFrame(), qint64(47));
    QCOMPARE(model->effectiveStartFrame(), qint64(10));
    QCOMPARE(model->effectiveEndFrame(), qint64(29));
    QVERIFY(timelineWidget->inMarkX() >= 0);
    QVERIFY(timelineWidget->outMarkX() > timelineWidget->inMarkX());
    QVERIFY(setIn->property("markSet").toBool());
    QVERIFY(setIn->toolTip().contains(QStringLiteral("11")));
    QCOMPARE(window.project()->entries().at(0).playbackRange, (timeline::PlaybackRange{10, 29, true}));

    // Drawing keeps I and O available. Brackets change the brush only.
    QTest::keyClick(&window, Qt::Key_D);
    QVERIFY(commands->isDrawing());
    window.playbackController()->seekFrame(15);
    QTRY_COMPARE_WITH_TIMEOUT(model->currentFrame(), qint64(15), 5000);
    QTest::keyClick(&window, Qt::Key_BracketLeft);
    QVERIFY(brush->settings().activeSizePixels() < initialSize);
    QTest::keyClick(&window, Qt::Key_BracketRight);
    QCOMPARE(brush->settings().activeSizePixels(), initialSize);
    QCOMPARE(model->playbackRange(), (timeline::PlaybackRange{10, 29, true}));
    QTest::keyClick(&window, Qt::Key_I);
    QCOMPARE(model->playbackRange(), (timeline::PlaybackRange{15, 29, true}));
    window.playbackController()->seekFrame(24);
    QTRY_COMPARE_WITH_TIMEOUT(model->currentFrame(), qint64(24), 5000);
    QTest::keyClick(&window, Qt::Key_O);
    QCOMPARE(model->playbackRange(), (timeline::PlaybackRange{15, 24, true}));
    QTest::keyClick(&window, Qt::Key_D);
    window.playbackController()->seekFrame(10);
    QTRY_COMPARE_WITH_TIMEOUT(model->currentFrame(), qint64(10), 5000);
    setIn->click();

    // The playhead can still go past the out point, to set a later one.
    window.playbackController()->seekFrame(40);
    QTRY_COMPARE_WITH_TIMEOUT(model->currentFrame(), qint64(40), 5000);
    setOut->click();
    QCOMPARE(model->playbackRange(), (timeline::PlaybackRange{10, 40, true}));

    // The On/Off toggle: off hides the marks and plays the whole clip, and
    // the clip saves them switched off; on brings them back.
    QToolButton* toggle = window.inOutToggle();
    QVERIFY(toggle && toggle->isVisible() && toggle->isEnabled() && toggle->isChecked());
    toggle->click();
    QVERIFY(!toggle->isChecked());
    QVERIFY(!model->hasPlaybackMarks() && model->hasKeptMarks());
    QCOMPARE(timelineWidget->inMarkX(), -1);
    QCOMPARE(model->effectiveStartFrame(), qint64(0));
    QCOMPARE(model->effectiveEndFrame(), qint64(47));
    QCOMPARE(window.project()->entries().at(0).playbackRange, (timeline::PlaybackRange{10, 40, false}));
    toggle->click();
    QVERIFY(toggle->isChecked());
    QCOMPARE(model->playbackRange(), (timeline::PlaybackRange{10, 40, true}));
    QCOMPARE(commands->action(commands::CommandId::ToggleInOut)->shortcut(), QKeySequence(QStringLiteral("\\")));

    commands->setShortcut(commands::CommandId::ToggleInOut, QKeySequence(QStringLiteral("Alt+R")));
    QVERIFY(toggle->toolTip().contains(QStringLiteral("Alt+R")));
    QTest::keyClick(&window, Qt::Key_R, Qt::AltModifier);
    QVERIFY(!toggle->isChecked());
    QVERIFY(!model->hasPlaybackMarks() && model->hasKeptMarks());
    QTest::keyClick(&window, Qt::Key_R, Qt::AltModifier);
    QVERIFY(toggle->isChecked());
    QCOMPARE(model->playbackRange(), (timeline::PlaybackRange{10, 40, true}));

    // Right-click on any of the buttons clears both marks.
    QAction* clear = commands->action(commands::CommandId::ClearRange);
    QCOMPARE(setIn->contextMenuPolicy(), Qt::CustomContextMenu);
    QVERIFY(clear->isEnabled());
    clear->trigger();
    QVERIFY(!model->hasPlaybackMarks());
    QCOMPARE(timelineWidget->outMarkX(), -1);
    QVERIFY(!setIn->property("markSet").toBool());
    QVERIFY(!clear->isEnabled());
    QVERIFY(!toggle->isEnabled());
    QCOMPARE(model->effectiveEndFrame(), qint64(47));
}

void TestPlaylistPanel::categoryHeadingsAndFilter()
{
    project::Project project;
    for (const char* name : {"a.mp4", "b.mp4", "c.mp4", "d.mp4", "e.mp4"})
        project.addSource(readySource(fixture(name), 24));
    project.setActiveIndex(0);
    ui::SourcesPanel panel;
    panel.resize(300, 600);
    panel.show();
    panel.setProject(&project);
    QListWidget* list = panel.list();
    QComboBox* filter = panel.categoryFilterBox();
    QVERIFY(filter);
    // No categories in use: no headings and no filter, as before.
    QVERIFY(filter->parentWidget()->isHidden());
    for (int row = 0; row < list->count(); ++row)
        QVERIFY(list->item(row)->data(role::GroupHeading).toString().isEmpty());

    // Layout, Layout, none, Animation, Layout.
    const auto& entries = project.entries();
    project.setClipCategory(entries.at(0).id, QStringLiteral("Layout"));
    project.setClipCategory(entries.at(1).id, QStringLiteral("Layout"));
    project.setClipCategory(entries.at(3).id, QStringLiteral("Animation"));
    project.setClipCategory(entries.at(4).id, QStringLiteral("Layout"));
    QVERIFY(!filter->parentWidget()->isHidden());
    const auto heading = [list](int row) { return list->item(row)->data(role::GroupHeading).toString(); };
    QCOMPARE(heading(0), QStringLiteral("Layout"));
    QCOMPARE(list->item(0)->data(role::GroupCount).toInt(), 2);
    QVERIFY(heading(1).isEmpty());
    QCOMPARE(heading(2), QStringLiteral("No category"));
    QCOMPARE(heading(3), QStringLiteral("Animation"));
    QCOMPARE(heading(4), QStringLiteral("Layout"));
    // A card that starts a group is taller, for its heading.
    QCOMPARE(list->sizeHintForRow(0), ui::PlaylistCardDelegate::kCardHeight + ui::PlaylistCardDelegate::kHeadingHeight);
    QCOMPARE(list->sizeHintForRow(1), ui::PlaylistCardDelegate::kCardHeight);

    // Filter choices: all, the categories in the project's order, and none.
    QStringList choices;
    for (int i = 0; i < filter->count(); ++i) choices << filter->itemText(i);
    QCOMPARE(choices, (QStringList{"All categories", "Layout", "Animation", "No category"}));

    // One category: the others are hidden, and its clips form one group.
    filter->setCurrentIndex(1);
    emit filter->activated(1);
    QCOMPARE(panel.categoryFilter(), QStringLiteral("Layout"));
    QVERIFY(!list->isRowHidden(0) && !list->isRowHidden(1) && !list->isRowHidden(4));
    QVERIFY(list->isRowHidden(2) && list->isRowHidden(3));
    QCOMPARE(heading(0), QStringLiteral("Layout"));
    QCOMPARE(list->item(0)->data(role::GroupCount).toInt(), 3);
    QVERIFY(heading(4).isEmpty());
    QVERIFY(panel.showsCategory(QStringLiteral("Layout")) && !panel.showsCategory(QString()));

    // "No category" shows the clips without one; the filter survives a refresh.
    panel.setCategoryFilter(QStringLiteral(""));
    QVERIFY(!list->isRowHidden(2));
    QVERIFY(list->isRowHidden(0));
    project.setActiveIndex(1);
    QVERIFY(!list->isRowHidden(2) && list->isRowHidden(0));
    QVERIFY(!panel.grab().isNull());

    // Back to all.
    panel.setCategoryFilter(QString());
    for (int row = 0; row < list->count(); ++row) QVERIFY(!list->isRowHidden(row));
    QVERIFY(panel.showsCategory(QStringLiteral("Animation")));
}

QTEST_MAIN(TestPlaylistPanel)
#include "tst_playlistpanel.moc"
