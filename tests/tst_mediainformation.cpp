#include "media/MediaMetadata.h"
#include "playback/PlaybackController.h"
#include "ui/MainWindow.h"
#include "ui/MediaInformationDialog.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>

namespace {

QString fixture(const char* name)
{
    return QStringLiteral(ATK_TEST_MEDIA_DIR "/") + QString::fromLatin1(name);
}

QLabel* value(atk::ui::MediaInformationDialog* dialog, const char* key)
{
    return dialog->findChild<QLabel*>(QStringLiteral("MediaInfo%1").arg(QString::fromLatin1(key)));
}

} // namespace

class TestMediaInformation : public QObject {
    Q_OBJECT

private slots:
    void formatsMetadataAndCopiesSafely();
    void commandOwnsOneRefreshingDialog();
    void switchMatrixAtCurrentFrame();
    void stillImageIsLabelled();
};

void TestMediaInformation::formatsMetadataAndCopiesSafely()
{
    atk::ui::MediaInformationDialog dialog;
    QCOMPARE(value(&dialog, "Name")->text(), QStringLiteral("No Media"));
    QCOMPARE(value(&dialog, "Source")->text(), QStringLiteral("—"));

    atk::media::MediaMetadata metadata;
    metadata.filePath = QStringLiteral("C:/private/production/shot010/review.mov");
    metadata.fileName = QStringLiteral("C:/private/production/shot010/review.mov");
    metadata.hasVideo = true;
    metadata.videoCodecName = QStringLiteral("h264");
    metadata.videoCodecLongName = QStringLiteral("H.264 / AVC");
    metadata.pixelFormatName = QStringLiteral("yuv420p");
    metadata.resolution = QSize(1920, 1080);
    metadata.frameRate = { 24000, 1001 };
    metadata.durationUs = 6'667'000;
    metadata.hasAudio = true;
    metadata.audioCodecName = QStringLiteral("aac");
    metadata.audioCodecLongName = QStringLiteral("AAC");
    metadata.audioChannelCount = 2;
    metadata.audioChannelLayout = QStringLiteral("stereo");
    metadata.audioSampleRate = 48000;

    dialog.setMediaInformation(metadata, 160);
    QCOMPARE(value(&dialog, "Name")->text(), QStringLiteral("review.mov"));
    QCOMPARE(value(&dialog, "Source")->text(), QStringLiteral("review.mov"));
    QCOMPARE(value(&dialog, "Type")->text(), QStringLiteral("Video"));
    QCOMPARE(value(&dialog, "Duration")->text(), QStringLiteral("00:00:06.667"));
    QCOMPARE(value(&dialog, "NormalSize")->text(), QStringLiteral("1920 × 1080"));
    QCOMPARE(value(&dialog, "CurrentSize")->text(), QStringLiteral("—"));
    QCOMPARE(value(&dialog, "Frames")->text(), QStringLiteral("160"));
    QCOMPARE(value(&dialog, "FrameRate")->text(), QStringLiteral("23.976 fps"));
    QCOMPARE(value(&dialog, "VideoCodec")->text(), QStringLiteral("H.264 (AVC)"));
    QCOMPARE(value(&dialog, "PixelFormat")->text(), QStringLiteral("yuv420p"));
    QCOMPARE(value(&dialog, "AudioCodec")->text(), QStringLiteral("AAC"));
    QCOMPARE(value(&dialog, "Channels")->text(), QStringLiteral("2 (Stereo)"));
    QCOMPARE(value(&dialog, "SampleRate")->text(), QStringLiteral("48000 Hz"));

    const QList<QPair<QString, QString>> friendlyVideoCodecs{
        { QStringLiteral("h264"), QStringLiteral("H.264 (AVC)") },
        { QStringLiteral("hevc"), QStringLiteral("HEVC (H.265)") },
        { QStringLiteral("prores"), QStringLiteral("ProRes") },
        { QStringLiteral("unknown_codec"), QStringLiteral("UNKNOWN_CODEC") },
    };
    for (const auto& [shortName, expected] : friendlyVideoCodecs) {
        metadata.videoCodecName = shortName;
        metadata.videoCodecLongName = QStringLiteral("Verbose FFmpeg description");
        dialog.setMediaInformation(metadata, 160);
        QCOMPARE(value(&dialog, "VideoCodec")->text(), expected);
    }

    metadata.videoCodecName.clear();
    metadata.videoCodecLongName = QStringLiteral("Available Long Name");
    dialog.setMediaInformation(metadata, 160);
    QCOMPARE(value(&dialog, "VideoCodec")->text(), QStringLiteral("Available Long Name"));

    metadata.videoCodecName = QStringLiteral("h264");
    metadata.videoCodecLongName = QStringLiteral("H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10");
    metadata.audioCodecName = QStringLiteral("opus");
    metadata.audioCodecLongName = QStringLiteral("Opus (Opus Interactive Audio Codec)");
    dialog.setMediaInformation(metadata, 160);
    QCOMPARE(value(&dialog, "AudioCodec")->text(), QStringLiteral("Opus"));

    const QString copied = dialog.copyText();
    QVERIFY(copied.contains(QStringLiteral("Source: review.mov")));
    QVERIFY(copied.contains(QStringLiteral("Type: Video")));
    QVERIFY(copied.contains(QStringLiteral("Frames: 160")));
    QVERIFY(copied.contains(QStringLiteral("Codec: H.264 (AVC)")));
    QVERIFY(copied.contains(QStringLiteral("Codec: Opus")));
    QVERIFY(!copied.contains(QStringLiteral("MPEG-4 part 10")));
    QVERIFY(!copied.contains(QStringLiteral("C:/private")));
    dialog.findChild<QPushButton*>(QStringLiteral("MediaInfoCopy"))->click();
    QCOMPARE(QApplication::clipboard()->text(), copied);

    metadata.audioCodecName = QStringLiteral("aac");
    metadata.audioCodecLongName = QStringLiteral("AAC (Advanced Audio Coding)");
    dialog.setMediaInformation(metadata, 160);
    QCOMPARE(value(&dialog, "AudioCodec")->text(), QStringLiteral("AAC"));

    metadata.hasAudio = false;
    dialog.setMediaInformation(metadata, 160);
    QCOMPARE(value(&dialog, "AudioCodec")->text(), QStringLiteral("None"));
    QCOMPARE(value(&dialog, "Channels")->text(), QStringLiteral("—"));
    QCOMPARE(value(&dialog, "SampleRate")->text(), QStringLiteral("—"));
}

