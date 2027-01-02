#include "AafFixture.h"
#include "media/AafMix.h"
#include "media/EditAudio.h"
#include "media/MediaSource.h"
#include "playback/CompareSession.h"
#include "playback/CompareVideoLane.h"
#include "playback/EditMix.h"
#include "playback/PlaybackController.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "timeline/EditReview.h"
#include "timeline/Timecode.h"
#include "ui/EditReviewBar.h"
#include "ui/EditReviewDialog.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"

#include <QAction>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTest>
#include <QUrl>

using namespace atk;

namespace {

constexpr media::FrameRate rate{24, 1};
const auto source = QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_fixture_48f.mp4");
const auto guide = QStringLiteral(ATK_TEST_MEDIA_DIR "/atk_external_32k.wav");
const auto origin = QStringLiteral("01:00:00:00");
const QByteArray edit = R"(TITLE: REVIEW
FCM: NON-DROP FRAME
001 AN-02_007_S1_F048.MOV V C 00:00:00:08 00:00:00:16 01:00:00:10 01:00:00:18
002 AN-02_007_S1_F048.MOV V C 00:00:00:20 00:00:01:04 01:00:00:18 01:00:01:02
003 AN-02_008_C1_F030.MOV V C 00:00:00:08 00:00:00:12 01:00:01:02 01:00:01:06
004 AN-02_008_C1_F030.MOV V C 00:00:00:08 00:00:00:20 01:00:01:06 01:00:01:18
005 AN-02_009_T1_F060.MOV V C 00:00:00:11 00:00:01:01 01:00:01:18 01:00:02:08
006 AN-02_010_T1_F020.MOV V C 00:00:00:08 00:00:00:10 01:00:02:08 01:00:02:10
007 AN-02_009_T1_F060.MOV V C 00:00:00:08 00:00:00:12 01:00:02:10 01:00:02:14
)";

QString track(const QTemporaryDir& dir, const QByteArray& contents = edit,
              const QString& name = QStringLiteral("show_V1.edl"))
{
    QFile file(dir.filePath(name));
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size()) return {};
    return file.fileName();
}

media::MediaMetadata clip(const QString& name, int frames = 48)
{
    media::MediaMetadata movie;
    movie.hasVideo = true;
    movie.fileName = name;
    movie.frameCount = frames;
    movie.frameCountSource = media::FrameCountSource::StreamMetadata;
    movie.frameRate = rate;
    return movie;
}

QAction* action(ui::MainWindow& window, const char* id)
{
    return window.findChild<QAction*>(QString::fromLatin1(id));
}

