#include "core/UpdateChecker.h"
#include "core/Version.h"
#include "ui/ApplicationSettings.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/PreferencesDialog.h"
#include "ui/Theme.h"
#include "ui/UpdateNotifier.h"
#include "ui/WelcomeDialog.h"
#include "ui/commands/CommandRegistry.h"

#include <QAction>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <cstring>

using namespace atk;
using namespace atk::ui;

namespace {
// No sockets or browser in this suite. The fake transport also records every
// outbound request, including any accidental second request.
class Reply final : public QNetworkReply {
public:
    Reply(const QNetworkRequest& request, QObject* parent) : QNetworkReply(parent)
    {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }
    void abort() override
    {
        if (isFinished()) return;
        setError(OperationCanceledError, QStringLiteral("Cancelled"));
        setFinished(true);
        emit finished();
    }
    void deliver(const QByteArray& bytes, int status = 200)
    {
        m_data = bytes;
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        emit readyRead();
        if (isFinished()) return;
        setFinished(true);
        emit finished();
    }
    qint64 bytesAvailable() const override { return m_data.size(); }
    qint64 readData(char* dest, qint64 length) override
    {
        const auto count = qMin<qint64>(length, m_data.size());
        if (!count) return -1;
        std::memcpy(dest, m_data.constData(), static_cast<size_t>(count));
        m_data.remove(0, count);
        return count;
    }
private:
    QByteArray m_data;
};

class Network final : public QNetworkAccessManager {
public:
    int calls = 0;
    Reply* reply = nullptr;
    bool readOnly = false;
    QNetworkReply* createRequest(Operation op, const QNetworkRequest& request, QIODevice* body) override
    {
        ++calls;
        readOnly = op == GetOperation && !body;
        reply = new Reply(request, this);
        return reply;
    }
};

QByteArray release()
{
    return "{\"tag_name\":\"1.0.0-jp.10\",\"draft\":false,\"prerelease\":false,"
           "\"html_url\":\"https://invalid.example/\",\"body\":\"<img src='https://invalid.example'>\","
           "\"assets\":[{\"name\":\"ATK-Player-JP-Windows-x64.zip\",\"state\":\"uploaded\",\"size\":100},"
           "{\"name\":\"ATK-Player-JP-Windows-x64.zip.sha256\",\"state\":\"uploaded\",\"size\":97}]}";
}

void capture(QWidget& window, const QString& name)
{
    const QString path = qEnvironmentVariable("ATK_PROOF_DIR");
    if (!path.isEmpty()) QVERIFY(window.grab().save(QDir(path).filePath(name + QStringLiteral(".png"))));
}
} // namespace

class TestUpdates final : public QObject {
    Q_OBJECT
    QUrl m_opened;
    Q_INVOKABLE void recordUrl(const QUrl& url) { m_opened = url; }

private slots:
    void initTestCase();
    void cleanupTestCase();
    void compareNumericTags();
    void transportIsRestricted();
    void cancelAndTimeout();
    void cadenceAndPrivacy();
    void welcomeAndPreferences();
    void resetUpdatePreference();
    void startupChoice_data();
    void startupChoice();
    void notificationAndManualCheck();

private:
    Language m_language;
};

void TestUpdates::initTestCase()
{
    QVERIFY(m_language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(theme::styleSheet(true));
    QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "recordUrl");
}

void TestUpdates::cleanupTestCase()
{
    QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
}

void TestUpdates::compareNumericTags()
{
    const auto current = QStringLiteral("0.6.1-jp.9");
    QVERIFY(UpdateChecker::isNewer(QStringLiteral("0.6.1-jp.10"), current));
    QVERIFY(UpdateChecker::isNewer(QStringLiteral("0.6.2-jp.1"), current));
    QVERIFY(!UpdateChecker::isNewer(current, current));
    QVERIFY(!UpdateChecker::isNewer(current, QStringLiteral("0.6.1-jp.10")));
    QVERIFY(!UpdateChecker::isNewer(current, QStringLiteral("0.6.1-dev")));
    for (const auto& bad : {"v0.6.1-jp.12", "0.6.1-jp.012", "1.0.0-jp.0", "1.0.0", "1.0.0-jp.2\n",
                            "1.0.0-jp.2-rc", "1.0.0-jp.2147483648", "1.0.0-jp.2/path"})
        QVERIFY(!UpdateChecker::isNewer(QString::fromLatin1(bad), current));
}