void TestMediaInformation::commandOwnsOneRefreshingDialog()
{
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    atk::ui::MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    auto* action = window.findChild<QAction*>(QStringLiteral("view.mediaInformation"));
    QVERIFY(action);
    action->trigger();
    auto dialogs = window.findChildren<atk::ui::MediaInformationDialog*>();
    QCOMPARE(dialogs.size(), 1);
    auto* dialog = dialogs.first();
    QCOMPARE(value(dialog, "Name")->text(), QStringLiteral("No Media"));

    action->trigger();
    QCOMPARE(window.findChildren<atk::ui::MediaInformationDialog*>().size(), 1);

    dialog->close();
    QTRY_VERIFY(window.findChildren<atk::ui::MediaInformationDialog*>().isEmpty());
    action->trigger();
    dialog = window.findChild<atk::ui::MediaInformationDialog*>();
    QVERIFY(dialog);

    window.playbackController()->openMedia(fixture("atk_fixture_48f.mkv"));
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->hasMedia(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(value(dialog, "Source")->text(),
                              QStringLiteral("atk_fixture_48f.mkv"), 10000);
    QCOMPARE(value(dialog, "Frames")->text(), QStringLiteral("48"));
    QCOMPARE(value(dialog, "NormalSize")->text(), QStringLiteral("640 × 360"));
    QCOMPARE(value(dialog, "FrameRate")->text(), QStringLiteral("24 fps"));
    QVERIFY(value(dialog, "VideoCodec")->text() != QStringLiteral("—"));
    QVERIFY(value(dialog, "AudioCodec")->text() != QStringLiteral("None"));
    QCOMPARE(value(dialog, "SampleRate")->text(), QStringLiteral("48000 Hz"));

    window.playbackController()->openMedia(fixture("atk_compare_5994fps.mkv"));
    QTRY_COMPARE_WITH_TIMEOUT(value(dialog, "Source")->text(),
                              QStringLiteral("atk_compare_5994fps.mkv"), 10000);
    QCOMPARE(value(dialog, "NormalSize")->text(), QStringLiteral("320 × 180"));
    QCOMPARE(value(dialog, "FrameRate")->text(), QStringLiteral("59.940 fps"));
    QCOMPARE(value(dialog, "AudioCodec")->text(), QStringLiteral("None"));

    window.playbackController()->closeMedia();
    QTRY_COMPARE(value(dialog, "Name")->text(), QStringLiteral("No Media"));
    QCOMPARE(value(dialog, "Source")->text(), QStringLiteral("—"));
}

void TestMediaInformation::switchMatrixAtCurrentFrame()
{
    using atk::media::VideoMatrix;
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    atk::ui::MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    auto* menu = window.findChild<QMenu*>(QStringLiteral("VideoColorMenu"));
    QVERIFY(menu);
    auto* viewMenu = qobject_cast<QMenu*>(menu->parent());
    QVERIFY(viewMenu);
    viewMenu->aboutToShow();
    QVERIFY(!menu->isEnabled());
    auto* automatic = menu->findChild<QAction*>(QStringLiteral("VideoColorAuto"));
    auto* bt601 = menu->findChild<QAction*>(QStringLiteral("VideoColor601"));
    auto* bt709 = menu->findChild<QAction*>(QStringLiteral("VideoColor709"));
    QVERIFY(automatic && bt601 && bt709);
    auto* player = window.playbackController();
    window.openMediaFile(fixture("atk_fixture_48f.mkv"));
    QTRY_VERIFY_WITH_TIMEOUT(player->currentVideoFrame().isValid(), 10000);
    player->seekFrame(8);
    QTRY_COMPARE_WITH_TIMEOUT(player->currentVideoFrame().frameIndex, 8, 5000);
    const QImage original = player->currentVideoFrame().image;
    viewMenu->aboutToShow();
    QVERIFY(menu->isEnabled() && automatic->isChecked());
    QVERIFY(automatic->text().contains(QStringLiteral("BT.709 estimated")));
    window.findChild<QAction*>(QStringLiteral("view.mediaInformation"))->trigger();
    auto* dialog = window.findChild<atk::ui::MediaInformationDialog*>();
    QVERIFY(dialog);
    QVERIFY(dialog->copyText().contains(QStringLiteral("BT.709 estimated / Limited range")));

    bt601->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(player->currentVideoFrame().videoColor.matrix, VideoMatrix::Bt601, 5000);
    QCOMPARE(player->currentVideoFrame().frameIndex, 8);
    const QImage alternate = player->currentVideoFrame().image;
    QVERIFY(alternate != original);
    QCOMPARE(value(dialog, "VideoColor")->text(), QStringLiteral("BT.601 / Limited range"));
    player->stepBackward();
    QTRY_COMPARE_WITH_TIMEOUT(player->currentVideoFrame().frameIndex, 7, 5000);
    QCOMPARE(player->currentVideoFrame().videoColor.matrix, VideoMatrix::Bt601);
    player->stepForward();
    QTRY_COMPARE_WITH_TIMEOUT(player->currentVideoFrame().frameIndex, 8, 5000);
    QCOMPARE(player->currentVideoFrame().image, alternate);

    viewMenu->aboutToShow();
    QVERIFY(bt601->isChecked() && !automatic->isChecked());
    bt709->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(player->currentVideoFrame().videoColor.matrix, VideoMatrix::Bt709, 5000);
    QVERIFY(!player->currentVideoFrame().videoColor.inferred);
    QCOMPARE(player->currentVideoFrame().image, original);
    bt601->trigger();
    automatic->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(player->currentVideoFrame().videoColor.inferred, 5000);
    QCOMPARE(player->currentVideoFrame().frameIndex, 8);
    QCOMPARE(player->currentVideoFrame().image, original);
}

void TestMediaInformation::stillImageIsLabelled()
{
    QTemporaryDir settingsDir;
    QVERIFY(settingsDir.isValid());
    atk::ui::MainWindow window(settingsDir.filePath(QStringLiteral("settings.ini")));
    window.findChild<QAction*>(QStringLiteral("view.mediaInformation"))->trigger();
    auto* dialog = window.findChild<atk::ui::MediaInformationDialog*>();
    QVERIFY(dialog);

    window.playbackController()->openMedia(fixture("atk_still_320x180.png"), {24, {24, 1}});
    QTRY_VERIFY_WITH_TIMEOUT(window.playbackController()->hasMedia(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(value(dialog, "Source")->text(),
                              QStringLiteral("atk_still_320x180.png"), 10000);
    QCOMPARE(value(dialog, "Type")->text(), QStringLiteral("Still image"));
    QCOMPARE(value(dialog, "Frames")->text(), QStringLiteral("24"));
    QCOMPARE(value(dialog, "FrameRate")->text(), QStringLiteral("24 fps"));
    QCOMPARE(value(dialog, "Duration")->text(), QStringLiteral("00:00:01.000"));
    QCOMPARE(value(dialog, "NormalSize")->text(), QStringLiteral("320 × 180"));
    QCOMPARE(value(dialog, "VideoCodec")->text(), QStringLiteral("PNG"));
    QCOMPARE(value(dialog, "VideoColor")->text(), QStringLiteral("—"));
    QCOMPARE(window.playbackController()->currentVideoFrame().videoColor.matrix, atk::media::VideoMatrix::None);
    QCOMPARE(value(dialog, "AudioCodec")->text(), QStringLiteral("None"));
    QVERIFY(dialog->copyText().contains(QStringLiteral("Type: Still image")));
}

QTEST_MAIN(TestMediaInformation)
#include "tst_mediainformation.moc"
