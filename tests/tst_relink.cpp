#include "project/MediaRelink.h"
#include "platform/PlatformInfo.h"
#include "playback/CompareVideoLane.h"
#include "review/BatchRename.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "review/ReviewLibrary.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/SourcesPanel.h"
#include "ui/Theme.h"
#include "ui/ViewerWidget.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QTimer>

using namespace atk;

namespace {

bool picture(const QString& path, int red = 100)
{
    QImage image(64, 32, QImage::Format_RGB32);
    image.fill(QColor(red, 20, 70));
    return image.save(path);
}

bool movie(const QString& path)
{
    return QFile::copy(QDir(QString::fromUtf8(ATK_TEST_MEDIA_DIR)).filePath(QStringLiteral("atk_fixture_48f.mp4")), path);
}

auto source(const QString& path, const media::ImageSourceOptions& options = {})
{
    auto result = std::make_shared<media::MediaSource>(path);
    result->setImageOptions(options);
    return result;
}

bool chooseFile(const QString& path, const std::function<void()>& invoke)
{
    bool selected = false;
    QTimer driver;
    QObject::connect(&driver, &QTimer::timeout, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        auto* picker = qobject_cast<QFileDialog*>(dialog);
        if (!picker) return;
        auto close = qScopeGuard([dialog] { dialog->reject(); });
        picker->setDirectory(QFileInfo(path).absolutePath());
        auto* edit = picker->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
        if (!edit) return;
        edit->setText(QFileInfo(path).fileName());
        selected = picker->selectedFiles() == QStringList{path};
        if (!selected) return;
        close.dismiss();
        dialog->accept();
    });
    driver.start(20);
    invoke();
    return selected;
}

bool capture(QWidget* widget, const QString& name)
{
    const QString output = qEnvironmentVariable("ATK_PROOF_DIR");
    return output.isEmpty() || widget->grab().save(QDir(output).filePath(name + QStringLiteral(".png")));
}

struct Session {
    QTemporaryDir dir;
    ui::MainWindow window{dir.filePath(QStringLiteral("settings.ini"))};
    QString path = dir.filePath(QStringLiteral("確認.atkproj"));
    QString file(const char* name) const { return dir.filePath(QString::fromUtf8(name)); }
    const QVector<project::SourceEntry>& entries() const { return window.project()->entries(); }
    QDialog* notice() const { return window.findChild<QDialog*>(QStringLiteral("MissingMediaDialog")); }
    QMessageBox* matches() const { return window.findChild<QMessageBox*>(QStringLiteral("RelinkMatchesDialog")); }
    bool prepare()
    {
        const QDir root(dir.path());
        if (!root.mkpath(QStringLiteral("old/sub")) || !root.mkpath(QStringLiteral("new/sub"))
            || !root.mkpath(QStringLiteral("new/none.mp4")) || !root.mkpath(QStringLiteral("other"))) return false;
        if (!movie(file("old/keep.mp4")) || !movie(file("new/renamed.mp4")) || !movie(file("new/b.mp4"))
            || !movie(file("new/keep.mp4")) || !movie(file("new/sub/none.mp4")) || !movie(file("new/c.mp4"))
            || !picture(file("new/card.png")) || !picture(file("new/shot.1001.png"), 10)
            || !picture(file("new/shot.1003.png"), 30) || !picture(file("new/shot.1004.png"), 40)) return false;
        project::Project model;
        for (const char* name : {"old/a.mp4", "other/b.mp4", "old/b.mp4", "old/keep.mp4",
                                 "old/none.mp4", "old/sub/c.mp4"})
            model.addSource(source(file(name)));
        model.addSource(source(file("old/card.png"), {80, {30000, 1001}}));
        model.addSource(source(file("old/shot.%04d.png"), {48, {24000, 1001}, 1001, 1003}));
        model.setActiveIndex(0);
        auto& entry = model.mutableEntries()[2];
        entry.displayName = QStringLiteral("Cut 20");
        entry.frameOffset = -7;
        entry.category = QStringLiteral("チェック");
        entry.status = project::ClipStatus::NeedsChanges;
        entry.playbackRange = {3, 15, true};
        entry.bookmarks.append({1, timeline::BookmarkType::Range, 3, 9, 0, QStringLiteral("B"), QStringLiteral("OK"), 1});
        if (!entry.footageMarkers.change(std::nullopt, timeline::FootageMarker{7, 12, QStringLiteral("C")})) return false;
        annotation::FrameAnnotation frame;
        frame.frame = 8;
        frame.notes.append({1, QStringLiteral("タイミング"), QStringLiteral("監督"), 123456, true});
        annotation::AnnotationItem arrow;
        arrow.id = 2;
        arrow.tool = annotation::AnnotationTool::Arrow;
        arrow.points = {{0.2f, 0.3f}, {0.8f, 0.9f}};
        frame.items.append(arrow);
        entry.annotations.setFrame(frame);
        return project::ProjectSerializer::save(model, path).ok;
    }

