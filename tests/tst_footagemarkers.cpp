#include "media/MediaSource.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "timeline/TimelineModel.h"
#include "ui/ApplicationSettings.h"
#include "ui/FootageMarkerDialog.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/SourcesPanel.h"
#include "ui/Theme.h"
#include "ui/TimelineRangeSlider.h"
#include "ui/TimelineWidget.h"
#include "ui/ViewerWidget.h"

#include <QAction>
#include <QContextMenuEvent>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QWheelEvent>

using namespace atk;
using timeline::FootageMarker;
using timeline::FootageMarkers;

namespace {

const QString video = QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_export_120f.mkv");

void capture(QWidget& widget, const QString& name)
{
    const auto path = qEnvironmentVariable("ATK_PROOF_DIR");
    if (!path.isEmpty()) QVERIFY(widget.grab().save(QDir(path).filePath(name + QStringLiteral(".png"))));
}

bool wheel(QWidget& target, QPoint pos, QPoint angles, Qt::KeyboardModifiers mods = {}, QPoint pixels = {})
{
    QWheelEvent event(pos, target.mapToGlobal(pos), pixels, angles, Qt::NoButton, mods, Qt::NoScrollPhase, false);
    event.ignore();
    QApplication::sendEvent(&target, &event);
    return event.isAccepted();
}

} // namespace

class TestFootageMarkers : public QObject {
    Q_OBJECT
private slots:
    void counterIntervals();
    void clipStartsAndMarkerPriority();
    void clipStartsRoundTrip();
    void setAndUndoMultipleClipStarts();
    void projectRoundTrip();
    void wheelNavigation();
    void reopenCheckMovie();
    void editsAndNavigation();
    void markDuringPlayback();
};

void TestFootageMarkers::counterIntervals()
{
    ui::FootageOverlay overlay;
    overlay.offset = -5;
    const FootageMarker cut{12344, 4, QStringLiteral("C101")};
    const FootageMarker next{12400, 1, {}};
    auto& markers = overlay.markers;
    QVERIFY(markers.change(std::nullopt, next));
    QVERIFY(markers.change(std::nullopt, cut));
    const media::FrameRate rate{24000, 1001};
    QCOMPARE(overlay.numberAt(12343), 12339);
    QCOMPARE(overlay.textAt(12344, rate), QStringLiteral("C101  004 / 00+04"));
    QCOMPARE(overlay.textAt(12393, rate), QStringLiteral("C101  053 / 02+05"));
    QCOMPARE(overlay.textAt(12400, rate), QStringLiteral("001 / 00+01"));
    QCOMPARE(overlay.numberAt(12399), 59);
    QVERIFY(!markers.previous(cut.frame));
    QVERIFY(!markers.active(cut.frame - 1));
    QVERIFY(!markers.next(next.frame));
    QCOMPARE(markers.previous(next.frame), markers.at(cut.frame));
    QCOMPARE(markers.previous(cut.frame + 1), markers.at(cut.frame));
    QCOMPARE(markers.next(cut.frame), markers.at(next.frame));
    QVERIFY(!markers.change(std::nullopt, cut));
    QVERIFY(!markers.change(cut, next));
    QVERIFY(!markers.change(FootageMarker{12344, 12, {}}, std::nullopt));
    QVERIFY(!markers.change(cut, FootageMarker{-1, 1, {}}));
    QVERIFY(!markers.change(cut, FootageMarker{5, FootageMarker::kMaxNumber + 1, {}}));
    QVERIFY(!markers.change(cut, FootageMarker{5, 1, QStringLiteral("A\nB")}));
    QCOMPARE(markers.items().size(), 2);
    QVERIFY(markers.change(next, FootageMarker{12330, 0, {}}));
    QCOMPARE(overlay.numberAt(12330), 0);
    QCOMPARE(overlay.numberAt(12343), 13);
    QCOMPARE(overlay.numberAt(12344), 4);
    QVERIFY(markers.change(cut, std::nullopt));
    QCOMPARE(overlay.numberAt(12344), 14);
    markers.trimTo(12329);
    QVERIFY(markers.isEmpty());
    QCOMPARE(overlay.numberAt(12344), 12340);

    const auto longName = QString(62, QLatin1Char('A')) + QStringLiteral("01");
    QVERIFY(markers.change(std::nullopt, FootageMarker{0, 53, longName}));
    const QFontMetricsF metrics(qApp->font());
    const auto suffix = QStringLiteral("053 / 02+05");
    const auto width = metrics.horizontalAdvance(suffix);
    QCOMPARE(overlay.textAt(0, rate, &metrics, width), suffix);
    const auto clipped = overlay.textAt(0, rate, &metrics, width + 100);
    QVERIFY(clipped.endsWith(suffix) && clipped.startsWith(QLatin1Char('A')));
    QVERIFY(metrics.horizontalAdvance(clipped) <= width + 101);
    QCOMPARE(markers.at(0)->label, longName);
}

