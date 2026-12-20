#pragma once

#include <QList>
#include <QWidget>

class QKeyEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QScreen;
class QTextBrowser;
class QToolButton;

namespace atk::ui {

/// A top-level, non-modal reader owned by MainWindow. All content is embedded.
class UserGuideWindow final : public QWidget {
    Q_OBJECT

public:
    explicit UserGuideWindow(QScreen* screen);
    void present();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void render(int zoom);
    void jumpToChapter(int row);
    void trackScroll();
    void search();
    void selectMatch(int index);

    QListWidget* m_contents = nullptr;
    QTextBrowser* m_reader = nullptr;
    QLineEdit* m_search = nullptr;
    QLabel* m_count = nullptr;
    QToolButton* m_previous = nullptr;
    QToolButton* m_next = nullptr;
    QToolButton* m_smaller = nullptr;
    QToolButton* m_scale = nullptr;
    QToolButton* m_larger = nullptr;
    QString m_html;
    QList<int> m_chapters;
    QList<int> m_matches;
    int m_match = -1;
    int m_zoom = 100;
};

} // namespace atk::ui