    bool open()
    {
        window.resize(1000, 680);
        window.show();
        return QTest::qWaitForWindowExposed(&window) && window.openProjectFile(path);
    }

    bool chooseFirst()
    {
        auto* button = notice()->findChild<QPushButton*>(QStringLiteral("RelinkMissing"));
        return button && chooseFile(file("new/renamed.mp4"), [button] { button->click(); });
    }

    bool chooseRow(int row, const QString& replacement)
    {
        auto* list = window.findChild<QListWidget*>(QStringLiteral("PlaylistList"));
        auto* action = window.findChild<QAction*>(QStringLiteral("playlist.relink"));
        if (!list || row >= list->count() || !action || !action->isEnabled()) return false;
        list->setCurrentRow(row, QItemSelectionModel::ClearAndSelect);
        return chooseFile(replacement, [action] { action->trigger(); });
    }
};

void verifyReview(const QVector<project::SourceEntry>& entries, const QVector<project::SourceEntry>& original)
{
    QCOMPARE(entries.size(), original.size());
    for (int i = 0; i < entries.size(); ++i) QCOMPARE(entries.at(i).id, original.at(i).id);
    const auto& after = entries.at(2);
    const auto& before = original.at(2);
    QCOMPARE(after.displayName, before.displayName);
    QCOMPARE(after.status, before.status);
    QCOMPARE(after.category, before.category);
    QCOMPARE(after.bookmarks, before.bookmarks);
    QCOMPARE(after.playbackRange, before.playbackRange);
    QCOMPARE(after.frameOffset, before.frameOffset);
    QCOMPARE(after.footageMarkers, before.footageMarkers);
    QCOMPARE(after.annotations, before.annotations);
    QCOMPARE(after.annotations.frame(8).notes.size(), 1);
    QCOMPARE(after.annotations.frame(8).items.size(), 1);
}

} // namespace

class TestRelink : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void exactPathsOnly();
#ifdef Q_OS_WIN
    void liveRenameAndClose();
    void externalChange_data();
    void externalChange();
#endif
    void openAndRecover();
    void openAnywayAndRelinkOne();
    void invalidSiblingAndCancel();
    void invalidFirstStopsBatch();
    void chooseAnotherOriginalFolder();
    void staleResultsIgnored();
    void referenceFrameSurvivesSave_data();
    void referenceFrameSurvivesSave();
    void slowOpen_data();
    void slowOpen();
private:
    ui::Language m_language;
};

void TestRelink::initTestCase()
{
    qApp->setAttribute(Qt::AA_DontUseNativeDialogs);
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    QVERIFY(m_language.install(QStringLiteral("ja")));
}