void TestUpdates::transportIsRestricted()
{
    auto* network = new Network;
    UpdateChecker check{std::unique_ptr<Network>(network)};
    QSignalSpy result(&check, &UpdateChecker::finished);
    check.start();
    check.start();
    QCOMPARE(network->calls, 1);
    QVERIFY(network->readOnly);
    const auto request = network->reply->request();
    QCOMPARE(request.url(), QUrl(QStringLiteral("https://api.github.com/repos/stechdrive/ATK_Player_JP/releases/latest")));
    QCOMPARE(request.rawHeader("User-Agent"), QByteArray("ATK-Player-JP"));
    QVERIFY(!request.hasRawHeader("Authorization") && !request.hasRawHeader("Cookie"));
    QCOMPARE(request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(), int(QNetworkRequest::ManualRedirectPolicy));
    QCOMPARE(request.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt(), int(QNetworkRequest::Manual));
    QCOMPARE(request.attribute(QNetworkRequest::CookieSaveControlAttribute).toInt(), int(QNetworkRequest::Manual));
    network->reply->deliver(release());
    QCOMPARE(result.takeFirst().at(0).toString(), QStringLiteral("1.0.0-jp.10"));
    for (auto data : {QByteArray("invalid"), release().replace("\"draft\":false", "\"draft\":true"),
                      release().replace("\"prerelease\":false", "\"prerelease\":true"),
                      release().replace("\"prerelease\":false,", ""), release().replace(".sha256", ".other"),
                      release().replace("uploaded", "open"), release().replace("jp.10", "jp.10/bad"),
                      QByteArray(512 * 1024 + 1, ' ') + release()}) {
        check.start();
        network->reply->deliver(data);
        QCOMPARE(result.size(), 1);
        QVERIFY(result.takeFirst().at(0).toString().isEmpty());
    }
    for (int status : {302, 403, 404, 429, 503}) {
        check.start();
        network->reply->deliver(release(), status);
        QVERIFY(result.takeFirst().at(0).toString().isEmpty());
    }
}

void TestUpdates::cancelAndTimeout()
{
    auto* network = new Network;
    UpdateChecker check{std::unique_ptr<Network>(network)};
    QSignalSpy result(&check, &UpdateChecker::finished);
    check.start();
    check.cancel();
    QVERIFY(!check.busy() && network->reply->isFinished() && result.isEmpty());
    check.start();
    QVERIFY(result.wait(7500));
    QVERIFY(!check.busy() && result.takeFirst().at(0).toString().isEmpty());
    QCOMPARE(network->calls, 2);
}

void TestUpdates::cadenceAndPrivacy()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("ATKPlayer.ini"));
    const auto start = QDateTime::currentDateTimeUtc();
    ApplicationSettings settings(path);
    QMenuBar menu;
    auto* network = new Network;
    UpdateNotifier updates(settings, menu, std::make_unique<UpdateChecker>(std::unique_ptr<Network>(network)));
    QVERIFY(settings.automaticUpdatesEnabled());
    QVERIFY(!settings.hasUpdateChoice() && !settings.updateCheckDue(start));
    updates.checkAtStartup();
    QCOMPARE(network->calls, 0);
    QVERIFY(!settings.lastUpdateAttempt().isValid());
    settings.setAutomaticUpdatesEnabled(true);
    QVERIFY(settings.updateCheckDue(start));
    settings.setLastUpdateAttempt(start);
    QVERIFY(!settings.updateCheckDue(start.addDays(7).addMSecs(-1)));
    QVERIFY(settings.updateCheckDue(start.addDays(7)));
    settings.setLastUpdateAttempt(start.addDays(-8));
    updates.checkAtStartup();
    QCOMPARE(network->calls, 1);
    network->reply->deliver({}, 503);
    updates.checkAtStartup();
    QCOMPARE(network->calls, 1);
    QVERIFY(!menu.actions().last()->isVisible());
    QVERIFY(!menu.findChild<QDialog*>());
    settings.setLastUpdateAttempt(start.addDays(-8));
    settings.setAutomaticUpdatesEnabled(false);
    settings.sync();
    ApplicationSettings reopened(path);
    QVERIFY(reopened.hasUpdateChoice() && !reopened.updateCheckDue(start));
    updates.checkAtStartup();
    QCOMPARE(network->calls, 1);
    settings.resetAll();
    QVERIFY(settings.automaticUpdatesEnabled());
    QVERIFY(!settings.hasUpdateChoice() && !settings.updateCheckDue(start));
}

