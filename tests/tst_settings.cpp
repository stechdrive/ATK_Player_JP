#include "core/commands/CommandDefinitions.h"
#include "core/Version.h"
#include "review/ReviewLibrary.h"
#include "ui/ApplicationSettings.h"
#include "ui/PreferencesDialog.h"
#include "ui/MainWindow.h"
#include "api/ApiServer.h"
#include "ui/TimelineWidget.h"
#include "ui/commands/CommandRegistry.h"

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QDockWidget>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QKeySequence>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QTimer>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QHostAddress>
#include <QTest>
#include <QToolButton>
#include <QTableWidget>
#include <QKeySequenceEdit>
#include <QPushButton>
#include <QComboBox>
#include <QSpinBox>
#include <QWidget>

using atk::commands::CommandId;
using atk::ui::ApplicationSettings;
using atk::ui::CommandRegistry;
using atk::ui::PreferencesDialog;

class TestSettings : public QObject {
    Q_OBJECT
private slots:
    void defaultsValidationAndPersistence();
    void portableSettingsFollowTheExecutable();
    void portableSettingsRejectAnUnwritableLocation();
    void shortcutOverridesDistinguishClearAndDefault();
    void registryUpdatesActionsAtRuntime();
    void conflictDetectionIdentifiesStableCommand();
    void bracketKeysAreBrushSizeOnlyWhileDrawing();
    void customKeysTakePrecedenceOverNewDefaults();
    void preferencesCancelDoesNotWriteSettings();
    void textEditingKeepsTypingShortcuts();
    void spacePlaysFromFieldsThatDoNotTypeIt();
    void mainWindowLoadsReviewAndShortcutPreferences();
    void windowAndDockStateRoundTrip();
    void bookmarksPanelStartsClosed();
    void welcomeShownOncePerVersion();
    void transportIconsAndTooltipsReuseActions();
    void requiredM2ShortcutDefaultsRemainSafe();
    void shortcutEditorClearAndResetSelected();
    void muteAndVolumePopupPersistAndSynchronize();
    void recentProjectsAndReopenPreference();
    void apiDefaultsPersistenceAndPortFailure();
    void apiProjectSaveAsRoundTripPersistsFilenameName();
    void stillImageHoldPreference();
    void imageSequenceRatePreference();
};

void TestSettings::portableSettingsFollowTheExecutable()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QDir base(temp.path());
    const QString first = base.filePath(QStringLiteral("ATK JP 日本語"));
    const QString second = base.filePath(QStringLiteral("移動先"));
    QVERIFY(base.mkpath(first));
    QVERIFY(ApplicationSettings::portableIniPath(first).isEmpty());
    QVERIFY(!QFileInfo::exists(QDir(first).filePath(QStringLiteral("data"))));
    QFile marker(QDir(first).filePath(QStringLiteral("portable.flag")));
    QVERIFY(marker.open(QIODevice::WriteOnly));
    marker.close();
    const auto ini = ApplicationSettings::portableIniPath(first);
    const QString external = base.filePath(QStringLiteral("外部/clip.mov"));
    const QString project = QStringLiteral("素材/カット 12.atkproj");
    QCOMPARE(ini, QDir(first).filePath(QStringLiteral("data/ATKPlayer.ini")));
    QVERIFY(ApplicationSettings::preparePortableStorage(ini));
    {
        ApplicationSettings prefs(ini);
        QCOMPARE(prefs.language(), QStringLiteral("ja"));
        QVERIFY(!prefs.apiEnabled());
        prefs.setLanguage(QStringLiteral("en"));
        auto options = prefs.footageOverlay();
        options.offset = -17;
        prefs.setFootageOverlay(options);
        prefs.addRecentProject(QDir(first).filePath(project));
        prefs.setLastRosterPath(external);
        prefs.sync();
        atk::review::ReviewLibrary library(QDir(first).filePath(QStringLiteral("data/reviews.json")));
        atk::review::ReviewInfo review;
        review.folder = QDir(first).filePath(QStringLiteral("素材"));
        review.projectPath = QDir(first).filePath(project);
        review.previewClips = {QDir(first).filePath(QStringLiteral("素材/clip.mov")), external};
        library.add(review);
        QVERIFY(library.save());
    }
    QVERIFY(base.rename(first, second));
    const auto moved = ApplicationSettings::portableIniPath(second);
    QVERIFY(moved.startsWith(second));
    QVERIFY(ApplicationSettings::preparePortableStorage(moved));
    ApplicationSettings prefs(moved);
    QCOMPARE(prefs.language(), QStringLiteral("en"));
    QCOMPARE(prefs.footageOverlay().offset, -17);
    QCOMPARE(prefs.lastProjectPath(), QDir(second).filePath(project));
    QCOMPARE(prefs.recentProjects(), QStringList{QDir(second).filePath(project)});
    QCOMPARE(prefs.lastRosterPath(), external);
    atk::review::ReviewLibrary library(QDir(second).filePath(QStringLiteral("data/reviews.json")));
    QVERIFY(library.load());
    const auto* review = library.findByProject(prefs.lastProjectPath());
    QVERIFY(review);
    QCOMPARE(review->folder, QDir(second).filePath(QStringLiteral("素材")));
    QCOMPARE(review->previewClips.value(0), QDir(second).filePath(QStringLiteral("素材/clip.mov")));
    QCOMPARE(review->previewClips.value(1), external);
    QVERIFY(!QFileInfo::exists(ini));
    QVERIFY(ApplicationSettings::portableIniPath(temp.path()).isEmpty());
}

