#pragma once

#include "media/VideoFrame.h"
#include "platform/VideoPresenter.h"
#include "playback/CompareSession.h"
#include "ui/ViewerImagePainter.h"
#include "ui/ViewerPanGesture.h"
#include "ui/ViewerTransform.h"
#include "ui/ViewerVolume.h"
#include "ui/FootageOverlay.h"
#include <QPointer>
#include <QWidget>

namespace atk::ui {

class DisplayColor;

class ComparisonCompositeWidget final : public QWidget {
    Q_OBJECT
public:
    explicit ComparisonCompositeWidget(QWidget* parent = nullptr);
    void setDisplayColor(DisplayColor* color);
    bool supportsDisplayCorrection() const;
    void setFrameA(const media::VideoFrame& frame);
    void setFrameB(const media::VideoFrame& frame);
    void setPlayback(bool playing, platform::VideoPresenter::Time deadline = {})
    {
        m_presenter.setPlayback(playing, deadline);
    }
    void setMode(playback::CompareLayout mode);
    playback::CompareLayout mode() const { return m_mode; }
    void setWipePosition(int percent);
    void setBlendAmount(int percent);
    int wipePosition() const { return m_wipePosition; }
    int blendAmount() const { return m_blendAmount; }
    void fitImage();
    void showActualSize();
    void zoomToPercent(qreal percent);
    void zoomIn();
    void zoomOut();
    void restoreTransform(const ViewerTransform& transform);
    const ViewerTransform& transform() const { return m_transform; }
    ViewerVolume* volumeControl() { return &m_volume; }
    void setFootageOverlay(FootageOverlay options, media::FrameRate rate)
    {
        m_footage = options;
        m_footageRate = rate;
        update();
    }
    void setVideoOnlyPresentation(bool enabled);
    /// Mirrors the composite at paint time; the wipe line and its drag follow
    /// the mirrored picture. See ViewerWidget::setFlipHorizontal.
    void setFlipHorizontal(bool flipped);
    bool isFlippedHorizontally() const { return m_flipHorizontal; }

    static QImage compositeImages(const QImage& a, const QImage& b,
                                  playback::CompareLayout mode, int amount);

signals:
    void wipePositionChanged(int percent);
    void activated();
    void footageOffsetRequested();
    void playPauseRequested();
    void videoFullScreenRequested(QPoint globalPosition);
    void zoomChanged(qreal percent, bool fitMode);

protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;

private:
    void invalidateComposite();
    void syncTransform(bool resetToFit = false);
    void panBy(const QPointF& delta);
    void updateWipeFromPosition(qreal x);
    bool onFootageCounter(const QPointF& position) const;
    media::VideoFrame m_frameA;
    media::VideoFrame m_frameB;
    platform::VideoPresenter m_presenter{this};
    QImage m_composite;
    QPointer<DisplayColor> m_displayColor;
    ViewerImagePainter m_picturePainter;
    ViewerTransform m_transform;
    playback::CompareLayout m_mode = playback::CompareLayout::Wipe;
    int m_wipePosition = 50;
    int m_blendAmount = 50;
    FootageOverlay m_footage;
    QRectF m_footageBounds;
    media::FrameRate m_footageRate;
    bool m_videoOnlyPresentation = false;
    bool m_flipHorizontal = false;
    bool m_draggingWipe = false;
    int m_wipeBeforePress = -1;
    ViewerPanGesture m_pan;
    ViewerVolume m_volume{this};
};

} // namespace atk::ui
