#include "media/MediaSource.h"
#include "annotation/AnnotationTypes.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace atk;

class TestProject : public QObject {
    Q_OBJECT
private slots:
    void stableIdentitySurvivesReorder();
    void noteAuthorsUseExactNamesAndStableTargets();
    void clipStatusRoundTripsAsVersion3();
    void roundTripReviewStateAndRelativePath();
    void missingMediaRemainsInProject();
    void rejectsMalformedAndUnsupportedFilesWithoutMutation();
    void removeCurrentChoosesNoImplicitIdentityAndDuplicatesAreAllowed();
    void relinkPreservesIdentityAndValidReviewState();
    void probeResultsRouteByStableIdentityAndToken();
    void loadsOriginalVersionOneSchemaWithoutDerivedMetadata();
    void saveAsPersistsDestinationNameWithoutMutatingSource();
    void failedSaveAsLeavesProjectIdentityAndDirtyStateUntouched();
    void normalSavePreservesExistingProjectName();
    void savePromptOnlyForReviewWork();
    void exportFolderRoundTripsBesideTheProject();
    void exportChoicesAndCategoriesRoundTrip();
    void reorderKeepsTheLoadedClip();
    void stillHoldRoundTripsPerSource();
    void stillWithoutSavedHoldUsesLoadDefault();
    void malformedStillHoldRejectsProject();
    void relinkKeepsStillHold();
    void sequenceRoundTripsAsOnePath();
    void malformedSequenceRejectsProject();
    void relinkSequenceKeepsRate();
};

namespace {
QString writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return {};
    file.write(bytes);
    return path;
}

QString stillProjectJson(const QString& stillObject)
{
    return QStringLiteral(R"({"format":"ATKProject","version":1,"name":"S","sources":[
        {"id":"6f1c2a52-6a8f-4d4e-9b8e-0d1f0e2a3b4c","path":"still.png",
         "review":{"bookmarks":[]}%1}]})").arg(stillObject);
}
} // namespace

void TestProject::noteAuthorsUseExactNamesAndStableTargets()
{
    project::Project project;
    const auto before = QStringLiteral("Kim");
    const auto after = QStringLiteral("Reviewer");
    for (int i = 0; i < 2; ++i) {
        project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("clip.mp4")));
        annotation::FrameAnnotation frame;
        frame.frame = 12;
        frame.mediaTimeUs = 517240;
        frame.notes = {{1, QStringLiteral("first"), before, 2171, true},
                       {2, QStringLiteral("second"), after, 2172, false},
                       {3, QStringLiteral("third"), QStringLiteral("kim"), 2173, false},
                       {4, QStringLiteral("fourth"), QStringLiteral("Kim A"), 2174, true},
                       {5, QStringLiteral("fifth"), {}, 2175, true}};
        project.mutableEntries()[i].annotations.setFrame(frame);
    }
    project.setModified(false);
    const auto original = project.entries().first().annotations.frame(12);
    const auto names = project.noteAuthors();
    QCOMPARE(names.size(), 5);
    QCOMPARE(names.value(QString{}).count(), 2);
    const auto targets = names.value(before);
    QCOMPARE(targets.count(), 2);
    QCOMPARE(targets.notesByClip.size(), 2);
    QSignalSpy changed(&project, &project::Project::annotationsChanged);
    QVERIFY(!project.changeNoteAuthors(targets, before, before));
    QVERIFY(!project.changeNoteAuthors(targets, before, QString(201, QLatin1Char('x'))));
    QVERIFY(!project.isModified());
    QVERIFY(project.changeNoteAuthors(targets, before, after));
    auto renamed = original;
    renamed.notes[0].author = after;
    for (const auto& entry : project.entries()) QCOMPARE(entry.annotations.frame(12), renamed);
    QCOMPARE(changed.size(), 2);
    QVERIFY(project.isModified());
    // Reused IDs and pre-existing destination authors must not be renamed on undo.
    renamed.notes[0].createdMsUtc++;
    const QUuid replacement = project.entries().first().id;
    project.mutableEntries()[0].annotations.setFrame(renamed);
    project.reorder({project.entries().last().id, replacement});
    QVERIFY(project.changeNoteAuthors(targets, after, before));
    QCOMPARE(changed.size(), 3);
    QCOMPARE(project.entries().first().annotations.frame(12), original);
    QCOMPARE(project.entries().last().annotations.frame(12), renamed);
    QVERIFY(!project.changeNoteAuthors(targets, after, before));
}