void TestSettings::portableSettingsRejectAnUnwritableLocation()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir base(temp.path());
    QFile dataFile(base.filePath(QStringLiteral("data")));
    QVERIFY(dataFile.open(QIODevice::WriteOnly));
    dataFile.close();
    QVERIFY(!ApplicationSettings::preparePortableStorage(base.filePath(QStringLiteral("data/ATKPlayer.ini"))));
    QVERIFY(base.mkpath(QStringLiteral("config/ATKPlayer.ini")));
    QVERIFY(!ApplicationSettings::preparePortableStorage(base.filePath(QStringLiteral("config/ATKPlayer.ini"))));
    QVERIFY(dataFile.exists());
}

void TestSettings::apiProjectSaveAsRoundTripPersistsFilenameName()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString settingsPath = directory.filePath(QStringLiteral("settings.ini"));
    atk::ui::MainWindow window(settingsPath);
    auto request = [&](const QString& command, const QJsonObject& params = QJsonObject{}) {
        return window.apiServer()->handleRequest(QJsonObject{
            {QStringLiteral("command"), command}, {QStringLiteral("params"), params}});
    };
    const auto touch = [&](const QString& name) {
        const QString path = directory.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return QString{};
        file.write("not media; source identity test only");
        file.close();
        return QFileInfo(path).absoluteFilePath();
    };
    const QString a = touch(QStringLiteral("a.mov"));
    const QString b = touch(QStringLiteral("b.mov"));
    const QString c = touch(QStringLiteral("c.mov"));
    QVERIFY(!a.isEmpty() && !b.isEmpty() && !c.isEmpty());

    QVERIFY(request(QStringLiteral("new_project")).ok);
    QVERIFY(request(QStringLiteral("add_media"), {{QStringLiteral("paths"), QJsonArray{a, b}}}).ok);
    const auto beforeFailure = request(QStringLiteral("get_status")).result;
    const QString blockedPath = directory.filePath(QStringLiteral("Blocked.atkproj"));
    QVERIFY(QDir().mkpath(blockedPath));
    const QStringList recentBeforeFailure = ApplicationSettings(settingsPath).recentProjects();
    QVERIFY(!request(QStringLiteral("save_project_as"),
                     {{QStringLiteral("path"), blockedPath}}).ok);
    const auto afterFailure = request(QStringLiteral("get_status")).result;
    QCOMPARE(afterFailure.value(QStringLiteral("projectName")),
             beforeFailure.value(QStringLiteral("projectName")));
    QCOMPARE(afterFailure.value(QStringLiteral("projectPath")),
             beforeFailure.value(QStringLiteral("projectPath")));
    QCOMPARE(afterFailure.value(QStringLiteral("projectDirty")),
             beforeFailure.value(QStringLiteral("projectDirty")));
    QCOMPARE(ApplicationSettings(settingsPath).recentProjects(), recentBeforeFailure);

    const QString projectPath = directory.filePath(QStringLiteral("RoundTrip.atkproj"));
    QVERIFY(request(QStringLiteral("save_project_as"), {{QStringLiteral("path"), projectPath}}).ok);
    auto status = request(QStringLiteral("get_status")).result;
    QCOMPARE(status.value(QStringLiteral("projectName")).toString(), QStringLiteral("RoundTrip"));
    QVERIFY(!status.value(QStringLiteral("projectDirty")).toBool());

    QVERIFY(request(QStringLiteral("add_media"), {{QStringLiteral("path"), c}}).ok);
    QVERIFY(request(QStringLiteral("get_status")).result
                .value(QStringLiteral("projectDirty")).toBool());
    QVERIFY(!request(QStringLiteral("open_project"), {{QStringLiteral("path"), projectPath}}).ok);
    QVERIFY(request(QStringLiteral("open_project"), {
        {QStringLiteral("path"), projectPath}, {QStringLiteral("discardUnsaved"), true}}).ok);
    status = request(QStringLiteral("get_status")).result;
    QCOMPARE(status.value(QStringLiteral("projectName")).toString(), QStringLiteral("RoundTrip"));
    QCOMPARE(status.value(QStringLiteral("projectPath")).toString(),
             QFileInfo(projectPath).absoluteFilePath());
    QVERIFY(!status.value(QStringLiteral("projectDirty")).toBool());
    QCOMPARE(request(QStringLiteral("list_sources")).result
                 .value(QStringLiteral("sources")).toArray().size(), 2);
}

