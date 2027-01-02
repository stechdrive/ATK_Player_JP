#pragma once

#include <QObject>
#include <QTimer>

class QPainter;
class QWheelEvent;
class QWidget;

namespace atk::ui {

/// Shift-wheel input and transient feedback for one picture surface.
/// The player owns the volume, including when comparing two takes.
class ViewerVolume final : public QObject {
    Q_OBJECT
public:
    explicit ViewerVolume(QWidget* surface);
    bool handleWheel(QWheelEvent* event);
    void setNotice(const QString& text);
    void paint(QPainter& painter) const;

signals:
    void stepsRequested(int steps);
    void noticeChanged();

private:
    QWidget* const m_surface;
    QTimer m_timeout;
    QString m_text;
    int m_remainder = 0;
    int m_unitsPerStep = 0;
};

} // namespace atk::ui
