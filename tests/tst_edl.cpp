#include "media/MediaSource.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "timeline/Edl.h"
#include "timeline/Timecode.h"
#include "timeline/TimelineModel.h"
#include "ui/EdlImportDialog.h"
#include "ui/FootageMarkerDialog.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include "ui/TimelineWidget.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDropEvent>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>

using namespace atk;

namespace {

const QString fixture = QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv");
constexpr media::FrameRate rate{24000, 1001};
const auto origin = timeline::timecode::toFrame(QStringLiteral("01:00:00:00"), rate);

const QByteArray base = R"(TITLE: DEMO
FCM: NON-DROP FRAME
001 BLACK0.PSD V C 00:00:00:00 00:00:01:00 00:59:59:00 01:00:00:00
002 AN_001_T1_F040.MOV V C 00:00:00:11 00:00:01:11 01:00:00:00 01:00:01:00
003 AN_001_T1_F040.MOV V C 00:00:01:11 00:00:01:11 01:00:01:00 01:00:01:00
003 AX V D 005 00:00:00:08 00:00:01:08 01:00:01:00 01:00:02:00
* FROM CLIP NAME: AN_001_T1_F040.MOV
* TO CLIP NAME: AN_002A_S1_F042.MOV
004 WHITE100.PSD V D 010 01:00:00:00 01:00:00:12 01:00:02:00 01:00:02:12
005 C003 V D 006 00:00:00:08 00:00:01:08 01:00:02:12 01:00:03:12
006 C003 V C 00:00:01:12 00:00:02:12 01:00:03:12 01:00:04:12
007 MIX.WAV AA C 00:00:00:00 00:00:05:00 01:00:00:00 01:00:05:00
)";

const QByteArray upper = R"(FCM: NON-DROP FRAME
002 AN_001_T0_F040.MOV V C 00:00:00:11 00:00:01:11 01:00:00:00 01:00:01:00
004 WHITE.PSD V C 00:00:00:00 00:00:00:03 01:00:01:10 01:00:01:13
*タイトル, タイトル
)";

QString writeFile(const QTemporaryDir& dir, const QString& name, const QByteArray& bytes)
{
    QFile file(dir.filePath(name));
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return {};
    return file.fileName();
}

QStringList tracks(const QTemporaryDir& dir)
{
    return {writeFile(dir, QStringLiteral("test_V2.edl"), QByteArray(upper).replace('\n', '\r')),
            writeFile(dir, QStringLiteral("test_V1.edl"), QByteArray(base).replace("\n", "\r\n"))};
}

