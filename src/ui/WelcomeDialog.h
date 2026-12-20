#pragma once

#include <QDialog>

namespace atk::ui {

class CommandRegistry;

/// MainWindow owns the per-version welcome preference.
class WelcomeDialog final : public QDialog {
    Q_OBJECT

public:
    explicit WelcomeDialog(const CommandRegistry& registry, QWidget* parent = nullptr);
};

/// Shared by the welcome screen and Help. All notices are embedded locally.
class AboutDialog final : public QDialog {
    Q_OBJECT

public:
    static void showFor(QWidget* parent);

private:
    explicit AboutDialog(QWidget* parent);
};

} // namespace atk::ui