void TestFootageMarkers::clipStartsAndMarkerPriority()
{
    ui::FootageOverlay overlay;
    overlay.offset = -3;
    overlay.oneBased = false;
    const media::FrameRate rate{24000, 1001};
    QCOMPARE(overlay.numberAt(0), -3);
    overlay.leaderFrames = 8;
    for (int i = 0; i < 8; ++i) {
        QVERIFY(overlay.inLeader(i));
        QVERIFY(overlay.textAt(i, rate).isEmpty());
    }
    QCOMPARE(overlay.textAt(8, rate), QStringLiteral("001 / 00+01"));
    QCOMPARE(overlay.textAt(31, rate), QStringLiteral("024 / 01+00"));
    QCOMPARE(overlay.textAt(37, {30000, 1001}), QStringLiteral("030 / 01+00"));
    QCOMPARE(overlay.textAt(67, {60000, 1001}), QStringLiteral("060 / 01+00"));
    overlay.leaderFrames = 0;
    QCOMPARE(overlay.textAt(0, rate), QStringLiteral("001 / 00+01"));
    overlay.leaderFrames = 12;
    QCOMPARE(overlay.numberAt(12), 1);
    QVERIFY(overlay.markers.change(std::nullopt, FootageMarker{5, 7, QStringLiteral("C1")}));
    QVERIFY(!overlay.inLeader(5));
    QCOMPARE(overlay.textAt(5, rate), QStringLiteral("C1  007 / 00+07"));
    QCOMPARE(overlay.numberAt(12), 14);
    QVERIFY(overlay.markers.change(std::nullopt, FootageMarker{15, 1, QStringLiteral("C2"), true, false,
        timeline::FootageOverlap{3, 17, QStringLiteral("C1")}}));
    QCOMPARE(overlay.textAt(16, rate), QStringLiteral("C1  018 / 00+18\nC2  002 / 00+02"));
    QVERIFY(overlay.markers.change(std::nullopt, FootageMarker{19, 1, {}, true, true}));
    QVERIFY(overlay.textAt(22, rate).isEmpty());
}