#ifdef Q_OS_WIN
void TestRelink::liveRenameAndClose()
{
    Session r;
    const auto a = r.file("A.mkv"), b = r.file("B.mp4");
    const auto movedA = r.file("素材/確認_01.mkv"), movedB = r.file("比較.mp4");
    QVERIFY(QDir(r.dir.path()).mkdir(QStringLiteral("素材")));
    QVERIFY(QFile::copy(QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_sync_10s.mkv"), a));
    QVERIFY(movie(b));
    project::Project model;
    model.addSource(source(a));
    model.addSource(source(b));
    auto& first = model.mutableEntries()[0];
    first.bookmarks.append({1, timeline::BookmarkType::Range, 3, 9, 125000, QStringLiteral("B"), QStringLiteral("OK"), 1});
    first.playbackRange = {3, 45, true};
    annotation::FrameAnnotation frame;
    frame.frame = 8;
    frame.notes.append({1, QStringLiteral("確認"), QStringLiteral("A"), 123456, true});
    first.annotations.setFrame(frame);
    model.mutableEntries()[1].displayName = QStringLiteral("Custom");
    QVERIFY(project::ProjectSerializer::save(model, r.path).ok);
    QVERIFY(r.open());
    auto* player = r.window.playbackController();
    QTRY_VERIFY(player->hasMedia() && player->metadata().hasAudio);
    QTRY_COMPARE(r.entries().at(1).availability, project::SourceAvailability::Ready);
    auto* compare = r.window.findChild<QAction*>(QStringLiteral("view.toggleComparison"));
    QVERIFY(compare && compare->isEnabled());
    compare->trigger();
    QTRY_VERIFY(r.window.compareVideoLane() && r.window.compareVideoLane()->isReady());
    player->seekFrame(14);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, qint64(14));
    const auto generation = player->currentVideoFrame().sourceGeneration;
    QVERIFY(QFile::rename(a, movedA));
    QVERIFY(QFile::rename(b, movedB));
    // Returning a different movie to the old location must not steal the review.
    QVERIFY(movie(a));
    // Windows may normalize the spelling of the system temp directory.
    QTRY_COMPARE(QFileInfo(player->metadata().filePath), QFileInfo(movedA));
    QTRY_COMPARE(QFileInfo(r.window.compareVideoLane()->metadata().filePath), QFileInfo(movedB));
    QCOMPARE(player->currentVideoFrame().frameIndex, qint64(14));
    QCOMPARE(player->currentVideoFrame().sourceGeneration, generation);
    QCOMPARE(r.entries().at(0).displayName, QStringLiteral("確認_01.mkv"));
    QCOMPARE(r.entries().at(1).displayName, QStringLiteral("Custom"));
    QCOMPARE(QFileInfo(r.window.exportSnapshot().sourceA.path), QFileInfo(movedA));
    QCOMPARE(QFileInfo(r.window.exportSnapshot().sourceB.path), QFileInfo(movedB));
    QVERIFY(r.window.project()->needsSavePrompt());
    // Both names can change in a single interval, including a swap.
    const auto swap = [&] {
        return QFile::rename(movedA, r.file("swap.tmp")) && QFile::rename(movedB, movedA)
            && QFile::rename(r.file("swap.tmp"), movedB);
    };
    QVERIFY(swap());
    QTRY_COMPARE(QFileInfo(player->metadata().filePath), QFileInfo(movedB));
    QTRY_COMPARE(QFileInfo(r.window.compareVideoLane()->metadata().filePath), QFileInfo(movedA));
    QCOMPARE(QFileInfo(player->waveformSourcePath()), QFileInfo(movedB));
    QVERIFY(swap());
    QTRY_COMPARE(QFileInfo(player->metadata().filePath), QFileInfo(movedA));
    QTRY_COMPARE(QFileInfo(r.window.compareVideoLane()->metadata().filePath), QFileInfo(movedB));
    auto* close = r.window.findChild<QAction*>(QStringLiteral("file.closeSource"));
    QVERIFY(close && close->isEnabled());
    QCOMPARE(close->shortcut(), QKeySequence(QStringLiteral("Ctrl+W")));
    close->trigger();
    QVERIFY(!player->hasMedia());
    QVERIFY(!r.window.isComparisonActive());
    QTRY_VERIFY(!platform::PlatformInfo::isFileOpenElsewhere(movedA));
    QTRY_VERIFY(!platform::PlatformInfo::isFileOpenElsewhere(movedB));
    QVERIFY(project::ProjectSerializer::save(*r.window.project(), r.path).ok);
    project::Project restored;
    QVERIFY(project::ProjectSerializer::load(restored, r.path).ok);
    const auto& saved = restored.entries().first();
    QCOMPARE(saved.id, first.id);
    QCOMPARE(QFileInfo(saved.source->filePath()), QFileInfo(movedA));
    QCOMPARE(saved.annotations, first.annotations);
    QCOMPARE(saved.playbackRange, first.playbackRange);
    QCOMPARE(saved.bookmarks, first.bookmarks);
}

void TestRelink::externalChange_data()
{
    QTest::addColumn<bool>("replace");
    QTest::addColumn<bool>("closed");
    QTest::newRow("removed") << false << false;
    QTest::newRow("replaced") << true << false;
    QTest::newRow("removed-while-closed") << false << true;
    QTest::newRow("replaced-while-closed") << true << true;
}

void TestRelink::externalChange()
{
    QFETCH(bool, replace);
    QFETCH(bool, closed);
    Session r;
    const auto path = r.file("clip.mp4");
    QVERIFY(movie(path));
    QVERIFY(movie(r.file("other.mp4")));
    r.window.openMediaFile(path);
    auto* player = r.window.playbackController();
    QTRY_VERIFY(player->hasMedia());
    const auto identity = player->metadata().fileIdentity;
    const auto id = r.entries().first().id;
    annotation::SourceAnnotations notes;
    annotation::FrameAnnotation frame;
    frame.frame = 8;
    frame.notes.append({1, QStringLiteral("確認"), QStringLiteral("A"), 123456, true, QUuid::createUuid()});
    notes.setFrame(frame);
    QVERIFY(r.window.project()->setAnnotations(id, notes));
    if (closed) {
        r.window.findChild<QAction*>(QStringLiteral("file.closeSource"))->trigger();
        QTRY_VERIFY(!platform::PlatformInfo::isFileOpenElsewhere(path));
    }
    QVERIFY(QFile::remove(path));
    if (replace) QVERIFY(QFile::rename(r.file("other.mp4"), path));
    if (closed) r.window.findChild<ui::SourcesPanel*>()->sourceActivated(0);
    const auto prompt = [&] { return r.window.findChild<QMessageBox*>(QStringLiteral("MediaChangedDialog")); };
    QTRY_VERIFY(prompt() && prompt()->isVisible());
    QVERIFY(!player->hasMedia());
    QVERIFY(r.entries().first().isMissing());
    QCOMPARE(r.entries().first().annotations, notes);
    QVERIFY(project::ProjectSerializer::save(*r.window.project(), r.path).ok);
    project::Project restored;
    QVERIFY(project::ProjectSerializer::load(restored, r.path).ok);
    QVERIFY(restored.entries().first().isMissing());
    QCOMPARE(restored.entries().first().annotations, notes);
    if (replace) {
        QString error;
        QVERIFY(!r.window.applyRosterRename({{id, 0, QStringLiteral("new"), r.file("new.mp4")}}, true, false, &error));
        QVERIFY(!error.isEmpty() && QFile::exists(path) && !QFile::exists(r.file("new.mp4")));
        auto* reload = prompt()->findChild<QPushButton*>(QStringLiteral("LoadReplacement"));
        QVERIFY(reload);
        reload->click();
        QTRY_VERIFY(player->hasMedia());
        QVERIFY(player->metadata().fileIdentity != identity);
        QVERIFY(!r.entries().first().isMissing());
        QCOMPARE(r.entries().first().id, id);
        QCOMPARE(r.entries().first().annotations, notes);
    } else {
        prompt()->reject();
        QVERIFY(r.entries().first().isMissing());
    }
}
#endif

void TestRelink::exactPathsOnly()
{
    Session r;
    QVERIFY(r.prepare());
    project::Project model;
    QVERIFY(project::ProjectSerializer::load(model, r.path).ok);
    auto& entries = model.mutableEntries();
    // A second occurrence is an independent playlist item but one path test.
    entries.append(entries.at(2));
    entries.last().id = QUuid::createUuid();
    media::ImageSourceOptions longSequence{48, {25, 1}, 1, 1000000};
    entries[7].source->setImageOptions(longSequence);
    const auto plan = project::planRelink(entries, 0, r.file("new/renamed.mp4"), {});
    QStringList queries;
    const auto matches = project::findRelinkMatches(plan, [&](const QString& path) {
        queries << path;
        return QFileInfo(path).isFile();
    });
    QCOMPARE(queries, QStringList({r.file("new/b.mp4"), r.file("new/none.mp4"), r.file("new/card.png"),
                                   r.file("new/shot.0001.png"), r.file("new/shot.0002.png"),
                                   r.file("new/shot.1000000.png")}));
    QCOMPARE(matches.size(), 4);
    QCOMPARE(matches.first().path, r.file("new/renamed.mp4"));
    QCOMPARE(matches.last().id, entries.last().id);
    QCOMPARE(project::planRelink(entries, 3, r.file("new/keep.mp4"), {}).size(), 1);
    queries.clear();
    QVERIFY(project::findRelinkMatches(plan, [&](const QString& path) {
        queries << path;
        return true;
    }, [&] { return !queries.isEmpty(); }).isEmpty());
    QCOMPARE(queries.size(), 1);
}

void TestRelink::openAndRecover()
{
    Session r;
    QVERIFY(r.prepare());
    QVERIFY(r.open());
    QTRY_VERIFY(r.notice() && r.notice()->isVisible());
    QCOMPARE(r.window.project()->activeIndex(), 3);
    const auto original = r.entries();
    auto* count = r.notice()->findChild<QLabel*>(QStringLiteral("MissingMediaCount"));
    auto* list = r.notice()->findChild<QComboBox*>(QStringLiteral("MissingMediaList"));
    QVERIFY(count && list);
    QCOMPARE(count->text(), QStringLiteral("リンク切れの素材が 7 件あります"));
    QCOMPARE(list->count(), 7);
    QCOMPARE(list->currentData().toUuid(), original.first().id);
    QCOMPARE(list->itemData(1).toUuid(), original.at(1).id);
    QVERIFY(capture(r.notice(), QStringLiteral("missing")));
    QVERIFY(r.chooseFirst());
    QTRY_VERIFY(r.matches() && r.matches()->isVisible());
    QVERIFY(r.matches()->text().contains(QStringLiteral("ほかに 3 件")));
    QVERIFY(r.matches()->text().contains(QStringLiteral("含めて 4 件")));
    QVERIFY(r.matches()->detailedText().contains(QStringLiteral("b.mp4")));
    QVERIFY(!r.matches()->detailedText().contains(QStringLiteral("keep.mp4")));
    QVERIFY(!r.matches()->detailedText().contains(QStringLiteral("none.mp4")));
    QVERIFY(capture(r.matches(), QStringLiteral("confirm")));
    QVERIFY(!r.window.project()->isModified());
    QCOMPARE(r.entries().first().source->filePath(), r.file("old/a.mp4"));
    QTRY_COMPARE(r.entries().at(3).availability, project::SourceAvailability::Ready);
    QSignalSpy changes(r.window.project(), &project::Project::entriesChanged);
    r.matches()->findChild<QPushButton*>(QStringLiteral("RelinkAll"))->click();
    QTRY_VERIFY(r.window.project()->isModified());
    QCOMPARE(changes.count(), 1);
    QCOMPARE(r.entries().at(0).source->filePath(), r.file("new/renamed.mp4"));
    QCOMPARE(r.entries().at(2).source->filePath(), r.file("new/b.mp4"));
    QCOMPARE(r.entries().at(6).source->imageOptions(), (media::ImageSourceOptions{80, {30000, 1001}}));
    QCOMPARE(r.entries().at(7).source->filePath(), r.file("new/shot.%04d.png"));
    QCOMPARE(r.entries().at(7).source->imageOptions(), (media::ImageSourceOptions{48, {24000, 1001}, 1001, 1003, 1001}));
    QCOMPARE(r.entries().at(7).source->metadata().sequenceMissingFrames, qint64{-1});
    for (int i : {0, 2, 6, 7}) QCOMPARE(r.entries().at(i).availability, project::SourceAvailability::Ready);
    for (int i : {1, 3, 4, 5}) QCOMPARE(r.entries().at(i).source, original.at(i).source);
    QCOMPARE(r.window.project()->activeIndex(), 3);
    verifyReview(r.entries(), original);
    r.window.findChild<QAction*>(QStringLiteral("file.saveProject"))->trigger();
    QVERIFY(!r.window.project()->isModified());
    QVERIFY(r.window.openProjectFile(r.path));
    QTRY_VERIFY(r.notice());
    QCOMPARE(r.notice()->findChild<QComboBox*>()->count(), 3);
    verifyReview(r.entries(), original);
    for (int i : {1, 4, 5}) {
        QVERIFY(r.entries().at(i).isMissing());
        QCOMPARE(r.entries().at(i).source->filePath(), original.at(i).source->filePath());
    }
    for (int i : {0, 2, 3, 6, 7}) QVERIFY(!r.entries().at(i).isMissing());
}

void TestRelink::openAnywayAndRelinkOne()
{
    Session r;
    QVERIFY(r.prepare());
    QVERIFY(r.open());
    QVERIFY(r.notice());
    r.notice()->findChild<QPushButton*>(QStringLiteral("OpenAnyway"))->click();
    QTRY_VERIFY(!r.notice());
    const auto before = r.entries();
    QVERIFY(!r.window.project()->isModified());
    QVERIFY(r.chooseRow(0, r.file("new/renamed.mp4")));
    QTRY_VERIFY(r.matches());
    // No sibling must be validated on the one-file branch.
    QVERIFY(QFile::remove(r.file("new/b.mp4")));
    r.matches()->findChild<QPushButton*>(QStringLiteral("RelinkOne"))->click();
    QTRY_VERIFY(!r.entries().first().isMissing());
    for (int i = 1; i < r.entries().size(); ++i) QCOMPARE(r.entries().at(i).source, before.at(i).source);
    verifyReview(r.entries(), before);
}

void TestRelink::invalidSiblingAndCancel()
{
    Session r;
    QVERIFY(r.prepare());
    QFile bad(r.file("new/b.mp4"));
    QVERIFY(bad.open(QIODevice::WriteOnly | QIODevice::Truncate));
    bad.write("not a video");
    bad.close();
    QVERIFY(r.open());
    const auto before = r.entries();
    QVERIFY(r.chooseFirst());
    QTRY_VERIFY(r.matches());
    // The corrupt file counts as an exact name match before any probe.
    QVERIFY(r.matches()->text().contains(QStringLiteral("ほかに 3 件")));
    r.matches()->button(QMessageBox::Cancel)->click();
    QTRY_VERIFY(!r.matches());
    QVERIFY(!r.window.project()->isModified());
    QVERIFY(r.chooseRow(0, r.file("new/renamed.mp4")));
    QTRY_VERIFY(r.matches());
    bool warned = false;
    QTimer closer;
    connect(&closer, &QTimer::timeout, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box || box == r.matches()) return;
        warned = box->text().contains(QStringLiteral("1 件は確認できなかった"));
        box->accept();
    });
    closer.start(20);
    r.matches()->findChild<QPushButton*>(QStringLiteral("RelinkAll"))->click();
    QTRY_VERIFY(warned);
    QVERIFY(!r.entries().first().isMissing());
    QVERIFY(r.entries().at(2).isMissing());
    QCOMPARE(r.entries().at(2).source->filePath(), r.file("old/b.mp4"));
    QVERIFY(!r.entries().at(6).isMissing());
    QVERIFY(!r.entries().at(7).isMissing());
    verifyReview(r.entries(), before);
}

