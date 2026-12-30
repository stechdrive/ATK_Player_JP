#include "platform/VideoPresenter.h"
#include "platform/RefreshCadence.h"

#include "core/Logging.h"

#include <QBackingStore>
#include <QEvent>
#include <QGuiApplication>
#include <QImage>
#include <QPaintEngine>
#include <QPainter>
#include <QScreen>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>
#include <QWinEventNotifier>
#include <qt_windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <wrl/client.h>

namespace atk::platform {
namespace {

using Microsoft::WRL::ComPtr;

// A flip chain needs its own HWND. Never mix it with Qt's GDI blits on
// the host window. All input (including double-click, pen and wheel) stays
// with the original Qt widget.
LRESULT CALLBACK surfaceProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_ERASEBKGND) return 1;
    return DefWindowProcW(window, message, w, l);
}

HWND createSurface(HWND parent, const QRect& rect)
{
    static const auto instance = GetModuleHandleW(nullptr);
    static const ATOM windowClass = [] {
        WNDCLASSW wc{};
        wc.hInstance = instance;
        wc.lpszClassName = L"ATKPlaybackSurface";
        wc.lpfnWndProc = surfaceProc;
        return RegisterClassW(&wc);
    }();
    if (!windowClass) return nullptr;
    return CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_NOPARENTNOTIFY, MAKEINTATOM(windowClass),
        L"", WS_CHILD | WS_DISABLED | WS_CLIPSIBLINGS, rect.x(), rect.y(), rect.width(),
        rect.height(), parent, nullptr, instance, nullptr);
}

// Qt's normal flush clips out the playback child. Fill just the part of
// the host it covers before removing it, using the final, top-down BGRA
// pixels from the widget paint. The host and the flip chain use separate HWNDs.
bool paintUnderSurface(HWND host, const QRect& area, const QImage& image)
{
    HDC dc = GetDCEx(host, nullptr, DCX_CACHE | DCX_CLIPSIBLINGS);
    if (!dc) return false;
    BITMAPINFO info{};
    auto& header = info.bmiHeader;
    header.biSize = sizeof(header);
    header.biWidth = LONG(image.bytesPerLine() / 4);
    header.biHeight = -area.height();
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biCompression = BI_RGB;
    const int rows = SetDIBitsToDevice(dc, area.x(), area.y(), area.width(), area.height(),
        area.x(), 0, 0, area.height(), image.constScanLine(area.y()), &info, DIB_RGB_COLORS);
    const bool painted = GdiFlush() && rows == area.height();
    ReleaseDC(host, dc);
    // GDI can already read the new pixels while the compositor still
    // holds the old host image. Keep the child up through that transition.
    return painted && SUCCEEDED(DwmFlush());
}

} // namespace

class VideoPresenter::Output final : public QObject {
public:
    explicit Output(QWidget* viewer) : m_viewer(viewer)
    {
        viewer->installEventFilter(this);
        connect(&m_ready, &QWinEventNotifier::activated, this, [this] {
            const auto now = std::chrono::steady_clock::now();
            if (!m_pending && !m_prepared && m_deadline != m_pendingDeadline) {
                // The controller has delivered a picture, but Qt's low-priority
                // backing-store update is still in the queue. Let it paint
                // before deciding whether to repeat the previous picture.
                m_deferred = now;
                QCoreApplication::postEvent(this, new QEvent(QEvent::UpdateRequest),
                                            Qt::LowEventPriority - 1);
            } else {
                flip(now);
            }
        });
        m_request.setSingleShot(true);
        connect(&m_request, &QTimer::timeout, this, [this] {
            if (canStage()) m_prepare();
        });
        m_retry.setSingleShot(true);
        m_retry.setTimerType(Qt::PreciseTimer);
        connect(&m_retry, &QTimer::timeout, this, [this] { presentBuffer(); });
        m_resume.setSingleShot(true);
        connect(&m_resume, &QTimer::timeout, viewer, qOverload<>(&QWidget::update));
        // A driver can stop signalling its waitable object after a display
        // change. Never leave an old surface covering a live widget.
        m_watchdog.setSingleShot(true);
        m_watchdog.setInterval(400);
        connect(&m_watchdog, &QTimer::timeout, this, [this] { fail(DXGI_ERROR_WAIT_TIMEOUT); });
    }