void TestFootageMarkers::clipStartsRoundTrip()
{
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("starts.atkproj"));
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(video));
    const auto a = project.entries().first().id;
    QVERIFY(!project.needsSavePrompt());
    QVERIFY(project.replaceClipLeaders({{a, std::nullopt}}, {{a, 8}}));
    QVERIFY(project.needsSavePrompt());
    project.addSource(std::make_shared<media::MediaSource>(video));
    const auto b = project.entries().last().id;
    project.addSource(std::make_shared<media::MediaSource>(video));
    const auto c = project.entries().last().id;
    QVERIFY(!project.replaceClipLeaders({{a, 8}, {b, 0}}, {{a, 1}, {b, 8}})); // stale
    QVERIFY(!project.replaceClipLeaders({{a, 8}, {b, std::nullopt}}, {{a, 1}, {b, -1}}));
    QCOMPARE(project.entries()[0].leaderFrames.value(), 8);
    QVERIFY(project.replaceClipLeaders({{b, std::nullopt}}, {{b, 0}}));
    QVERIFY(project.reorder({b, c, a}));
    QVERIFY(project::ProjectSerializer::save(project, file).ok);
    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, file).ok);
    QCOMPARE(loaded.entries()[0].leaderFrames.value(), 0);
    QVERIFY(!loaded.entries()[1].leaderFrames);
    QCOMPARE(loaded.entries()[2].leaderFrames.value(), 8);
    QVERIFY(!loaded.needsSavePrompt());
    const auto read = [&] {
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly)) return QJsonObject{};
        return QJsonDocument::fromJson(input.readAll()).object();
    };
    auto root = read();
    QCOMPARE(root.value("version").toInt(), 8);
    QVERIFY(!root.contains("annotationImages"));
    auto sources = root.value("sources").toArray();
    auto first = sources.first().toObject();
    auto review = first.value("review").toObject();
    for (auto invalid : QList<QJsonValue>{-1, 1.5, "8", QJsonValue::Null}) {
        review.insert("leaderFrames", invalid);
        first.insert("review", review);
        sources[0] = first;
        root.insert("sources", sources);
        QFile bad(file);
        QVERIFY(bad.open(QIODevice::WriteOnly | QIODevice::Truncate));
        bad.write(QJsonDocument(root).toJson());
        bad.close();
        QVERIFY(!project::ProjectSerializer::load(loaded, file).ok);
        QCOMPARE(loaded.entries()[0].leaderFrames.value(), 0);
    }
    QVERIFY(loaded.replaceClipLeaders({{a, 8}, {b, 0}}, {{a, std::nullopt}, {b, std::nullopt}}));
    QVERIFY(loaded.needsSavePrompt());
    QVERIFY(project::ProjectSerializer::save(loaded, file).ok);
    QCOMPARE(read().value("version").toInt(), 1);
}

void TestFootageMarkers::setAndUndoMultipleClipStarts()
{
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("starts.atkproj"));
    project::Project project;
    for (int i = 0; i < 3; ++i) project.addSource(std::make_shared<media::MediaSource>(video));
    project.setActiveIndex(0);
    project.mutableEntries()[1].leaderFrames = 0;
    QVERIFY(project::ProjectSerializer::save(project, file).ok);
    ui::MainWindow window(dir.filePath(QStringLiteral("start.ini")));
    window.show();
    QVERIFY(window.openProjectFile(file));
    auto* panel = window.findChild<ui::SourcesPanel*>();
    auto* undo = window.findChild<QAction*>(QStringLiteral("draw.undo"));
    auto* redo = window.findChild<QAction*>(QStringLiteral("draw.redo"));
    QVERIFY(panel && undo && redo);
    auto* playback = window.playbackController();
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 0, 10000);
    const auto& entries = window.project()->entries();
    const auto a = entries.at(0).id;
    const auto b = entries.at(1).id;
    panel->clipLeaderRequested({a, b}, 8);
    QCOMPARE(entries[0].leaderFrames.value_or(-1), 8);
    QCOMPARE(entries[1].leaderFrames.value_or(-1), 8);
    QVERIFY(!entries[2].leaderFrames);
    QVERIFY(undo->isEnabled());
    undo->trigger();
    QVERIFY(!entries[0].leaderFrames);
    QCOMPARE(entries[1].leaderFrames.value_or(-1), 0);
    QVERIFY(!window.project()->needsSavePrompt());
    redo->trigger();
    QCOMPARE(entries[1].leaderFrames.value_or(-1), 8);
    playback->seekFrame(12);
    QTRY_COMPARE(playback->currentVideoFrame().frameIndex, 12);
    panel->displayedFrameStartRequested(b);
    QCOMPARE(entries[1].leaderFrames.value_or(-1), 8);
    panel->displayedFrameStartRequested(a);
    QCOMPARE(entries[0].leaderFrames.value_or(-1), 12);
    QCOMPARE(playback->currentVideoFrame().frameIndex, 12);
    undo->trigger();
    QCOMPARE(entries[0].leaderFrames.value_or(-1), 8);
}