void TestSettings::recentProjectsAndReopenPreference()
{
    QTemporaryDir directory;
    ApplicationSettings settings(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(!settings.reopenLastProject());
    for (int i = 0; i < 12; ++i) settings.addRecentProject(directory.filePath(QStringLiteral("%1.atkproj").arg(i)));
    QCOMPARE(settings.recentProjects().size(), ApplicationSettings::maximumRecentProjects());
    const QString first = settings.recentProjects().first();
    settings.addRecentProject(first);
    QCOMPARE(settings.recentProjects().first(), first);
    QCOMPARE(settings.recentProjects().count(first), 1);
    QCOMPARE(settings.lastProjectPath(), first);
    settings.setReopenLastProject(true); QVERIFY(settings.reopenLastProject());
    settings.clearRecentProjects(); QVERIFY(settings.recentProjects().isEmpty());
}

void TestSettings::defaultsValidationAndPersistence()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    ApplicationSettings settings(file);
    QVERIFY(settings.restoreWindowLayout());
    QVERIFY(settings.audioScrubEnabled());
    QVERIFY(settings.frameStepAudioEnabled());
    QVERIFY(settings.bookmarkSnapEnabled());
    QCOMPARE(settings.volume(), 1.0);
    QVERIFY(!settings.muted());
    QVERIFY(!settings.apiEnabled());
    QCOMPARE(settings.apiPort(), 45571);
    settings.setAudioScrubEnabled(false);
    settings.setFrameStepAudioEnabled(false);
    settings.setBookmarkSnapEnabled(false);
    settings.setRestoreWindowLayout(false);
    settings.setVolume(0.35);
    settings.setMuted(true);
    settings.setApiEnabled(true);
    settings.setApiPort(45672);
    settings.setWindowGeometry(QByteArray("geometry"));
    settings.setWindowState(QByteArray("state"));
    settings.sync();

    ApplicationSettings reopened(file);
    QVERIFY(!reopened.restoreWindowLayout());
    QVERIFY(!reopened.audioScrubEnabled());
    QVERIFY(!reopened.frameStepAudioEnabled());
    QVERIFY(!reopened.bookmarkSnapEnabled());
    QCOMPARE(reopened.volume(), 0.35);
    QVERIFY(reopened.muted());
    QVERIFY(reopened.apiEnabled());
    QCOMPARE(reopened.apiPort(), 45672);
    QCOMPARE(reopened.windowGeometry(), QByteArray("geometry"));
    QCOMPARE(reopened.windowState(), QByteArray("state"));

    QSettings raw(file, QSettings::IniFormat);
    raw.setValue(QStringLiteral("review/volume"), QStringLiteral("invalid"));
    raw.setValue(QStringLiteral("review/audioScrub"), QStringLiteral("maybe"));
    raw.sync();
    ApplicationSettings invalid(file);
    QCOMPARE(invalid.volume(), ApplicationSettings::defaultVolume());
    QCOMPARE(invalid.audioScrubEnabled(), ApplicationSettings::defaultAudioScrubEnabled());
    invalid.resetAll();
    QVERIFY(invalid.restoreWindowLayout());
    QVERIFY(invalid.audioScrubEnabled());
    QVERIFY(invalid.frameStepAudioEnabled());
    QVERIFY(invalid.bookmarkSnapEnabled());
}

void TestSettings::apiDefaultsPersistenceAndPortFailure()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    {
        atk::ui::MainWindow disabled(file);
        QVERIFY(!disabled.apiServer()->isRunning());
    }

    QTcpServer occupied;
    QVERIFY(occupied.listen(QHostAddress::LocalHost, 0));
    ApplicationSettings settings(file);
    settings.setApiEnabled(true);
    settings.setApiPort(occupied.serverPort());
    settings.sync();
    atk::ui::MainWindow blocked(file);
    QVERIFY(!blocked.apiServer()->isRunning());
    QVERIFY(!blocked.apiServer()->errorString().isEmpty());
}

void TestSettings::muteAndVolumePopupPersistAndSynchronize()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    ApplicationSettings settings(file); settings.setVolume(0.5); settings.setMuted(true); settings.sync();
    atk::ui::MainWindow window(file);
    QCOMPARE(window.playbackController()->volume(), qreal(0.5));
    QVERIFY(window.playbackController()->isMuted());
    auto* mute = window.findChild<QAction*>(QStringLiteral("audio.toggleMute"));
    auto* volume = window.findChild<QToolButton*>(QStringLiteral("TransportVolumeButton"));
    QVERIFY(mute && mute->isChecked());
    QVERIFY(volume && volume->menu());
    mute->trigger();
    QVERIFY(!window.playbackController()->isMuted());
    ApplicationSettings reopened(file);
    QVERIFY(!reopened.muted());
}

