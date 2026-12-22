#include "ui/UpdateNotifier.h"

#include "core/Version.h"
#include "ui/ApplicationSettings.h"

#include <QAction>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace atk::ui {

UpdateNotifier::UpdateNotifier(ApplicationSettings& settings, QMenuBar& menu,
                               std::unique_ptr<UpdateChecker> checker)
    : m_settings(settings), m_checker(std::move(checker)), m_notice(new QAction(this))
{
    m_notice->setObjectName(QStringLiteral("UpdateAvailable"));
    m_notice->setVisible(false);
    menu.addAction(m_notice);
    connect(m_notice, &QAction::triggered, this, [this, &menu] {
        showDetails(menu.window(), false);
    });
    connect(m_checker.get(), &UpdateChecker::finished, this, [this](const QString& latest) {
        if (!m_background || !m_settings.automaticUpdatesEnabled()
            || latest == m_settings.skippedUpdate()
            || !UpdateChecker::isNewer(latest, QString::fromLatin1(version::kString))) return;
        m_available = latest;
        m_notice->setText(tr("● Update available: %1").arg(latest));
        m_notice->setVisible(!m_suppressed);
    });
}

void UpdateNotifier::setSuppressed(bool suppressed)
{
    m_suppressed = suppressed;
    m_notice->setVisible(!suppressed && !m_available.isEmpty());
}

void UpdateNotifier::clearNotice()
{
    m_available.clear();
    m_notice->setVisible(false);
}

void UpdateNotifier::cancel()
{
    m_checker->cancel();
    clearNotice();
}

void UpdateNotifier::startCheck()
{
    // A manual check can take over an in-flight startup request.
    if (m_checker->busy()) return;
    m_settings.setLastUpdateAttempt(QDateTime::currentDateTimeUtc());
    m_settings.sync();
    m_checker->start();
}

void UpdateNotifier::checkAtStartup()
{
    if (!m_settings.updateCheckDue(QDateTime::currentDateTimeUtc())) return;
    m_background = true;
    startCheck();
}

void UpdateNotifier::checkNow(QWidget* parent)
{
    showDetails(parent, true);
}

void UpdateNotifier::openReleases(QWidget* parent)
{
    // Older JP release pages are retired. Never follow a URL from the response.
    const QUrl url(QStringLiteral("https://github.com/stechdrive/ATK_Player_JP/releases/latest"));
    if (!QDesktopServices::openUrl(url))
        QMessageBox::warning(parent, tr("Updates"), tr("Could not open the browser.\n%1").arg(url.toString()));
}

void UpdateNotifier::showDetails(QWidget* parent, bool manual)
{
    auto* dialog = new QDialog(parent);
    dialog->setObjectName(QStringLiteral("UpdateDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("ATK Player JP updates"));
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(22, 18, 22, 16);
    layout->setSpacing(14);
    auto* heading = new QLabel(tr("Checking GitHub for updates…"), dialog);
    heading->setObjectName(QStringLiteral("UpdateHeading"));
    heading->setStyleSheet(QStringLiteral("font-size: 13pt; font-weight: 600;"));
    layout->addWidget(heading);
    const auto current = QString::fromLatin1(version::kString);
    auto* versions = new QLabel(tr("Current version: %1").arg(current), dialog);
    versions->setObjectName(QStringLiteral("UpdateVersions"));
    layout->addWidget(versions);
    auto* detail = new QLabel(tr("Only release information is requested from api.github.com."), dialog);
    detail->setWordWrap(true);
    detail->setMinimumWidth(400);
    layout->addWidget(detail);
    auto* buttons = new QDialogButtonBox(dialog);
    auto* open = buttons->addButton(tr("Open GitHub Releases ↗"), QDialogButtonBox::ActionRole);
    open->setObjectName(QStringLiteral("OpenReleasePage"));
    open->setAutoDefault(false);
    auto* skip = buttons->addButton(tr("Skip this version"), QDialogButtonBox::ActionRole);
    skip->setObjectName(QStringLiteral("SkipUpdate"));
    skip->setAutoDefault(false);
    skip->hide();
    auto* close = buttons->addButton(QDialogButtonBox::Close);
    close->setDefault(true);
    layout->addWidget(buttons);
    connect(open, &QPushButton::clicked, dialog, [dialog] { openReleases(dialog); });
    connect(close, &QPushButton::clicked, dialog, &QDialog::reject);
    const auto present = [this, dialog, heading, current, versions, detail, skip, close](const QString& latest) {
        if (latest.isEmpty()) {
            heading->setText(tr("Could not check for updates"));
            detail->setText(tr("Try again later or open the release page in your browser."));
        } else {
            const bool available = UpdateChecker::isNewer(latest, current);
            heading->setText(available ? tr("A new version is available") : tr("No newer version found"));
            versions->setText(tr("Current version: %1\nLatest release: %2").arg(current, latest));
            if (available) {
                detail->setText(tr("Use your browser to review the release and download the ZIP. "
                                   "The player will not download or install it."));
                close->setText(tr("Later"));
                skip->show();
                connect(skip, &QPushButton::clicked, this, [this, latest, dialog] {
                    m_settings.setSkippedUpdate(latest);
                    m_settings.sync();
                    dialog->accept();
                });
            } else {
                detail->hide();
            }
        }
        dialog->adjustSize();
    };
    if (manual) {
        m_background = false;
        connect(m_checker.get(), &UpdateChecker::finished, dialog, present);
        connect(dialog, &QDialog::finished, this, [this, dialog] {
            m_checker->disconnect(dialog);
            m_checker->cancel();
        });
        startCheck();
    } else {
        present(m_available);
    }
    clearNotice();
    dialog->open();
}

} // namespace atk::ui