void TestRelink::invalidFirstStopsBatch()
{
    Session r;
    QVERIFY(r.prepare());
    QFile bad(r.file("new/renamed.mp4"));
    QVERIFY(bad.open(QIODevice::WriteOnly | QIODevice::Truncate));
    bad.write("broken");
    bad.close();
    QVERIFY(r.open());
    const auto before = r.entries();
    QVERIFY(r.chooseFirst());
    QTRY_VERIFY(r.matches());
    bool rejected = false;
    QTimer closer;
    connect(&closer, &QTimer::timeout, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box || box == r.matches()) return;
        rejected = box->icon() == QMessageBox::Critical;
        box->accept();
    });
    closer.start(20);
    r.matches()->findChild<QPushButton*>(QStringLiteral("RelinkAll"))->click();
    QTRY_VERIFY(rejected);
    QVERIFY(!r.window.project()->isModified());
    for (int i = 0; i < r.entries().size(); ++i) QCOMPARE(r.entries().at(i).source, before.at(i).source);
}

void TestRelink::chooseAnotherOriginalFolder()
{
    Session r;
    QVERIFY(r.prepare());
    // Even a folder review with automatic new-clip detection must skip
    // discovery when any of its saved paths is missing.
    review::ReviewInfo info;
    info.projectPath = r.path;
    info.folder = r.file("new");
    info.trackFolder = true;
    info.includeSubfolders = true;
    const auto id = r.window.reviewLibrary()->add(info);
    r.window.showReviewLibrary();
    r.window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&r.window));
    bool newClips = false;
    QTimer driver;
    connect(&driver, &QTimer::timeout, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            newClips = true;
            box->reject();
        }
    });
    driver.start(20);
    QVERIFY(r.window.openReview(id));
    driver.stop();
    QVERIFY(!newClips);
    QVERIFY(r.notice());
    r.notice()->findChild<QComboBox*>()->setCurrentIndex(1);
    auto* button = r.notice()->findChild<QPushButton*>(QStringLiteral("RelinkMissing"));
    QVERIFY(chooseFile(r.file("new/b.mp4"), [button] { button->click(); }));
    QTRY_VERIFY(!r.entries().at(1).isMissing());
    QVERIFY(!r.matches());
    QCOMPARE(r.entries().at(1).source->filePath(), r.file("new/b.mp4"));
    QVERIFY(r.entries().at(2).isMissing());
    QVERIFY(r.entries().at(6).isMissing());
}

