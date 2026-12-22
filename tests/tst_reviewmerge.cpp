#include "annotation/AnnotationStore.h"
#include "annotation/ReviewLayers.h"
#include "project/MediaRelink.h"
#include "project/ReviewMerge.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using namespace atk;
using namespace atk::annotation;
using namespace atk::project;

namespace {

AnnotationItem line(const QString& author, quint64 id)
{
    AnnotationItem item;
    item.author = author;
    item.tool = AnnotationTool::Pen;
    item.id = id;
    item.points = {{0.1f, 0.5f}, {0.9f, 0.5f}};
    return item;
}

SourceEntry clip(const QString& path, const QString& author, bool legacy = false)
{
    SourceEntry entry;
    entry.source = std::make_shared<media::MediaSource>(path);
    entry.displayName = QStringLiteral("same display name");
    entry.frameOffset = 2;
    entry.playbackRange = {1, 24, true};
    entry.leaderFrames = 8;
    FrameAnnotation frame;
    frame.frame = 9;
    frame.mediaTimeUs = 375000;
    QImage picture(80, 48, QImage::Format_RGB32);
    picture.fill(Qt::cyan);
    AnnotationItem item;
    item.tool = AnnotationTool::Image;
    item.image = AnnotationImage::fromImage(picture);
    item.points = {{0.1f, 0.2f}, {0.8f, 0.9f}};
    item.rotation = 23;
    item.opacity = 0.4;
    item.id = 1;
    item.author = author;
    FrameNote note{2, QStringLiteral("Check ") + author, author, 123456789, true};
    if (!legacy) {
        item.reviewId = QUuid::createUuid();
        note.reviewId = QUuid::createUuid();
    }
    frame.items = {item};
    frame.notes = {note};
    entry.annotations.setFrame(frame);
    return entry;
}

QByteArray bytes(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

ReviewMergePlan plan(const Project& project, const QVector<ReviewInput>& inputs, const ReviewMergeOptions& options = {})
{
    return planReviewMerge(project.entries(), project.lockedAuthors(), project.categories(), inputs, options);
}

} // namespace

class TestReviewMerge : public QObject {
    Q_OBJECT
private slots:
    void mergeAndRecover();
    void legacyCopiesAndDivergence();
    void matchNamesAndResolveAmbiguity();
    void authorsHoldsAndEditGuards();
    void limitsAndCorruption();
};

void TestReviewMerge::mergeAndRecover()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("review-test-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString a = dir.filePath(QStringLiteral("A.atkproj"));
    const QString b = dir.filePath(QStringLiteral("B.atkproj"));
    const QString out = dir.filePath(QStringLiteral("merged.atkproj"));
    const auto shot = dir.filePath(QStringLiteral("C001_T1.mov"));
    const auto other = dir.filePath(QStringLiteral("C002.mov"));
    const auto offline = QStringLiteral("//old-nas.invalid/collection/C003.mp4");
    for (const auto& path : {shot, other}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly)); // deliberately not a decodable movie
    }
    Project first, second, dest;
    first.replace({}, {}, {clip(shot, "A"), clip(other, "A")}, {});
    second.replace({}, {}, {clip(dir.filePath("another/c001_T1.MP4"), "B"), clip(offline, "B")}, {});
    QVERIFY(ProjectSerializer::save(first, a).ok);
    QVERIFY(ProjectSerializer::save(second, b).ok);
    const auto oldA = bytes(a);
    const auto oldB = bytes(b);

    QVector<ReviewInput> inputs;
    QVERIFY(readReviewInputs(inputs, {a, b}, {}).ok);
    QCOMPARE(inputs.size(), 2);
    QVERIFY(inputs[0].document.entries[0].isMissing()); // even a file present locally
    QVERIFY(!readReviewInputs(inputs, {b, a}, {}, [] { return true; }).ok);
    QCOMPARE(inputs[0].document.filePath, a);
    QCOMPARE(plan(dest, inputs).offline, 3);
    checkLocalReviewPaths(inputs);
    const auto preview = plan(dest, inputs);
    QVERIFY2(preview.ready(), qPrintable(preview.error));
    QCOMPARE(preview.change.additions.size(), 3);
    QCOMPARE(preview.merged, 1);
#ifdef Q_OS_WIN
    QCOMPARE(preview.offline, 1);
