#include "core/commands/CommandDefinitions.h"
#include "media/MediaSource.h"
#include "media/CompareAudioWorker.h"
#include "playback/CompareSession.h"
#include "playback/CompareVideoLane.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "ui/MainWindow.h"
#include "ui/ExportDialog.h"
#include "ui/Language.h"
#include "ui/ComparisonCompositeWidget.h"
#include "ui/FootageMarkerDialog.h"
#include "ui/TimelineWidget.h"
#include "ui/ViewerWidget.h"
#include "api/ApiServer.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDoubleSpinBox>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QJsonObject>
#include <QMimeData>
#include <QUrl>
#include <QSpinBox>
#include <QToolButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <algorithm>
#include <cmath>

using atk::playback::CompareLayout;
using atk::playback::ComparePane;
using atk::playback::CompareSession;
using atk::playback::PlayerState;

namespace {
QString media(const char* name)
{
    return QStringLiteral(ATK_TEST_MEDIA_DIR "/") + QString::fromLatin1(name);
}

QString writeProject(QTemporaryDir& directory)
{
    atk::project::Project project;
    project.setName(QStringLiteral("Comparison test"));
    for (const auto& item : {qMakePair(QStringLiteral("A 24"), media("atk_fixture_48f.mkv")),
                             qMakePair(QStringLiteral("B 59.94"), media("atk_compare_5994fps.mkv")),
                             qMakePair(QStringLiteral("C 30"), media("atk_compare_30fps.mkv"))}) {
        project.addSource(std::make_shared<atk::media::MediaSource>(item.second));
        project.mutableEntries().last().displayName = item.first;
    }
    project.setActiveIndex(0);
    const QString path = directory.filePath(QStringLiteral("comparison.atkproj"));
    return atk::project::ProjectSerializer::save(project, path).ok ? path : QString();
}

QString writeIdenticalProject(QTemporaryDir& directory)
{
    atk::project::Project project;
    project.setName(QStringLiteral("Exact comparison test"));
    const QString path = media("atk_fixture_48f.mkv");
    project.addSource(std::make_shared<atk::media::MediaSource>(path));
    project.mutableEntries().last().displayName = QStringLiteral("Identical A");
    project.addSource(std::make_shared<atk::media::MediaSource>(path));
    project.mutableEntries().last().displayName = QStringLiteral("Identical B");
    project.setActiveIndex(0);
    const QString projectPath = directory.filePath(QStringLiteral("identical.atkproj"));
    return atk::project::ProjectSerializer::save(project, projectPath).ok
        ? projectPath : QString();
}

QString writeStillComparisonProject(QTemporaryDir& directory)
{
    atk::project::Project project;
    project.addSource(std::make_shared<atk::media::MediaSource>(media("atk_fixture_48f.mkv")));
    auto still = std::make_shared<atk::media::MediaSource>(media("atk_still_320x180.png"));
    still->setImageOptions({48, {24, 1}});
    project.addSource(still);
    project.setActiveIndex(0);
    const QString path = directory.filePath(QStringLiteral("still-comparison.atkproj"));
    return atk::project::ProjectSerializer::save(project, path).ok ? path : QString();
}

QAction* command(atk::ui::MainWindow& window, const char* key)
{
    return window.findChild<QAction*>(QString::fromLatin1(key));
}
}

class TestComparison : public QObject {
    Q_OBJECT
private slots:
    void matchingPairAndHeldFrames();
    void comparisonAndNotesHaveSeparateExports();
    void timestampMappingHasNoCumulativeDrift();
    void nativePtsMappingIsExactAcrossRatesAndOrigins();
    void vfrPresentationOrderAndClamping();
    void commandDefaultsAreShortcutSafe();
    void appendToPausedClipEnablesComparisonWithoutReselecting();
    void comparisonToggleTracksProbeFailuresAndRelinking();
    void enableLayoutActiveViewerAndExitAreNonDestructive();
    void footageMarkerUsesClickedPaneWithoutMovingWipe();
    void unequalRateLaneTracksAuthoritativeSeek();
    void identicalSourceExactSeeksAndDifferenceAreFrameAccurate();
    void videoColorOverrideOnlyAffectsSelectedPane();
    void comparisonEndDoesNotAdvancePlaylist();
    void compareAudioModesAreTransientAndMapped();
    void externalAudioValidationAndSilentMode();
    void cancelledNewProjectKeepsComparison();
    void selectedAudioControlsWaveformMapping();
    void firstExternalWaveformIsAuthoritative();
    void audioModeChangeCannotPinVisualPlayhead();
    void playFromComparisonEndRestartsActiveRange();
    void compareBarHasGroupedControlHierarchy();
    void offsetControlsUseExactTransientTimeAndReanchor();
    void compositorProducesWipeBlendAndDifference();
    void viewModeSwitchPreservesPlaybackAuthority();
    void independentAndCompositeTransformsArePreserved();
    void comparisonSourceSelectionsRemainAuthoritativeAcrossLayouts();
    void comparisonApiSourceAStaysAuthoritativeAcrossLayoutChange();
    void stillImageSourceBHoldsMappedFrameWithoutAudio();
    void laneWithoutRangeRunsToTheClipsLastFrame();
};

void TestComparison::matchingPairAndHeldFrames()
{
    QTemporaryDir dir;
    atk::project::Project initial;
    const QStringList names{QStringLiteral("AB-02_007_T2.mkv"), QStringLiteral("AB-02_008_T1.mkv"),
                            QStringLiteral("AB-02_007_T1.mkv")};
    for (int i = 0; i < names.size(); ++i) {
        const auto path = dir.filePath(names.at(i));
        QVERIFY(QFile::copy(media(i == 2 ? "atk_export_120f.mkv" : "atk_review_10s.mkv"), path));
        initial.addSource(std::make_shared<atk::media::MediaSource>(path));
    }
    initial.setActiveIndex(0);
    const auto path = dir.filePath(QStringLiteral("pair.atkproj"));
    QVERIFY(atk::project::ProjectSerializer::save(initial, path).ok);
    atk::ui::Language language;
    QVERIFY(language.install(QStringLiteral("ja")));
    atk::ui::MainWindow w(dir.filePath(QStringLiteral("settings.ini")));
    w.show();
    QVERIFY(w.openProjectFile(path));
    auto* pc = w.playbackController();
    auto* session = w.compareSession();
    auto* toggle = command(w, "view.toggleComparison");
    QTRY_VERIFY(pc->currentVideoFrame().isValid() && toggle->isEnabled());
    toggle->trigger();
    QTRY_VERIFY(w.compareVideoLane() && w.compareVideoLane()->isReady());
    QCOMPARE(session->sourceBId(), initial.entries().at(2).id);
    auto* lane = w.compareVideoLane();
    auto* coverage = w.findChild<QLabel*>(QStringLiteral("CompareCoverage"));
    QTRY_VERIFY(coverage->isVisible() && coverage->text().contains(QStringLiteral("1～120")));
    pc->seekFrame(119);
    QTRY_COMPARE(lane->presentedFrameIndex(), 119);
    QCOMPARE(lane->heldEdge(), 0);
    pc->seekFrame(120);
    QTRY_COMPARE(lane->heldEdge(), 1);
    QCOMPARE(lane->presentedFrameIndex(), 119);
    for (const auto* name : {"view.compareWipe", "view.compareDifference", "view.compareBlend"}) {
        command(w, name)->trigger();
        QVERIFY(coverage->isVisible() && coverage->text().contains(QStringLiteral("最終コマ")));
    }
    command(w, "view.compareBOffsetBackFrame")->trigger();
    QTRY_COMPARE(lane->heldEdge(), 0);
    QVERIFY(coverage->text().contains(QStringLiteral("2～121")));
    pc->seekFrame(0);
    QTRY_COMPARE(lane->heldEdge(), -1);
    QVERIFY(coverage->text().contains(QStringLiteral("先頭コマ")));
    pc->seekFrame(1);
    QTRY_COMPARE(lane->heldEdge(), 0);
    command(w, "view.compareBOffsetForwardFrame")->trigger();
    command(w, "view.compareBOffsetForwardFrame")->trigger();
    QTRY_VERIFY(coverage->text().contains(QStringLiteral("1～119")));
    auto* audio = w.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    audio->setCurrentIndex(1);
    const auto offset = session->sourceBOffsetUs();
    QVERIFY(offset > 0);
    toggle->trigger();
    QVERIFY(!coverage->isVisible());
    toggle->trigger();
    QTRY_VERIFY(w.compareVideoLane() && w.compareVideoLane()->isReady());
    QCOMPARE(session->sourceBId(), initial.entries().at(2).id);
    QCOMPARE(session->sourceBOffsetUs(), offset);
    QCOMPARE(session->audioMode(), atk::playback::CompareAudioMode::SourceB);
    auto* second = w.findChild<QComboBox*>(QStringLiteral("CompareSourceB"));
    second->setCurrentIndex(1);
    QCOMPARE(session->sourceBOffsetUs(), 0);
    QVERIFY(second->currentText().contains(QStringLiteral("別カット")));
    command(w, "view.compareBOffsetBackFrame")->trigger();
    toggle->trigger();
    toggle->trigger();
    QCOMPARE(session->sourceBId(), initial.entries().at(1).id);
    QCOMPARE(session->sourceBOffsetUs(), -offset);
    toggle->trigger();
    w.project()->removeSourceAt(1);
    toggle->trigger();
    QCOMPARE(session->sourceBId(), initial.entries().at(2).id);
    QCOMPARE(session->sourceBOffsetUs(), 0);
    QCOMPARE(session->audioMode(), atk::playback::CompareAudioMode::SourceA);
}

