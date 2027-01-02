#include "annotation/AnnotationTypes.h"
#include "project/ProjectSerializer.h"
#include "ui/AnnotationToolbar.h"
#include "ui/BatchNotesPdfDialog.h"
#include "ui/ExportDialog.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/NotesPanel.h"
#include "ui/ReviewMergeDialog.h"
#include "ui/ReviewNotesDialog.h"
#include "ui/SourcesPanel.h"
#include "ui/Theme.h"
#include "ui/ViewerWidget.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>

using namespace atk;
using namespace atk::annotation;
using namespace atk::project;
using namespace atk::ui;

namespace {

QString fixtureMovie() { return QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_sync_10s.mkv"); }

SourceEntry source(const QString& name, const QString& author, QColor color)
{
    SourceEntry entry;
    entry.source = std::make_shared<media::MediaSource>(name);
    entry.displayName = QStringLiteral("Edited Name");
    FrameAnnotation frame;
    frame.frame = 9;
    frame.notes.append({1, author + QStringLiteral("の指示"), author, 1700000000123, false});
    AnnotationItem image;
    image.id = 2;
    image.author = author;
    image.tool = AnnotationTool::Image;
    image.opacity = 0.7;
    image.rotation = 12;
    image.points = {{0.3f, 0.2f}, {0.7f, 0.8f}};
    QImage data(96, 72, QImage::Format_RGB32);
    data.fill(color);
    image.image = AnnotationImage::fromImage(data);
    frame.items.append(image);
    entry.annotations.setFrame(frame);
    return entry;
}

bool save(const QString& path, QVector<SourceEntry> entries)
{
    Project project;
    project.replace({}, {}, entries, entries.first().id);
    return ProjectSerializer::save(project, path).ok;
}

void proof(QWidget& widget, const QString& name)
{
    const QString folder = qEnvironmentVariable("ATK_PROOF_DIR");
    if (!folder.isEmpty()) QVERIFY(widget.grab().save(QDir(folder).filePath(name + QStringLiteral(".png"))));
}

// A merge may first run a short event loop for the worker. Wait for
// the actual confirmation dialog, and close it even on an assertion.
template<class Dialog, class Open, class Inspect>
void visit(Open open, Inspect inspect)
{
    QTimer poll;
    bool seen = false;
    QObject::connect(&poll, &QTimer::timeout, &poll, [&] {
        auto* dialog = qobject_cast<Dialog*>(QApplication::activeModalWidget());
        if (!dialog || !dialog->isVisible()) return;
        seen = true;
        poll.stop();
        const auto close = qScopeGuard([&] { if (dialog->isVisible()) dialog->reject(); });
        inspect(*dialog);
    });
    poll.start(20);
    QTimer::singleShot(10000, &poll, [] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) dialog->reject();
    });
    open();
    QVERIFY(seen);
}

void seek(MainWindow& window, int frame)
{
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->state() == playback::PlayerState::Ready, 10000);
    window.playbackController()->seekFrame(frame);
    QTRY_COMPARE(window.viewerA()->displayedFrameIndex(), frame);
}

} // namespace

class TestReviewMergeUi final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void mergeEmptyAndToggle();
    void addToCurrentAndRename();
    void fallbackAndAmbiguity();
    void offlineOnlyAndUndo();
    void sameLocalNoteIdOnDifferentClips();
    void exportByReviewer();
private:
    Language m_language;
};