void TestProject::stillHoldRoundTripsPerSource()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const QString still = writeFile(directory.filePath(QStringLiteral("board.png")), "png");
    const QString video = writeFile(directory.filePath(QStringLiteral("clip.mp4")), "mp4");
    QVERIFY(!still.isEmpty() && !video.isEmpty());
    const QString projectPath = directory.filePath(QStringLiteral("stills.atkproj"));

    project::Project original;
    auto stillSource = std::make_shared<media::MediaSource>(still);
    stillSource->setImageOptions({72, {30000, 1001}});
    original.addSource(stillSource);
    original.addSource(std::make_shared<media::MediaSource>(video));
    timeline::Bookmark late; late.id = 3; late.frame = 70; late.endFrame = 70;
    original.mutableEntries()[0].bookmarks = {late};
    original.mutableEntries()[0].playbackRange = {10, 71, true};
    QVERIFY(project::ProjectSerializer::save(original, projectPath).ok);

    QFile saved(projectPath); QVERIFY(saved.open(QIODevice::ReadOnly));
    const auto sources = QJsonDocument::fromJson(saved.readAll()).object()
                             .value(QStringLiteral("sources")).toArray();
    const QJsonObject stillJson = sources.at(0).toObject().value(QStringLiteral("still")).toObject();
    QCOMPARE(stillJson.value(QStringLiteral("holdFrames")).toInt(), 72);
    QCOMPARE(stillJson.value(QStringLiteral("frameRate")).toObject()
                 .value(QStringLiteral("numerator")).toInt(), 30000);
    QCOMPARE(stillJson.value(QStringLiteral("frameRate")).toObject()
                 .value(QStringLiteral("denominator")).toInt(), 1001);
    // Video sources carry no hold.
    QVERIFY(!sources.at(1).toObject().contains(QStringLiteral("still")));

    // A different default hold -- a changed preference -- must not move the
    // saved still's extent, or bookmark 70 would fall off the end.
    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, projectPath, {20, {24, 1}}).ok);
    const auto& entry = loaded.entries().at(0);
    QCOMPARE(entry.source->imageOptions().holdFrames, int64_t{72});
    QCOMPARE(entry.source->imageOptions().frameRate, (media::FrameRate{30000, 1001}));
    QCOMPARE(entry.bookmarks, QVector<timeline::Bookmark>({late}));
    QCOMPARE(entry.playbackRange, timeline::PlaybackRange({10, 71, true}));
    QVERIFY(!loaded.isModified());
}

void TestProject::stillWithoutSavedHoldUsesLoadDefault()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    writeFile(directory.filePath(QStringLiteral("still.png")), "png");
    const QString path = writeFile(directory.filePath(QStringLiteral("old.atkproj")),
                                   stillProjectJson(QString()).toUtf8());
    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, path, {30, {24, 1}}).ok);
    QCOMPARE(loaded.entries().at(0).source->imageOptions().holdFrames, int64_t{30});

    // The default is normalized like any other hold.
    project::Project clamped;
    QVERIFY(project::ProjectSerializer::load(clamped, path, {2, {24, 1}}).ok);
    QCOMPARE(clamped.entries().at(0).source->imageOptions().holdFrames,
             media::ImageSourceOptions::kMinimumHoldFrames);
}

void TestProject::malformedStillHoldRejectsProject()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    writeFile(directory.filePath(QStringLiteral("still.png")), "png");
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("keep.mp4")));
    const QStringList invalid{
        QStringLiteral(R"(,"still":{"holdFrames":5,"frameRate":{"numerator":24,"denominator":1}})"),
        QStringLiteral(R"(,"still":{"holdFrames":48,"frameRate":{"numerator":24}})"),
        QStringLiteral(R"(,"still":{"holdFrames":48.5,"frameRate":{"numerator":24,"denominator":1}})"),
        QStringLiteral(R"(,"still":{"holdFrames":48,"frameRate":{"numerator":0,"denominator":1}})"),
        QStringLiteral(R"(,"still":"48")"),
    };
    for (const QString& still : invalid) {
        const QString path = writeFile(directory.filePath(QStringLiteral("bad.atkproj")),
                                       stillProjectJson(still).toUtf8());
        const auto result = project::ProjectSerializer::load(project, path);
        QVERIFY2(!result.ok, qPrintable(still));
        QVERIFY(result.errorMessage.contains(QStringLiteral("hold")));
        QCOMPARE(project.entries().size(), 1);
        QCOMPARE(project.entries().at(0).source->filePath(), QStringLiteral("keep.mp4"));
    }
}

