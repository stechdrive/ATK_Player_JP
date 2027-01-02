#include "media/MediaDecoder.h"
#include "media/SequenceDecoder.h"
#include "playback/CompareSession.h"
#include "playback/CompareVideoLane.h"
#include "project/MediaRelink.h"
#include "project/ProjectSerializer.h"
#include "review/SequenceImport.h"
#include "timeline/ReviewSequence.h"
#include "timeline/TimelineModel.h"
#include "ui/EditReviewDialog.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/ReviewAudioButton.h"
#include "ui/PlaylistCardDelegate.h"
#include "ui/SequenceTakeDialog.h"
#include "ui/SourcesPanel.h"
#include "ui/TimelineWidget.h"
#include "ui/VideoFullscreenWindow.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>

using namespace atk;
using namespace Qt::StringLiterals;

namespace {

const auto movie = QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_fixture_48f.mp4");
const auto guide = QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_external_32k.wav");
constexpr media::FrameRate fps{24, 1};
const QByteArray edit = R"(TITLE: CUTS
FCM: NON-DROP FRAME
001 AB-02_007_T1_F048.MOV V C 00:00:00:08 00:00:00:16 01:00:00:10 01:00:00:18
002 AB-02_007_T1_F048.MOV V C 00:00:00:20 00:00:01:04 01:00:00:18 01:00:01:02
003 AB-02_008_T1_F048.MOV V C 00:00:00:08 00:00:00:12 01:00:01:02 01:00:01:06
004 AB-02_008_T1_F048.MOV V C 00:00:00:08 00:00:00:20 01:00:01:06 01:00:01:18
005 AB-02_007_T1_F048.MOV V C 00:00:01:06 00:00:01:12 01:00:01:18 01:00:02:00
)";

QString write(const QString& name, const QByteArray& bytes)
{
    QFile file(name);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return {};
    return name;
}

timeline::ReviewSequence sequence(const QTemporaryDir& dir, const QByteArray& contents = edit)
{
    timeline::ReviewSequence s;
    s.edls = {write(dir.filePath(u"main_V1.edl"_s), contents)};
    s.name = u"Main"_s;
    s.build(timeline::EditReview::read(s.edls, fps));
    s.active = true;
    return s;
}

timeline::SequenceTake take(const QString& name, qint64 frames = 48)
{
    timeline::SequenceTake t;
    t.id = QUuid::createUuid();
    t.name = name;
    t.frames = frames;
    t.rate = fps;
    return t;
}

review::SequenceImport scan(const project::Project& p, const QStringList& paths)
{
    QVector<review::SequenceFile> files;
    for (const auto& e : p.entries())
        if (!e.reviewOffline) files.append({e.id, e.source->filePath(), e.source->metadata().fileIdentity});
    return review::scanSequenceRoll(*p.sequence(), files, paths, false, [] { return false; }, [](int, int) {});
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
using DragPoint = QPointF;
#else
using DragPoint = QPoint;
#endif

bool dropFiles(QWidget& target, const QStringList& files, Qt::DropActions actions = Qt::CopyAction)
{
    QMimeData mime;
    QList<QUrl> urls;
    for (const auto& file : files) urls.append(QUrl::fromLocalFile(file));
    mime.setUrls(urls);
    const DragPoint pos = target.rect().center();
    QDragEnterEvent enter(pos, actions, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&target, &enter);
    if (!enter.isAccepted()) return false;
    QDragMoveEvent move(pos, actions, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&target, &move);
    if (!move.isAccepted()) return false;
    QDropEvent event(pos, actions, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&target, &event);
    return event.isAccepted() && event.dropAction() == Qt::CopyAction;
}

} // namespace

class TestReviewSequence : public QObject {
    Q_OBJECT
private slots:
    void rollPolicy();
    void trimAndRepeat();
    void collisionsAndOverwrites();
    void reopenAndRelink();
    void referenceRateAndTitles();
    void referenceCoverage();
    void referenceDialog();
    void cardsAndTransitions();
    void layeredReplacement();
    void audioTiming();
    void saveAndRestore();
    void dropProject();
    void playlistDestinations();
    void groupedRollsAndReturn();
    void playlistUsesSequenceMix();
    void audioNamesStayDistinct();
    void editDropPreview();
    void cutNavigation();
    void playerRoundTrip_data();
    void playerRoundTrip();
};

void TestReviewSequence::rollPolicy()
{
    QTemporaryDir dir;
    auto s = sequence(dir);
    QCOMPARE(s.length(), 38);
    QCOMPARE(s.visibleCuts, QVector<int>({0, 1, 2}));
    QCOMPARE(s.cutAt(16), 1);
    const auto a = take(u"AB-02_007_T1_F048.mov"_s);
    const auto b = take(u"AB-02_008_T1_F048.mov"_s);
    const auto higher = take(u"AB-02_007_T10_F048.mov"_s);
    const auto lower = take(u"AB-02_007_T2_F048.mov"_s);
    auto result = s.addRoll({a, b});
    QCOMPARE(result.added, 3);
    QCOMPARE(s.assignedCount(), 3);
    QCOMPARE(s.cuts[2].source, a.id);
    QCOMPARE(s.cuts[2].path.sourceAt(0), 30);
    QVERIFY(s.assign(2, a.id, s.cuts[2].path, true));
    result = s.addRoll({higher, lower});
    QCOMPARE(result.changed, 1);
    QCOMPARE(result.kept, 1);
    QCOMPARE(result.reasons.value(2), u"Locked take"_s);
    QCOMPARE(s.cuts[0].previous, a.id);
    QCOMPARE(s.cuts[0].source, higher.id);
    QCOMPARE(s.cuts[2].source, a.id);
    QCOMPARE(s.adjacent(1, -1, true), 0);
    QCOMPARE(s.adjacent(1, 0, true), -1);
    QCOMPARE(s.adjacent(-1, 16, false), 0);
    QCOMPARE(s.adjacent(1, 16, false), 2);
    QCOMPARE(s.addRoll({take(u"AB-02_007_T9.mov"_s)}).changed, 0);
    QCOMPARE(s.addRoll({take(u"AB-02_007_T11_F012.mov"_s, 12)}).check, QVector<int>{0});
    QCOMPARE(s.addRoll({take(u"AB-02_007_S12_F048.mov"_s)}).check, QVector<int>{0});
    result = s.addRoll({take(u"AB-02_007_T12_F048.mov"_s), take(u"AB-02_007_T12_F048.mp4"_s)});
    QCOMPARE(result.check, QVector<int>{0});
    QVERIFY(result.reasons.value(0).contains(u"Same take number"_s));
    QCOMPARE(s.cuts[0].source, higher.id);
    QVERIFY(s.cuts[0].check);
    QVERIFY(!s.assign(0, b.id, s.cuts[0].path, false));
    s.forget({higher.id});
    QVERIFY(s.cuts[0].source.isNull());
    QVERIFY(s.cuts[0].path.spans.isEmpty());
    QCOMPARE(s.cuts[2].source, a.id);
}

void TestReviewSequence::trimAndRepeat()
{
    QTemporaryDir dir;
    auto s = sequence(dir);
    const auto a = take(u"AB-02_007_T3_F048.mov"_s);
    const auto b = take(u"AB-02_008_T2_F048.mov"_s);
    s.addRoll({a, b});
    QCOMPARE(s.cuts[0].path.sourceAt(8), 16);
    const auto skipped = s.match(0, a.id);
    QCOMPARE(skipped.occurrence()->skipped, 4);
    const auto original = skipped.occurrence()->original;
    QVERIFY(s.assign(0, a.id, original, false));
    QCOMPARE(s.cuts[0].path.sourceAt(7), 15);
    QCOMPARE(s.cuts[0].path.sourceAt(8), 20);
    const auto repeated = s.match(1, b.id);
    QVERIFY(repeated.occurrence()->repeated);
    QVERIFY(s.assign(1, b.id, repeated.occurrence()->original, false));
    QCOMPARE(s.cuts[1].path.sourceAt(0), 8);
    QCOMPARE(s.cuts[1].path.sourceAt(4), 8);
    QCOMPARE(s.cuts[1].path.offsetOf(8, 4), 4);
    s.position = 16; // C008. Both occurrences of C007 are plausible.
    const auto ambiguous = s.playlistMatch(a.id, a.metadata());
    QCOMPARE(ambiguous.occurrence, -1);
    QCOMPARE(ambiguous.paths.size(), 2);
    QCOMPARE(ambiguous.paths.value(0), original);
    QCOMPARE(s.playlistMatch(b.id, b.metadata()).paths.value(0), repeated.occurrence()->original);
    s.position = 32;
    QCOMPARE(s.playlistMatch(a.id, a.metadata()).occurrence, 1);
    QVERIFY(s.playlistMatch({}, take(u"AB-03_007_T1_F048.mov"_s).metadata()).paths.isEmpty());
    // A complete new take already contains the cut. Do not remove four
    // frames a second time or change the following record IN.
    const auto compact = take(u"AB-02_007_T4_F024.mov"_s, 24);
    s.addRoll({compact});
    QCOMPARE(s.cuts[0].path.sourceAt(8), 16);
    QCOMPARE(s.cuts[0].path.length(), 16);
    QCOMPARE(s.cuts[1].firstVisible, 16);
}

