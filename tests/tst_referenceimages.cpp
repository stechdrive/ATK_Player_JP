#include "annotation/AnnotationTypes.h"
#include "media/MediaSource.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "ui/AnnotationToolbar.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/NotesPanel.h"
#include "ui/Theme.h"
#include "ui/ViewerWidget.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QUrl>

using namespace atk;

namespace {
QString fixture(const char* name)
{
    return QDir(QString::fromUtf8(ATK_TEST_MEDIA_DIR)).filePath(QString::fromLatin1(name));
}

struct Review {
    QTemporaryDir dir;
    QString projectPath = dir.filePath(QStringLiteral("review.atkproj"));
    ui::MainWindow window{dir.filePath(QStringLiteral("settings.ini"))};
    ui::ViewerWidget* viewer = window.viewerA();
    QAction* insert = action("AnnotationInsertImage");
    QAction* paste = action("AnnotationPasteImage");

    QAction* action(const char* id) { return window.findChild<QAction*>(QString::fromLatin1(id)); }

    bool open()
    {
        project::Project project;
        project.addSource(std::make_shared<media::MediaSource>(fixture("atk_sync_10s.mkv")));
        project.setActiveIndex(0);
        if (!project::ProjectSerializer::save(project, projectPath).ok) return false;
        window.resize(1080, 720);
        window.show();
        if (!insert || !paste || !QTest::qWaitForWindowActive(&window) || !reload()) return false;
        viewer->setFocus();
        QTest::keyClick(viewer, Qt::Key_D);
        return viewer->annotateMode() && insert->isEnabled();
    }

    bool reload()
    {
        if (!window.openProjectFile(projectPath)) return false;
        auto* player = window.playbackController();
        if (!QTest::qWaitFor([&] { return player->state() == playback::PlayerState::Ready; }, 10000)) return false;
        player->seekFrame(30);
        return QTest::qWaitFor([&] {
            return player->currentFrame() == 30 && player->state() != playback::PlayerState::Seeking
                && viewer->displayedFrameIndex() == 30;
        }, 5000);
    }

    annotation::FrameAnnotation frame() const { return window.project()->entries().first().annotations.frame(30); }
};

QPointF centerOf(const annotation::AnnotationItem& item)
{
    const auto& a = item.points.at(0);
    const auto& b = item.points.at(1);
    return QPointF(a.x + b.x, a.y + b.y) / 2;
}

void copyFile(const QString& path)
{
    auto* mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(path)});
    QApplication::clipboard()->setMimeData(mime);
}