void TestProject::sequenceRoundTripsAsOnePath()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    QDir root(directory.path()); QVERIFY(root.mkpath(QStringLiteral("renders")));
    for (int frame = 1001; frame <= 1003; ++frame)
        QVERIFY(!writeFile(root.filePath(QStringLiteral("renders/shot.%1.png").arg(frame)), "png").isEmpty());
    const QString pattern = root.filePath(QStringLiteral("renders/shot.%04d.png"));
    const QString projectPath = root.filePath(QStringLiteral("sequence.atkproj"));

    project::Project original;
    auto source = std::make_shared<media::MediaSource>(pattern);
    media::ImageSourceOptions options;
    options.frameRate = {24000, 1001};
    options.sequenceFirst = 1001;
    options.sequenceLast = 1003;
    source->setImageOptions(options);
    original.addSource(source);
    QCOMPARE(original.entries().at(0).displayName, QStringLiteral("shot.[1001-1003].png"));
    QVERIFY(project::ProjectSerializer::save(original, projectPath).ok);

    QFile saved(projectPath); QVERIFY(saved.open(QIODevice::ReadOnly));
    const QJsonObject json = QJsonDocument::fromJson(saved.readAll()).object()
                                 .value(QStringLiteral("sources")).toArray().at(0).toObject();
    // One relative path for the whole sequence, plus its range and own rate.
    QCOMPARE(json.value(QStringLiteral("path")).toString(), QStringLiteral("renders/shot.%04d.png"));
    QVERIFY(!json.contains(QStringLiteral("still")));
    const QJsonObject sequence = json.value(QStringLiteral("sequence")).toObject();
    QCOMPARE(sequence.value(QStringLiteral("firstFrame")).toInt(), 1001);
    QCOMPARE(sequence.value(QStringLiteral("lastFrame")).toInt(), 1003);
    QCOMPARE(sequence.value(QStringLiteral("frameRate")).toObject()
                 .value(QStringLiteral("numerator")).toInt(), 24000);

    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, projectPath, {48, {30, 1}}).ok);
    const auto& entry = loaded.entries().at(0);
    QVERIFY(entry.source->isImageSequence());
    options.sequenceReference = options.sequenceFirst; // stored range, no directory discovery
    QCOMPARE(entry.source->imageOptions(), options.normalized());
    QCOMPARE(entry.source->filePath(), QDir::cleanPath(pattern));
    QVERIFY(!entry.missing);

    // The missing-media check understands patterns: no frames, missing.
    for (int frame = 1001; frame <= 1003; ++frame)
        QVERIFY(QFile::remove(root.filePath(QStringLiteral("renders/shot.%1.png").arg(frame))));
    project::Project gone;
    QVERIFY(project::ProjectSerializer::load(gone, projectPath).ok);
    QVERIFY(gone.entries().at(0).missing);
}

void TestProject::malformedSequenceRejectsProject()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const QStringList invalid{
        QStringLiteral(R"({"format":"ATKProject","version":1,"sources":[{"id":"6f1c2a52-6a8f-4d4e-9b8e-0d1f0e2a3b4c","path":"s.%04d.png","sequence":{"firstFrame":9,"lastFrame":3,"frameRate":{"numerator":24,"denominator":1}}}]})"),
        QStringLiteral(R"({"format":"ATKProject","version":1,"sources":[{"id":"6f1c2a52-6a8f-4d4e-9b8e-0d1f0e2a3b4c","path":"s.%04d.png","sequence":{"firstFrame":1,"lastFrame":3}}]})"),
        QStringLiteral(R"({"format":"ATKProject","version":1,"sources":[{"id":"6f1c2a52-6a8f-4d4e-9b8e-0d1f0e2a3b4c","path":"clip.%04d.mov","sequence":{"firstFrame":1,"lastFrame":3,"frameRate":{"numerator":24,"denominator":1}}}]})"),
    };
    for (const QString& json : invalid) {
        project::Project project;
        const QString path = writeFile(directory.filePath(QStringLiteral("bad.atkproj")), json.toUtf8());
        const auto result = project::ProjectSerializer::load(project, path);
        QVERIFY2(!result.ok, qPrintable(json));
        QVERIFY(result.errorMessage.contains(QStringLiteral("sequence")));
    }
}

void TestProject::relinkSequenceKeepsRate()
{
    project::Project project;
    media::ImageSourceOptions options;
    options.frameRate = {25, 1};
    options.sequenceFirst = 1;
    options.sequenceLast = 50;
    auto sequence = std::make_shared<media::MediaSource>(QStringLiteral("v1/shot.%04d.exr"));
    sequence->setImageOptions(options);
    project.addSource(sequence);
    const QUuid id = project.entries().at(0).id;

    media::ImageSourceOptions rerender;
    rerender.sequenceFirst = 1;
    rerender.sequenceLast = 60;
    auto replacement = std::make_shared<media::MediaSource>(QStringLiteral("v2/shot.%04d.exr"));
    replacement->setImageOptions(rerender);
    QVERIFY(project.relinkSource(id, replacement, 60));
    const auto& relinked = project.entries().at(0).source->imageOptions();
    QCOMPARE(relinked.frameRate, (media::FrameRate{25, 1}));
    QCOMPARE(relinked.sequenceLast, int64_t{60});
}

