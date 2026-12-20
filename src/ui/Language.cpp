#include "ui/Language.h"

#include <QCoreApplication>
#include <QResource>

static void initializeCatalogs()
{
    Q_INIT_RESOURCE(atk_catalogs);
}

namespace atk::ui {

bool Language::install(const QString& code)
{
    QCoreApplication::removeTranslator(&m_player);
    QCoreApplication::removeTranslator(&m_qt);
    if (code != QLatin1String("ja")) return true;
    initializeCatalogs();
    if (!m_player.load(QStringLiteral(":/i18n/atk_ja.qm"))) return false;
    if (m_qt.load(QStringLiteral(":/i18n/qtbase_ja.qm")))
        QCoreApplication::installTranslator(&m_qt);
    return QCoreApplication::installTranslator(&m_player);
}

} // namespace atk::ui
