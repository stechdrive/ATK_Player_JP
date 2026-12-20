#pragma once

#include "ui/FootageOverlay.h"
#include <QDialog>

class QSpinBox;

namespace atk::ui {

class FootageOffsetDialog final : public QDialog {
    Q_OBJECT

public:
    FootageOffsetDialog(FootageOverlay options, qint64 frameIndex, media::FrameRate rate, QWidget* parent);
    int offset() const;

signals:
    void offsetChanged();

private:
    QSpinBox* m_offset = nullptr;
};

} // namespace atk::ui