void TestUpdates::welcomeAndPreferences()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("ATKPlayer.ini"));
    ApplicationSettings settings(path);
    {
        MainWindow window(path);
        window.show();
        window.showWelcomeIfFirstRun();
        QTRY_VERIFY(window.findChild<WelcomeDialog*>());
        auto* welcome = window.findChild<WelcomeDialog*>();
        auto* box = welcome->findChild<QCheckBox*>(QStringLiteral("WelcomeUpdateChecks"));
        QVERIFY(box && box->isChecked());
        QVERIFY(!settings.lastUpdateAttempt().isValid());
        capture(*welcome, QStringLiteral("first-run"));
        box->setChecked(false);
        capture(*welcome, QStringLiteral("first-run-unchecked"));
        welcome->reject();
        QTRY_VERIFY(!window.findChild<WelcomeDialog*>());
        QVERIFY(settings.hasUpdateChoice() && !settings.automaticUpdatesEnabled());
        QVERIFY(!settings.lastUpdateAttempt().isValid());
    }
    // Keep the checked default with a recent attempt, so this path stays offline.
    settings.resetAll();
    const auto recent = QDateTime::currentDateTimeUtc();
    settings.setLastUpdateAttempt(recent);
    settings.sync();
    {
        MainWindow window(path);
        window.showWelcomeIfFirstRun();
        QTRY_VERIFY(window.findChild<WelcomeDialog*>());
        auto* welcome = window.findChild<WelcomeDialog*>();
        auto* box = welcome->findChild<QCheckBox*>(QStringLiteral("WelcomeUpdateChecks"));
        QVERIFY(box && box->isChecked());
        welcome->accept();
        QVERIFY(settings.automaticUpdatesEnabled());
        QCOMPARE(settings.lastUpdateAttempt(), recent);
    }
    settings.setWelcomeShownVersion(QStringLiteral("0.6.1-jp.1"));
    settings.sync();
    MainWindow window(path);
    window.show();
    window.showWelcomeIfFirstRun();
    QTRY_VERIFY(window.findChild<WelcomeDialog*>());
    auto* welcome = window.findChild<WelcomeDialog*>();
    QVERIFY(!welcome->findChild<QCheckBox*>(QStringLiteral("WelcomeUpdateChecks")));
    welcome->accept();
    QVERIFY(settings.automaticUpdatesEnabled());
    auto* help = window.findChild<QAction*>(QStringLiteral("help.checkUpdates"));
    QVERIFY(help && help->text().contains(QStringLiteral("GitHub")));
    auto* prefs = window.findChild<QAction*>(QStringLiteral("edit.preferences"));
    QVERIFY(prefs);
    for (bool save : {false, true}) {
        QTimer::singleShot(0, &window, [&window, save] {
            auto* dialog = window.findChild<PreferencesDialog*>();
            QVERIFY(dialog);
            auto* box = dialog->findChild<QCheckBox*>(QStringLiteral("AutomaticUpdateChecks"));
            const bool wasChecked = box && box->isChecked();
            if (save) capture(*dialog, QStringLiteral("updates-enabled"));
            if (box) box->setChecked(false);
            if (save) dialog->accept();
            else dialog->reject();
            QVERIFY(wasChecked);
        });
        prefs->trigger();
        QCOMPARE(settings.automaticUpdatesEnabled(), !save);
    }
}

