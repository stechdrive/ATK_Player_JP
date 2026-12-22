#include "ui/MainWindow.h"
#include "ui/NotesPanel.h"

#include "annotation/AnnotationStore.h"
#include "project/Project.h"
#include "ui/AnnotationToolbar.h"
#include "ui/ViewerWidget.h"
#include "ui/commands/CommandRegistry.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QFileInfo>
#include <QMimeData>
#include <QStatusBar>
#include <QThreadPool>
#include <QUrl>

#include <algorithm>

namespace atk::ui {
namespace {

// Explorer publishes copied files as local URLs. Inspect the name only here:
// a clipboard change must never open a file or probe a network share.
QString clipboardImageFile(const QMimeData* mime)
{
    if (!mime || !mime->hasUrls()) return {};
    const auto urls = mime->urls();
    if (urls.size() != 1 || !urls.first().isLocalFile()) return {};
    const QString path = urls.first().toLocalFile();
    return QFileInfo(path).isAbsolute() && media::isStillImagePath(path) ? path : QString{};
}

} // namespace

void MainWindow::connectImageTools()
{
    m_imagePool = new QThreadPool(this);
    m_imagePool->setMaxThreadCount(1);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        // App-only copies do not alter the OS clipboard. A new external image
        // takes priority over an older copied drawing, and vice versa.
        m_preferInternalPaste = false;
        m_lastClipboardImage = {};
        if (m_pendingImage == ImageInput::Clipboard) ++m_imagePasteContext;
        refreshImageClipboard();
    });
    connect(m_playback.get(), &playback::PlaybackController::stateChanged, this, [this](playback::PlayerState state) {
        // Invalidate at the start of a seek/open, while the old frame can
        // still be on screen, even if the user comes back to that frame.
        using playback::PlayerState;
        if (state == PlayerState::Seeking || state == PlayerState::Loading || state == PlayerState::Empty
            || state == PlayerState::Playing || state == PlayerState::Error) ++m_imagePasteContext;
    });
    connect(m_annotationToolbar, &AnnotationToolbar::insertImageRequested, this, &MainWindow::chooseReferenceImage);
    connect(m_annotationToolbar, &AnnotationToolbar::pasteImageRequested, this,
            [this] { startImageInsert(ImageInput::Clipboard); });
    connect(m_viewer, &ViewerWidget::annotationSelectionChanged, this, [this] {
        const auto item = m_viewer->selectedImage();
        m_annotationToolbar->setSelectedImageOpacity(item ? std::max(1, qRound(item->opacity * 100)) : 0);
    });
    connect(m_annotationToolbar, &AnnotationToolbar::imageOpacityStarted,
            m_annotations.get(), &annotation::AnnotationStore::beginEditGroup);
    connect(m_annotationToolbar, &AnnotationToolbar::imageOpacityChanged,
            m_viewer, &ViewerWidget::setSelectedImageOpacity);
    connect(m_annotationToolbar, &AnnotationToolbar::imageOpacityFinished,
            m_annotations.get(), &annotation::AnnotationStore::endEditGroup);
}

void MainWindow::refreshImageClipboard()
{
    const QMimeData* mime = m_viewer->annotateMode() ? QApplication::clipboard()->mimeData() : nullptr;
    m_clipboardHasImage = mime && (mime->hasImage() || mime->hasFormat(QStringLiteral("image/png"))
                                   || !clipboardImageFile(mime).isEmpty());
    updatePasteActions();
}

void MainWindow::updatePasteActions()
{
    const bool canPost = m_layers.editable(m_notesPanel->reviewerName());
    const bool draw = m_viewer->annotateMode() && canPost;
    const bool external = draw && m_clipboardHasImage;
    m_annotationToolbar->setImageActionsEnabled(draw && !m_pendingImage, external && !m_pendingImage);
    if (auto* paste = m_commands->action(commands::CommandId::PasteAnnotations))
        paste->setEnabled(canPost && ((external && !m_preferInternalPaste) ? !m_pendingImage
                                                                          : !m_annotationClipboard.isEmpty()));
}

bool MainWindow::canEditImage() const
{
    using playback::PlayerState;
    const auto state = m_playback->state();
    return state != PlayerState::Seeking && state != PlayerState::Loading
        && state != PlayerState::Empty && state != PlayerState::Error
        && m_layers.editable(m_notesPanel->reviewerName()) && !m_annotationSourceId.isNull() && m_displayedFrameIndex >= 0
        && m_viewer->displayedFrameIndex() == m_displayedFrameIndex && m_viewer->annotateMode()
        && !m_viewer->isDrawing() && !m_viewer->isPanning() && !m_viewer->isEditingText()
        && !isComparisonActive();
}

bool MainWindow::checkImageBudget(const QVector<annotation::AnnotationItem>& items)
{
    if (std::none_of(items.cbegin(), items.cend(), [](const auto& item) { return !item.image.isNull(); }))
        return true;
    annotation::AnnotationImages images;
    if (m_project->collectAnnotationImages(images)
        && std::all_of(items.cbegin(), items.cend(), [&images](const auto& item) {
            return item.image.isNull() || images.add(item.image);
        })) return true;
    statusBar()->showMessage(tr("The project image limit was reached. Remove an image or paste a smaller one."), 5000);
    return false;
}

