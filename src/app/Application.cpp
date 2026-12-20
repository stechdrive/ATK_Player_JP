#include "app/Application.h"

#include "core/Logging.h"
#include "media/MediaLibraryInfo.h"
#include "core/Version.h"
#include "ui/Theme.h"
#include "ui/ApplicationSettings.h"
#include "ui/IconProvider.h"
#include "ui/Resources.h"

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>

namespace atk::app {

Application::Application(int& argc, char** argv)
    : QApplication(argc, argv)
{
}

Application::~Application() = default;

bool Application::initialize()
{
    ui::ensureResourcesInitialized();
    // Keep the installed edition's existing identity and settings paths.
    setApplicationName(QString::fromLatin1(version::kApplicationName));
    setApplicationDisplayName(QString::fromLatin1(version::kDisplayName));
    setApplicationVersion(versionString());
    setOrganizationName(QString::fromLatin1(version::kOrganizationName));
    setOrganizationDomain(QString::fromLatin1(version::kOrganizationDomain));
    setWindowIcon(ui::icons::applicationIcon());

    log::initialize();
    m_settingsIniPath = ui::ApplicationSettings::portableIniPath(applicationDirPath());
    const auto language = m_settingsIniPath.isEmpty()
        ? ui::ApplicationSettings().language()
        : ui::ApplicationSettings(m_settingsIniPath).language();
    if (!m_language.install(language))
        qCWarning(log::app) << "Japanese catalog unavailable, using English";

    if (!m_settingsIniPath.isEmpty()
        && !ui::ApplicationSettings::preparePortableStorage(m_settingsIniPath)) {
        // Do not silently fall back to the host PC's registry or user profile.
        QMessageBox::critical(nullptr, applicationDisplayName(),
            tr("Cannot write portable settings in this folder.\n%1\n\n"
               "Extract the entire folder to a writable location and start the player again.")
                .arg(QDir::toNativeSeparators(QFileInfo(m_settingsIniPath).absolutePath())));
        return false;
    }

    qCInfo(log::media).noquote() << "FFmpeg:" << media::libraryVersionSummary();

    parseArguments();

    setStyleSheet(ui::theme::styleSheet(language == QLatin1String("ja")));

    qCInfo(log::app) << "Application initialised";
    return true;
}

void Application::parseArguments()
{
    const QStringList args = arguments();

    for (int i = 1; i < args.size(); ++i) {
        const QString& argument = args.at(i);

        if (argument == QLatin1String("--open") || argument == QLatin1String("-o")) {
            if (i + 1 < args.size()) {
                m_requestedMediaPath = args.at(++i);
            } else {
                qCWarning(log::app) << "--open was given without a file path";
            }
            continue;
        }

        // A bare path is accepted so file associations and drag-onto-exe work.
        if (!argument.startsWith(QLatin1Char('-')) && m_requestedMediaPath.isEmpty()) {
            m_requestedMediaPath = argument;
        }
    }

    if (!m_requestedMediaPath.isEmpty()) {
        qCInfo(log::app).noquote() << "Media requested on the command line:"
                                   << m_requestedMediaPath;
    }
}

QString Application::versionString()
{
    return QString::fromLatin1(version::kString);
}

} // namespace atk::app