void TestSettings::shortcutOverridesDistinguishClearAndDefault()
{
    QTemporaryDir directory;
    ApplicationSettings settings(directory.filePath(QStringLiteral("settings.ini")));
    QVERIFY(settings.setShortcutOverride(QStringLiteral("view.zoomFit"), QStringLiteral("Ctrl+Alt+F")));
    QVERIFY(settings.setShortcutOverride(QStringLiteral("playback.addRangeBookmark"), QString()));
    QVERIFY(!settings.setShortcutOverride(QStringLiteral("unknown.command"), QStringLiteral("F9")));
    settings.sync();
    const auto overrides = settings.shortcutOverrides();
    QCOMPARE(overrides.value(QStringLiteral("view.zoomFit")), QStringLiteral("Ctrl+Alt+F"));
    QVERIFY(overrides.contains(QStringLiteral("playback.addRangeBookmark")));
    QVERIFY(overrides.value(QStringLiteral("playback.addRangeBookmark")).isEmpty());
    settings.resetShortcutOverride(QStringLiteral("view.zoomFit"));
    QVERIFY(!settings.shortcutOverrides().contains(QStringLiteral("view.zoomFit")));
    settings.resetAllShortcuts();
    QVERIFY(settings.shortcutOverrides().isEmpty());
}

void TestSettings::registryUpdatesActionsAtRuntime()
{
    CommandRegistry registry;
    QAction* fit = registry.action(CommandId::ZoomFit);
    QVERIFY(fit);
    QSignalSpy changed(fit, &QAction::changed);
    registry.setShortcut(CommandId::ZoomFit, QKeySequence(QStringLiteral("Ctrl+Alt+F")));
    QCOMPARE(fit->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+F")));
    QVERIFY(changed.count() > 0);
    registry.setShortcut(CommandId::ZoomFit, QKeySequence());
    QVERIFY(fit->shortcut().isEmpty());
    registry.resetShortcutsToDefaults();
    QCOMPARE(fit->shortcut(), QKeySequence(QStringLiteral("Ctrl+0")));
}

void TestSettings::conflictDetectionIdentifiesStableCommand()
{
    QHash<QString, QString> shortcuts;
    shortcuts.insert(QStringLiteral("playback.addBookmark"), QStringLiteral("B"));
    shortcuts.insert(QStringLiteral("view.zoomFit"), QStringLiteral("Ctrl+0"));
    QCOMPARE(PreferencesDialog::conflictingCommand(
        shortcuts, QStringLiteral("view.zoomFit"), QKeySequence(QStringLiteral("B"))),
        QStringLiteral("playback.addBookmark"));
    QVERIFY(PreferencesDialog::conflictingCommand(
        shortcuts, QStringLiteral("view.zoomFit"), QKeySequence()).isEmpty());
}

void TestSettings::bracketKeysAreBrushSizeOnlyWhileDrawing()
{
    using atk::commands::CommandId;
    // Users can still explicitly configure shared keys in Preferences.
    QHash<QString, QString> shortcuts;
    shortcuts.insert(QStringLiteral("draw.brushSizeDown"), QStringLiteral("["));
    shortcuts.insert(QStringLiteral("playback.setRangeIn"), QStringLiteral("["));
    QVERIFY(PreferencesDialog::conflictingCommand(
        shortcuts, QStringLiteral("playback.setRangeIn"), QKeySequence(QStringLiteral("["))).isEmpty());
    QCOMPARE(PreferencesDialog::conflictingCommand(
        shortcuts, QStringLiteral("playback.addBookmark"), QKeySequence(QStringLiteral("["))),
        QStringLiteral("playback.setRangeIn"));

    atk::ui::CommandRegistry registry;
    QAction* in = registry.action(CommandId::SetRangeIn);
    QAction* smaller = registry.action(CommandId::DecreaseBrushSize);
    QCOMPARE(in->shortcut(), QKeySequence(QStringLiteral("I")));
    QCOMPARE(smaller->shortcut(), QKeySequence(QStringLiteral("[")));
    registry.setDrawing(true);
    QCOMPARE(in->shortcutContext(), Qt::WindowShortcut);
    QCOMPARE(smaller->shortcutContext(), Qt::WindowShortcut);
    registry.setDrawing(false);
    registry.applyShortcutOverrides(shortcuts);
    QCOMPARE(in->shortcut(), smaller->shortcut());
    QCOMPARE(in->shortcutContext(), Qt::WindowShortcut);
    QCOMPARE(smaller->shortcutContext(), Qt::WidgetShortcut);
    registry.setDrawing(true);
    QCOMPARE(in->shortcutContext(), Qt::WidgetShortcut);
    QCOMPARE(smaller->shortcutContext(), Qt::WindowShortcut);
    // Keys that are not shared stay on while drawing.
    QCOMPARE(registry.action(CommandId::AddBookmark)->shortcutContext(), Qt::WindowShortcut);
    registry.setDrawing(false);
    QCOMPARE(in->shortcutContext(), Qt::WindowShortcut);
    QCOMPARE(smaller->shortcutContext(), Qt::WidgetShortcut);
}

void TestSettings::customKeysTakePrecedenceOverNewDefaults()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("keys.ini"));
    ApplicationSettings settings(path);
    QVERIFY(settings.setShortcutOverride(QStringLiteral("playback.addBookmark"), QStringLiteral("I")));
    QVERIFY(settings.setShortcutOverride(QStringLiteral("view.zoomFit"), QStringLiteral("O")));
    settings.sync();

    CommandRegistry registry;
    registry.applyShortcutOverrides(ApplicationSettings(path).shortcutOverrides());
    QCOMPARE(registry.action(CommandId::AddBookmark)->shortcut(), QKeySequence(QStringLiteral("I")));
    QCOMPARE(registry.action(CommandId::ZoomFit)->shortcut(), QKeySequence(QStringLiteral("O")));
    QVERIFY(registry.action(CommandId::SetRangeIn)->shortcut().isEmpty());
    QVERIFY(registry.action(CommandId::SetRangeOut)->shortcut().isEmpty());
    QCOMPARE(settings.shortcutOverrides().size(), 2);

    // Restoring the new default asks before taking a key from an existing command.
    PreferencesDialog dialog(settings, registry);
    auto* table = dialog.findChild<QTableWidget*>(QStringLiteral("ShortcutTable"));
    auto* reset = dialog.findChild<QPushButton*>(QStringLiteral("ResetSelectedShortcut"));
    QVERIFY(table && reset);
    const auto in = QStringLiteral("playback.setRangeIn");
    const auto bookmark = QStringLiteral("playback.addBookmark");
    for (int row = 0; row < table->rowCount(); ++row)
        if (table->item(row, 0)->data(Qt::UserRole).toString() == in)
            table->setCurrentCell(row, 0);
    QVERIFY(table->currentItem());
    QCOMPARE(table->currentItem()->data(Qt::UserRole).toString(), in);
    for (auto answer : {QMessageBox::Cancel, QMessageBox::Yes}) {
        bool asked = false;
        QTimer::singleShot(0, &dialog, [&dialog, &asked, answer] {
            if (auto* prompt = dialog.findChild<QMessageBox*>()) {
                asked = true;
                prompt->button(answer)->click();
            }
        });
        reset->click();
        QVERIFY(asked);
        const bool accepted = answer == QMessageBox::Yes;
        QCOMPARE(dialog.shortcuts().value(in), accepted ? QStringLiteral("I") : QString());
        QCOMPARE(dialog.shortcuts().value(bookmark), accepted ? QString() : QStringLiteral("I"));
    }

    QVERIFY(settings.setShortcutOverride(QStringLiteral("playback.setRangeIn"), QStringLiteral("Alt+I")));
    QVERIFY(settings.setShortcutOverride(QStringLiteral("playback.setRangeOut"), QString()));
    registry.resetShortcutsToDefaults();
    registry.applyShortcutOverrides(settings.shortcutOverrides());
    QCOMPARE(registry.action(CommandId::SetRangeIn)->shortcut(), QKeySequence(QStringLiteral("Alt+I")));
    QVERIFY(registry.action(CommandId::SetRangeOut)->shortcut().isEmpty());
}

