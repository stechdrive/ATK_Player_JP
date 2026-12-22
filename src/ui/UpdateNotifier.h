#pragma once

#include "core/UpdateChecker.h"

class QAction;
class QMenuBar;
class QWidget;

namespace atk::ui {
class ApplicationSettings;

/// Background checks never take focus. Only a user action opens a dialog or browser.
class UpdateNotifier final : public QObject {
    Q_OBJECT
public:
    UpdateNotifier(ApplicationSettings& settings, QMenuBar& menu,
                   std::unique_ptr<UpdateChecker> checker = std::make_unique<UpdateChecker>());
    void checkAtStartup();
    void checkNow(QWidget* parent);
    void setSuppressed(bool suppressed);
    void cancel();
    static void openReleases(QWidget* parent);

private:
    void showDetails(QWidget* parent, bool manual);
    void startCheck();
    void clearNotice();
    ApplicationSettings& m_settings;
    std::unique_ptr<UpdateChecker> m_checker;
    QAction* m_notice;
    QString m_available;
    bool m_background = false;
    bool m_suppressed = false;
};

} // namespace atk::ui