void TestComparison::comparisonAndNotesHaveSeparateExports()
{
    QTemporaryDir dir;
    atk::ui::MainWindow w(dir.filePath(QStringLiteral("settings.ini")));
    w.show();
    QVERIFY(w.openProjectFile(writeProject(dir)));
    QTRY_VERIFY(w.playbackController()->currentVideoFrame().isValid());
    auto* comparison = command(w, "file.exportReview");
    auto* notes = command(w, "file.exportNotesVideo");
    const auto originalTitle = notes->text();
    command(w, "view.toggleComparison")->trigger();
    QTRY_VERIFY(w.compareVideoLane() && w.compareVideoLane()->isReady());
    QVERIFY(notes->text() != originalTitle && notes->text() != comparison->text());
    for (bool onlyA : {true, false}) {
        bool opened = false;
        QTimer::singleShot(0, &w, [&] {
            auto* d = qobject_cast<atk::ui::ExportDialog*>(QApplication::activeModalWidget());
            if (!d) return;
            d->reject();
            opened = true;
            QCOMPARE(d->spec().comparison, !onlyA);
            auto saved = d->spec().burnIns;
            saved.annotations = saved.annotationNotes = true;
            d->setSavedBurnIns(saved);
            for (const auto* name : {"BurnInNotes", "BurnInDrawings"}) {
                auto* option = d->findChild<QCheckBox*>(QString::fromLatin1(name));
                QVERIFY(option && option->isEnabled() == onlyA && option->isChecked() == onlyA);
            }
            QCOMPARE(d->burnIns().annotationNotes, onlyA);
            QCOMPARE(d->burnIns().annotations, onlyA);
            QCOMPARE(d->findChild<QLabel*>(QStringLiteral("ComparisonBurnInNotice")) != nullptr, !onlyA);
        });
        (onlyA ? notes : comparison)->trigger();
        QVERIFY(opened);
    }
    command(w, "view.toggleComparison")->trigger();
    QCOMPARE(notes->text(), originalTitle);
}

void TestComparison::timestampMappingHasNoCumulativeDrift()
{
    const atk::media::FrameRate a{24000, 1001};
    const atk::media::FrameRate b{60000, 1001};
    for (qint64 aFrame = 0; aFrame < 24 * 60 * 10; aFrame += 37) {
        const qint64 target = CompareSession::frameTimeUs(aFrame, a);
        const qint64 bFrame = CompareSession::constantRateFrameForTime(target, b, 0, 100000);
        const qint64 actual = CompareSession::frameTimeUs(bFrame, b);
        QVERIFY2(actual <= target, "comparison frame must not lead the authoritative timestamp");
        QVERIFY2(target - actual <= CompareSession::frameTimeUs(1, b),
                 "unequal-rate error must remain bounded by one B frame");
    }
}