bool dropEdls(ui::MainWindow& window, const QStringList& files)
{
    QList<QUrl> urls;
    for (const auto& file : files) urls.append(QUrl::fromLocalFile(file));
    QMimeData mime;
    mime.setUrls(urls);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    constexpr QPointF position(50, 50);
#else
    constexpr QPoint position(50, 50);
#endif
    QDragEnterEvent enter(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    if (!enter.isAccepted()) return false;
    QDropEvent drop(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    return drop.isAccepted();
}

} // namespace

class TestEdl final : public QObject {
    Q_OBJECT
private slots:
    void mergeTracks();
    void clippingAndConflicts();
    void signedAlignmentAndReview();
    void rejectBadInput();
    void projectRoundTrip();
    void importInPlayer_data();
    void importInPlayer();
};

void TestEdl::mergeTracks()
{
    QTemporaryDir dir;
    const auto edl = timeline::Edl::read(tracks(dir), rate);
    QVERIFY2(edl.error().isEmpty(), qPrintable(edl.error()));
    QCOMPARE(edl.firstCut(), origin);
    const auto plan = edl.plan(origin, 120, 8, true, {});
    QCOMPARE(plan.cuts, 3);
    QCOMPARE(plan.placements, 4);
    QCOMPARE(plan.trimmed, 1);
    QCOMPARE(plan.replacements, 1);
    QCOMPARE(plan.titles, 1);
    QCOMPARE(plan.dissolves, 1);
    QCOMPARE(plan.fades, 2);
    QCOMPARE(plan.warnings, 0);
    QCOMPARE(plan.outside, 1);
    QCOMPARE(plan.silentRanges, 2);
    QCOMPARE(plan.markers.items().size(), 6);
    QVERIFY(plan.rows.first().clip.contains(QStringLiteral("_T0_")));
    ui::FootageOverlay overlay;
    overlay.markers = plan.markers;
    const auto text = [&](int frame) { return overlay.textAt(frame, rate); };
    QCOMPARE(text(0), QStringLiteral("C001  004 / 00+04"));
    QCOMPARE(text(24), QStringLiteral("C001  028 / 01+04\nC002A  001 / 00+01"));
    QCOMPARE(text(28), QStringLiteral("C001  032 / 01+08\nC002A  005 / 00+05"));
    QCOMPARE(text(29), QStringLiteral("C002A  006 / 00+06"));
    QCOMPARE(text(35), QStringLiteral("C002A  012 / 00+12"));
    QCOMPARE(text(57), QStringLiteral("C002A  034 / 01+10"));
    QVERIFY(text(58).isEmpty() && text(59).isEmpty());
    QCOMPARE(text(60), QStringLiteral("C003  001 / 00+01"));
    QCOMPARE(text(84), QStringLiteral("C003  029 / 01+05"));
    QVERIFY(text(108).isEmpty() && text(119).isEmpty());
    QVERIFY(edl.plan(origin, 120, 8, true, plan.markers).markers == plan.markers);
}

void TestEdl::clippingAndConflicts()
{
    QTemporaryDir dir;
    const auto files = tracks(dir);
    const auto edl = timeline::Edl::read(files, rate);
    const auto clipped = edl.plan(origin + 26, 44, 8, true, {});
    const auto* head = clipped.markers.at(0);
    QVERIFY(head && head->outgoing);
    QCOMPARE(head->number, 3);
    QCOMPARE(head->outgoing->number, 30);
    QCOMPARE(head->outgoing->frames, 3);
    const auto fade = edl.plan(origin + 55, 10, 8, true, {});
    QVERIFY(fade.markers.at(0) && fade.markers.at(3));
    QCOMPARE(fade.markers.at(0)->number, 32);
    QVERIFY(fade.markers.at(3)->silent);
    QCOMPARE(edl.plan(origin + 130, 50, 8, true, {}).placements, 0);

    const auto cover = writeFile(dir, QStringLiteral("layer_V3.EDL"),
        "011 sample_C004.mov V C 00:00:00:00 00:00:00:04 01:00:00:06 01:00:00:10\n");
    auto all = files;
    all.prepend(cover);
    const auto edited = timeline::Edl::read(all, rate).plan(origin, 120, 0, false, {});
    QVERIFY(edited.markers.at(6) && edited.markers.at(10));
    QCOMPARE(edited.markers.at(6)->number, 0);
    QCOMPARE(edited.markers.at(10)->number, 21);

    timeline::FootageMarkers existing;
    const timeline::FootageMarker hand{0, 11, QStringLiteral("手動")};
    timeline::FootageMarker moved{86, 30, QStringLiteral("C003")};
    moved.movedFrom = 84;
    QVERIFY(existing.change({}, hand));
    QVERIFY(existing.change({}, moved));
    QVERIFY(existing.change({}, timeline::FootageMarker{5, 98, QStringLiteral("old"), true}));
    const auto after = edl.plan(origin, 120, 8, true, existing);
    QCOMPARE(after.preserved, 2);
    QVERIFY(after.markers.at(0) && *after.markers.at(0) == hand);
    QVERIFY(!after.markers.at(5));
    QVERIFY(!after.markers.at(84));
    QVERIFY(after.markers.at(86) && *after.markers.at(86) == moved);
    QCOMPARE(std::count_if(after.rows.cbegin(), after.rows.cend(), [](const auto& r) { return r.frame == 0; }), 1);
    QVERIFY(std::none_of(after.rows.cbegin(), after.rows.cend(), [](const auto& r) { return r.frame == 84; }));
    QVERIFY(after.rows.first().number && *after.rows.first().number == hand.number);
}

void TestEdl::signedAlignmentAndReview()
{
    QTemporaryDir dir;
    const auto path = writeFile(dir, QStringLiteral("test.edl"),
        "001 AX V C 00:00:00:08 00:00:01:08 00:00:00:00 00:00:01:00\n"
        "* FROM CLIP NAME: demo_015B_T1_F044.mov\n"
        "002 AX V C 00:00:01:17 00:00:01:20 00:00:01:00 00:00:01:03\n"
        "* FROM CLIP NAME: demo_015B_T1_F044.mov\n"
        "003 UNKNOWN.VID V C 00:00:00:00 00:00:01:00 00:00:01:03 00:00:02:03\n");
    const auto edl = timeline::Edl::read({path}, rate);
    QVERIFY(edl.error().isEmpty());
    media::MediaMetadata meta;
    meta.frameRate = rate;
    meta.frameCount = 60;
    media::VideoFrame frame;
    frame.frameIndex = 1;
    frame.image = QImage(100, 60, QImage::Format_RGB32);
    frame.image.fill(Qt::black);
    ui::EdlImportDialog dialog(edl, meta, {}, 8, frame, nullptr);
    auto* align = dialog.findChild<QPushButton*>(QStringLiteral("EdlAlignFirst"));
    QVERIFY(align);
    align->click();
    const auto& plan = dialog.plan();
    QCOMPARE(plan.warnings, 1);
    QCOMPARE(plan.cuts, 1);
    QCOMPARE(plan.placements, 2);
    QVERIFY(plan.markers.at(0) && plan.markers.at(0)->silent);
    QVERIFY(plan.markers.at(1) && plan.markers.at(1)->label == QStringLiteral("C015B"));
    QVERIFY(plan.markers.at(25) && plan.markers.at(25)->number == 34);
    QVERIFY(plan.markers.at(28) && plan.markers.at(28)->silent);
    QCOMPARE(plan.rows.at(2).notes.first(), QStringLiteral("Skipped 9 frames"));
    const auto transitions = timeline::Edl::read(tracks(dir), rate).plan(origin, 120, 8, true, {});
    for (const auto& row : transitions.rows) {
        if (row.frame == 34) QVERIFY(row.label == QStringLiteral("C002A") && row.number == 11);
        if (row.frame == 48) QVERIFY(row.label == QStringLiteral("C002A") && row.number == 25);
        if (row.frame == 60) QVERIFY(row.label == QStringLiteral("C003") && row.number == 1);
    }
}

void TestEdl::rejectBadInput()
{
    QTemporaryDir dir;
    const auto read = [&](const QByteArray& text) {
        return timeline::Edl::read({writeFile(dir, QStringLiteral("one.edl"), text)}, rate);
    };
    QVERIFY(!read("FCM: DROP FRAME\n" + base).error().isEmpty());
    QVERIFY(!read(QByteArray(base).replace("01:00:01:00", "01:00:00:24")).error().isEmpty());
    QVERIFY(!read(QByteArray(base).replace("D 005", "D 029")).error().isEmpty());
    QVERIFY(!read(QByteArray(base).replace("D 005", "W001 005")).error().isEmpty());
    QVERIFY(!read(QByteArray(base).replace("01:00:03:12 01:00:04:12", "01:00:02:15 01:00:04:12")).error().isEmpty());
    QVERIFY(!read("TITLE: EMPTY\n001 MIX.WAV AA C 00:00:00:00 00:00:01:00 01:00:00:00 01:00:01:00").error().isEmpty());
    const auto files = tracks(dir);
    QVERIFY(!timeline::Edl::read({files.first(), files.first()}, rate).error().isEmpty());
    const auto retime = read(QByteArray(base).replace("00:00:00:11 00:00:01:11", "00:00:00:11 00:00:01:12"));
    const auto plan = retime.plan(origin, 120, 8, true, {});
    QVERIFY(plan.warnings > 0);
    QVERIFY(plan.markers.at(0) && plan.markers.at(0)->silent);
}

void TestEdl::projectRoundTrip()
{
    QTemporaryDir dir;
    const auto plan = timeline::Edl::read(tracks(dir), rate).plan(origin, 120, 8, true, {});
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(fixture));
    const auto id = project.entries().first().id;
    const auto path = dir.filePath(QStringLiteral("test.atkproj"));
    QVERIFY(project.replaceFootageMarkers(id, {}, plan.markers));
    QVERIFY(!project.replaceFootageMarkers(id, {}, plan.markers));
    QVERIFY(project::ProjectSerializer::save(project, path).ok);
    project::Project restored;
    QVERIFY(project::ProjectSerializer::load(restored, path).ok);
    QVERIFY(restored.entries().first().footageMarkers == plan.markers);
    QFile input(path);
    QVERIFY(input.open(QIODevice::ReadOnly));
    const auto json = input.readAll();
    QCOMPARE(QJsonDocument::fromJson(json).object().value("version").toInt(), 6);
    for (const auto& key : {QByteArray("silent"), QByteArray("imported"), QByteArray("frames")}) {
        auto corrupt = json;
        const int start = static_cast<int>(corrupt.indexOf('"' + key + '"'));
        QVERIFY(start > 0);
        corrupt.insert(corrupt.indexOf(':', start) + 1, " \"invalid\", \"unused\":");
        QVERIFY(QJsonDocument::fromJson(corrupt).isObject());
        const auto bad = writeFile(dir, QStringLiteral("bad.atkproj"), corrupt);
        QVERIFY(!project::ProjectSerializer::load(restored, bad).ok);
        QVERIFY(restored.entries().first().footageMarkers == plan.markers);
    }
}

