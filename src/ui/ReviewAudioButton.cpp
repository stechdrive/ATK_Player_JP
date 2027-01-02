#include "ui/ReviewAudioButton.h"

#include <QFileInfo>
#include <QMenu>

namespace atk::ui {

ReviewAudioButton::ReviewAudioButton(QWidget* parent) : QToolButton(parent)
{
    setText(tr("Audio source"));
    setFocusPolicy(Qt::NoFocus);
    setPopupMode(InstantPopup);
    setMenu(new QMenu(this));
    menu()->setToolTipsVisible(true);
    connect(menu(), &QMenu::triggered, this, [this](QAction* action) {
        if (action->isCheckable()) {
            action->setChecked(true);
            return;
        }
        const auto path = action->data().toString();
        if (!path.isEmpty()) emit selected(path);
    });
    hide();
}

void ReviewAudioButton::setSources(const QString& current, const timeline::AudioPlacements& others)
{
    menu()->clear();
    setVisible(!current.isEmpty() && !others.isEmpty());
    if (current.isEmpty() || others.isEmpty()) return;
    setToolTip(current);
    const auto paths = QStringList{current} + others.keys();
    QHash<QString, int> counts;
    for (const auto& file : paths) ++counts[QFileInfo(file).fileName().toCaseFolded()];
    for (const auto& file : paths) {
        const QFileInfo info(file);
        QString name = info.fileName();
        if (counts.value(name.toCaseFolded()) > 1) name += QStringLiteral("  ·  ") + info.absolutePath();
        auto* action = menu()->addAction(name.replace(QLatin1Char('&'), QStringLiteral("&&")));
        action->setToolTip(file);
        action->setCheckable(file == current);
        action->setChecked(file == current);
        action->setData(file);
    }
}

} // namespace atk::ui
