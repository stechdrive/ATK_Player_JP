#pragma once

#include <QDialog>

class QCheckBox;

namespace atk::ui {

class CommandRegistry;

/// MainWindow owns the per-version welcome preference.
class WelcomeDialog final : public QDialog {
    Q_OBJECT

public:
    WelcomeDialog(const CommandRegistry& registry, bool offerUpdateChecks, QWidget* parent = nullptr);
    bool updateChecksSelected() const;

private:
    QCheckBox* m_updates = nullptr;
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
