#pragma once

#include <chrono>
#include <functional>
#include <memory>

class QImage;
class QPainter;
class QRect;
class QWidget;

namespace atk::platform {

/// Optional scan-out of the viewer's finished raster during playback. The
/// widget remains authoritative for grabs, stills and fallback.
/// No decoded image, device context or widget data leaves the GUI thread.
class VideoPresenter {
public:
    using Time = std::chrono::steady_clock::time_point;
#ifdef _WIN32
    explicit VideoPresenter(QWidget* viewer);
    ~VideoPresenter();
    void setPlayback(bool playing, Time deadline);
    void present(QPainter& painter, bool loaded);
    bool canPrepare() const;
    void onBufferAvailable(std::function<void()> request);
    bool prepare(const QImage& image, const QRect& source, Time deadline);
    void discardPrepared();
    bool commit(bool samePicture);

private:
    class Output;
    std::unique_ptr<Output> m_output;
#else
    explicit VideoPresenter(QWidget*) {}
    void setPlayback(bool, Time) {}
    void present(QPainter&, bool) {}
    bool canPrepare() const { return false; }
    void onBufferAvailable(std::function<void()>) {}
    bool prepare(const QImage&, const QRect&, Time) { return false; }
    void discardPrepared() {}
    bool commit(bool) { return false; }
#endif
};

} // namespace atk::platform