void TestUpdates::resetUpdatePreference()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ApplicationSettings settings(dir.filePath(QStringLiteral("ATKPlayer.ini")));
    settings.setAutomaticUpdatesEnabled(false);
    CommandRegistry registry;
    PreferencesDialog dialog(settings, registry);
    QVERIFY(!dialog.updateChecksEnabled());
    auto* reset = dialog.findChild<QPushButton*>(QStringLiteral("ResetPreferences"));
    QVERIFY(reset);
    QTimer::singleShot(0, &dialog, [&dialog] {
        auto* question = dialog.findChild<QMessageBox*>();
        QVERIFY(question);
        question->button(QMessageBox::Reset)->click();
    });
    reset->click();
    QVERIFY(dialog.updateChecksEnabled());
    dialog.reject();
    QVERIFY(!settings.automaticUpdatesEnabled());
}

void TestUpdates::startupChoice_data()
{
    QTest::addColumn<int>("previous"); // -1 is a clean install, 0/1 are the old stored values.
    QTest::addColumn<bool>("uncheck");
    QTest::addColumn<bool>("dismiss");
    QTest::newRow("fresh") << -1 << false << false;
    QTest::newRow("fresh-close") << -1 << false << true;
    QTest::newRow("new-user-disables") << -1 << true << false;
    QTest::newRow("old-default-off") << 0 << false << false;
    QTest::newRow("old-default-off-close") << 0 << false << true;
    QTest::newRow("old-user-disables") << 0 << true << false;
    QTest::newRow("old-user-disables-close") << 0 << true << true;
    QTest::newRow("old-enabled") << 1 << false << false;
}

void TestUpdates::startupChoice()
{
    QFETCH(int, previous);
    QFETCH(bool, uncheck);
    QFETCH(bool, dismiss);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("ATKPlayer.ini"));
    if (previous >= 0) {
        QSettings legacy(path, QSettings::IniFormat);
        legacy.setValue(QStringLiteral("updates/checkOnStartup"), previous != 0);
        legacy.setValue(QStringLiteral("ui/jpWelcomeShownVersion"), QStringLiteral("0.6.1-jp.29"));
    }
    // A recent attempt keeps the real window offline. Exercise a due request
    // through the fake transport below, using the saved choice after a restart.
    const auto recent = QDateTime::currentDateTimeUtc();
    {
        ApplicationSettings settings(path);
        QVERIFY(!settings.hasUpdateChoice());
        QVERIFY(!settings.updateCheckDue(recent));
        settings.setLastUpdateAttempt(recent);
        settings.sync();
        MainWindow window(path);
        window.show();
        window.showWelcomeIfFirstRun();
        QTRY_VERIFY(window.findChild<WelcomeDialog*>());
        auto* welcome = window.findChild<WelcomeDialog*>();
        auto* box = welcome->findChild<QCheckBox*>(QStringLiteral("WelcomeUpdateChecks"));
        QVERIFY(box && box->isChecked());
        if (uncheck) box->click();
        if (dismiss) welcome->close();
        else welcome->accept();
        QTRY_VERIFY(!window.findChild<WelcomeDialog*>());
        QVERIFY(settings.hasUpdateChoice());
        QCOMPARE(settings.automaticUpdatesEnabled(), !uncheck);
        QCOMPARE(settings.lastUpdateAttempt(), recent);
        // Simulate an ordinary later upgrade. Never ask again or reset a saved opt-out.
        settings.setWelcomeShownVersion(QStringLiteral("previous"));
        settings.sync();
    }
    {
        MainWindow window(path);
        window.showWelcomeIfFirstRun();
        QTRY_VERIFY(window.findChild<WelcomeDialog*>());
        auto* welcome = window.findChild<WelcomeDialog*>();
        QVERIFY(!welcome->findChild<QCheckBox*>(QStringLiteral("WelcomeUpdateChecks")));
        welcome->accept();
    }
    ApplicationSettings reopened(path);
    QCOMPARE(reopened.automaticUpdatesEnabled(), !uncheck);
    QCOMPARE(reopened.lastUpdateAttempt(), recent);
    reopened.setLastUpdateAttempt(recent.addDays(-8));
    QMenuBar menu;
    auto* network = new Network;
    UpdateNotifier updates(reopened, menu, std::make_unique<UpdateChecker>(std::unique_ptr<Network>(network)));
    updates.checkAtStartup();
    QCOMPARE(network->calls, uncheck ? 0 : 1);
    if (network->calls) network->reply->deliver(release());
    updates.checkAtStartup();
    QCOMPARE(network->calls, uncheck ? 0 : 1);
}