    ~Output() override
    {
        m_loader.waitForDone();
        releaseSurface();
    }

    void setPlayback(bool playing, Time deadline)
    {
        m_deadline = deadline;
        if (m_playing == playing) return;
        m_playing = playing;
        m_failed = false;
        m_resume.stop();
        if (!playing) {
            // Prepared frames can bypass the raster widget for the entire
            // run. Paint the actual paused frame while the child still covers it.
            if (m_hasFrame && m_viewer->isVisible() && !m_viewer->window()->isMinimized()
                && m_viewer->updatesEnabled() && !m_viewer->testAttribute(Qt::WA_WState_InPaintEvent))
                m_viewer->repaint();
            // Fall back to a queued paint if the synchronous handoff failed.
            hide();
        } else if (m_viewer->isVisible()) {
            m_viewer->update();
        }
    }

    bool canPrepare() const { return !m_failed; }

    void onBufferAvailable(std::function<void()> request)
    {
        m_prepare = std::move(request);
    }

    bool stage(const QImage& image, const QRect& source, Time deadline)
    {
        if (!canStage() || source.size() != m_area.size() || !image.rect().contains(source)
            || image.format() != QImage::Format_RGB32 || deadline == Time{})
            return false;
        // On a fractional DPI grid the rounded surface can include one
        // row/column of its parent. Only upload pixels painted by the viewer.
        const auto origin = m_viewer->mapTo(m_viewer->window(), QPoint());
        const auto dpr = m_viewer->devicePixelRatioF();
        const auto end = (origin + QPoint(m_viewer->width(), m_viewer->height())) * dpr - origin * dpr;
        const auto size = source.size().boundedTo({end.x(), end.y()});
        if (size.isEmpty()) return false;
        const D3D11_BOX box{0, 0, 0, UINT(size.width()), UINT(size.height()), 1};
        if (size != source.size()) m_context->CopyResource(m_next.Get(), m_frame.Get());
        const auto* bytes = image.constScanLine(source.y()) + 4 * source.x();
        m_context->UpdateSubresource(m_next.Get(), 0, &box, bytes, UINT(image.bytesPerLine()), 0);
        m_pendingDeadline = deadline;
        m_prepared = true;
        m_pending = true;
        m_watchdog.start();
        return true;
    }

    void discardPrepared()
    {
        if (!m_prepared) return;
        m_prepared = false;
        m_pending = false;
        m_viewer->update();
    }

    bool commit(bool samePicture)
    {
        if (!m_prepared) return false;
        if (!samePicture || m_deadline == Time{}) {
            discardPrepared();
            return false;
        }
        m_prepared = false;
        // The prepared texture may already have been selected for the next
        // scan-out. Never enqueue a second copy at the transport boundary.
        m_pendingDeadline = m_deadline;
        // A late upload that missed the intended slot is already due.
        m_immediate = m_pending;
        if (canStage()) m_request.start(0);
        return true;
    }