void TestSettings::preferencesCancelDoesNotWriteSettings()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    ApplicationSettings settings(file);
    CommandRegistry registry;
    PreferencesDialog dialog(settings, registry);
    auto* audio = dialog.findChild<QCheckBox*>(QStringLiteral("PreferenceAudioScrub"));
    QVERIFY(audio);
    audio->setChecked(false);
    dialog.reject();
    ApplicationSettings reopened(file);
    QVERIFY(reopened.audioScrubEnabled());
}

void TestSettings::textEditingKeepsTypingShortcuts()
{
    QWidget window;
    CommandRegistry registry(&window);
    window.addActions(registry.allActions());
    QLineEdit edit(&window);
    window.show();
    edit.setFocus();
    QSignalSpy triggered(&registry, &CommandRegistry::commandTriggered);
    QTest::keyClick(&edit, Qt::Key_B);
    QTest::keyClick(&edit, Qt::Key_I);
    QTest::keyClick(&edit, Qt::Key_O);
    QCOMPARE(edit.text(), QStringLiteral("bio"));
    QCOMPARE(triggered.count(), 0);
}

void TestSettings::spacePlaysFromFieldsThatDoNotTypeIt()
{
    QWidget window;
    CommandRegistry registry(&window);
    window.addActions(registry.allActions());
    QSpinBox frame(&window);
    QLineEdit readOnly(QStringLiteral("clip.mp4"), &window);
    readOnly.setReadOnly(true);
    QLineEdit note(&window);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QAction* play = registry.action(atk::commands::CommandId::PlayPause);
    QVERIFY(play && !play->autoRepeat()); // holding Space does not flicker
    QSignalSpy triggered(play, &QAction::triggered);

    // A frame-number box keeps focus after a click; Space still plays.
    frame.setFocus();
    QTRY_VERIFY(frame.hasFocus());
    QTest::keyClick(&frame, Qt::Key_Space);
    QCOMPARE(triggered.count(), 1);
    // As does read-only text.
    readOnly.setFocus();
    QTRY_VERIFY(readOnly.hasFocus());
    QTest::keyClick(&readOnly, Qt::Key_Space);
    QCOMPARE(triggered.count(), 2);
    // Typing a note still types the space.
    note.setFocus();
    QTRY_VERIFY(note.hasFocus());
    QTest::keyClicks(&note, QStringLiteral("a b"));
    QCOMPARE(note.text(), QStringLiteral("a b"));
    QCOMPARE(triggered.count(), 2);
}