bool drop(QWidget* host, QPoint point, const QStringList& paths, Qt::KeyboardModifiers modifiers = {})
{
    QList<QUrl> urls;
    for (const auto& path : paths) urls.append(QUrl::fromLocalFile(path));
    QMimeData mime;
    mime.setUrls(urls);
    const auto actions = Qt::CopyAction | Qt::MoveAction;
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF position(point);
#else
    const QPoint position(point);
#endif
    QDragEnterEvent enter(position, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(host, &enter);
    if (!enter.isAccepted()) return false;
    QDragMoveEvent move(position, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(host, &move);
    if (!move.isAccepted()) return false;
    QDropEvent event(position, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(host, &event);
    return event.isAccepted() && event.dropAction() == Qt::CopyAction;
}
} // namespace

class TestReferenceImages : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void fileDialogEmbedsOneImage();
    void explorerCopyRespectsPastePriority();
    void dropUsesPictureCoordinates();
    void dropsKeepMediaAndGesturesSeparate();
    void pendingImageCannotFollowNavigation();

private:
    ui::Language m_language;
};

void TestReferenceImages::initTestCase()
{
    qApp->setAttribute(Qt::AA_DontUseNativeDialogs);
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    QVERIFY(m_language.install(QStringLiteral("ja")));
}

void TestReferenceImages::fileDialogEmbedsOneImage()
{
    Review r;
    QVERIFY(r.open());
    auto* notes = r.window.findChild<ui::NotesPanel*>();
    QVERIFY(notes);
    notes->setReviewerName(QStringLiteral("作監"));
    QCOMPARE(r.insert->text(), QStringLiteral("画像ファイルから挿入"));
    auto* bar = r.window.findChild<ui::AnnotationToolbar*>();
    QVERIFY(bar && !r.insert->icon().isNull() && !r.paste->icon().isNull());
    auto* button = bar->widgetForAction(r.insert);
    QVERIFY(button && button->isVisible() && bar->widgetForAction(r.paste)->isVisible());
    QTemporaryDir images;
    const QString name = QStringLiteral("参考 100%.0001.PNG");
    const auto path = images.filePath(name);
    QImage pixels(164, 98, QImage::Format_RGBA8888);
    pixels.fill(QColor(11, 46, 221, 133));
    QVERIFY(pixels.save(path));
    QVERIFY(pixels.save(images.filePath(QStringLiteral("参考 100%.0002.PNG"))));
    int dialogs = 0;
    QTimer driver;
    connect(&driver, &QTimer::timeout, &r.window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto close = qScopeGuard([dialog] { dialog->reject(); });
        auto* picker = qobject_cast<QFileDialog*>(dialog);
        QVERIFY(picker);
        QCOMPARE(picker->fileMode(), QFileDialog::ExistingFile);
        QCOMPARE(picker->windowTitle(), r.insert->text());
        QVERIFY(picker->selectedNameFilter().contains(QStringLiteral("*.png")));
        if (++dialogs == 1) return; // Cancel.
        picker->setDirectory(images.path());
        auto* edit = picker->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
        QVERIFY(edit);
        edit->setText(name);
        QCOMPARE(picker->selectedFiles(), QStringList{path});
        close.dismiss();
        dialog->accept();
    });
    driver.start(20);
    QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(dialogs, 1);
    QVERIFY(!r.window.project()->isModified());
    QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(dialogs, 2);
    QTRY_VERIFY(r.viewer->selectedImage().has_value());
    driver.stop();
    QCOMPARE(r.frame().items.size(), 1);
    QCOMPARE(r.window.project()->entries().size(), 1);
    const auto inserted = *r.viewer->selectedImage();
    QCOMPARE(inserted.author, QStringLiteral("作監"));
    QVERIFY(!inserted.reviewId.isNull());
    QCOMPARE(inserted.image.pixels().size(), pixels.size());
    QCOMPARE(inserted.image.pixels().pixelColor(5, 5).alpha(), 133);
    QCOMPARE(r.viewer->annotationTool().tool, annotation::AnnotationTool::Select);
    QVERIFY(QLineF(centerOf(inserted), {0.5, 0.5}).length() < 0.001);
    r.action("draw.undo")->trigger();
    QVERIFY(r.frame().items.isEmpty());
    r.action("draw.redo")->trigger();
    QCOMPARE(r.frame().items.first(), inserted);
    notes->setReviewerName(QStringLiteral("演出"));
    QVERIFY(r.viewer->selectItem(inserted.id));
    r.viewer->setSelectedImageOpacity(42);
    const auto saved = r.frame();
    QCOMPARE(saved.items.first().opacity, 0.42);
    QCOMPARE(saved.items.first().author, inserted.author);
    QCOMPARE(saved.items.first().reviewId, inserted.reviewId);
    const QString output = qEnvironmentVariable("ATK_PROOF_DIR");
    if (!output.isEmpty()) QVERIFY(bar->grab().save(QDir(output).filePath(QStringLiteral("image-tools.png"))));
    r.action("file.saveProject")->trigger();
    QVERIFY(!r.window.project()->needsSavePrompt());
    QVERIFY(images.remove()); // Reload without the original or its numbered neighbour.
    QVERIFY(r.reload());
    QCOMPARE(r.frame(), saved);
}