void TestReviewMergeUi::initTestCase()
{
    qApp->setAttribute(Qt::AA_DontUseNativeDialogs);
    QVERIFY(m_language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(theme::styleSheet(true));
    QVERIFY(QFile::exists(fixtureMovie()));
}

void TestReviewMergeUi::mergeEmptyAndToggle()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("merge-ui-XXXXXX")));
    QVERIFY(dir.isValid());
    const auto first = dir.filePath("C001_T1.mov");
    const auto second = dir.filePath("C002.mov");
    QVERIFY(QFile::copy(fixtureMovie(), first));
    QVERIFY(QFile::copy(fixtureMovie(), second));
    const auto a = dir.filePath("演出.atkproj");
    const auto b = dir.filePath("作監.atkproj");
    QVERIFY(save(a, {source(first, "A", Qt::red), source(second, "A", Qt::green)}));
    QVERIFY(save(b, {source(dir.filePath("C001_T1.mp4"), "B", Qt::blue),
                     source("//old-nas.invalid/reviews/C003.mp4", "B", Qt::yellow)}));
    MainWindow window(dir.filePath("settings.ini"));
    window.resize(1420, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    auto* project = window.project();
    auto* notes = window.findChild<NotesPanel*>();
    QVERIFY(notes);
    notes->setReviewerName(QStringLiteral("監督"));
    auto* undo = window.findChild<QAction*>("draw.undo");
    auto* redo = window.findChild<QAction*>("draw.redo");
    QVERIFY(undo && redo && window.findChild<QAction*>("file.mergeReviews"));
    bool merged = false;
    const auto open = [&] { merged = window.mergeReviewFiles({a, b}); };
    visit<ReviewMergeDialog>(open, [&](auto& dialog) {
        QVERIFY(dialog.plan().ready());
        QCOMPARE(dialog.plan().rows.size(), 4);
        QCOMPARE(dialog.plan().change.additions.size(), 3);
        QCOMPARE(dialog.plan().merged, 1);
#ifdef Q_OS_WIN
        QCOMPARE(dialog.plan().offline, 1);
#endif
        proof(dialog, QStringLiteral("merge"));
        dialog.reject();
    });
    QVERIFY(!merged && project->entries().isEmpty() && !project->needsSavePrompt());
    QVERIFY(!undo->isEnabled());
    visit<ReviewMergeDialog>(open, [](ReviewMergeDialog& dialog) {
        dialog.findChild<QPushButton*>("ReviewMergeApply")->click();
    });
    QVERIFY(merged);
    QCOMPARE(project->entries().size(), 3);
    QVERIFY(notes->isVisible());
    QVERIFY(undo->isEnabled());
    QCOMPARE(project->entries()[0].annotations.frame(9).items.size(), 2);
    QCOMPARE(project->entries()[0].annotations.frame(9).notes.size(), 2);
    QVERIFY(project->entries()[2].reviewOffline);
#ifdef Q_OS_WIN
    seek(window, 9);
    auto* viewer = window.viewerA();
    QTRY_COMPARE(viewer->annotationFrame().items.size(), 2);
    auto* layers = notes->findChild<QTreeWidget*>("ReviewLayers");
    QVERIFY(layers && layers->isVisible());
    QCOMPARE(layers->topLevelItemCount(), 2);
    auto* authorA = layers->topLevelItem(0);
    auto* authorB = layers->topLevelItem(1);
    QCOMPARE(authorA->text(1), QStringLiteral("A"));
    QCOMPARE(authorA->text(2), QStringLiteral("2"));
    QCOMPARE(authorA->text(3), QStringLiteral("2"));
    QCOMPARE(authorB->checkState(4), Qt::Checked);
    QCOMPARE(notes->notes().size(), 2);
    proof(window, QStringLiteral("layers"));
    authorB->setCheckState(0, Qt::Unchecked);
    QCOMPARE(notes->notes().size(), 1);
    QCOMPARE(viewer->annotationFrame().items.first().author, QStringLiteral("A"));
    layers->setCurrentItem(authorB);
    auto* solo = notes->findChild<QPushButton*>("ReviewSolo");
    QVERIFY(solo);
    solo->click();
    QCOMPARE(notes->notes().first().note.author, QStringLiteral("B"));
    QCOMPARE(viewer->annotationFrame().items.size(), 1);
    QCOMPARE(viewer->annotationFrame().items.first().author, QStringLiteral("B"));
    solo->click();
    QCOMPARE(notes->notes().first().note.author, QStringLiteral("A"));
    notes->findChild<QPushButton*>("ReviewShowAll")->click();
    QCOMPARE(viewer->annotationFrame().items.size(), 2);
    window.findChild<QAction*>("draw.annotateMode")->trigger();
    const auto item = viewer->annotationFrame().items.first();
    QVERIFY(!viewer->selectItem(item.id));
    authorA->setCheckState(4, Qt::Unchecked);
    QVERIFY(viewer->selectItem(item.id));
    authorA->setCheckState(4, Qt::Checked);
    QCOMPARE(viewer->selectedItemId(), 0u);
    window.findChild<QAction*>("draw.clearFrame")->trigger();
    QCOMPARE(viewer->annotationFrame().items.size(), 2);
    window.findChild<QAction*>("draw.annotateMode")->trigger();
#endif
    auto* offline = notes->findChild<QComboBox*>("ReviewOfflineClips");
    QVERIFY(offline && offline->isVisible());
    int selected = offline->findData(project->entries()[2].id);
    QVERIFY(selected > 0);
    offline->setCurrentIndex(selected);
    emit offline->activated(selected);
    QCOMPARE(notes->notes().size(), 2);
    QCOMPARE(notes->notes().first().frame, 9);
    QVERIFY(!notes->composer()->isEnabled());
    visit<QDialog>([&] { emit notes->noteActivated(9); }, [](QDialog& dialog) {
        QCOMPARE(dialog.objectName(), QStringLiteral("OfflineReviewPreview"));
        proof(dialog, QStringLiteral("offline"));
    });
    visit<ReviewMergeDialog>(open, [&](auto& dialog) {
        QCOMPARE(dialog.plan().duplicates, 8);
        QVERIFY(!dialog.plan().ready());
        dialog.reject();
    });
    QVERIFY(!merged && undo->isEnabled());
#ifdef Q_OS_WIN
    authorA->setCheckState(0, Qt::Unchecked);
    QVERIFY(!window.visibleReviewers().accepts(QStringLiteral("A")));
#endif
    QCOMPARE(undo->text(), QStringLiteral("レビュー情報の統合を取り消す"));
    undo->trigger();
    QVERIFY(window.visibleReviewers().all());
    QVERIFY(project->entries().isEmpty());
    QVERIFY(project->lockedAuthors().isEmpty());
    QVERIFY(!project->needsSavePrompt());
    QVERIFY(redo->isEnabled());
    QCOMPARE(redo->text(), QStringLiteral("レビュー情報の統合をやり直す"));
    redo->trigger();
    QCOMPARE(undo->text(), QStringLiteral("レビュー情報の統合を取り消す"));
    QCOMPARE(project->entries().size(), 3);
    QCOMPARE(project->entries()[0].annotations.frame(9).items.size(), 2);
    QVERIFY(project->lockedAuthors().contains(QStringLiteral("A")));
#ifdef Q_OS_WIN
    seek(window, 9);
    QCOMPARE(window.viewerA()->annotationFrame().items.size(), 2);

    const auto third = project->entries()[2];
    const auto output = dir.filePath("combined.atkproj");
    QVERIFY(ProjectSerializer::save(*project, output).ok);
    QVERIFY(window.openProjectFile(output));
    auto* notice = window.findChild<QDialog*>("MissingMediaDialog");
    QVERIFY(notice && notice->isVisible());
    auto* missing = notice->findChild<QComboBox*>("MissingMediaList");
    QCOMPARE(missing->count(), 1);
    QCOMPARE(missing->currentData().toUuid(), third.id);
    QCOMPARE(project->entries()[2].annotations, third.annotations);
    const auto mediaPath = dir.filePath("C003.mp4");
    QVERIFY(QFile::copy(QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_fixture_48f.mp4"), mediaPath));
    visit<QFileDialog>([&] { notice->findChild<QPushButton*>("RelinkMissing")->click(); },
                       [&](QFileDialog& picker) {
        picker.setDirectory(dir.path());
        auto* edit = picker.findChild<QLineEdit*>("fileNameEdit");
        QVERIFY(edit);
        edit->setText("C003.mp4");
        QCOMPARE(picker.selectedFiles(), QStringList{mediaPath});
        static_cast<QDialog&>(picker).accept();
    });
    QTRY_VERIFY_WITH_TIMEOUT(!project->entries()[2].isMissing(), 10000);
    QVERIFY(!project->entries()[2].reviewOffline);
    QCOMPARE(project->entries()[2].source->filePath(), mediaPath);
    QCOMPARE(project->entries()[2].annotations, third.annotations);
    auto* playlist = window.findChild<SourcesPanel*>();
    QVERIFY(playlist);
    emit playlist->sourceActivated(2);
    QTRY_COMPARE(project->activeIndex(), 2);
    seek(window, 9);
    QCOMPARE(window.viewerA()->annotationFrame(), third.annotations.frame(9));
    QCOMPARE(notes->notes().size(), 1);
    QCOMPARE(notes->notes().first().note.author, QStringLiteral("B"));
    QVERIFY(ProjectSerializer::save(*project, output).ok);
    Project reopened;
    QVERIFY(ProjectSerializer::load(reopened, output).ok);
    QVERIFY(!reopened.entries()[2].isMissing());
    QCOMPARE(reopened.entries()[2].annotations, third.annotations);
#endif
}

void TestReviewMergeUi::addToCurrentAndRename()
{
    QTemporaryDir dir;
    const auto settings = dir.filePath("settings.ini");
    const auto base = dir.filePath("base.atkproj");
    const auto input = dir.filePath("input.atkproj");
    const auto mine = QStringLiteral("監督");
    const auto other = QStringLiteral("演出");
    QSettings(settings, QSettings::IniFormat).setValue(QStringLiteral("review/reviewerName"), mine);
    QVERIFY(save(base, {source(fixtureMovie(), mine, Qt::cyan)}));
    QVERIFY(save(input, {source("/roll/atk_sync_10s.mov", other, Qt::red)}));
    MainWindow window(settings);
    window.resize(1360, 840);
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(window.openProjectFile(base));
    seek(window, 9);
    auto* project = window.project();
    auto* notes = window.findChild<NotesPanel*>();
    auto* viewer = window.viewerA();
    auto* undo = window.findChild<QAction*>("draw.undo");
    auto* redo = window.findChild<QAction*>("draw.redo");
    const auto before = project->entries().first();
    visit<ReviewMergeDialog>([&] { QVERIFY(window.mergeReviewFiles({input})); },
                             [](ReviewMergeDialog& dialog) { dialog.accept(); });
    QCOMPARE(project->entries().size(), 1);
    QCOMPARE(project->entries().first().source, before.source);
    QCOMPARE(project->currentSourceId(), before.id);
    QCOMPARE(viewer->displayedFrameIndex(), 9);
    QCOMPARE(viewer->annotationFrame().items.size(), 2);
    undo->trigger();
    QCOMPARE(project->entries().first().annotations, before.annotations);
    QVERIFY(!project->needsSavePrompt());
    redo->trigger();
    QCOMPARE(viewer->annotationFrame().items.size(), 2);
    window.findChild<QAction*>("draw.annotateMode")->trigger();
    const auto original = viewer->annotationFrame().items.first();
    QVERIFY(viewer->selectItem(original.id));
    auto* change = window.findChild<QAction*>("ChangeDrawingAuthor");
    QVERIFY(change && change->isEnabled());
    const auto revised = QStringLiteral("監督修正");
    visit<QDialog>([&] { change->trigger(); }, [&](QDialog& dialog) {
        QCOMPARE(dialog.objectName(), QStringLiteral("NoteAuthorDialog"));
        dialog.findChild<QLineEdit*>("NoteAuthorTo")->setText(revised);
        dialog.findChild<QPushButton*>("NoteAuthorApply")->click();
    });
    auto expected = original;
    expected.author = revised;
    QCOMPARE(viewer->annotationFrame().items.first(), expected);
    QCOMPARE(viewer->annotationFrame().notes.first().author, mine);
    QCOMPARE(notes->reviewerName(), mine);
    undo->trigger();
    QCOMPARE(viewer->annotationFrame().items.first(), original);
    visit<QDialog>([&] { emit notes->changeAuthorsRequested(mine); }, [&](QDialog& dialog) {
        auto* kinds = dialog.findChild<QComboBox*>("AuthorTargetTypes");
        QVERIFY(kinds && kinds->isVisible());
        QCOMPARE(kinds->count(), 3);
        dialog.findChild<QLineEdit*>("NoteAuthorTo")->setText(revised);
        proof(dialog, QStringLiteral("author"));
        dialog.findChild<QPushButton*>("NoteAuthorApply")->click();
    });
    QCOMPARE(viewer->annotationFrame().items.first(), expected);
    QCOMPARE(viewer->annotationFrame().notes.first().author, revised);
    QCOMPARE(viewer->annotationFrame().notes.last().author, other);
    QCOMPARE(notes->reviewerName(), mine);
    notes->setReviewerName(QStringLiteral("作監"));
    notes->composer()->setPlainText(QStringLiteral("次のコメント"));
    QTest::keyClick(notes->composer(), Qt::Key_Return);
    auto* toolbar = window.findChild<AnnotationToolbar*>();
    auto tool = toolbar->settings();
    tool.tool = AnnotationTool::Pen;
    viewer->setAnnotationTool(tool);
    const auto at = viewer->normalizedToWidget({0.1, 0.1}).toPoint();
    QTest::mouseClick(viewer, Qt::LeftButton, {}, at);
    auto shown = viewer->annotationFrame();
    QCOMPARE(shown.notes.last().author, QStringLiteral("作監"));
    QCOMPARE(shown.items.last().author, QStringLiteral("作監"));
    QVERIFY(!shown.notes.last().reviewId.isNull());
    QVERIFY(!shown.items.last().reviewId.isNull());
    notes->setReviewerName(QStringLiteral("別の人"));
    QCOMPARE(viewer->annotationFrame(), shown);
    const auto result = dir.filePath("changed.atkproj");
    QVERIFY(ProjectSerializer::save(*project, result).ok);
    Project loaded;
    QVERIFY(ProjectSerializer::load(loaded, result).ok);
    QCOMPARE(loaded.entries().first().annotations.frame(9), shown);
}

void TestReviewMergeUi::exportByReviewer()
{
    QTemporaryDir dir;
    const auto clip = dir.filePath(QStringLiteral("C001_T1.mov"));
    const auto second = dir.filePath(QStringLiteral("C002.mov"));
    QVERIFY(QFile::copy(fixtureMovie(), clip));
    QVERIFY(QFile::copy(fixtureMovie(), second));
    const auto a = QStringLiteral("作監");
    const auto b = QStringLiteral("演出");
    const auto base = dir.filePath(QStringLiteral("演出チェック.atkproj"));
    const auto input = dir.filePath(QStringLiteral("作監チェック.atkproj"));
    QVERIFY(save(base, {source(clip, b, Qt::blue), source(second, b, Qt::green)}));
    QVERIFY(save(input, {source("/remote/C001_T1.mp4", a, Qt::red),
                         source("//old-nas.invalid/review/C003.mp4", a, Qt::yellow)}));
    MainWindow window(dir.filePath("settings.ini"));
    window.resize(1400, 860);
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(window.openProjectFile(base));
    seek(window, 9);
    visit<ReviewMergeDialog>([&] { QVERIFY(window.mergeReviewFiles({input})); },
                             [](ReviewMergeDialog& dialog) { dialog.accept(); });
    const auto& entries = window.project()->entries();
    QTRY_VERIFY(entries[1].source->metadata().effectiveFrameCount() > 0);
    const auto out = qEnvironmentVariable("ATK_PROOF_DIR", dir.path());
    auto* notes = window.findChild<NotesPanel*>();
    emit notes->toggleSoloRequested(a);
    const auto active = entries.first().annotations;
    QCOMPARE(active.frame(9).items.size(), 2);
    const auto current = window.visibleReviewers();
    QCOMPARE(current, AuthorFilter::only(a));

    // Single, batch and list dialogs share a scope picker. The visible
    // selection is a snapshot, and can be overridden without touching F6.
    auto* command = window.findChild<QAction*>("file.exportReviewNotes");
    QVERIFY(command && command->isEnabled());
    visit<ReviewNotesDialog>([&] { command->trigger(); }, [&](ReviewNotesDialog& dialog) {
        auto* mode = dialog.findChild<QComboBox*>("ReviewAuthorLayout");
        auto* scope = dialog.findChild<QComboBox*>("ReviewAuthorScope");
        auto* names = dialog.findChild<QMenu*>("ReviewAuthorMenu");
        auto* submit = dialog.findChild<QPushButton*>("ReviewNotesExport");
        QVERIFY(mode && scope && names && submit);
        QCOMPARE(dialog.options().authors, current);
        scope->setCurrentIndex(2);
        QVERIFY(!submit->isEnabled());
        QCOMPARE(names->actions().size(), 2);
        for (auto* action : names->actions()) if (action->data().toString() == b) action->trigger();
        QVERIFY(submit->isEnabled());
        QCOMPARE(dialog.options().authors, AuthorFilter::only(b));
        mode->setCurrentIndex(1);
        QCOMPARE(dialog.options().reviewerLayout, exporter::ReviewerLayout::SeparateImages);
        proof(dialog, QStringLiteral("single"));
        scope->setCurrentIndex(0);
        mode->setCurrentIndex(2);
        dialog.findChild<QLineEdit*>("ReviewNotesDestination")->setText(QDir(out).filePath("single.pdf"));
        dialog.setOpenWhenDone(false);
        submit->click();
    });
    QTRY_VERIFY_WITH_TIMEOUT(!window.notesPdfBatchInProgress(), 30000);
    QVERIFY(window.lastNotesPdfBatchFailed().isEmpty());
    QCOMPARE(window.lastNotesPdfBatchSaved().size(), 2);
    for (const auto& saved : window.lastNotesPdfBatchSaved()) {
        QVERIFY(QFileInfo(saved).completeBaseName().startsWith(QStringLiteral("single_")));
        QFile f(saved);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll().count("/Subtype /Image"), 1);
    }
    auto* batch = window.findChild<QAction*>("file.exportReviewNotesBatch");
    QVERIFY(batch && batch->isEnabled());
    visit<BatchNotesPdfDialog>([&] { batch->trigger(); }, [&](BatchNotesPdfDialog& dialog) {
        QCOMPARE(dialog.options().authors, current);
        QCOMPARE(dialog.chosenClips(), QVector<QUuid>{entries.first().id});
        auto* scope = dialog.findChild<QComboBox*>("ReviewAuthorScope");
        scope->setCurrentIndex(0);
        QCOMPARE(dialog.chosenClips().size(), 2);
        auto* list = dialog.findChild<QListWidget*>("BatchNotesClips");
        QCOMPARE(list->count(), 3);
        QVERIFY(!(list->item(2)->flags() & Qt::ItemIsEnabled));
        dialog.findChild<QComboBox*>("BatchNotesLayout")->setCurrentIndex(1);
        dialog.findChild<QComboBox*>("ReviewAuthorLayout")->setCurrentIndex(1);
        dialog.findChild<QLineEdit*>("BatchNotesFolder")->setText(out);
        dialog.setOpenFolderWhenDone(false);
        proof(dialog, QStringLiteral("batch"));
        dialog.accept();
    });
    QTRY_VERIFY_WITH_TIMEOUT(!window.notesPdfBatchInProgress(), 30000);
    QCOMPARE(window.lastNotesPdfBatchSaved().size(), 1);
    QFile listPdf(window.lastNotesPdfBatchSaved().first());
    QVERIFY(listPdf.open(QIODevice::ReadOnly));
    QCOMPARE(listPdf.readAll().count("/Subtype /Image"), 3);
    listPdf.close();
    exporter::ReviewNotesOptions options;
    options.combineClips = true;
    options.reviewerLayout = exporter::ReviewerLayout::SeparateFiles;
    const QVector<QUuid> ids{entries[0].id, entries[1].id};
    QVERIFY(window.exportNotesPdfs(ids, out, options, false));
    QTRY_VERIFY_WITH_TIMEOUT(!window.notesPdfBatchInProgress(), 30000);
    QCOMPARE(window.lastNotesPdfBatchSaved().size(), 2);
    for (const auto& saved : window.lastNotesPdfBatchSaved()) {
        QFile pdf(saved);
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QCOMPARE(pdf.readAll().count("/Subtype /Image"), QFileInfo(saved).completeBaseName().endsWith(b) ? 2 : 1);
    }
    options.combineClips = false;
    QVERIFY(window.exportNotesPdfs(ids, out, options, false));
    QTRY_VERIFY_WITH_TIMEOUT(!window.notesPdfBatchInProgress(), 30000);
    QCOMPARE(window.lastNotesPdfBatchSaved().size(), 3);
    QCOMPARE(window.visibleReviewers(), current);
    QCOMPARE(entries[0].annotations, active);
    QCOMPARE(entries[2].annotations.frame(9).notes.size(), 1);

    exporter::ExportSpec spec;
    spec.annotations = active;
    spec.sourceA.metadata = entries[0].source->metadata();
    spec.outputPath = dir.filePath("review.mp4");
    ExportDialog video(spec);
    video.setVisibleReviewers(current);
    QCOMPARE(video.reviewers(), current);
    video.findChild<QComboBox*>("ReviewAuthorScope")->setCurrentIndex(0);
    QVERIFY(video.reviewers().all());
    for (auto kind : {exporter::ExportKind::CurrentFrame, exporter::ExportKind::ImageSequence}) {
        spec.kind = kind;
        spec.annotations = active;
        visit<QDialog>([&] {
            QVERIFY(ExportDialog::chooseImageOptions(&window, "Export", spec, current));
        }, [&](QDialog& dialog) {
            QCOMPARE(dialog.objectName(), QStringLiteral("ImageExportDialog"));
            QCOMPARE(dialog.findChild<QComboBox*>("ReviewAuthorScope")->currentIndex(), 1);
            dialog.accept();
        });
        const auto frame = spec.annotations.frame(9);
        QCOMPARE(frame.items.size(), 1);
        QCOMPARE(frame.notes.size(), 1);
        QCOMPARE(frame.items.first().author, a);
        QCOMPARE(frame.notes.first().author, a);
    }
}

void TestReviewMergeUi::offlineOnlyAndUndo()
{
    QTemporaryDir dir;
    auto empty = source(dir.filePath("C000.mp4"), {}, Qt::red);
    empty.annotations.clear();
    const auto project = dir.filePath("offline.atkproj");
    QVERIFY(save(project, {empty, source("//old-nas.invalid/folder/C012.mov", "A", Qt::blue)}));
    MainWindow window(dir.filePath("settings.ini"));
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    visit<ReviewMergeDialog>([&] { QVERIFY(window.mergeReviewFiles({project})); }, [](ReviewMergeDialog& dialog) {
        dialog.findChild<QCheckBox*>("ReviewIncludeEmpty")->click();
        QTRY_COMPARE(dialog.plan().change.additions.size(), 2);
        QCOMPARE(dialog.plan().offline, 2);
        dialog.accept();
    });
    const auto* active = window.project();
    auto* notes = window.findChild<NotesPanel*>();
    QVERIFY(notes && notes->isVisible());
    QCOMPARE(active->entries().size(), 2);
    QCOMPARE(active->activeIndex(), -1);
    QCOMPARE(notes->notes().size(), 2);
    QVERIFY(!notes->composer()->isEnabled());
    auto* chooser = notes->findChild<QComboBox*>("ReviewOfflineClips");
    QCOMPARE(chooser->currentData().toUuid(), active->entries().last().id);
    for (const auto& entry : active->entries()) {
        QVERIFY(entry.reviewOffline);
        QCOMPARE(entry.probeToken, 0u);
    }
    window.findChild<QAction*>("draw.undo")->trigger();
    QVERIFY(active->entries().isEmpty());
    QVERIFY(notes->notes().isEmpty());
    window.findChild<QAction*>("draw.redo")->trigger();
    QCOMPARE(notes->notes().size(), 2);
    const auto output = dir.filePath("merged.atkproj");
    QVERIFY(ProjectSerializer::save(*active, output).ok);
    QVERIFY(window.openProjectFile(output));
    QCOMPARE(active->activeIndex(), -1);
    QCOMPARE(notes->notes().size(), 2);
    QVERIFY(notes->notes().first().note.author == QStringLiteral("A"));
}

void TestReviewMergeUi::sameLocalNoteIdOnDifferentClips()
{
    NotesPanel panel;
    const auto first = QUuid::createUuid();
    const auto second = QUuid::createUuid();
    const auto show = [&](const QUuid& clip, const QString& reviewer) {
        panel.setReviewSource(clip);
        panel.setNotes({{9, {}, {1, reviewer, reviewer, 1, false}, false}});
        panel.setCurrentFrame(9, {}, true);
    };
    show(first, QStringLiteral("A"));
    panel.composer()->setPlainText(QStringLiteral("draft A"));
    panel.beginEdit(9, 1);
    QVERIFY(panel.isEditing());
    panel.composer()->setPlainText(QStringLiteral("unsaved edit A"));
    show(second, QStringLiteral("B"));
    QVERIFY(!panel.isEditing());
    QVERIFY(panel.composer()->toPlainText().isEmpty());
    panel.composer()->setPlainText(QStringLiteral("draft B"));
    show(first, QStringLiteral("A"));
    QCOMPARE(panel.composer()->toPlainText(), QStringLiteral("draft A"));
    panel.setReviewSource({}, true);
    show(second, QStringLiteral("B"));
    QVERIFY(panel.composer()->toPlainText().isEmpty());
}

void TestReviewMergeUi::fallbackAndAmbiguity()
{
    Project current;
    current.replace({}, {}, {source("one/C001.mov", "A", Qt::red), source("two/C001.mov", "B", Qt::blue)}, {});
    ReviewInput incoming;
    incoming.document.filePath = QStringLiteral("C.atkproj");
    incoming.document.entries.append(source("three/C001.mp4", {}, Qt::yellow));
    ReviewMergeDialog dialog(current, {incoming}, {});
    dialog.show();
    auto* apply = dialog.findChild<QPushButton*>("ReviewMergeApply");
    auto* fallback = dialog.findChild<QLineEdit*>("ReviewFallback0");
    auto* dest = dialog.findChild<QComboBox*>("ReviewMatch0");
    QVERIFY(apply && !apply->isEnabled() && fallback && fallback->isEnabled() && dest);
    QCOMPARE(dialog.plan().pending, 1);
    fallback->setText("C");
    dest->setCurrentIndex(dest->findData(1));
    QTRY_VERIFY(apply->isEnabled());
    QCOMPARE(dialog.plan().change.updates.size(), 1);
    const auto& update = dialog.plan().change.updates.first();
    QCOMPARE(update.clip, current.entries().last().id);
    QCOMPARE(update.after.frame(9).items.last().author, QStringLiteral("C"));
    QCOMPARE(update.after.frame(9).notes.last().author, QStringLiteral("C"));
    QCOMPARE(update.after.frame(9).notes.first().author, QStringLiteral("B"));
    QCOMPARE(current.entries().last().annotations.frame(9).items.size(), 1);
    dialog.findChild<QCheckBox*>("ReviewIgnoreExtension")->click();
    QTRY_COMPARE(dialog.plan().change.additions.size(), 1);
    QCOMPARE(dialog.plan().change.updates.size(), 0);

    ReviewInput first;
    first.document.entries = {source("one/C100.mov", "A", Qt::green),
                              source("one/C001.mov", "A", Qt::red), source("two/C001.mov", "B", Qt::blue)};
    first.document.entries[0].annotations.clear();
    Project empty;
    ReviewMergeDialog sequence(empty, {first, incoming}, {});
    const auto* choices = sequence.findChild<QComboBox*>("ReviewMatch3");
    QVERIFY(choices);
    QVERIFY(choices->itemText(1).startsWith("#1 "));
    QVERIFY(choices->itemText(2).startsWith("#2 "));
}

QTEST_MAIN(TestReviewMergeUi)
#include "tst_reviewmergeui.moc"