void TestReviewSequence::collisionsAndOverwrites()
{
    QTemporaryDir dir;
    project::Project p;
    p.setSequence(sequence(dir));
    for (auto name : {u"r1"_s, u"r2"_s, u"r3"_s}) QVERIFY(QDir(dir.path()).mkdir(name));
    const auto a = dir.filePath(u"r1/AB-02_007_T1_F048.mp4"_s);
    const auto b = dir.filePath(u"r2/AB-02_007_T1_F048.mp4"_s);
    QVERIFY(QFile::copy(movie, a));
    QVERIFY(QFile::copy(movie, b));
    QVERIFY(QFile::copy(movie, dir.filePath(u"r1/AB-03_007_T9_F048.mp4"_s)));
    QVERIFY(!write(dir.filePath(u"r1/AB-02_008_T1_F048.mp4"_s), "broken").isEmpty());
    QVERIFY(!write(dir.filePath(u"r1/delivery.pdf"_s), "paper").isEmpty());
    auto roll = scan(p, {dir.filePath(u"r1"_s)});
    QCOMPARE(roll.files.size(), 1);
    QCOMPARE(roll.unmatched.size(), 1);
    QCOMPARE(roll.unreadable.size(), 1);
    QCOMPARE(p.applySequenceRoll(roll).added, 2);
    const auto old = p.entries().first().id;
    QCOMPARE(p.activeIndex(), -1);
    QCOMPARE(p.entries().first().playlistFolder, dir.filePath(u"r1"_s));
    QVERIFY(p.entries().first().category.isEmpty() && p.categories().isEmpty());
    QCOMPARE(scan(p, {a, b}).duplicates.size(), 2);
    const auto stamp = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::Append) && file.write("other") == 5;
    };
    QVERIFY(stamp(b));
    roll = scan(p, {b});
    QCOMPARE(roll.files.size(), 1);
    QCOMPARE(p.applySequenceRoll(roll).check, QVector<int>({0, 2}));
    QCOMPARE(p.entries().size(), 2);
    QCOMPARE(p.sequence()->cuts.first().source, old);
    QCOMPARE(scan(p, {b}).duplicates.size(), 1);
    QVERIFY(stamp(a));
    QVERIFY(stamp(a));
    roll = scan(p, {a});
    QVERIFY(roll.overwritten.contains(old));
    p.applySequenceRoll(roll);
    QCOMPARE(p.entries().size(), 3);
    QVERIFY(!p.entries().first().canOpen());
    QVERIFY(p.entries().first().reviewOffline);
    QCOMPARE(p.sequence()->cuts.first().source, old);
    const auto fresh = p.entries().last().id;
    QVERIFY(p.sequence()->assign(0, fresh, p.sequence()->match(0, fresh).choices.first().path, true));
    QCOMPARE(p.sequence()->cuts.first().source, fresh);
    QCOMPARE(p.sequence()->cuts.first().previous, old);
}

void TestReviewSequence::reopenAndRelink()
{
    QTemporaryDir dir;
    project::Project p;
    p.setSequence(sequence(dir));
    const auto original = dir.filePath(u"AB-02_007_T1_F048.mp4"_s);
    const auto other = dir.filePath(u"copy.mp4"_s);
    const auto filename = dir.filePath(u"work.atkproj"_s);
    QVERIFY(QFile::copy(movie, original));
    QVERIFY(QFile::copy(movie, other));
    p.applySequenceRoll(scan(p, {original}));
    const auto id = p.entries().first().id;
    const auto before = p.sequence()->takes.value(id).stamp;
    QVERIFY(!before.fingerprint.isEmpty());
    QVERIFY(project::ProjectSerializer::save(p, filename).ok);
    QFile changed(original);
    QVERIFY(changed.open(QIODevice::Append));
    QVERIFY(changed.write("different") > 0);
    changed.close();

    project::Project reopened;
    QVERIFY(project::ProjectSerializer::load(reopened, filename).ok);
    QVERIFY(reopened.entries().first().reviewOffline);
    QVERIFY(!reopened.entries().first().canOpen());
    QCOMPARE(reopened.sequence()->cuts.first().source, id);
    auto targets = project::planRelink(reopened.entries(), 0, other, {});
    QCOMPARE(targets.size(), 1);
    auto& replacement = targets.first().metadata;
    media::MediaDecoder decoder;
    QString error;
    QVERIFY(decoder.open(other, &error));
    replacement = decoder.metadata();
    replacement.movieStamp = media::MovieStamp::read(QFileInfo(other), true);
    replacement.movieStamp.fingerprint = "wrong";
    QVERIFY(reopened.recoverMissingMedia(targets).isEmpty());
    QVERIFY(!reopened.entries().first().canOpen());
    replacement.movieStamp.fingerprint = before.fingerprint;
    QCOMPARE(reopened.recoverMissingMedia(targets), QSet<QUuid>{id});
    QCOMPARE(reopened.entries().first().source->filePath(), other);
    QVERIFY(reopened.entries().first().canOpen());
    QVERIFY(reopened.playingSequence());
    QCOMPARE(reopened.sequence()->cuts.first().source, id);
    QCOMPARE(reopened.sequence()->takes.value(id).stamp.modified, replacement.movieStamp.modified);
    QVERIFY(project::ProjectSerializer::save(reopened, filename).ok);
    QVERIFY(project::ProjectSerializer::load(p, filename).ok);
    QVERIFY(p.entries().first().canOpen());
    const auto drop = scan(p, {original});
    QCOMPARE(p.applySequenceRoll(drop).check, QVector<int>({0, 2}));
    QCOMPARE(p.entries().size(), 2);
    QCOMPARE(p.sequence()->cuts.first().source, id);
}