void TestEdl::importInPlayer_data()
{
    QTest::addColumn<QString>("movie");
    QTest::newRow("fixture") << fixture;
    const auto external = qEnvironmentVariable("ATK_EDL_MOVIE");
    if (!external.isEmpty()) QTest::newRow("local") << external;
}

void TestEdl::importInPlayer()
{
    QFETCH(QString, movie);
    const bool local = movie != fixture;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto files = local ? qEnvironmentVariable("ATK_EDL_TRACKS").split(QLatin1Char(';')) : tracks(dir);
    const auto output = local ? qEnvironmentVariable("ATK_EDL_OUTPUT") : QString();
    const QDir folder(output.isEmpty() ? dir.path() : output);
    QVERIFY(folder.exists());
    const auto savePath = folder.filePath(QStringLiteral("EDL.atkproj"));
    QVERIFY(!QFile::exists(savePath));
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.resize(1280, 760);
    window.show();
    window.activateWindow();
    auto* action = window.findChild<QAction*>(QStringLiteral("edit.importEdl"));
    auto* undo = window.findChild<QAction*>(QStringLiteral("draw.undo"));
    auto* redo = window.findChild<QAction*>(QStringLiteral("draw.redo"));
    auto* ruler = window.findChild<ui::TimelineWidget*>();
    QVERIFY(action && undo && redo && ruler);
    QVERIFY(!action->isEnabled());
    QCOMPARE(action->text(), QStringLiteral("EDLから尺マーカーを作成…"));
    window.openMediaFile(movie);
    auto* player = window.playbackController();
    const auto current = [&] { return player->currentVideoFrame().frameIndex; };
    QTRY_COMPARE_WITH_TIMEOUT(current(), 0, 15000);
    QTRY_VERIFY(action->isEnabled());
    const auto& markers = ruler->model()->footageMarkers();
    QVERIFY(markers.isEmpty());
    const auto find = [&] { return window.findChild<ui::EdlImportDialog*>(); };
    QVERIFY(dropEdls(window, files));
    QTRY_VERIFY(find() && find()->isVisible());
    auto* dialog = find();
    auto* tc = dialog->findChild<QLineEdit*>(QStringLiteral("EdlStartTimecode"));
    auto* table = dialog->findChild<QTableView*>();
    auto* apply = dialog->findChild<QPushButton*>(QStringLiteral("EdlApply"));
    auto* align = dialog->findChild<QPushButton*>(QStringLiteral("EdlAlignFirst"));
    auto* leader = dialog->findChild<QSpinBox*>(QStringLiteral("EdlLeader"));
    QVERIFY(tc && apply && table && align && leader);
    QCOMPARE(leader->value(), 8);
    if (!local) {
        tc->clear();
        QVERIFY(!apply->isEnabled());
        align->click();
        QCOMPARE(tc->text(), QStringLiteral("01:00:00:00"));
        leader->setValue(0);
        QCOMPARE(dialog->plan().markers.items().first().number, 12);
        leader->setValue(8);
        QCOMPARE(dialog->plan().placements, 4);
    } else {
        QVERIFY(!player->metadata().startTimecode.isEmpty());
        QCOMPARE(tc->text(), player->metadata().startTimecode);
    }
    const auto& plan = dialog->plan();
    QVERIFY(plan.placements > 0);
    QVERIFY(apply->isEnabled());
    QVERIFY(markers.isEmpty());
    auto preview = dialog->findChild<QLabel*>(QStringLiteral("EdlCountPreview"));
    auto summary = dialog->findChild<QLabel*>(QStringLiteral("EdlSummary"));
    QVERIFY(preview && summary);
    QVERIFY(summary->text().contains(QStringLiteral("頭切り")));
    qInfo().noquote() << tc->text() << ruler->model()->frameCount() << summary->text();
    const auto& items = plan.markers.items();
    const auto dual = std::find_if(items.cbegin(), items.cend(), [](const auto& m) { return m.outgoing.has_value(); });
    if (dual != items.cend()) {
        const auto target = dual->frame;
        auto* filter = dialog->findChild<QComboBox*>(QStringLiteral("EdlFilter"));
        QVERIFY(filter);
        filter->setCurrentIndex(filter->findData(int(timeline::EdlRow::Trim)));
        QCOMPARE(table->model()->rowCount(), plan.trimmed);
        filter->setCurrentIndex(filter->findData(int(timeline::EdlRow::Transition)));
        QCOMPARE(table->model()->rowCount(), plan.dissolves + plan.fades);
        const auto rows = table->model()->match(table->model()->index(0, 0), Qt::UserRole, target, 1, Qt::MatchExactly);
        QVERIFY(!rows.isEmpty());
        table->selectRow(rows.first().row());
        QTRY_COMPARE_WITH_TIMEOUT(current(), target, 15000);
        QTRY_VERIFY(preview->text().contains(QLatin1Char('\n')));
        QVERIFY(markers.isEmpty());
    }
    if (!output.isEmpty()) QVERIFY(dialog->grab().save(folder.filePath(QStringLiteral("preview.png"))));
    if (!local) {
        dialog->reject();
        QTRY_VERIFY(!find());
        QTRY_COMPARE_WITH_TIMEOUT(current(), 0, 5000);
        QVERIFY(markers.isEmpty());
        QVERIFY(dropEdls(window, files));
        QTRY_VERIFY(find());
        dialog = find();
        dialog->findChild<QPushButton*>(QStringLiteral("EdlAlignFirst"))->click();
        apply = dialog->findChild<QPushButton*>(QStringLiteral("EdlApply"));
    }
    const auto expected = dialog->plan().markers;
    QSignalSpy signalsSeen(window.project(), &project::Project::footageMarkersChanged);
    QTest::mouseClick(apply, Qt::LeftButton);
    QTRY_VERIFY(!find());
    QCOMPARE(signalsSeen.size(), 1);
    QVERIFY(markers == expected);
    QVERIFY(undo->isEnabled());
    undo->trigger();
    QVERIFY(markers.isEmpty());
    QVERIFY(redo->isEnabled());
    redo->trigger();
    QVERIFY(markers == expected);
    QCOMPARE(signalsSeen.size(), 3);
    QVERIFY(project::ProjectSerializer::saveAs(*window.project(), savePath).ok);
    ui::MainWindow restored(dir.filePath(QStringLiteral("reopen.ini")));
    restored.resize(1280, 760);
    restored.show();
    restored.activateWindow();
    QVERIFY(restored.openProjectFile(savePath));
    auto* reopened = restored.playbackController();
    QTRY_VERIFY_WITH_TIMEOUT(reopened->currentVideoFrame().isValid(), 15000);
    auto* model = restored.findChild<ui::TimelineWidget*>()->model();
    QVERIFY(model->footageMarkers() == expected);
    ui::FootageOverlay overlay;
    overlay.markers = model->footageMarkers();
    if (local) {
        if (!output.isEmpty()) {
            QFile log(folder.filePath(QStringLiteral("counters.json")));
            QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            QJsonArray counts;
            for (qint64 i = 0; i < model->frameCount(); ++i)
                counts.append(overlay.textAt(i, model->frameRate()));
            const auto data = QJsonDocument(counts).toJson(QJsonDocument::Compact);
            QCOMPARE(log.write(data), data.size());
        }
        const auto samples = qEnvironmentVariable("ATK_EDL_FRAMES").split(QLatin1Char(','), Qt::SkipEmptyParts);
        const auto captures = qEnvironmentVariable("ATK_EDL_CAPTURES").split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const auto& sample : samples) {
            bool valid = false;
            const auto index = sample.toLongLong(&valid);
            QVERIFY(valid && index >= 0 && index < model->frameCount());
            reopened->seekFrame(index);
            QTRY_COMPARE_WITH_TIMEOUT(reopened->currentVideoFrame().frameIndex, index, 15000);
            QCOMPARE(model->currentFrame(), index);
            qInfo().noquote() << index << reopened->currentVideoFrame().ptsTicks << overlay.textAt(index, model->frameRate());
            if (!output.isEmpty() && captures.contains(sample))
                QVERIFY(restored.grab().save(folder.filePath(QString::number(index) + QStringLiteral(".png"))));
        }
    } else {
        reopened->seekFrame(24);
        QTRY_COMPARE_WITH_TIMEOUT(reopened->currentVideoFrame().frameIndex, 24, 5000);
        auto* next = restored.findChild<QAction*>(QStringLiteral("view.nextFootageMarker"));
        QVERIFY(next && next->isEnabled());
        next->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(reopened->currentVideoFrame().frameIndex, 60, 5000);
        ui::FootageMarkerDialog edit(overlay, 24, rate, &restored);
        QVERIFY(edit.marker().imported);
        edit.findChild<QLineEdit*>(QStringLiteral("FootageMarkerLabel"))->setText(QStringLiteral("fix"));
        QVERIFY(!edit.marker().imported && edit.marker().outgoing);
    }
}

QTEST_MAIN(TestEdl)
#include "tst_edl.moc"