void TestReferenceImages::explorerCopyRespectsPastePriority()
{
    if (QGuiApplication::platformName() != QStringLiteral("offscreen"))
        QSKIP("Use the private Qt offscreen clipboard only.");
    Review r;
    QVERIFY(r.open());
    auto* clipboard = QApplication::clipboard();
    const auto cleanup = qScopeGuard([clipboard] { clipboard->clear(); });
    auto* paste = r.action("draw.paste");
    auto* panel = r.window.findChild<ui::NotesPanel*>();
    QVERIFY(panel && paste);
    panel->setReviewerName(QStringLiteral("A"));
    const QString jpg = fixture("atk_still_320x180.jpg");
    const QString png = fixture("atk_still_64x36.png");
    copyFile(fixture("atk_sync_10s.mkv"));
    QVERIFY(!paste->isEnabled() && !r.paste->isEnabled());
    auto* remote = new QMimeData;
    remote->setUrls({QUrl(QStringLiteral("https://example.invalid/not-local.png"))});
    clipboard->setMimeData(remote);
    QVERIFY(!paste->isEnabled());
    copyFile(png);
    QVERIFY(paste->isEnabled() && r.paste->isEnabled());
    QTest::keyClick(r.viewer, Qt::Key_V, Qt::ControlModifier);
    QTRY_COMPARE(r.frame().items.size(), 1);
    QCOMPARE(r.frame().items.first().image.pixels().size(), QSize(64, 36));
    QCOMPARE(r.frame().items.first().author, QStringLiteral("A"));
    panel->setReviewerName(QStringLiteral("B"));
    r.viewer->setSelectedImageOpacity(53);
    r.action("draw.copy")->trigger();
    QTest::keyClick(r.viewer, Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(r.frame().items.size(), 2);
    QCOMPARE(r.frame().items.last().opacity, 0.53);
    QCOMPARE(r.frame().items.first().author, QStringLiteral("A"));
    QCOMPARE(r.frame().items.last().author, QStringLiteral("B"));
    QVERIFY(r.frame().items.first().reviewId != r.frame().items.last().reviewId);
    r.paste->trigger();
    QTRY_COMPARE(r.frame().items.size(), 3);
    QCOMPARE(r.frame().items.last().opacity, 1.0);
    copyFile(jpg);
    QTest::keyClick(r.viewer, Qt::Key_V, Qt::ControlModifier);
    QTRY_COMPARE(r.frame().items.size(), 4);
    QCOMPARE(r.frame().items.last().image.pixels().size(), QSize(320, 180));

    // A note copied more recently wins, even while a file remains in Explorer's clipboard.
    r.action("view.toggleNotes")->trigger();
    QTRY_VERIFY(panel->isVisible());
    panel->composer()->setPlainText(QStringLiteral("このポーズ"));
    QTest::keyClick(panel->composer(), Qt::Key_Return);
    QCOMPARE(r.frame().notes.size(), 1);
    panel->copyNoteRequested(30, r.frame().notes.first().id, false);
    panel->setReviewerName(QStringLiteral("C"));
    r.viewer->setFocus();
    QTest::keyClick(r.viewer, Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(r.frame().notes.size(), 2);
    QCOMPARE(r.frame().notes.first().author, QStringLiteral("B"));
    QCOMPARE(r.frame().notes.last().author, QStringLiteral("C"));
    QVERIFY(r.frame().notes.first().reviewId != r.frame().notes.last().reviewId);
    QCOMPARE(r.frame().items.size(), 4);

    // When a program supplies both a URL and actual image data, keep the pixels.
    auto* rich = new QMimeData;
    QImage bitmap(37, 23, QImage::Format_RGB32);
    bitmap.fill(Qt::yellow);
    rich->setImageData(bitmap);
    rich->setUrls({QUrl::fromLocalFile(png)});
    clipboard->setMimeData(rich);
    QTest::keyClick(r.viewer, Qt::Key_V, Qt::ControlModifier);
    QTRY_COMPARE(r.frame().items.size(), 5);
    QCOMPARE(r.frame().items.last().image.pixels().size(), bitmap.size());
    QCOMPARE(r.frame().items.last().author, QStringLiteral("C"));
    auto* text = new QMimeData;
    text->setUrls({QUrl::fromLocalFile(png)});
    text->setText(QStringLiteral("貼り付け文字"));
    clipboard->setMimeData(text);
    panel->composer()->setFocus();
    QTest::keyClick(panel->composer(), Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(panel->composer()->toPlainText(), text->text());
    auto* bar = r.window.findChild<ui::AnnotationToolbar*>();
    auto settings = bar->settings();
    settings.tool = annotation::AnnotationTool::Text;
    r.viewer->setAnnotationTool(settings);
    QTest::mouseClick(r.viewer, Qt::LeftButton, {}, r.viewer->normalizedToWidget({0.2, 0.2}).toPoint());
    QVERIFY(r.viewer->isEditingText());
    QTest::keyClick(r.viewer->textEditor(), Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(r.viewer->textEditor()->toPlainText(), text->text());
    QTest::keyClick(r.viewer->textEditor(), Qt::Key_Escape);
    QCOMPARE(r.frame().items.size(), 5);
    QVERIFY(r.insert->isEnabled());

    copyFile(png);
    r.paste->trigger();
    QVERIFY(!r.insert->isEnabled());
    copyFile(jpg); // A changed clipboard invalidates only a pending clipboard request.
    QTRY_VERIFY(r.insert->isEnabled());
    QCOMPARE(r.frame().items.size(), 5);
    QVERIFY(drop(&r.window, r.viewer->mapTo(&r.window, r.viewer->rect().center()), {png}));
    clipboard->clear();
    QTRY_COMPARE(r.frame().items.size(), 6);
    QCOMPARE(r.frame().items.last().image.pixels().size(), QSize(64, 36));
}

void TestReferenceImages::dropUsesPictureCoordinates()
{
    Review r;
    QVERIFY(r.open());
    auto* viewer = r.viewer;
    viewer->zoomToPercent(800);
    const QPoint origin = viewer->rect().center();
    const QPoint end = origin + QPoint(52, -35);
    QTest::mousePress(viewer, Qt::MiddleButton, {}, origin);
    QMouseEvent move(QEvent::MouseMove, end, viewer->mapToGlobal(end), Qt::NoButton, Qt::MiddleButton, {});
    QApplication::sendEvent(viewer, &move);
    QTest::mouseRelease(viewer, Qt::MiddleButton, {}, end);
    QVERIFY(!viewer->isPanning() && !viewer->transform().pan().isNull());
    viewer->setFlipHorizontal(true);
    const QPoint local = origin + QPoint(97, 28);
    const QPointF anchor = viewer->widgetToNormalized(local);
    const QString path = fixture("atk_still_64x36.png");
    QVERIFY(drop(&r.window, viewer->mapTo(&r.window, local), {path}, Qt::ShiftModifier));
    QVERIFY(!r.insert->isEnabled());
    viewer->fitImage(); // The queued result belongs to the original drop position.
    viewer->setFlipHorizontal(false);
    QTRY_VERIFY(viewer->selectedImage().has_value());
    QVERIFY(QLineF(centerOf(*viewer->selectedImage()), anchor).length() < 0.0001);
    QCOMPARE(r.window.project()->entries().size(), 1);
    QCOMPARE(r.frame().items.size(), 1);
    QCOMPARE(viewer->annotationTool().tool, annotation::AnnotationTool::Select);
    r.action("draw.undo")->trigger();
    QVERIFY(r.frame().items.isEmpty());
    r.action("draw.redo")->trigger();
    QCOMPARE(r.frame().items.size(), 1);

    r.action("view.toggleVideoFullScreen")->trigger();
    QTRY_VERIFY(viewer->window() != &r.window && viewer->isVisible());
    const QPoint onPicture = viewer->normalizedToWidget({0.68, 0.35}).toPoint();
    const QPointF target = viewer->widgetToNormalized(onPicture);
    QVERIFY(drop(viewer->window(), viewer->mapTo(viewer->window(), onPicture), {path}));
    QTRY_COMPARE(r.frame().items.size(), 2);
    QVERIFY(QLineF(centerOf(r.frame().items.last()), target).length() < 0.0001);
    r.action("view.toggleVideoFullScreen")->trigger();
    QTRY_COMPARE(viewer->window(), &r.window);
}

void TestReferenceImages::dropsKeepMediaAndGesturesSeparate()
{
    Review r;
    QVERIFY(r.open());
    const auto png = fixture("atk_still_64x36.png");
    const auto jpg = fixture("atk_still_320x180.jpg");
    const auto video = fixture("atk_fixture_48f.mkv");
    auto* list = r.window.findChild<QListWidget*>(QStringLiteral("PlaylistList"));
    QVERIFY(list);
    if (!list->isVisible()) r.action("view.toggleSources")->trigger();
    QTRY_VERIFY(list->isVisible());
    const auto point = [&] { return r.viewer->mapTo(&r.window, r.viewer->rect().center()); };
    auto clips = [&] { return r.window.project()->entries().size(); };
    const QPoint playlist = list->viewport()->mapTo(&r.window, list->viewport()->rect().center());
    QVERIFY(drop(&r.window, playlist, {png}));
    QCOMPARE(clips(), 2);
    QVERIFY(drop(&r.window, point(), {video}));
    QCOMPARE(clips(), 3);
    QVERIFY(drop(&r.window, point(), {png, jpg}));
    QCOMPARE(clips(), 5);
    QVERIFY(r.frame().items.isEmpty() && r.viewer->annotateMode());

    const QPoint local = r.viewer->rect().center();
    QTest::mousePress(r.viewer, Qt::MiddleButton, {}, local);
    QVERIFY(r.viewer->isPanning());
    QVERIFY(!drop(&r.window, point(), {png}));
    QVERIFY(r.viewer->isPanning());
    QTest::mouseRelease(r.viewer, Qt::MiddleButton, {}, local);
    QTest::mousePress(r.viewer, Qt::LeftButton, {}, local);
    QVERIFY(r.viewer->isDrawing());
    QVERIFY(!drop(&r.window, point(), {png}));
    QVERIFY(r.viewer->isDrawing());
    QTest::mouseRelease(r.viewer, Qt::LeftButton, {}, local);
    QCOMPARE(clips(), 5);
    QCOMPARE(r.frame().items.size(), 1);
    QVERIFY(r.frame().items.first().image.isNull());

    r.action("draw.annotateMode")->trigger();
    QVERIFY(!r.insert->isEnabled());
    QVERIFY(drop(&r.window, point(), {png}));
    QCOMPARE(clips(), 6);
    QCOMPARE(r.frame().items.size(), 1);
}

void TestReferenceImages::pendingImageCannotFollowNavigation()
{
    Review r;
    QVERIFY(r.open());
    const auto png = fixture("atk_still_64x36.png");
    const auto point = r.viewer->mapTo(&r.window, r.viewer->rect().center());
    auto* project = r.window.project();
    project->addSource(std::make_shared<media::MediaSource>(fixture("atk_fixture_48f.mkv")));
    // Do not yield to the event loop between starting the load and changing
    // context. Even an instantly decoded file must go through queued delivery.
    QVERIFY(drop(&r.window, point, {png}));
    QVERIFY(!r.insert->isEnabled());
    project->setActiveIndex(1);
    project->setActiveIndex(0);
    QTRY_VERIFY(r.insert->isEnabled());
    for (const auto& entry : project->entries()) QVERIFY(entry.annotations.isEmpty());
    QVERIFY(drop(&r.window, point, {png}));
    auto* player = r.window.playbackController();
    player->seekFrame(47);
    QTRY_COMPARE(player->currentFrame(), 47);
    QTRY_VERIFY(r.insert->isEnabled());
    QVERIFY(project->entries().first().annotations.isEmpty());
    player->seekFrame(30);
    QTRY_COMPARE(player->currentFrame(), 30);
    QTRY_VERIFY(player->state() != playback::PlayerState::Seeking);
    const auto invalid = r.dir.filePath(QStringLiteral("broken.png"));
    QFile file(invalid);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("broken");
    file.close();
    QVERIFY(drop(&r.window, point, {invalid}));
    QTRY_VERIFY(r.insert->isEnabled());
    QVERIFY(r.window.statusBar()->currentMessage().contains(QStringLiteral("読み込めません")));
    QCOMPARE(project->entries().size(), 2);
    QVERIFY(r.frame().isEmpty());
    auto* panel = r.window.findChild<ui::NotesPanel*>();
    QVERIFY(panel);
    panel->setReviewerName(QStringLiteral("A"));
    QVERIFY(drop(&r.window, point, {png}));
    panel->setReviewerName(QStringLiteral("B"));
    QTRY_VERIFY(r.insert->isEnabled());
    QVERIFY(r.frame().isEmpty());
    QVERIFY(drop(&r.window, point, {png}));
    QTRY_COMPARE(r.frame().items.size(), 1);
    QCOMPARE(r.frame().items.first().author, QStringLiteral("B"));
}

QTEST_MAIN(TestReferenceImages)
#include "tst_referenceimages.moc"