void TestReviewSequence::referenceRateAndTitles()
{
    const auto variable = media::MediaDecoder::probeReferenceMovie(
        QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_variable_12f.mkv"));
    QVERIFY(variable.hasVideo);
    QVERIFY(variable.variableTimingHint);
    QVERIFY(!timeline::ReviewSequence::acceptsReference(variable, variable.frameRate));
    auto info = take(u"Reference"_s, 37163).metadata();
    info.frameRate = {2997, 125};
    const media::FrameRate broadcast{24000, 1001};
    QVERIFY(timeline::ReviewSequence::acceptsReference(info, broadcast));
    info.frameCount = 1000000;
    QVERIFY(!timeline::ReviewSequence::acceptsReference(info, broadcast));
    info.frameRate = fps;
    QVERIFY(!timeline::ReviewSequence::acceptsReference(info, broadcast));
    info.variableTimingHint = true;
    QVERIFY(!timeline::ReviewSequence::acceptsReference(info, fps));
    info.variableTimingHint = false;
    info.hasVideo = false;
    QVERIFY(!timeline::ReviewSequence::acceptsReference(info, fps));

    QTemporaryDir dir;
    auto src = std::make_shared<media::SequenceSource>();
    src->size = {160, 90};
    auto& s = src->edit;
    s = sequence(dir);
    auto events = s.index.events();
    auto title = events.first();
    title.track = 2;
    title.clip = u"Caption"_s;
    title.title = true;
    events.append(title);
    QVERIFY(s.build(timeline::EditReview::fromEvents(events, fps)));
    s.reference = movie;
    s.referenceStart = s.first;
    media::MediaDecoder decoder;
    media::VideoFrame f;
    QString error;
    QVERIFY(decoder.openSequence(src, &error));
    QVERIFY(decoder.frameAtIndex(2, f, &error));
    QCOMPARE(f.sequenceDisplay, media::SequenceDisplay::Reference);
    QCOMPARE(f.sequenceFrame, 2);
    decoder.close();
    const auto a = take(u"AB-02_007_T1_F048.mp4"_s);
    s.addRoll({a});
    src->clips.insert(a.id, {movie, {}});
    QVERIFY(decoder.openSequence(src, &error));
    QVERIFY(decoder.frameAtIndex(2, f, &error));
    QCOMPARE(f.sequenceSource, a.id);
    QCOMPARE(f.sequenceFrame, 10);
}

void TestReviewSequence::referenceCoverage()
{
    QTemporaryDir dir;
    auto s = sequence(dir, R"(TITLE: PROGRAM
001 CB.TGA V C 00:00:00:00 00:00:00:12 00:59:59:12 01:00:00:00
002 AB-02_007_T1.MOV V C 00:00:00:08 00:00:01:08 01:00:00:00 01:00:01:00
003 AB-02_008_T1.MOV V C 00:00:00:08 00:00:00:20 01:00:01:00 01:00:01:12
004 WHITE.PSD V D 004 00:00:00:00 00:00:00:12 01:00:01:12 01:00:02:00
005 TEIKYO.TIF V C 00:00:00:00 00:00:01:00 01:00:02:00 01:00:03:00
)");
    s.edls << write(dir.filePath(u"main_V2.edl"_s), R"(TITLE: INSERT
001 AB-02_009_T1.MOV V C 00:00:00:08 00:00:00:16 01:00:00:08 01:00:00:16
)");
    QVERIFY(s.build(timeline::EditReview::read(s.edls, fps)));
    constexpr qint64 start = 86400;
    QCOMPARE(s.visibleCuts.size(), 3);
    const auto complete = s.referenceCoverage(start, 40);
    QVERIFY(complete.overlaps);
    QVERIFY(complete.gaps.isEmpty());
    // A fade to white uses four frames of the previous picture, not the
    // rest of the white still. The end of the reference is exclusive.
    const auto shortTail = s.referenceCoverage(start, 39);
    QCOMPARE(shortTail.affected, 1);
    QCOMPARE(shortTail.gaps.size(), 1);
    QCOMPARE(shortTail.gaps.first().in, start + 39);
    QCOMPARE(shortTail.gaps.first().out, start + 40);
    QVERIFY(!s.referenceCoverage(start + 40, 12).overlaps);
    QVERIFY(!s.referenceCoverage(start - 12, 12).overlaps);
    QVERIFY(s.referenceCoverage(start - 12, 13).overlaps);
    const auto insert = s.referenceCoverage(start + 8, 8);
    QCOMPARE(insert.affected, 2);
    QCOMPARE(insert.gaps.size(), 3);
    QCOMPARE(insert.gaps[0].cut, insert.gaps[1].cut);
    QCOMPARE(insert.gaps[0].out, start + 8);
    QCOMPARE(insert.gaps[1].in, start + 16);
    QCOMPARE(s.cuts[insert.gaps[2].cut].label(), u"C008"_s);
}

void TestReviewSequence::referenceDialog()
{
    QTemporaryDir dir;
    auto s = sequence(dir);
    ui::Language language;
    QVERIFY(language.install(u"ja"_s));
    ui::EditReviewDialog dialog({s.edls, guide, fps, u"01:00:00:00"_s}, nullptr, true);
    dialog.show();
    auto* tc = dialog.findChild<QLineEdit*>(u"SequenceReferenceTC"_s);
    auto* status = dialog.findChild<QLabel*>(u"SequenceReferenceStatus"_s);
    auto* details = dialog.findChild<QPushButton*>(u"SequenceReferenceDetails"_s);
    auto* apply = dialog.findChild<QPushButton*>(u"EditApply"_s);
    auto* silent = dialog.findChild<QCheckBox*>(u"SequenceSilent"_s);
    auto* rate = dialog.findChild<QComboBox*>(u"EditRate"_s);
    QVERIFY(tc && status && details && apply && silent && rate);
    QCOMPARE(tc->accessibleName(), u"通し映像の開始TC"_s);
    QTRY_VERIFY(apply->isEnabled());
    QVERIFY(!tc->isEnabled() && status->text().isEmpty());
    dialog.setReference(movie); // arbitrary file name, no embedded TC
    QVERIFY(!apply->isEnabled());
    QTRY_VERIFY(apply->isEnabled());
    QCOMPARE(dialog.referenceStart(), 86400);
    QCOMPARE(dialog.referencePath(), movie);
    const auto* file = dialog.findChild<QLineEdit*>(u"SequenceReference"_s);
    QVERIFY(file && file->text() == QFileInfo(movie).fileName() && file->toolTip() == movie);
    QVERIFY(status->text().contains(u"埋め込みTC"_s));
    QVERIFY(!details->isVisible());
    silent->setChecked(true);
    QCOMPARE(dialog.referenceStart(), s.first);
    silent->setChecked(false);
    tc->setText(u"00:59:59:23"_s);
    QVERIFY(apply->isEnabled() && details->isVisible());
    QVERIFY(status->text().contains(u"1カットが"_s));
    details->click();
    auto* list = dialog.findChild<QPlainTextEdit*>();
    QVERIFY(list && list->isReadOnly());
    QVERIFY(list->toPlainText().contains(u"C007"_s));
    QVERIFY(list->toPlainText().contains(u"01:00:01:23 ～ 01:00:02:00"_s));
    QVERIFY(list->toPlainText().contains(u"1コマ"_s));
    list->window()->close();
    tc->setText(u"01:00:02:00"_s);
    QVERIFY(!apply->isEnabled() && status->text().contains(u"重なりません"_s));
    tc->setText(u"01:00:00:24"_s);
    QVERIFY(!apply->isEnabled() && !details->isVisible());
    tc->setText(u"01:00:00:00"_s);
    QVERIFY(apply->isEnabled() && !details->isVisible());
    rate->setCurrentIndex(rate->findData(QVariant::fromValue(media::FrameRate{25, 1})));
    QTRY_VERIFY(status->text().contains(u"固定fps"_s));
    QVERIFY(!apply->isEnabled());
    dialog.setReference(guide); // audio only
    QTRY_VERIFY(status->text().contains(u"開けません"_s));
    QVERIFY(!apply->isEnabled());
    dialog.setReference(dir.filePath(u"missing.mov"_s));
    dialog.setReference({});
    QTRY_VERIFY(apply->isEnabled());
    QVERIFY(status->text().isEmpty() && !details->isVisible() && !tc->isEnabled());
}

void TestReviewSequence::cardsAndTransitions()
{
    QTemporaryDir dir;
    auto src = std::make_shared<media::SequenceSource>();
    src->size = {160, 90};
    auto& s = src->edit;
    s = sequence(dir, R"(TITLE: EFFECTS
FCM: NON-DROP FRAME
001 BLACK0.PSD V C 00:00:00:00 00:00:00:04 01:00:00:00 01:00:00:04
002 WHITE100.PSD V D 004 00:00:00:00 00:00:00:04 01:00:00:04 01:00:00:08
003 BLACK0.PSD V W001 004 00:00:00:00 00:00:00:04 01:00:00:08 01:00:00:12
004 WHITE100.PSD V WR001 004 00:00:00:00 00:00:00:04 01:00:00:12 01:00:00:16
005 BLACK0.PSD V W999 004 00:00:00:00 00:00:00:04 01:00:00:16 01:00:00:20
006 AB-02_007_T1_F048.MOV V C 00:00:00:08 00:00:00:16 01:00:00:20 01:00:01:04
)");
    QCOMPARE(s.length(), 28);
    QCOMPARE(s.position, 20);
    media::MediaDecoder decoder;
    media::VideoFrame f;
    QString error;
    QVERIFY(decoder.openSequence(src, &error));
    QVERIFY(!decoder.metadata().hasAudio);
    QVERIFY(decoder.frameAtIndex(0, f, &error));
    QCOMPARE(f.image.pixelColor(0, 0), QColor(Qt::black));
    QVERIFY(decoder.frameAtIndex(5, f, &error));
    QVERIFY(qAbs(f.image.pixelColor(0, 0).red() - 127) <= 1);
    QVERIFY(decoder.frameAtIndex(7, f, &error));
    QCOMPARE(f.image.pixelColor(0, 0), QColor(Qt::white));
    for (const int offset : {9, 13}) {
        QVERIFY(decoder.frameAtIndex(offset, f, &error));
        QCOMPARE(f.image.pixelColor(10, 20), QColor(Qt::black));
        QCOMPARE(f.image.pixelColor(150, 20), QColor(Qt::white));
    }
    QVERIFY(decoder.frameAtIndex(16, f, &error));
    QCOMPARE(f.sequenceDisplay, media::SequenceDisplay::Offline);
    QVERIFY(decoder.frameAtIndex(20, f, &error));
    QCOMPARE(f.sequenceDisplay, media::SequenceDisplay::Offline);
    const auto empty = f.image;
    decoder.close();
    const auto a = take(u"AB-02_007_T1_F048.mp4"_s);
    QCOMPARE(s.addRoll({a}).added, 1);
    QVERIFY(decoder.openSequence(src, &error));
    QVERIFY(decoder.frameAtIndex(20, f, &error));
    QCOMPARE(f.sequenceDisplay, media::SequenceDisplay::Offline);
    QVERIFY(f.image != empty);
    decoder.close();
    s.reference = movie;
    s.referenceStart = s.first + 8;
    QVERIFY(decoder.openSequence(src, &error));
    QVERIFY(decoder.frameAtIndex(20, f, &error));
    QCOMPARE(f.sequenceDisplay, media::SequenceDisplay::Reference);
    QCOMPARE(f.sequenceFrame, 12);
    QVERIFY(decoder.frameAtIndex(16, f, &error));
    QCOMPARE(f.sequenceDisplay, media::SequenceDisplay::Reference);
    decoder.close();
    src->clips.insert(a.id, {movie, {}});
    QVERIFY(decoder.openSequence(src, &error));
    QVERIFY(decoder.frameAtIndex(20, f, &error));
    QCOMPARE(f.sequenceDisplay, media::SequenceDisplay::Take);
    QCOMPARE(f.sequenceFrame, 8);
    QCOMPARE(f.sequenceSource, a.id);
}

void TestReviewSequence::layeredReplacement()
{
    QTemporaryDir dir;
    auto src = std::make_shared<media::SequenceSource>();
    auto& s = src->edit;
    s = sequence(dir, R"(TITLE: LOWER
001 WHITE100.PSD V C 00:00:00:00 00:00:00:04 01:00:00:00 01:00:00:04
002 AB-01_017_T1.MOV V D 004 00:00:00:08 00:00:00:16 01:00:00:04 01:00:00:12
003 AB-01_017_T1.MOV V C 00:00:00:16 00:00:02:00 01:00:00:12 01:00:01:20
)");
    s.edls << write(dir.filePath(u"main_V2.edl"_s), R"(TITLE: UPPER
001 AB-02_007_T1.MOV V C 00:00:00:08 00:00:01:00 01:00:00:04 01:00:00:20
)");
    QVERIFY(s.build(timeline::EditReview::read(s.edls, fps)));
    QCOMPARE(s.visibleCuts, QVector<int>({1, 0}));
    {
        media::MediaDecoder blank;
        media::VideoFrame f;
        QString error;
        QVERIFY(blank.openSequence(src, &error));
        QVERIFY(blank.frameAtIndex(4, f, &error));
        QCOMPARE(f.sequenceDisplay, media::SequenceDisplay::Offline);
        const auto card = f.image;
        QVERIFY(blank.frameAtIndex(8, f, &error));
        QCOMPARE(f.image, card);
    }
    QCOMPARE(s.cuts.at(0).firstVisible, 20);
    QCOMPARE(s.cutAt(19), 1);
    QCOMPARE(s.cutAt(20), 0);
    const auto a = take(u"AB-02_007_T1_F048.mp4"_s);
    QCOMPARE(s.addRoll({a}).added, 1);
    const auto choice = s.match(1, a.id).choices.last();
    QCOMPARE(choice.kind, timeline::EditChoice::Underlying);
    QVERIFY(s.assign(1, a.id, choice.path, false));
    QCOMPARE(s.visibleCuts, QVector<int>{1});
    const auto coverage = s.referenceCoverage(s.first + 4, 16);
    QCOMPARE(coverage.affected, 1);
    QCOMPARE(coverage.gaps.first().cut, 1);
    QCOMPARE(coverage.gaps.first().out, s.first + 44);
    QCOMPARE(s.cutAt(43), 1);
    QCOMPARE(s.adjacent(1, 4, false), -1);
    {
        // The saved trim consumes the lower shot. Changing only the audio
        // setup keeps that trim and the independent reference clock.
        auto saved = s;
        saved.reference = movie;
        saved.referenceStart = s.first + 20 - 48;
        saved.mix = guide;
        saved.mixStart = s.first;
        ui::EditReviewDialog dialog(ui::EditReviewProfile::fromSequence(saved), nullptr, true, &saved);
        dialog.show();
        auto audio = dialog.profile();
        audio.guide = dir.filePath(u"Audio 02.wav"_s);
        QVERIFY(QFile::copy(guide, audio.guide));
        audio.startTC = u"00:59:59:20"_s;
        audio.offset48k = 480;
        dialog.loadFile(write(dir.filePath(u"audio.atkmix"_s), audio.serialize()));
        auto* apply = dialog.findChild<QPushButton*>(u"EditApply"_s);
        auto* details = dialog.findChild<QPushButton*>(u"SequenceReferenceDetails"_s);
        auto* slate = dialog.findChild<QSpinBox*>(u"EditLeader"_s);
        QVERIFY(apply && details && slate);
        QTRY_VERIFY(apply->isEnabled());
        QCOMPARE(dialog.profile().guide, audio.guide);
        QCOMPARE(dialog.profile().startTC, audio.startTC);
        QCOMPARE(dialog.profile().offset48k, audio.offset48k);
        QCOMPARE(dialog.referenceStart(), saved.referenceStart);
        QCOMPARE(dialog.referencePath(), saved.reference);
        const auto missing = [&] {
            details->click();
            auto* list = dialog.findChild<QPlainTextEdit*>();
            if (!list) return QString{};
            const auto text = list->toPlainText();
            list->window()->close();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            return text;
        };
        QVERIFY(missing().contains(u"C007"_s));
        slate->setValue(saved.board + 1);
        QVERIFY(missing().contains(u"C017"_s));
    }
    src->clips.insert(a.id, {movie, {}});
    src->size = {160, 90};
    media::MediaDecoder decoder;
    media::VideoFrame f;
    QString error;
    QVERIFY(decoder.openSequence(src, &error));
    QVERIFY(decoder.frameAtIndex(4, f, &error));
    QCOMPARE(f.sequenceSource, a.id);
    QVERIFY(f.image.pixelColor(10, 10).red() >= 190);
    QVERIFY(decoder.frameAtIndex(43, f, &error));
    QCOMPARE(f.sequenceFrame, 47);
    decoder.close();
    s.forget({a.id});
    QCOMPARE(s.visibleCuts, QVector<int>({1, 0}));
}

void TestReviewSequence::audioTiming()
{
    QTemporaryDir dir;
    auto src = std::make_shared<media::SequenceSource>();
    src->size = {160, 90};
    auto& s = src->edit;
    s = sequence(dir);
    s.mix = guide;
    s.mixStart = s.first + 4;
    media::MediaDecoder decoder;
    QString error;
    media::VideoFrame frame;
    QVERIFY(decoder.openSequence(src, &error));
    QVERIFY(decoder.metadata().hasAudio);
    QCOMPARE(decoder.metadata().sequenceMixOffsetUs, -166667);
    QVERIFY(decoder.configureAudioOutput({48000, 2, 2}, &error));
    QVERIFY(decoder.prepareAudioPlayback(0, frame, &error));
    media::AudioChunk chunk;
    QByteArray pcm;
    while (decoder.nextAudioChunk(chunk, &error) == media::DecodeStatus::Ok) {
        QVERIFY(!chunk.pcm.isEmpty());
        QCOMPARE(chunk.ptsUs, qRound64((pcm.size() / 4) * 1000000.0 / 48000));
        pcm += chunk.pcm;
    }
    QCOMPARE(pcm.size(), s.length() * 2000 * 4);
    QCOMPARE(pcm.first(8000 * 4), QByteArray(8000 * 4, char(0)));
    QVERIFY(pcm.sliced(8000 * 4) != QByteArray(pcm.size() - 8000 * 4, char(0)));
    QVERIFY(decoder.prepareAudioPlayback(11, frame, &error));
    QCOMPARE(decoder.nextAudioChunk(chunk, &error), media::DecodeStatus::Ok);
    QCOMPARE(chunk.pcm, pcm.mid(11 * 2000 * 4, chunk.pcm.size()));
    QCOMPARE(frame.frameIndex, 11);
    QCOMPARE(decoder.nextVideoFrame(frame, &error), media::DecodeStatus::Ok);
    QCOMPARE(frame.frameIndex, 12);
}

void TestReviewSequence::saveAndRestore()
{
    QTemporaryDir dir;
    project::Project p;
    p.setSequence(sequence(dir, edit + "008 MIX.WAV AA C 00:00:00:00 00:00:03:00 01:00:00:00 01:00:03:00\n"));
    QVERIFY(p.sequence()->index.audio().has_value());
    QVERIFY(p.needsSavePrompt());
    const auto filename = dir.filePath(u"sequence.atkproj"_s);
    QVERIFY(project::ProjectSerializer::save(p, filename).ok);
    project::Project empty;
    QVERIFY(project::ProjectSerializer::load(empty, filename).ok);
    QVERIFY(empty.playingSequence() && empty.entries().isEmpty());
    const auto a = dir.filePath(u"AB-02_007_T1_F048.mp4"_s);
    const auto b = dir.filePath(u"AB-02_007_T2_F048.mp4"_s);
    QVERIFY(QFile::copy(movie, a));
    QVERIFY(QFile::copy(movie, b));
    p.applySequenceRoll(scan(p, {a}));
    p.applySequenceRoll(scan(p, {b}));
    auto& s = *p.sequence();
    s.position = 12;
    s.range = {3, 14, true};
    timeline::Bookmark point;
    point.frame = point.endFrame = 9;
    point.id = 1;
    point.name = u"Act 1"_s;
    s.bookmarks.append(point);
    s.otherAudio.insert(dir.filePath(u"effects.wav"_s), {86405, -500});
    s.offset48k = -25;
    s.mixStart = 86400;
    s.mix = guide;
    s.reference = a;
    s.referenceStart = 86410;
    const auto id = s.cuts.at(0).source;
    const auto path = s.match(0, id).occurrence()->original;
    QVERIFY(s.assign(0, id, path, true));
    QVERIFY(project::ProjectSerializer::save(p, filename).ok);
    QVERIFY(QFile::remove(s.edls.first()));
    QVERIFY(QFile::remove(b));
    project::Project reopened;
    const auto loaded = project::ProjectSerializer::load(reopened, filename);
    QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
    QVERIFY(reopened.playingSequence());
    QVERIFY(!reopened.needsSavePrompt());
    QCOMPARE(reopened.activeIndex(), -1);
    auto& r = *reopened.sequence();
    QCOMPARE(r.index.events(), s.index.events());
    QCOMPARE(r.cuts[0].source, id);
    QVERIFY(r.cuts[0].locked);
    QCOMPARE(r.cuts[0].path, path);
    QCOMPARE(r.cuts[0].previous, p.entries().first().id);
    QCOMPARE(r.position, s.position);
    QCOMPARE(r.range, s.range);
    QCOMPARE(r.bookmarks, s.bookmarks);
    QCOMPARE(r.mixStart, s.mixStart);
    QCOMPARE(r.offset48k, s.offset48k);
    QCOMPARE(r.otherAudio, s.otherAudio);
    QCOMPARE(r.index.audio(), s.index.audio());
    QCOMPARE(r.reference, s.reference);
    QCOMPARE(r.referenceStart, s.referenceStart);
    QCOMPARE(r.takes.value(id).stamp.fingerprint, s.takes.value(id).stamp.fingerprint);
    QVERIFY(reopened.entries().at(reopened.indexForId(id)).isMissing());
    reopened.moveSource(1, 0);
    QCOMPARE(r.cuts[0].source, reopened.entries().first().id);
    reopened.setModified(false);
    reopened.markSequenceModified();
    QVERIFY(reopened.needsSavePrompt());
    // Reject a dangling take id without partially replacing the live project.
    QFile file(filename);
    QVERIFY(file.open(QIODevice::ReadOnly));
    auto root = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    QCOMPARE(root[u"version"_s].toInt(), 10);
    auto data = root[u"reviewSequence"_s].toObject();
    auto cuts = data[u"cuts"_s].toArray();
    auto shot = cuts.at(0).toObject();
    shot[u"source"_s] = QUuid::createUuid().toString(QUuid::WithoutBraces);
    cuts.replace(0, shot);
    data[u"cuts"_s] = cuts;
    root[u"reviewSequence"_s] = data;
    QVERIFY(!write(filename, QJsonDocument(root).toJson()).isEmpty());
    QVERIFY(!project::ProjectSerializer::load(reopened, filename).ok);
    QCOMPARE(reopened.sequence()->cuts.first().source, id);
}

void TestReviewSequence::dropProject()
{
    QTemporaryDir dir;
    const auto first = dir.filePath(u"テスト 01.ATKPROJ"_s);
    const auto second = dir.filePath(u"another.atkproj"_s);
    const auto broken = write(dir.filePath(u"invalid.atkproj"_s), "{");
    project::Project empty;
    QVERIFY(project::ProjectSerializer::save(empty, first).ok);
    QVERIFY(project::ProjectSerializer::save(empty, second).ok);
    ui::MainWindow w(dir.filePath(u"settings.ini"_s));
    w.show();
    w.showReviewLibrary();
    auto* p = w.project();
    QVERIFY(!dropFiles(w, {first, second}));
    QVERIFY(!dropFiles(w, {movie, first}));
    QVERIFY(!dropFiles(w, {first}, Qt::MoveAction));
    QVERIFY(w.isShowingReviewLibrary() && p->entries().isEmpty());
    QVERIFY(dropFiles(w, {first}));
    QTRY_COMPARE(p->filePath(), first);
    QVERIFY(!w.isShowingReviewLibrary());

    p->setSequence(sequence(dir));
    QVERIFY(p->needsSavePrompt());
    auto choice = QMessageBox::Cancel;
    int prompts = 0, errors = 0;
    QTimer responder;
    connect(&responder, &QTimer::timeout, &w, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) return;
        if (box->button(choice) && box->button(QMessageBox::Save)) {
            ++prompts;
            box->button(choice)->click();
        } else {
            ++errors;
            box->accept();
        }
    });
    responder.start(10);
    QVERIFY(dropFiles(w, {second}));
    QTRY_COMPARE(prompts, 1);
    QCOMPARE(p->filePath(), first);
    QVERIFY(p->needsSavePrompt());
    choice = QMessageBox::Discard;
    QVERIFY(dropFiles(w, {broken}));
    QTRY_COMPARE(errors, 1);
    QCOMPARE(prompts, 2);
    QCOMPARE(p->filePath(), first);
    QVERIFY(p->sequence() && p->needsSavePrompt());
    choice = QMessageBox::Save;
    QVERIFY(dropFiles(w, {second}));
    QTRY_COMPARE(p->filePath(), second);
    QCOMPARE(prompts, 3);
    QCOMPARE(errors, 1);
    QVERIFY(!p->sequence());
    project::Project saved;
    QVERIFY(project::ProjectSerializer::load(saved, first).ok);
    QVERIFY(saved.sequence());
}