void TestComparison::nativePtsMappingIsExactAcrossRatesAndOrigins()
{
    const QVector<atk::media::FrameRate> rates{
        {24, 1}, {24000, 1001}, {30000, 1001}, {60000, 1001}};
    const QVector<atk::media::TimeBase> timeBases{{1, 24'000}, {1, 90'000}};
    for (const auto& rate : rates) {
        for (const auto& timeBase : timeBases) {
            constexpr qint64 origin = 12'345;
            const auto ptsForFrame = [&](qint64 frame) {
                return origin + static_cast<qint64>(std::llround(
                    static_cast<long double>(frame) * rate.denominator * timeBase.denominator
                    / (static_cast<long double>(rate.numerator) * timeBase.numerator)));
            };
            for (qint64 frame = 0; frame < 240; ++frame) {
                const qint64 pts = ptsForFrame(frame);
                QCOMPARE(CompareSession::constantRateFrameForSourcePts(
                    pts, timeBase, origin, 0, rate, 0, 500, rate), frame);
            }
            // Non-zero active ranges map their first exact presentation frames.
            const qint64 pts = ptsForFrame(37);
            QCOMPARE(CompareSession::constantRateFrameForSourcePts(
                pts, timeBase, origin, 37, rate, 91, 500, rate), qint64(91));
        }
    }

    // Unequal grids select the B presentation interval containing A time.
    const atk::media::FrameRate aRate{24, 1};
    const atk::media::FrameRate bRate{30, 1};
    const atk::media::TimeBase tb{1, 24'000};
    for (qint64 frame = 0; frame < 120; ++frame) {
        const qint64 pts = frame * 1'000;
        QCOMPARE(CompareSession::constantRateFrameForSourcePts(
            pts, tb, 0, 0, aRate, 0, 500, bRate), (frame * 30) / 24);
    }
}

void TestComparison::vfrPresentationOrderAndClamping()
{
    const QVector<qint64> pts{0, 40'000, 85'000, 119'000, 200'000};
    QCOMPARE(CompareSession::frameForPts(-1, pts), 0);
    QCOMPARE(CompareSession::frameForPts(84'999, pts), 1);
    QCOMPARE(CompareSession::frameForPts(119'000, pts), 3);
    QCOMPARE(CompareSession::mappedTargetUs(5'000'000, 1'000'000, 2'000'000, 4'000'000), 4'000'000);
    QCOMPARE(CompareSession::mappedTargetUs(500'000, 1'000'000, 2'000'000, 4'000'000), 2'000'000);
    QCOMPARE(CompareSession::mappedTargetUs(2'000'000, 1'000'000, 2'000'000, 4'000'000, -250'000), 2'750'000);
}

void TestComparison::commandDefaultsAreShortcutSafe()
{
    const auto* toggle = atk::commands::find(atk::commands::CommandId::ToggleComparison);
    const auto* side = atk::commands::find(atk::commands::CommandId::CompareSideBySide);
    const auto* stacked = atk::commands::find(atk::commands::CommandId::CompareStacked);
    QVERIFY(toggle && side && stacked);
    QVERIFY(!toggle->defaultShortcut && !side->defaultShortcut && !stacked->defaultShortcut);
}

void TestComparison::appendToPausedClipEnablesComparisonWithoutReselecting()
{
    using atk::project::SourceAvailability;
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    auto* toggle = command(window, "view.toggleComparison");
    auto* project = window.project();
    auto* player = window.playbackController();
    QVERIFY(toggle && !toggle->isEnabled());
    window.openMediaFile(media("atk_fixture_48f.mkv"));
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    QTRY_COMPARE(project->entries().first().availability, SourceAvailability::Ready);
    player->seekFrame(12);
    QTRY_COMPARE(player->currentVideoFrame().frameIndex, 12);
    QTRY_COMPARE(player->state(), PlayerState::Ready);
    QVERIFY(!toggle->isEnabled());
    const QUuid first = project->currentSourceId();
    QSignalSpy opened(player, &atk::playback::PlaybackController::mediaOpened);
    QSignalSpy selection(project, &atk::project::Project::activeIndexChanged);

    // The drop uses the same add-to-playlist path as the file dialog.
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(media("atk_compare_30fps.mkv"))});
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    constexpr QPointF position(10, 10);
#else
    constexpr QPoint position(10, 10);
#endif
    QDragEnterEvent enter(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &enter);
    QVERIFY(enter.isAccepted());
    QDropEvent drop(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QVERIFY(drop.isAccepted());
    QCOMPARE(project->entries().size(), 2);
    QTRY_COMPARE(project->entries().at(1).availability, SourceAvailability::Ready);
    QVERIFY(toggle->isEnabled());
    toggle->trigger();
    QVERIFY(window.isComparisonActive());
    QCOMPARE(window.compareSession()->sourceAId(), first);
    QCOMPARE(window.compareSession()->sourceBId(), project->entries().at(1).id);
    // Half a second into both clips, on their respective frame grids.
    QTRY_COMPARE(window.compareVideoLane()->presentedFrameIndex(), 15);
    QCOMPARE(project->activeIndex(), 0);
    QCOMPARE(player->currentVideoFrame().frameIndex, 12);
    QCOMPARE(opened.size(), 0);
    QCOMPARE(selection.size(), 0);

    toggle->trigger();
    QVERIFY(!window.isComparisonActive());
    QVERIFY(toggle->isEnabled());
    project->removeSourceAt(1);
    QVERIFY(!toggle->isEnabled());
    QCOMPARE(project->currentSourceId(), first);
    QCOMPARE(player->currentVideoFrame().frameIndex, 12);
}

void TestComparison::comparisonToggleTracksProbeFailuresAndRelinking()
{
    using atk::project::SourceAvailability;
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    auto* toggle = command(window, "view.toggleComparison");
    auto* project = window.project();
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    for (int i = 0; i < 3; ++i) {
        QTRY_COMPARE(project->entries().at(i).availability, SourceAvailability::Ready);
    }
    QVERIFY(toggle && toggle->isEnabled());
    const auto a = project->entries().at(0);
    const auto b = project->entries().at(1);
    const auto c = project->entries().at(2);

    // Two usable alternatives cannot serve as a pair if A itself is missing.
    QVERIFY(project->beginProbe(a.id, a.source->filePath(), 101));
    QVERIFY(project->applyProbeResult(a.id, a.source->filePath(), 101, {}, {}, true));
    QVERIFY(!toggle->isEnabled());
    QVERIFY(project->beginProbe(a.id, a.source->filePath(), 102));
    QVERIFY(!toggle->isEnabled());
    QVERIFY(project->applyProbeResult(a.id, a.source->filePath(), 102, a.source->metadata(), {}, false));
    QVERIFY(toggle->isEnabled());

    // Skip an unreadable B. Losing the last alternative must exit comparison.
    QVERIFY(project->beginProbe(b.id, b.source->filePath(), 103));
    QVERIFY(project->applyProbeResult(b.id, b.source->filePath(), 103, {}, QStringLiteral("corrupt"), false));
    QVERIFY(toggle->isEnabled());
    toggle->trigger();
    QVERIFY(window.isComparisonActive());
    QCOMPARE(window.compareSession()->sourceBId(), c.id);
    QVERIFY(project->beginProbe(c.id, c.source->filePath(), 104));
    QVERIFY(project->applyProbeResult(c.id, c.source->filePath(), 104, {}, {}, true));
    QVERIFY(!window.isComparisonActive());
    QVERIFY(!toggle->isChecked());
    QVERIFY(!toggle->isEnabled());

    auto replacement = std::make_shared<atk::media::MediaSource>(b.source->filePath());
    replacement->setMetadata(b.source->metadata());
    QVERIFY(project->relinkSource(c.id, replacement, replacement->metadata().effectiveFrameCount()));
    QVERIFY(toggle->isEnabled());
    toggle->trigger();
    QVERIFY(window.isComparisonActive());
    QCOMPARE(window.compareSession()->sourceBId(), c.id);
    project->removeSourceAt(2);
    QVERIFY(!window.isComparisonActive());
    QVERIFY(!toggle->isEnabled());
    QCOMPARE(project->currentSourceId(), a.id);
}

void TestComparison::enableLayoutActiveViewerAndExitAreNonDestructive()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    const bool modified = window.project()->isModified();
    const int activeIndex = window.project()->activeIndex();
    QAction* toggle = command(window, "view.toggleComparison");
    QVERIFY(toggle && toggle->isEnabled());
    toggle->trigger();
    QTRY_VERIFY(window.isComparisonActive());
    QVERIFY(window.viewerA()->isVisible());
    QVERIFY(window.viewerB()->isVisible());
    QVERIFY(window.compareSession()->sourceAId() != window.compareSession()->sourceBId());
    QCOMPARE(window.project()->isModified(), modified);

    command(window, "view.compareStacked")->trigger();
    QCOMPARE(window.compareSession()->layout(), CompareLayout::Stacked);
    QCOMPARE(window.project()->activeIndex(), activeIndex);
    QTest::mouseClick(window.viewerB(), Qt::LeftButton);
    QCOMPARE(window.compareSession()->activePane(), ComparePane::B);

    QAction* videoFullscreen = command(window, "view.toggleVideoFullScreen");
    QVERIFY(videoFullscreen && videoFullscreen->isEnabled());
    toggle->trigger();
    QVERIFY(!window.isComparisonActive());
    QVERIFY(videoFullscreen->isEnabled());
    QCOMPARE(window.project()->activeIndex(), activeIndex);
    QCOMPARE(window.project()->isModified(), modified);
}

void TestComparison::footageMarkerUsesClickedPaneWithoutMovingWipe()
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("offset.ini"));
    atk::ui::MainWindow window(path);
    window.resize(1280, 760);
    window.show();
    QVERIFY(window.openProjectFile(writeProject(dir)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.compareVideoLane() && window.compareVideoLane()->isReady());
    window.playbackController()->seekFrame(24);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentVideoFrame().frameIndex, 24, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.compareVideoLane()->presentedPtsUs() >= 950'000, 5000);
    const qint64 indexB = window.compareVideoLane()->presentedFrameIndex();
    QVERIFY(indexB != 24);
    const auto editor = [&] { return window.findChild<atk::ui::FootageMarkerDialog*>(); };
    const auto clickCounter = [](auto* viewer) {
        viewer->repaint();
        const auto area = viewer->transform().imageRect().intersected(viewer->rect());
        // A split pane can be much smaller than the source. Click the
        // same point inside its counter as in a 1920 x 1080 picture.
        const qreal scale = std::min(area.width(), area.height()) / 1080.0;
        const auto point = (area.bottomRight() - QPointF(54, 24) * scale).toPoint();
        QTest::mouseClick(viewer, Qt::LeftButton, Qt::NoModifier, point);
        QTest::mouseDClick(viewer, Qt::LeftButton, Qt::NoModifier, point);
    };
    clickCounter(window.viewerB());
    QTRY_VERIFY_WITH_TIMEOUT(editor(), 1500);
    auto* number = editor()->findChild<QDoubleSpinBox*>(QStringLiteral("QuickFootageNumber"));
    QVERIFY(number);
    QCOMPARE(number->value(), double(indexB + 1));
    number->setValue(1);
    QCOMPARE(editor()->marker().frame, indexB);
    editor()->accept();
    QTRY_VERIFY(!editor());
    QVERIFY(window.project()->entries().at(0).footageMarkers.isEmpty());
    const auto* stored = window.project()->entries().at(1).footageMarkers.at(indexB);
    QVERIFY(stored);
    QCOMPARE(stored->number, 1);

    command(window, "view.compareWipe")->trigger();
    auto* composite = window.comparisonComposite();
    QTRY_VERIFY(composite->isVisible());
    QCOMPARE(composite->mode(), CompareLayout::Wipe);
    composite->zoomToPercent(400 * composite->devicePixelRatioF());
    const qreal zoom = composite->transform().zoomRatio();
    const int wipe = composite->wipePosition();
    QSignalSpy moved(composite, &atk::ui::ComparisonCompositeWidget::wipePositionChanged);
    clickCounter(composite);
    QTRY_VERIFY_WITH_TIMEOUT(editor(), 1500);
    number = editor()->findChild<QDoubleSpinBox*>(QStringLiteral("QuickFootageNumber"));
    QVERIFY(number);
    QCOMPARE(number->value(), 25.0);
    number->setValue(1);
    QCOMPARE(editor()->marker().frame, 24);
    editor()->reject();
    QTRY_VERIFY(!editor());
    QVERIFY(window.project()->entries().at(0).footageMarkers.isEmpty());
    command(window, "draw.undo")->trigger();
    QVERIFY(window.project()->entries().at(1).footageMarkers.isEmpty());
    QCOMPARE(moved.count(), 0);
    QCOMPARE(composite->wipePosition(), wipe);
    QCOMPARE(composite->transform().zoomRatio(), zoom);
    QCOMPARE(window.compareVideoLane()->presentedFrameIndex(), indexB);
    QCOMPARE(window.playbackController()->currentVideoFrame().frameIndex, 24);
}

void TestComparison::unequalRateLaneTracksAuthoritativeSeek()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.compareVideoLane() && window.compareVideoLane()->isReady());
    QSignalSpy bFrames(window.compareVideoLane(), &atk::playback::CompareVideoLane::frameChanged);
    window.playbackController()->seekFrame(24);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), qint64(24), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!bFrames.isEmpty(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.compareVideoLane()->presentedPtsUs() >= 950'000, 5000);
    QVERIFY(window.compareVideoLane()->presentedPtsUs() <= 1'050'000);
    QVERIFY(window.compareVideoLane()->cacheBytes() <= window.compareVideoLane()->cacheBudgetBytes());
}

void TestComparison::videoColorOverrideOnlyAffectsSelectedPane()
{
    using atk::media::VideoMatrix;
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeIdenticalProject(directory)));
    auto* player = window.playbackController();
    QTRY_COMPARE_WITH_TIMEOUT(player->state(), PlayerState::Ready, 10000);
    const bool modified = window.project()->isModified();
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(window.compareVideoLane() && window.compareVideoLane()->isReady(), 10000);
    auto* lane = window.compareVideoLane();
    player->seekFrame(8);
    QTRY_COMPARE_WITH_TIMEOUT(lane->presentedFrameIndex(), 8, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(player->currentVideoFrame().frameIndex, 8, 5000);
    const QImage original = player->currentVideoFrame().image;
    QCOMPARE(lane->presentedFrame().image, original);
    QTest::mouseClick(window.viewerB(), Qt::LeftButton);
    QCOMPARE(window.compareSession()->activePane(), ComparePane::B);
    if (auto* color = window.findChild<QMenu*>(QStringLiteral("DisplayColorMenu"))) {
        color->aboutToShow();
        auto* clip = color->findChild<QMenu*>(QStringLiteral("ClipReviewCurve"));
        QVERIFY(clip && clip->isEnabled() && clip->title().contains(QLatin1Char('B')));
        command(window, "ClipCurveGamma24")->trigger();
        const auto& sources = window.project()->entries();
        QCOMPARE(sources[0].source->reviewCurve(), atk::media::ReviewCurve::Default);
        QCOMPARE(sources[1].source->reviewCurve(), atk::media::ReviewCurve::Gamma24);
        QCOMPARE(player->currentVideoFrame().image, original);
        QCOMPARE(lane->presentedFrame().image, original);
        QCOMPARE(window.project()->isModified(), modified);
        QTest::mouseClick(window.viewerA(), Qt::LeftButton);
        // The menu opened on B must not accidentally change A.
        command(window, "ClipCurveSRgb")->trigger();
        QCOMPARE(sources[0].source->reviewCurve(), atk::media::ReviewCurve::Default);
        QTest::mouseClick(window.viewerB(), Qt::LeftButton);
        color->aboutToShow();
        command(window, "ClipCurveDefault")->trigger();
        QCOMPARE(sources[1].source->reviewCurve(), atk::media::ReviewCurve::Default);
        // Shortcuts resolve the current pane even if the last menu opened on B.
        QTest::mouseClick(window.viewerA(), Qt::LeftButton);
        command(window, "view.toggleReviewCurve")->trigger();
        QCOMPARE(sources[0].source->reviewCurve(), atk::media::ReviewCurve::Gamma24);
        QCOMPARE(sources[1].source->reviewCurve(), atk::media::ReviewCurve::Default);
        command(window, "view.resetReviewCurve")->trigger();
        QTest::mouseClick(window.viewerB(), Qt::LeftButton);
        command(window, "view.toggleReviewCurve")->trigger();
        QCOMPARE(sources[0].source->reviewCurve(), atk::media::ReviewCurve::Default);
        QCOMPARE(sources[1].source->reviewCurve(), atk::media::ReviewCurve::Gamma24);
        command(window, "DisplayColorOff")->trigger();
        command(window, "view.resetReviewCurve")->trigger();
        QCOMPARE(sources[1].source->reviewCurve(), atk::media::ReviewCurve::Gamma24);
        command(window, "view.toggleReviewCurve")->trigger();
        QCOMPARE(sources[1].source->reviewCurve(), atk::media::ReviewCurve::Gamma24);
        command(window, "DisplayColorAuto")->trigger();
        command(window, "view.toggleReviewCurve")->trigger();
        QCOMPARE(sources[1].source->reviewCurve(), atk::media::ReviewCurve::Default);
        QCOMPARE(player->currentVideoFrame().image, original);
        QCOMPARE(lane->presentedFrame().image, original);
        QCOMPARE(window.project()->isModified(), modified);
    }
    auto* menu = window.findChild<QMenu*>(QStringLiteral("VideoColorMenu"));
    QVERIFY(menu);
    auto* viewMenu = qobject_cast<QMenu*>(menu->parent());
    QVERIFY(viewMenu);
    viewMenu->aboutToShow();
    QVERIFY(menu->isEnabled() && menu->title().contains(QStringLiteral("(B)")));
    command(window, "VideoColor601")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(lane->presentedFrame().videoColor.matrix, VideoMatrix::Bt601, 5000);
    QCOMPARE(lane->presentedFrameIndex(), 8);
    QVERIFY(lane->presentedFrame().image != original);
    QCOMPARE(player->currentVideoFrame().image, original);
    QCOMPARE(player->currentVideoFrame().videoColor.matrix, VideoMatrix::Bt709);
    player->seekFrame(7);
    QTRY_COMPARE_WITH_TIMEOUT(lane->presentedFrameIndex(), 7, 5000);
    QCOMPARE(lane->presentedFrame().videoColor.matrix, VideoMatrix::Bt601);
    command(window, "VideoColorAuto")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(lane->presentedFrame().videoColor.matrix, VideoMatrix::Bt709, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(player->currentVideoFrame().frameIndex, 7, 5000);
    QCOMPARE(lane->presentedFrame().image, player->currentVideoFrame().image);
    QCOMPARE(window.project()->isModified(), modified);
}

void TestComparison::identicalSourceExactSeeksAndDifferenceAreFrameAccurate()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeIdenticalProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(window.compareVideoLane() && window.compareVideoLane()->isReady(), 10000);

    const auto verifyExact = [&](qint64 position) {
        QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), position, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(window.compareVideoLane()->presentedFrameIndex(), position, 5000);
        const auto& bFrame = window.compareVideoLane()->presentedFrame();
        QCOMPARE(bFrame.frameIndex, position);
        QCOMPARE(window.playbackController()->currentVideoFrame().ptsTicks, bFrame.ptsTicks);
        QCOMPARE(window.playbackController()->currentVideoFrame().image, bFrame.image);
        const QImage difference = atk::ui::ComparisonCompositeWidget::compositeImages(
            window.playbackController()->currentVideoFrame().image, bFrame.image,
            CompareLayout::Difference, 0);
        bool black = true;
        for (int y = 0; y < difference.height() && black; ++y) {
            const auto* pixels = reinterpret_cast<const QRgb*>(difference.constScanLine(y));
            for (int x = 0; x < difference.width(); ++x) {
                if (pixels[x] != qRgb(0, 0, 0)) { black = false; break; }
            }
        }
        QVERIFY2(black, "identical independently decoded frames must produce black Difference");
    };

    const QVector<qint64> positions{0, 1, 2, 7, 13, 31, 45, 46, 47};
    for (qint64 position : positions) {
        window.playbackController()->seekFrame(position);
        verifyExact(position);
    }

    window.playbackController()->seekFrame(5); verifyExact(5);
    window.playbackController()->stepForward(); verifyExact(6);
    window.playbackController()->stepForward(); verifyExact(7);
    window.playbackController()->stepBackward(); verifyExact(6);
    window.playbackController()->beginScrub();
    window.playbackController()->scrubToFrame(22);
    window.playbackController()->endScrub(22); verifyExact(22);
    command(window, "playback.firstFrame")->trigger(); verifyExact(0);
    command(window, "playback.lastFrame")->trigger(); verifyExact(47);

    // Real-time B may arrive after A, but settling after Pause must select the
    // current authoritative target rather than a permanent N-1 request.
    command(window, "playback.firstFrame")->trigger(); verifyExact(0);
    window.playbackController()->play();
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->currentFrame() >= 6, 5000);
    window.playbackController()->pause();
    const qint64 paused = window.playbackController()->currentFrame();
    verifyExact(paused);

    // Intentional offsets move exactly one A-frame duration and reset cleanly.
    window.playbackController()->seekFrame(10);
    QTRY_COMPARE_WITH_TIMEOUT(window.compareVideoLane()->presentedFrameIndex(), qint64(10), 5000);
    auto* offset = window.findChild<QSpinBox*>(QStringLiteral("CompareBOffsetFrames"));
    QVERIFY(offset);
    offset->setValue(1);
    QTRY_COMPARE_WITH_TIMEOUT(window.compareVideoLane()->presentedFrameIndex(), qint64(11), 5000);
    offset->setValue(-1);
    QTRY_COMPARE_WITH_TIMEOUT(window.compareVideoLane()->presentedFrameIndex(), qint64(9), 5000);
    offset->setValue(0);
    QTRY_COMPARE_WITH_TIMEOUT(window.compareVideoLane()->presentedFrameIndex(), qint64(10), 5000);
}

void TestComparison::comparisonEndDoesNotAdvancePlaylist()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    window.playbackController()->play();
    command(window, "playback.lastFrame")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ended, 10000);
    QCOMPARE(window.project()->activeIndex(), 0);
    QVERIFY(window.isComparisonActive());
}