#endif
    QVERIFY(dest.entries().isEmpty());
    QVERIFY(!dest.isModified());
    AnnotationStore edits;
    edits.pushProjectEdit(QStringLiteral("Merge"), [&](bool forward) {
        return dest.applyReviewMerge(preview.change, forward);
    });
    QCOMPARE(dest.entries().size(), 3);
    QVERIFY(dest.needsSavePrompt());
    QVERIFY(dest.lockedAuthors().contains("A") && dest.lockedAuthors().contains("B"));
    const auto merged = dest.entries()[0];
    const auto frame = merged.annotations.frame(9);
    QCOMPARE(frame.notes.size(), 2);
    QCOMPARE(frame.items.size(), 2);
    QCOMPARE(frame.items[0].author, QStringLiteral("A"));
    QCOMPARE(frame.items[1].author, QStringLiteral("B"));
    QCOMPARE(frame.items[1].rotation, 23.);
    QCOMPARE(frame.items[1].opacity, 0.4);
    QCOMPARE(frame.notes[1].author, QStringLiteral("B"));
    QCOMPARE(frame.notes[1].createdMsUtc, 123456789);
    QVERIFY(frame.notes[1].resolved);
    QVERIFY(frame.notes[0].id != frame.notes[1].id);
    QCOMPARE(frame.items[0].image.pixels().cacheKey(), frame.items[1].image.pixels().cacheKey());
    QCOMPARE(merged.source->filePath(), shot);
    QCOMPARE(dest.entries()[1].source->filePath(), other);
    QVERIFY(dest.entries()[2].reviewOffline);
    QVERIFY(edits.undo());
    QVERIFY(dest.entries().isEmpty() && dest.lockedAuthors().isEmpty());
    QVERIFY(edits.redo());
    QCOMPARE(dest.entries()[0].annotations, merged.annotations);

    QVERIFY(ProjectSerializer::save(dest, out).ok);
    const auto root = QJsonDocument::fromJson(bytes(out)).object();
    QCOMPARE(root["version"].toInt(), 9);
    QCOMPARE(root["annotationImages"].toObject().size(), 1);
    Project loaded;
    QVERIFY(ProjectSerializer::load(loaded, out).ok);
    QCOMPARE(loaded.lockedAuthors(), dest.lockedAuthors());
    QCOMPARE(loaded.entries()[0].annotations.frame(9), frame);
    QVERIFY(loaded.entries()[2].isMissing());
    QCOMPARE(loaded.entries()[2].source->filePath(), offline);
    const auto repeated = plan(loaded, inputs);
    QCOMPARE(repeated.duplicates, 8);
    QVERIFY(!repeated.ready() && repeated.change.empty());
    const auto before = loaded.entries()[2].annotations;
    QFile local(dir.filePath("C003.mp4"));
    QVERIFY(local.open(QIODevice::WriteOnly));
    local.close();
    auto targets = planRelink(loaded.entries(), 2, local.fileName(), {});
    QCOMPARE(targets.size(), 1);
    auto& target = targets.first();
    target.metadata.filePath = target.path;
    target.metadata.hasVideo = true;
    target.metadata.frameCount = 48;
    QCOMPARE(loaded.recoverMissingMedia(targets).size(), 1);
    QVERIFY(!loaded.entries()[2].reviewOffline);
    QCOMPARE(loaded.entries()[2].annotations, before);
    QVERIFY(ProjectSerializer::save(loaded, out).ok);
    QVERIFY(ProjectSerializer::load(loaded, out).ok);
    QVERIFY(!loaded.entries()[2].isMissing());
    QCOMPARE(loaded.entries()[2].annotations, before);
    QCOMPARE(bytes(a), oldA);
    QCOMPARE(bytes(b), oldB);
}