void TestFootageMarkers::projectRoundTrip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto file = dir.filePath(QStringLiteral("尺チェック.atkproj"));
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(video));
    project.setActiveIndex(0);
    const auto id = project.entries().first().id;
    QVERIFY(!project.needsSavePrompt());
    QVERIFY(project::ProjectSerializer::save(project, file).ok);
    const auto read = [&] {
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly)) return QJsonObject{};
        return QJsonDocument::fromJson(input.readAll()).object();
    };
    QCOMPARE(read().value("version").toInt(), 1);

    QSignalSpy changes(&project, &project::Project::footageMarkersChanged);
    // Simulate a 20-minute, 24 fps reel of 300 cuts (4 seconds each).
    for (int i = 299; i >= 0; --i) {
        const FootageMarker cut{i * 96, i == 100 ? 4 : 1, QStringLiteral("カット%1").arg(i + 1)};
        QVERIFY(project.changeFootageMarker(id, std::nullopt, cut));
    }
    QCOMPARE(changes.size(), 300);
    QVERIFY(project.needsSavePrompt());
    project.addSource(std::make_shared<media::MediaSource>(video));
    const auto other = project.entries().last().id;
    QVERIFY(project.changeFootageMarker(other, std::nullopt, FootageMarker{0, -3, {}}));
    QVERIFY(project::ProjectSerializer::save(project, file).ok);
    auto root = read();
    QCOMPARE(root.value("version").toInt(), 5);
    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, file).ok);
    QCOMPARE(loaded.entries().size(), 2);
    const auto& restored = loaded.entries().first().footageMarkers;
    QVERIFY(restored == project.entries().first().footageMarkers);
    QCOMPARE(restored.items().size(), 300);
    QCOMPARE(restored.at(9600)->label, QStringLiteral("カット101"));
    QCOMPARE(restored.active(9695)->number, 4);
    QCOMPARE(restored.next(9600)->number, 1);
    QCOMPARE(restored.active(28799)->frame, 28704);
    QCOMPARE(loaded.entries().last().footageMarkers.at(0)->number, -3);

    QVERIFY(project.relinkSource(id, std::make_shared<media::MediaSource>(video), 97));
    QCOMPARE(project.entries().first().footageMarkers.items().size(), 2);
    QCOMPARE(project.entries().first().footageMarkers.items().last().frame, 96);
    QVERIFY(project.entries().last().footageMarkers.at(0));

    // A malformed project must not replace the current session.
    auto sources = root.value("sources").toArray();
    auto source = sources.first().toObject();
    auto review = source.value("review").toObject();
    const auto markers = review.value("footageMarkers").toArray();
    const auto first = markers.first().toObject();
    auto negative = first;
    negative.insert("frame", -1);
    auto fraction = first;
    fraction.insert("number", 0.5);
    auto tooLong = first;
    tooLong.insert("label", QString(65, QLatin1Char('X')));
    for (const QJsonArray invalid : {QJsonArray{first, first}, QJsonArray{negative},
                                    QJsonArray{fraction}, QJsonArray{tooLong}}) {
        review.insert("footageMarkers", invalid);
        source.insert("review", review);
        sources[0] = source;
        root.insert("sources", sources);
        QFile output(file);
        QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(output.write(QJsonDocument(root).toJson()) > 0);
        output.close();
        QVERIFY(!project::ProjectSerializer::load(loaded, file).ok);
        QCOMPARE(loaded.entries().first().footageMarkers.items().size(), 300);
    }
}