void TestComparison::compareAudioModesAreTransientAndMapped()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.isComparisonActive());
    const bool modified = window.project()->isModified();
    auto* sourceB = window.findChild<QComboBox*>(QStringLiteral("CompareSourceB"));
    auto* audioMode = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    QVERIFY(sourceB && audioMode);
    sourceB->setCurrentIndex(2); // generated 30 fps / 44.1 kHz source
    QTRY_COMPARE(window.compareSession()->sourceBId(), window.project()->entries().at(2).id);
    audioMode->setCurrentIndex(1);
    QTRY_COMPARE(window.compareSession()->audioMode(), atk::playback::CompareAudioMode::SourceB);
    QVERIFY(window.playbackController()->hasComparisonAudioOverride());
    QVERIFY(window.playbackController()->comparisonAudioGeneration() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->comparisonAudioAvailable(), 5000);
    QCOMPARE(window.project()->isModified(), modified);

    window.compareSession()->setSourceBOffsetUs(250'000);
    audioMode->setCurrentIndex(0);
    audioMode->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->comparisonAudioAvailable(), 5000);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->lastComparisonAudioTargetUs() >= 250'000, 5000);
    window.playbackController()->pause();

    QSignalSpy reviewAudio(window.playbackController(),
                           &atk::playback::PlaybackController::reviewAudioRequested);
    window.playbackController()->setFrameStepAudioEnabled(true);
    window.playbackController()->stepForward();
    QTRY_VERIFY_WITH_TIMEOUT(!reviewAudio.isEmpty(), 5000);
    const qint64 requestedUs = reviewAudio.last().at(0).toLongLong();
    QVERIFY(requestedUs >= 250'000);

    audioMode->setCurrentIndex(0);
    QTRY_COMPARE(window.compareSession()->audioMode(), atk::playback::CompareAudioMode::SourceA);
    QVERIFY(!window.playbackController()->hasComparisonAudioOverride());
    QCOMPARE(window.project()->isModified(), modified);
}