void TestReviewMerge::legacyCopiesAndDivergence()
{
    QTemporaryDir dir;
    Project parent, dest;
    const auto old = dir.filePath("old.atkproj");
    const auto other = dir.filePath("copy.atkproj");
    const auto saved = dir.filePath("merged.atkproj");
    auto legacy = clip(dir.filePath("scene.mov"), {}, true);
    auto frame = legacy.annotations.frame(9);
    frame.notes[0].author = "Original";
    legacy.annotations.setFrame(frame);
    parent.replace({}, {}, {legacy}, {});
    QVERIFY(ProjectSerializer::save(parent, old).ok);
    QVERIFY(ProjectSerializer::saveAs(parent, other).ok);
    QCOMPARE(QJsonDocument::fromJson(bytes(old)).object()["version"].toInt(), 8);
    QVector<ReviewInput> files;
    QVERIFY(readReviewInputs(files, {old, other}, {}).ok);
    for (auto& file : files) file.anonymousAuthor = "Director";
    auto preview = plan(dest, files);
    QCOMPARE(preview.duplicates, 2);
    QVERIFY(dest.applyReviewMerge(preview.change, true));
    QCOMPARE(dest.entries().first().annotations.frame(9).items.first().author, QStringLiteral("Director"));
    QCOMPARE(dest.entries().first().annotations.frame(9).notes.first().author, QStringLiteral("Original"));
    QVERIFY(ProjectSerializer::save(dest, saved).ok);
    QVERIFY(ProjectSerializer::load(dest, saved).ok);
    QCOMPARE(plan(dest, files).duplicates, 4);

    auto& altered = files[1].document.entries[0];
    frame.notes[0].text = QStringLiteral("Second opinion");
    altered.annotations.setFrame(frame);
    preview = plan(dest, files);
    QCOMPARE(preview.conflicts, 1);
    QCOMPARE(preview.pending, 1);
    QVERIFY(!preview.ready());
    ReviewMergeOptions options;
    options.conflicts[1] = ReviewConflict::KeepDestination;
    QVERIFY(plan(dest, files, options).change.empty());
    options.conflicts[1] = ReviewConflict::KeepBoth;
    preview = plan(dest, files, options);
    QVERIFY(preview.ready());
    QVERIFY(dest.applyReviewMerge(preview.change, true));
    const auto merged = dest.entries().first().annotations.frame(9);
    QCOMPARE(merged.notes.size(), 2);
    QCOMPARE(merged.items.size(), 1);
    QVERIFY(merged.notes[0].reviewId != merged.notes[1].reviewId);
    QVERIFY(ProjectSerializer::save(dest, saved).ok);
    QVERIFY(ProjectSerializer::load(dest, saved).ok);
    QCOMPARE(plan(dest, files).duplicates, 4);
    QCOMPARE(plan(dest, files).pending, 0);
    // Same local number but independently created in another legacy clip.
    altered.id = QUuid::createUuid();
    preview = plan(dest, files);
    QCOMPARE(preview.rows.last().comments, 1);
    QCOMPARE(preview.rows.last().drawings, 1);
}

void TestReviewMerge::matchNamesAndResolveAmbiguity()
{
    auto base = clip("/first/ABC.C001_T1.mov", "Host");
    base.footageMarkers.change({}, timeline::FootageMarker{5, 7});
    auto duplicate = clip("/second/ABC.C001_T1.mov", "Host");
    auto incoming = clip("/third/abc.c001_t1.MP4", "B");
    auto empty = clip("/third/empty.mp4", "B");
    empty.annotations.clear();
    Project dest;
    dest.replace({}, QStringLiteral("existing.atkproj"), {base, duplicate}, duplicate.id);
    ReviewInput input;
    input.document.entries = {incoming, clip("/third/ABC.C001_T2.mov", "B"), empty};
    ReviewMergeOptions options;
    QCOMPARE(reviewFileKey(base, options), QStringLiteral("abc.c001_t1"));
    auto preview = plan(dest, {input}, options);
    QCOMPARE(preview.pending, 1);
    QCOMPARE(preview.rows.size(), 2);
    QCOMPARE(preview.rows[0].candidates.size(), 2);
    QVERIFY(!preview.ready());
    QCOMPARE(dest.entries().first().annotations, base.annotations);
    options.ignoreExtension = false;
    QCOMPARE(plan(dest, {input}, options).change.additions.size(), 2);
    options.ignoreExtension = true;
    options.caseSensitive = true;
    QCOMPARE(plan(dest, {input}, options).change.additions.size(), 2);
    options.caseSensitive = false;
    options.includeEmpty = true;
    options.choices.insert(0, 0);
    preview = plan(dest, {input}, options);
    QVERIFY(preview.ready());
    QCOMPARE(preview.change.additions.size(), 2);
    QVERIFY(dest.applyReviewMerge(preview.change, true));
    QCOMPARE(dest.currentSourceId(), duplicate.id);
    QCOMPARE(dest.entries().first().source, base.source);
    QCOMPARE(dest.entries().first().playbackRange, base.playbackRange);
    QCOMPARE(dest.entries().first().footageMarkers, base.footageMarkers);
    QCOMPARE(dest.entries().first().leaderFrames, base.leaderFrames);
    QCOMPARE(dest.entries().first().displayName, base.displayName);
    QCOMPARE(dest.entries().first().annotations.frame(9).notes.size(), 2);
    QCOMPARE(dest.entries()[1].annotations, duplicate.annotations);
    QVERIFY(dest.applyReviewMerge(preview.change, false));
    QCOMPARE(dest.entries().size(), 2);
    QCOMPARE(dest.entries().first().annotations, base.annotations);
    QVERIFY(!dest.needsSavePrompt());
    QVERIFY(dest.applyReviewMerge(preview.change, true));
    dest.mutableEntries().last().annotations.setFrame(base.annotations.frame(9));
    QVERIFY(!dest.applyReviewMerge(preview.change, false)); // don't drop later work
    QCOMPARE(dest.entries().size(), 4);
}