void TestUpdates::notificationAndManualCheck()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ApplicationSettings settings(dir.filePath(QStringLiteral("ATKPlayer.ini")));
    QMenuBar menu;
    auto* network = new Network;
    UpdateNotifier updates(settings, menu, std::make_unique<UpdateChecker>(std::unique_ptr<Network>(network)));
    const auto latest = QStringLiteral("1.0.0-jp.10");
    auto* notice = menu.actions().last();
    settings.setAutomaticUpdatesEnabled(true);
    updates.setSuppressed(true);
    updates.checkAtStartup();
    network->reply->deliver(release());
    QVERIFY(!notice->isVisible() && !menu.findChild<QDialog*>());
    updates.setSuppressed(false);
    if (UpdateChecker::isNewer(latest, QString::fromLatin1(version::kString))) {
        QVERIFY(notice->isVisible() && notice->text().contains(latest));
        notice->trigger();
        QCOMPARE(network->calls, 1);
        auto* dialog = menu.findChild<QDialog*>();
        QVERIFY(dialog && dialog->isVisible());
        QVERIFY(m_opened.isEmpty());
        capture(*dialog, QStringLiteral("new-version"));
        dialog->findChild<QPushButton*>(QStringLiteral("OpenReleasePage"))->click();
        QCOMPARE(m_opened, QUrl(QStringLiteral("https://github.com/stechdrive/ATK_Player_JP/releases/latest")));
        dialog->findChild<QPushButton*>(QStringLiteral("SkipUpdate"))->click();
        QTRY_VERIFY(!menu.findChild<QDialog*>());
        QCOMPARE(settings.skippedUpdate(), latest);
        settings.setLastUpdateAttempt(QDateTime::currentDateTimeUtc().addDays(-8));
        updates.checkAtStartup();
        network->reply->deliver(release());
        QVERIFY(!notice->isVisible());
        settings.setLastUpdateAttempt(QDateTime::currentDateTimeUtc().addDays(-8));
        updates.checkAtStartup();
        network->reply->deliver(release().replace("jp.10", "jp.11"));
        QVERIFY(notice->isVisible());
    }
    settings.setAutomaticUpdatesEnabled(false);
    updates.cancel();
    QVERIFY(!notice->isVisible());
    const auto calls = network->calls;
    updates.checkNow(&menu);
    QCOMPARE(network->calls, calls + 1);
    network->reply->deliver(release());
    auto* dialog = menu.findChild<QDialog*>();
    QVERIFY(dialog && dialog->findChild<QLabel*>(QStringLiteral("UpdateVersions"))->text().contains(latest));
    QVERIFY(!settings.automaticUpdatesEnabled());
    dialog->reject();
    QTRY_VERIFY(!menu.findChild<QDialog*>());
    updates.checkNow(&menu);
    network->reply->deliver({}, 403);
    dialog = menu.findChild<QDialog*>();
    QVERIFY(dialog && dialog->findChild<QLabel*>(QStringLiteral("UpdateHeading"))->text().contains(QStringLiteral("できません")));
    dialog->reject();
    QTRY_VERIFY(!menu.findChild<QDialog*>());
    updates.checkNow(&menu);
    network->reply->deliver(release().replace("1.0.0-jp.10", "0.0.0-jp.1"));
    dialog = menu.findChild<QDialog*>();
    QVERIFY(dialog && dialog->findChild<QPushButton*>(QStringLiteral("SkipUpdate"))->isHidden());
    for (const auto* label : dialog->findChildren<QLabel*>())
        QVERIFY(!label->isVisible() || !label->text().contains(QStringLiteral("ダウンロード")));
    dialog->reject();
}

QTEST_MAIN(TestUpdates)
#include "tst_updates.moc"