bool dropFiles(ui::MainWindow& window, const QList<QUrl>& urls)
{
    QMimeData mime;
    mime.setUrls(urls);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    constexpr QPointF pos(20, 20);
#else
    constexpr QPoint pos(20, 20);
#endif
    QDragEnterEvent enter(pos, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    if (!enter.isAccepted()) return false;
    QDropEvent drop(pos, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

} // namespace

class TestEditReview final : public QObject {
    Q_OBJECT
private slots:
    void embeddedMix();
    void skipIsACandidate();
    void repeatsAndOccurrences();
    void tracksAndTransitions();
    void avidNamesAndMotion();
    void mismatchAndSetup();
    void automaticAudio();
    void dropEditBeforeOpeningTake();
    void companionTakes();
    void sampleGridAndSilence();
    void playAndSwitch();
    void dropSetupAndRepeat();
};

void TestEditReview::embeddedMix()
{
    using namespace aaf_fixture;
    QString error;
    media::AafMix mix;
    QVERIFY2(mix.open(document(), &error), qPrintable(error));
    QCOMPARE(mix.timecode(), origin);
    QCOMPARE(mix.rate(), rate);
    auto* io = mix.io();
    const qint64 size = 44 + 4 * samples;
    QCOMPARE(avio_size(io), size);
    const auto expected = QByteArray("LLRR").repeated(samples);
    for (int offset : {0, 1, 2, 3, 86401, 21, 65000, 4 * samples - 7}) {
        QCOMPARE(avio_seek(io, 44 + offset, SEEK_SET), qint64(44 + offset));
        QByteArray bytes(127, Qt::Uninitialized);
        const int n = avio_read(io, reinterpret_cast<uint8_t*>(bytes.data()), int(bytes.size()));
        QVERIFY(n > 0);
        QCOMPARE(bytes.left(n), expected.mid(offset, 127));
    }
    for (const auto fault : {Fault::BrokenReference, Fault::Trim, Fault::MultiClip,
                             Fault::BadLength, Fault::Truncated}) {
        media::AafMix invalid;
        error.clear();
        QVERIFY(!invalid.open(document(fault), &error));
        QVERIFY(!error.isEmpty());
    }
}

void TestEditReview::skipIsACandidate()
{
    QTemporaryDir dir;
    const auto index = timeline::EditReview::read({track(dir)}, rate);
    QVERIFY2(index.error().isEmpty(), qPrintable(index.error()));
    QCOMPARE(index.count(), 5);
    const auto shot = index.match(clip(QStringLiteral("AN_02_007_t2_F048.mp4")), 8, 0);
    QVERIFY2(shot.error.isEmpty(), qPrintable(shot.error));
    QVERIFY(shot.needsReview);
    QCOMPARE(shot.occurrence()->skipped, 4);
    QCOMPARE(shot.occurrence()->in, timeline::timecode::toFrame(origin, rate) + 10);
    QCOMPARE(shot.choices.size(), 3);
    QCOMPARE(shot.choices.first().kind, timeline::EditChoice::Head);
    QCOMPARE(shot.choices.first().path.label(8), QStringLiteral("001–016"));
    QCOMPARE(shot.choices.at(1).kind, timeline::EditChoice::Tail);
    QCOMPARE(shot.choices.at(1).path.label(8), QStringLiteral("025–040"));
    const auto& old = shot.choices.last().path;
    QCOMPARE(shot.choices.last().kind, timeline::EditChoice::Offline);
    QCOMPARE(old.label(8), QStringLiteral("001–008 → 013–020"));
    QCOMPARE(old.sourceAt(7), 15);
    QCOMPARE(old.sourceAt(8), 20);
    QCOMPARE(old.sourceAt(16), -1);
    QCOMPARE(old.offsetOf(18), -1);
    QCOMPARE(old.offsetOf(20), 8);
    QCOMPARE(shot.continuous(9, 8).sourceAt(0), 16);
    QVERIFY(shot.continuous(26, 8).spans.isEmpty());

    // A retimed composite already contains its corrected motion: never cut it twice.
    const auto final = index.match(clip(QStringLiteral("AN-02_007_T4_F024.mov"), 24), 8, 0);
    QCOMPARE(final.choices.size(), 1);
    QCOMPARE(final.choices.first().path.sourceAt(8), 16);
    QVERIFY(final.needsReview);
    const auto tail = index.match(clip(QStringLiteral("AN-02_007_T4_F028.mov"), 28), 8, 4);
    QCOMPARE(tail.choices.size(), 1);
    QCOMPARE(tail.choices.first().path.sourceAt(15), 23);
}

void TestEditReview::repeatsAndOccurrences()
{
    QTemporaryDir dir;
    const auto index = timeline::EditReview::read({track(dir)}, rate);
    const auto repeat = index.match(clip(QStringLiteral("AN-02_008_T2_F020.mov"), 20), 8, 0);
    QVERIFY2(repeat.error.isEmpty(), qPrintable(repeat.error));
    QCOMPARE(repeat.choices.size(), 1);
    QVERIFY(repeat.occurrence()->repeated);
    QCOMPARE(repeat.choices.first().kind, timeline::EditChoice::Offline);
    const auto& path = repeat.choices.first().path;
    QCOMPARE(path.length(), 16);
    QCOMPARE(path.sourceAt(4), 8);
    QCOMPARE(path.offsetOf(8), 0);
    QCOMPARE(path.offsetOf(8, 4), 4);
    QCOMPARE(path.offsetOf(10, 4), 6);
    const auto longer = index.match(clip(QStringLiteral("AN-02_008_T4_F024.mov"), 24), 8, 0);
    QCOMPARE(longer.choices.first().kind, timeline::EditChoice::Head);
    QCOMPARE(longer.choices.size(), 2);

    const auto movie = clip(QStringLiteral("AN-02_009_T2_F048.mov"));
    const auto both = index.match(movie, 8, 0);
    QVERIFY(!both.error.isEmpty());
    QVERIFY(!both.occurrence());
    QCOMPARE(both.occurrences.size(), 2);
    const auto first = index.match(movie, 8, 0, 0);
    QCOMPARE(first.choices.first().kind, timeline::EditChoice::OriginalHead);
    QCOMPARE(first.choices.first().path.sourceAt(0), 11);
    const auto second = index.match(movie, 8, 0, 1);
    QCOMPARE(second.choices.first().path.length(), 4);
    QCOMPARE(second.choices.first().path.sourceAt(0), 8);
}

void TestEditReview::tracksAndTransitions()
{
    QTemporaryDir dir;
    const auto a = track(dir, R"(FCM: NON-DROP FRAME
001 AN-02_101-102_T1_F060.MOV V C 00:00:00:08 00:00:01:08 01:00:00:00 01:00:01:00
002 AN-02_103A_S1_F060.MOV V D 006 00:00:00:08 00:00:01:08 01:00:01:00 01:00:02:00
003 AN-03_101_T1_F040.MOV V C 00:00:00:08 00:00:01:08 01:00:02:00 01:00:03:00
)");
    const auto b = track(dir, R"(FCM: NON-DROP FRAME
001 AN-02_101-102_T2_F060.MOV V C 00:00:00:08 00:00:01:08 01:00:00:00 01:00:01:00
002 AN-02_104_T1_F040.MOV V C 00:00:00:08 00:00:01:00 01:00:02:00 01:00:02:16
)", QStringLiteral("show_V2.edl"));
    const auto index = timeline::EditReview::read({b, a}, rate);
    QVERIFY2(index.error().isEmpty(), qPrintable(index.error()));
    const auto group = index.match(clip(QStringLiteral("AN-02_101-102_T3.mov")), 8, 0);
    QVERIFY2(group.error.isEmpty(), qPrintable(group.error));
    QCOMPARE(group.occurrences.size(), 1);
    QVERIFY(group.occurrence()->transition);
    QCOMPARE(group.choices.first().path.length(), 30);
    const auto incoming = index.match(clip(QStringLiteral("AN-02_103a_T2.mov")), 8, 0);
    QVERIFY(incoming.occurrence() && incoming.occurrence()->transition);
    const auto overlap = index.match(clip(QStringLiteral("AN-02_104_T1.mov")), 8, 0);
    QVERIFY(overlap.occurrence() && overlap.occurrence()->layered);
    QCOMPARE(overlap.choices.first().path.length(), 16);
    QCOMPARE(overlap.choices.size(), 2);
    const auto fitted = index.match(clip(QStringLiteral("AN-02_104_T2_F032.mov"), 32), 8, 0);
    QCOMPARE(fitted.choices.first().path.length(), 16);
    QCOMPARE(fitted.choices.last().kind, timeline::EditChoice::Underlying);
    QCOMPARE(fitted.choices.last().path.length(), 24);
}

void TestEditReview::avidNamesAndMotion()
{
    QTemporaryDir dir;
    const auto edl = track(dir, R"(FCM: NON-DROP FRAME
001 AN-02_011_CG_T1_03.MOV V C 00:00:00:08 00:00:01:08 01:00:00:00 01:00:01:00
002 AN-02_012_S1_F040_1.MOV V C 00:00:00:08 00:00:01:08 01:00:01:00 01:00:02:00
003 AX V C 00:00:00:08 00:00:00:09 01:00:02:00 01:00:03:00
M2 AX 001.0 00:00:00:08
*FROM CLIP NAME: AN-02_013_C1_F040.MOV (1.00 FPS)
004 AN-02_013_C1_F040.MOV V C 00:00:00:08 00:00:01:00 01:00:03:00 01:00:03:16
)");
    const auto index = timeline::EditReview::read({edl}, rate);
    QCOMPARE(index.count(), 3);
    for (int i = 11; i <= 13; ++i) {
        const auto match = index.match(clip(QStringLiteral("AN-02_0%1_T2_F048.mp4").arg(i)), 8, 0);
        QVERIFY2(match.error.isEmpty(), qPrintable(match.error));
        QCOMPARE(match.occurrence()->in, timeline::timecode::toFrame(origin, rate) + (i - 11) * 24);
        if (i == 13) {
            QVERIFY(match.occurrence()->retimed);
            QVERIFY(!match.occurrence()->repeated);
            QCOMPARE(match.choices.size(), 1);
            QCOMPARE(match.choices.first().path.length(), 40);
        }
    }
}

void TestEditReview::mismatchAndSetup()
{
    QTemporaryDir dir;
    ui::EditReviewProfile profile{{track(dir)}, guide, rate, origin, 8, 2, -33, true};
    const auto saved = ui::EditReviewProfile::parse(profile.serialize());
    QVERIFY(saved.has_value());
    QCOMPARE(saved->serialize(), profile.serialize());
    QVERIFY(!ui::EditReviewProfile::parse(QByteArray("{}")));
    profile.board = -1;
    QVERIFY(!ui::EditReviewProfile::parse(profile.serialize()));
    const auto index = timeline::EditReview::read(profile.edls, rate);
    for (const auto* name : {"AN-01_007_T2.mov", "AN-02_007A_T1.mov", "AN-02_007_T2_F050.mov",
                             "OTHER-02_007_T2.mov", "007.mov", "AN-02_007_T2_backup.mov"}) {
        const auto shot = index.match(clip(QString::fromLatin1(name)), 8, 0);
        QVERIFY2(!shot.error.isEmpty() && shot.choices.isEmpty(), name);
    }
    auto movie = clip(QStringLiteral("AN-02_007_T2.mov"));
    QVERIFY(!index.match(movie, 8, 25).error.isEmpty());
    movie.frameRate = {24000, 1001};
    QVERIFY(!index.match(movie, 8, 0).error.isEmpty());
    movie.frameRate = rate;
    movie.variableTimingHint = true;
    QVERIFY(!index.match(movie, 8, 0).error.isEmpty());
    movie.variableTimingHint = false;
    movie.frameCountSource = media::FrameCountSource::EstimatedFromDuration;
    QVERIFY(!index.match(movie, 8, 0).error.isEmpty());
}

void TestEditReview::automaticAudio()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto files = QStringList{track(temp)};
    using Selection = media::EditAudioSelection;
    QVERIFY(!Selection::discover(files).info.error.isEmpty());
    const auto aaf = track(temp, "Not a compound document", QStringLiteral("show.aaf"));
    const auto invalid = Selection::discover(files);
    QCOMPARE(invalid.path, aaf);
    QVERIFY(!invalid.info.error.isEmpty());
    QVERIFY(QDir(temp.path()).mkdir(QStringLiteral("Audio")));
    const auto wave = temp.filePath(QStringLiteral("Audio/SHOW_FullMix.WAVE"));
    QVERIFY(QFile::copy(guide, wave));
    auto selected = Selection::discover(files, {aaf});
    QCOMPARE(selected.path, wave);
    QVERIFY(selected.info.error.isEmpty());
    QVERIFY(selected.timecodeSource.isEmpty());
    const auto other = temp.filePath(QStringLiteral("other_fullmix.wav"));
    QVERIFY(QFile::copy(guide, other));
    selected = Selection::discover(files);
    QVERIFY(selected.path.isEmpty());
    QVERIFY(!selected.info.error.isEmpty());
    QCOMPARE(Selection::discover(files, {other, aaf}).path, other);
    ui::EditReviewDialog dialog({files, guide, rate, origin});
    dialog.selectEdit(files, {aaf, wave});
    QTRY_COMPARE(dialog.profile().guide, wave);
    QVERIFY(dialog.profile().startTC.isEmpty());
    QVERIFY(!dialog.findChild<QPushButton*>(QStringLiteral("EditApply"))->isEnabled());
    dialog.setProfile({files, other, rate, origin});
    QTRY_VERIFY(dialog.findChild<QPushButton*>(QStringLiteral("EditApply"))->isEnabled());
    QCOMPARE(dialog.profile().guide, other);
}

void TestEditReview::dropEditBeforeOpeningTake()
{
    QTemporaryDir dir;
    const auto edl = track(dir, "TITLE: TEST\nFCM: NON-DROP FRAME\n"
        "001 012_T1.MOV V C 00:00:00:00 00:00:00:12 01:00:00:06 01:00:00:18\n");
    const auto aaf = track(dir, "No embedded mix", QStringLiteral("show.aaf"));
    const auto wave = dir.filePath(QStringLiteral("mix.wav"));
    const auto movie = dir.filePath(QStringLiteral("012_T2.mp4"));
    QVERIFY(!edl.isEmpty() && !aaf.isEmpty());
    QVERIFY(QFile::copy(guide, wave));
    QVERIFY(QFile::copy(source, movie));

    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.show();
    auto* player = window.playbackController();
    player->setVolume(0);
    QVERIFY(dropFiles(window, {QUrl::fromLocalFile(edl), QUrl::fromLocalFile(aaf), QUrl::fromLocalFile(wave)}));
    auto* dialog = window.findChild<ui::EditReviewDialog*>();
    QVERIFY(dialog);
    auto* fps = dialog->findChild<QComboBox*>(QStringLiteral("EditRate"));
    auto* tc = dialog->findChild<QLineEdit*>(QStringLiteral("EditOrigin"));
    auto* leader = dialog->findChild<QSpinBox*>(QStringLiteral("EditLeader"));
    auto* start = dialog->findChild<QPushButton*>(QStringLiteral("EditApply"));
    QVERIFY(fps && tc && leader && start);
    fps->setCurrentText(QStringLiteral("24"));
    leader->setValue(0);
    QTRY_COMPARE(dialog->profile().guide, wave);
    QVERIFY(tc->text().isEmpty() && !start->isEnabled());
    tc->setText(origin);
    QTRY_VERIFY(start->isEnabled());
    start->click();
    QVERIFY(!player->hasMedia());

    window.openMediaFile(movie);
    QTRY_VERIFY(player->hasEditReview() && !player->editAudioPending());
    QVERIFY2(!player->editAudio().pcm.isEmpty(), qPrintable(player->editAudio().error));
    QCOMPARE(player->editAudio().request.firstFrame, 6);
    QCOMPARE(player->editAudio().request.frames, 12);
    QCOMPARE(player->editPath().sourceAt(0), 0);
}

void TestEditReview::companionTakes()
{
    QTemporaryDir dir;
    const auto index = timeline::EditReview::read({track(dir)}, rate);
    const auto a = clip(QStringLiteral("AN-02_007_T1_F048.mov"));
    const auto b = clip(QStringLiteral("AN-02_007_T2_F048.mp4"));
    const auto finished = clip(QStringLiteral("AN-02_007_T3_F024.mp4"), 24);
    const auto match = index.match(a, 8, 0);
    QCOMPARE(match.choices.size(), 3);
    const auto offline = match.choices.last().path;
    QCOMPARE(offline.sourceAt(8), 20);
    QCOMPARE(index.companionPath(a, b, match, offline, 8, 0), offline);
    const auto manual = match.continuous(7, 8);
    QCOMPARE(index.companionPath(a, b, match, manual, 8, 0), manual);
    const auto continuous = index.companionPath(a, finished, match, offline, 8, 0);
    QCOMPARE(continuous.sourceAt(8), 16);
    QCOMPARE(continuous.length(), offline.length());
    for (const auto& name : {QStringLiteral("AN-03_007_T1.mov"), QStringLiteral("AN-02_008_T1.mov"),
                             QStringLiteral("AN-02_007_T1_F012.mov"), QStringLiteral("unrelated.mov")})
        QVERIFY(index.companionPath(a, clip(name), match, offline, 8, 0).spans.isEmpty());
    auto vfr = b;
    vfr.variableTimingHint = true;
    QVERIFY(index.companionPath(a, vfr, match, offline, 8, 0).spans.isEmpty());
}

void TestEditReview::sampleGridAndSilence()
{
    const auto active = [] { return false; };
    media::EditAudioRequest r{guide, {24000, 1001}, 10, 16, 17, {48000, 2, 2}};
    const auto audio = media::EditAudio::read(r, active);
    QVERIFY2(audio.error.isEmpty(), qPrintable(audio.error));
    QCOMPARE(audio.firstSample, 20037);
    QCOMPARE(audio.sampleCount(), 32032);
    QCOMPARE(audio.sampleAt(1), 2002);
    QVERIFY(!audio.peaks.isEmpty());
    const timeline::EditPath jump{{{8, 8, 0}, {20, 8, 8}}};
    const auto silence = QByteArray(4 * 2002, '\0');
    const auto full = playback::editMixBlock(audio, jump, false, 7 * 2002, 22 * 2002);
    QCOMPARE(full, silence + audio.pcm.left(8 * silence.size()) + silence.repeated(4)
                   + audio.pcm.mid(8 * silence.size()) + silence);
    QCOMPARE(playback::editMixBlock(audio, jump, true, 7 * 2002, 2 * 2002),
             audio.pcm.mid(7 * silence.size(), 2 * silence.size()));
    const timeline::EditPath repeat{{{8, 4, 0}, {8, 12, 4}}};
    QCOMPARE(playback::editMixBlock(audio, repeat, false, 8 * 2002, 4 * 2002),
             audio.pcm.left(4 * silence.size()));
    QCOMPARE(playback::editMixBlock(audio, repeat, true, 4 * 2002, 4 * 2002),
             audio.pcm.mid(4 * silence.size(), 4 * silence.size()));
    QVERIFY(!media::EditAudio::read(r, [] { return true; }).sampleCount());
    r.firstFrame = -1;
    QVERIFY(!media::EditAudio::read(r, active).error.isEmpty());
    r.firstFrame = 65;
    QVERIFY(!media::EditAudio::read(r, active).error.isEmpty());
    r = {guide, rate, 70, 2, 6, {48000, 2, 2}};
    const auto last = media::EditAudio::read(r, {});
    QVERIFY2(last.error.isEmpty(), qPrintable(last.error));
    QCOMPARE(last.sampleCount(), 4000);
    QCOMPARE(last.pcm.right(6 * 4), QByteArray(6 * 4, '\0'));
    r.offset48k = 49;
    QVERIFY(!media::EditAudio::read(r, active).error.isEmpty());
    r.firstFrame = 0;
    r.frames = 999000;
    QVERIFY(!media::EditAudio::read(r, active).error.isEmpty());
    const auto info = media::EditAudioInfo::probe(source);
    QVERIFY2(info.error.isEmpty(), qPrintable(info.error));
    QCOMPARE(info.pictureRate, rate);

    // Independent seeks must use the same resampling phase as a continuous
    // decode, even when a packet begins between two output samples.
    r = {guide, {24000, 1001}, 0, 66, 0, {44100, 2, 2}};
    const auto linear = media::EditAudio::read(r, {});
    QVERIFY2(linear.error.isEmpty(), qPrintable(linear.error));
    for (int at : {21, 37, 51}) {
        r.firstFrame = at;
        r.frames = 12;
        const auto part = media::EditAudio::read(r, {});
        QVERIFY2(part.error.isEmpty(), qPrintable(part.error));
        QCOMPARE(part.pcm, linear.pcm.mid(linear.sampleAt(at) * 4, part.pcm.size()));
    }
}

void TestEditReview::playAndSwitch()
{
    using playback::PlaybackController;
    using playback::PlayerState;
    QTemporaryDir dir;
    ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    const auto movie = dir.filePath(QStringLiteral("AN-02_007_T2_F048.mp4"));
    QVERIFY(QFile::copy(source, movie));
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.show();
    auto* player = window.playbackController();
    auto* setup = action(window, "edit.configureEditReview");
    auto* toggle = action(window, "edit.toggleEditReview");
    auto* next = action(window, "edit.nextEditChoice");
    auto* prev = action(window, "edit.previousEditChoice");
    auto* bar = window.findChild<ui::EditReviewBar*>();
    QVERIFY(setup && toggle && next && prev && bar);
    QCOMPARE(setup->text(), QStringLiteral("編集音声チェックの設定…"));
    QVERIFY(!toggle->isChecked());
    window.openMediaFile(movie);
    QTRY_VERIFY(player->hasMedia() && player->currentVideoFrame().isValid());
    player->setVolume(0);
    player->setMuted(false);
    player->setLoopEnabled(false);
    player->setFrameStepAudioEnabled(true);
    setup->trigger();
    auto* dialog = window.findChild<ui::EditReviewDialog*>();
    QVERIFY(dialog);
    auto* apply = dialog->findChild<QPushButton*>(QStringLiteral("EditApply"));
    QVERIFY(apply && !apply->isEnabled());
    const ui::EditReviewProfile profile{{track(dir)}, guide, rate, origin, 8, 0, 0, true};
    dialog->setProfile(profile);
    QTRY_VERIFY(apply->isEnabled());
    QCOMPARE(apply->text(), QStringLiteral("チェック開始"));
    apply->click();
    QTRY_VERIFY(player->hasEditReview() && !player->editAudioPending());
    QVERIFY2(player->editAudio().error.isEmpty(), qPrintable(player->editAudio().error));
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 8);
    QVERIFY(bar->isVisible() && toggle->isChecked());
    auto* choice = bar->findChild<QComboBox*>(QStringLiteral("EditChoice"));
    auto* mode = bar->findChild<QComboBox*>(QStringLiteral("EditMode"));
    auto* first = bar->findChild<QSpinBox*>(QStringLiteral("EditFirst"));
    auto* details = bar->findChild<QLabel*>(QStringLiteral("EditDetails"));
    QVERIFY(choice && mode && first && details);
    QVERIFY(window.inOutToggle()->toolTip().contains(QStringLiteral("［素材全尺］")));
    QVERIFY(details->text().contains(QStringLiteral("中抜き 4コマ")));
    QVERIFY(next->isEnabled() && prev->isEnabled());
    QSignalSpy reads(player, &PlaybackController::requestEditAudio);
    player->seekFrame(15);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 15);
    next->trigger();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 39);
    next->trigger();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 15);
    QCOMPARE(player->editPosition(), 7);
    QCOMPARE(player->editPath().spans.size(), 2);
    QSignalSpy steps(player, &PlaybackController::reviewAudioRequested);
    player->stepForward();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 20);
    QCOMPARE(player->editPosition(), 8);
    QCOMPARE(steps.size(), 1);
    QCOMPARE(steps.first().first().toLongLong(), 750000);
    player->stepBackward();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 15);
    QCOMPARE(player->editPosition(), 7);
    QCOMPARE(steps.size(), 2);
    player->setAudioScrubEnabled(true);
    player->beginScrub();
    player->scrubToFrame(17);
    QCOMPARE(steps.size(), 2);
    player->scrubToFrame(20);
    QCOMPARE(steps.last().first().toLongLong(), 750000);
    player->endScrub(20);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 20);
    // Cycle again while a seek to a different part of the movie is pending.
    next->trigger();
    next->trigger();
    next->trigger();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 20);
    QCOMPARE(player->editPosition(), 8);
    QCOMPARE(player->editPath().spans.size(), 2);
    player->goToStart();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 8);
    QSignalSpy frames(player, &PlaybackController::frameChanged);
    player->play();
    QTRY_COMPARE(player->state(), PlayerState::Ended);
    QCOMPARE(player->currentFrame(), 27);
    QList<qint64> shown;
    for (const auto& event : frames) shown << qvariant_cast<media::VideoFrame>(event.first()).frameIndex;
    QVERIFY(shown.contains(15) && shown.contains(20));
    QCOMPARE(shown.indexOf(20), shown.indexOf(15) + 1);
    for (auto frame : shown) QVERIFY(frame < 16 || frame >= 20);
    player->setLoopEnabled(true);
    // Space while the first picture of the next pass is still in flight
    // must cancel automatic resumption, not start the loop again.
    player->play();
    QCOMPARE(player->state(), PlayerState::Seeking);
    player->togglePlayPause();
    QTRY_COMPARE(player->state(), PlayerState::Ready);
    QCOMPARE(player->currentFrame(), 8);
    frames.clear();
    player->play();
    QTRY_VERIFY(frames.size() >= 20);
    QVERIFY(player->isPlaying());
    player->pause();
    player->setLoopEnabled(false);
    mode->setCurrentIndex(1);
    QVERIFY(!player->editOnly());
    QVERIFY(!window.inOutToggle()->toolTip().contains(QStringLiteral("［素材全尺］")));
    player->goToStart();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 0);
    steps.clear();
    player->stepForward();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 1);
    QCOMPARE(steps.size(), 0);
    mode->setCurrentIndex(0);
    choice->setCurrentIndex(choice->count() - 1);
    QVERIFY(first->isVisible());
    first->setValue(5);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 12);
    QCOMPARE(reads.size(), 0);
    toggle->trigger();
    QVERIFY(!player->hasEditReview());
    QVERIFY(!bar->isVisible());
    toggle->trigger();
    QTRY_VERIFY(player->hasEditReview());
    window.openMediaFile(source);
    QTRY_COMPARE(player->metadata().fileName, QFileInfo(source).fileName());
    QVERIFY(!player->hasEditReview());
    QVERIFY(player->editAudio().pcm.isEmpty());
    QVERIFY(!next->isEnabled());
}