void TestComparison::cancelledNewProjectKeepsComparison()
{
    QTemporaryDir dir;
    atk::ui::MainWindow window(dir.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(dir)));
    auto* pc = window.playbackController();
    QTRY_COMPARE(pc->state(), PlayerState::Ready);
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.compareVideoLane() && window.compareVideoLane()->isReady());
    auto* view = window.findChild<QComboBox*>(QStringLiteral("CompareViewMode"));
    auto* audio = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    auto* offset = window.findChild<QSpinBox*>(QStringLiteral("CompareBOffsetFrames"));
    QVERIFY(view && audio && offset);
    auto* session = window.compareSession();
    const auto wave = media("atk_external_32k.wav");
    session->setExternalAudioPath(wave);
    audio->setCurrentIndex(2);
    QTRY_VERIFY(pc->comparisonAudioAvailable());
    command(window, "audio.externalOffsetForwardFrame")->trigger();
    offset->setValue(3);
    pc->seekFrame(12);
    QTRY_COMPARE(pc->currentFrame(), 12);
    window.project()->setExportFolder(dir.path());
    QVERIFY(window.project()->needsSavePrompt());
    const auto a = session->sourceAId();
    const auto b = session->sourceBId();
    for (auto mode : {CompareLayout::Wipe, CompareLayout::SideBySide, CompareLayout::Difference}) {
        view->setCurrentIndex(view->findData(static_cast<int>(mode)));
        QCOMPARE(session->layout(), mode);
        bool cancelled = false;
        QTimer::singleShot(0, &window, [&] {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                cancelled = true;
                if (mode == CompareLayout::Wipe) dialog->button(QMessageBox::Cancel)->click();
                else if (mode == CompareLayout::SideBySide) QTest::keyClick(dialog, Qt::Key_Escape);
                else dialog->reject();
            }
        });
        command(window, "file.newProject")->trigger();
        QVERIFY(cancelled && window.isComparisonActive());
        QCOMPARE(session->sourceAId(), a);
        QCOMPARE(session->sourceBId(), b);
        QCOMPARE(session->layout(), mode);
        QCOMPARE(session->sourceBOffsetUs(), qint64(125'000));
        QCOMPARE(session->audioMode(), atk::playback::CompareAudioMode::External);
        QCOMPARE(session->externalAudioPath(), wave);
        QCOMPARE(session->externalAudioOffsetUs(), qint64(41'667));
        QCOMPARE(pc->currentFrame(), 12);
        QVERIFY(window.project()->needsSavePrompt());
    }
}

void TestComparison::externalAudioValidationAndSilentMode()
{
    QString error;
    QVERIFY(atk::media::CompareAudioWorker::validateSource(media("atk_external_32k.wav"), &error));
    QVERIFY(!atk::media::CompareAudioWorker::validateSource(media("atk_compare_5994fps.mkv"), &error));

    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    auto* audioMode = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    auto* label = window.findChild<QLabel*>(QStringLiteral("CompareExternalAudioName"));
    QVERIFY(audioMode && label);
    auto* offset = window.findChild<QSpinBox*>(QStringLiteral("CompareExternalOffsetFrames"));
    auto* plus = command(window, "audio.externalOffsetForwardFrame");
    auto* minus = command(window, "audio.externalOffsetBackFrame");
    auto* reset = command(window, "audio.externalOffsetReset");
    QVERIFY(offset && plus && minus && reset);
    QVERIFY(!offset->isEnabled() && !plus->isEnabled() && !minus->isEnabled() && !reset->isEnabled());
    plus->trigger();
    QCOMPARE(window.compareSession()->externalAudioOffsetUs(), qint64(0));
    window.compareSession()->setExternalAudioPath(media("atk_external_32k.wav"));
    audioMode->setCurrentIndex(2);
    QTRY_COMPARE(window.compareSession()->audioMode(), atk::playback::CompareAudioMode::External);
    QVERIFY(window.playbackController()->hasComparisonAudioOverride());
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->comparisonAudioAvailable(), 5000);
    QVERIFY(label->text().contains(QStringLiteral("atk_external_32k")));
    QVERIFY(offset->isEnabled() && plus->isEnabled() && minus->isEnabled() && reset->isEnabled());
    plus->trigger();
    QCOMPARE(offset->value(), 1);
    QCOMPARE(window.compareSession()->externalAudioOffsetUs(), qint64(41'667));
    offset->setValue(2);
    minus->trigger();
    QCOMPARE(offset->value(), 1);
    reset->trigger();
    QCOMPARE(offset->value(), 0);
    command(window, "file.saveProject")->trigger();
    QFile saved(window.project()->filePath()); QVERIFY(saved.open(QIODevice::ReadOnly));
    const QByteArray json = saved.readAll();
    QVERIFY(!json.contains("externalAudio"));
    QVERIFY(!json.contains("compareAudio"));
    command(window, "audio.clearExternal")->trigger();
    QVERIFY(!offset->isEnabled() && !plus->isEnabled() && !minus->isEnabled() && !reset->isEnabled());
    audioMode->setCurrentIndex(0);
    audioMode->setCurrentIndex(2);
    QTRY_VERIFY(label->text().contains(QStringLiteral("No External")));
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    window.playbackController()->pause();
}

void TestComparison::selectedAudioControlsWaveformMapping()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    auto* sourceB = window.findChild<QComboBox*>(QStringLiteral("CompareSourceB"));
    auto* audioMode = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    auto* timeline = window.findChild<atk::ui::TimelineWidget*>(QStringLiteral("TimelineWidget"));
    QVERIFY(sourceB && audioMode && timeline);

    const quint64 aGeneration = window.playbackController()->waveformGeneration();
    QCOMPARE(timeline->waveformTimeOffsetUs(), qint64(0));

    sourceB->setCurrentIndex(2); // generated 30 fps / 44.1 kHz source
    QTRY_COMPARE(window.compareSession()->sourceBId(), window.project()->entries().at(2).id);
    window.compareSession()->setSourceBOffsetUs(250'000);
    audioMode->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->waveformGeneration() > aGeneration, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->waveform().isComplete(), 5000);
    QCOMPARE(timeline->waveformTimeOffsetUs(), qint64(250'000));
    QCOMPARE(window.playbackController()->waveformTimeOffsetUs(), qint64(250'000));
    QCOMPARE(window.playbackController()->waveformSourcePath(), media("atk_compare_30fps.mkv"));
    QVERIFY(!window.playbackController()->waveform().isEmpty());

    const quint64 bGeneration = window.playbackController()->waveformGeneration();
    window.compareSession()->setExternalAudioPath(media("atk_external_32k.wav"));
    window.compareSession()->setExternalAudioOffsetUs(500'000);
    audioMode->setCurrentIndex(2);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->waveformGeneration() > bGeneration, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->waveform().isComplete(), 5000);
    QCOMPARE(timeline->waveformTimeOffsetUs(), qint64(500'000));
    QCOMPARE(window.playbackController()->waveformTimeOffsetUs(), qint64(500'000));
    QCOMPARE(window.playbackController()->waveformSourcePath(), media("atk_external_32k.wav"));
    QVERIFY(window.playbackController()->waveform().coveredUs() >= 2'900'000);
    QVERIFY(window.playbackController()->waveform().coveredUs() <= 3'100'000);

    const quint64 externalGeneration = window.playbackController()->waveformGeneration();
    window.compareSession()->setExternalAudioPath(QString());
    audioMode->setCurrentIndex(0);
    audioMode->setCurrentIndex(2);
    QTRY_VERIFY(window.playbackController()->waveformGeneration() > externalGeneration);
    QVERIFY(window.playbackController()->waveform().isEmpty());
    QCOMPARE(timeline->waveformTimeOffsetUs(), qint64(0));

    audioMode->setCurrentIndex(1);
    sourceB->setCurrentIndex(1); // generated video-only source
    QTRY_COMPARE(window.compareSession()->sourceBId(), window.project()->entries().at(1).id);
    QTRY_VERIFY(window.playbackController()->waveform().isEmpty());
}

void TestComparison::firstExternalWaveformIsAuthoritative()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->waveform().isComplete(), 5000);
    command(window, "view.toggleComparison")->trigger();
    auto* audioMode = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    QVERIFY(audioMode);

    // The review fixture has deliberately silent and active regions, unlike A's
    // continuous tone. This makes an accidentally retained A waveform fail.
    const QString external = media("atk_review_10s.mkv");
    window.compareSession()->setExternalAudioPath(external);
    audioMode->setCurrentIndex(2);
    QTRY_COMPARE(window.playbackController()->waveformSourcePath(), external);
    QCOMPARE(window.playbackController()->waveformSelectionGeneration(),
             window.compareSession()->generation());
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->waveform().isComplete(), 5000);
    const auto& first = window.playbackController()->waveform();
    QVERIFY(first.peakOverRange(0, 100'000, 300'000).isSilent());
    QVERIFY(first.peakOverRange(0, 1'600'000, 1'900'000).amplitude() > 0.01f);
    const auto firstBuckets = first.level(0);

    audioMode->setCurrentIndex(0);
    QTRY_COMPARE(window.playbackController()->waveformSourcePath(), media("atk_fixture_48f.mkv"));
    audioMode->setCurrentIndex(2);
    QTRY_COMPARE(window.playbackController()->waveformSourcePath(), external);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->waveform().isComplete(), 5000);
    const auto secondBuckets = window.playbackController()->waveform().level(0);
    QCOMPARE(secondBuckets.size(), firstBuckets.size());
    for (qsizetype i = 0; i < firstBuckets.size(); i += 97) {
        QCOMPARE(secondBuckets.at(i).minimum, firstBuckets.at(i).minimum);
        QCOMPARE(secondBuckets.at(i).maximum, firstBuckets.at(i).maximum);
    }

    // Rapid replacements must settle on the last immutable request snapshot.
    window.compareSession()->setExternalAudioPath(media("atk_external_32k.wav"));
    audioMode->setCurrentIndex(0); audioMode->setCurrentIndex(2);
    window.compareSession()->setExternalAudioPath(external);
    audioMode->setCurrentIndex(0); audioMode->setCurrentIndex(2);
    window.compareSession()->setExternalAudioPath(media("atk_external_32k.wav"));
    audioMode->setCurrentIndex(0); audioMode->setCurrentIndex(2);
    QTRY_COMPARE(window.playbackController()->waveformSourcePath(), media("atk_external_32k.wav"));
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->waveform().isComplete(), 5000);
    QVERIFY(window.playbackController()->waveform().coveredUs() < 3'100'000);
}

void TestComparison::audioModeChangeCannotPinVisualPlayhead()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    auto* sourceB = window.findChild<QComboBox*>(QStringLiteral("CompareSourceB"));
    auto* audioMode = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    auto* timeline = window.findChild<atk::ui::TimelineWidget*>(QStringLiteral("TimelineWidget"));
    QVERIFY(sourceB && audioMode && timeline);
    sourceB->setCurrentIndex(2);
    QTRY_COMPARE(window.compareSession()->sourceBId(), window.project()->entries().at(2).id);

    // Reproduce the visual-only stale overlay: release a scrub on the already
    // current first frame, which does not make TimelineModel emit a change.
    const QPoint firstFrame(timeline->positionForFrame(0), timeline->height() - 18);
    QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier, firstFrame);
    QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier, firstFrame);
    QCOMPARE(timeline->displayedFrame(), qint64(0));

    audioMode->setCurrentIndex(1);
    command(window, "playback.playPause")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->currentFrame() > 2, 5000);
    QTRY_COMPARE(timeline->displayedFrame(), window.playbackController()->currentFrame());
    window.playbackController()->pause();

    window.playbackController()->seekFrame(10);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), qint64(10), 5000);
    window.compareSession()->setExternalAudioPath(media("atk_external_32k.wav"));
    audioMode->setCurrentIndex(2);
    command(window, "playback.playPause")->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->currentFrame() > 10, 5000);
    QVERIFY(window.playbackController()->currentFrame() < 30);

    qint64 previous = window.playbackController()->currentFrame();
    for (int index : {0, 1, 2, 0, 1}) {
        audioMode->setCurrentIndex(index);
        QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->currentFrame() > previous, 3000);
        QCOMPARE(timeline->displayedFrame(), window.playbackController()->currentFrame());
        previous = window.playbackController()->currentFrame();
    }
    window.playbackController()->pause();
}