void TestReviewSequence::groupedRollsAndReturn()
{
    QTemporaryDir dir;
    const auto projectPath = dir.filePath(u"review.atkproj"_s);
    auto editList = sequence(dir);
    editList.position = 7;
    editList.mix = guide;
    editList.mixStart = editList.first - 2;
    editList.offset48k = 384;
    project::Project initial;
    initial.setSequence(editList);
    QVERIFY(project::ProjectSerializer::save(initial, projectPath).ok);
    const auto a = dir.filePath(u"first"_s);
    const auto b = dir.filePath(u"second"_s);
    QVERIFY(QDir().mkdir(a) && QDir().mkdir(b));
    QVERIFY(QFile::copy(movie, a + u"/AB-02_007_T1_F048.mp4"_s));
    QVERIFY(QFile::copy(movie, b + u"/AB-02_007_T2_F048.mp4"_s));

    ui::MainWindow w(dir.filePath(u"settings.ini"_s));
    w.resize(1280, 740);
    w.show();
    auto* p = w.project();
    auto* pc = w.playbackController();
    pc->setVolume(0);
    auto* panel = w.findChild<ui::SourcesPanel*>();
    auto* pin = w.findChild<QPushButton*>(u"PlaylistSequence"_s);
    auto* toggle = w.findChild<QAction*>(u"view.toggleSources"_s);
    QVERIFY(panel && pin && toggle);
    auto* list = panel->list();
    QVERIFY(dropFiles(w, {projectPath}));
    QTRY_VERIFY(pc->metadata().isReviewSequence && pc->currentFrame() == 7);
    if (!pin->isVisible()) toggle->trigger();
    QTRY_VERIFY(pin->isVisible());
    QVERIFY(dropFiles(*pin, {a, b}));
    QTRY_COMPARE(list->count(), 2);
    QCOMPARE(p->sequence()->batch, 1);
    const auto t2 = p->entries()[1].id;
    QTRY_VERIFY(pc->currentVideoFrame().sequenceSource == t2 && pc->currentFrame() == 7);
    QVERIFY(p->categories().isEmpty() && !panel->categoryFilterBox()->isVisible());
    QCOMPARE(p->entries()[0].playlistFolder, a);
    QCOMPARE(p->entries()[1].playlistFolder, b);
    for (int row : {0, 1}) {
        QVERIFY(list->item(row)->data(ui::playlistrole::FolderCollapsed).toBool());
        QCOMPARE(list->item(row)->data(ui::playlistrole::FolderCount).toInt(), 1);
    }

    // Playing the older folder must not change the adopted take or the edit frame.
    using Mode = ui::MainWindow::PlaylistMode;
    w.setPlaylistMode(Mode::StopAfterClip);
    const auto rect = list->visualItemRect(list->item(0));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                      ui::PlaylistCardDelegate::folderPlayRect(rect).center());
    QTRY_VERIFY(!p->playingSequence() && p->activeIndex() == 0 && pc->isPlaying());
    QCOMPARE(panel->playbackFolder(), a);
    QVERIFY(pc->hasEditReview() && pc->editOnly() && !pc->editAudioPending());
    QCOMPARE(pc->editAudio().request.path, guide);
    QCOMPARE(pc->editAudio().request.firstFrame, 2);
    QCOMPARE(pc->editAudio().request.offset48k, 384);
    QVERIFY(!pc->editAudio().pcm.isEmpty());
    QCOMPARE(w.playlistMode(), Mode::PlayThrough);
    QCOMPARE(p->sequence()->cuts.first().source, t2);
    pin->click();
    QTRY_VERIFY(pc->currentVideoFrame().sequenceSource == t2 && pc->currentFrame() == 7);
    QVERIFY(panel->playbackFolder().isEmpty());
    QCOMPARE(w.playlistMode(), Mode::StopAfterClip);
    QCOMPARE(p->sequence()->batch, 1);
}

