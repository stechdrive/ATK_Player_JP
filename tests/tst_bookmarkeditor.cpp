#include "StillFixture.h"
#include "timeline/Bookmark.h"
#include "timeline/TimelineModel.h"
#include "playback/PlaybackController.h"
#include "ui/BookmarkPanel.h"
#include "ui/IconProvider.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/Resources.h"
#include "ui/TimelineWidget.h"
#include "ui/ViewerWidget.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFocusEvent>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>

using atk::timeline::Bookmark;
using atk::timeline::BookmarkType;
using atk::timeline::TimelineModel;
using atk::ui::BookmarkPanel;
using atk::ui::MainWindow;
using atk::ui::TimelineWidget;
using atk::ui::ViewerWidget;

class TestBookmarkEditor : public QObject {
    Q_OBJECT
private slots:
    void iconResourceLoadsAndWindowUsesIt();
    void bookmarkNamesFollowCreationLanguage();
    void pointAndRangeCommandsUseActiveFrames();
    void explicitRangeCreationValidatesAndCopiesReviewRange();
    void bookmarkNavigationClearsStaleScrubPlayhead();
    void rangeActivationUpdatesSingleReviewRangeAndPreservesViewer();
    void rangeGeometryOverlapHitAndBoundarySnap();
    void commandShortcutsRemainConflictFree();
};

void TestBookmarkEditor::iconResourceLoadsAndWindowUsesIt()
{
    atk::ui::ensureResourcesInitialized();
    QIcon icon(QStringLiteral(":/icons/ATK_Player_Icon.png"));
    QVERIFY(!icon.isNull());
    QVERIFY(!icon.pixmap(32, 32).isNull());
    const QIcon appIcon = atk::ui::icons::applicationIcon();
    QVERIFY(appIcon.availableSizes().contains(QSize(16, 16)));
    QVERIFY(appIcon.availableSizes().contains(QSize(256, 256)));
    QCOMPARE(appIcon.pixmap(QSize(256, 256)).size(), QSize(256, 256));
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    QVERIFY(!window.windowIcon().isNull());
}

void TestBookmarkEditor::bookmarkNamesFollowCreationLanguage()
{
    atk::ui::Language language;
    TimelineModel model;
    model.setFrameCount(30);
    Bookmark point;
    point.frame = 1;
    Bookmark span;
    span.type = BookmarkType::Range;
    span.frame = 3;
    span.endFrame = 7;
    QVERIFY(language.install(QStringLiteral("ja")));
    const auto a = model.addBookmark(point);
    const auto b = model.addBookmark(span);
    QCOMPARE(model.bookmark(a)->name, QStringLiteral("ブックマーク %1").arg(a));
    QCOMPARE(model.bookmark(b)->name, QStringLiteral("範囲 %1").arg(b));
    QVERIFY(language.install(QStringLiteral("en")));
    point.frame = 10;
    span.frame = 12;
    span.endFrame = 15;
    const auto c = model.addBookmark(point);
    const auto d = model.addBookmark(span);
    QCOMPARE(model.bookmark(c)->name, QStringLiteral("Bookmark %1").arg(c));
    QCOMPARE(model.bookmark(d)->name, QStringLiteral("Range %1").arg(d));
    QCOMPARE(model.bookmark(a)->name, QStringLiteral("ブックマーク %1").arg(a));
    QCOMPARE(model.bookmark(b)->name, QStringLiteral("範囲 %1").arg(b));
}

