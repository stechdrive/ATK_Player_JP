#pragma once

#include "timeline/EditReview.h"

#include <QToolButton>

namespace atk::ui {

/// Quick switching is limited to sources with a known record placement.
/// New files go through setup and alignment first.
class ReviewAudioButton final : public QToolButton {
    Q_OBJECT
public:
    explicit ReviewAudioButton(QWidget* parent);
    void setSources(const QString& current, const timeline::AudioPlacements& others);

signals:
    void selected(const QString& path);
};

} // namespace atk::ui