    void present(QPainter& painter, bool loaded)
    {
        if (!loaded || m_failed || !m_viewer->isVisible() || m_viewer->window()->isMinimized()) {
            hide();
            return;
        }
        if (!m_device) {
            startDevice();
            return;
        }
        if ((!m_playing && !m_shown) || m_resume.isActive()) return;
        // Read the actual final device pixels while the backing store is
        // inside beginPaint/endPaint. In particular, don't take a snapshot
        // of a grab()/render() target or sample the uncorrected video frame.
        auto* store = m_viewer->backingStore();
        auto* engine = painter.paintEngine();
        auto* device = engine ? engine->paintDevice() : nullptr;
        if (store && device && device != store->paintDevice()) return;
        if (!store || !device || device->devType() != QInternal::Image) {
            hide();
            return;
        }
        const auto& image = *static_cast<const QImage*>(device);
        const auto* host = m_viewer->window();
        const auto parent = reinterpret_cast<HWND>(host->internalWinId());
        const auto dpr = m_viewer->devicePixelRatioF();
        const QRect area(m_viewer->mapTo(host, QPoint()) * dpr,
                         (QSizeF(m_viewer->size()) * dpr).toSize());
        if (!parent || area.isEmpty() || !image.rect().contains(area)
            || (image.format() != QImage::Format_RGB32 && image.format() != QImage::Format_ARGB32_Premultiplied)) {
            hide();
            return;
        }
        if (!m_playing) {
            if (m_surface && GetParent(m_surface) == parent && m_area == area
                && paintUnderSurface(parent, area, image))
                releaseSurface();
            return;
        }
        const auto result = submit(parent, area, image);
        if (result != S_OK) fail(result);
    }

private:
    bool canStage() const
    {
        return m_prepare && m_shown && m_hasFrame && !m_pending && !m_prepared
            && m_deadline == m_pendingDeadline && !m_retry.isActive();
    }

