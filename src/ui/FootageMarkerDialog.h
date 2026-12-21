#pragma once

#include "ui/FootageOverlay.h"
#include <QDialog>

class QDoubleSpinBox;
class QCheckBox;
class QLineEdit;

namespace atk::ui {

class FootageMarkerDialog final : public QDialog {
    Q_OBJECT

public:
    static constexpr int DeleteMarker = 2;
    FootageMarkerDialog(const FootageOverlay& options, qint64 frameIndex, media::FrameRate rate, QWidget* parent);
    timeline::FootageMarker marker() const;

signals:
    void previewChanged();

private:
    const qint64 m_frame;
    QDoubleSpinBox* m_frameNumber = nullptr;
    QLineEdit* m_label = nullptr;
    QCheckBox* m_silent = nullptr;
    QCheckBox* m_keepOverlap = nullptr;
    std::optional<timeline::FootageMarker> m_original;
};

} // namespace atk::ui
