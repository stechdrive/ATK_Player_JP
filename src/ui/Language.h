#pragma once

#include <QTranslator>

namespace atk::ui {

/// Owned by the application for the entire lifetime of its widgets.
class Language {
public:
    bool install(const QString& code);

private:
    QTranslator m_qt;
    QTranslator m_player;
};

} // namespace atk::ui