void TestComparison::playFromComparisonEndRestartsActiveRange()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.compareVideoLane() && window.compareVideoLane()->isReady());

    window.playbackController()->setPlaybackRange(5, 15);
    window.playbackController()->seekFrame(15);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), qint64(15), 5000);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->currentFrame() >= 5
                             && window.playbackController()->currentFrame() < 15, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.compareVideoLane()->presentedPtsUs() < 500'000, 5000);
    window.playbackController()->pause();

    auto* sourceB = window.findChild<QComboBox*>(QStringLiteral("CompareSourceB"));
    auto* audioMode = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    sourceB->setCurrentIndex(2);
    window.compareSession()->setSourceBOffsetUs(250'000);
    audioMode->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->comparisonAudioAvailable(), 5000);
    window.playbackController()->seekFrame(15);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), qint64(15), 5000);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->lastComparisonAudioTargetUs() >= 250'000, 5000);
    QVERIFY(window.playbackController()->lastComparisonAudioTargetUs() < 500'000);
    window.playbackController()->pause();
}

void TestComparison::compareBarHasGroupedControlHierarchy()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();

    for (const auto& name : {"CompareSourcesSection", "CompareAudioSection", "CompareLayoutSection"})
        QVERIFY(window.findChild<QLabel*>(QString::fromLatin1(name)));
    auto* load = window.findChild<QToolButton*>(QStringLiteral("CompareLoadExternalAudio"));
    auto* clear = window.findChild<QToolButton*>(QStringLiteral("CompareClearExternalAudio"));
    auto* view = window.findChild<QComboBox*>(QStringLiteral("CompareViewMode"));
    auto* bOffset = window.findChild<QSpinBox*>(QStringLiteral("CompareBOffsetFrames"));
    auto* audioOffset = window.findChild<QSpinBox*>(QStringLiteral("CompareExternalOffsetFrames"));
    auto* bar = window.findChild<QWidget*>(QStringLiteral("CompareBar"));
    QVERIFY(load && clear && view && bOffset && audioOffset && bar);
    QCOMPARE(load->text(), QStringLiteral("Load…"));
    QCOMPARE(clear->text(), QStringLiteral("Clear"));
    view->setCurrentIndex(view->findData(static_cast<int>(CompareLayout::Stacked)));
    QCOMPARE(window.compareSession()->layout(), CompareLayout::Stacked);
    QTRY_VERIFY(view->isVisible() && bOffset->isVisible());
    QVERIFY2(view->mapTo(bar, view->rect().bottomRight()).x() < bar->width(),
             "view controls must remain inside the CompareBar at the saved window width");
}