void TestSettings::mainWindowLoadsReviewAndShortcutPreferences()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    ApplicationSettings settings(file);
    settings.setAudioScrubEnabled(false);
    settings.setFrameStepAudioEnabled(true);
    settings.setBookmarkSnapEnabled(false);
    settings.setRestoreWindowLayout(false);
    QVERIFY(settings.setShortcutOverride(QStringLiteral("view.zoomFit"), QStringLiteral("Ctrl+Alt+F")));
    settings.sync();

    atk::ui::MainWindow window(file);
    QVERIFY(!window.playbackController()->isAudioScrubEnabled());
    QVERIFY(window.playbackController()->isFrameStepAudioEnabled());
    auto* snap = window.findChild<QAction*>(QStringLiteral("playback.snapBookmarks"));
    auto* fit = window.findChild<QAction*>(QStringLiteral("view.zoomFit"));
    auto* timeline = window.findChild<atk::ui::TimelineWidget*>();
    QVERIFY(snap && fit && timeline);
    QVERIFY(!snap->isChecked());
    QVERIFY(!timeline->isBookmarkSnapEnabled());
    QCOMPARE(fit->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+F")));
    QCOMPARE(window.size(), QSize(1280, 800));
}

void TestSettings::windowAndDockStateRoundTrip()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    {
        ApplicationSettings settings(file);
        settings.setRestoreWindowLayout(true);
        settings.sync();
        atk::ui::MainWindow window(file);
        window.resize(920, 640);
        auto* bookmarks = window.findChild<QDockWidget*>(QStringLiteral("BookmarksDock"));
        QVERIFY(bookmarks);
        bookmarks->hide();
    }
    {
        atk::ui::MainWindow restored(file);
        auto* bookmarks = restored.findChild<QDockWidget*>(QStringLiteral("BookmarksDock"));
        QVERIFY(bookmarks);
        QCOMPARE(restored.size(), QSize(920, 640));
        QVERIFY(bookmarks->isHidden());
    }
}

void TestSettings::bookmarksPanelStartsClosed()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    {
        atk::ui::MainWindow window(file);
        auto* bookmarks = window.findChild<QDockWidget*>(QStringLiteral("BookmarksDock"));
        auto* toggle = window.findChild<QAction*>(QStringLiteral("view.toggleBookmarks"));
        QVERIFY(bookmarks && toggle);
        QVERIFY(bookmarks->isHidden());
        QVERIFY(!toggle->isChecked());
        window.show();
        toggle->trigger();
        QVERIFY(!bookmarks->isHidden());
    }
    {
        // Leaving it open last session does not reopen it.
        atk::ui::MainWindow restored(file);
        auto* bookmarks = restored.findChild<QDockWidget*>(QStringLiteral("BookmarksDock"));
        QVERIFY(bookmarks);
        QVERIFY(bookmarks->isHidden());
    }
}

void TestSettings::welcomeShownOncePerVersion()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    // A first launch of the JP edition is independent of the upstream welcome.
    QSettings original(file, QSettings::IniFormat);
    original.setValue(QStringLiteral("ui/welcomeShownVersion"), QString::fromLatin1(atk::version::kString));
    original.sync();
    const auto welcomeCount = [](const atk::ui::MainWindow& window) {
        return window.findChildren<QDialog*>(QStringLiteral("WelcomeDialog")).size();
    };
    {
        atk::ui::MainWindow window(file);
        QCOMPARE(welcomeCount(window), 0);
        window.showWelcomeIfFirstRun();
        QTRY_COMPARE(welcomeCount(window), 1);
        auto* dialog = window.findChild<QDialog*>(QStringLiteral("WelcomeDialog"));
        auto* credits = dialog->findChild<QLabel*>(QStringLiteral("WelcomeCredits"));
        QVERIFY(credits);
        QVERIFY(credits->text().contains(QStringLiteral("David Shepstone")));
        QVERIFY(credits->text().contains(QStringLiteral("stechdrive")));
        QVERIFY(credits->text().contains(QStringLiteral("MIT")));
        for (const auto* label : dialog->findChildren<QLabel*>()) {
            QVERIFY(!label->openExternalLinks());
            QVERIFY(!label->text().contains(QStringLiteral("href=")));
        }
        QCOMPARE(original.value(QStringLiteral("ui/welcomeShownVersion")).toString(),
                 QString::fromLatin1(atk::version::kString));
        auto* updates = dialog->findChild<QCheckBox*>(QStringLiteral("WelcomeUpdateChecks"));
        QVERIFY(updates && updates->isChecked());
        updates->setChecked(false);
        dialog->accept();
    }
    {
        atk::ui::MainWindow window(file);
        window.showWelcomeIfFirstRun();
        QCoreApplication::processEvents();
        QCOMPARE(welcomeCount(window), 0);
        // Still reachable from the Help menu, reflecting edited shortcuts.
        window.findChild<QAction*>(QStringLiteral("view.footageCounter"))
            ->setShortcut(QKeySequence(QStringLiteral("Ctrl+F7")));
        window.findChild<QAction*>(QStringLiteral("playback.playPause"))
            ->setShortcut(QKeySequence(QStringLiteral("Ctrl+J")));
        window.findChild<QAction*>(QStringLiteral("help.userGuide"))
            ->setShortcut(QKeySequence(QStringLiteral("Ctrl+F1")));
        window.findChild<QAction*>(QStringLiteral("help.welcome"))->trigger();
        QCOMPARE(welcomeCount(window), 1);
        auto* dialog = window.findChild<QDialog*>(QStringLiteral("WelcomeDialog"));
        QStringList hints;
        for (const auto* label : dialog->findChildren<QLabel*>()) hints.append(label->text());
        QVERIFY(hints.contains(QKeySequence(QStringLiteral("Ctrl+F7")).toString(QKeySequence::NativeText)));
        QVERIFY(hints.join(' ').contains(QKeySequence(QStringLiteral("Ctrl+J")).toString(QKeySequence::NativeText)));
        auto* guide = dialog->findChild<QPushButton*>(QStringLiteral("WelcomeUserGuide"));
        QVERIFY(guide && guide->text().contains(guide->shortcut().toString(QKeySequence::NativeText)));
        QCOMPARE(guide->shortcut(), QKeySequence(QStringLiteral("Ctrl+F1")));
    }
    ApplicationSettings settings(file);
    settings.resetAll();
    QVERIFY(!settings.welcomeShownVersion().isEmpty());
}