void TestProject::relinkKeepsStillHold()
{
    project::Project project;
    auto still = std::make_shared<media::MediaSource>(QStringLiteral("board_v1.png"));
    still->setImageOptions({72, {24, 1}});
    project.addSource(still);
    timeline::Bookmark late; late.id = 1; late.frame = 70; late.endFrame = 70;
    project.mutableEntries()[0].bookmarks = {late};
    const QUuid id = project.entries().at(0).id;

    // The replacement arrives with some other hold; the source's own wins, so
    // the bookmark the review made at frame 70 survives.
    auto replacement = std::make_shared<media::MediaSource>(QStringLiteral("board_v2.png"));
    replacement->setImageOptions({48, {24, 1}});
    QVERIFY(project.relinkSource(id, replacement, 72));
    QCOMPARE(project.entries().at(0).source->imageOptions().holdFrames, int64_t{72});
    QCOMPARE(project.entries().at(0).bookmarks, QVector<timeline::Bookmark>({late}));

    // A video relinked to a still keeps the hold it was validated with.
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("clip.mp4")));
    const QUuid videoId = project.entries().at(1).id;
    auto stillForVideo = std::make_shared<media::MediaSource>(QStringLiteral("frame.png"));
    stillForVideo->setImageOptions({30, {24, 1}});
    QVERIFY(project.relinkSource(videoId, stillForVideo, 30));
    QCOMPARE(project.entries().at(1).source->imageOptions().holdFrames, int64_t{30});
}

void TestProject::saveAsPersistsDestinationNameWithoutMutatingSource()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    project::Project source;
    source.setName(QStringLiteral("Untitled"));
    source.setModified(true);
    const QString path = directory.filePath(QStringLiteral("MyProject.atkproj"));

    const auto result = project::ProjectSerializer::saveAs(source, path);
    QVERIFY2(result.ok, qPrintable(result.errorMessage));
    QCOMPARE(source.name(), QStringLiteral("Untitled"));
    QCOMPARE(source.filePath(), QString());
    QVERIFY(source.isModified());

    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, path).ok);
    QCOMPARE(loaded.name(), QStringLiteral("MyProject"));
    QCOMPARE(loaded.filePath(), QFileInfo(path).absoluteFilePath());
    QVERIFY(!loaded.isModified());
}

void TestProject::failedSaveAsLeavesProjectIdentityAndDirtyStateUntouched()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    project::Project source;
    source.setName(QStringLiteral("Original"));
    source.setFilePath(directory.filePath(QStringLiteral("Original.atkproj")));
    source.setModified(true);
    const QString originalPath = source.filePath();

    const auto result = project::ProjectSerializer::saveAs(source, directory.path());
    QVERIFY(!result.ok);
    QCOMPARE(source.name(), QStringLiteral("Original"));
    QCOMPARE(source.filePath(), originalPath);
    QVERIFY(source.isModified());
}

void TestProject::normalSavePreservesExistingProjectName()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    project::Project source;
    source.setName(QStringLiteral("Editorial Name"));
    const QString path = directory.filePath(QStringLiteral("DifferentFilename.atkproj"));
    QVERIFY(project::ProjectSerializer::save(source, path).ok);
    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, path).ok);
    QCOMPARE(loaded.name(), QStringLiteral("Editorial Name"));
}

void TestProject::loadsOriginalVersionOneSchemaWithoutDerivedMetadata()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString mediaPath = directory.filePath(QStringLiteral("clip.mp4"));
    QFile mediaFile(mediaPath);
    QVERIFY(mediaFile.open(QIODevice::WriteOnly));
    mediaFile.write("fixture");
    mediaFile.close();

    const QUuid sourceId = QUuid::createUuid();
    const QString projectPath = directory.filePath(QStringLiteral("legacy.atkproj"));
    QFile projectFile(projectPath);
    QVERIFY(projectFile.open(QIODevice::WriteOnly));
    projectFile.write(QStringLiteral(R"({
        "format":"ATKProject",
        "version":1,
        "name":"Legacy Review",
        "currentSourceId":"%1",
        "sources":[{
            "id":"%1",
            "path":"clip.mp4",
            "displayName":"Legacy Clip",
            "frameOffset":0,
            "playbackRange":{"enabled":true,"startFrame":3,"endFrame":12},
            "bookmarks":[]
        }]
    })").arg(sourceId.toString(QUuid::WithoutBraces)).toUtf8());
    projectFile.close();

    project::Project loaded;
    const auto result = project::ProjectSerializer::load(loaded, projectPath);
    QVERIFY2(result.ok, qPrintable(result.errorMessage));
    QCOMPARE(loaded.name(), QStringLiteral("Legacy Review"));
    QCOMPARE(loaded.entries().size(), 1);
    QCOMPARE(loaded.entries()[0].id, sourceId);
    QCOMPARE(loaded.currentSourceId(), sourceId);
    QCOMPARE(loaded.entries()[0].availability, project::SourceAvailability::Unknown);
    QVERIFY(!loaded.entries()[0].source->metadata().isValid());
    QVERIFY(!loaded.isModified());
}