void TestRelink::staleResultsIgnored()
{
    Session r;
    QVERIFY(r.prepare());
    QVERIFY(r.open());
    const auto original = r.entries();
    auto targets = project::planRelink(original, 0, r.file("new/renamed.mp4"), {});
    for (auto& target : targets) {
        target.metadata.filePath = target.path;
        target.metadata.hasVideo = true;
        target.metadata.frameCount = 48;
    }
    auto* model = r.window.project();
    model->moveSource(0, 1);
    model->mutableEntries()[2].missing = false;
    model->mutableEntries()[2].availability = project::SourceAvailability::Ready;
    model->removeSourceAt(6);
    model->mutableEntries()[4].source = source(r.file("other/newer.mp4"));
    const auto recovered = model->recoverMissingMedia(targets);
    QCOMPARE(recovered, QSet<QUuid>({original.at(0).id, original.at(7).id}));
    QCOMPARE(r.entries().at(1).source->filePath(), r.file("new/renamed.mp4"));
    QCOMPARE(r.entries().at(2).source, original.at(2).source);
    QCOMPARE(r.entries().at(4).source->filePath(), r.file("other/newer.mp4"));
    QVERIFY(model->recoverMissingMedia(targets).isEmpty());

    // Reopen the old ids and start actual queued work, then switch projects.
    QVERIFY(r.window.openProjectFile(r.path));
    QTRY_VERIFY(r.notice() && r.notice()->isVisible());
    QVERIFY(r.chooseFirst());
    QTRY_VERIFY(r.matches());
    r.matches()->findChild<QPushButton*>(QStringLiteral("RelinkAll"))->click();
    QVERIFY(r.window.openProjectFile(r.path));
    QTRY_COMPARE(r.entries().at(3).availability, project::SourceAvailability::Ready);
    QVERIFY(!model->isModified());
    QCOMPARE(r.entries().first().source->filePath(), r.file("old/a.mp4"));
    QVERIFY(r.entries().first().isMissing());
}