void TestSettings::transportIconsAndTooltipsReuseActions()
{
    QTemporaryDir directory;
    atk::ui::MainWindow window(directory.filePath(QStringLiteral("settings.ini")));
    QAction* play = window.findChild<QAction*>(QStringLiteral("playback.playPause"));
    QAction* bookmark = window.findChild<QAction*>(QStringLiteral("playback.addBookmark"));
    QVERIFY(play && bookmark && !play->icon().isNull() && !bookmark->icon().isNull());
    QToolButton* playButton = nullptr;
    for (QToolButton* button : window.findChildren<QToolButton*>())
        if (button->defaultAction() == play) { playButton = button; break; }
    QVERIFY(playButton);
    QVERIFY(playButton->toolTip().contains(play->shortcut().toString(QKeySequence::NativeText)));
    play->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+P")));
    QVERIFY(playButton->toolTip().contains(QStringLiteral("Ctrl+Alt+P")));
}

void TestSettings::requiredM2ShortcutDefaultsRemainSafe()
{
    const auto shortcut = [](CommandId id) {
        const auto* definition = atk::commands::find(id);
        return definition && definition->defaultShortcut
            ? QKeySequence(QString::fromLatin1(definition->defaultShortcut)) : QKeySequence();
    };
    QCOMPARE(shortcut(CommandId::AddBookmark), QKeySequence(QStringLiteral("B")));
    QCOMPARE(shortcut(CommandId::PreviousBookmark), QKeySequence(QStringLiteral("Alt+Left")));
    QCOMPARE(shortcut(CommandId::NextBookmark), QKeySequence(QStringLiteral("Alt+Right")));
    QVERIFY(shortcut(CommandId::TimelineZoomFit).isEmpty());
    QCOMPARE(shortcut(CommandId::AddFootageMarker), QKeySequence(QStringLiteral("F")));
    QCOMPARE(shortcut(CommandId::ZoomFit), QKeySequence(QStringLiteral("Ctrl+0")));
    QCOMPARE(shortcut(CommandId::ZoomActualSize), QKeySequence(QStringLiteral("Ctrl+1")));
    QVERIFY(shortcut(CommandId::AddRangeBookmark).isEmpty());
    QVERIFY(shortcut(CommandId::SkipBack10Seconds).isEmpty());
    QVERIFY(shortcut(CommandId::SkipForward10Seconds).isEmpty());
    QVERIFY(shortcut(CommandId::PreviousPlaylistItem).isEmpty());
    QVERIFY(shortcut(CommandId::NextPlaylistItem).isEmpty());
}

