#pragma once

#include <QMenu>
#include <optional>

namespace atk::ui {

/// Shared by the playlist and the pre-export checklist. A missing value
/// follows the application preferences, distinct from an explicit zero.
class ClipLeaderMenu final : public QMenu {
    Q_OBJECT
public:
    ClipLeaderMenu(const QList<std::optional<int>>& values, bool allowCurrent, QWidget* parent);
    static QString description(std::optional<int> frames);
    bool isCurrentFrame(const QAction* choice) const { return choice && choice == m_current; }
    bool readChoice(QAction* choice, std::optional<int>& result);

private:
    QAction* m_default = nullptr;
    QAction* m_none = nullptr;
    QAction* m_eight = nullptr;
    QAction* m_custom = nullptr;
    QAction* m_current = nullptr;
    int m_initial = 8;
};

} // namespace atk::ui