void TestFootageMarkers::wheelNavigation()
{
    timeline::TimelineModel model;
    model.setFrameCount(5000);
    model.setCurrentFrame(1430);
    model.setViewportRange(1000, 1999);
    ui::TimelineWidget ruler;
    ruler.setModel(&model);
    ruler.resize(1105, ruler.sizeHint().height());
    ui::TimelineRangeSlider slider;
    slider.setModel(&model);
    slider.resize(1105, slider.sizeHint().height());
    connect(&slider, &ui::TimelineRangeSlider::fitEntireRequested, &model, &timeline::TimelineModel::fitViewport);
    const auto& viewport = model.viewport();
    const QPoint pos(ruler.positionForFrame(1250), ruler.height() / 2);
    QVERIFY(wheel(ruler, pos, {0, 120}));
    QCOMPARE(viewport.visibleFrameCount(), 800);
    QVERIFY(qAbs(ruler.frameAtPosition(pos.x()) - 1250) <= 1);
    QVERIFY(wheel(ruler, pos, {0, -120}, Qt::ControlModifier));
    QCOMPARE(viewport.visibleFrameCount(), 1000);
    const auto start = viewport.startFrame();
    QVERIFY(wheel(ruler, pos, {-120, 0}));
    QCOMPARE(viewport.startFrame(), start + 100);
    QVERIFY(wheel(ruler, pos, {0, 120}, Qt::ShiftModifier));
    QCOMPARE(viewport.startFrame(), start);
    QVERIFY(wheel(ruler, pos, {0, 120}, {}, {-15, 2}));
    QVERIFY(viewport.startFrame() > start);
    QCOMPARE(viewport.visibleFrameCount(), 1000);
    QVERIFY(wheel(slider, slider.rect().center(), {0, 120}));
    QCOMPARE(viewport.visibleFrameCount(), 800);
    const auto afterZoom = viewport.startFrame();
    QVERIFY(wheel(slider, slider.rect().center(), {120, 0}));
    QCOMPARE(viewport.startFrame(), afterZoom - 80);
    QVERIFY(!wheel(ruler, pos, {0, 120}, Qt::AltModifier));

    // Accumulate sub-frame input at high magnification.
    model.setViewportRange(100, 109);
    for (int i = 0; i < 4; ++i) QVERIFY(wheel(ruler, pos, {-30, 0}));
    QCOMPARE(viewport.startFrame(), 101);
    for (int i = 0; i < 4; ++i) QVERIFY(wheel(ruler, pos, {0, -30}));
    QCOMPARE(viewport.visibleFrameCount(), 13);
    QTest::mouseDClick(&slider, Qt::LeftButton, Qt::NoModifier, slider.rect().center());
    QCOMPARE(viewport.visibleFrameCount(), 5000);
    QCOMPARE(model.currentFrame(), 1430);
}