void TestReviewMerge::authorsHoldsAndEditGuards()
{
    AnnotationStore store;
    store.setPostingAuthor("A");
    const auto id = store.addItem(2, 0, line({}, 0));
    QVERIFY(id);
    const auto a = store.frame(2).items[0];
    QVERIFY(!a.reviewId.isNull());
    QCOMPARE(a.author, QStringLiteral("A"));
    QVERIFY(store.addNote(2, 0, {0, "A note"}));
    store.setPostingAuthor("B");
    QVERIFY(store.addItem(2, 0, line({}, 0)));
    QVERIFY(store.addItem(8, 0, line({}, 0)));
    auto changed = a;
    changed.color = Qt::blue;
    changed.author = "B";
    QVERIFY(store.replaceItem(2, changed));
    QCOMPARE(store.frame(2).items[0].author, QStringLiteral("A"));
    QCOMPARE(store.frame(2).items[0].reviewId, a.reviewId);
    AnnotationView view;
    view.reset(store.annotations(), {});
    const auto shown = view.at(10, true);
    QCOMPARE(shown.frame.items.size(), 2);
    QCOMPARE(shown.origins.value("A"), 2);
    QCOMPARE(shown.origins.value("B"), 8);
    QVERIFY(shown.frame.notes.isEmpty());
    QVERIFY(view.at(10, false).frame.isEmpty());
    ReviewLayers layers;
    layers.hidden.insert("B");
    layers.locked.insert("A");
    store.setLayers(layers);
    view.reset(store.annotations(), layers.visible());
    QCOMPARE(view.at(10, true).frame.items.size(), 1);
    const auto snapshot = store.annotations();
    QVERIFY(!store.clearFrame(2));
    QVERIFY(!store.removeItem(2, id));
    QVERIFY(!store.clearAll());
    QVERIFY(!store.moveFrameContent(2, 4, 0, false));
    QVERIFY(!store.eraseDiscs(2, {{0.5, 0.5}}, 30, {1920, 1080}, EraserMode::WholeStroke));
    QVERIFY(!store.addItem(2, 0, line({}, 0)));
    QCOMPARE(store.annotations(), snapshot);
    layers.hidden.clear();
    store.setLayers(layers);
    QVERIFY(store.moveFrameContent(2, 4, 0, false));
    QCOMPARE(store.frame(2).items.size(), 1);
    QCOMPARE(store.frame(2).notes.size(), 1);
    QCOMPARE(store.frame(4).items[0].author, QStringLiteral("B"));
    QVERIFY(store.undo());
    QCOMPARE(store.annotations(), snapshot);
    QVERIFY(!store.pasteContent(4, 0, {a}, {}).isEmpty());
    QCOMPARE(store.frame(4).items.first().author, QStringLiteral("B"));
    QVERIFY(store.frame(4).items.first().reviewId != a.reviewId);
    QVERIFY(store.eraseDiscs(2, {{0.5, 0.5}}, 30, {1920, 1080}, EraserMode::WholeStroke));
    QCOMPARE(store.frame(2).items.size(), 1);
    QCOMPARE(store.frame(2).items.first().author, QStringLiteral("A"));
}

void TestReviewMerge::limitsAndCorruption()
{
    QTemporaryDir dir;
    auto a = clip(dir.filePath("cut.mp4"), "A");
    auto frame = a.annotations.frame(9);
    for (int i = 1; i < AnnotationLimits::kMaxNotesPerFrame; ++i)
        frame.notes.append({quint64(i + 2), "many", "A", 1, false, QUuid::createUuid()});
    a.annotations.setFrame(frame);
    Project dest;
    dest.replace({}, {}, {a}, {});
    ReviewInput file;
    file.document.entries = {clip(dir.filePath("cut.mov"), "B")};
    auto result = plan(dest, {file});
    QVERIFY(!result.error.isEmpty() && !result.ready());
    QCOMPARE(dest.entries().first().annotations, a.annotations);
    const auto name = dir.filePath("cut.atkproj");
    QVERIFY(ProjectSerializer::save(dest, name).ok);
    auto json = bytes(name);
    const auto first = frame.notes.first().reviewId.toString(QUuid::WithoutBraces).toUtf8();
    const auto last = frame.notes.last().reviewId.toString(QUuid::WithoutBraces).toUtf8();
    QVERIFY(json.contains(first) && json.contains(last));
    json.replace(last, first);
    QFile broken(name);
    QVERIFY(broken.open(QIODevice::WriteOnly));
    QCOMPARE(broken.write(json), json.size());
    broken.close();
    QVERIFY(!ProjectSerializer::load(dest, name).ok);
    QCOMPARE(dest.entries().first().annotations, a.annotations);
}

QTEST_GUILESS_MAIN(TestReviewMerge)
#include "tst_reviewmerge.moc"