void TestBookmarkEditor::pointAndRangeCommandsUseActiveFrames()
{
    atk::test::StillFixture clip;
    QVERIFY(clip.prepare(100));
    MainWindow window(clip.settings);
    window.openMediaFile(clip.path);
    QTRY_VERIFY(window.playbackController()->currentVideoFrame().isValid());
    auto* timelineWidget = window.findChild<TimelineWidget*>();
    auto* panel = window.findChild<BookmarkPanel*>(QStringLiteral("BookmarkPanel"));
    auto* pointAction = window.findChild<QAction*>(QStringLiteral("playback.addBookmark"));
    auto* rangeAction = window.findChild<QAction*>(QStringLiteral("playback.addRangeBookmark"));
    QVERIFY(timelineWidget && panel && pointAction && rangeAction);
    TimelineModel* model = timelineWidget->model();
    model->setCurrentFrame(42);
    pointAction->trigger();
    QCOMPARE(model->bookmarks().size(), qsizetype(1));
    QVERIFY(!model->bookmarks().front().isRange());
    QCOMPARE(model->bookmarks().front().frame, qint64(42));
    QCOMPARE(model->bookmarks().front().frameLabel(), QStringLiteral("43"));
    const quint64 pointId = model->bookmarks().front().id;
    auto* name = panel->findChild<QLineEdit*>(QStringLiteral("BookmarkName"));
    auto* note = panel->findChild<QPlainTextEdit*>(QStringLiteral("BookmarkNote"));
    auto* color = panel->findChild<QComboBox*>(QStringLiteral("BookmarkColor"));
    auto* editorStart = panel->findChild<QSpinBox*>(QStringLiteral("BookmarkStartFrame"));
    auto* editorEnd = panel->findChild<QSpinBox*>(QStringLiteral("BookmarkEndFrame"));
    QVERIFY(name && note && color && editorStart && editorEnd);
    name->setText(QStringLiteral("Contact Pose"));
    name->editingFinished();
    note->setPlainText(QStringLiteral("Push silhouette\nWatch wrist"));
    QFocusEvent focusOut(QEvent::FocusOut);
    QApplication::sendEvent(note, &focusOut);
    color->setCurrentIndex(color->findData(4));
    editorStart->setValue(41);
    editorStart->editingFinished();
    QCOMPARE(model->bookmark(pointId)->name, QStringLiteral("Contact Pose"));
    QCOMPARE(model->bookmark(pointId)->note, QStringLiteral("Push silhouette\nWatch wrist"));
    QCOMPARE(model->bookmark(pointId)->colorIndex, 4);
    QCOMPARE(model->bookmark(pointId)->frame, qint64(40));

    model->setViewportRange(20, 30);
    rangeAction->trigger();
    QCOMPARE(model->bookmarks().size(), qsizetype(1));
}

void TestBookmarkEditor::explicitRangeCreationValidatesAndCopiesReviewRange()
{
    atk::test::StillFixture clip;
    QVERIFY(clip.prepare(400));
    MainWindow window(clip.settings);
    window.openMediaFile(clip.path);
    QTRY_VERIFY(window.playbackController()->currentVideoFrame().isValid());
    auto* timelineWidget = window.findChild<TimelineWidget*>();
    auto* panel = window.findChild<BookmarkPanel*>(QStringLiteral("BookmarkPanel"));
    QVERIFY(timelineWidget && panel);
    TimelineModel* model = timelineWidget->model();
    QCOMPARE(model->frameCount(), qint64(400));
    auto* createStart = panel->findChild<QSpinBox*>(QStringLiteral("RangeCreationStart"));
    auto* createEnd = panel->findChild<QSpinBox*>(QStringLiteral("RangeCreationEnd"));
    auto* useRange = panel->findChild<QPushButton*>(QStringLiteral("UseCurrentReviewRange"));
    auto* addRange = panel->findChild<QPushButton*>(QStringLiteral("AddRangeBookmark"));
    auto* error = panel->findChild<QLabel*>(QStringLiteral("RangeCreationError"));
    QVERIFY(createStart && createEnd && useRange && addRange && error);

    createStart->setValue(138);
    createEnd->setValue(148);
    QTest::mouseClick(addRange, Qt::LeftButton);
    QCOMPARE(model->bookmarks().size(), qsizetype(1));
    QCOMPARE(model->bookmarks().front().frame, qint64(137));
    QCOMPARE(model->bookmarks().front().endFrame, qint64(147));

    model->setViewportRange(100, 119);
    QTest::mouseClick(useRange, Qt::LeftButton);
    QCOMPARE(createStart->value(), 1);
    QCOMPARE(createEnd->value(), 400);
    model->setPlaybackRange({299, 327, true});
    QTest::mouseClick(useRange, Qt::LeftButton);
    QCOMPARE(createStart->value(), 300);
    QCOMPARE(createEnd->value(), 328);
    createEnd->setValue(330);
    QTest::mouseClick(addRange, Qt::LeftButton);
    QCOMPARE(model->bookmarks().size(), qsizetype(2));
    const Bookmark* adjusted = model->bookmark(panel->selectedBookmarkId());
    QVERIFY(adjusted && adjusted->isRange());
    QCOMPARE(adjusted->frame, qint64(299));
    QCOMPARE(adjusted->endFrame, qint64(329));

    createStart->setValue(200);
    createEnd->setValue(100);
    QTest::mouseClick(addRange, Qt::LeftButton);
    QCOMPARE(model->bookmarks().size(), qsizetype(2));
    QVERIFY(!error->text().isEmpty());
    createStart->setValue(200);
    createEnd->setValue(200);
    QTest::mouseClick(addRange, Qt::LeftButton);
    QCOMPARE(model->bookmarks().size(), qsizetype(2));
}