void MainWindow::startImageInsert(ImageInput source, QString path, std::optional<QPointF> dropCenter)
{
    if (m_pendingImage || !canEditImage()) return;
    if (m_playback->isPlaying()) m_playback->pause();
    // Snapshot the mapping now, before a slow file read or any further
    // navigation. A drop stays anchored to its unflipped picture position.
    const auto view = m_viewer->transform();
    const auto visible = view.imageRect().intersected(m_viewer->rect());
    if (visible.isEmpty()) return;
    const QPointF center = dropCenter.value_or(m_viewer->widgetToNormalized(visible.center()));

    QByteArray png;
    QImage pixels;
    if (source == ImageInput::Clipboard) {
        if (!m_lastClipboardImage.isNull()) {
            placeReferenceImage(m_lastClipboardImage, center, view);
            return;
        }
        // Snapshot Qt clipboard objects on the GUI thread. Keep the existing
        // PNG/bitmap priority when an app also publishes a URL.
        const auto* mime = QApplication::clipboard()->mimeData();
        if (!mime) return;
        if (mime->hasFormat(QStringLiteral("image/png"))) png = mime->data(QStringLiteral("image/png"));
        if (png.isEmpty() && mime->hasImage()) pixels = QApplication::clipboard()->image();
        if (png.isEmpty() && pixels.isNull()) {
            path = clipboardImageFile(mime);
            if (path.isEmpty()) {
                refreshImageClipboard();
                statusBar()->showMessage(tr("Copy an image to the clipboard first."), 3000);
                return;
            }
        }
    }

    const auto context = m_imagePasteContext;
    const auto generation = m_projectGeneration;
    const auto sourceId = m_annotationSourceId;
    const auto editFrame = newDrawingFrame(m_displayedFrameIndex);
    m_pendingImage = source;
    updatePasteActions();
    const bool file = !path.isEmpty();
    statusBar()->showMessage(file ? tr("Reading image file…") : tr("Preparing clipboard image…"), 3000);
    // This pool is joined by the window destructor. The worker owns only
    // a path or pixels and sends the result back to the window's event loop.
    const auto finish = [this, context, generation, sourceId, editFrame, file, center, view](
                            const annotation::AnnotationImage& image) {
        m_pendingImage.reset();
        updatePasteActions();
        if (context != m_imagePasteContext || generation != m_projectGeneration || sourceId != m_annotationSourceId
            || !canEditImage() || m_playback->isPlaying()
            || editFrame != newDrawingFrame(m_displayedFrameIndex)) {
            statusBar()->showMessage(tr("Image paste canceled because the editing context changed."), 3000);
            return;
        }
        if (image.isNull()) {
            statusBar()->showMessage(file ? tr("Could not read this image file. Check its format and size.")
                : tr("The clipboard image is invalid or too large. Try a smaller image."), 5000);
            return;
        }
        if (!file) m_lastClipboardImage = image; // A copied file can change without a clipboard notification.
        placeReferenceImage(image, center, view);
    };
    m_imagePool->start([this, finish, path = std::move(path), png = std::move(png), pixels = std::move(pixels)]() mutable {
        using annotation::AnnotationImage;
        AnnotationImage image;
        if (!path.isEmpty()) image = AnnotationImage::fromFile(path);
        else if (!png.isEmpty()) image = AnnotationImage::fromClipboardPng(std::move(png));
        else image = AnnotationImage::fromImage(pixels);
        QMetaObject::invokeMethod(this, [finish, image] { finish(image); }, Qt::QueuedConnection);
    });
}

void MainWindow::placeReferenceImage(annotation::AnnotationImage image, const QPointF& center,
                                     const ViewerTransform& view)
{
    const QRectF picture = view.imageRect();
    const QRectF visible = picture.intersected(QRectF(QPointF{}, view.viewportSize()));
    const QSizeF pixels = image.pixels().size();
    const qreal scale = std::min({view.scale(), 0.8 * visible.width() / pixels.width(),
                                 0.8 * visible.height() / pixels.height()});
    const qreal dx = scale * pixels.width() / (2.0 * picture.width());
    const qreal dy = scale * pixels.height() / (2.0 * picture.height());
    annotation::AnnotationItem item;
    item.tool = annotation::AnnotationTool::Image;
    item.image = std::move(image);
    item.points = {{float(center.x() - dx), float(center.y() - dy)},
                   {float(center.x() + dx), float(center.y() + dy)}};
    if (!checkImageBudget({item})) return;
    const qint64 frame = newDrawingFrame(m_displayedFrameIndex);
    const quint64 id = m_annotations->addItem(frame, annotationMediaTimeUs(frame), item);
    if (!id) {
        statusBar()->showMessage(tr("This drawing could not be added (frame limit reached)."), 4000);
        return;
    }
    selectPastedImage(id);
    statusBar()->showMessage(tr("Image pasted. Drag to move, drag handles to scale or rotate, Delete to remove."), 5000);
}

void MainWindow::selectPastedImage(quint64 id)
{
    // A hidden selection has no handles. Keep the View action in sync when
    // revealing an explicitly pasted picture.
    if (!m_viewer->annotationsVisible()) {
        m_commands->action(commands::CommandId::ToggleAnnotationsVisible)->setChecked(true);
        m_viewer->setAnnotationsVisible(true);
    }
    auto settings = m_annotationToolbar->settings();
    settings.tool = annotation::AnnotationTool::Select;
    m_annotationToolbar->setSettings(settings);
    applyAnnotationTool(settings);
    m_viewer->selectItem(id);
    m_viewer->setFocus(Qt::OtherFocusReason);
}

} // namespace atk::ui