void TestRelink::referenceFrameSurvivesSave_data()
{
    QTest::addColumn<bool>("samePattern");
    QTest::newRow("moved") << false;
    QTest::newRow("same-path-new-reference") << true;
}

void TestRelink::referenceFrameSurvivesSave()
{
    QFETCH(bool, samePattern);
    Session r;
    project::Project model;
    const auto old = r.file(samePattern ? "renamed.%04d.png" : "old/shot.%04d.png");
    const auto frame = r.file("renamed.0536.png");
    QVERIFY(picture(frame));
    media::ImageSourceOptions options{48, {24000, 1001}, 501, 600};
    model.addSource(source(old, options));
    QVERIFY(project::ProjectSerializer::save(model, r.path).ok);
    QVERIFY(r.open());
    QCOMPARE(r.window.project()->activeIndex(), -1);
    QVERIFY(r.notice());
    auto* button = r.notice()->findChild<QPushButton*>(QStringLiteral("RelinkMissing"));
    QVERIFY(chooseFile(frame, [button] { button->click(); }));
    QTRY_COMPARE(r.window.project()->activeIndex(), 0);
    QTRY_VERIFY(r.window.playbackController()->hasMedia());
    QVERIFY(!r.matches());
    options.sequenceReference = 536;
    QCOMPARE(r.entries().first().source->imageOptions(), options);
    QCOMPARE(r.entries().first().source->filePath(), r.file("renamed.%04d.png"));
    QVERIFY(r.window.project()->needsSavePrompt());
    r.window.findChild<QAction*>(QStringLiteral("file.saveProject"))->trigger();
    QVERIFY(!r.window.project()->isModified());
    QVERIFY(r.window.openProjectFile(r.path));
    QTRY_COMPARE(r.entries().first().availability, project::SourceAvailability::Ready);
    QVERIFY(!r.notice());
    QCOMPARE(r.entries().first().source->imageOptions(), options);
    QCOMPARE(r.entries().first().source->metadata().effectiveFrameCount(), qint64{100});
    QCOMPARE(r.entries().first().source->metadata().sequenceMissingFrames, qint64{-1});
    const auto reviewId = r.window.reviewLibrary()->findByProject(r.path)->id;
    QVERIFY(r.window.openReview(reviewId));
    QVERIFY(!r.notice());
}