void TestBookmarkEditor::bookmarkNavigationClearsStaleScrubPlayhead()
{
    atk::test::StillFixture clip;
    QVERIFY(clip.prepare(260));
    MainWindow window(clip.settings);
    window.openMediaFile(clip.path);
    QTRY_VERIFY(window.playbackController()->currentVideoFrame().isValid());
    auto* widget = window.findChild<TimelineWidget*>();
    auto* panel = window.findChild<BookmarkPanel*>(QStringLiteral("BookmarkPanel"));
    auto* playback = window.playbackController();
    auto* next = window.findChild<QAction*>(QStringLiteral("playback.nextBookmark"));
    auto* previous = window.findChild<QAction*>(QStringLiteral("playback.prevBookmark"));
    QVERIFY(widget && panel && playback && next && previous);
    TimelineModel* model = widget->model();
    QCOMPARE(model->frameCount(), qint64(260));
    widget->resize(1000, 130);
    for (const auto [start, end] : {std::pair<qint64, qint64>{49, 49}, {99, 119},
                                    {159, 159}, {199, 219}}) {
        Bookmark bookmark;
        bookmark.type = start == end ? BookmarkType::Point : BookmarkType::Range;
        bookmark.frame = start;
        bookmark.endFrame = end;
        model->addBookmark(bookmark);
    }

    // A scrub preview must yield to the next bookmark, even when the
    // pointer was released before the seek finished.
    model->fitViewport();
    QTest::mousePress(widget, Qt::LeftButton, {}, QPoint(widget->positionForFrame(10), 100));
    QTest::mouseRelease(widget, Qt::LeftButton, {}, QPoint(widget->positionForFrame(10), 100));
    QCOMPARE(widget->displayedFrame(), qint64(10));

    for (int run = 0; run < 25; ++run) {
        next->trigger();
        next->trigger();
        next->trigger();
        previous->trigger();
        next->trigger();
        const Bookmark* selected = model->bookmark(panel->selectedBookmarkId());
        QVERIFY(selected);
        QTRY_COMPARE(playback->currentFrame(), selected->frame);
        QCOMPARE(model->currentFrame(), selected->frame);
        QCOMPARE(widget->displayedFrame(), selected->frame);
    }
}