void TestProject::probeResultsRouteByStableIdentityAndToken()
{
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("a.mp4")));
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("b.mp4")));
    const QUuid a = project.entries()[0].id;
    const QString path = project.entries()[0].source->filePath();
    project.setModified(false);
    QVERIFY(project.beginProbe(a, path, 10));
    project.moveSource(0, 1);
    project.setModified(false);
    media::MediaMetadata metadata; metadata.hasVideo = true; metadata.resolution = {1920, 1080};
    metadata.frameRate = media::FrameRate::fromInteger(24); metadata.durationUs = 1'000'000;
    QVERIFY(project.applyProbeResult(a, path, 10, metadata, {}, false));
    QCOMPARE(project.entries()[project.indexForId(a)].source->metadata().resolution, QSize(1920, 1080));
    QVERIFY(!project.isModified());
    QVERIFY(project.beginProbe(a, path, 11));
    QVERIFY(!project.applyProbeResult(a, path, 10, metadata, {}, false));
    project.setModified(false);
    QVERIFY(project.applyProbeResult(a, path, 11, {}, QStringLiteral("unsupported media"), false));
    QCOMPARE(project.entries()[project.indexForId(a)].availability, project::SourceAvailability::Error);
    QCOMPARE(project.entries()[project.indexForId(a)].source->filePath(), path);
    QVERIFY(!project.isModified());
    QVERIFY(project.beginProbe(a, path, 12));
    const int index = project.indexForId(a); project.removeSourceAt(index); project.setModified(false);
    QVERIFY(!project.applyProbeResult(a, path, 12, metadata, {}, false));
    QVERIFY(!project.isModified());

    project::SourceEntry replacementEntry;
    replacementEntry.id = a;
    replacementEntry.source = std::make_shared<media::MediaSource>(path);
    project.replace(QStringLiteral("Replacement project"), {}, {replacementEntry}, a);
    QVERIFY(!project.applyProbeResult(a, path, 12, metadata, {}, false));
    QVERIFY(!project.entries()[0].source->metadata().isValid());
    QVERIFY(!project.isModified());
}

void TestProject::relinkPreservesIdentityAndValidReviewState()
{
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("missing.mp4")));
    auto& entry = project.mutableEntries()[0]; entry.missing = true; entry.playbackRange = {10, 80, true};
    timeline::Bookmark valid; valid.id = 7; valid.frame = 20; valid.endFrame = 20;
    timeline::Bookmark invalid; invalid.id = 8; invalid.frame = 70; invalid.endFrame = 70;
    timeline::Bookmark partial; partial.id = 9; partial.type = timeline::BookmarkType::Range;
    partial.frame = 40; partial.endFrame = 70;
    timeline::Bookmark beyond; beyond.id = 10; beyond.type = timeline::BookmarkType::Range;
    beyond.frame = 60; beyond.endFrame = 80;
    entry.bookmarks = {valid, invalid, partial, beyond}; const QUuid id = entry.id;
    project.setModified(false);
    QVERIFY(project.relinkSource(id, std::make_shared<media::MediaSource>(QStringLiteral("replacement.mp4")), 50));
    QCOMPARE(project.entries()[0].id, id);
    partial.endFrame = 49;
    QCOMPARE(project.entries()[0].bookmarks, QVector<timeline::Bookmark>({valid, partial}));
    QCOMPARE(project.entries()[0].playbackRange, timeline::PlaybackRange({10, 49, true}));
    QVERIFY(project.isModified());
}

void TestProject::removeCurrentChoosesNoImplicitIdentityAndDuplicatesAreAllowed()
{
    project::Project project;
    const auto path = QStringLiteral("same.mp4");
    project.addSource(std::make_shared<media::MediaSource>(path));
    project.addSource(std::make_shared<media::MediaSource>(path));
    QCOMPARE(project.entries().size(), 2);
    QVERIFY(project.entries()[0].id != project.entries()[1].id);
    project.setActiveIndex(0);
    project.removeSourceAt(0);
    QCOMPARE(project.entries().size(), 1);
    QCOMPARE(project.activeIndex(), -1);
}

void TestProject::stableIdentitySurvivesReorder()
{
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("a.mp4")));
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("b.mp4")));
    project.setActiveIndex(0);
    const QUuid id = project.currentSourceId();
    project.moveSource(0, 1);
    QCOMPARE(project.currentSourceId(), id);
    QCOMPARE(project.activeIndex(), 1);
    QVERIFY(project.isModified());
}