void TestComparison::offsetControlsUseExactTransientTimeAndReanchor()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    const bool modified = window.project()->isModified();
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.compareVideoLane() && window.compareVideoLane()->isReady());
    auto* bOffset = window.findChild<QSpinBox*>(QStringLiteral("CompareBOffsetFrames"));
    QVERIFY(bOffset);
    QCOMPARE(window.compareSession()->sourceBOffsetUs(), qint64(0));
    bOffset->setValue(12);
    QCOMPARE(window.compareSession()->sourceBOffsetUs(), qint64(500'000));
    QTRY_COMPARE(window.compareVideoLane()->requestedFrame(), qint64(29));
    bOffset->setValue(-1);
    QCOMPARE(window.compareSession()->sourceBOffsetUs(), qint64(-41'667));
    bOffset->setValue(0);
    QCOMPARE(window.compareSession()->sourceBOffsetUs(), qint64(0));
    QCOMPARE(window.project()->isModified(), modified);

    const atk::media::FrameRate ntsc{24000, 1001};
    QCOMPARE(CompareSession::frameTimeUs(24, ntsc), qint64(1'001'000));

    const QUuid replacement = window.project()->entries().at(2).id;
    auto* sourceB = window.findChild<QComboBox*>(QStringLiteral("CompareSourceB"));
    bOffset->setValue(5);
    sourceB->setCurrentIndex(window.project()->indexForId(replacement));
    QTRY_COMPARE(window.compareSession()->sourceBId(), replacement);
    QCOMPARE(window.compareSession()->sourceBOffsetUs(), qint64(0));
    QCOMPARE(window.project()->isModified(), modified);
}

void TestComparison::compositorProducesWipeBlendAndDifference()
{
    const QImage red(4, 2, QImage::Format_ARGB32);
    const QImage blue(4, 2, QImage::Format_ARGB32);
    QImage a = red; a.fill(Qt::red);
    QImage b = blue; b.fill(Qt::blue);
    QImage wipe = atk::ui::ComparisonCompositeWidget::compositeImages(a, b, CompareLayout::Wipe, 50);
    QCOMPARE(wipe.pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(wipe.pixelColor(1, 0), QColor(Qt::red));
    QCOMPARE(wipe.pixelColor(2, 0), QColor(Qt::blue));
    QCOMPARE(atk::ui::ComparisonCompositeWidget::compositeImages(a, b, CompareLayout::Wipe, 0).pixelColor(0, 0), QColor(Qt::blue));
    QCOMPARE(atk::ui::ComparisonCompositeWidget::compositeImages(a, b, CompareLayout::Wipe, 100).pixelColor(3, 0), QColor(Qt::red));
    const QColor blend = atk::ui::ComparisonCompositeWidget::compositeImages(a, b, CompareLayout::Blend, 50).pixelColor(0, 0);
    QVERIFY(std::abs(blend.red() - 127) <= 1 && std::abs(blend.blue() - 128) <= 1);
    QCOMPARE(atk::ui::ComparisonCompositeWidget::compositeImages(a, a, CompareLayout::Difference, 0).pixelColor(0, 0), QColor(Qt::black));
    QCOMPARE(atk::ui::ComparisonCompositeWidget::compositeImages(a, b, CompareLayout::Difference, 0).pixelColor(0, 0), QColor(255, 0, 255));
}

void TestComparison::viewModeSwitchPreservesPlaybackAuthority()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show(); QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    auto* view = window.findChild<QComboBox*>(QStringLiteral("CompareViewMode"));
    QVERIFY(view);
    window.playbackController()->play();
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Playing, 5000);
    qint64 previous = window.playbackController()->currentFrame();
    for (CompareLayout mode : {CompareLayout::Wipe, CompareLayout::Difference,
                               CompareLayout::Blend, CompareLayout::Stacked}) {
        view->setCurrentIndex(view->findData(static_cast<int>(mode)));
        QCOMPARE(window.compareSession()->layout(), mode);
        QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->currentFrame() > previous, 3000);
        previous = window.playbackController()->currentFrame();
    }
    window.playbackController()->pause();
}

void TestComparison::independentAndCompositeTransformsArePreserved()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show(); QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.compareVideoLane() && window.compareVideoLane()->isReady());
    window.viewerA()->showActualSize(); window.viewerA()->zoomIn();
    window.viewerB()->showActualSize(); window.viewerB()->zoomIn(); window.viewerB()->zoomIn();
    const auto a = window.viewerA()->transform();
    const auto b = window.viewerB()->transform();
    auto* view = window.findChild<QComboBox*>(QStringLiteral("CompareViewMode"));
    view->setCurrentIndex(view->findData(static_cast<int>(CompareLayout::Wipe)));
    window.comparisonComposite()->showActualSize(); window.comparisonComposite()->zoomIn();
    const auto composite = window.comparisonComposite()->transform();
    view->setCurrentIndex(view->findData(static_cast<int>(CompareLayout::SideBySide)));
    QCOMPARE(window.viewerA()->transform().scale(), a.scale());
    QCOMPARE(window.viewerB()->transform().scale(), b.scale());
    view->setCurrentIndex(view->findData(static_cast<int>(CompareLayout::Difference)));
    QCOMPARE(window.comparisonComposite()->transform().scale(), composite.scale());
}

