#include "ui/ReviewAuthorPicker.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QMenu>
#include <QPushButton>

namespace atk::ui {

ReviewAuthorPicker::ReviewAuthorPicker(const annotation::AuthorCounts& authors, QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("ReviewAuthorPicker"));
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    m_scope = new QComboBox(this);
    m_scope->setObjectName(QStringLiteral("ReviewAuthorScope"));
    m_scope->setAccessibleName(tr("Reviewers to export"));
    m_scope->addItems({tr("All reviewers"), tr("Visible reviewers"), tr("Selected reviewers")});
    m_scope->setMinimumWidth(m_scope->sizeHint().width());
    row->addWidget(m_scope);
    m_choose = new QPushButton(this);
    m_choose->setObjectName(QStringLiteral("ReviewAuthorChoose"));
    m_menu = new QMenu(m_choose);
    m_menu->setObjectName(QStringLiteral("ReviewAuthorMenu"));
    for (auto it = authors.cbegin(); it != authors.cend(); ++it) {
        const QString name = it.key();
        auto title = name.isEmpty() ? tr("Anonymous") : name;
        title.replace(QStringLiteral("&"), QStringLiteral("&&"));
        auto* action = m_menu->addAction(title);
        action->setData(name);
        action->setCheckable(true);
        connect(action, &QAction::toggled, this, [this, name](bool checked) {
            if (checked) m_selected.insert(name);
            else m_selected.remove(name);
            refresh();
        });
    }
    m_choose->setMenu(m_menu);
    row->addWidget(m_choose);
    connect(m_scope, &QComboBox::currentIndexChanged, this, &ReviewAuthorPicker::refresh);
    refresh();
}

void ReviewAuthorPicker::setVisibleFilter(const annotation::AuthorFilter& visible)
{
    m_visible = visible;
    m_scope->setCurrentIndex(visible.all() ? 0 : 1);
    refresh();
}

annotation::AuthorFilter ReviewAuthorPicker::filter() const
{
    if (m_scope->currentIndex() == 1) return m_visible;
    if (m_scope->currentIndex() == 2) return {m_selected, true};
    return {};
}

bool ReviewAuthorPicker::validSelection() const
{
    return m_scope->currentIndex() != 2 || !m_selected.isEmpty();
}

void ReviewAuthorPicker::refresh()
{
    m_choose->setVisible(m_scope->currentIndex() == 2);
    m_choose->setText(tr("Choose (%1)").arg(m_selected.size()));
    auto labels = m_selected.values();
    labels.sort();
    m_choose->setToolTip(labels.join(QLatin1Char('\n')));
    emit changed();
}

} // namespace atk::ui
