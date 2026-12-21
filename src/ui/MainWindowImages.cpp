#include "ui/MainWindow.h"

#include "annotation/AnnotationStore.h"
#include "project/Project.h"
#include "ui/AnnotationToolbar.h"
#include "ui/ViewerWidget.h"
#include "ui/commands/CommandRegistry.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QMimeData>
#include <QStatusBar>
#include <QThreadPool>

#include <algorithm>

namespace atk::ui {

void MainWindow::connectImageTools()
{
    m_imagePool = new QThreadPool(this);
    m_imagePool->setMaxThreadCount(1);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        // App-only copies do not alter the OS clipboard. A new external image
        // takes priority over an older copied drawing, and vice versa.
        m_preferInternalPaste = false;
        m_lastClipboardImage = {};
        ++m_imagePasteContext;
        refreshImageClipboard();
    });
    connect(m_annotationToolbar, &AnnotationToolbar::pasteImageRequested, this, &MainWindow::pasteClipboardImage);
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
    m_clipboardHasImage = mime && (mime->hasImage() || mime->hasFormat(QStringLiteral("image/png")));
    updatePasteActions();
}

void MainWindow::updatePasteActions()
{
    const bool external = m_viewer->annotateMode() && m_clipboardHasImage;
    m_annotationToolbar->setImagePasteEnabled(external && !m_imagePasteBusy);
    if (auto* paste = m_commands->action(commands::CommandId::PasteAnnotations))
        paste->setEnabled((external && !m_preferInternalPaste) ? !m_imagePasteBusy : !m_annotationClipboard.isEmpty());
}

bool MainWindow::canEditImage() const
{
    return !m_annotationSourceId.isNull() && m_displayedFrameIndex >= 0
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

void MainWindow::pasteClipboardImage()
{
    if (m_imagePasteBusy || !canEditImage()) return;
    if (m_playback->isPlaying()) m_playback->pause();
    if (!m_lastClipboardImage.isNull()) {
        insertClipboardImage(m_lastClipboardImage);
        return;
    }

    // Take a snapshot on the GUI thread only. Prefer PNG to a flattened
    // native bitmap when an application supplies both.
    const auto* mime = QApplication::clipboard()->mimeData();
    if (!mime) return;
    QByteArray png;
    if (mime->hasFormat(QStringLiteral("image/png"))) png = mime->data(QStringLiteral("image/png"));
    QImage pixels;
    if (png.isEmpty() && mime->hasImage()) pixels = QApplication::clipboard()->image();
    if (png.isEmpty() && pixels.isNull()) {
        refreshImageClipboard();
        statusBar()->showMessage(tr("Copy an image to the clipboard first."), 3000);
        return;
    }

    const auto context = m_imagePasteContext;
    const auto generation = m_projectGeneration;
    const auto editFrame = annotationEditFrame(m_displayedFrameIndex, true);
    m_imagePasteBusy = true;
    updatePasteActions();
    statusBar()->showMessage(tr("Preparing clipboard image…"), 3000);
    // This pool is joined by the window destructor. The worker owns only
    // pixel data and sends results back to the original window's event loop.
    m_imagePool->start([this, context, generation, editFrame, png = std::move(png), pixels = std::move(pixels)]() mutable {
        const auto image = png.isEmpty() ? annotation::AnnotationImage::fromImage(pixels)
                                         : annotation::AnnotationImage::fromClipboardPng(std::move(png));
        QMetaObject::invokeMethod(this, [this, context, generation, editFrame, image] {
            m_imagePasteBusy = false;
            updatePasteActions();
            if (context != m_imagePasteContext || generation != m_projectGeneration || !canEditImage()
                || m_playback->isPlaying() || editFrame != annotationEditFrame(m_displayedFrameIndex, true)) {
                statusBar()->showMessage(tr("Image paste canceled because the editing context changed."), 3000);
                return;
            }
            if (image.isNull()) {
                statusBar()->showMessage(tr("The clipboard image is invalid or too large. Try a smaller image."), 5000);
                return;
            }
            m_lastClipboardImage = image;
            insertClipboardImage(image);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::insertClipboardImage(annotation::AnnotationImage image)
{
    // Fit within the visible portion of the picture, preserving aspect and
    // leaving space for handles. Viewer mapping accounts for pan and flip.
    const auto& transform = m_viewer->transform();
    const QRectF picture = transform.imageRect();
    const QRectF visible = picture.intersected(m_viewer->rect());
    if (visible.isEmpty()) return;
    const QPointF center = m_viewer->widgetToNormalized(visible.center());
    const QSizeF pixels = image.pixels().size();
    const qreal scale = std::min({transform.scale(), 0.8 * visible.width() / pixels.width(),
                                 0.8 * visible.height() / pixels.height()});
    const qreal dx = scale * pixels.width() / (2.0 * picture.width());
    const qreal dy = scale * pixels.height() / (2.0 * picture.height());
    annotation::AnnotationItem item;
    item.tool = annotation::AnnotationTool::Image;
    item.image = std::move(image);
    item.points = {{float(center.x() - dx), float(center.y() - dy)},
                   {float(center.x() + dx), float(center.y() + dy)}};
    if (!checkImageBudget({item})) return;
    const qint64 frame = annotationEditFrame(m_displayedFrameIndex, true);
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
