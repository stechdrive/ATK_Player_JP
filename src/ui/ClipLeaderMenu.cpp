#include "ui/ClipLeaderMenu.h"

#include <QInputDialog>
#include <algorithm>
#include <limits>

namespace atk::ui {

QString ClipLeaderMenu::description(std::optional<int> frames)
{
    if (!frames) return tr("Follow counter preferences");
    if (*frames == 8) return tr("8-frame slate");
    return *frames == 0 ? tr("No slate") : tr("Slate: %1 frames").arg(*frames);
}

ClipLeaderMenu::ClipLeaderMenu(const QList<std::optional<int>>& values, bool allowCurrent, QWidget* parent)
    : QMenu(tr("First animation frame"), parent)
{
    setObjectName(QStringLiteral("ClipLeaderMenu"));
    m_default = addAction(description(std::nullopt));
    m_none = addAction(description(0));
    m_eight = addAction(description(8));
    m_custom = addAction(tr("Custom slate length…"));
    if (allowCurrent) {
        addSeparator();
        m_current = addAction(tr("Set displayed frame to 001"));
    }
    if (values.isEmpty() || !std::all_of(values.cbegin(), values.cend(),
                                         [&](auto v) { return v == values.first(); })) return;
    const auto frames = values.first();
    QAction* active = !frames ? m_default : *frames == 0 ? m_none : *frames == 8 ? m_eight : m_custom;
    if (active == m_custom) {
        m_custom->setText(description(frames) + QStringLiteral("…"));
        m_initial = *frames;
    }
    active->setCheckable(true);
    active->setChecked(true);
}

bool ClipLeaderMenu::readChoice(QAction* choice, std::optional<int>& result)
{
    if (choice == m_default) result.reset();
    else if (choice == m_none) result = 0;
    else if (choice == m_eight) result = 8;
    else if (choice == m_custom) {
        bool ok = false;
        const int frames = QInputDialog::getInt(parentWidget(), title(), tr("Slate frames before 001:"),
                                                m_initial, 0, std::numeric_limits<int>::max(), 1, &ok);
        if (!ok) return false;
        result = frames;
    } else return false;
    return true;
}

} // namespace atk::ui