void TestFootageMarkers::reopenCheckMovie()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("check.atkproj"));
    const auto mediaPath = qEnvironmentVariable("ATK_LONG_TEST_MEDIA", video);
    project::Project empty;
    empty.addSource(std::make_shared<media::MediaSource>(mediaPath));
    empty.setActiveIndex(0);
    QVERIFY(project::ProjectSerializer::save(empty, path).ok);

    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow window(dir.filePath(QStringLiteral("check.ini")));
    window.resize(1280, 760);
    window.show();
    window.activateWindow();
    QVERIFY(window.openProjectFile(path));
    auto* playback = window.playbackController();
    auto* ruler = window.findChild<ui::TimelineWidget*>();
    auto* undo = window.findChild<QAction*>(QStringLiteral("draw.undo"));
    QVERIFY(ruler && ruler->model() && undo);
    const auto current = [&] { return playback->currentVideoFrame().frameIndex; };
    QTRY_COMPARE_WITH_TIMEOUT(current(), 0, 10000);
    QTRY_VERIFY(window.isActiveWindow());
    const auto* model = ruler->model();
    const int count = int(qMin<qint64>(300, model->frameCount() / 4));
    QVERIFY(count >= 3);
    const qint64 span = model->frameCount() / count;
    const auto id = window.project()->entries().first().id;
    // Use the same path as the player for the last insertion and Ctrl+S.
    for (int i = 1; i < count; ++i) {
        const FootageMarker cut{i * span, i == 1 ? 4 : 1, QStringLiteral("C%1").arg(i + 100)};
        QVERIFY(window.project()->changeFootageMarker(id, std::nullopt, cut));
    }
    ruler->setFocus();
    QTest::keyClick(ruler, Qt::Key_F);
    QCOMPARE(model->footageMarkers().items().size(), count);
    QVERIFY(undo->isEnabled() && window.project()->needsSavePrompt());
    QTest::keyClick(ruler, Qt::Key_S, Qt::ControlModifier);
    QTRY_VERIFY(!window.project()->isModified());
    QVERIFY(!window.project()->needsSavePrompt());
    QTest::keyClick(ruler, Qt::Key_Z, Qt::ControlModifier);
    QVERIFY(window.project()->needsSavePrompt());
    QTest::keyClick(ruler, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    QVERIFY(!window.project()->needsSavePrompt());

    QVERIFY(window.openProjectFile(path));
    QTRY_COMPARE_WITH_TIMEOUT(current(), 0, 10000);
    QCOMPARE(model->footageMarkers().items().size(), count);
    QVERIFY(!undo->isEnabled());
    QCOMPARE(model->footageMarkers().at(span)->number, 4);
    QCOMPARE(model->footageMarkers().at(span)->label, QStringLiteral("C101"));
    ruler->setFocus();
    QTest::keyClick(ruler, Qt::Key_Down);
    QTRY_COMPARE_WITH_TIMEOUT(current(), span, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(playback->waveform().isComplete(), 10000);
    QCoreApplication::processEvents();
    capture(*ruler, QStringLiteral("check-timeline"));
    const auto x = ruler->positionForFrame(span);
    QCOMPARE(ruler->footageMarkerAtPosition({x, ruler->footageLaneRect().center().y()}), span);
    for (int i = 0; i < 32 && model->viewport().visibleFrameCount() > span * 5; ++i)
        QVERIFY(wheel(*ruler, {ruler->positionForFrame(span), ruler->height() / 2}, {0, 120}));
    QCOMPARE(current(), span);
    QVERIFY(model->viewport().contains(span));
    QVERIFY(model->viewport().visibleFrameCount() <= span * 5);
    capture(*ruler, QStringLiteral("check-timeline-zoom"));
    QTest::keyClick(ruler, Qt::Key_Down);
    QTRY_COMPARE_WITH_TIMEOUT(current(), span * 2, 10000);
    QTest::keyClick(ruler, Qt::Key_Left);
    QTRY_COMPARE_WITH_TIMEOUT(current(), span * 2 - 1, 10000);
    QCOMPARE(model->footageMarkers().active(current())->frame, span);
    QVERIFY(!window.project()->needsSavePrompt());
}

void TestFootageMarkers::editsAndNavigation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(ui::theme::styleSheet(true));
    ui::MainWindow window(dir.filePath(QStringLiteral("markers.ini")));
    window.resize(1280, 760);
    window.show();
    window.activateWindow();
    auto* add = window.findChild<QAction*>(QStringLiteral("view.addFootageMarker"));
    auto* undo = window.findChild<QAction*>(QStringLiteral("draw.undo"));
    auto* redo = window.findChild<QAction*>(QStringLiteral("draw.redo"));
    QVERIFY(add && undo && redo);
    QVERIFY(!add->isEnabled() && !add->autoRepeat());
    window.openMediaFile(video);
    auto* playback = window.playbackController();
    auto* ruler = window.findChild<ui::TimelineWidget*>();
    QVERIFY(ruler && ruler->model());
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 0, 5000);
    QTRY_VERIFY(window.isActiveWindow());
    auto* model = ruler->model();
    const auto& markers = model->footageMarkers();
    const auto current = [&] { return playback->currentVideoFrame().frameIndex; };
    const auto notes = [&] { return window.project()->entries().first().annotations.frame(12).notes.size(); };
    const auto point = [&](qint64 frame) { return QPoint(ruler->positionForFrame(frame), ruler->footageLaneRect().center().y()); };
    const auto key = [&](Qt::Key k, Qt::KeyboardModifiers mods = {}) {
        ruler->setFocus();
        QTest::keyClick(ruler, k, mods);
    };
    const auto back = [&] { key(Qt::Key_Z, Qt::ControlModifier); };
    const auto forward = [&] { key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier); };
    QVERIFY(ruler->footageLaneRect().isEmpty());
    playback->seekFrame(12);
    QTRY_COMPARE(current(), 12);
    key(Qt::Key_F);
    QCOMPARE(markers.items().size(), 1);
    QVERIFY(markers.at(12));
    QCOMPARE(markers.at(12)->number, 1);
    QVERIFY(window.project()->needsSavePrompt());
    QVERIFY(undo->isEnabled() && !redo->isEnabled());
    QTRY_VERIFY(!ruler->footageLaneRect().isEmpty());
    QVERIFY(!ruler->footageLaneRect().intersects(ruler->scrubFrameLabelRect()));
    const auto addText = undo->text();

    auto* toggle = window.findChild<QToolButton*>(QStringLiteral("NotesToggleButton"));
    auto* composer = window.findChild<QPlainTextEdit*>(QStringLiteral("NotesComposer"));
    QVERIFY(toggle && composer);
    toggle->click();
    composer->setFocus();
    QTRY_VERIFY(composer->hasFocus());
    QTest::keyClicks(composer, "first");
    QTest::keyClick(composer, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(notes(), 1);
    QVERIFY(undo->text() != addText);
    toggle->click();
    QTRY_VERIFY(!composer->isVisible());
    QTest::mouseDClick(ruler, Qt::LeftButton, {}, point(12));
    auto editor = [&] { return window.findChild<ui::FootageMarkerDialog*>(); };
    QTRY_VERIFY(editor());
    auto* name = editor()->findChild<QLineEdit*>(QStringLiteral("FootageMarkerLabel"));
    auto* number = editor()->findChild<QDoubleSpinBox*>(QStringLiteral("QuickFootageNumber"));
    QVERIFY(name && number);
    name->setText(QStringLiteral("C101"));
    number->setValue(4);
    capture(*editor(), QStringLiteral("edit-marker"));
    editor()->accept();
    QTRY_VERIFY(!editor());
    window.activateWindow();
    QTRY_VERIFY(window.isActiveWindow());
    QCOMPARE(markers.at(12)->number, 4);
    QCOMPARE(markers.at(12)->label, QStringLiteral("C101"));
    key(Qt::Key_F);
    QCOMPARE(markers.at(12)->number, 4);
    back();
    QCOMPARE(markers.at(12)->number, 1);
    QCOMPARE(notes(), 1);
    back();
    QCOMPARE(notes(), 0);
    QVERIFY(markers.at(12));
    back();
    QVERIFY(markers.isEmpty() && ruler->footageLaneRect().isEmpty());
    QVERIFY(!undo->isEnabled() && redo->isEnabled());
    forward();
    forward();
    forward();
    QCOMPARE(markers.at(12)->number, 4);
    QCOMPARE(notes(), 1);

    for (int target : {60, 90}) {
        playback->seekFrame(target);
        QTRY_COMPARE(current(), target);
        key(Qt::Key_F);
    }
    QCOMPARE(markers.items().size(), 3);
    QCOMPARE(markers.at(60)->number, 1);
    QSignalSpy audio(playback, &playback::PlaybackController::requestStepSamples);
    QSignalSpy grains(playback, &playback::PlaybackController::requestScrubGrain);
    key(Qt::Key_Down);
    QCOMPARE(current(), 90);
    model->setViewportRange(80, 99);
    key(Qt::Key_Up);
    key(Qt::Key_Up);
    QTRY_COMPARE(current(), 12);
    QVERIFY(ruler->positionForFrame(12) >= 0);
    key(Qt::Key_Up);
    QCOMPARE(current(), 12);
    key(Qt::Key_Down);
    QTRY_COMPARE(current(), 60);
    // Normal seeks are clamped to the visible range. Bring the test
    // position into view, then jump to a marker outside it with Up.
    model->setViewportRange(70, 89);
    playback->seekFrame(78);
    QTRY_COMPARE(current(), 78);
    key(Qt::Key_Up);
    QTRY_COMPARE(current(), 60);
    QCOMPARE(audio.size(), 0);
    QCOMPARE(grains.size(), 0);
    model->fitViewport();
    // From the next cut, go five pictures back without waiting for the jump.
    key(Qt::Key_Down);
    key(Qt::Key_Left, Qt::ShiftModifier);
    QTRY_COMPARE(current(), 85);
    QCOMPARE(markers.active(current())->frame, 60);
    key(Qt::Key_Right, Qt::ShiftModifier);
    QTRY_COMPARE(current(), 90);
    QCOMPARE(markers.active(current())->frame, 90);
    QCOMPARE(markers.items().size(), 3);
    QTest::mouseClick(ruler, Qt::LeftButton, {}, point(12));
    QTRY_COMPARE(current(), 12);
    capture(window, QStringLiteral("player-markers"));
    capture(*ruler, QStringLiteral("marker-timeline"));

    const auto drag = [&](qint64 from, qint64 to, bool cancel = false) {
        QTest::mousePress(ruler, Qt::LeftButton, {}, point(from));
        QTest::mouseMove(ruler, point(to));
        if (cancel) key(Qt::Key_Escape);
        QTest::mouseRelease(ruler, Qt::LeftButton, {}, point(to));
    };
    drag(12, 60);
    drag(12, 18, true);
    QVERIFY(markers.at(12) && markers.at(60) && !markers.at(18));
    drag(12, 18);
    QVERIFY(!markers.at(12) && markers.at(18));
    QCOMPARE(markers.at(18)->label, QStringLiteral("C101"));
    back();
    QVERIFY(markers.at(12) && !markers.at(18));
    forward();
    QVERIFY(markers.at(18));
    QContextMenuEvent menu(QContextMenuEvent::Mouse, point(60), ruler->mapToGlobal(point(60)));
    QApplication::sendEvent(ruler, &menu);
    auto* remove = ruler->findChild<QAction*>(QStringLiteral("RemoveFootageMarker"));
    QVERIFY(remove);
    remove->trigger();
    QVERIFY(!markers.at(60));
    QCOMPARE(markers.active(60)->frame, 18);
    QTRY_VERIFY(!QApplication::activePopupWidget());
    window.activateWindow();
    QTRY_VERIFY(window.isActiveWindow());
    back();
    QVERIFY(markers.at(60));
    QVERIFY(redo->isEnabled());
    key(Qt::Key_F);
    QVERIFY(markers.at(12));
    QVERIFY(!redo->isEnabled());
}

