#pragma once

#include <QList>
#include <QWidget>

class QComboBox;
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
    struct Location {
        int position;
        int top;
        int match;
        QString query;
    };
    struct Section {
        int position;
        int titleEnd;
        int leadEnd;
        QString path;
    };
    struct Hit {
        int position;
        int length;
    };
    struct Match {
        int topic;
        int heading;
        QList<Hit> hits;
    };

    Location readingPosition() const;
    void remember(Location before);
    void goBack();
    void render(int zoom);
    void jumpToChapter(int row);
    void trackScroll();
    void search();
    void selectMatch(int index);

    QListWidget* m_contents = nullptr;
    QTextBrowser* m_reader = nullptr;
    QToolButton* m_back = nullptr;
    QLineEdit* m_search = nullptr;
    QComboBox* m_topics = nullptr;
    QLabel* m_topicLabel = nullptr;
    QLabel* m_count = nullptr;
    QToolButton* m_previous = nullptr;
    QToolButton* m_next = nullptr;
    QToolButton* m_smaller = nullptr;
    QToolButton* m_scale = nullptr;
    QToolButton* m_larger = nullptr;
    QString m_html;
    QString m_text;
    QList<int> m_chapters;
    QList<Location> m_history;
    QList<Section> m_sections;
    QList<Match> m_matches;
    int m_match = -1;
    int m_zoom = 100;
};

} // namespace atk::ui
