#pragma once

#include "ui/FootageOverlay.h"
#include <QDialog>

class QDoubleSpinBox;

namespace atk::ui {

class FootageOffsetDialog final : public QDialog {
    Q_OBJECT

public:
    FootageOffsetDialog(FootageOverlay options, qint64 frameIndex, media::FrameRate rate, QWidget* parent);
    int offset() const;

signals:
    void offsetChanged();

private:
    const double m_baseNumber;
    QDoubleSpinBox* m_frameNumber = nullptr;
};

} // namespace atk::ui