void TestProject::roundTripReviewStateAndRelativePath()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    QDir root(directory.path()); QVERIFY(root.mkpath(QStringLiteral("clips")));
    const QString mediaPath = root.filePath(QStringLiteral("clips/a.mp4"));
    QFile media(mediaPath); QVERIFY(media.open(QIODevice::WriteOnly)); media.write("fixture"); media.close();
    const QString projectPath = root.filePath(QStringLiteral("review.atkproj"));

    project::Project original;
    original.setName(QStringLiteral("Review"));
    original.addSource(std::make_shared<media::MediaSource>(mediaPath));
    auto& entry = original.mutableEntries()[0];
    entry.playbackRange = {12, 96, true};
    timeline::Bookmark point; point.id = 41; point.frame = 24; point.endFrame = 24;
    point.name = QStringLiteral("Contact"); point.note = QStringLiteral("Check foot"); point.colorIndex = 2;
    timeline::Bookmark range; range.id = 42; range.type = timeline::BookmarkType::Range;
    range.frame = 40; range.endFrame = 52; range.name = QStringLiteral("Arc");
    entry.bookmarks = {point, range};
    const QUuid sourceId = entry.id;
    QVERIFY(project::ProjectSerializer::save(original, projectPath).ok);

    QFile saved(projectPath); QVERIFY(saved.open(QIODevice::ReadOnly));
    const auto rootJson = QJsonDocument::fromJson(saved.readAll()).object();
    QCOMPARE(rootJson.value(QStringLiteral("format")).toString(), QStringLiteral("ATKProject"));
    QCOMPARE(rootJson.value(QStringLiteral("version")).toInt(), 1);
    QVERIFY(!rootJson.value(QStringLiteral("sources")).toArray().first().toObject()
                 .value(QStringLiteral("path")).toString().contains(QLatin1Char(':')));

    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, projectPath).ok);
    QCOMPARE(loaded.entries().size(), 1);
    QCOMPARE(loaded.entries()[0].id, sourceId);
    QCOMPARE(loaded.entries()[0].playbackRange, timeline::PlaybackRange({12, 96, true}));
    QCOMPARE(loaded.entries()[0].bookmarks, QVector<timeline::Bookmark>({point, range}));
    QVERIFY(!loaded.entries()[0].missing);
    QVERIFY(!loaded.isModified());
}

void TestProject::missingMediaRemainsInProject()
{
    QTemporaryDir directory;
    const QString projectPath = directory.filePath(QStringLiteral("missing.atkproj"));
    project::Project source;
    source.addSource(std::make_shared<media::MediaSource>(directory.filePath(QStringLiteral("gone.mp4"))));
    QVERIFY(project::ProjectSerializer::save(source, projectPath).ok);
    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, projectPath).ok);
    QCOMPARE(loaded.entries().size(), 1);
    QVERIFY(loaded.entries()[0].missing);
}

void TestProject::rejectsMalformedAndUnsupportedFilesWithoutMutation()
{
    QTemporaryDir directory;
    project::Project project;
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("keep.mp4")));
    const int originalCount = project.entries().size();
    QFile malformed(directory.filePath(QStringLiteral("bad.atkproj")));
    QVERIFY(malformed.open(QIODevice::WriteOnly)); malformed.write("{"); malformed.close();
    QVERIFY(!project::ProjectSerializer::load(project, malformed.fileName()).ok);
    QCOMPARE(project.entries().size(), originalCount);
    QFile newer(directory.filePath(QStringLiteral("new.atkproj")));
    QVERIFY(newer.open(QIODevice::WriteOnly));
    newer.write(R"({"format":"ATKProject","version":99,"sources":[]})"); newer.close();
    const auto result = project::ProjectSerializer::load(project, newer.fileName());
    QVERIFY(!result.ok); QVERIFY(result.errorMessage.contains(QStringLiteral("newer")));
    QCOMPARE(project.entries().size(), originalCount);
}

void TestProject::savePromptOnlyForReviewWork()
{
    project::Project project;
    QVERIFY(!project.needsSavePrompt());

    // Watching one video is not work to save, even though the session changed.
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("a.mp4")));
    project.mutableEntries()[0].playbackRange = {10, 20, true};
    QVERIFY(project.isModified());
    QVERIFY(!project.needsSavePrompt());

    // Bookmarks are.
    timeline::Bookmark note; note.id = 1; note.frame = 5; note.endFrame = 5;
    project.mutableEntries()[0].bookmarks = {note};
    QVERIFY(project.needsSavePrompt());
    project.mutableEntries()[0].bookmarks.clear();
    QVERIFY(!project.needsSavePrompt());

    // So is a playlist.
    project.addSource(std::make_shared<media::MediaSource>(QStringLiteral("b.mp4")));
    QVERIFY(project.needsSavePrompt());
    project.removeSourceAt(1);
    QVERIFY(!project.needsSavePrompt());

    // A saved project asks only when its content differs from the file.
    project.setFilePath(QStringLiteral("review.atkproj"));
    QVERIFY(project.needsSavePrompt()); // never actually saved yet
    project.setModified(false);         // saved: matches the file now
    QVERIFY(!project.needsSavePrompt());
    project.mutableEntries()[0].playbackRange = {0, 40, true}; // watching / zooming
    project.setModified(true);
    QVERIFY(!project.needsSavePrompt());
    project.mutableEntries()[0].bookmarks = {note};            // real review work
    QVERIFY(project.needsSavePrompt());
    project.mutableEntries()[0].bookmarks.clear();             // back to what is saved
    QVERIFY(!project.needsSavePrompt());
    annotation::FrameAnnotation drawn;
    drawn.frame = 3;
    drawn.notes = {{1, QStringLiteral("note"), QString(), 0, false}};
    annotation::SourceAnnotations annotations;
    annotations.setFrame(drawn);
    project.mutableEntries()[0].annotations = annotations;     // notes count too
    QVERIFY(project.needsSavePrompt());
}