void TestRelink::slowOpen_data()
{
    QTest::addColumn<bool>("cancel");
    QTest::newRow("cancel") << true;
    QTest::newRow("complete") << false;
}

void TestRelink::slowOpen()
{
    QFETCH(bool, cancel);
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QFutureWatcher::.*")));
    Session r;
    QVERIFY(r.prepare());
    r.window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&r.window));
    auto* pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    QSemaphore started, resume;
    pool->start([&] { started.release(); resume.acquire(); });
    const auto restore = qScopeGuard([&] {
        resume.release();
        pool->waitForDone();
        pool->setMaxThreadCount(threads);
    });
    QVERIFY(started.tryAcquire(1, 3000));
    int ticks = 0;
    QTimer heartbeat;
    connect(&heartbeat, &QTimer::timeout, [&] {
        ++ticks;
        if (auto* progress = r.window.findChild<QProgressDialog*>(QStringLiteral("ProjectOpenProgress"))) {
            if (progress->isVisible()) {
                if (cancel) progress->findChild<QPushButton*>()->click();
                else resume.release();
            }
        }
        if (ticks == 80) resume.release();
    });
    heartbeat.start(20);
    QCOMPARE(r.window.openProjectFile(r.path), !cancel);
    QVERIFY(ticks > 3 && ticks < 80);
    resume.release();
    QVERIFY(pool->waitForDone(5000));
    QCoreApplication::processEvents();
    QCOMPARE(r.entries().isEmpty(), cancel);
    QCOMPARE(r.notice() == nullptr, cancel);
}

QTEST_MAIN(TestRelink)
#include "tst_relink.moc"