void TestReviewSequence::audioNamesStayDistinct()
{
    ui::ReviewAudioButton button(nullptr);
    const auto one = QDir::current().filePath(u"first/Audio/mix.wav"_s);
    const auto two = QDir::current().filePath(u"second/Audio/mix.wav"_s);
    button.setSources(one, {{two, {0, 0}}});
    QVERIFY(button.text().contains(u"first"_s));
    const auto label = button.text();
    button.setSourceState(true, false);
    QVERIFY(button.text() != label);
    button.setSources(two, {{one, {0, 0}}});
    QVERIFY(button.text().contains(u"second"_s) && button.text() != label);
    button.setSources(one, {});
    QVERIFY(!button.isHidden() && button.text().contains(u"mix.wav"_s));
    button.setSources({}, {});
    QVERIFY(!button.isHidden() && !button.text().isEmpty() && !button.text().contains(u"mix.wav"_s));
}

void TestReviewSequence::playlistUsesSequenceMix()
{
    QTemporaryDir dir;
    auto editList = sequence(dir);
    editList.position = 8;
    const auto effects = dir.filePath(u"S&FX.wav"_s);
    QVERIFY(QFile::copy(guide, effects));
    editList.otherAudio.insert(effects, {editList.first - 1, -510});
    editList.mix = guide;
    editList.mixStart = editList.first - 2;
    editList.offset48k = 384;
    const auto path = dir.filePath(u"review.atkproj"_s);
    const auto old = dir.filePath(u"AB-02_007_T1_F048.mp4"_s);
    const auto current = dir.filePath(u"AB-02_007_T2_F048.mp4"_s);
    const auto extra = dir.filePath(u"outside.mp4"_s);
    const auto loose = dir.filePath(u"AB-02_008_T1_F048.mp4"_s);
    for (const auto& file : {old, current, extra, loose}) QVERIFY(QFile::copy(movie, file));

    project::Project initial;
    initial.setSequence(editList);
    initial.applySequenceRoll(scan(initial, {old}));
    initial.applySequenceRoll(scan(initial, {current}));
    initial.addSource(std::make_shared<media::MediaSource>(extra));
    initial.addSource(std::make_shared<media::MediaSource>(loose));
    const auto selected = initial.entries()[1].id;
    const auto skip = initial.sequence()->match(0, selected).occurrence()->original;
    QVERIFY(initial.sequence()->assign(0, selected, skip, true));
    QVERIFY(project::ProjectSerializer::save(initial, path).ok);
    ui::MainWindow w(dir.filePath(u"settings.ini"_s));
    w.resize(1280, 820);
    w.show();
    auto* pc = w.playbackController();
    auto* p = w.project();
    pc->setVolume(0);
    auto* list = w.findChild<QListWidget*>(u"PlaylistList"_s);
    auto* pin = w.findChild<QPushButton*>(u"PlaylistSequence"_s);
    auto* shot = w.findChild<QToolButton*>(u"SequenceShot"_s);
    auto* occurrence = w.findChild<QComboBox*>(u"EditOccurrence"_s);
    auto* toggle = w.findChild<QAction*>(u"edit.toggleEditReview"_s);
    QVERIFY(list && pin && shot && occurrence && toggle);
    const auto open = [list](int i) {
        list->setCurrentRow(i, QItemSelectionModel::ClearAndSelect);
        QTest::keyClick(list, Qt::Key_Return);
    };
    QVERIFY(dropFiles(w, {path}));
    QTRY_VERIFY(pc->currentVideoFrame().sequenceSource == selected && pc->currentFrame() == 8);
    auto* audioMenu = w.findChild<QToolButton*>(u"SequenceAudio"_s);
    QVERIFY(audioMenu && audioMenu->isVisible() && audioMenu->menu()->actions().size() == 2);
    QCOMPARE(audioMenu->menu()->actions().last()->data().toString(), effects);
    const auto guideName = audioMenu->text();
    QVERIFY(guideName.contains(QFileInfo(guide).fileName()));
    audioMenu->menu()->actions().last()->trigger();
    QTRY_VERIFY(pc->metadata().sequenceMix == effects && pc->currentVideoFrame().sequenceSource == selected
                && pc->currentFrame() == 8);
    QCOMPARE(w.project()->sequence()->offset48k, -510);
    QTRY_VERIFY(audioMenu->text().contains(u"FX.wav"_s));
    audioMenu->menu()->actions().last()->trigger();
    QTRY_VERIFY(pc->metadata().sequenceMix == guide && pc->currentVideoFrame().sequenceSource == selected
                && pc->currentFrame() == 8);
    open(1);
    QTRY_VERIFY(pc->hasEditReview() && !pc->editAudioPending() && pc->currentFrame() == 8);
    QTRY_COMPARE(audioMenu->text(), guideName);
    QVERIFY(pc->editOnly() && !pc->isPlaying());
    QCOMPARE(pc->editPosition(), 0);
    QCOMPARE(pc->editPath(), skip);
    pc->seekFrame(13);
    QTRY_COMPARE(pc->currentVideoFrame().frameIndex, 13);
    const auto offset = pc->editPosition();
    audioMenu->menu()->actions().last()->trigger();
    QTRY_VERIFY(pc->editAudio().request.path == effects && !pc->editAudioPending());
    QCOMPARE(pc->editAudio().request.offset48k, -510);
    QTRY_VERIFY(audioMenu->text().contains(u"FX.wav"_s));
    QCOMPARE(pc->editPosition(), offset);
    QCOMPARE(pc->editPath(), skip);
    QTRY_COMPARE(pc->currentVideoFrame().frameIndex, 13);
    audioMenu->menu()->actions().last()->trigger();
    QTRY_VERIFY(pc->editAudio().request.path == guide && !pc->editAudioPending());
    pc->seekFrame(8);
    QTRY_COMPARE(pc->currentVideoFrame().frameIndex, 8);
    const auto pcm = pc->editAudio().pcm;
    QVERIFY(pcm.size() > 0 && pcm != QByteArray(pcm.size(), char(0)));
    QCOMPARE(pc->editAudio().request.firstFrame, 2);
    QCOMPARE(pc->editAudio().request.offset48k, 384);
    QCOMPARE(occurrence->currentIndex(), 0);
    occurrence->setCurrentIndex(1);
    QTRY_VERIFY(!pc->editAudioPending() && pc->currentFrame() == 30);
    QCOMPARE(pc->editAudio().request.firstFrame, 34);
    occurrence->setCurrentIndex(0);
    QTRY_VERIFY(!pc->editAudioPending() && pc->currentFrame() == 8);
    QCOMPARE(pc->editPath(), skip);

    open(0); // Same edit and same sound on the previous take.
    QTRY_VERIFY(pc->metadata().filePath == old && pc->hasEditReview() && !pc->editAudioPending());
    QCOMPARE(pc->editAudio().pcm, pcm);
    QCOMPARE(pc->editPath(), skip);
    open(2); // Unrelated movie keeps its own sound.
    QTRY_VERIFY(pc->metadata().filePath == extra && pc->currentVideoFrame().isValid());
    QVERIFY(!pc->hasEditReview() && !toggle->isChecked() && pc->metadata().hasAudio);
    w.setCinemaMode(true);
    open(3); // Named like an EDL shot, never adopted or even added to the roll.
    QTRY_VERIFY(pc->metadata().filePath == loose && pc->hasEditReview() && !pc->editAudioPending());
    QCOMPARE(pc->editAudio().request.firstFrame, 18);
    auto* bar = w.findChild<QWidget*>(u"EditReviewBar"_s);
    QVERIFY(bar && !bar->isVisible());
    w.setCinemaMode(false);
    QVERIFY(bar->isVisible());
    QVERIFY(p->sequence()->cuts[1].source.isNull());
    QVERIFY(!p->sequence()->takes.contains(p->currentSourceId()));
    toggle->trigger();
    QVERIFY(!pc->hasEditReview());
    open(0);
    QTRY_VERIFY(pc->metadata().filePath == old && pc->currentVideoFrame().isValid());
    QVERIFY(!pc->hasEditReview() && !toggle->isChecked());
    toggle->trigger();
    QTRY_VERIFY(pc->hasEditReview() && !pc->editAudioPending());
    QCOMPARE(pc->editAudio().pcm, pcm);
    QCOMPARE(pc->editPath(), skip);

    pin->click();
    QTRY_VERIFY(pc->currentVideoFrame().sequenceSource == selected && pc->currentFrame() == 8);
    shot->click();
    QTRY_VERIFY(pc->hasEditReview() && !pc->editAudioPending() && pc->editPosition() == 8);
    QCOMPARE(pc->editAudio().pcm, pcm);
    QCOMPARE(pc->currentFrame(), 20);
    QCOMPARE(p->sequence()->cuts.first().source, selected);
    QCOMPARE(p->sequence()->position, 8);

    const auto saved = dir.filePath(u"clip-active.atkproj"_s);
    QVERIFY(project::ProjectSerializer::saveAs(*p, saved).ok);
    ui::MainWindow reopened(dir.filePath(u"new-settings.ini"_s));
    reopened.playbackController()->setVolume(0);
    QVERIFY(reopened.openProjectFile(saved));
    auto* restored = reopened.playbackController();
    QTRY_VERIFY(restored->hasEditReview() && !restored->editAudioPending());
    QCOMPARE(restored->editAudio().pcm, pcm);
    QCOMPARE(restored->editPath(), skip);
    const auto other = dir.filePath(u"standalone.atkproj"_s);
    project::Project standalone;
    standalone.addSource(std::make_shared<media::MediaSource>(old));
    QVERIFY(project::ProjectSerializer::save(standalone, other).ok);
    QVERIFY(reopened.openProjectFile(other));
    QTRY_VERIFY(restored->metadata().filePath == old && restored->currentVideoFrame().isValid());
    QVERIFY(!restored->hasEditReview());
}