    // Driver initialization can take several picture periods. Keep using
    // the raster widget until the device is ready. The immediate context
    // and all HWND and swap-chain operations belong to the GUI thread.
    void startDevice()
    {
        if (m_initializing) return;
        m_initializing = true;
        m_loader.start([this] {
            ComPtr<ID3D11Device> device;
            const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device,
                nullptr, nullptr);
            QMetaObject::invokeMethod(this, [this, device, hr] {
                m_initializing = false;
                if (FAILED(hr)) {
                    qCWarning(log::ui) << "DXGI device unavailable" << Qt::hex << hr;
                    m_failed = true;
                    return;
                }
                m_device = device;
                m_device->GetImmediateContext(&m_context);
                if (m_playing) m_viewer->update();
            }, Qt::QueuedConnection);
        });
    }

    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::UpdateRequest) {
            const auto slot = m_deferred;
            m_deferred = {};
            if (slot != Time{}) flip(slot);
            return true;
        }
        return QObject::event(event);
    }

    bool eventFilter(QObject*, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::Hide:
        case QEvent::ParentAboutToChange:
        case QEvent::WinIdChange:
            m_resume.stop();
            releaseSurface();
            break;
        case QEvent::Show:
        case QEvent::ScreenChangeInternal:
            m_failed = false;
            m_resume.stop();
            break;
        case QEvent::Move:
        case QEvent::Resize:
            // Don't reallocate a full chain for every pixel of a live drag.
            if (m_shown || m_resume.isActive()) m_resume.start(100);
            hide();
            break;
        default: break;
        }
        return false;
    }

    void hide()
    {
        if (!m_shown) return;
        releaseSurface();
        // The host can have been clipped out of Qt's last flush.
        m_viewer->update();
    }

    void releaseSurface()
    {
        m_ready.setEnabled(false);
        if (HANDLE h = m_ready.handle()) {
            m_ready.setHandle(nullptr);
            CloseHandle(h);
        }
        m_retry.stop();
        m_watchdog.stop();
        m_request.stop();
        m_prepared = false;
        m_immediate = false;
        m_deferred = {};
        m_retries = 0;
        m_shown = false;
        m_cadence = {};
        m_pending = false;
        m_hasFrame = false;
        m_queued = false;
        m_next.Reset();
        m_frame.Reset();
        m_chain.Reset();
        if (m_surface && GetWindowLongPtrW(m_surface, GWLP_USERDATA) == reinterpret_cast<LONG_PTR>(this))
            DestroyWindow(m_surface);
        m_surface = nullptr;
    }

    void fail(HRESULT result)
    {
        releaseSurface();
        if (result == DXGI_STATUS_OCCLUDED) {
            // A hidden desktop or a locked session is not a device failure.
            m_resume.start(1000);
        } else {
            qCWarning(log::ui) << "DXGI presentation unavailable, using the widget"
                               << Qt::hex << static_cast<unsigned>(result);
            m_context.Reset();
            m_device.Reset();
            m_failed = true;
        }
        m_viewer->update();
    }

    HRESULT prepare(HWND parent, const QRect& area)
    {
        HRESULT hr = S_OK;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(hr = m_device.As(&dxgi)) || FAILED(hr = dxgi->GetAdapter(&adapter))
            || FAILED(hr = adapter->GetParent(IID_PPV_ARGS(&factory)))) return hr;
        m_surface = createSurface(parent, area);
        if (!m_surface) return E_FAIL;
        SetWindowLongPtrW(m_surface, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = UINT(area.width());
        desc.Height = UINT(area.height());
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Scaling = DXGI_SCALING_NONE;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        if (FAILED(hr = factory->CreateSwapChainForHwnd(m_device.Get(), m_surface, &desc, nullptr,
                                                        nullptr, &m_chain))) return hr;
        factory->MakeWindowAssociation(m_surface, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        ComPtr<IDXGISwapChain2> chain;
        if (FAILED(hr = m_chain.As(&chain)) || FAILED(hr = chain->SetMaximumFrameLatency(1))) return hr;
        HANDLE handle = chain->GetFrameLatencyWaitableObject();
        if (!handle) return E_FAIL;
        m_ready.setHandle(handle);
        D3D11_TEXTURE2D_DESC texture{};
        texture.Width = desc.Width;
        texture.Height = desc.Height;
        texture.MipLevels = texture.ArraySize = 1;
        texture.Format = desc.Format;
        texture.SampleDesc = desc.SampleDesc;
        texture.Usage = D3D11_USAGE_DEFAULT;
        if (FAILED(hr = m_device->CreateTexture2D(&texture, nullptr, &m_frame))) return hr;
        if (FAILED(hr = m_device->CreateTexture2D(&texture, nullptr, &m_next))) return hr;
        m_area = area;
        qCDebug(log::ui) << "DXGI playback surface" << area;
        return S_OK;
    }

    HRESULT submit(HWND parent, const QRect& area, const QImage& image)
    {
        if (!m_surface || GetParent(m_surface) != parent || m_area != area) {
            releaseSurface();
            const HRESULT hr = prepare(parent, area);
            if (hr != S_OK) return hr;
        }
        // A fresh widget paint (navigation, colour, overlay, exposure)
        // supersedes any speculative texture drawn with the old settings.
        if (m_prepared) {
            m_prepared = false;
            // If already submitted, another paint of the *old* model
            // picture must not be queued behind its successor. The next
            // frameChanged will repaint with the updated settings.
            if (!m_pending) return S_OK;
            m_pending = false;
        }
        m_immediate = false;
        // If a second picture arrives before a refresh, reserve the next
        // slot for the first one. Keep at most one newer picture behind it.
        // A repaint of the same frame (e.g. a colour toggle) replaces it.
        if (m_pending && m_deadline != m_pendingDeadline && m_deadline != Time{}) {
            m_frame.Swap(m_next);
            m_queued = true;
        }
        // Same BGRA bytes, 1:1. No shaders, sample conversion, scaling,
        // interpolation or additional colour transform. UpdateSubresource
        // takes a copy before returning, so the store is free to change.
        const auto* bytes = image.constScanLine(area.y()) + 4 * area.x();
        m_context->UpdateSubresource(m_next.Get(), 0, nullptr, bytes, UINT(image.bytesPerLine()), 0);
        m_pendingDeadline = m_deadline;
        m_pending = true;
        if (!m_watchdog.isActive()) m_watchdog.start();
        if (!m_shown) {
            m_shown = true;
            const auto ready = WaitForSingleObject(m_ready.handle(), 0);
            if (ready == WAIT_FAILED) return HRESULT_FROM_WIN32(GetLastError());
            if (ready == WAIT_OBJECT_0)
                flip(std::chrono::steady_clock::now());
            else m_ready.setEnabled(true);
        }
        return S_OK;
    }

    void flip(Time slot)
    {
        if (!m_shown) return;
        ComPtr<ID3D11Texture2D> buffer;
        HRESULT hr = m_chain->GetBuffer(0, IID_PPV_ARGS(&buffer));
        if (FAILED(hr)) return fail(hr);
        const auto* screen = m_viewer->screen();
        const bool due = m_cadence.advance(slot, screen ? screen->refreshRate() : 0.0,
                                           m_pending ? m_pendingDeadline : Time{}, m_prepared);
        if (m_pending && !m_queued && (due || !m_hasFrame || m_immediate)) {
            m_frame.Swap(m_next);
            m_pending = false;
            m_immediate = false;
        }
        m_queued = false;
        // Feed the output at its refresh rate, including repeats. Presenting
        // only on media changes can modulate a variable-refresh display.
        m_context->CopyResource(buffer.Get(), m_frame.Get());
        if (!m_hasFrame) {
            m_hasFrame = true;
            // After a fullscreen round trip Qt can give the central widget
            // its own HWND. A new child starts behind that sibling, so a
            // successful Present can still leave the last Qt paint visible.
            // Raise only the video child within its host, without taking focus.
            if (!SetWindowPos(m_surface, HWND_TOP, 0, 0, 0, 0,
                              SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW))
                return fail(HRESULT_FROM_WIN32(GetLastError()));
        }
        presentBuffer();
    }

    void presentBuffer()
    {
        if (!m_shown) return;
        const auto hr = m_chain->Present(1, DXGI_PRESENT_DO_NOT_WAIT);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING && ++m_retries <= 8) {
            m_ready.setEnabled(false);
            m_retry.start(2);
        } else if (hr != S_OK) {
            fail(hr);
        } else {
            m_retries = 0;
            if (m_pending) m_watchdog.start();
            else m_watchdog.stop();
            if (!m_ready.isEnabled()) m_ready.setEnabled(true);
            if (canStage() && !m_request.isActive()) m_request.start(0);
        }
    }

    QWidget* const m_viewer;
    bool m_playing = false;
    bool m_shown = false;
    bool m_failed = false;
    bool m_initializing = false;
    QThreadPool m_loader;
    QWinEventNotifier m_ready;
    std::function<void()> m_prepare;
    QTimer m_request;
    bool m_prepared = false;
    bool m_immediate = false;
    QTimer m_retry;
    QTimer m_resume;
    QTimer m_watchdog;
    int m_retries = 0;
    Time m_deadline{};
    Time m_pendingDeadline{};
    Time m_deferred{};
    RefreshCadence m_cadence;
    bool m_pending = false;
    bool m_hasFrame = false;
    bool m_queued = false;
    HWND m_surface = nullptr;
    QRect m_area;
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<IDXGISwapChain1> m_chain;
    ComPtr<ID3D11Texture2D> m_frame;
    ComPtr<ID3D11Texture2D> m_next;
};

VideoPresenter::VideoPresenter(QWidget* viewer)
{
    if (QGuiApplication::platformName() == QStringLiteral("windows")
        && !qEnvironmentVariableIsSet("ATK_DISABLE_DXGI"))
        m_output = std::make_unique<Output>(viewer);
}

VideoPresenter::~VideoPresenter() = default;

bool VideoPresenter::canPrepare() const
{
    return m_output && m_output->canPrepare();
}

void VideoPresenter::onBufferAvailable(std::function<void()> request)
{
    if (m_output) m_output->onBufferAvailable(std::move(request));
}

bool VideoPresenter::prepare(const QImage& image, const QRect& source, Time deadline)
{
    return m_output && m_output->stage(image, source, deadline);
}

void VideoPresenter::discardPrepared()
{
    if (m_output) m_output->discardPrepared();
}

bool VideoPresenter::commit(bool samePicture)
{
    return m_output && m_output->commit(samePicture);
}

void VideoPresenter::setPlayback(bool playing, Time deadline)
{
    if (m_output) m_output->setPlayback(playing, deadline);
}

void VideoPresenter::present(QPainter& painter, bool loaded)
{
    if (m_output) m_output->present(painter, loaded);
}

} // namespace atk::platform