void TestFootageMarkers::markDuringPlayback()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("play.ini"));
    ui::ApplicationSettings settings(path);
    auto options = settings.footageOverlay();
    options.oneBased = false;
    options.offset = 37;
    settings.setFootageOverlay(options);
    ui::MainWindow window(path);
    window.show();
    window.activateWindow();
    window.openMediaFile(video);
    auto* playback = window.playbackController();
    QTRY_COMPARE_WITH_TIMEOUT(playback->currentVideoFrame().frameIndex, 0, 5000);
    QTRY_VERIFY(window.isActiveWindow());
    playback->play();
    QTRY_VERIFY(playback->isPlaying() && window.viewerA()->displayedFrameIndex() > 0);
    const auto shown = window.viewerA()->displayedFrameIndex();
    QTest::keyClick(&window, Qt::Key_F);
    QVERIFY(playback->isPlaying());
    const auto& markers = window.project()->entries().first().footageMarkers;
    QVERIFY(markers.at(shown));
    QCOMPARE(markers.at(shown)->number, 0);
    QTRY_VERIFY(window.viewerA()->displayedFrameIndex() > shown);
    QKeyEvent repeat(QEvent::KeyPress, Qt::Key_F, {}, QStringLiteral("f"), true);
    QApplication::sendEvent(&window, &repeat);
    playback->pause();
    QCOMPARE(markers.items().size(), 1);
    QCOMPARE(settings.footageOverlay().offset, 37);
}

QTEST_MAIN(TestFootageMarkers)
#include "tst_footagemarkers.moc"