void TestReviewSequence::playlistDestinations()
{
    QTemporaryDir dir;
    const auto projectPath = dir.filePath(u"review.atkproj"_s);
    auto timeline = sequence(dir);
    timeline.position = 7;
    project::Project initial;
    initial.setSequence(timeline);
    QVERIFY(project::ProjectSerializer::save(initial, projectPath).ok);
    const auto extras = dir.filePath(u"extras"_s);
    QVERIFY(QDir().mkdir(extras));
    QVERIFY(QFile::copy(movie, extras + u"/unrelated.mp4"_s));
    const auto a = dir.filePath(u"AB-02_007_T1_F048.mp4"_s);
    const auto b = dir.filePath(u"AB-02_007_T2_F048.mp4"_s);
    QVERIFY(QFile::copy(movie, a));
    QVERIFY(QFile::copy(movie, b));
    ui::Language language;
    QVERIFY(language.install(u"ja"_s));
    ui::MainWindow w(dir.filePath(u"settings.ini"_s));
    w.resize(1280, 740);
    w.show();
    auto* p = w.project();
    auto* pc = w.playbackController();
    pc->setVolume(0);
    auto* pin = w.findChild<QPushButton*>(u"PlaylistSequence"_s);
    auto* clips = w.findChild<QLabel*>(u"PlaylistIndividualClips"_s);
    auto* hint = w.findChild<QLabel*>(u"PlaylistEmptyHint"_s);
    auto* list = w.findChild<QListWidget*>(u"PlaylistList"_s);
    auto* toggle = w.findChild<QAction*>(u"view.toggleSources"_s);
    auto* save = w.findChild<QAction*>(u"file.saveProject"_s);
    QVERIFY(pin && clips && hint && list && toggle && save);
    QVERIFY(!clips->isVisible());
    QVERIFY(dropFiles(w, {projectPath}));
    QTRY_VERIFY(pc->metadata().isReviewSequence && pc->currentFrame() == 7);
    if (!pin->isVisible()) toggle->trigger();
    QTRY_VERIFY(pin->isVisible() && clips->isVisible() && hint->isVisible());

    // Preview both targets in one drag and restore the labels on cancellation.
    QMimeData files;
    files.setUrls({QUrl::fromLocalFile(extras)});
    const auto over = [&w](QWidget* child) -> DragPoint { return child->mapTo(&w, child->rect().center()); };
    const auto actions = Qt::CopyAction | Qt::MoveAction;
    QDragEnterEvent enter(over(pin), actions, &files, Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(&w, &enter);
    QVERIFY(enter.isAccepted() && enter.dropAction() == Qt::CopyAction);
    QCOMPARE(pin->text(), u"ドロップで通しのテイクを更新"_s);
    QDragMoveEvent move(over(hint), actions, &files, Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(&w, &move);
    QVERIFY(move.isAccepted() && move.dropAction() == Qt::CopyAction);
    QCOMPARE(clips->text(), u"ドロップでバラチェックに追加"_s);
    QVERIFY(pin->text().startsWith(u"通しチェック"_s));
    QDragLeaveEvent leave;
    QApplication::sendEvent(&w, &leave);
    QCOMPARE(clips->text(), u"バラチェック  ·  0 本"_s);
    auto* add = w.findChild<QLabel*>(u"DropAddClips"_s);
    auto* update = w.findChild<QLabel*>(u"DropUpdateTakes"_s);
    QVERIFY(add && update && !add->isVisible() && !update->isVisible());
    const auto dropZone = [&](const QString& path, QLabel* zone) {
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(path)});
        QDragEnterEvent start(DragPoint(w.rect().center()), actions, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&w, &start);
        QVERIFY(start.isAccepted() && add->isVisible() && update->isVisible());
        QDragMoveEvent hover(over(zone), actions, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&w, &hover);
        QVERIFY(zone->property("target").toBool());
        QDropEvent release(over(zone), actions, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&w, &release);
        QVERIFY(release.isAccepted() && !add->isVisible() && !update->isVisible());
    };

    // A first folder in the empty list must not interrupt the sequence.
    QVERIFY(dropFiles(*hint, {extras}));
    QTRY_COMPARE(list->count(), 1);
    QVERIFY(p->playingSequence() && list->isVisible());
    QCOMPARE(p->activeIndex(), -1);
    QCOMPARE(p->sequence()->batch, 0);
    QCOMPARE(pc->currentFrame(), 7);

    QVERIFY(dropFiles(*pin, {a}));
    QTRY_COMPARE(list->count(), 2);
    const auto t1 = p->entries().at(1).id;
    QTRY_VERIFY(pc->currentVideoFrame().sequenceSource == t1 && pc->currentFrame() == 7);
    // Even a matching replacement dropped on the list is just a clip.
    toggle->trigger();
    QVERIFY(!list->isVisible());
    dropZone(b, add);
    QTRY_COMPARE(list->count(), 3);
    toggle->trigger();
    QCOMPARE(clips->text(), u"バラチェック  ·  3 本"_s);
    QCOMPARE(p->sequence()->batch, 1);
    QCOMPARE(p->sequence()->cuts.first().source, t1);
    const auto t2 = p->entries().last().id;
    list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
    QTest::keyClick(list, Qt::Key_Return);
    QTRY_VERIFY(!p->playingSequence() && p->activeIndex() == 0
                && pc->hasMedia() && !pc->metadata().isReviewSequence);
    QCOMPARE(p->sequence()->position, 7);
    QVERIFY(!pc->hasEditReview()); // A sequence without a configured mix leaves clips alone.
    // An explicit drop on the update target adopts the existing clip, without a
    // duplicate or a jump away from the unrelated clip being reviewed.
    toggle->trigger();
    dropZone(b, update);
    QTRY_COMPARE(p->sequence()->cuts.first().source, t2);
    toggle->trigger();
    QCOMPARE(p->sequence()->cuts.first().previous, t1);
    QCOMPARE(list->count(), 3);
    QCOMPARE(p->activeIndex(), 0);
    QVERIFY(!p->playingSequence());
    auto* undo = w.findChild<QAction*>(u"draw.undo"_s);
    auto* redo = w.findChild<QAction*>(u"draw.redo"_s);
    QVERIFY(undo->isEnabled());
    undo->trigger();
    QCOMPARE(p->sequence()->cuts.first().source, t1);
    QCOMPARE(p->entries().size(), 3);
    QVERIFY(p->sequence()->takes.contains(t2));
    redo->trigger();
    QCOMPARE(p->sequence()->cuts.first().source, t2);
    QCOMPARE(p->sequence()->cuts.first().previous, t1);
    list->setCurrentRow(2, QItemSelectionModel::ClearAndSelect);
    QTimer::singleShot(0, &w, [&] {
        auto* box = w.findChild<QMessageBox*>(u"ConfirmClipRemoval"_s);
        if (box) box->button(QMessageBox::Ok)->click();
    });
    w.findChild<QAction*>(u"playlist.remove"_s)->trigger();
    QCOMPARE(p->entries().size(), 2);
    QVERIFY(p->sequence()->cuts.first().source.isNull());
    undo->trigger();
    QCOMPARE(p->sequence()->cuts.first().source, t2);
    QCOMPARE(p->sequence()->cuts.first().previous, t1);
    QCOMPARE(p->entries().at(2).id, t2);
    save->trigger();
    QVERIFY(!p->needsSavePrompt());
    pin->click();
    QTRY_VERIFY(pc->currentVideoFrame().sequenceSource == t2 && pc->currentFrame() == 7);

    // A project dropped on the playlist opens the saved project, not a clip.
    QVERIFY(dropFiles(*list->viewport(), {projectPath}));
    QTRY_VERIFY(!p->playingSequence() && p->activeIndex() == 0 && !pc->metadata().isReviewSequence);
    QCOMPARE(list->count(), 3);
    QVERIFY(pin->isVisible());
    pin->click();
    QTRY_VERIFY(pc->currentVideoFrame().sequenceSource == t2 && pc->currentFrame() == 7);

    const auto preview = [&](QWidget* host, bool sequence) {
        QDragEnterEvent drag(DragPoint(host->rect().center()), actions, &files, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(host, &drag);
        QVERIFY(drag.isAccepted());
        auto* clipsTarget = host->findChild<QLabel*>(u"DropAddClips"_s, Qt::FindDirectChildrenOnly);
        auto* rollTarget = host->findChild<QLabel*>(u"DropUpdateTakes"_s, Qt::FindDirectChildrenOnly);
        QVERIFY(clipsTarget && rollTarget && clipsTarget->isVisible() && rollTarget->isVisible());
        QCOMPARE(rollTarget->property("target").toBool(), sequence);
        QCOMPARE(clipsTarget->property("target").toBool(), !sequence);
        QVERIFY(!host->grab().isNull());
        QDragLeaveEvent cancel;
        QApplication::sendEvent(host, &cancel);
        QVERIFY(!clipsTarget->isVisible() && !rollTarget->isVisible());
    };
    w.enterVideoFullScreen();
    auto* full = w.findChild<ui::VideoFullscreenWindow*>();
    QTRY_VERIFY(full && full->isVisible());
    preview(full, true);
    QCOMPARE(add->parentWidget(), &w);
    QVERIFY(dropFiles(*full, {projectPath}));
    QTRY_VERIFY(!w.isVideoFullScreen() && !p->playingSequence() && p->activeIndex() == 0
                && pc->hasMedia() && !pc->metadata().isReviewSequence && pc->currentVideoFrame().isValid());
    preview(&w, false);
    w.enterVideoFullScreen();
    QTRY_VERIFY(full->isVisible());
    preview(full, false);
    w.exitVideoFullScreen();
    QCOMPARE(list->count(), 3);
    pin->click();
    QTRY_VERIFY(pc->currentVideoFrame().sequenceSource == t2 && pc->currentFrame() == 7);
    w.showReviewLibrary();
    QVERIFY(w.isShowingReviewLibrary());
    // Dropping media on the library must not update a sequence hidden behind it.
    const auto c = dir.filePath(u"AB-02_007_T3_F048.mp4"_s);
    QVERIFY(QFile::copy(movie, c));
    QVERIFY(dropFiles(w, {c}));
    QTRY_COMPARE(list->count(), 4);
    QVERIFY(!w.isShowingReviewLibrary());
    QCOMPARE(p->sequence()->cuts.first().source, t2);
    QCOMPARE(p->sequence()->batch, 2);
}

void TestReviewSequence::editDropPreview()
{
    QTemporaryDir dir;
    auto s = sequence(dir);
    s.reference = movie;
    s.referenceStart = s.first;
    project::Project initial;
    initial.setSequence(s);
    const auto projectPath = dir.filePath(u"sequence.atkproj"_s);
    QVERIFY(project::ProjectSerializer::save(initial, projectPath).ok);
    ui::MainWindow window(dir.filePath(u"settings.ini"_s));
    window.show();
    auto* pc = window.playbackController();
    const auto preview = [&](const QStringList& files, const QString& expected) {
        QMimeData mime;
        QList<QUrl> urls;
        for (const auto& file : files) urls.append(QUrl::fromLocalFile(file));
        mime.setUrls(urls);
        const DragPoint pos = window.rect().center();
        QDragEnterEvent enter(pos, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&window, &enter);
        QVERIFY(enter.isAccepted());
        auto* label = window.findChild<QLabel*>(u"DropEditTarget"_s);
        QVERIFY(label && label->isVisible());
        QVERIFY2(label->text().contains(expected), qPrintable(label->text()));
        QDragLeaveEvent leave;
        QApplication::sendEvent(&window, &leave);
        QVERIFY(!label->isVisible());
    };
    window.showReviewLibrary();
    preview(s.edls, u"sequence review"_s);
    preview({s.edls.first(), guide}, u"edit audio"_s);
    QVERIFY(!pc->hasMedia());
    window.openMediaFile(movie);
    QTRY_VERIFY(pc->currentVideoFrame().isValid());
    preview(s.edls, u"footage markers"_s);
    preview({s.edls.first(), guide}, u"edit audio"_s);
    QVERIFY(!pc->hasEditReview());
    QVERIFY(window.openProjectFile(projectPath));
    QTRY_COMPARE(pc->currentVideoFrame().sequenceDisplay, media::SequenceDisplay::Reference);
    auto* header = window.findChild<QLabel*>(u"ReviewHeaderClip"_s);
    QVERIFY(header && header->text().contains(u"Reference"_s));
    auto* hint = window.findChild<QLabel*>(u"NotesEmptyHint"_s);
    QVERIFY(hint && hint->text().contains(u"roll folder"_s));
    preview(s.edls, u"sequence review"_s);
    preview({s.edls.first(), guide}, u"sequence review"_s);
    QVERIFY(window.project()->playingSequence());
}

void TestReviewSequence::cutNavigation()
{
    QTemporaryDir dir;
    project::Project initial;
    initial.setSequence(sequence(dir));
    const auto a = dir.filePath(u"AB-02_007_T1_F048.mp4"_s);
    QVERIFY(QFile::copy(movie, a));
    QCOMPARE(initial.applySequenceRoll(scan(initial, {a})).added, 2);
    auto& markers = initial.mutableEntries().first().footageMarkers;
    QVERIFY(markers.change({}, timeline::FootageMarker{13, 1, u"A"_s}));
    const auto path = dir.filePath(u"cuts.atkproj"_s);
    QVERIFY(project::ProjectSerializer::save(initial, path).ok);

    ui::Language language;
    QVERIFY(language.install(u"ja"_s));
    ui::MainWindow w(dir.filePath(u"settings.ini"_s));
    w.show();
    w.showPlayer();
    auto* pc = w.playbackController();
    pc->setVolume(0);
    auto* up = w.findChild<QAction*>(u"view.previousFootageMarker"_s);
    auto* down = w.findChild<QAction*>(u"view.nextFootageMarker"_s);
    auto* ruler = w.findChild<ui::TimelineWidget*>();
    auto* previous = w.findChild<QToolButton*>(u"SequencePrevious"_s);
    auto* next = w.findChild<QToolButton*>(u"SequenceNext"_s);
    auto* latest = w.findChild<QCheckBox*>(u"SequenceLatest"_s);
    auto* shot = w.findChild<QToolButton*>(u"SequenceShot"_s);
    auto* back = w.findChild<QToolButton*>(u"SequenceReturn"_s);
    QVERIFY(up && down && ruler && previous && next && latest && shot && back);
    QVERIFY(w.openProjectFile(path));
    QTRY_VERIFY(pc->currentVideoFrame().isValid() && pc->metadata().isReviewSequence);
    w.activateWindow();
    QTRY_VERIFY(w.isActiveWindow());
    const auto key = [ruler](Qt::Key k) {
        ruler->setFocus();
        QTest::keyClick(ruler, k);
    };
    auto* model = ruler->model();
    QVERIFY(model->footageMarkers().isEmpty());
    QVERIFY(up->isEnabled() && down->isEnabled());
    auto* playlistUp = w.findChild<QAction*>(u"playlist.previous"_s);
    auto* playlistDown = w.findChild<QAction*>(u"playlist.next"_s);
    auto* header = w.findChild<QLabel*>(u"ReviewHeaderClip"_s);
    auto* hint = w.findChild<QLabel*>(u"NotesEmptyHint"_s);
    auto* info = w.findChild<QLabel*>(u"SequenceInfo"_s);
    QVERIFY(header && hint && info && playlistUp && playlistDown);
    QVERIFY(header->text().contains(u"通しチェック"_s) && header->text().contains(u"C007"_s));
    QVERIFY(header->text().contains(u"採用テイク T1"_s));
    QVERIFY(hint->text().contains(u"バラチェック"_s));
    QCOMPARE(playlistUp->text(), up->text());
    QCOMPARE(playlistDown->toolTip(), down->text());
    QCOMPARE(up->text(), u"前のカットへ"_s);
    QCOMPARE(down->text(), u"次のカットへ"_s);
    QCOMPARE(previous->accessibleName(), up->text());
    QCOMPARE(next->accessibleName(), down->text());
    QCOMPARE(commands::find(commands::CommandId::NextFootageMarker)->shortcutTitle(), u"次の尺マーカーへ / 次のカットへ"_s);
    // Three visible heads, including an offline shot. Neither a trim inside
    // the first shot nor a second use of that shot is a new clip marker.
    key(Qt::Key_Up);
    QCOMPARE(pc->currentFrame(), 0);
    model->setViewportRange(0, 9);
    key(Qt::Key_Down);
    key(Qt::Key_Down);
    QTRY_COMPARE(pc->currentFrame(), 32);
    QVERIFY(model->viewport().contains(32));
    key(Qt::Key_Down);
    QCOMPARE(pc->navigationFrame(), 32);
    pc->seekFrame(21);
    QTRY_COMPARE(pc->currentFrame(), 21);
    key(Qt::Key_Up);
    QTRY_COMPARE(pc->currentFrame(), 16);
    QCOMPARE(pc->currentVideoFrame().sequenceDisplay, media::SequenceDisplay::Offline);
    QVERIFY(header->text().contains(u"C008"_s) && header->text().contains(u"未採用"_s));
    QVERIFY(hint->text().contains(u"採用設定"_s));
    key(Qt::Key_Up);
    QTRY_COMPARE(pc->currentFrame(), 0);
    QVERIFY(!pc->isPlaying());

    QVERIFY(latest->isEnabled());
    latest->click();
    QVERIFY(info->toolTip().contains(u"今回変更"_s));
    pc->seekFrame(17);
    QTRY_COMPARE(pc->currentFrame(), 17);
    QVERIFY(info->toolTip().contains(u"変更なし"_s));
    QVERIFY(header->text().contains(u"C008"_s));
    pc->seekFrame(0);
    QTRY_COMPARE(pc->currentFrame(), 0);
    key(Qt::Key_Down);
    QTRY_COMPARE(pc->currentFrame(), 32);
    previous->click();
    QTRY_COMPARE(pc->currentFrame(), 0);
    next->click();
    QTRY_COMPARE(pc->currentFrame(), 32);
    key(Qt::Key_Up);
    QTRY_COMPARE(pc->currentFrame(), 0);
    latest->click();
    QVERIFY(model->footageMarkers().isEmpty());

    // The same project can be reviewed as a single take. Restore both the
    // source commands and its own markers, then come back to the saved head.
    shot->click();
    QTRY_VERIFY(!w.project()->playingSequence() && pc->hasEditReview() && pc->currentFrame() == 8);
    QCOMPARE(playlistUp->text(), u"前のクリップへ"_s);
    QCOMPARE(playlistDown->toolTip(), u"次のクリップへ"_s);
    QVERIFY(!header->text().contains(u"通しチェック"_s));
    QCOMPARE(up->text(), u"前の尺マーカーへ"_s);
    QCOMPARE(down->text(), u"次の尺マーカーへ"_s);
    QCOMPARE(model->footageMarkers(), markers);
    key(Qt::Key_Down);
    QTRY_COMPARE(pc->currentFrame(), 13);
    back->click();
    QTRY_VERIFY(pc->metadata().isReviewSequence && pc->currentFrame() == 0);
    QVERIFY(model->footageMarkers().isEmpty());
    QCOMPARE(w.project()->entries().first().footageMarkers, markers);

    // A second Up while the picture is running should go farther back,
    // even after playback has advanced past the head requested by the first.
    pc->play();
    QTRY_VERIFY(pc->isPlaying());
    key(Qt::Key_Down);
    QCOMPARE(pc->navigationFrame(), 16);
    QTRY_VERIFY(pc->isPlaying() && pc->currentFrame() > 16);
    key(Qt::Key_Up);
    QCOMPARE(pc->navigationFrame(), 16);
    QTRY_VERIFY(pc->isPlaying() && pc->currentFrame() > 16);
    key(Qt::Key_Up);
    QCOMPARE(pc->navigationFrame(), 0);
    QTRY_VERIFY(pc->isPlaying() && pc->currentFrame() < 16);
    pc->pause();
    pc->seekFrame(0);
    QTRY_COMPARE(pc->currentFrame(), 0);

    down->setShortcut(QKeySequence(u"Ctrl+F12"_s));
    QVERIFY(next->toolTip().contains(down->shortcut().toString(QKeySequence::NativeText)));
    key(Qt::Key_Down);
    QCOMPARE(pc->navigationFrame(), 0);
    QTest::keyClick(ruler, Qt::Key_F12, Qt::ControlModifier);
    QTRY_COMPARE(pc->currentFrame(), 16);
}

void TestReviewSequence::playerRoundTrip_data()
{
    QTest::addColumn<bool>("silent");
    QTest::newRow("mix") << false;
    QTest::newRow("picture only") << true;
}

void TestReviewSequence::playerRoundTrip()
{
    QFETCH(bool, silent);
    QTemporaryDir dir;
    auto s = sequence(dir);
    QVERIFY(QDir(dir.path()).mkdir(u"first"_s));
    QVERIFY(QDir(dir.path()).mkdir(u"second"_s));
    QVERIFY(QFile::copy(movie, dir.filePath(u"first/AB-02_007_T1_F048.mp4"_s)));
    QVERIFY(QFile::copy(movie, dir.filePath(u"second/AB-02_007_T2_F048.mp4"_s)));
    ui::Language language;
    QVERIFY(language.install(u"ja"_s));
    ui::MainWindow w(dir.filePath(u"settings.ini"_s));
    w.resize(1280, 740);
    w.show();
    w.showPlayer();
    auto* pc = w.playbackController();
    pc->setVolume(0);
    auto* p = w.project();
    auto* setup = w.findChild<QAction*>(u"edit.configureReviewSequence"_s);
    QVERIFY(setup && setup->isEnabled());
    QCOMPARE(setup->text(), u"通しチェックの設定…"_s);
    setup->trigger();
    auto* dialog = w.findChild<ui::EditReviewDialog*>(u"SequenceSetup"_s);
    QVERIFY(dialog);
    dialog->setProfile({s.edls, silent ? QString() : guide, fps, u"01:00:00:00"_s, 8, 0, 0, true});
    auto* noAudio = dialog->findChild<QCheckBox*>(u"SequenceSilent"_s);
    QVERIFY(noAudio);
    noAudio->setChecked(silent);
    auto* apply = dialog->findChild<QPushButton*>(u"EditApply"_s);
    QVERIFY(apply);
    QTRY_VERIFY(apply->isEnabled());
    apply->click();
    QTRY_VERIFY(p->playingSequence() && pc->currentVideoFrame().isValid());
    QCOMPARE(pc->currentVideoFrame().sequenceDisplay, media::SequenceDisplay::Offline);
    QVERIFY(pc->metadata().isReviewSequence);
    QCOMPARE(pc->metadata().hasAudio, !silent);
    QCOMPARE(p->entries().size(), 0);
    auto* pin = w.findChild<QPushButton*>(u"PlaylistSequence"_s);
    auto* only = w.findChild<QCheckBox*>(u"SequenceLatest"_s);
    auto* cuts = w.findChild<QComboBox*>(u"SequenceCuts"_s);
    const auto button = [&](const QString& key) { return w.findChild<QToolButton*>(key); };
    QVERIFY(pin && only && cuts && button(u"SequenceChoose"_s) && button(u"SequenceCompare"_s)
            && button(u"SequenceReturn"_s) && button(u"SequenceShot"_s));
    QVERIFY(!button(u"SequenceShot"_s)->isEnabled());
    QVERIFY(dropFiles(w, {dir.filePath(u"first"_s)}));
    QTRY_COMPARE(p->entries().size(), 1);
    const auto a = p->entries().first().id;
    QTRY_COMPARE(pc->currentVideoFrame().sequenceSource, a);
    QCOMPARE(pc->currentVideoFrame().sequenceFrame, 8);
    pc->seekFrame(7);
    QTRY_COMPARE(pc->currentVideoFrame().sequenceFrame, 15);
    QVERIFY(dropFiles(w, {dir.filePath(u"second"_s)}));
    QTRY_COMPARE(p->entries().size(), 2);
    const auto b = p->entries().last().id;
    QTRY_COMPARE(pc->currentVideoFrame().sequenceSource, b);
    QCOMPARE(pc->currentVideoFrame().sequenceFrame, 15);
    QCOMPARE(p->sequence()->cuts.at(0).previous, a);
    QCOMPARE(p->activeIndex(), -1);
    auto* report = w.findChild<QAction*>(u"SequenceLastImport"_s);
    QVERIFY(report && report->isEnabled());
    report->trigger();
    auto* summary = w.findChild<QDialog*>(u"SequenceImportReport"_s);
    QVERIFY(summary);
    auto* details = summary->findChild<QPlainTextEdit*>();
    QVERIFY(details && details->toPlainText().contains(u"T1_F048.mp4  →  AB-02_007_T2_F048.mp4"_s));
    summary->close();
    only->click();
    QCOMPARE(cuts->count(), 2);
    auto* model = w.findChild<ui::TimelineWidget*>()->model();
    auto* bookmark = w.findChild<QAction*>(u"playback.addBookmark"_s);
    QVERIFY(model && bookmark && bookmark->isEnabled());
    bookmark->trigger();
    const auto points = model->bookmarks();
    QCOMPARE(points.size(), 1);
    QCOMPARE(points.first().frame, 7);
    const timeline::PlaybackRange range{2, 23, true};
    model->setPlaybackRange(range);
    button(u"SequenceCompare"_s)->click();
    QTRY_VERIFY(w.isComparisonActive() && w.compareVideoLane()->isReady());
    QTRY_VERIFY(pc->hasEditReview() && !pc->editAudioPending());
    QTRY_COMPARE(pc->editPosition(), 7);
    QCOMPARE(pc->editAudio().request.path.isEmpty(), silent);
    QCOMPARE(pc->editAudio().pcm.isEmpty(), silent);
    QCOMPARE(w.compareSession()->sourceAId(), b);
    QCOMPARE(w.compareSession()->sourceBId(), a);
    QTRY_COMPARE(w.compareVideoLane()->presentedFrameIndex(), 15);
    pc->stepForward();
    QTRY_COMPARE(pc->currentFrame(), 16);
    pin->click();
    QTRY_VERIFY(pc->metadata().isReviewSequence && pc->currentFrame() == 7);
    QVERIFY(!w.isComparisonActive());
    QCOMPARE(model->playbackRange(), range);
    QCOMPARE(model->bookmarks(), points);
    QTRY_VERIFY(button(u"SequenceChoose"_s)->isVisible());
    button(u"SequenceChoose"_s)->click();
    auto* choose = w.findChild<ui::SequenceTakeDialog*>();
    QVERIFY(choose);
    auto* list = choose->findChild<QComboBox*>(u"TakeCandidate"_s);
    auto* lock = choose->findChild<QCheckBox*>(u"TakeLock"_s);
    auto* adopt = choose->findChild<QPushButton*>(u"TakeAdopt"_s);
    auto* trims = choose->findChild<QComboBox*>(u"TakeTrim"_s);
    QVERIFY(list && lock && adopt && trims);
    list->setCurrentIndex(list->findData(a));
    trims->setCurrentIndex(trims->findText(u"旧編集を再現"_s, Qt::MatchStartsWith));
    QVERIFY(trims->currentIndex() >= 0);
    lock->setChecked(true);
    adopt->click();
    QTRY_COMPARE(pc->currentVideoFrame().sequenceSource, a);
    QVERIFY(p->sequence()->cuts.first().locked);
    QCOMPARE(p->sequence()->cuts.at(2).source, b);
    pc->seekFrame(8);
    QTRY_COMPARE(pc->currentVideoFrame().sequenceFrame, 20);
    button(u"SequenceShot"_s)->click();
    QTRY_VERIFY(pc->hasEditReview() && !pc->editAudioPending());
    QTRY_COMPARE(pc->editPosition(), 8);
    QCOMPARE(pc->currentFrame(), 20);
    pc->stepBackward();
    QTRY_COMPARE(pc->currentFrame(), 15);
    button(u"SequenceReturn"_s)->click();
    QTRY_VERIFY(p->playingSequence() && pc->currentVideoFrame().sequenceFrame == 20);
    QCOMPARE(pc->currentFrame(), 8);
    auto* close = w.findChild<QAction*>(u"file.closeSource"_s);
    QVERIFY(close && close->isEnabled());
    close->trigger();
    QTRY_VERIFY(!pc->hasMedia());
    QVERIFY(!p->playingSequence());
    pin->click();
    QTRY_VERIFY(pc->metadata().isReviewSequence && pc->currentFrame() == 8);
    QCOMPARE(model->playbackRange(), range);
    QCOMPARE(model->bookmarks(), points);
}

QTEST_MAIN(TestReviewSequence)
#include "tst_reviewsequence.moc"