void TestProject::clipStatusRoundTripsAsVersion3()
{
    QTemporaryDir directory;
    project::Project original;
    original.addSource(std::make_shared<media::MediaSource>(directory.filePath(QStringLiteral("a.mov"))));
    original.addSource(std::make_shared<media::MediaSource>(directory.filePath(QStringLiteral("b.mov"))));
    const QUuid first = original.entries()[0].id;

    // Setting a status is a change; setting the same one again is not.
    QSignalSpy changed(&original, &project::Project::clipStatusChanged);
    original.setModified(false);
    QVERIFY(original.setClipStatus(first, project::ClipStatus::NeedsChanges));
    QCOMPARE(changed.count(), 1);
    QVERIFY(original.isModified());
    QVERIFY(!original.setClipStatus(first, project::ClipStatus::NeedsChanges));
    QVERIFY(!original.setClipStatus(QUuid::createUuid(), project::ClipStatus::Approved));
    QCOMPARE(changed.count(), 1);

    auto versionOf = [](const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return -1;
        return QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("version")).toInt();
    };
    const QString path = directory.filePath(QStringLiteral("status.atkproj"));
    QVERIFY(project::ProjectSerializer::save(original, path).ok);
    // Older builds must refuse it rather than drop the statuses and save over them.
    QCOMPARE(versionOf(path), 3);

    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, path).ok);
    QCOMPARE(loaded.entries()[0].status, project::ClipStatus::NeedsChanges);
    QCOMPARE(loaded.entries()[1].status, project::ClipStatus::NotReviewed);

    // Back to all "not reviewed": nothing to protect, so the oldest version.
    QVERIFY(loaded.setClipStatus(first, project::ClipStatus::NotReviewed));
    QVERIFY(project::ProjectSerializer::save(loaded, path).ok);
    QCOMPARE(versionOf(path), 1);

    QCOMPARE(project::clipStatusFromKey(QStringLiteral("approved")), project::ClipStatus::Approved);
    QCOMPARE(project::clipStatusFromKey(QStringLiteral("someday")), project::ClipStatus::NotReviewed);
    for (auto status : {project::ClipStatus::NotReviewed, project::ClipStatus::InReview,
                        project::ClipStatus::NeedsChanges, project::ClipStatus::Approved})
        QCOMPARE(project::clipStatusFromKey(project::clipStatusKey(status)), status);
}

QTEST_MAIN(TestProject)
void TestProject::exportFolderRoundTripsBesideTheProject()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    QDir root(directory.path());
    QVERIFY(root.mkpath(QStringLiteral("exports")));
    QVERIFY(root.mkpath(QStringLiteral("review")));
    const QString projectPath = root.filePath(QStringLiteral("review/review.atkproj"));

    project::Project original;
    original.addSource(std::make_shared<media::MediaSource>(root.filePath(QStringLiteral("a.mp4"))));
    QVERIFY(original.exportFolder().isEmpty());
    // Not set: no key, so older files and builds see nothing new.
    QVERIFY(project::ProjectSerializer::save(original, projectPath).ok);
    {
        QFile saved(projectPath); QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(!QJsonDocument::fromJson(saved.readAll()).object().contains(QStringLiteral("exportFolder")));
    }

    // Inside the project folder: stored relative, so the review folder moves as one.
    const QString inside = root.filePath(QStringLiteral("review"));
    original.setFilePath(projectPath);
    original.setModified(false);
    original.setExportFolder(inside);
    QVERIFY(original.isModified());
    QVERIFY(original.needsSavePrompt()); // a saved project asks: the setting is not in the file yet
    QVERIFY(project::ProjectSerializer::save(original, projectPath).ok);
    {
        QFile saved(projectPath); QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(saved.readAll()).object().value(QStringLiteral("exportFolder")).toString(),
                 QStringLiteral("."));
    }
    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, projectPath).ok);
    QCOMPARE(loaded.exportFolder(), QDir::cleanPath(inside));
    QVERIFY(!loaded.isModified());

    // Outside it: stored absolute.
    const QString outside = root.filePath(QStringLiteral("exports"));
    original.setExportFolder(outside);
    QVERIFY(project::ProjectSerializer::save(original, projectPath).ok);
    QVERIFY(project::ProjectSerializer::load(loaded, projectPath).ok);
    QCOMPARE(loaded.exportFolder(), QDir::cleanPath(outside));

    // Cleared, and a new project starts without one.
    original.setExportFolder(QString());
    QVERIFY(original.exportFolder().isEmpty());
    loaded.replace(QStringLiteral("Untitled"), QString(), {}, QUuid{});
    QVERIFY(loaded.exportFolder().isEmpty());
}

