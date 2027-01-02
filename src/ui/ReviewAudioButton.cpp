#include "ui/ReviewAudioButton.h"

#include <QDir>
#include <QFileInfo>
#include <QMenu>
#include <algorithm>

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
    m_path = current;
    m_label.clear();
    show();
    setEnabled(!current.isEmpty() && !others.isEmpty());
    setToolTip(QDir::toNativeSeparators(current));
    if (current.isEmpty()) {
        setSourceState(false, false);
        return;
    }
    const auto paths = QStringList{current} + others.keys();
    QHash<QString, int> counts;
    for (const auto& file : paths) ++counts[QFileInfo(file).fileName().toCaseFolded()];
    for (const auto& file : paths) {
        const QFileInfo info(file);
        QString name = info.fileName();
        if (counts.value(name.toCaseFolded()) > 1) {
            // Keep the nearest distinguishing parent, even if two vendors
            // both supplied a directory named "Audio".
            const auto parts = QDir::fromNativeSeparators(info.absoluteFilePath()).split('/');
            for (int n = 2; n <= parts.size(); ++n) {
                name = parts.mid(parts.size() - n).join('/');
                const auto matches = std::count_if(paths.cbegin(), paths.cend(), [&](const auto& path) {
                    return QFileInfo(path).absoluteFilePath().endsWith(name, Qt::CaseInsensitive);
                });
                if (matches == 1) break;
            }
        }
        if (file == current) {
            // Production names often share a long prefix. Keep the part
            // that differs visible on the button as well as in the menu.
            m_label = fontMetrics().elidedText(name, Qt::ElideMiddle, 144);
            for (const auto& other : others.keys()) {
                const auto otherName = QFileInfo(other).fileName();
                if (fontMetrics().elidedText(otherName, Qt::ElideMiddle, 144) != m_label) continue;
                qsizetype start = 0;
                while (start < otherName.size() && start < name.size() && name[start] == otherName[start]) ++start;
                m_label = QStringLiteral("…") + fontMetrics().elidedText(name.mid(qMax<qsizetype>(0, start - 3)),
                                                                         Qt::ElideRight, 132);
                break;
            }
        }
        auto* action = menu()->addAction(name.replace(QLatin1Char('&'), QStringLiteral("&&")));
        action->setToolTip(file);
        action->setCheckable(file == current);
        action->setChecked(file == current);
        action->setData(file);
    }
    setSourceState(false, true);
}

void ReviewAudioButton::setSourceState(bool loading, bool available, const QString& other)
{
    const QString label = !other.isEmpty() ? other : m_label.isEmpty() ? tr("No audio")
        : loading ? tr("Loading %1…").arg(m_label)
        : !available ? tr("No audio · %1").arg(m_label) : tr("Audio · %1").arg(m_label);
    const auto caption = QString(label).replace(QLatin1Char('&'), QStringLiteral("&&"));
    if (text() == caption) return;
    setText(caption);
    setAccessibleName(m_path.isEmpty() ? label : label + QStringLiteral("  ") + m_path);
}

} // namespace atk::ui