void TestBookmarkEditor::rangeActivationUpdatesSingleReviewRangeAndPreservesViewer()
{
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    auto* timelineWidget = window.findChild<TimelineWidget*>();
    auto* panel = window.findChild<BookmarkPanel*>(QStringLiteral("BookmarkPanel"));
    auto* viewer = window.findChild<ViewerWidget*>();
    QVERIFY(timelineWidget && panel && viewer);
    TimelineModel* model = timelineWidget->model();
    model->setViewportRange(10, 49);
    model->setPlaybackRange({60, 75, true});
    Bookmark range;
    range.type = BookmarkType::Range;
    range.frame = 20;
    range.endFrame = 22; // Shorter than the minimum zoom span.
    const quint64 id = model->addBookmark(range);
    viewer->showActualSize();
    viewer->zoomIn();
    const qreal zoom = viewer->transform().scale();
    const QPointF pan = viewer->transform().pan();
    QSignalSpy activated(panel, &BookmarkPanel::bookmarkActivated);
    panel->selectBookmark(id);
    auto* list = panel->findChild<QListWidget*>(QStringLiteral("BookmarkList"));
    QVERIFY(list && list->currentItem());
    panel->bookmarkActivated(id);
    QCOMPARE(activated.count(), 1);
    QCOMPARE(model->viewport().startFrame(), qint64(10));
    QCOMPARE(model->viewport().endFrame(), qint64(49));
    QCOMPARE(model->currentFrame(), qint64(20));
    QVERIFY(model->hasPlaybackMarks());
    QCOMPARE(model->effectiveStartFrame(), qint64(20));
    QCOMPARE(model->effectiveEndFrame(), qint64(22));
    QCOMPARE(viewer->transform().scale(), zoom);
    QCOMPARE(viewer->transform().pan(), pan);
}

void TestBookmarkEditor::rangeGeometryOverlapHitAndBoundarySnap()
{
    TimelineModel model;
    model.setFrameCount(300);
    model.setViewportRange(50, 149);
    Bookmark first;
    first.type = BookmarkType::Range;
    first.frame = 100;
    first.endFrame = 120;
    const quint64 firstId = model.addBookmark(first);
    Bookmark second = first;
    second.id = 0;
    second.frame = 110;
    second.endFrame = 130;
    const quint64 secondId = model.addBookmark(second);
    TimelineWidget widget;
    widget.resize(1000, 120);
    widget.setModel(&model);
    const QRect firstRect = widget.rangeBookmarkRect(firstId);
    const QRect secondRect = widget.rangeBookmarkRect(secondId);
    QVERIFY(!firstRect.isEmpty() && !secondRect.isEmpty());
    QVERIFY(firstRect.top() != secondRect.top());
    QCOMPARE(widget.bookmarkAtPosition(firstRect.center()), firstId);
    QVERIFY(firstRect.left() <= widget.positionForFrame(100));
    QVERIFY(firstRect.left() >= widget.positionForFrame(99));
    QVERIFY(firstRect.right() >= widget.positionForFrame(120));
    QCOMPARE(widget.rangeBookmarkStartCapRect(firstId).left(), firstRect.left());
    QCOMPARE(widget.rangeBookmarkEndCapRect(firstId).right(), firstRect.right());
    QVERIFY(widget.rangeBookmarkShowsLabel(firstId));
    widget.setSelectedBookmark(firstId);
    QCOMPARE(widget.selectedBookmarkId(), firstId);

    QSignalSpy preview(&widget, &TimelineWidget::scrubPreviewRequested);
    const int middleX = widget.positionForFrame(110);
    QTest::mouseClick(&widget, Qt::LeftButton, {}, QPoint(middleX, 90));
    QVERIFY(!preview.isEmpty());
    QCOMPARE(preview.last().at(0).toLongLong(), qint64(110));
    preview.clear();
    QTest::mouseClick(&widget, Qt::LeftButton, {}, QPoint(widget.positionForFrame(120) + 3, 90));
    QVERIFY(!preview.isEmpty());
    QCOMPARE(preview.last().at(0).toLongLong(), qint64(120));
}

void TestBookmarkEditor::commandShortcutsRemainConflictFree()
{
    const auto* point = atk::commands::find(atk::commands::CommandId::AddBookmark);
    const auto* range = atk::commands::find(atk::commands::CommandId::AddRangeBookmark);
    const auto* timelineFit = atk::commands::find(atk::commands::CommandId::TimelineZoomFit);
    QVERIFY(point && range && timelineFit);
    QCOMPARE(QString::fromLatin1(point->defaultShortcut), QStringLiteral("B"));
    QVERIFY(range->defaultShortcut == nullptr);
    QVERIFY(!timelineFit->defaultShortcut);
}

QTEST_MAIN(TestBookmarkEditor)
#include "tst_bookmarkeditor.moc"