void TestProject::exportChoicesAndCategoriesRoundTrip()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const QString projectPath = directory.filePath(QStringLiteral("review.atkproj"));
    project::Project original;
    original.addSource(std::make_shared<media::MediaSource>(directory.filePath(QStringLiteral("a.mp4"))));
    original.addSource(std::make_shared<media::MediaSource>(directory.filePath(QStringLiteral("b.mp4"))));
    QVERIFY(!original.exportBurnIns());
    QVERIFY(project::ProjectSerializer::save(original, projectPath).ok);
    {
        // Nothing kept: no keys, so older files and builds see nothing new.
        QFile saved(projectPath); QVERIFY(saved.open(QIODevice::ReadOnly));
        const QJsonObject root = QJsonDocument::fromJson(saved.readAll()).object();
        QVERIFY(!root.contains(QStringLiteral("exportOptions")));
        QVERIFY(!root.contains(QStringLiteral("categories")));
    }
    original.setFilePath(projectPath);
    original.setModified(false);

    exporter::ExportBurnIns choices;
    choices.frameNumber = true;
    choices.annotations = true;
    choices.annotationNotes = true;
    choices.annotationHoldFrames = 24;
    choices.tracingPaperPercent = 25;
    original.setExportBurnIns(choices);
    QVERIFY(original.needsSavePrompt()); // not in the file yet
    QVERIFY(original.setClipCategory(original.entries().at(1).id, QStringLiteral(" Section A ")));
    QCOMPARE(original.categories(), QStringList{QStringLiteral("Section A")});
    original.setCategories({QStringLiteral("Section A"), QStringLiteral("Section B"), QStringLiteral("section b")});
    QCOMPARE(original.categories(), (QStringList{QStringLiteral("Section A"), QStringLiteral("Section B")}));
    // An existing name in another case files under the existing spelling.
    QVERIFY(original.setClipCategory(original.entries().at(0).id, QStringLiteral("SECTION B")));
    QCOMPARE(original.entries().at(0).category, QStringLiteral("Section B"));
    QVERIFY(project::ProjectSerializer::save(original, projectPath).ok);

    project::Project loaded;
    QVERIFY(project::ProjectSerializer::load(loaded, projectPath).ok);
    QVERIFY(loaded.exportBurnIns());
    QCOMPARE(*loaded.exportBurnIns(), choices);
    QCOMPARE(loaded.categories(), (QStringList{QStringLiteral("Section A"), QStringLiteral("Section B")}));
    QCOMPARE(loaded.entries().at(0).category, QStringLiteral("Section B"));
    QCOMPARE(loaded.entries().at(1).category, QStringLiteral("Section A"));
    QVERIFY(!loaded.needsSavePrompt());

    // Removing a category takes it off its clips.
    loaded.setCategories({QStringLiteral("Section B")});
    QVERIFY(loaded.entries().at(1).category.isEmpty());
    QVERIFY(loaded.needsSavePrompt());

    // Opening a clip on its own starts from the defaults again.
    loaded.clear();
    QVERIFY(!loaded.exportBurnIns());
    QVERIFY(loaded.exportFolder().isEmpty());
    QVERIFY(loaded.categories().isEmpty());
    // As does a new review.
    original.replace(QStringLiteral("Untitled"), QString(), {}, QUuid{});
    QVERIFY(!original.exportBurnIns());
}

void TestProject::reorderKeepsTheLoadedClip()
{
    project::Project project;
    for (const char* name : {"a.mp4", "b.mp4", "c.mp4"})
        project.addSource(std::make_shared<media::MediaSource>(QString::fromLatin1(name)));
    const QUuid a = project.entries().at(0).id, b = project.entries().at(1).id, c = project.entries().at(2).id;
    project.setActiveIndex(1);
    project.setModified(false);
    QSignalSpy changed(&project, &project::Project::entriesChanged);

    QVERIFY(!project.reorder({a, b}));    // must name every clip
    QVERIFY(!project.reorder({a, a, b})); // once each
    QVERIFY(!project.reorder({a, b, QUuid::createUuid()}));
    QCOMPARE(changed.count(), 0);
    QVERIFY(project.reorder({a, b, c})); // same order: no change
    QVERIFY(!project.isModified());

    QVERIFY(project.reorder({c, a, b}));
    QCOMPARE(project.entries().at(0).id, c);
    QCOMPARE(project.entries().at(2).id, b);
    QCOMPARE(project.activeIndex(), 2); // b is still the loaded clip
    QCOMPARE(project.currentSourceId(), b);
    QVERIFY(project.isModified());
    QCOMPARE(changed.count(), 1);
}

#include "tst_project.moc"