void TestComparison::comparisonSourceSelectionsRemainAuthoritativeAcrossLayouts()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    window.show();
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();

    auto* sourceA = window.findChild<QComboBox*>(QStringLiteral("CompareSourceA"));
    auto* sourceB = window.findChild<QComboBox*>(QStringLiteral("CompareSourceB"));
    auto* view = window.findChild<QComboBox*>(QStringLiteral("CompareViewMode"));
    QVERIFY(sourceA && sourceB && view);
    const QUuid x = window.project()->entries().at(0).id;
    const QUuid z = window.project()->entries().at(1).id;
    const QUuid y = window.project()->entries().at(2).id;

    sourceA->setCurrentIndex(sourceA->findData(y));
    QCOMPARE(window.compareSession()->sourceAId(), y);
    QCOMPARE(window.project()->currentSourceId(), y);
    QCOMPARE(sourceA->currentData().toUuid(), y);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QCOMPARE(QFileInfo(window.playbackController()->metadata().filePath).absoluteFilePath(),
             QFileInfo(media("atk_compare_30fps.mkv")).absoluteFilePath());

    for (const CompareLayout layout : {CompareLayout::SideBySide, CompareLayout::Stacked,
                                       CompareLayout::Wipe, CompareLayout::Blend,
                                       CompareLayout::Difference, CompareLayout::SideBySide}) {
        view->setCurrentIndex(view->findData(static_cast<int>(layout)));
        QCOMPARE(window.compareSession()->sourceAId(), y);
        QCOMPARE(window.compareSession()->sourceBId(), z);
        QCOMPARE(window.project()->currentSourceId(), y);
        QCOMPARE(sourceA->currentData().toUuid(), y);
    }

    const QString primaryPath = window.playbackController()->metadata().filePath;
    sourceA->setCurrentIndex(sourceA->findData(z));
    QCOMPARE(window.compareSession()->sourceAId(), y);
    QCOMPARE(window.project()->currentSourceId(), y);
    QCOMPARE(sourceA->currentData().toUuid(), y);
    QCOMPARE(window.playbackController()->metadata().filePath, primaryPath);
    QCOMPARE(window.playbackController()->state(), PlayerState::Ready);

    sourceB->setCurrentIndex(sourceB->findData(x));
    QCOMPARE(window.compareSession()->sourceBId(), x);
    QCOMPARE(sourceB->currentData().toUuid(), x);
    QCOMPARE(window.compareSession()->sourceAId(), y);

    sourceA->setCurrentIndex(sourceA->findData(z));
    sourceA->setCurrentIndex(sourceA->findData(y));
    QCOMPARE(window.compareSession()->sourceAId(), y);
    QCOMPARE(window.project()->currentSourceId(), y);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QCOMPARE(QFileInfo(window.playbackController()->metadata().filePath).absoluteFilePath(),
             QFileInfo(media("atk_compare_30fps.mkv")).absoluteFilePath());
}

void TestComparison::comparisonApiSourceAStaysAuthoritativeAcrossLayoutChange()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    auto request = [&](const QString& commandName, const QJsonObject& params = {}) {
        return window.apiServer()->handleRequest(QJsonObject{
            {QStringLiteral("command"), commandName}, {QStringLiteral("params"), params}});
    };
    QVERIFY(request(QStringLiteral("set_comparison_enabled"),
                    {{QStringLiteral("enabled"), true}}).ok);
    const QUuid y = window.project()->entries().at(2).id;
    const QUuid z = window.project()->entries().at(1).id;
    QVERIFY(request(QStringLiteral("load_compare_a"),
                    {{QStringLiteral("sourceId"), y.toString(QUuid::WithoutBraces)}}).ok);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    QVERIFY(request(QStringLiteral("set_compare_view"),
                    {{QStringLiteral("mode"), QStringLiteral("blend")}}).ok);
    const QJsonObject status = request(QStringLiteral("get_status")).result;
    const QJsonObject comparison = status.value(QStringLiteral("comparison")).toObject();
    QCOMPARE(QUuid(comparison.value(QStringLiteral("sourceAId")).toString()), y);
    QCOMPARE(QUuid(comparison.value(QStringLiteral("sourceBId")).toString()), z);
    QCOMPARE(QUuid(status.value(QStringLiteral("activeSourceId")).toString()), y);
    QCOMPARE(QFileInfo(window.playbackController()->metadata().filePath).absoluteFilePath(),
             QFileInfo(media("atk_compare_30fps.mkv")).absoluteFilePath());

    const auto rejected = request(QStringLiteral("load_compare_a"),
        {{QStringLiteral("sourceId"), z.toString(QUuid::WithoutBraces)}});
    QVERIFY(!rejected.ok);
    QCOMPARE(window.compareSession()->sourceAId(), y);
    QCOMPARE(window.project()->currentSourceId(), y);
}

void TestComparison::stillImageSourceBHoldsMappedFrameWithoutAudio()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(window.openProjectFile(writeStillComparisonProject(directory)));
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->state(), PlayerState::Ready, 10000);
    command(window, "view.toggleComparison")->trigger();
    QTRY_VERIFY(window.isComparisonActive());
    QTRY_COMPARE(window.compareSession()->sourceBId(), window.project()->entries().at(1).id);
    QTRY_VERIFY_WITH_TIMEOUT(window.compareVideoLane()->isReady(), 10000);

    // B opened through the same MediaDecoder path, with the source's hold.
    const auto& b = window.compareVideoLane()->metadata();
    QVERIFY(b.isStillImage);
    QVERIFY(!b.hasAudio);
    QCOMPARE(b.frameCount, qint64(48));

    // Matching 24/1 grids map A frame N to B frame N exactly.
    window.playbackController()->seekFrame(24);
    QTRY_COMPARE_WITH_TIMEOUT(window.playbackController()->currentFrame(), qint64(24), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.compareVideoLane()->presentedFrameIndex(), qint64(24), 5000);
    const QImage reference = QImage(media("atk_still_320x180.png")).convertToFormat(QImage::Format_RGB32);
    QCOMPARE(window.compareVideoLane()->presentedFrame().image, reference);

    // Selecting the still as the soundtrack is silence, not an error.
    auto* audioMode = window.findChild<QComboBox*>(QStringLiteral("CompareAudioMode"));
    QVERIFY(audioMode);
    audioMode->setCurrentIndex(1);
    QTRY_COMPARE(window.compareSession()->audioMode(), atk::playback::CompareAudioMode::SourceB);
    QTest::qWait(300);
    QVERIFY(!window.playbackController()->comparisonAudioAvailable());
    QVERIFY(window.playbackController()->state() != PlayerState::Error);

    window.playbackController()->stepForward();
    QTRY_COMPARE_WITH_TIMEOUT(window.compareVideoLane()->presentedFrameIndex(), qint64(25), 5000);
}

QTEST_MAIN(TestComparison)
void TestComparison::laneWithoutRangeRunsToTheClipsLastFrame()
{
    // Comparison can start before the playlist has probed source B, when its
    // frame count is still 0. That used to hold B on its first frame whatever
    // the offset (and made offsetControlsUseExactTransientTimeAndReanchor flaky).
    auto unprobed = std::make_shared<atk::media::MediaSource>(media("atk_compare_30fps.mkv"));
    atk::playback::CompareVideoLane lane;
    lane.open(QUuid::createUuid(), unprobed, 0, -1);
    lane.synchronizeTo(500'000); // remember a pending time when no A frame is supplied
    QTRY_VERIFY_WITH_TIMEOUT(lane.isReady(), 10000);
    QVERIFY(lane.metadata().effectiveFrameCount() > 15);
    QCOMPARE(lane.requestedFrame(), qint64(15));
    QTRY_COMPARE(lane.presentedFrameIndex(), qint64(15));

    // An explicit playback range still bounds it.
    lane.open(QUuid::createUuid(), unprobed, 2, 6);
    QTRY_VERIFY_WITH_TIMEOUT(lane.isReady(), 10000);
    lane.synchronizeTo(500'000);
    QCOMPARE(lane.requestedFrame(), qint64(6));
}

#include "tst_comparison.moc"
