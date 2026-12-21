#include "media/MediaSource.h"
#include "project/Project.h"
#include "ui/SourcesPanel.h"

#include <QApplication>
#include <QDrag>
#include <QListWidget>
#include <QScreen>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>

using namespace atk;

class TestPlaylistDrag : public QObject {
    Q_OBJECT
private slots:
    void moveSelectedCards();
};

void TestPlaylistDrag::moveSelectedCards()
{
    // Qt's offscreen plugin ignores drags. Minimal runs the in-process drag
    // loop without taking over the user's mouse on a native desktop.
    if (QGuiApplication::platformName() != QStringLiteral("minimal"))
        QSKIP("Run with QT_QPA_PLATFORM=minimal.");
    project::Project project;
    QVector<QUuid> ids;
    for (int i = 0; i < 5; ++i) {
        project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("clip%1.mov").arg(i)));
        ids.append(project.entries().last().id);
    }
    ui::SourcesPanel panel;
    panel.setProject(&project);
    connect(&panel, &ui::SourcesPanel::reorderRequested, &project, &project::Project::reorder);
    panel.resize(320, 600);
    panel.move(0, 0);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* list = panel.list();
    auto* viewport = list->viewport();
    const QPoint start = list->visualItemRect(list->item(3)).center();
    const QPoint end(start.x(), list->visualItemRect(list->item(4)).bottom() + 8);
    QVERIFY(viewport->rect().contains(end));
    QTest::mouseClick(viewport, Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier, start);
    const QSet<QUuid> picked{ids[1], ids[3]};
    QCOMPARE(panel.selectedSourceIds(), picked);
    // Minimal's screen is only 240 x 320 physical pixels. Position the drag
    // on that screen even when testing at high DPI.
    const QRect screen = panel.screen()->geometry();
    panel.move(panel.pos() + screen.center() - viewport->mapToGlobal((start + end) / 2));
    QVERIFY(screen.contains(viewport->mapToGlobal(start)));
    QVERIFY(screen.contains(viewport->mapToGlobal(end)));
    QSignalSpy changed(&project, &project::Project::entriesChanged);
    QTimer guard;
    guard.setSingleShot(true);
    connect(&guard, &QTimer::timeout, &panel, &QDrag::cancel);
    guard.start(3000);
    QTest::mousePress(viewport, Qt::LeftButton, {}, start);
    QTimer::singleShot(10, viewport, [viewport, end] {
        QTest::mouseMove(viewport, end);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, end);
    });
    QTest::mouseMove(viewport, start + QPoint(0, QApplication::startDragDistance() + 8));
    guard.stop();
    QTRY_COMPARE_WITH_TIMEOUT(changed.size(), 1, 1500);
    QCOMPARE(project.indexForId(ids[1]), 3);
    QCOMPARE(project.indexForId(ids[3]), 4);
    QCOMPARE(project.currentSourceId(), ids[0]);
    QCOMPARE(panel.selectedSourceIds(), picked);
    // A real click in the same empty space must still deselect the cards.
    QTest::mouseClick(viewport, Qt::LeftButton, {}, end);
    QVERIFY(panel.selectedSourceIds().isEmpty());
}

QTEST_MAIN(TestPlaylistDrag)
#include "tst_playlistdrag.moc"