void TestEditReview::dropSetupAndRepeat()
{
    QTemporaryDir dir;
    project::Project list;
    for (int i : {8, 7, 9}) {
        const auto movie = dir.filePath(QStringLiteral("AN-02_00%1_T3_F048.mp4").arg(i));
        QVERIFY(QFile::copy(source, movie));
        list.addSource(std::make_shared<media::MediaSource>(movie));
    }
    const auto second = dir.filePath(QStringLiteral("AN-02_007_T4_F048.mp4"));
    QVERIFY(QFile::copy(source, second));
    list.addSource(std::make_shared<media::MediaSource>(second));
    list.setActiveIndex(0);
    const auto projectPath = dir.filePath(QStringLiteral("demo.atkproj"));
    QVERIFY(project::ProjectSerializer::save(list, projectPath).ok);
    const ui::EditReviewProfile p{{track(dir)}, guide, rate, origin, 8, 0, 0, true};
    const auto settings = track(dir, p.serialize(), QStringLiteral("demo.atkmix"));
    QVERIFY(!settings.isEmpty());
    ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.show();
    auto* player = window.playbackController();
    player->setVolume(0);
    player->setMuted(false);
    player->setFrameStepAudioEnabled(true);
    QVERIFY(window.openProjectFile(projectPath));
    QTRY_VERIFY(player->hasMedia() && player->currentVideoFrame().isValid());

    QVERIFY(dropFiles(window, {QUrl::fromLocalFile(settings)}));
    auto* dialog = window.findChild<ui::EditReviewDialog*>();
    QVERIFY(dialog);
    auto* start = dialog->findChild<QPushButton*>(QStringLiteral("EditApply"));
    QVERIFY(start);
    QTRY_VERIFY(start->isEnabled());
    QCOMPARE(dialog->profile().serialize(), p.serialize());
    QVERIFY(!player->hasEditReview());
    start->click();
    QTRY_VERIFY(player->hasEditReview() && !player->editAudioPending());
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 8);
    auto* clock = window.findChild<QLabel*>(QStringLiteral("EditPosition"));
    auto* occurrence = window.findChild<QComboBox*>(QStringLiteral("EditOccurrence"));
    QVERIFY(clock && occurrence);
    window.activateWindow();
    window.setFocus();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QTest::keyClick(&window, Qt::Key_Comma, Qt::AltModifier);
    QTRY_COMPARE(player->editPath().spans.size(), 2);
    player->stepByFrames(3);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 11);
    QSignalSpy steps(player, &playback::PlaybackController::reviewAudioRequested);
    player->stepForward();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 8);
    QCOMPARE(player->editPosition(), 4);
    QCOMPARE(steps.size(), 1);
    QCOMPARE(steps.last().first().toLongLong(), 1250000);
    QVERIFY(clock->text().contains(QStringLiteral("005/016")));
    QVERIFY(clock->text().contains(QStringLiteral("01:00:01:06")));
    player->stepBackward();
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 11);
    QCOMPARE(player->editPosition(), 3);
    player->skipBySeconds(1);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 19);
    QCOMPARE(player->editPosition(), 15);
    player->skipBySeconds(-1);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 8);
    QCOMPARE(player->editPosition(), 0);
    window.setPlaylistMode(ui::MainWindow::PlaylistMode::LoopClip);
    player->play();
    QTRY_VERIFY(player->isPlaying());
    player->goToEnd();
    QTRY_VERIFY(player->isPlaying() && player->editPosition() > 0 && player->editPosition() < 10);
    player->pause();
    window.setPlaylistMode(ui::MainWindow::PlaylistMode::PlayThrough);
    player->play();
    QTRY_VERIFY(window.project()->activeIndex() == 1 && player->isPlaying());
    QVERIFY(player->hasEditReview());
    QCOMPARE(player->editAudio().request.firstFrame, 10);
    player->pause();
    auto* comparison = action(window, "view.toggleComparison");
    QVERIFY(comparison && comparison->isEnabled());
    const auto pcm = player->editAudio().pcm;
    QVERIFY(!pcm.isEmpty());
    const auto originalPosition = player->editPosition();
    comparison->trigger();
    QVERIFY(window.isComparisonActive());
    QVERIFY(player->hasEditReview());
    QVERIFY(action(window, "edit.configureEditReview")->isEnabled());
    QCOMPARE(player->editPosition(), originalPosition);
    QCOMPARE(window.compareSession()->audioMode(), playback::CompareAudioMode::EditMix);
    QCOMPARE(window.compareSession()->sourceBId(), window.project()->entries().at(3).id);
    QTRY_VERIFY(window.compareVideoLane()->isReady());
    auto* review = window.findChild<ui::EditReviewBar*>();
    QVERIFY(review && review->isVisible());
    QTRY_COMPARE(review->companionPath(), player->editPath());
    review->cycle(-1);
    QTRY_COMPARE(player->editPath().spans.size(), 2);
    player->seekFrame(15);
    QTRY_COMPARE(player->currentFrame(), 15);
    QTRY_COMPARE(window.compareVideoLane()->presentedFrameIndex(), 15);
    QSignalSpy presentedB(window.compareVideoLane(), &playback::CompareVideoLane::frameChanged);
    player->stepForward();
    QTRY_COMPARE(player->currentFrame(), 20);
    QTRY_COMPARE(window.compareVideoLane()->presentedFrameIndex(), 20);
    // Speculative pictures must not appear ahead of the selected frame.
    for (const auto& event : presentedB)
        QCOMPARE(qvariant_cast<media::VideoFrame>(event.first()).frameIndex, 20);
    QCOMPARE(player->editPosition(), 8);
    QCOMPARE(player->editAudio().pcm, pcm);
    auto* nudge = window.findChild<QSpinBox*>(QStringLiteral("CompareBOffsetFrames"));
    QVERIFY(nudge);
    nudge->setValue(1);
    QTRY_COMPARE(window.compareVideoLane()->presentedFrameIndex(), 21);
    QCOMPARE(player->editPosition(), 8);
    QCOMPARE(player->editAudio().pcm, pcm);
    nudge->setValue(0);
    auto* audio = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    QVERIFY(audio);
    audio->setCurrentIndex(audio->findData(int(playback::CompareAudioMode::SourceB)));
    QTRY_VERIFY(player->hasComparisonAudioOverride() && !player->hasEditReview());
    audio->setCurrentIndex(audio->findData(int(playback::CompareAudioMode::EditMix)));
    QTRY_VERIFY(!player->hasComparisonAudioOverride() && player->hasEditReview() && !player->editAudioPending());
    QCOMPARE(player->editAudio().pcm, pcm);
    QCOMPARE(player->editPath().spans.size(), 2);
    QTRY_COMPARE(player->editPosition(), 8);
    player->play();
    QTRY_VERIFY(player->isPlaying() && player->editPosition() > 0);
    player->pause();
    const auto prior = player->editPosition();
    comparison->trigger();
    QTRY_VERIFY(!window.isComparisonActive() && player->hasEditReview() && !player->editAudioPending());
    QCOMPARE(player->editPosition(), prior);
    QCOMPARE(player->editAudio().pcm, pcm);
    player->play();
    QTRY_VERIFY(window.project()->activeIndex() == 2 && occurrence->isVisible());
    player->pause();
    QVERIFY(!player->hasEditReview());
    QCOMPARE(occurrence->currentIndex(), -1);
    occurrence->setCurrentIndex(1);
    QTRY_VERIFY(player->hasEditReview() && !player->editAudioPending());
    QCOMPARE(player->editAudio().request.firstFrame, 58);
    QCOMPARE(player->editAudio().request.frames, 4);
    QVERIFY(player->editAudio().error.isEmpty());
}

QTEST_MAIN(TestEditReview)
#include "tst_editreview.moc"