void TestSettings::shortcutEditorClearAndResetSelected()
{
    QTemporaryDir directory;
    ApplicationSettings settings(directory.filePath(QStringLiteral("settings.ini")));
    CommandRegistry registry;
    PreferencesDialog dialog(settings, registry);
    auto* table = dialog.findChild<QTableWidget*>(QStringLiteral("ShortcutTable"));
    auto* editor = dialog.findChild<QKeySequenceEdit*>(QStringLiteral("ShortcutEditor"));
    auto* clear = dialog.findChild<QPushButton*>(QStringLiteral("ClearShortcut"));
    auto* reset = dialog.findChild<QPushButton*>(QStringLiteral("ResetSelectedShortcut"));
    QVERIFY(table && editor && clear && reset);
    int zoomFitRow = -1;
    for (int row = 0; row < table->rowCount(); ++row)
        if (table->item(row, 0)->data(Qt::UserRole).toString() == QStringLiteral("view.zoomFit"))
            zoomFitRow = row;
    QVERIFY(zoomFitRow >= 0);
    table->setCurrentCell(zoomFitRow, 0);
    editor->setKeySequence(QKeySequence(QStringLiteral("Ctrl+Alt+F")));
    QCOMPARE(dialog.shortcuts().value(QStringLiteral("view.zoomFit")), QStringLiteral("Ctrl+Alt+F"));
    QTest::mouseClick(clear, Qt::LeftButton);
    QVERIFY(dialog.shortcuts().value(QStringLiteral("view.zoomFit")).isEmpty());
    QVERIFY(editor->keySequence().isEmpty());
    QTest::mouseClick(reset, Qt::LeftButton);
    QCOMPARE(dialog.shortcuts().value(QStringLiteral("view.zoomFit")), QStringLiteral("Ctrl+0"));
}

void TestSettings::stillImageHoldPreference()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    ApplicationSettings settings(file);
    QCOMPARE(settings.stillImageHoldFrames(), 48);
    QCOMPARE(ApplicationSettings::minimumStillImageHoldFrames(), 10);
    settings.setStillImageHoldFrames(120);
    settings.sync();
    QCOMPARE(ApplicationSettings(file).stillImageHoldFrames(), 120);

    // The setter clamps to the timeline's ten-frame minimum span.
    settings.setStillImageHoldFrames(3);
    settings.sync();
    QCOMPARE(ApplicationSettings(file).stillImageHoldFrames(), 10);

    // Hand-edited values outside the range fall back to the default.
    for (const QString& bad : {QStringLiteral("abc"), QStringLiteral("4"), QStringLiteral("999999")}) {
        QSettings raw(file, QSettings::IniFormat);
        raw.setValue(QStringLiteral("media/stillImageHoldFrames"), bad);
        raw.sync();
        QCOMPARE(ApplicationSettings(file).stillImageHoldFrames(), 48);
    }

    // The Review tab edits a draft; the value reaches settings only on OK.
    ApplicationSettings draftSource(file);
    draftSource.setStillImageHoldFrames(36);
    CommandRegistry registry;
    PreferencesDialog dialog(draftSource, registry);
    auto* hold = dialog.findChild<QSpinBox*>(QStringLiteral("PreferenceStillHoldFrames"));
    QVERIFY(hold);
    QCOMPARE(hold->value(), 36);
    QCOMPARE(hold->minimum(), 10);
    hold->setValue(5);
    QCOMPARE(dialog.stillImageHoldFrames(), 10);
    hold->setValue(72);
    QCOMPARE(dialog.stillImageHoldFrames(), 72);
    QCOMPARE(draftSource.stillImageHoldFrames(), 36);
}

void TestSettings::imageSequenceRatePreference()
{
    QTemporaryDir directory;
    const QString file = directory.filePath(QStringLiteral("settings.ini"));
    ApplicationSettings settings(file);
    QCOMPARE(settings.imageSequenceFrameRate(), (atk::media::FrameRate{24, 1}));
    settings.setImageSequenceFrameRate({24000, 1001});
    settings.sync();
    // Stored as an exact rational, never a rounded 23.976.
    QCOMPARE(QSettings(file, QSettings::IniFormat).value(QStringLiteral("media/imageSequenceFrameRate")).toString(),
             QStringLiteral("24000/1001"));
    QCOMPARE(ApplicationSettings(file).imageSequenceFrameRate(), (atk::media::FrameRate{24000, 1001}));

    for (const QString& bad : {QStringLiteral("abc"), QStringLiteral("0/1"), QStringLiteral("24")}) {
        QSettings raw(file, QSettings::IniFormat);
        raw.setValue(QStringLiteral("media/imageSequenceFrameRate"), bad);
        raw.sync();
        QCOMPARE(ApplicationSettings(file).imageSequenceFrameRate(), (atk::media::FrameRate{24, 1}));
    }

    ApplicationSettings draftSource(file);
    draftSource.setImageSequenceFrameRate({30000, 1001});
    CommandRegistry registry;
    PreferencesDialog dialog(draftSource, registry);
    auto* rate = dialog.findChild<QComboBox*>(QStringLiteral("PreferenceSequenceFrameRate"));
    QVERIFY(rate);
    QCOMPARE(rate->count(), 9);
    QCOMPARE(rate->currentText(), QStringLiteral("29.97 fps"));
    QCOMPARE(dialog.imageSequenceFrameRate(), (atk::media::FrameRate{30000, 1001}));
    rate->setCurrentIndex(rate->findText(QStringLiteral("25 fps")));
    QCOMPARE(dialog.imageSequenceFrameRate(), (atk::media::FrameRate{25, 1}));
}

QTEST_MAIN(TestSettings)
#include "tst_settings.moc"
