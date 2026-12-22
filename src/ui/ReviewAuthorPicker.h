#pragma once

#include "annotation/ReviewLayers.h"

#include <QWidget>

class QComboBox;
class QMenu;
class QPushButton;

namespace atk::ui {

/// A snapshot of the available names and the viewer filter for this export.
/// Changing either selection here never changes the F6 layers or project.
class ReviewAuthorPicker final : public QWidget {
    Q_OBJECT
public:
    explicit ReviewAuthorPicker(const annotation::AuthorCounts& authors, QWidget* parent);
    void setVisibleFilter(const annotation::AuthorFilter& visible);
    annotation::AuthorFilter filter() const;
    bool validSelection() const;

signals:
    void changed();

private:
    void refresh();
    QComboBox* m_scope;
    QPushButton* m_choose;
    QMenu* m_menu;
    annotation::AuthorFilter m_visible;
    QSet<QString> m_selected;
};

} // namespace atk::ui
