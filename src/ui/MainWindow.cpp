#include "ui/MainWindow.h"

#include "annotation/AbrReader.h"
#include "annotation/AnnotationGhosting.h"
#include "annotation/AnnotationStore.h"
#include "annotation/BrushLibrary.h"
#include "api/ApiServer.h"
#include "platform/PlatformInfo.h"
#include "platform/MediaFile.h"
#include "playback/CompareSession.h"
#include "playback/CompareVideoLane.h"
#include "core/Logging.h"
#include "core/Version.h"
#include "media/MediaSource.h"
#include "media/CompareAudioWorker.h"
#include "media/PlaylistProbeWorker.h"
#include "media/ThumbnailWorker.h"
#include "export/ExportJob.h"
#include "export/FFmpegExporter.h"
#include "export/ReviewNotesPdf.h"
#include "project/Project.h"
#include "project/ProjectSerializer.h"
#include "timeline/Timecode.h"
#include "timeline/TimelineModel.h"
#include "ui/AnnotationToolbar.h"
#include "ui/ApplicationSettings.h"
#include "ui/BookmarkPanel.h"
#include "ui/BrushSizePill.h"
#include "ui/ArrangePlaylistDialog.h"
#include "ui/CompareBar.h"
#include "ui/ComparisonCompositeWidget.h"
#include "ui/DisplayColor.h"
#include "ui/ExportDialog.h"
#include "ui/ExportUi.h"
#include "ui/FrameNumberInput.h"
#include "ui/IconProvider.h"
#include "ui/MediaInformationDialog.h"
#include "ui/NotesPanel.h"
#include "ui/PreferencesDialog.h"
#include "ui/Resources.h"
#include "review/BatchRename.h"
#include "review/FolderScanner.h"
#include "review/ReviewLibrary.h"
#include "ui/BatchRenameDialog.h"
#include "ui/NewReviewDialog.h"
#include "ui/ReviewHeaderBar.h"
#include "ui/ReviewLibraryPage.h"
#include "ui/ReviewNotesDialog.h"
#include "ui/RetakeSheetDialog.h"
#include "ui/BatchNotesPdfDialog.h"
#include "ui/SourcesPanel.h"
#include "ui/PlaylistFolderImport.h"
#include "ui/StatusInfoBar.h"
#include "ui/Theme.h"
#include "ui/TimelineWidget.h"
#include "ui/EditReviewBar.h"
#include "ui/SequenceBar.h"
#include "ui/TransportControls.h"
#include "ui/ViewerVolume.h"
#include "ui/ViewerWidget.h"
#include "ui/WelcomeDialog.h"
#include "ui/VideoFullscreenWindow.h"
#include "ui/UserGuideWindow.h"
#include "ui/UpdateNotifier.h"
#include "ui/commands/CommandRegistry.h"

#include <QFileDialog>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequence>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSplitter>
#include <QStyle>
#include <QWidgetAction>
#include <QThread>
#include <QThreadPool>
#include <QTimer>

#include <QAction>
#include <QActionGroup>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHash>
#include <QInputDialog>
#include <QPushButton>
#include <QMimeData>
#include <QUrl>
#include <QApplication>
#include <QDockWidget>
#include <QDialogButtonBox>
#include <QMenu>
#include <QMenuBar>
#include <QSet>
#include <QStackedWidget>
#include <QToolBar>
#include <QToolButton>
#include <QDateTime>
#include <QDesktopServices>
#include <QLocale>
#include <QFile>
#include <QMessageBox>
#include <QStandardPaths>
#include <QProgressDialog>
#include <QShortcut>
#include <QRegularExpression>
#include <QScreen>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <limits>

namespace atk::ui {

/// Export Notes PDFs for Playlist: everything decided up front (clips, header
/// text, file names), then one ReviewNotesJob after another.
struct NotesPdfBatch {
    struct Item {
        QString name;
        QVector<exporter::ReviewNotesSource> sources;
        exporter::ReviewNotesDocument header;
        QString outputPath;
    };
    QVector<Item> items;
    int next = 0;
    exporter::ReviewNotesOptions options;
    QString folder;
    bool openFolderWhenDone = false;
    bool cancelRequested = false;
    QStringList saved;
    QStringList failed;
};

namespace {
using commands::CommandId;

/// Commands that get a separator drawn above them, to group the menus without
/// hard-coding the menu structure a second time.
bool startsNewGroup(CommandId id)
{
    switch (id) {
    case CommandId::ExportReviewNotes: // the notes exports, PDF and video
    case CommandId::CloseSource:
    case CommandId::Quit:
    case CommandId::ToggleAnnotateMode:
    case CommandId::IncreaseBrushSize:
    case CommandId::PreviousFrame:
    case CommandId::ToggleLoop:
    case CommandId::PlaylistPlayThrough:
    case CommandId::SetRangeIn:
    case CommandId::AddBookmark:
    case CommandId::VolumeUp:
    case CommandId::ZoomFit:
    case CommandId::ToggleFullScreen:
    case CommandId::CheckForUpdates:
    case CommandId::About:
        return true;
    default:
        return false;
    }
}

/// Phase 0 placeholder extent.
///
/// There is no decoder yet, so without an extent the transport would be inert
/// and unverifiable -- stepping, seeking and looping would all clamp to frame
/// zero. Installing a nominal 100 frames at 24 fps makes the whole transport
/// exercisable now, and every readout that displays these numbers marks itself
/// as placeholder so the application never looks as though a file is open.
///
/// Opening real media in M1 replaces this via PlaybackController::setSource().
constexpr int64_t kPlaceholderFrameCount = 100;
constexpr int kPlaceholderFps = 24;

/// Video extensions offered by the media dialogs and accepted by drag and drop
/// (shared with the review folder scan). "All Files" stays available.
const QStringList& videoExtensions()
{
    return media::videoFileExtensions();
}

QString globList(const QStringList& extensions)
{
    QStringList globs;
    for (const QString& extension : extensions) globs << QStringLiteral("*.") + extension;
    return globs.join(QLatin1Char(' '));
}

/// One filter for Open Media, Add to Playlist and Relink, so the three cannot
/// drift apart. Still-image extensions come from media::stillImageExtensions(),
/// the same list the decoder classifies by.
QString mediaFileFilter()
{
    const QString video = globList(videoExtensions());
    const QString images = globList(media::stillImageExtensions());
    return MainWindow::tr("Media Files (%1 %2);;Video Files (%1);;Image Files (%2);;All Files (*.*)")
        .arg(video, images);
}

using media::isSupportedMediaPath;

QString droppedSingleFile(const QMimeData* mime, const QString& extension)
{
    if (!mime || !mime->hasUrls()) return {};
    const auto urls = mime->urls();
    if (urls.size() != 1 || !urls.first().isLocalFile()) return {};
    const QFileInfo file(urls.first().toLocalFile());
    return file.suffix().compare(extension, Qt::CaseInsensitive) == 0 && file.isFile()
        ? file.absoluteFilePath() : QString{};
}

struct DroppedEdit {
    QStringList edls;
    QStringList sources;

    enum Target { None, Sequence, EditAudio, Markers };
    Target target(bool inSequence, bool hasMedia) const
    {
        if (edls.isEmpty()) return None;
        if (inSequence || (sources.isEmpty() && !hasMedia)) return Sequence;
        return sources.isEmpty() ? Markers : EditAudio;
    }
};

QLabel* dropLabel(QWidget* host, const QString& name, const QString& text)
{
    // Keep painted overlays with their original window, including full screen.
    auto* label = host->findChild<QLabel*>(name, Qt::FindDirectChildrenOnly);
    if (!label) label = new QLabel(host);
    label->setObjectName(name);
    label->setText(text);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    label->setAlignment(Qt::AlignCenter);
    label->setWordWrap(true);
    return label;
}

DroppedEdit droppedEdit(const QMimeData* mime)
{
    DroppedEdit files;
    if (!mime) return files;
    for (const auto& url : mime->urls()) {
        const QFileInfo file(url.toLocalFile());
        const auto ext = file.suffix().toLower();
        if (!url.isLocalFile() || (ext != QLatin1String("edl") && ext != QLatin1String("aaf")
            && ext != QLatin1String("wav") && ext != QLatin1String("wave") && ext != QLatin1String("bwf"))
            || !file.isFile()) return {};
        if (ext == QLatin1String("edl")) files.edls << file.absoluteFilePath();
        else files.sources << file.absoluteFilePath();
    }
    return files.edls.isEmpty() ? DroppedEdit{} : files;
}

/// Check only the top-level URLs on drag enter. Never scan during a drag.
QStringList droppedMediaPaths(const QMimeData* mime, bool* hasFolder = nullptr)
{
    QStringList paths;
    if (mime == nullptr || !mime->hasUrls()) return paths;
    for (const QUrl& url : mime->urls()) {
        if (!url.isLocalFile()) continue;
        const QFileInfo info(url.toLocalFile());
        if (info.isDir()) {
            if (hasFolder) *hasFolder = true;
            paths << info.absoluteFilePath();
        } else if (info.suffix().compare(project::ProjectSerializer::fileExtension(), Qt::CaseInsensitive) == 0) {
            // Opening a project replaces the playlist. Never partially import a mixed drop.
            return {};
        } else if (info.isFile() && isSupportedMediaPath(info.filePath())) {
            paths << info.absoluteFilePath();
        }
    }
    return paths;
}

bool canImportRoll(const QStringList& paths, bool hasFolder)
{
    return hasFolder || std::none_of(paths.cbegin(), paths.cend(), media::isStillImagePath);
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : MainWindow(QString(), parent)
{
}

QString safeImagePrefix(QString value)
{
    value = value.trimmed();
    value.replace(QRegularExpression(QStringLiteral(R"([<>:"/\\|?*\x00-\x1F])")), QStringLiteral("_"));
    while (value.endsWith(QLatin1Char('.')) || value.endsWith(QLatin1Char(' '))) value.chop(1);
    return value.isEmpty() ? QStringLiteral("frames") : value;
}

/// Name exports after the source; a sequence pattern loses its frame token
/// ("shot.%04d.exr" -> "shot") rather than leaking it into file names.
QString exportBaseName(const exporter::ExportSource& source)
{
    return source.still.isSequence() ? media::sequenceBaseName(source.path)
                                     : QFileInfo(source.path).completeBaseName();
}

/// Whether a saved main-window state puts the review header on the top row by
/// itself, with the drawing tools on the row below. Read from a stand-in
/// window with toolbars of the same names, so the real window never has to
/// restore a state and then rearrange it.
bool savedStateKeepsHeaderOnTop(const QByteArray& state, const QString& headerName, const QString& drawingName)
{
    QMainWindow standIn;
    auto* header = new QToolBar(&standIn);
    header->setObjectName(headerName);
    auto* drawing = new QToolBar(&standIn);
    drawing->setObjectName(drawingName);
    standIn.addToolBar(Qt::TopToolBarArea, header);
    standIn.addToolBar(Qt::TopToolBarArea, drawing);
    if (!standIn.restoreState(state)) return false;
    // With only these two toolbars, this is exactly "header row, then the
    // drawing tools' row".
    return standIn.toolBarArea(header) == Qt::TopToolBarArea && standIn.toolBarArea(drawing) == Qt::TopToolBarArea
        && !standIn.toolBarBreak(header) && standIn.toolBarBreak(drawing);
}

MainWindow::MainWindow(const QString& settingsIniPath, QWidget* parent)
    : QMainWindow(parent)
{
    ensureResourcesInitialized();
    if (!settingsIniPath.isEmpty())
        m_settings = std::make_unique<ApplicationSettings>(settingsIniPath);
    m_settingsIniPath = settingsIniPath;
    setObjectName(QStringLiteral("AtkMainWindow"));
    setWindowIcon(icons::applicationIcon());
    setAcceptDrops(true);

    buildModels();
    buildWidgets();
    buildMenus();
    // Next/previous note or drawing are Ctrl + the < and > keys. Their
    // defaults are the unshifted keys (Ctrl+, / Ctrl+.); these also accept the
    // shifted form, for whoever presses Ctrl+Shift+< / >.
    for (const auto& [sequence, id] : {std::pair{"Ctrl+<", CommandId::PreviousAnnotatedFrame},
                                       std::pair{"Ctrl+>", CommandId::NextAnnotatedFrame}}) {
        auto* shortcut = new QShortcut(QKeySequence(QString::fromLatin1(sequence)), this);
        shortcut->setContext(Qt::WindowShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, id = id] {
            if (QAction* action = m_commands->action(id); action && action->isEnabled()) action->trigger();
        });
    }
    buildAudioControls();
    m_updates = std::make_unique<UpdateNotifier>(*m_settings, *menuBar());
    connectSignals();
    updateTransportEnabled();

    if (m_settings->apiEnabled()) m_apiServer->start(static_cast<quint16>(m_settings->apiPort()));

    updateWindowTitle();
    resize(1280, 800);
    restoreApplicationLayout();
    // Bookmarks open on demand (F5, View menu, or Add Range Bookmark); the
    // viewer gets the full width by default whatever layout was last saved.
    m_bookmarksDock->hide();

    qCInfo(log::ui) << "Main window constructed";
}

MainWindow::~MainWindow()
{
    m_updates->cancel();
    cancelSequenceImport();
    if (m_sequencePool) m_sequencePool->waitForDone();
    cancelRelink();
    m_folderImport->cancelAll();
    if (m_imagePool) m_imagePool->waitForDone();
    if (m_exportJob) { m_exportJob->cancel(); m_exportJob->wait(); }
    exitVideoFullScreen();
    saveApplicationLayout();
    if (m_probeThread) {
        m_probeThread->quit();
        m_probeThread->wait();
    }
    // Stop delivery, then let the worker finish its current clip and go.
    if (m_thumbnailWorker) m_thumbnailWorker->disconnect(this);
    if (m_thumbnailThread) {
        m_thumbnailThread->quit();
        m_thumbnailThread->wait();
    }
}

void MainWindow::buildModels()
{
    if (!m_settings) m_settings = std::make_unique<ApplicationSettings>();
    m_timeline = std::make_unique<timeline::TimelineModel>();
    m_playback = std::make_unique<playback::PlaybackController>(m_timeline.get());
    m_playback->setAudioScrubEnabled(m_settings->audioScrubEnabled());
    m_playback->setFrameStepAudioEnabled(m_settings->frameStepAudioEnabled());
    m_playback->setReverseStepSound(m_settings->reverseStepSound());
    m_playback->setHardwareDecodingEnabled(m_settings->hardwareDecodingEnabled());
    m_playback->setVolume(m_settings->volume());
    m_playback->setMuted(m_settings->muted());
    m_project  = std::make_unique<project::Project>();
    m_annotations = std::make_unique<annotation::AnnotationStore>();
    const QString brushDirectory = !m_settingsIniPath.isEmpty()
        ? QFileInfo(m_settingsIniPath).absoluteDir().filePath(QStringLiteral("brushes"))
        : QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("brushes"));
    m_brushLibrary = std::make_unique<annotation::BrushLibrary>(brushDirectory);
    m_brushLibrary->load();
    m_brushLibrary->registerAll();
    // The review index: beside the settings file for portable use and tests,
    // else in the user's application data.
    m_reviewLibrary = std::make_unique<review::ReviewLibrary>(
        !m_settingsIniPath.isEmpty()
            ? QFileInfo(m_settingsIniPath).absoluteDir().filePath(QStringLiteral("reviews.json"))
            : QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("reviews.json")));
    if (QString error; !m_reviewLibrary->load(&error))
        qCWarning(log::ui) << "Review library not read:" << error;
    m_probeThread = new QThread(this);
    m_probeWorker = new media::PlaylistProbeWorker;
    m_probeWorker->moveToThread(m_probeThread);
    connect(m_probeThread, &QThread::finished, m_probeWorker, &QObject::deleteLater);
    connect(m_probeWorker, &media::PlaylistProbeWorker::probeFinished, this,
        [this](QUuid id, const QString& path, quint64 token, const media::MediaMetadata& metadata,
               const QString& error, bool missing) {
            if (handleRelinkProbe(id, path, token, metadata, error, missing)) return;
            m_project->applyProbeResult(id, path, token, metadata, error, missing);
        });
    m_probeThread->start();
    m_folderImport = new PlaylistFolderImport(m_project.get(), m_probeWorker, this);
    m_thumbnailThread = new QThread(this);
    m_thumbnailThread->setObjectName(QStringLiteral("ThumbnailThread"));
    m_thumbnailWorker = new media::ThumbnailWorker;
    m_thumbnailWorker->moveToThread(m_thumbnailThread);
    connect(m_thumbnailThread, &QThread::finished, m_thumbnailWorker, &QObject::deleteLater);
    m_thumbnailThread->start(QThread::LowPriority);
    m_compare  = std::make_unique<playback::CompareSession>();
    m_apiServer = std::make_unique<api::ApiServer>(
        m_playback.get(), m_timeline.get(),
        [this](const QString& command, const QJsonObject& params) {
            return handleApiApplicationCommand(command, params);
        });

    // The registry is parented to the window, so its QActions live exactly as
    // long as the widgets that reference them.
    m_commands = new CommandRegistry(this);
    m_commands->applyShortcutOverrides(m_settings->shortcutOverrides());

    // Give the transport something to move against; see the note above.
    installPlaceholderTimeline();

    qCInfo(log::app) << "Session models created";
}

void MainWindow::buildWidgets()
{
    // --- Central column: viewer, timeline, transport ----------------------
    auto* central = new QWidget(this);
    auto* column = new QVBoxLayout(central);
    m_centralLayout = column;
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    m_viewer = new ViewerWidget(central);
    m_viewer->setPlaceholderText(tr("ATK PLAYER"));
    m_viewer->setPlaceholderSubtext(
        tr("No media loaded — video playback arrives in milestone M1"));
    column->addWidget(m_viewer, 1);

    m_compareHost = new QWidget(central);
    auto* compareLayout = new QVBoxLayout(m_compareHost);
    m_compareLayout = compareLayout;
    compareLayout->setContentsMargins(0, 0, 0, 0);
    compareLayout->setSpacing(0);
    m_compareBar = new CompareBar(m_commands, m_compareHost);
    m_compareBar->setProject(m_project.get());
    compareLayout->addWidget(m_compareBar);
    m_compareSplitter = new QSplitter(Qt::Horizontal, m_compareHost);
    m_compareSplitter->setChildrenCollapsible(false);
    m_viewerB = new ViewerWidget(m_compareSplitter);
    m_viewerB->setObjectName(QStringLiteral("CompareViewerB"));
    m_viewerB->setPlaceholderText(tr("B"));
    m_viewerB->setPlaceholderSubtext(tr("Loading comparison source..."));
    m_compareSplitter->addWidget(m_viewerB);
    compareLayout->addWidget(m_compareSplitter, 1);
    m_compareComposite = new ComparisonCompositeWidget(m_compareHost);
    if (platform::hasDisplayProfiles) {
        m_displayColor = new DisplayColor(m_settings->displayColorEnabled(), m_settings->defaultVideoCurve(), this);
        m_displayColor->watch(this);
        m_displayColor->watch(m_compareHost);
        m_displayColor->watch(m_compareSplitter);
        m_viewer->setDisplayColor(m_displayColor);
        m_viewerB->setDisplayColor(m_displayColor, true);
        m_compareComposite->setDisplayColor(m_displayColor);
    }
    m_compareComposite->hide();
    compareLayout->addWidget(m_compareComposite, 1);
    m_compareHost->hide();

    m_editReview = new EditReviewBar(m_playback.get(), m_settings.get(),
                                     m_commands->action(CommandId::ToggleFrameStepAudio), central);
    m_sequenceBar = new SequenceBar(m_commands->action(CommandId::PreviousFootageMarker),
                                    m_commands->action(CommandId::NextFootageMarker), central);
    column->addWidget(m_sequenceBar);
    column->addWidget(m_editReview);
    m_timelineWidget = new TimelineWidget(central);
    m_timelineWidget->setObjectName(QStringLiteral("TimelineWidget"));
    m_timelineWidget->setModel(m_timeline.get());
    m_frameNumberInput = new FrameNumberInput(central);
    m_frameNumberInput->setFrameCount(m_timeline->frameCount());
    m_frameNumberInput->setCurrentFrame(m_timeline->currentFrame());
    auto* timelineRow = new QHBoxLayout;
    timelineRow->setContentsMargins(0, 0, 0, 0);
    timelineRow->setSpacing(0);
    timelineRow->addWidget(m_frameNumberInput);
    timelineRow->addWidget(m_timelineWidget, 1);
    column->addLayout(timelineRow);

    // In and Out each mark the current frame on the timeline,
    // and playback keeps between the marks. Right-click either to clear them.
    auto makeMarkButton = [central](const QString& name, const QString& text, const QString& accessible) {
        auto* button = new QToolButton(central);
        button->setObjectName(name);
        button->setProperty("atkRole", QStringLiteral("markButton"));
        button->setFocusPolicy(Qt::NoFocus);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setText(text);
        button->setAccessibleName(accessible);
        button->setContextMenuPolicy(Qt::CustomContextMenu);
        return button;
    };
    m_setInButton = makeMarkButton(QStringLiteral("TimelineSetInButton"), tr("In"), tr("Set in point"));
    m_setOutButton = makeMarkButton(QStringLiteral("TimelineSetOutButton"), tr("Out"), tr("Set out point"));
    // Disabling the marks preserves their positions and the timeline zoom.
    m_inOutToggle = makeMarkButton(QStringLiteral("TimelineInOutToggle"), tr("Full"), tr("In and out points on"));
    m_inOutToggle->setCheckable(true);

    m_transport = new TransportControls(m_commands, central);
    m_transport->addRangeControls({m_setInButton, m_setOutButton, m_inOutToggle});
    m_transport->setVolumePercent(qRound(m_playback->volume() * 100));
    m_transport->setMuted(m_playback->isMuted());
    connect(m_transport, &TransportControls::volumeChanged, this,
            [this](int value) { setVolumePercent(value); });
    connect(m_transport, &TransportControls::playbackSpeedRequested, this,
            [this](double speed) { m_playback->setPlaybackSpeed(speed); });
    connect(m_transport, &TransportControls::zoomPercentRequested, this, &MainWindow::zoomViewerToPercent);
    column->addWidget(m_transport);

    // The player is one page; the Review Library, built when first shown, is
    // the other.
    m_playerPage = central;
    m_pages = new QStackedWidget(this);
    m_pages->setObjectName(QStringLiteral("MainPages"));
    m_pages->addWidget(central);
    setCentralWidget(m_pages);

    // --- Left dock: sources ----------------------------------------------
    m_sources = new SourcesPanel(this);
    m_sources->setProject(m_project.get());
    // Delivered on the GUI thread (queued); a clip removed meanwhile is ignored.
    connect(m_thumbnailWorker, &media::ThumbnailWorker::thumbnailReady, m_sources,
            [this](QUuid id, quint64, const QImage& image, const QString& error, bool) {
                if (const auto preview = m_previewThumbnailRequests.find(id); preview != m_previewThumbnailRequests.end()) {
                    if (!image.isNull() && m_libraryPage) m_libraryPage->setThumbnail(*preview, image);
                    m_previewThumbnailRequests.erase(preview);
                    return;
                }
                if (!error.isEmpty()) qCDebug(log::ui) << "No thumbnail for" << id << ":" << error;
                if (!image.isNull() && m_project->indexForId(id) >= 0) m_sources->setThumbnail(id, image);
            });
    connect(m_sources, &SourcesPanel::thumbnailWanted, this, &MainWindow::requestThumbnail);

    m_sourcesDock = new QDockWidget(tr("Playlist"), this);
    m_sourcesDock->setObjectName(QStringLiteral("SourcesDock"));
    m_sourcesDock->setWidget(m_sources);
    m_sourcesDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    m_sourcesDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    // The panel draws its own SOURCES heading, so the dock's title bar would be
    // a second one. A zero-height title widget removes it without losing the
    // dock -- an empty QWidget alone still claims its layout row.
    auto* emptyTitleBar = new QWidget(m_sourcesDock);
    emptyTitleBar->setFixedHeight(0);
    m_sourcesDock->setTitleBarWidget(emptyTitleBar);
    addDockWidget(Qt::LeftDockWidgetArea, m_sourcesDock);

    m_bookmarks = new BookmarkPanel(this);
    m_bookmarks->setModel(m_timeline.get());
    const auto scrollPanel = [](QWidget* panel) {
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setMinimumWidth(std::max(220, panel->minimumSizeHint().width())
                                + scroll->verticalScrollBar()->sizeHint().width());
        scroll->setMinimumHeight(120);
        scroll->setWidget(panel);
        return scroll;
    };
    m_bookmarksDock = new QDockWidget(tr("Bookmarks"), this);
    m_bookmarksDock->setObjectName(QStringLiteral("BookmarksDock"));
    m_bookmarksDock->setWidget(scrollPanel(m_bookmarks));
    m_bookmarksDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    m_bookmarksDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::RightDockWidgetArea, m_bookmarksDock);

    // --- Notes (right side, like SyncSketch) -------------------------------
    m_notesPanel = new NotesPanel(this);
    m_notesPanel->setReviewerName(m_settings->reviewerName());
    m_notesDock = new QDockWidget(tr("Notes"), this);
    m_notesDock->setObjectName(QStringLiteral("NotesDock"));
    m_notesDock->setWidget(scrollPanel(m_notesPanel));
    m_notesDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    m_notesDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::RightDockWidgetArea, m_notesDock);
    // Starts closed so the picture gets the room; F6 or the Notes button at
    // the top right opens it.
    m_notesDock->hide();

    // --- Review header: project › clip, status, export --------------------
    // A fixed toolbar row across the top, above the drawing tools, so it never
    // disturbs the central column that full screen and compare rearrange.
    m_reviewHeader = new ReviewHeaderBar(this);
    auto* headerBar = new QToolBar(tr("Review"), this);
    m_reviewHeaderToolbar = headerBar;
    headerBar->setObjectName(QStringLiteral("ReviewHeaderToolbar"));
    headerBar->setMovable(false);
    headerBar->setFloatable(false);
    headerBar->toggleViewAction()->setVisible(false);
    headerBar->addWidget(m_reviewHeader);
    addToolBar(Qt::TopToolBarArea, headerBar);
    addToolBarBreak(Qt::TopToolBarArea);
    connect(m_reviewHeader, &ReviewHeaderBar::libraryRequested, this, &MainWindow::showReviewLibrary);
    connect(m_reviewHeader, &ReviewHeaderBar::statusChosen, this, [this](project::ClipStatus status) {
        const int index = m_project->activeIndex();
        if (index >= 0) m_project->setClipStatus(m_project->entries().at(index).id, status);
    });
    connect(m_reviewHeader, &ReviewHeaderBar::showInFolderRequested, this, [this] {
        const int index = m_project->activeIndex();
        if (index < 0 || !m_project->entries().at(index).source) return;
        const QString path = m_project->entries().at(index).source->filePath();
        if (!platform::PlatformInfo::revealInFileManager(path))
            statusBar()->showMessage(tr("Could not open the folder %1")
                                         .arg(QDir::toNativeSeparators(QFileInfo(path).absolutePath())),
                                     4000);
    });
    connect(m_project.get(), &project::Project::entriesChanged, this, &MainWindow::refreshReviewHeader);
    connect(m_project.get(), &project::Project::entriesChanged, this, [this] {
        if (QAction* action = m_commands->action(CommandId::ExportReviewNotesBatch))
            action->setEnabled(!m_project->entries().isEmpty() && !notesPdfInProgress());
        if (QAction* action = m_commands->action(CommandId::CopyRetakeSheet))
            action->setEnabled(!m_project->entries().isEmpty());
    });
    connect(m_project.get(), &project::Project::activeIndexChanged, this, [this](int) { refreshReviewHeader(); });
    connect(m_project.get(), &project::Project::nameChanged, this, [this](const QString&) { refreshReviewHeader(); });
    connect(m_project.get(), &project::Project::clipStatusChanged, this, [this](const QUuid&) { refreshReviewHeader(); });
    refreshReviewHeader();

    // --- Drawing toolbar --------------------------------------------------
    // Shown only while Draw on Frame is on.
    m_annotationToolbar = new AnnotationToolbar(this);
    m_annotationToolbar->setBrushSets(m_brushLibrary->sets());
    m_annotationToolbar->setSettings(m_settings->annotationTool());
    addToolBar(Qt::TopToolBarArea, m_annotationToolbar);
    m_annotationToolbar->hide();
    m_viewer->setAnnotationTool(m_annotationToolbar->settings());
    // Floats over the central column, beside the picture, not in its layout;
    // the viewer itself never knows it is there.
    m_brushSizePill = new BrushSizePill(m_viewer->parentWidget());
    m_brushSizePill->hide();
    m_annotationToolbar->attachSizePill(m_brushSizePill);
    // Tracing paper and ghosts sit with the other view tools under the timeline.
    m_transport->addViewTools(m_annotationToolbar->viewTools());
    m_viewer->installEventFilter(this);
    m_annotationToolbar->installEventFilter(this);

    // --- Status bar -------------------------------------------------------
    m_statusInfo = new StatusInfoBar(this);
    m_statusInfo->setModel(m_timeline.get());
    statusBar()->addPermanentWidget(m_statusInfo, 1);
    m_viewerZoomStatus = new QLabel(tr("Fit"), this);
    m_viewerZoomStatus->setObjectName(QStringLiteral("ViewerZoomStatus"));
    m_viewerZoomStatus->setMinimumWidth(72);
    m_viewerZoomStatus->setAlignment(Qt::AlignCenter);
    m_viewerZoomStatus->setProperty("atkRole", "statusCaption");
    statusBar()->addPermanentWidget(m_viewerZoomStatus);
    statusBar()->setSizeGripEnabled(true);
    // The readout fills the bar, leaving QStatusBar no room to draw messages,
    // so they are shown in the readout. The Review Library hides the bar; it
    // shows it again while a message is up, so a save there still says so.
    connect(statusBar(), &QStatusBar::messageChanged, this, [this](const QString& message) {
        m_statusInfo->setMessage(message);
        if (isShowingReviewLibrary()) statusBar()->setVisible(!message.isEmpty());
    });
}

void MainWindow::buildMenus()
{
    // Adding every action to the window itself gives the shortcuts
    // window-wide scope, so they fire regardless of which widget has focus.
    addActions(m_commands->allActions());

    const commands::CommandCategory categories[] = {
        commands::CommandCategory::File,
        commands::CommandCategory::Edit,
        commands::CommandCategory::Playback,
        commands::CommandCategory::Audio,
        commands::CommandCategory::View,
        commands::CommandCategory::Help,
    };

    m_commands->action(CommandId::OpenMedia)->setIcon(icons::icon(QStringLiteral("folder-open")));
    m_commands->action(CommandId::Preferences)->setIcon(icons::icon(QStringLiteral("settings")));
    m_commands->action(CommandId::UserGuide)->setIcon(icons::icon(QStringLiteral("file-text")));
    m_commands->action(CommandId::AddBookmark)->setIcon(icons::icon(QStringLiteral("bookmark-plus")));
    m_commands->action(CommandId::TimelineZoomFit)->setIcon(icons::icon(QStringLiteral("move-horizontal")));
    m_commands->action(CommandId::ZoomFit)->setIcon(icons::icon(QStringLiteral("scan")));
    m_commands->action(CommandId::ZoomActualSize)->setIcon(icons::icon(QStringLiteral("zoom-in")));
    m_commands->action(CommandId::UndoAnnotation)->setIcon(icons::icon(QStringLiteral("undo-2")));
    m_commands->action(CommandId::RedoAnnotation)->setIcon(icons::icon(QStringLiteral("redo-2")));
    m_commands->action(CommandId::ClearFrameAnnotations)->setIcon(icons::icon(QStringLiteral("trash-2")));
    m_commands->action(CommandId::CopyAnnotations)->setIcon(icons::icon(QStringLiteral("copy")));
    m_commands->action(CommandId::CutAnnotations)->setIcon(icons::icon(QStringLiteral("scissors")));
    m_commands->action(CommandId::PasteAnnotations)->setIcon(icons::icon(QStringLiteral("clipboard-paste")));
    m_commands->action(CommandId::CopyAnnotations)
        ->setToolTip(tr("Copy the selected drawing, or everything on this frame"));
    m_commands->action(CommandId::CutAnnotations)
        ->setToolTip(tr("Cut the selected drawing, or everything on this frame"));
    m_commands->action(CommandId::PasteAnnotations)
        ->setToolTip(tr("Paste copied drawings, notes or a clipboard image onto this frame"));
    m_commands->action(CommandId::RenameFromRoster)->setIcon(icons::icon(QStringLiteral("text-cursor-input")));
    m_commands->action(CommandId::CopyRetakeSheet)->setIcon(icons::icon(QStringLiteral("copy")));
    m_commands->action(CommandId::CopyRetakeSheet)->setEnabled(!m_project->entries().isEmpty());
    m_commands->action(CommandId::SaveProject)->setIcon(icons::icon(QStringLiteral("save")));
    m_commands->action(CommandId::SaveProjectAs)->setIcon(icons::icon(QStringLiteral("save-all")));
    m_reviewHeader->setSaveActions(m_commands->action(CommandId::SaveProject),
                                   m_commands->action(CommandId::SaveProjectAs));
    m_reviewHeader->setRenameAction(m_commands->action(CommandId::RenameFromRoster));
    m_reviewHeader->setExportActions({m_commands->action(CommandId::ExportReview),
                                      m_commands->action(CommandId::ExportReviewNotes),
                                      m_commands->action(CommandId::ExportNotesVideo),
                                      m_commands->action(CommandId::ExportReviewNotesBatch),
                                      m_commands->action(CommandId::CopyRetakeSheet),
                                      m_commands->action(CommandId::ExportCurrentFrame)});
    // Undo, redo, clear, copy, cut and paste also sit on the drawing row, as
    // the same commands.
    m_annotationToolbar->addEditActions({m_commands->action(CommandId::UndoAnnotation),
                                         m_commands->action(CommandId::RedoAnnotation),
                                         m_commands->action(CommandId::ClearFrameAnnotations),
                                         m_commands->action(CommandId::CopyAnnotations),
                                         m_commands->action(CommandId::CutAnnotations),
                                         m_commands->action(CommandId::PasteAnnotations)});
    // Flip canvas, as a quick button on the drawing row too.
    m_annotationToolbar->addEditActions({m_commands->action(CommandId::FlipHorizontal)});

    for (const commands::CommandCategory category : categories) {
        QMenu* menu = menuBar()->addMenu(commands::categoryTitle(category));

        bool first = true;
        for (const commands::CommandDefinition& definition : commands::allCommands()) {
            if (definition.category != category) {
                continue;
            }
            if (!first && startsNewGroup(definition.id)) {
                menu->addSeparator();
            }
            if (QAction* action = m_commands->action(definition.id)) {
                menu->addAction(action);
                if (definition.id == CommandId::PlaylistPlayThrough) menu->addAction(m_transport->folderPassAction());
                if (definition.id == CommandId::PlaylistLoopAll) menu->addAction(m_transport->folderLoopAction());
            }
            first = false;
        }
        if (category == commands::CommandCategory::View) {
            buildVideoColorMenu(menu);
            if (m_displayColor) buildDisplayColorMenu(menu);
            for (auto* item : menu->actions())
                if (item->menu()) m_playerViewMenus.append(item->menu());
        }
    }

    // Reflect state that the window owns rather than the action.
    m_commands->action(CommandId::TogglePrecisionDither)->setChecked(m_viewer->precisionDither());
    if (QAction* sourcesAction = m_commands->action(CommandId::ToggleSourcesPanel)) {
        sourcesAction->setChecked(true);
    }
    if (QAction* fileAction = menuBar()->actions().value(0); fileAction && fileAction->menu()) {
        m_recentProjectsMenu = fileAction->menu()->addMenu(tr("Recent Projects"));
        refreshRecentProjectsMenu();
    }
    if (QAction* bookmarksAction = m_commands->action(CommandId::ToggleBookmarksPanel)) {
        bookmarksAction->setChecked(false);
    }
    if (QAction* snapAction = m_commands->action(CommandId::ToggleBookmarkSnap)) {
        snapAction->setChecked(m_settings->bookmarkSnapEnabled());
        m_timelineWidget->setBookmarkSnapEnabled(m_settings->bookmarkSnapEnabled());
    }
    if (QAction* showDrawings = m_commands->action(CommandId::ToggleAnnotationsVisible)) {
        showDrawings->setChecked(true);
    }
    m_tracingPaperLevel = m_settings->tracingPaperLevel();
    applyTracingPaper(m_settings->tracingPaper());
    applyGhostSettings(m_settings->ghostSettings());
    {
        auto* holdModes = new QActionGroup(this);
        holdModes->setExclusive(true);
        for (const CommandId id : {CommandId::HoldDrawingsAddToCurrent, CommandId::HoldDrawingsAddNew,
                                   CommandId::HoldDrawingsOff})
            if (QAction* action = m_commands->action(id)) holdModes->addAction(action);
        m_holdOnMode = m_settings->holdDrawingsOnMode();
        applyHoldMode(m_settings->holdDrawings(), false);
    }
    if (QAction* dragMarkers = m_commands->action(CommandId::ToggleDragMarkers)) {
        dragMarkers->setChecked(m_settings->dragMarkersEnabled());
        m_timelineWidget->setMarkerDragEnabled(m_settings->dragMarkersEnabled());
    }
    if (QAction* notesAction = m_commands->action(CommandId::ToggleNotesPanel)) {
        notesAction->setChecked(false);
        notesAction->setIcon(icons::icon(QStringLiteral("message-square")));
        // Top right of the menu bar, above where the panel opens.
        auto* notesButton = new QToolButton(menuBar());
        notesButton->setObjectName(QStringLiteral("NotesToggleButton"));
        notesButton->setDefaultAction(notesAction);
        notesButton->setText(tr("Notes"));
        notesButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        notesButton->setIconSize(QSize(theme::metrics::iconSmall, theme::metrics::iconSmall));
        notesButton->setFocusPolicy(Qt::NoFocus);
        notesButton->setProperty("atkRole", "iconButton");
        const auto refreshTip = [notesButton, notesAction] {
            notesButton->setText(tr("Notes"));
            const QString shortcut = notesAction->shortcut().toString(QKeySequence::NativeText);
            notesButton->setToolTip(shortcut.isEmpty() ? tr("Show or hide the notes panel")
                                                       : tr("Show or hide the notes panel (%1)").arg(shortcut));
        };
        connect(notesAction, &QAction::changed, notesButton, refreshTip);
        refreshTip();
        menuBar()->setCornerWidget(notesButton, Qt::TopRightCorner);
    }
    if (QAction* scrubAction = m_commands->action(CommandId::ToggleAudioScrub)) {
        scrubAction->setChecked(m_settings->audioScrubEnabled());
    }
    if (QAction* stepAction = m_commands->action(CommandId::ToggleFrameStepAudio)) {
        stepAction->setChecked(m_settings->frameStepAudioEnabled());
    }
    if (QAction* muteAction = m_commands->action(CommandId::ToggleMute)) {
        muteAction->setChecked(m_settings->muted());
    }
    if (QAction* videoFullScreen = m_commands->action(CommandId::ToggleVideoFullScreen)) {
        videoFullScreen->setEnabled(false);
    }
    for (auto id : {CommandId::ImportEdl, CommandId::AddFootageMarker, CommandId::AdjustFootageOffset,
                    CommandId::PreviousFootageMarker, CommandId::NextFootageMarker})
        m_commands->action(id)->setEnabled(false);
    updateComparisonToggle();
    m_commands->action(CommandId::CompareSideBySide)->setChecked(true);
    m_commands->action(CommandId::CompareSideBySide)->setEnabled(false);
    m_commands->action(CommandId::CompareStacked)->setEnabled(false);
    m_commands->action(CommandId::CompareWipe)->setEnabled(false);
    m_commands->action(CommandId::CompareBlend)->setEnabled(false);
    m_commands->action(CommandId::CompareDifference)->setEnabled(false);
    QAction* clearMarks = m_commands->action(CommandId::ClearRange);
    for (const auto& [button, id] : {std::pair{m_setInButton, CommandId::SetRangeIn},
                                     std::pair{m_setOutButton, CommandId::SetRangeOut}}) {
        QAction* action = m_commands->action(id);
        if (!action) continue;
        connect(button, &QToolButton::clicked, action, &QAction::trigger);
        connect(action, &QAction::changed, button, [this, button, action] {
            button->setEnabled(action->isEnabled());
            updateInOutToolTips();
        });
        button->setEnabled(action->isEnabled());
        if (!clearMarks) continue;
        connect(button, &QWidget::customContextMenuRequested, this, [button, clearMarks](const QPoint& at) {
            QMenu menu(button);
            menu.addAction(clearMarks);
            menu.exec(button->mapToGlobal(at));
        });
    }
    if (QAction* toggle = m_commands->action(CommandId::ToggleInOut)) {
        connect(m_inOutToggle, &QToolButton::clicked, toggle, &QAction::trigger);
        connect(toggle, &QAction::changed, this, &MainWindow::updateInOutToolTips);
        connect(m_inOutToggle, &QWidget::customContextMenuRequested, this, [this, clearMarks](const QPoint& at) {
            if (!clearMarks) return;
            QMenu menu(m_inOutToggle);
            menu.addAction(clearMarks);
            menu.exec(m_inOutToggle->mapToGlobal(at));
        });
    }
    syncInOutButtons();
}

void MainWindow::connectSignals()
{
    connect(m_commands, &CommandRegistry::commandTriggered,
            this, &MainWindow::onCommand);

    connect(m_viewer, &ViewerWidget::zoomChanged, this,
            [this](qreal percent, bool fitMode) {
        const QString value = tr("%1%").arg(qRound(percent));
        m_viewerZoomStatus->setText(fitMode ? tr("Fit %1").arg(value) : value);
        m_transport->setZoomText(fitMode ? tr("Fit") : value);
    });
    // Pane B zooms on its own in side-by-side and stacked comparison; the
    // readout follows it while it is the active pane.
    connect(m_viewerB, &ViewerWidget::zoomChanged, this, [this](qreal percent, bool fitMode) {
        if (activeViewer() != m_viewerB) return;
        const QString value = tr("%1%").arg(qRound(percent));
        m_viewerZoomStatus->setText(fitMode ? tr("Fit %1").arg(value) : value);
        m_transport->setZoomText(fitMode ? tr("Fit") : value);
    });
    connect(m_playback.get(), &playback::PlaybackController::playbackSpeedChanged, this, [this](double speed) {
        refreshPlaybackSpeed();
        statusBar()->showMessage(speed == 1.0 ? tr("Normal speed")
                                              : tr("Playback speed %2x (%1), without sound")
                                                    .arg(TransportControls::speedLabel(speed, m_timeline->frameRate()),
                                                         QLocale::c().toString(speed, 'g', 3)),
                                 2500);
    });
    refreshFootageCounter();
    connect(m_timeline.get(), &timeline::TimelineModel::frameRateChanged, this, [this] {
        m_viewer->discardPreparedFrame();
        refreshPlaybackSpeed();
        refreshFootageCounter();
    });
    connect(m_playback.get(), &playback::PlaybackController::mediaOpened, this, [this] { refreshPlaybackSpeed(); });
    connect(m_playback.get(), &playback::PlaybackController::mediaClosed, this, [this] { refreshPlaybackSpeed(); });
    connect(m_timeline.get(), &timeline::TimelineModel::frameCountChanged, this, [this] { refreshHoldSpans(); });
    refreshPlaybackSpeed();
    m_viewer->resetNavigationToFit();

    connect(m_playback.get(), &playback::PlaybackController::stateChanged,
            this, &MainWindow::onPlayerStateChanged);
    connect(m_playback.get(), &playback::PlaybackController::authoritativeNavigationStarted,
            m_timelineWidget, &TimelineWidget::followAuthoritativeFrame);
    connect(m_playback.get(), &playback::PlaybackController::authoritativeNavigationStarted,
            this, [this] { m_lastCutBack.invalidate(); });
    connectSequenceControls();
    connect(m_sources, &SourcesPanel::addMediaRequested, this, &MainWindow::addMediaDialog);
    connect(m_sources, &SourcesPanel::playFolderRequested, this, &MainWindow::playPlaylistFolder);
    connect(m_sources, &SourcesPanel::addFolderRequested, this, [this](bool recursive) {
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Add Folder to Playlist"), m_lastMediaDirectory);
        if (!folder.isEmpty()) addPlaylistFolders({folder}, recursive);
    });
    connect(m_folderImport, &PlaylistFolderImport::completed, this,
            [this](int added, int duplicates, int unreadable, bool wasEmpty) {
        if (added > 0) {
            showPlayer();
            if (wasEmpty && !m_project->playingSequence()) {
                m_project->setActiveIndex(-1);
                activatePlaylistIndex(0);
            }
            updateWindowTitle();
        }
        const auto message = !added && !duplicates && !unreadable
            ? tr("No supported media found in the folder.")
            : tr("Added %1 clips. Skipped %2 duplicates and %3 unreadable files.")
                  .arg(added).arg(duplicates).arg(unreadable);
        statusBar()->showMessage(message, 6000);
    });
    connect(m_sources, &SourcesPanel::removeRequested, this, &MainWindow::removeSelectedClips);
    connect(m_sources, &SourcesPanel::reorderRequested, m_project.get(), &project::Project::reorder);
    connect(m_sources, &SourcesPanel::arrangeRequested, this, &MainWindow::arrangePlaylist);
    connect(m_sources, &SourcesPanel::categoryRequested, this, [this](int index, const QString& category) {
        if (index < 0 || index >= m_project->entries().size()) return;
        if (m_project->setClipCategory(m_project->entries().at(index).id, category)) updateWindowTitle();
    });
    connect(m_sources, &SourcesPanel::relinkRequested, this, [this](int) { relinkSelectedMedia(); });
    connect(m_sources, &SourcesPanel::frameRateRequested, this, &MainWindow::changeSourceFrameRate);
    connect(m_sources, &SourcesPanel::sourceActivated, this,
            [this](int index) { openPlaylistSelection(index, false); });
    connect(m_sources, &SourcesPanel::sourcePlayRequested, this,
            [this](int index) { openPlaylistSelection(index, true); });

    // Decoded frames reach the viewer through the controller, so the viewer
    // never talks to the decoder and never decodes inside a paint event.
    connect(m_viewer, &ViewerWidget::framePreparationRequested, this, [this] {
        if (!canPreparePlayback()) return;
        const auto picture = m_playback->upcomingPicture();
        if (picture.frame.isValid()) m_viewer->prepareFrame(picture.frame, picture.deadline);
    });
    connect(m_playback.get(), &playback::PlaybackController::frameChanged,
            this, [this](const media::VideoFrame& frame) {
                if (m_playback->isPlaying()) {
                    const auto deadline = m_playback->frameDeadline();
                    m_viewer->setPlayback(true, deadline);
                    m_viewerB->setPlayback(true, deadline);
                    m_compareComposite->setPlayback(true, deadline);
                }
                syncDisplayInputs();
                m_viewer->setFrame(frame);
                if (m_project->playingSequence()) showSequenceFrame();
                if (!m_playback->isPlaying()) m_playback->setFramePreparationEnabled(canPreparePlayback());
                if (m_mediaInformationDialog)
                    m_mediaInformationDialog->setDecoder(frame.hardwareDecoder, frame.videoColor);
                if (frame.frameIndex != m_displayedFrameIndex
                    || frame.image.height() != m_displayedImageHeight) {
                    ++m_imagePasteContext;
                    m_displayedFrameIndex = frame.frameIndex;
                    m_displayedImageHeight = frame.image.height();
                    m_displayedFramePtsUs = frame.ptsUs;
                    refreshViewerAnnotations();
                    if (m_reviewOfflineId.isNull())
                        m_notesPanel->setCurrentFrame(frame.frameIndex,
                            timeline::timecode::fromFrame(frame.frameIndex, m_timeline->frameRate()),
                            !m_annotationSourceId.isNull());
                }
                if (isComparisonActive()) {
                    m_compareComposite->setFrameA(frame);
                    synchronizeComparison(frame);
                }
            });

    // --- Drawing on frames ------------------------------------------------
    connectImageTools();
    m_mediaCheckTimer = new QTimer(this);
    m_mediaCheckTimer->setInterval(750);
    connect(m_mediaCheckTimer, &QTimer::timeout, this, &MainWindow::checkOpenMovies);
    connect(m_viewer, &ViewerWidget::annotationItemDrawn, this,
            [this](qint64 frameIndex, const annotation::AnnotationItem& item) {
                if (m_annotationSourceId.isNull() || frameIndex < 0) return;
                frameIndex = newDrawingFrame(frameIndex);
                if (m_annotations->addItem(frameIndex, annotationMediaTimeUs(frameIndex), item) == 0)
                    statusBar()->showMessage(tr("This drawing could not be added (frame limit reached)."), 4000);
            });
    // One eraser swipe is one undo step.
    connect(m_viewer, &ViewerWidget::annotationEraseStarted, this,
            [this](qint64) { m_annotations->beginEditGroup(); });
    connect(m_viewer, &ViewerWidget::annotationEraseFinished, this,
            [this] { m_annotations->endEditGroup(); });
    connect(m_viewer, &ViewerWidget::annotationEraseRequested, this,
            [this](qint64 frameIndex, const QVector<QPointF>& centers, qreal radius, const QSizeF& imageSize) {
                if (frameIndex != m_displayedFrameIndex) return;
                // One swipe may reach holds from several different frames. Only
                // the items actually visible here can be erased at each origin.
                QMap<qint64, QSet<quint64>> targets;
                for (const auto& item : std::as_const(m_shown.frame.items))
                    if (m_layers.editable(item.author))
                        targets[m_shown.origins.value(item.author, frameIndex)].insert(item.id);
                for (auto it = targets.cbegin(); it != targets.cend(); ++it)
                    m_annotations->eraseDiscs(it.key(), centers, radius, imageSize,
                                              m_annotationToolbar->settings().eraserMode, it.value());
            });
    connect(m_viewer, &ViewerWidget::annotationItemChanged, this,
            [this](qint64 frameIndex, const annotation::AnnotationItem& item) {
                const auto source = frameIndex == m_displayedFrameIndex ? m_shown.originOf(item.id) : frameIndex;
                if (source >= 0) m_annotations->replaceItem(source, item);
            });
    connect(m_viewer, &ViewerWidget::annotationItemDeleteRequested, this,
            [this](qint64 frameIndex, quint64 id) {
                const auto source = frameIndex == m_displayedFrameIndex ? m_shown.originOf(id) : frameIndex;
                if (source >= 0) m_annotations->removeItem(source, id);
            });
    connect(m_annotationToolbar, &AnnotationToolbar::settingsChanged, this, &MainWindow::applyAnnotationTool);
    connect(m_annotationToolbar, &AnnotationToolbar::selectedColorRequested, m_viewer, &ViewerWidget::setSelectedColor);
    connect(m_viewer, &ViewerWidget::annotationSelectionChanged, this, [this] {
        const auto item = m_viewer->selectedColorItem();
        m_annotationToolbar->setSelectedColor(item ? item->color : QColor{});
    });
    connect(m_annotationToolbar, &AnnotationToolbar::importBrushesRequested, this, &MainWindow::importBrushSet);

    // Notes panel: writes go through the same store as drawings, so they
    // share undo, saving and export.
    connect(m_notesPanel, &NotesPanel::addNoteRequested, this, [this](qint64 frame, const QString& text) {
        if (m_annotationSourceId.isNull() || frame < 0) {
            m_notesPanel->keepDraft();
            return;
        }
        annotation::FrameNote note;
        note.text = text;
        note.author = m_notesPanel->reviewerName();
        note.createdMsUtc = QDateTime::currentMSecsSinceEpoch();
        if (m_annotations->addNote(frame, annotationMediaTimeUs(frame), note) == 0) {
            m_notesPanel->keepDraft();
            statusBar()->showMessage(tr("The note could not be added."), 4000);
        }
    });
    connect(m_notesPanel, &NotesPanel::updateNoteRequested, this,
            [this](qint64 frame, const annotation::FrameNote& note) { m_annotations->updateNote(frame, note); });
    connect(m_notesPanel, &NotesPanel::changeAuthorRequested, this,
            [this](const annotation::FrameNote& note) { changeNoteAuthors(note.author, &note); });
    connect(m_notesPanel, &NotesPanel::changeAuthorsRequested, this,
            [this](const QString& name) { changeNoteAuthors(name); });
    connect(m_notesPanel, &NotesPanel::deleteNoteRequested, this,
            [this](qint64 frame, quint64 id) { m_annotations->removeNote(frame, id); });
    connect(m_notesPanel, &NotesPanel::copyNoteRequested, this, &MainWindow::copyNote);
    connect(m_notesPanel, &NotesPanel::draftMenuRequested, this, &MainWindow::populateDraftMenu);
    connect(m_timelineWidget, &TimelineWidget::annotatedFrameDropped, this, &MainWindow::moveAnnotatedFrame);
    connect(m_timelineWidget, &TimelineWidget::annotatedFramesDropped, this, &MainWindow::moveAnnotatedFrames);
    connect(m_notesPanel, &NotesPanel::noteActivated, this, [this](qint64 frame) {
        if (!m_reviewOfflineId.isNull()) previewOfflineFrame(frame);
        else if (frame != m_displayedFrameIndex) m_playback->seekFrame(frame);
    });
    connect(m_notesPanel, &NotesPanel::reviewerNameChanged, this,
            [this](const QString& name) { m_settings->setReviewerName(name); });
    connect(m_notesPanel, &NotesPanel::exportPdfRequested, this, &MainWindow::exportReviewNotes);
    connect(m_notesPanel, &NotesPanel::retakeSheetRequested, this, &MainWindow::copyRetakeSheet);
    connect(m_notesPanel, &NotesPanel::exportVideoRequested, this, [this] { exportReview(true); });
    connect(m_notesDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (QAction* action = m_commands->action(CommandId::ToggleNotesPanel)) {
            QSignalBlocker blocker(action);
            action->setChecked(visible);
        }
    });
    connectReviewLayers();
    connect(m_annotationToolbar, &AnnotationToolbar::removeBrushSetRequested, this, &MainWindow::removeBrushSet);
    connect(m_annotationToolbar, &AnnotationToolbar::tracingPaperRequested, this, &MainWindow::applyTracingPaper);
    connect(m_annotationToolbar, &AnnotationToolbar::ghostSettingsRequested, this, &MainWindow::applyGhostSettings);
    connect(m_annotations.get(), &annotation::AnnotationStore::annotationsEdited, this, [this] {
        ++m_imagePasteContext;
        if (!m_annotationSourceId.isNull())
            m_project->setAnnotations(m_annotationSourceId, m_annotations->annotations());
        refreshAnnotationView();
    });
    connect(m_annotations.get(), &annotation::AnnotationStore::annotationsReset, this, &MainWindow::refreshAnnotationView);
    connect(m_annotations.get(), &annotation::AnnotationStore::historyChanged, this,
            &MainWindow::updateAnnotationActions);
    // Rebind whenever the active source or the playlist changes. Binding is a
    // no-op when the store already holds that source's data, so undo history
    // survives unrelated playlist updates such as probe results.
    connect(m_project.get(), &project::Project::activeIndexChanged, this,
            [this](int index) {
                if (index >= 0) m_reviewOfflineId = {};
                bindAnnotationsToActiveSource();
                refreshReviewSources();
            });
    connect(m_project.get(), &project::Project::entriesChanged, this,
            &MainWindow::bindAnnotationsToActiveSource);
    updateAnnotationActions();

    connect(m_viewer, &ViewerWidget::activated, this,
            [this] { if (isComparisonActive()) m_compare->setActivePane(playback::ComparePane::A); });
    connect(m_viewerB, &ViewerWidget::activated, this,
            [this] { if (isComparisonActive()) m_compare->setActivePane(playback::ComparePane::B); });
    // Reuse the transport's end-of-clip policy and the video-only host's
    // transform/shortcut handling, including when the surface is reparented.
    auto connectViewerControls = [this]<typename Surface>(Surface* surface) {
        const auto trigger = [this](CommandId id) {
            if (!m_playback->hasMedia() || m_viewer->state() != ViewerWidget::State::Loaded
                || m_viewer->annotateMode() || m_viewer->isScrubbing()) return;
            if (auto* action = m_commands->action(id); action && action->isEnabled()) action->trigger();
        };
        auto* volume = surface->volumeControl();
        connect(m_commands->action(CommandId::ToggleMute), &QAction::toggled,
                volume, [volume] { volume->setNotice({}); });
        connect(volume, &ViewerVolume::stepsRequested, this, [this, volume](int steps) {
            if (m_playback->hasMedia())
                setVolumePercent(qRound(m_playback->volume() * 100) + steps * 5, volume);
        });
        connect(surface, &Surface::playPauseRequested, this, [trigger] { trigger(CommandId::PlayPause); });
        connect(surface, &Surface::videoFullScreenRequested, this, [this, trigger](QPoint position) {
            // Only this synchronous action has a click location. A later
            // shortcut must follow the picture, not a previous mouse event.
            QScopedValueRollback<std::optional<QPoint>> click(m_videoFullScreenClick, position);
            trigger(CommandId::ToggleVideoFullScreen);
        });
    };
    connectViewerControls(m_viewer);
    connectViewerControls(m_viewerB);
    connectViewerControls(m_compareComposite);
    connectFootageMarkers();
    connect(m_compareComposite, &ComparisonCompositeWidget::zoomChanged, this,
            [this](qreal percent, bool fit) {
                m_viewerZoomStatus->setText(fit ? tr("Fit %1%").arg(qRound(percent)) : tr("%1%").arg(qRound(percent)));
                m_transport->setZoomText(fit ? tr("Fit") : tr("%1%").arg(qRound(percent)));
            });
    connect(m_compareBar, &CompareBar::sourceASelected, this, &MainWindow::selectComparisonSourceA);
    connect(m_compareBar, &CompareBar::sourceBSelected, this, &MainWindow::selectComparisonSourceB);
    connect(m_compareBar, &CompareBar::audioModeSelected, this, &MainWindow::applyComparisonAudioMode);
    connect(m_compareBar, &CompareBar::viewModeSelected, m_compare.get(), &playback::CompareSession::setLayout);
    connect(m_compareBar, &CompareBar::sourceBOffsetFramesChanged, this, &MainWindow::setSourceBOffsetFrames);
    connect(m_compareBar, &CompareBar::externalAudioOffsetFramesChanged, this, &MainWindow::setExternalAudioOffsetFrames);
    connect(m_compareBar, &CompareBar::wipePositionChanged, m_compare.get(), &playback::CompareSession::setWipePosition);
    connect(m_compareBar, &CompareBar::blendAmountChanged, m_compare.get(), &playback::CompareSession::setBlendAmount);
    connect(m_compareComposite, &ComparisonCompositeWidget::wipePositionChanged, m_compare.get(), &playback::CompareSession::setWipePosition);
    connect(m_compare.get(), &playback::CompareSession::wipePositionChanged, m_compareComposite, &ComparisonCompositeWidget::setWipePosition);
    connect(m_compare.get(), &playback::CompareSession::blendAmountChanged, m_compareComposite, &ComparisonCompositeWidget::setBlendAmount);
    connect(m_compare.get(), &playback::CompareSession::layoutChanged,
            this, &MainWindow::setComparisonLayout);
    connect(m_compare.get(), &playback::CompareSession::activePaneChanged, this,
            [this](playback::ComparePane pane) {
                m_viewer->setStyleSheet(pane == playback::ComparePane::A
                    ? QStringLiteral("border: 2px solid %1;").arg(theme::accent().name()) : QString());
                m_viewerB->setStyleSheet(pane == playback::ComparePane::B
                    ? QStringLiteral("border: 2px solid %1;").arg(theme::accent().name()) : QString());
            });
    // Appending clips, probe results and relinks need not change playback
    // state. Keep the menu in sync even before comparison has been entered.
    connect(m_project.get(), &project::Project::entriesChanged, this, &MainWindow::updateTransportEnabled);
    connect(m_project.get(), &project::Project::activeIndexChanged, this, &MainWindow::updateComparisonToggle);
    connect(m_project.get(), &project::Project::entriesChanged, this, [this] {
        m_comparisonChoices.removeIf([this](auto it) {
            return !sourceUsableForComparison(m_project->indexForId(it.key()))
                || !sourceUsableForComparison(m_project->indexForId(it.value().b));
        });
        if (!isComparisonActive()) return;
        const int a = m_project->indexForId(m_compare->sourceAId());
        const int b = m_project->indexForId(m_compare->sourceBId());
        if (!sourceUsableForComparison(a) || !sourceUsableForComparison(b)) {
            m_compare->setExternalAudioPath({});
            if (m_compare->audioMode() != playback::CompareAudioMode::EditMix)
                applyComparisonAudioMode(playback::CompareAudioMode::SourceA);
        }
        if (!sourceUsableForComparison(a)) {
            const int replacementA = m_project->activeIndex();
            const int replacementB = defaultComparisonBIndex(replacementA);
            if (!sourceUsableForComparison(replacementA) || replacementB < 0) exitComparison();
            else if (m_compare->setSources(m_project->entries().at(replacementA).id,
                                           m_project->entries().at(replacementB).id)) {
                activatePlaylistIndex(replacementA);
                openComparisonSourceB();
            } else exitComparison();
        } else if (!sourceUsableForComparison(b)) {
            const int replacementB = defaultComparisonBIndex(a);
            if (replacementB < 0) exitComparison();
            else if (m_compare->setSources(m_compare->sourceAId(),
                                           m_project->entries().at(replacementB).id)) {
                openComparisonSourceB();
            } else exitComparison();
        }
        if (isComparisonActive()
            && m_compare->audioMode() == playback::CompareAudioMode::SourceB)
            applyComparisonAudioMode(playback::CompareAudioMode::SourceB);
        refreshComparisonUi();
    });

    connect(m_playback.get(), &playback::PlaybackController::mediaOpened,
            this, &MainWindow::onMediaOpened);
    connect(m_editReview, &EditReviewBar::reviewStarting, this, [this] {
        if (!isComparisonActive()) return;
        m_compare->setAudioMode(playback::CompareAudioMode::EditMix);
        if (m_playback->hasComparisonAudioOverride()) {
            m_playback->clearComparisonAudioSource();
            m_playback->clearComparisonWaveformSource(m_compare->generation());
        }
    });
    connect(m_editReview, &EditReviewBar::controlsChanged, this, [this] {
        if (m_cinemaMode) m_editReview->hide();
        if (isComparisonActive()) {
            if (!m_editReview->enabled() && m_compare->audioMode() == playback::CompareAudioMode::EditMix)
                m_compare->setAudioMode(playback::CompareAudioMode::SourceA);
            matchComparisonEdit();
            refreshComparisonUi();
        }
        auto* toggle = m_commands->action(CommandId::ToggleEditReview);
        const QSignalBlocker blocker(toggle);
        toggle->setChecked(m_editReview->enabled());
        updateTransportEnabled();
        refreshFootageCounter();
    });
    connect(m_playback.get(), &playback::PlaybackController::editReviewChanged, this, [this] {
        refreshSequenceAudio();
        m_timelineWidget->setEditPath(m_playback->editPath());
        updateInOutToolTips();
        if (m_playback->editOnly()) m_timelineWidget->setEditPosition(m_playback->editPosition());
    });
    connect(m_playback.get(), &playback::PlaybackController::frameChanged, this, [this] {
        if (m_playback->editOnly()) m_timelineWidget->setEditPosition(m_playback->editPosition());
    });

    // The waveform lives in the controller and is repainted in place; only a
    // repaint request crosses to the widget, never a copy of the peaks.
    connect(m_playback.get(), &playback::PlaybackController::waveformChanged,
            this, [this] { m_timelineWidget->refreshWaveform(); });
    connect(m_playback.get(), &playback::PlaybackController::waveformSourceChanged,
            m_timelineWidget, [this](qint64 offsetUs, quint64) {
                m_timelineWidget->setWaveformTimeOffsetUs(offsetUs);
            });

    // A quiet, self-clearing note rather than a progress bar: analysis is
    // usually over in seconds and the player should not grow a widget for it.
    connect(m_playback.get(), &playback::PlaybackController::waveformAnalysingChanged,
            this, [this](bool analysing) {
                if (analysing) {
                    statusBar()->showMessage(tr("Analyzing audio..."));
                } else {
                    statusBar()->clearMessage();
                }
            });

    connect(m_playback.get(), &playback::PlaybackController::errorOccurred,
            this, &MainWindow::onMediaError);

    connect(m_playback.get(), &playback::PlaybackController::mediaClosed,
            this, [this] {
                m_mediaCheckTimer->stop();
                m_playAfterSourceOpen = false;
                exitVideoFullScreen();
                m_viewer->setEmpty();
                m_viewer->setSourceAspectRatio(0.0);
                m_sources->clearCurrentMedia();
                m_statusInfo->clearMediaInfo();
                installPlaceholderTimeline();
                updateTransportEnabled();
                updateWindowTitle();
                refreshMediaInformation();
            });

    connect(m_playback.get(), &playback::PlaybackController::loopEnabledChanged,
            this, [this](bool enabled) {
                // Loop switched on the player itself (the API): follow it.
                if (enabled && m_playlistMode != PlaylistMode::LoopClip) setPlaylistMode(PlaylistMode::LoopClip);
                else if (!enabled && m_playlistMode == PlaylistMode::LoopClip)
                    setPlaylistMode(m_stopAfterEachClip ? PlaylistMode::StopAfterClip : PlaylistMode::PlayThrough);
            });
    {
        auto* modes = new QActionGroup(this);
        modes->setExclusive(true);
        for (const CommandId id : {CommandId::PlaylistPlayThrough, CommandId::PlaylistStopAfterClip,
                                   CommandId::PlaylistLoopClip, CommandId::PlaylistLoopAll})
            if (QAction* action = m_commands->action(id)) modes->addAction(action);
        modes->addAction(m_transport->folderPassAction());
        modes->addAction(m_transport->folderLoopAction());
        connect(m_transport, &TransportControls::clearFolderRequested, this, &MainWindow::clearFolderPlayback);
        connect(m_transport->folderPassAction(), &QAction::triggered, this, [this] {
            if (!m_sources->playbackFolder().isEmpty()) applyPlaylistMode(PlaylistMode::PlayThrough, false);
        });
        connect(m_transport->folderLoopAction(), &QAction::triggered, this, [this] {
            if (!m_sources->playbackFolder().isEmpty()) applyPlaylistMode(PlaylistMode::LoopPlaylist, false);
        });
        m_stopAfterEachClip = m_settings->stopAfterEachClip();
        m_loopWholePlaylist = m_settings->loopWholePlaylist();
        // Loop itself starts off each session, as it always has.
        setPlaylistMode(m_stopAfterEachClip ? PlaylistMode::StopAfterClip : PlaylistMode::PlayThrough);
    }

    // Scrubbing the timeline goes through the controller, not straight into the
    // model, so a drag behaves exactly like an API seek.
    connect(m_timelineWidget, &TimelineWidget::scrubStarted,
            m_playback.get(), &playback::PlaybackController::beginScrub);
    connect(m_timelineWidget, &TimelineWidget::scrubPreviewRequested,
            m_playback.get(), &playback::PlaybackController::scrubToFrame);
    connect(m_timelineWidget, &TimelineWidget::scrubFinished,
            m_playback.get(), &playback::PlaybackController::endScrub);
    // Drawings keep up with a drag at half resolution, full detail on release.
    connect(m_timelineWidget, &TimelineWidget::scrubStarted, m_viewer, [this] { m_viewer->setScrubbing(true); });
    connect(m_timelineWidget, &TimelineWidget::scrubFinished, m_viewer, [this] { m_viewer->setScrubbing(false); });
    connect(m_frameNumberInput, &FrameNumberInput::seekFrameRequested,
            m_playback.get(), &playback::PlaybackController::seekFrame);
    connect(m_timeline.get(), &timeline::TimelineModel::currentFrameChanged,
            m_frameNumberInput, &FrameNumberInput::setCurrentFrame);

    connect(m_timelineWidget, &TimelineWidget::bookmarkSelected,
            m_bookmarks, &BookmarkPanel::selectBookmark);
    connect(m_timelineWidget, &TimelineWidget::bookmarkActivated,
            this, &MainWindow::activateBookmark);
    connect(m_bookmarks, &BookmarkPanel::bookmarkActivated,
            this, &MainWindow::activateBookmark);
    connect(m_bookmarks, &BookmarkPanel::bookmarkSelected,
            m_timelineWidget, &TimelineWidget::setSelectedBookmark);
    connect(m_bookmarks, &BookmarkPanel::addPointRequested, this, [this] {
        if (QAction* action = m_commands->action(CommandId::AddBookmark)) action->trigger();
    });
    connect(m_bookmarks, &BookmarkPanel::addRangeRequested, this,
            [this](qint64 start, qint64 end) {
                timeline::Bookmark bookmark;
                bookmark.type = timeline::BookmarkType::Range;
                bookmark.frame = start;
                bookmark.endFrame = end;
                const quint64 id = m_timeline->addBookmark(bookmark);
                m_bookmarks->selectBookmark(id);
                statusBar()->showMessage(tr("Range bookmark added: %1–%2")
                    .arg(start + 1).arg(end + 1), 2000);
            });

    connect(m_project.get(), &project::Project::modifiedChanged,
            this, [this](bool) { updateWindowTitle(); });
    connect(m_project.get(), &project::Project::activeIndexChanged,
            this, [this](int) {
                if (m_mediaInformationDialog) m_mediaInformationDialog->clearMediaInformation();
            });
    connect(m_timeline.get(), &timeline::TimelineModel::bookmarksChanged, this, [this] {
        if (m_restoringSourceState) return;
        if (m_project->playingSequence() && m_playback->metadata().isReviewSequence) {
            m_project->sequence()->bookmarks = m_timeline->bookmarks();
            m_project->markSequenceModified();
            return;
        }
        if (m_project->activeIndex() < 0) return;
        m_project->mutableEntries()[m_project->activeIndex()].bookmarks = m_timeline->bookmarks();
        m_project->setModified(true);
    });
    // Each clip keeps its own in/out marks.
    connect(m_timeline.get(), &timeline::TimelineModel::playbackRangeChanged, this,
            [this](const timeline::PlaybackRange& range) {
                m_viewer->discardPreparedFrame();
                syncInOutButtons();
                if (!m_restoringSourceState && isComparisonActive())
                    synchronizeComparison(m_playback->currentVideoFrame());
                if (m_project->playingSequence() && !m_restoringSourceState && m_playback->metadata().isReviewSequence) {
                    m_project->sequence()->range = range;
                    m_project->setModified(true);
                    return;
                }
                if (m_restoringSourceState || m_project->activeIndex() < 0) return;
                m_project->mutableEntries()[m_project->activeIndex()].playbackRange = range;
                m_project->setModified(true);
            });
    connect(m_timeline.get(), &timeline::TimelineModel::frameCountChanged, this, &MainWindow::syncInOutButtons);

    // The frame count only becomes final once media is open, and the transport
    // depends on whether there is an extent at all.
    connect(m_timeline.get(), &timeline::TimelineModel::frameCountChanged,
            this, [this](qint64 count) {
                updateTransportEnabled();
                m_frameNumberInput->setFrameCount(count);
                refreshMediaInformation();
            });

    connect(m_sourcesDock, &QDockWidget::visibilityChanged,
            this, [this](bool visible) {
                if (QAction* action = m_commands->action(CommandId::ToggleSourcesPanel)) {
                    QSignalBlocker blocker(action);
                    action->setChecked(visible);
                }
            });
    connect(m_bookmarksDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (QAction* action = m_commands->action(CommandId::ToggleBookmarksPanel)) {
            QSignalBlocker blocker(action);
            action->setChecked(visible);
        }
    });
}

void MainWindow::onCommand(CommandId id, bool checked)
{
    if (isShowingReviewLibrary() && !CommandRegistry::availableInLibrary(id)) return;
    switch (id) {
    // --- Transport: fully wired ------------------------------------------
    case CommandId::PlayPause:
        // Stop After Each Clip keeps the displayed source. At the end of
        // its range, PlaybackController::play() restarts at the in point.
        if (m_playlistMode != PlaylistMode::StopAfterClip && !isComparisonActive()
            && !m_playback->isPlaying() && !m_playback->isLoopEnabled()
            && m_project->activeIndex() >= 0
            && m_playback->currentFrame() == m_timeline->effectiveEndFrame()) {
            const int next = nextUsablePlaylistIndex(m_playlistMode == PlaylistMode::LoopPlaylist);
            if (next >= 0 && next != m_project->activeIndex()) {
                activatePlaylistIndex(next, true);
                return;
            }
        }
        m_playback->togglePlayPause();
        return;
    case CommandId::Stop:
        m_playAfterSourceOpen = false;
        m_playback->stop();
        return;
    case CommandId::PreviousFrame:
        m_playback->stepBackward();
        return;
    case CommandId::NextFrame:
        m_playback->stepForward();
        return;
    case CommandId::StepBackFiveFrames:
    case CommandId::StepForwardFiveFrames:
        m_playback->stepByFrames(id == CommandId::StepBackFiveFrames ? -5 : 5);
        return;
    case CommandId::FirstFrame:
        m_playback->goToStart();
        return;
    case CommandId::LastFrame:
        m_playback->goToEnd();
        return;
    case CommandId::ToggleLoop:
        if (!m_sources->playbackFolder().isEmpty()) {
            applyPlaylistMode(checked ? PlaylistMode::LoopPlaylist : PlaylistMode::PlayThrough, false);
            return;
        }
        if (checked) setPlaylistMode(m_loopWholePlaylist ? PlaylistMode::LoopPlaylist : PlaylistMode::LoopClip);
        else setPlaylistMode(m_stopAfterEachClip ? PlaylistMode::StopAfterClip : PlaylistMode::PlayThrough);
        return;
    case CommandId::PlaylistPlayThrough:
        setPlaylistMode(PlaylistMode::PlayThrough); return;
    case CommandId::PlaylistStopAfterClip:
        setPlaylistMode(PlaylistMode::StopAfterClip); return;
    case CommandId::PlaylistLoopClip:
        setPlaylistMode(PlaylistMode::LoopClip); return;
    case CommandId::PlaylistLoopAll:
        setPlaylistMode(PlaylistMode::LoopPlaylist); return;
    case CommandId::SkipBack10Seconds:
        m_playback->skipBySeconds(-10); return;
    case CommandId::SkipForward10Seconds:
        m_playback->skipBySeconds(10); return;
    case CommandId::DecreasePlaybackSpeed:
        m_playback->decreasePlaybackSpeed(); return;
    case CommandId::IncreasePlaybackSpeed:
        m_playback->increasePlaybackSpeed(); return;
    case CommandId::ResetPlaybackSpeed:
        m_playback->setPlaybackSpeed(1.0); return;
    case CommandId::PreviousPlaylistItem:
        if (m_project->playingSequence()) {
            navigateBoundary(false);
            return;
        }
        activatePlaylistIndex(m_sources->playbackFolder().isEmpty() ? m_project->activeIndex() - 1
                                                                    : nextUsablePlaylistIndex(false, -1),
                              m_playback->isPlaying());
        return;
    case CommandId::NextPlaylistItem:
        if (m_project->playingSequence()) {
            navigateBoundary(true);
            return;
        }
        activatePlaylistIndex(m_sources->playbackFolder().isEmpty() ? m_project->activeIndex() + 1
                                                                    : nextUsablePlaylistIndex(),
                              m_playback->isPlaying());
        return;
    case CommandId::RemovePlaylistItem:
        removeSelectedClips(); return;
    case CommandId::MovePlaylistItemUp:
        m_sources->moveSelected(-1); return;
    case CommandId::MovePlaylistItemDown:
        m_sources->moveSelected(1); return;
    case CommandId::RelinkMedia:
        relinkSelectedMedia(); return;

    // --- Range and bookmarks: fully wired ---------------------------------
    case CommandId::SetRangeIn:
        m_timeline->setRangeInAtCurrentFrame();
        statusBar()->showMessage(tr("In point set at frame %1").arg(m_timeline->currentFrame() + 1), 2000);
        return;
    case CommandId::SetRangeOut:
        m_timeline->setRangeOutAtCurrentFrame();
        statusBar()->showMessage(tr("Out point set at frame %1").arg(m_timeline->currentFrame() + 1), 2000);
        return;
    case CommandId::ClearRange:
        m_timeline->clearPlaybackRange();
        statusBar()->showMessage(tr("In and out points cleared"), 2000);
        return;
    case CommandId::ToggleInOut:
        m_timeline->setPlaybackMarksEnabled(checked);
        syncInOutButtons();
        if (m_timeline->hasPlaybackMarks())
            statusBar()->showMessage(tr("In and out points on (frames %1 to %2)")
                                         .arg(m_timeline->playbackRange().startFrame + 1)
                                         .arg(m_timeline->playbackRange().endFrame + 1), 3000);
        else if (m_timeline->hasKeptMarks())
            statusBar()->showMessage(tr("In and out points off"), 3000);
        else
            statusBar()->showMessage(tr("Set the in and out points with the In and Out buttons first."), 3000);
        return;
    case CommandId::AddBookmark: {
        timeline::Bookmark bookmark;
        bookmark.frame = m_timeline->currentFrame();
        bookmark.endFrame = bookmark.frame;
        const quint64 bookmarkId = m_timeline->addBookmark(bookmark);
        m_bookmarks->selectBookmark(bookmarkId);
        statusBar()->showMessage(tr("Bookmark added at frame %1").arg(bookmark.frame + 1), 2000);
        return;
    }
    case CommandId::AddRangeBookmark: {
        showReviewDock(m_bookmarksDock);
        m_bookmarks->useCurrentReviewRange();
        statusBar()->showMessage(tr("Enter or confirm range bounds in the Bookmarks panel"), 2000);
        return;
    }
    case CommandId::NextBookmark: {
        if (const timeline::Bookmark* bookmark = m_timeline->nextBookmark(m_timeline->currentFrame()))
            activateBookmark(bookmark->id);
        return;
    }
    case CommandId::PreviousBookmark: {
        if (const timeline::Bookmark* bookmark = m_timeline->previousBookmark(m_timeline->currentFrame()))
            activateBookmark(bookmark->id);
        return;
    }
    case CommandId::DeleteBookmark: {
        const quint64 selected = m_bookmarks->selectedBookmarkId();
        if (selected) m_timeline->removeBookmark(selected);
        else m_timeline->removeBookmarkAt(m_timeline->currentFrame());
        return;
    }
    case CommandId::ToggleBookmarkSnap:
        m_timelineWidget->setBookmarkSnapEnabled(checked);
        m_settings->setBookmarkSnapEnabled(checked);
        return;

    // --- Drawing ------------------------------------------------------------
    case CommandId::ToggleAnnotateMode:
        setAnnotateMode(checked);
        return;
    case CommandId::UndoAnnotation:
        m_annotations->undo();
        return;
    case CommandId::RedoAnnotation:
        m_annotations->redo();
        return;
    case CommandId::ClearFrameAnnotations:
        if (m_displayedFrameIndex >= 0) {
            auto shown = m_shown.frame;
            shown.notes.clear();
            removeShownContent(shown);
        }
        return;
    case CommandId::CopyAnnotations:
    case CommandId::CutAnnotations:
        copyAnnotations(id == CommandId::CutAnnotations);
        return;
    case CommandId::PasteAnnotations:
        pasteAnnotations();
        return;
    case CommandId::IncreaseBrushSize:
    case CommandId::DecreaseBrushSize: {
        auto settings = m_annotationToolbar->settings();
        settings.setActiveSizePixels(annotation::stepBrushSize(settings.activeSizePixels(),
                                                               id == CommandId::IncreaseBrushSize ? 1 : -1));
        m_annotationToolbar->setSettings(settings);
        applyAnnotationTool(settings);
        statusBar()->showMessage(settings.tool == annotation::AnnotationTool::Eraser
                                     ? tr("Eraser size %1 px").arg(settings.eraserSizePixels)
                                     : tr("Brush size %1 px").arg(settings.sizePixels), 1500);
        return;
    }
    case CommandId::ToggleNotesPanel:
        if (checked) showReviewDock(m_notesDock);
        else m_notesDock->hide();
        return;
    case CommandId::ToggleAnnotationsVisible:
        m_viewer->setAnnotationsVisible(checked);
        return;
    case CommandId::ToggleTracingPaper:
        applyTracingPaper(checked ? m_tracingPaperLevel : 0);
        statusBar()->showMessage(checked ? tr("Tracing paper %1%").arg(m_tracingPaperLevel) : tr("Tracing paper off"), 1500);
        return;
    case CommandId::ToggleGhosting: {
        auto ghost = m_ghostSettings;
        ghost.enabled = checked;
        applyGhostSettings(ghost);
        statusBar()->showMessage(checked ? tr("Ghosting %1 frames back, %2 forward").arg(ghost.before).arg(ghost.after)
                                         : tr("Ghosting off"), 1500);
        return;
    }
    case CommandId::ToggleHoldDrawings:
        applyHoldMode(checked ? m_holdOnMode : annotation::HoldMode::Off);
        return;
    case CommandId::HoldDrawingsAddToCurrent:
        applyHoldMode(annotation::HoldMode::AddToCurrent);
        return;
    case CommandId::HoldDrawingsAddNew:
        applyHoldMode(annotation::HoldMode::AddNew);
        return;
    case CommandId::HoldDrawingsOff:
        applyHoldMode(annotation::HoldMode::Off);
        return;
    case CommandId::ToggleDragMarkers:
        m_timelineWidget->setMarkerDragEnabled(checked);
        m_settings->setDragMarkersEnabled(checked);
        statusBar()->showMessage(checked ? tr("Drag markers on: drag a marker under the timeline to move that "
                                              "frame's notes and drawings; hold Ctrl to copy.")
                                         : tr("Drag markers off"),
                                 3000);
        return;
    case CommandId::NextAnnotatedFrame:
        seekAnnotatedFrame(1);
        return;
    case CommandId::PreviousAnnotatedFrame:
        seekAnnotatedFrame(-1);
        return;

    // --- View: fully wired ------------------------------------------------
    case CommandId::ZoomFit:
        if (isComparisonActive() && m_compare->layout() != playback::CompareLayout::SideBySide
            && m_compare->layout() != playback::CompareLayout::Stacked) m_compareComposite->fitImage();
        else activeViewer()->fitImage();
        return;
    case CommandId::ZoomActualSize:
        if (isComparisonActive() && m_compare->layout() != playback::CompareLayout::SideBySide
            && m_compare->layout() != playback::CompareLayout::Stacked) m_compareComposite->showActualSize();
        else activeViewer()->showActualSize();
        return;
    case CommandId::ZoomIn:
        if (isComparisonActive() && m_compare->layout() != playback::CompareLayout::SideBySide
            && m_compare->layout() != playback::CompareLayout::Stacked) m_compareComposite->zoomIn();
        else activeViewer()->zoomIn();
        return;
    case CommandId::ZoomOut:
        if (isComparisonActive() && m_compare->layout() != playback::CompareLayout::SideBySide
            && m_compare->layout() != playback::CompareLayout::Stacked) m_compareComposite->zoomOut();
        else activeViewer()->zoomOut();
        return;
    case CommandId::AddFootageMarker:
        addFootageMarker();
        return;
    case CommandId::PreviousFootageMarker:
    case CommandId::NextFootageMarker:
        navigateBoundary(id == CommandId::NextFootageMarker);
        return;
    case CommandId::AdjustFootageOffset:
        openFootageMarker(activeViewer() == m_viewerB && m_viewerB->isVisible());
        return;
    case CommandId::ToggleFootageCounter: {
        auto options = m_settings->footageOverlay();
        options.visible = checked;
        m_settings->setFootageOverlay(options);
        refreshFootageCounter();
        break;
    }
    case CommandId::FlipHorizontal:
        setFlipHorizontal(checked);
        return;
    case CommandId::TogglePrecisionDither:
        m_viewer->setPrecisionDither(checked);
        m_viewerB->setPrecisionDither(checked);
        return;
    case CommandId::ToggleReviewCurve:
    case CommandId::ResetReviewCurve:
        changeReviewCurve(id == CommandId::ResetReviewCurve);
        return;
    case CommandId::MediaInformation:
        openMediaInformation();
        return;
    case CommandId::ToggleFullScreen:
        if (checked) {
            showFullScreen();
        } else {
            showNormal();
        }
        return;
    case CommandId::ToggleVideoFullScreen:
        if (checked) enterVideoFullScreen();
        else exitVideoFullScreen();
        return;
    case CommandId::ToggleCinemaMode:
        setCinemaMode(checked);
        return;
    case CommandId::ToggleComparison:
        if (checked) enterComparison(); else exitComparison();
        return;
    case CommandId::CompareSideBySide:
        if (checked) m_compare->setLayout(playback::CompareLayout::SideBySide);
        return;
    case CommandId::CompareStacked:
        if (checked) m_compare->setLayout(playback::CompareLayout::Stacked);
        return;
    case CommandId::CompareWipe:
        if (checked) m_compare->setLayout(playback::CompareLayout::Wipe);
        return;
    case CommandId::CompareBlend:
        if (checked) m_compare->setLayout(playback::CompareLayout::Blend);
        return;
    case CommandId::CompareDifference:
        if (checked) m_compare->setLayout(playback::CompareLayout::Difference);
        return;
    case CommandId::CompareBOffsetBackOneFrame:
        setSourceBOffsetFrames(framesForOffsetUs(m_compare->sourceBOffsetUs()) - 1); return;
    case CommandId::CompareBOffsetForwardOneFrame:
        setSourceBOffsetFrames(framesForOffsetUs(m_compare->sourceBOffsetUs()) + 1); return;
    case CommandId::ResetCompareBOffset:
        setSourceBOffsetFrames(0); return;
    case CommandId::ExternalAudioOffsetBackOneFrame:
        setExternalAudioOffsetFrames(framesForOffsetUs(m_compare->externalAudioOffsetUs()) - 1); return;
    case CommandId::ExternalAudioOffsetForwardOneFrame:
        setExternalAudioOffsetFrames(framesForOffsetUs(m_compare->externalAudioOffsetUs()) + 1); return;
    case CommandId::ResetExternalAudioOffset:
        setExternalAudioOffsetFrames(0); return;
    case CommandId::LoadExternalAudio:
        loadExternalAudio(); return;
    case CommandId::ClearExternalAudio:
        clearExternalAudio(); return;
    case CommandId::ToggleSourcesPanel:
        m_sourcesDock->setVisible(checked);
        return;
    case CommandId::ToggleBookmarksPanel:
        if (checked) showReviewDock(m_bookmarksDock);
        else m_bookmarksDock->hide();
        return;

    // --- Application ------------------------------------------------------
    case CommandId::Quit:
        close();
        return;
    case CommandId::ImportEdl:
        importEdl();
        return;
    case CommandId::ConfigureReviewSequence:
        configureSequence(m_project->sequence() ? EditReviewProfile::fromSequence(*m_project->sequence())
                                                : m_editReview->profile());
        return;
    case CommandId::ConfigureEditReview:
        m_editReview->configure();
        return;
    case CommandId::ToggleEditReview:
        m_editReview->setReviewEnabled(checked);
        return;
    case CommandId::PreviousEditChoice:
    case CommandId::NextEditChoice:
        m_editReview->cycle(id == CommandId::NextEditChoice ? 1 : -1);
        return;
    case CommandId::Preferences:
        openPreferences();
        return;
    case CommandId::UserGuide:
        if (!m_userGuide) m_userGuide = std::make_unique<UserGuideWindow>(screen());
        m_userGuide->present();
        return;
    case CommandId::ShowWelcome:
        showWelcome();
        return;
    case CommandId::CheckForUpdates:
        m_updates->checkNow(this);
        return;
    case CommandId::OpenReleases:
        UpdateNotifier::openReleases(this);
        return;
    case CommandId::About:
        AboutDialog::showFor(this);
        return;

    // --- Declared, not yet implemented ------------------------------------
    case CommandId::ShowReviewLibrary:
        showReviewLibrary();
        return;
    case CommandId::NewReview:
        newReviewDialog();
        return;
    case CommandId::RenameFromRoster:
        renameClipsFromRoster();
        return;
    case CommandId::OpenMedia:
        openMediaDialog();
        return;
    case CommandId::NewProject:
        newProject(); return;
    case CommandId::AddMediaToPlaylist:
        addMediaDialog(); return;
    case CommandId::CloseSource:
        closeCurrentMedia();
        return;
    case CommandId::ToggleAudioScrub:
        m_playback->setAudioScrubEnabled(checked);
        m_settings->setAudioScrubEnabled(checked);
        statusBar()->showMessage(
            checked ? tr("Audio scrubbing on") : tr("Audio scrubbing off"), 1500);
        return;
    case CommandId::ToggleFrameStepAudio:
        m_playback->setFrameStepAudioEnabled(checked);
        m_settings->setFrameStepAudioEnabled(checked);
        statusBar()->showMessage(checked ? tr("Frame-step audio on") : tr("Frame-step audio off"), 1500);
        return;

    case CommandId::ToggleMute: {
        m_playback->setMuted(checked);
        m_settings->setMuted(checked);
        m_transport->setMuted(checked);
        statusBar()->showMessage(checked ? tr("Audio muted") : tr("Audio unmuted"), 1500);
        return;
    }
    case CommandId::VolumeUp:
    case CommandId::VolumeDown:
        setVolumePercent(qRound(m_playback->volume() * 100) + (id == CommandId::VolumeUp ? 10 : -10));
        statusBar()->showMessage(
            tr("Volume %1%").arg(qRound(m_playback->volume() * 100)), 1500);
        return;
    case CommandId::TimelineZoomIn:
        m_timelineWidget->zoomIn();
        return;
    case CommandId::TimelineZoomOut:
        m_timelineWidget->zoomOut();
        return;
    case CommandId::TimelineZoomFit:
        m_timelineWidget->fitEntire();
        return;

    case CommandId::OpenProject: openProjectDialog(); return;
    case CommandId::MergeReviews: mergeReviewDialog(); return;
    case CommandId::SaveProject: saveProject(); return;
    case CommandId::SaveProjectAs: saveProjectAs(); return;
    case CommandId::ExportReview: exportReview(); return;
    case CommandId::ExportCurrentFrame: exportCurrentFrame(); return;
    case CommandId::ExportImageSequence: exportImageSequence(); return;
    case CommandId::ExportReviewNotes: exportReviewNotes(); return;
    case CommandId::ExportNotesVideo: exportReview(true); return;
    case CommandId::ExportReviewNotesBatch: exportReviewNotesBatch(); return;
    case CommandId::CopyRetakeSheet: copyRetakeSheet(); return;
    }
}

void MainWindow::reportNotImplemented(CommandId id)
{
    const commands::CommandDefinition* definition = commands::find(id);
    const QString name = definition ? definition->title(m_project->playingSequence()) : tr("This command");

    qCInfo(log::ui).noquote() << "Command not implemented:"
                              << (definition != nullptr ? definition->key : "unknown");

    statusBar()->showMessage(tr("%1 is not implemented yet.").arg(name), 3000);
}

void MainWindow::activateBookmark(quint64 id)
{
    const timeline::Bookmark* bookmark = m_timeline->bookmark(id);
    if (!bookmark) return;
    const timeline::Bookmark selected = *bookmark;
    m_bookmarks->selectBookmark(id);
    // A released timeline scrub can leave a temporary pointer-position overlay
    // until its exact target is presented. Bookmark navigation supersedes that
    // request; retaining the overlay would paint an abandoned frame even after
    // the controller/model/viewer reached the bookmark.
    m_timelineWidget->followAuthoritativeFrame();
    m_timeline->ensureFrameVisible(selected.frame);
    if (selected.isRange()) {
        m_playback->activateReviewRange(selected.frame, selected.endFrame);
    } else {
        m_playback->seekFrame(selected.frame);
    }
}

void MainWindow::buildVideoColorMenu(QMenu* viewMenu)
{
    using media::VideoColorMode;
    auto* menu = viewMenu->addMenu(tr("Video colour conversion"));
    menu->setObjectName(QStringLiteral("VideoColorMenu"));
    auto* group = new QActionGroup(menu);
    const auto add = [this, menu, group](const QString& text, const QString& id, VideoColorMode mode) {
        auto* action = menu->addAction(text);
        action->setObjectName(id);
        action->setCheckable(true);
        action->setData(QVariant::fromValue(mode));
        action->setStatusTip(tr("Applies to this clip until the playlist is closed. Does not change the media file."));
        group->addAction(action);
        return action;
    };
    auto* automatic = add(tr("Automatic"), QStringLiteral("VideoColorAuto"), VideoColorMode::Auto);
    add(QStringLiteral("BT.709"), QStringLiteral("VideoColor709"), VideoColorMode::Bt709);
    add(QStringLiteral("BT.601"), QStringLiteral("VideoColor601"), VideoColorMode::Bt601);

    const auto clipIndex = [this] {
        if (!m_reviewOfflineId.isNull()) return -1;
        if (m_compareLane && activeViewer() == m_viewerB)
            return m_compareLane->isReady() ? m_project->indexForId(m_compareLane->sourceId()) : -1;
        return m_playback->hasMedia() ? m_project->activeIndex() : -1;
    };
    connect(viewMenu, &QMenu::aboutToShow, menu, [this, menu, group, automatic, clipIndex] {
        const int index = clipIndex();
        const bool paneB = m_compareLane && activeViewer() == m_viewerB;
        const auto& frame = paneB ? m_compareLane->presentedFrame() : m_playback->currentVideoFrame();
        const auto source = index >= 0 ? m_project->entries().at(index).source : nullptr;
        menu->setTitle(isComparisonActive()
            ? tr("Video colour conversion (%1)").arg(paneB ? QStringLiteral("B") : QStringLiteral("A"))
            : tr("Video colour conversion"));
        menu->setEnabled(source && frame.isValid() && frame.videoColor.matrix != media::VideoMatrix::None);
        if (!menu->isEnabled()) return;
        menu->setProperty("sourceId", m_project->entries().at(index).id);
        const auto mode = source->videoColorMode();
        automatic->setText(mode == VideoColorMode::Auto
            ? tr("Automatic (%1)").arg(MediaInformationDialog::videoColorText(frame.videoColor))
            : tr("Automatic"));
        for (auto* action : group->actions()) action->setChecked(action->data().value<VideoColorMode>() == mode);
    });
    connect(group, &QActionGroup::triggered, menu, [this, menu, clipIndex](QAction* action) {
        const int index = clipIndex();
        if (index < 0) return;
        const auto& entry = m_project->entries().at(index);
        // Playback can advance to another clip while the menu is open.
        if (entry.id != menu->property("sourceId").toUuid() || !entry.source) return;
        const auto mode = action->data().value<VideoColorMode>();
        if (entry.source->videoColorMode() == mode) return;
        entry.source->setVideoColorMode(mode);
        requestThumbnail(entry.id);
        if (m_compareLane && activeViewer() == m_viewerB) m_compareLane->setVideoColorMode(mode);
        else m_playback->setVideoColorMode(mode);
    });
}

void MainWindow::openPreferences()
{
    PreferencesDialog dialog(*m_settings, *m_commands, this);
    connect(&dialog, &PreferencesDialog::checkForUpdatesRequested, this, [this, &dialog] {
        m_updates->checkNow(&dialog);
        dialog.setLastUpdateAttempt(m_settings->lastUpdateAttempt());
    });
    dialog.setFootagePreview(m_playback->currentVideoFrame(), m_timeline->frameRate());
    dialog.setApiRuntimeStatus(m_apiServer->isRunning()
        ? tr("Listening on 127.0.0.1:%1").arg(m_apiServer->port())
        : (m_apiServer->errorString().isEmpty() ? tr("Stopped")
                                                : tr("Stopped — %1").arg(m_apiServer->errorString())));
    if (dialog.exec() == QDialog::Accepted) applyPreferences(dialog);
}

void MainWindow::openMediaInformation()
{
    if (!m_mediaInformationDialog) {
        m_mediaInformationDialog = new MediaInformationDialog(this);
        refreshMediaInformation();
    }
    m_mediaInformationDialog->show();
    m_mediaInformationDialog->raise();
    m_mediaInformationDialog->activateWindow();
}

void MainWindow::refreshMediaInformation()
{
    if (!m_mediaInformationDialog) return;
    if (m_playback->hasMedia()) {
        m_mediaInformationDialog->setMediaInformation(
            m_playback->metadata(), m_timeline->frameCount());
        const auto& frame = m_playback->currentVideoFrame();
        if (frame.isValid()) m_mediaInformationDialog->setDecoder(frame.hardwareDecoder, frame.videoColor);
    } else {
        m_mediaInformationDialog->clearMediaInformation();
    }
}

void MainWindow::applyPreferences(const PreferencesDialog& dialog)
{
    const bool apiWasEnabled = m_settings->apiEnabled();
    const int apiWasPort = m_settings->apiPort();
    if (dialog.resetAllRequested()) {
        m_settings->resetAll();
        m_skipLayoutSaveOnce = true;
        setVolumePercent(qRound(ApplicationSettings::defaultVolume() * 100));
        m_playback->setMuted(ApplicationSettings::defaultMuted());
        m_settings->setMuted(ApplicationSettings::defaultMuted());
        m_transport->setMuted(false);
        if (QAction* mute = m_commands->action(CommandId::ToggleMute)) mute->setChecked(false);
    }
    m_settings->setLanguage(dialog.language());
    m_settings->setHardwareDecodingEnabled(dialog.hardwareDecodingEnabled());
    m_playback->setHardwareDecodingEnabled(dialog.hardwareDecodingEnabled());
    m_settings->setFootageOverlay(dialog.footageOverlay());
    refreshFootageCounter();
    m_settings->setReverseStepSound(dialog.reverseStepSound());
    m_playback->setReverseStepSound(dialog.reverseStepSound());
    m_settings->setRestoreWindowLayout(dialog.restoreWindowLayout());
    m_settings->setAudioScrubEnabled(dialog.audioScrubEnabled());
    m_settings->setFrameStepAudioEnabled(dialog.frameStepAudioEnabled());
    m_settings->setBookmarkSnapEnabled(dialog.bookmarkSnapEnabled());
    m_settings->setReopenLastProject(dialog.reopenLastProject());
    m_settings->setShowLibraryAtStartup(dialog.showLibraryAtStartup());
    m_settings->setAutomaticUpdatesEnabled(dialog.updateChecksEnabled());
    if (!dialog.updateChecksEnabled()) m_updates->cancel();
    // Applies to stills added from now on; existing sources keep their hold.
    m_settings->setStillImageHoldFrames(dialog.stillImageHoldFrames());
    m_settings->setImageSequenceFrameRate(dialog.imageSequenceFrameRate());
    const bool apiChanged = dialog.apiEnabled() != apiWasEnabled
        || dialog.apiPort() != apiWasPort;
    m_settings->setApiEnabled(dialog.apiEnabled());
    m_settings->setApiPort(dialog.apiPort());
    if (apiChanged) {
        m_apiServer->stop();
        if (dialog.apiEnabled()) {
            if (!m_apiServer->start(static_cast<quint16>(dialog.apiPort())))
                statusBar()->showMessage(
                    tr("Unable to start Local API: %1").arg(m_apiServer->errorString()), 8000);
        }
    }

    const auto setToggle = [this](CommandId id, bool checked) {
        if (QAction* action = m_commands->action(id)) {
            QSignalBlocker blocker(action);
            action->setChecked(checked);
        }
    };
    setToggle(CommandId::ToggleAudioScrub, dialog.audioScrubEnabled());
    setToggle(CommandId::ToggleFrameStepAudio, dialog.frameStepAudioEnabled());
    setToggle(CommandId::ToggleBookmarkSnap, dialog.bookmarkSnapEnabled());
    m_playback->setAudioScrubEnabled(dialog.audioScrubEnabled());
    m_playback->setFrameStepAudioEnabled(dialog.frameStepAudioEnabled());
    m_timelineWidget->setBookmarkSnapEnabled(dialog.bookmarkSnapEnabled());

    for (const commands::CommandDefinition& definition : commands::allCommands()) {
        const QString key = QString::fromLatin1(definition.key);
        const QString effective = dialog.shortcuts().value(key);
        const QString defaultValue = definition.defaultShortcut
            ? QKeySequence(QString::fromLatin1(definition.defaultShortcut)).toString(QKeySequence::PortableText)
            : QString();
        m_commands->setShortcut(definition.id,
            QKeySequence::fromString(effective, QKeySequence::PortableText));
        if (effective == defaultValue) m_settings->resetShortcutOverride(key);
        else m_settings->setShortcutOverride(key, effective);
    }
    m_settings->sync();
}

void MainWindow::restoreApplicationLayout()
{
    if (!m_settings->restoreWindowLayout()) return;
    const QByteArray geometry = m_settings->windowGeometry();
    if (!geometry.isEmpty()) restoreGeometry(geometry);
    bool visible = false;
    for (QScreen* screen : QGuiApplication::screens())
        visible = visible || screen->availableGeometry().intersects(frameGeometry());
    if (!visible) {
        resize(1280, 800);
        if (QScreen* screen = QGuiApplication::primaryScreen())
            move(screen->availableGeometry().center() - rect().center());
    }
    // The review header always has the top row to itself, above the drawing
    // tools. A saved layout that puts it anywhere else (one from before the
    // header existed) is not restored; the built-in arrangement stays.
    //
    // That is decided before restoring, never fixed up after: a window
    // restored while hidden and about to be maximized keeps a copy of the
    // restored layout that Qt applies once it is shown, and moving a toolbar
    // (or restoring a second state) deletes layout items that copy still
    // points to. 0.5.3 moved the header here and crashed on every start after
    // the window was closed maximized.
    const QByteArray state = m_settings->windowState();
    const bool restorable = !state.isEmpty()
        && (!m_reviewHeaderToolbar || !m_annotationToolbar
            || savedStateKeepsHeaderOnTop(state, m_reviewHeaderToolbar->objectName(),
                                          m_annotationToolbar->objectName()));
    if (restorable && !restoreState(state)) {
        addDockWidget(Qt::LeftDockWidgetArea, m_sourcesDock);
        addDockWidget(Qt::RightDockWidgetArea, m_bookmarksDock);
    }
    // The saved layout may record the drawing toolbar as visible; it belongs
    // to Draw on Frame, which always starts off.
    if (m_annotationToolbar) m_annotationToolbar->setVisible(m_viewer->annotateMode());
    // Notes always start closed, whatever the last session left open.
    if (m_notesDock) m_notesDock->hide();
    if (m_reviewHeaderToolbar) m_reviewHeaderToolbar->show();
}

void MainWindow::showReviewDock(QDockWidget* dock)
{
    dock->show();
    fitReviewDocks(dock);
    dock->raise();
}

void MainWindow::fitReviewDocks(QDockWidget* front)
{
    if (!m_notesDock || !m_bookmarksDock || m_notesDock->isHidden() || m_bookmarksDock->isHidden()
        || m_notesDock->isFloating() || m_bookmarksDock->isFloating()
        || dockWidgetArea(m_notesDock) != dockWidgetArea(m_bookmarksDock)
        || tabifiedDockWidgets(m_notesDock).contains(m_bookmarksDock)) return;
    const int panels = m_notesPanel->minimumSizeHint().height() + m_bookmarks->minimumSizeHint().height();
    if (m_pages->height() >= panels + 2 * style()->pixelMetric(QStyle::PM_TitleBarHeight) + 8) return;
    tabifyDockWidget(m_bookmarksDock, m_notesDock);
    if (front) front->raise();
}

void MainWindow::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
    if (isVisible() && m_notesDock && m_bookmarksDock && !m_notesDock->isHidden() && !m_bookmarksDock->isHidden())
        QTimer::singleShot(0, this, [this] { fitReviewDocks(m_notesDock); });
}

void MainWindow::setCinemaMode(bool on)
{
    if (QAction* action = m_commands->action(CommandId::ToggleCinemaMode)) {
        QSignalBlocker blocker(action);
        action->setChecked(on);
    }
    if (m_cinemaMode == on) return;
    m_cinemaMode = on;
    // A wider picture without leaving the window: the playlist steps aside and
    // the timeline keeps only its track. Leaving puts the playlist back as it
    // was; the other panels are left as the reviewer set them.
    if (on) {
        m_playlistBeforeCinema = m_sourcesDock->isVisible();
        m_sourcesDock->hide();
    } else if (m_playlistBeforeCinema) {
        m_sourcesDock->show();
    }
    m_editReview->setVisible(m_editReview->enabled() && !on);
    m_sequenceBar->setVisible(m_project->sequence() && !on);
    m_timelineWidget->setCompact(on);
}

void MainWindow::saveApplicationLayout()
{
    // Save the player's layout, not the library's (which hides the docks).
    showPlayer();
    // Nor Cinema mode's: the next start should show the playlist.
    setCinemaMode(false);
    if (!m_settings) return;
    if (!m_skipLayoutSaveOnce) {
        m_settings->setWindowGeometry(saveGeometry());
        m_settings->setWindowState(saveState());
    }
    m_settings->sync();
}

bool MainWindow::canPreparePlayback() const
{
    // Paired views and frame-specific drawings must continue to update
    // atomically with their authoritative media and annotation state.
    return !isComparisonActive() && m_annotationView.visible().isEmpty()
        && m_viewer->canPrepareFrame();
}

void MainWindow::onPlayerStateChanged(playback::PlayerState state)
{
    using playback::PlayerState;

    refreshSequenceAudio();
    refreshUpdateNotice();
    if (state != PlayerState::Playing && state != PlayerState::Seeking) m_lastCutBack.invalidate();
    m_transport->setPlaying(state == PlayerState::Playing);
    m_viewer->setPlayback(state == PlayerState::Playing);
    m_playback->setFramePreparationEnabled(canPreparePlayback());
    m_viewerB->setPlayback(state == PlayerState::Playing);
    m_compareComposite->setPlayback(state == PlayerState::Playing);
    updateTransportEnabled();

    switch (state) {
    case PlayerState::Playing:
        // A released scrub preview is presentation-only. Starting playback
        // always hands the playhead back to Source A's authoritative model,
        // including when the release landed on the already-current frame and
        // therefore produced no currentFrameChanged signal to clear it.
        m_timelineWidget->followAuthoritativeFrame();
        statusBar()->showMessage(tr("Playing"), 1500);
        break;
    case PlayerState::Paused:
        statusBar()->showMessage(tr("Paused"), 1500);
        break;
    case PlayerState::Ended:
        // Only the controller decides when playback ends. Play followed
        // immediately by End can finish while the first picture is pending.
        // A paused seek to the last picture remains Ready.
        if (m_project->playingSequence()) {
            if (m_playlistMode == PlaylistMode::LoopPlaylist) {
                QMetaObject::invokeMethod(this, [this] {
                    if (m_project->playingSequence() && m_playback->state() == playback::PlayerState::Ended)
                        m_playback->play();
                }, Qt::QueuedConnection);
            } else statusBar()->showMessage(tr("End of sequence"), 2000);
        } else if (isComparisonActive()) {
            statusBar()->showMessage(tr("End of comparison"), 2000);
        } else if (m_playlistMode == PlaylistMode::PlayThrough
                   || m_playlistMode == PlaylistMode::LoopPlaylist) {
            const bool wrap = m_playlistMode == PlaylistMode::LoopPlaylist;
            const int next = nextUsablePlaylistIndex(wrap);
            if (next >= 0 && next != m_project->activeIndex()) {
                activatePlaylistIndex(next, true);
                break;
            }
            if (next >= 0) {
                // Looping a playlist of one clip: play it again. Queued, as the
                // player is still reporting the end.
                QMetaObject::invokeMethod(this, [this] {
                    m_playback->goToStart();
                    m_playback->play();
                }, Qt::QueuedConnection);
                break;
            }
            statusBar()->showMessage(m_sources->playbackFolder().isEmpty() ? tr("End of playlist")
                                                                          : tr("End of folder"), 2000);
        } else if (m_playlistMode == PlaylistMode::StopAfterClip) {
            const auto* play = m_commands->action(CommandId::PlayPause);
            const QString key = play->shortcut().toString(QKeySequence::NativeText);
            const QString message = key.isEmpty() ? tr("End of playback range")
                : tr("End of playback range. Press %1 to replay it.").arg(key);
            statusBar()->showMessage(message, 3000);
        } else {
            statusBar()->showMessage(tr("End of playlist"), 2000);
        }
        break;
    case PlayerState::Loading:
        m_viewer->setLoading();
        statusBar()->showMessage(tr("Loading media..."));
        break;
    case PlayerState::Error:
        m_viewer->setError(m_playback->errorMessage());
        break;
    case PlayerState::Empty:
        m_viewer->setEmpty();
        break;
    case PlayerState::Ready:
    case PlayerState::Seeking:
        break;
    }
}

bool MainWindow::transportReady() const
{
    using playback::PlayerState;
    const auto state = m_playback->state();
    return m_playback->hasMedia() && state != PlayerState::Loading && state != PlayerState::Error
        && state != PlayerState::Empty && m_timeline->frameCount() > 0;
}

void MainWindow::updateExternalAudioActions()
{
    const bool loaded = isComparisonActive() && !m_compare->externalAudioPath().isEmpty();
    for (auto id : {CommandId::ExternalAudioOffsetBackOneFrame, CommandId::ExternalAudioOffsetForwardOneFrame,
                    CommandId::ResetExternalAudioOffset, CommandId::ClearExternalAudio})
        m_commands->action(id)->setEnabled(loaded);
}

void MainWindow::updateTransportEnabled()
{
    // A placeholder has a frame count but cannot be played, marked or exported.
    // Keep the live media inspector and persistent mute/volume settings available between clips.
    const bool enabled = transportReady();
    const bool source = !m_project->playingSequence();
    const bool hasClips = !m_project->entries().isEmpty();
    m_commands->action(CommandId::CloseSource)->setEnabled(!source || m_project->activeIndex() >= 0
        || m_playback->hasMedia() || m_playback->state() == playback::PlayerState::Loading);
    for (auto id : {CommandId::RenameFromRoster, CommandId::RemovePlaylistItem, CommandId::RelinkMedia})
        m_commands->action(id)->setEnabled(hasClips);
    for (auto id : {CommandId::MovePlaylistItemUp, CommandId::MovePlaylistItemDown})
        m_commands->action(id)->setEnabled(m_project->entries().size() > 1);
    // In a sequence the drawing command explains how to review the adopted take.
    m_commands->action(CommandId::ToggleAnnotateMode)->setEnabled(enabled);
    for (auto id : {CommandId::ClearFrameAnnotations, CommandId::CopyAnnotations, CommandId::CutAnnotations,
                    CommandId::PreviousAnnotatedFrame, CommandId::NextAnnotatedFrame})
        m_commands->action(id)->setEnabled(enabled && source);
    m_frameNumberInput->setMediaAvailable(enabled);
    m_timelineWidget->setEnabled(enabled);
    m_bookmarks->setEnabled(enabled);
    m_transport->setPlaybackAvailable(enabled);
    syncInOutButtons();
    for (auto id : {CommandId::ToggleReviewCurve, CommandId::ResetReviewCurve})
        m_commands->action(id)->setEnabled(m_displayColor && enabled);
    m_commands->action(CommandId::ImportEdl)->setEnabled(source && enabled
        && m_playback->metadata().hasVideo && !m_playback->metadata().isStillImage);
    for (auto id : {CommandId::ConfigureEditReview, CommandId::ToggleEditReview})
        m_commands->action(id)->setEnabled(source);
    for (auto id : {CommandId::PreviousEditChoice, CommandId::NextEditChoice})
        m_commands->action(id)->setEnabled(m_editReview->canCycle());
    for (auto id : {CommandId::AddFootageMarker, CommandId::AdjustFootageOffset})
        m_commands->action(id)->setEnabled(source && enabled);
    updateBoundaryActions();

    m_commands->action(CommandId::ExportReview)->setText(isComparisonActive()
        ? tr("Export Comparison Video…") : commands::find(CommandId::ExportReview)->title());
    m_commands->action(CommandId::ExportNotesVideo)->setText(isComparisonActive()
        ? tr("Export Source A with Notes (MP4)…") : commands::find(CommandId::ExportNotesVideo)->title());
    m_notesPanel->setComparison(isComparisonActive());
    if (QAction* action = m_commands->action(CommandId::ExportReview))
        action->setEnabled(source && enabled && !exportInProgress());
    for (CommandId id : {CommandId::ExportCurrentFrame, CommandId::ExportImageSequence, CommandId::ExportNotesVideo})
        if (QAction* action = m_commands->action(id))
            action->setEnabled(source && enabled && !exportInProgress());
    if (QAction* action = m_commands->action(CommandId::ExportReviewNotes))
        action->setEnabled(source && enabled && !notesPdfInProgress());
    if (QAction* action = m_commands->action(CommandId::ExportReviewNotesBatch))
        action->setEnabled(!m_project->entries().isEmpty() && !notesPdfInProgress());

    if (QAction* action = m_commands->action(CommandId::ToggleVideoFullScreen)) {
        action->setEnabled(enabled);
    }
    updateComparisonToggle();
    m_commands->action(CommandId::CompareSideBySide)->setEnabled(isComparisonActive());
    m_commands->action(CommandId::CompareStacked)->setEnabled(isComparisonActive());
    for (CommandId id : {CommandId::CompareWipe, CommandId::CompareBlend,
                         CommandId::CompareDifference, CommandId::CompareBOffsetBackOneFrame,
                         CommandId::CompareBOffsetForwardOneFrame, CommandId::ResetCompareBOffset})
        m_commands->action(id)->setEnabled(isComparisonActive());
    m_commands->action(CommandId::LoadExternalAudio)->setEnabled(isComparisonActive());
    updateExternalAudioActions();

    for (auto id : {CommandId::PlayPause, CommandId::Stop, CommandId::PreviousFrame, CommandId::NextFrame,
                    CommandId::StepBackFiveFrames, CommandId::StepForwardFiveFrames, CommandId::FirstFrame,
                    CommandId::LastFrame, CommandId::SkipBack10Seconds,
                    CommandId::SkipForward10Seconds, CommandId::DecreasePlaybackSpeed,
                    CommandId::IncreasePlaybackSpeed, CommandId::ResetPlaybackSpeed,
                    CommandId::SetRangeIn, CommandId::SetRangeOut, CommandId::AddBookmark,
                    CommandId::AddRangeBookmark, CommandId::PreviousBookmark, CommandId::NextBookmark,
                    CommandId::DeleteBookmark, CommandId::TimelineZoomIn, CommandId::TimelineZoomOut,
                    CommandId::TimelineZoomFit})
        m_commands->action(id)->setEnabled(enabled);
}

void MainWindow::installPlaceholderTimeline()
{
    m_timeline->setPlaceholderExtent(kPlaceholderFrameCount,
                                     media::FrameRate::fromInteger(kPlaceholderFps));
}

void MainWindow::setVolumePercent(int percent, ViewerVolume* feedback)
{
    percent = std::clamp(percent, 0, 100);
    m_playback->setVolume(percent / 100.0);
    m_settings->setVolume(percent / 100.0);

    // Keep both sliders in sync without re-entering their input handlers.
    if (m_volumeSlider) {
        const QSignalBlocker block(m_volumeSlider);
        m_volumeSlider->setValue(percent);
    }
    {
        const QSignalBlocker block(m_transport);
        m_transport->setVolumePercent(percent);
    }

    // Only the pane under the pointer should show the current level.
    for (auto* pane : {m_viewer->volumeControl(), m_viewerB->volumeControl(), m_compareComposite->volumeControl()}) {
        if (pane != feedback) pane->setNotice({});
    }
    if (feedback) {
        feedback->setNotice((m_playback->isMuted() ? tr("Volume %1% (muted)") : tr("Volume %1%")).arg(percent));
    }
}

void MainWindow::buildAudioControls()
{
    QMenu* audioMenu = nullptr;
    const QList<QAction*> menuActions = menuBar()->actions();
    for (QAction* action : menuActions) {
        if (action->menu() != nullptr
            && action->text() == commands::categoryTitle(commands::CommandCategory::Audio)) {
            audioMenu = action->menu();
            break;
        }
    }
    if (audioMenu == nullptr) {
        return;
    }

    audioMenu->addSeparator();

    // A slider embedded in the menu is enough for M1; a mixer is not the point.
    auto* container = new QWidget(audioMenu);
    auto* layout = new QHBoxLayout(container);
    layout->setContentsMargins(12, 4, 12, 4);

    auto* label = new QLabel(tr("Volume"), container);
    label->setProperty("atkRole", "statusCaption");
    layout->addWidget(label);

    m_volumeSlider = new QSlider(Qt::Horizontal, container);
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(qRound(m_playback->volume() * 100));
    m_volumeSlider->setAccessibleName(tr("Volume level"));
    m_volumeSlider->setFixedWidth(140);
    layout->addWidget(m_volumeSlider);

    connect(m_volumeSlider, &QSlider::valueChanged, this, [this](int value) { setVolumePercent(value); });

    auto* action = new QWidgetAction(audioMenu);
    action->setDefaultWidget(container);
    audioMenu->addAction(action);
}

void MainWindow::openMediaDialog()
{
    // FFmpeg decides what is readable, so "All Files" is offered alongside the
    // common filters rather than the extension list being the gate.
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Open Media"), m_lastMediaDirectory, mediaFileFilter());

    if (path.isEmpty()) {
        return;
    }

    m_lastMediaDirectory = QFileInfo(path).absolutePath();
    openMediaFile(path);
}

void MainWindow::beginProjectChange()
{
    ++m_projectGeneration;
    m_comparisonChoices.clear();
    clearFolderPlayback();
    m_sources->resetFolders();
    cancelSequenceImport();
    if (m_sequenceDialog) m_sequenceDialog->reject();
    m_shotPreview = {};
    m_sequenceBar->setSequence(nullptr);
    m_editReview->setSequence(nullptr);
    m_timelineWidget->setSequenceCuts({}, {});
    m_layers = {};
    m_reviewOfflineId = {};
    m_authorCounts.clear();
    m_offlineClips.clear();
    m_notesPanel->setReviewSource({}, true);
    m_savedDrafts.clear();
    m_draftNoticePending = false;
    m_restoreClipFrame = {};
    refreshLayerAccess();
    cancelRelink();
    m_annotations->clearHistory();
    m_folderImport->cancelAll();
}

void MainWindow::openMediaFile(const QString& filePath)
{
    if (!cancelExportForProjectChange()) return;
    if (!confirmDiscardChanges()) return;
    exitComparison();
    beginProjectChange();
    m_restoringSourceState = true;
    m_project->clear();
    m_project->setName(QStringLiteral("Untitled"));
    m_project->setFilePath(QString());
    m_restoringSourceState = false;
    addMediaFiles({filePath});
}

void MainWindow::setFlipHorizontal(bool flipped)
{
    m_flipHorizontal = flipped;
    m_viewer->setFlipHorizontal(flipped);
    if (m_viewerB) m_viewerB->setFlipHorizontal(flipped);
    if (m_compareComposite) m_compareComposite->setFlipHorizontal(flipped);
    if (QAction* action = m_commands->action(CommandId::FlipHorizontal)) {
        const QSignalBlocker blocker(action);
        action->setChecked(flipped);
    }
}

void MainWindow::onMediaOpened(const media::MediaMetadata& metadata)
{
    if (!acceptOpenedMovie(m_project->currentSourceId(), metadata)) return;
    // Like zoom and pan, a mirror belongs to the picture being looked at; a
    // newly opened source starts unflipped so it is never misread.
    setFlipHorizontal(false);
    m_viewer->resetNavigationToFit();
    m_viewer->setSourceAspectRatio(
        metadata.resolution.height() > 0
            ? (static_cast<double>(metadata.resolution.width()) * metadata.pixelAspectRatio)
                  / static_cast<double>(metadata.resolution.height())
            : 0.0);

    // The waveform is indexed by media time and the track by frame, so the
    // widget needs the duration to map between them.
    m_timelineWidget->setWaveform(&m_playback->waveform());
    m_timelineWidget->setMediaDuration(metadata.durationUs);

    if (metadata.isReviewSequence) {
        restoreSequence();
    } else if (m_project->activeIndex() >= 0) {
        auto& entry = m_project->mutableEntries()[m_project->activeIndex()];
        entry.missing = false;
        entry.source->setMetadata(metadata);
        restoreActiveReviewState();
    } else {
        m_sources->setCurrentMedia(metadata.fileName, metadata.shortDescription());
    }
    m_statusInfo->setMediaInfo(metadata.fileName, metadata.hasExactFrameCount());

    if (!m_shotPreview.a.isNull()) {
        restoreSequenceShot();
    } else if (!metadata.isReviewSequence) {
        if (const auto* sequence = m_project->sequence())
            m_editReview->preparePlaylistClip(*sequence, m_project->currentSourceId());
        if (m_editReview->enabled()) m_editReview->matchSource();
        else if (isComparisonActive() && m_compare->audioMode() != playback::CompareAudioMode::SourceA)
            applyComparisonAudioMode(m_compare->audioMode());
    }
    if (!m_restoreClipFrame.first.isNull()) {
        const auto [clip, frame] = m_restoreClipFrame;
        m_restoreClipFrame = {};
        if (clip == m_project->currentSourceId() && !metadata.isReviewSequence && frame >= 0)
            m_playback->seekFrame(frame);
    }

    updateTransportEnabled();
    updateWindowTitle();
    refreshMediaInformation();

    if (metadata.isReviewSequence && !m_rollNotice.isEmpty())
        statusBar()->showMessage(std::exchange(m_rollNotice, {}), 12000);
    else if (std::exchange(m_draftNoticePending, false) && !m_savedDrafts.isEmpty())
        statusBar()->showMessage(tr("Restored %1 local drafts. Open Drafts in the Notes panel.").arg(m_savedDrafts.size()), 7000);
    else statusBar()->showMessage(tr("Opened %1").arg(metadata.fileName), 3000);
    if (m_playAfterSourceOpen) {
        m_playAfterSourceOpen = false;
        m_playback->play();
    }
}

bool MainWindow::inPlaybackScope(const project::SourceEntry& entry) const
{
    const auto& folder = m_sources->playbackFolder();
    return (folder.isEmpty() || entry.playlistFolder == folder) && m_sources->showsCategory(entry.category);
}

int MainWindow::nextUsablePlaylistIndex(bool wrap, int direction) const
{
    const int count = int(m_project->entries().size());
    const int active = m_project->activeIndex();
    for (int step = 1; step <= count; ++step) {
        const int at = active + direction * step;
        if (!wrap && (at < 0 || at >= count)) break;
        const int i = (at + count) % count;
        const auto& entry = m_project->entries().at(i);
        if (entry.canOpen() && inPlaybackScope(entry)) return i;
    }
    return -1;
}

void MainWindow::playPlaylistFolder(const QString& folder)
{
    if (folder.isEmpty()) { clearFolderPlayback(); return; }
    if (m_viewer->isDrawing()) return;
    const auto& entries = m_project->entries();
    const auto first = std::find_if(entries.cbegin(), entries.cend(), [&](const auto& entry) {
        return entry.playlistFolder == folder && entry.canOpen() && m_sources->showsCategory(entry.category);
    });
    if (first == entries.cend()) {
        statusBar()->showMessage(tr("No playable clips in this folder."), 4000);
        return;
    }
    const int index = int(first - entries.cbegin());
    exitComparison();
    // A folder's play button always starts a single pass. Do not change
    // the user's default, even if they normally stop or loop after a clip.
    if (!m_modeBeforeFolder) m_modeBeforeFolder = m_playlistMode;
    m_sources->setPlaybackFolder(folder);
    applyPlaylistMode(PlaylistMode::PlayThrough, false);
    if (index == m_project->activeIndex() && m_playback->hasMedia()
        && m_playback->state() != playback::PlayerState::Loading) {
        m_playback->pause();
        m_playback->goToStart();
    }
    openPlaylistSelection(index, true);
}

void MainWindow::clearFolderPlayback()
{
    if (m_sources->playbackFolder().isEmpty()) return;
    m_sources->setPlaybackFolder({});
    const auto previous = std::exchange(m_modeBeforeFolder, std::nullopt);
    applyPlaylistMode(previous.value_or(m_playlistMode), false);
}

void MainWindow::setPlaylistMode(PlaylistMode mode)
{
    // An explicit transport choice supersedes the mode saved on folder play.
    if (mode == PlaylistMode::LoopPlaylist || mode == PlaylistMode::PlayThrough)
        m_sources->setPlaybackFolder({});
    m_modeBeforeFolder.reset();
    applyPlaylistMode(mode, true);
}

void MainWindow::applyPlaylistMode(PlaylistMode mode, bool remember)
{
    m_playlistMode = mode;
    // Each side of the loop button remembers its choice.
    if (remember) {
        if (mode == PlaylistMode::PlayThrough || mode == PlaylistMode::StopAfterClip) {
            m_stopAfterEachClip = mode == PlaylistMode::StopAfterClip;
            m_settings->setStopAfterEachClip(m_stopAfterEachClip);
        } else {
            m_loopWholePlaylist = mode == PlaylistMode::LoopPlaylist;
            m_settings->setLoopWholePlaylist(m_loopWholePlaylist);
        }
    }
    // The player loops a clip by itself; a playlist loops here, clip to clip.
    const bool loop = mode == PlaylistMode::LoopClip || mode == PlaylistMode::LoopPlaylist;
    if (m_playback->isLoopEnabled() != (mode == PlaylistMode::LoopClip))
        m_playback->setLoopEnabled(mode == PlaylistMode::LoopClip);
    const auto check = [this](CommandId id, bool on) {
        if (QAction* action = m_commands->action(id)) {
            QSignalBlocker blocker(action);
            action->setChecked(on);
        }
    };
    check(CommandId::ToggleLoop, loop);
    const bool scoped = !m_sources->playbackFolder().isEmpty();
    m_transport->setPlaybackFolder(m_sources->playbackFolder(), mode == PlaylistMode::LoopPlaylist);
    m_transport->folderPassAction()->setChecked(scoped && mode == PlaylistMode::PlayThrough);
    m_transport->folderLoopAction()->setChecked(scoped && mode == PlaylistMode::LoopPlaylist);
    check(CommandId::PlaylistPlayThrough, !scoped && mode == PlaylistMode::PlayThrough);
    check(CommandId::PlaylistStopAfterClip, mode == PlaylistMode::StopAfterClip);
    check(CommandId::PlaylistLoopClip, mode == PlaylistMode::LoopClip);
    check(CommandId::PlaylistLoopAll, !scoped && mode == PlaylistMode::LoopPlaylist);
}

void MainWindow::onMediaError(const QString& message)
{
    m_playAfterSourceOpen = false;
    m_restoreClipFrame = {};
    const int index = m_project->activeIndex();
    if (m_restoringSourceState && !m_playback->hasMedia() && index >= 0) {
        const auto& entry = m_project->entries().at(index);
        if (entry.source && !entry.source->metadata().fileIdentity.isEmpty())
            disconnectMovie(entry.id, false);
    }
    m_restoringSourceState = false;
    m_sources->clearCurrentMedia();
    m_statusInfo->clearMediaInfo();
    updateTransportEnabled();
    updateWindowTitle();
    statusBar()->showMessage(message, 8000);
}

void MainWindow::addMediaDialog()
{
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, tr("Add Media to Playlist"), m_lastMediaDirectory, mediaFileFilter());
    if (!paths.isEmpty()) { m_lastMediaDirectory = QFileInfo(paths.first()).absolutePath(); addMediaFiles(paths); }
}

void MainWindow::addPlaylistFolders(const QStringList& paths, bool recursive)
{
    if (paths.isEmpty()) return;
    const QFileInfo first(paths.first());
    m_lastMediaDirectory = first.isDir() ? first.absoluteFilePath() : first.absolutePath();
    media::ImageSourceOptions still;
    still.holdFrames = m_settings->stillImageHoldFrames();
    still.frameRate = m_settings->imageSequenceFrameRate();
    m_folderImport->enqueue(paths, recursive, still);
}

void MainWindow::addMediaFiles(const QStringList& paths, bool interactive)
{
    showPlayer(); // a dropped, opened or API-sent clip always lands in the player
    const bool wasEmpty = m_project->entries().isEmpty();
    // Preferences seed an image source's hold and rate once, here; the source
    // keeps them from then on, so a later preference change cannot move or
    // re-time saved bookmarks.
    media::ImageSourceOptions still;
    still.holdFrames = m_settings->stillImageHoldFrames();
    still.frameRate = m_settings->imageSequenceFrameRate();
    // One decision per sequence: selecting or dropping all 96 frames of a
    // render asks once, not 96 times.
    QHash<QString, ImageInterpretation> sequenceDecisions;
    for (const QString& path : paths) {
        if (path.isEmpty()) continue;
        const QString absolute = QFileInfo(path).absoluteFilePath();
        if (interactive && media::isStillImagePath(absolute)) {
            if (const auto sequence = media::detectImageSequence(absolute)) {
                const auto known = sequenceDecisions.constFind(sequence->pattern);
                if (known != sequenceDecisions.cend()) {
                    if (*known == ImageInterpretation::Sequence || *known == ImageInterpretation::Skip)
                        continue; // already added, or declined
                } else {
                    const ImageInterpretation choice = askImageInterpretation(*sequence, absolute);
                    sequenceDecisions.insert(sequence->pattern, choice);
                    if (choice == ImageInterpretation::Skip) continue;
                    if (choice == ImageInterpretation::Sequence) {
                        media::ImageSourceOptions options = still;
                        options.sequenceFirst = sequence->first;
                        options.sequenceLast = sequence->last;
                        auto source = std::make_shared<media::MediaSource>(sequence->pattern);
                        source->setImageOptions(options);
                        m_project->addSource(std::move(source));
                        continue;
                    }
                }
            }
        }
        auto source = std::make_shared<media::MediaSource>(absolute);
        if (source->isStillImage()) source->setImageOptions(still);
        m_project->addSource(std::move(source));
    }
    if (wasEmpty && !m_project->entries().isEmpty() && !m_project->playingSequence()) {
        m_project->setActiveIndex(-1);
        activatePlaylistIndex(0);
    }
    startPlaylistProbes();
    updateWindowTitle();
}

MainWindow::ImageInterpretation MainWindow::askImageInterpretation(
    const media::ImageSequence& sequence, const QString& path)
{
    // Asking, rather than guessing, because a numbered file is just as often a
    // single reference still as one frame of a render.
    QMessageBox box(this);
    box.setObjectName(QStringLiteral("ImageSequencePrompt"));
    box.setWindowTitle(tr("Image Sequence"));
    box.setIcon(QMessageBox::Question);
    QString text = tr("%1 is part of a numbered image sequence:\n%2 — %3 frames.")
                       .arg(QFileInfo(path).fileName(),
                            media::sequenceDisplayName(sequence.pattern, sequence.first, sequence.last),
                            QString::number(sequence.length()));
    if (sequence.missingCount() > 0)
        text += QLatin1Char('\n') + tr("%n frame(s) missing; they will hold the previous frame.",
                                       nullptr, static_cast<int>(sequence.missingCount()));
    box.setText(text);
    box.setInformativeText(tr("Open the whole sequence at %1, or just this image?")
                               .arg(media::frameRateLabel(m_settings->imageSequenceFrameRate())));
    QPushButton* asSequence = box.addButton(tr("Image Sequence"), QMessageBox::AcceptRole);
    asSequence->setObjectName(QStringLiteral("ImageSequencePromptSequence"));
    QPushButton* asStill = box.addButton(tr("Single Image"), QMessageBox::ActionRole);
    asStill->setObjectName(QStringLiteral("ImageSequencePromptStill"));
    QPushButton* skip = box.addButton(QMessageBox::Cancel);
    skip->setObjectName(QStringLiteral("ImageSequencePromptSkip"));
    box.setDefaultButton(asSequence);
    box.exec();
    if (box.clickedButton() == asSequence) return ImageInterpretation::Sequence;
    if (box.clickedButton() == asStill) return ImageInterpretation::SingleStill;
    return ImageInterpretation::Skip;
}

bool MainWindow::setSourceFrameRate(int index, const media::FrameRate& rate)
{
    if (index < 0 || index >= m_project->entries().size() || !rate.isValid()) return false;
    auto& entry = m_project->mutableEntries()[index];
    if (!entry.source || !(entry.source->isImageSequence() || entry.source->isStillImage())) return false;
    media::ImageSourceOptions options = entry.source->imageOptions();
    if (options.frameRate == rate) return true;
    const bool active = index == m_project->activeIndex();
    if (active) saveActiveReviewState();
    options.frameRate = rate;
    entry.source->setImageOptions(options);
    m_project->setModified(true);
    startProbe(entry.id, entry.source->filePath());
    // Frame indices are unchanged, so bookmarks and the range stay put; the
    // reopen re-derives their media times from the new rate.
    if (active) {
        m_project->setActiveIndex(-1);
        activatePlaylistIndex(index, false);
    } else if (isComparisonActive() && entry.id == m_compare->sourceBId()) {
        openComparisonSourceB();
    }
    return true;
}

void MainWindow::changeSourceFrameRate(int index)
{
    if (index < 0 || index >= m_project->entries().size()) return;
    const auto& source = m_project->entries().at(index).source;
    if (!source || !(source->isImageSequence() || source->isStillImage())) return;
    QStringList labels;
    for (const media::FrameRate& rate : media::imageFrameRatePresets())
        labels << media::frameRateLabel(rate);
    const int current = static_cast<int>(
        media::imageFrameRatePresets().indexOf(source->imageOptions().frameRate));
    bool ok = false;
    const QString chosen = QInputDialog::getItem(
        this, tr("Frame Rate"), tr("Playback rate for %1:").arg(source->displayName()),
        labels, current >= 0 ? current : 1, false, &ok);
    if (!ok) return;
    const int chosenIndex = static_cast<int>(labels.indexOf(chosen));
    if (chosenIndex >= 0) setSourceFrameRate(index, media::imageFrameRatePresets().at(chosenIndex));
}

void MainWindow::startProbe(const QUuid& id, const QString& path)
{
    const quint64 token = m_nextProbeToken++;
    if (!m_project->beginProbe(id, path, token)) return;
    const int index = m_project->indexForId(id);
    const media::ImageSourceOptions still = m_project->entries().at(index).source->imageOptions();
    QMetaObject::invokeMethod(m_probeWorker, [worker = m_probeWorker, id, path, token, still] {
        worker->probe(id, path, token, still);
    }, Qt::QueuedConnection);
}

void MainWindow::refreshReviewHeader()
{
    if (!m_reviewHeader) return;
    const bool sequence = m_project->playingSequence();
    m_notesPanel->setSequenceHint(sequence ? m_sequenceBar->reviewHint() : QString());
    QString projectName = m_project->name().trimmed();
    if (projectName == QLatin1StringView("Untitled")) projectName.clear();
    if (projectName.isEmpty() && !m_project->filePath().isEmpty())
        projectName = QFileInfo(m_project->filePath()).completeBaseName();
    if (projectName.isEmpty()) projectName = tr("Untitled project");
    const int index = m_project->activeIndex();
    if (index < 0 || index >= m_project->entries().size() || !m_project->entries().at(index).source) {
        auto title = sequence ? tr("Sequence review") : QString();
        if (sequence && !m_sequenceBar->picture().isEmpty())
            title += QStringLiteral(" · ") + m_sequenceBar->picture();
        m_reviewHeader->setLocation(projectName, title, false);
        m_reviewHeader->setStatus(project::ClipStatus::NotReviewed);
        return;
    }
    const project::SourceEntry& entry = m_project->entries().at(index);
    m_reviewHeader->setLocation(projectName,
                                entry.displayName.isEmpty() ? entry.source->displayName() : entry.displayName, true);
    m_reviewHeader->setStatus(entry.status);
}

QString MainWindow::thumbnailCacheDirectory() const
{
    // Use the portable data directory for thumbnails when a file was given.
    return !m_settingsIniPath.isEmpty()
        ? QFileInfo(m_settingsIniPath).absoluteDir().filePath(QStringLiteral("thumbnails"))
        : QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(QStringLiteral("thumbnails"));
}

void MainWindow::requestPreviewThumbnail(const QString& clipPath)
{
    // Library strips show clips by path; a name-based id keeps one request per clip.
    static const QUuid kNamespace(QStringLiteral("{7d3c1f3e-5a8b-4b8e-9c1d-2f6a4e0b9a11}"));
    const QUuid id = QUuid::createUuidV5(kNamespace, clipPath);
    // The worker checks availability. A library preview may point at a share.
    if (m_previewThumbnailRequests.contains(id) || !m_thumbnailWorker || clipPath.isEmpty()) return;
    m_previewThumbnailRequests.insert(id, clipPath);
    const QString cacheDirectory = thumbnailCacheDirectory();
    const quint64 token = m_nextThumbnailToken++;
    QMetaObject::invokeMethod(m_thumbnailWorker, [worker = m_thumbnailWorker, id, clipPath, token, cacheDirectory] {
        worker->render(id, clipPath, token, {}, QSize(320, 180), cacheDirectory);
    }, Qt::QueuedConnection);
}

void MainWindow::showStartScreen()
{
    if (m_settings->showLibraryAtStartup()) showReviewLibrary();
}

bool MainWindow::isShowingReviewLibrary() const
{
    return m_libraryPage && m_pages->currentWidget() == m_libraryPage;
}

void MainWindow::showReviewLibrary()
{
    if (!m_libraryPage) {
        m_libraryPage = new ReviewLibraryPage(m_reviewLibrary.get(), m_pages);
        m_pages->addWidget(m_libraryPage);
        connect(m_libraryPage, &ReviewLibraryPage::returnToPlayerRequested, this, [this] {
            showPlayer();
            m_viewer->setFocus();
        });
        connect(m_libraryPage, &ReviewLibraryPage::newReviewRequested, this, &MainWindow::newReviewDialog);
        connect(m_libraryPage, &ReviewLibraryPage::openReviewRequested, this, [this](const QUuid& id) { openReview(id); });
        connect(m_libraryPage, &ReviewLibraryPage::openProjectRequested, this, &MainWindow::openProjectDialog);
        connect(m_libraryPage, &ReviewLibraryPage::addExistingRequested, this, &MainWindow::addExistingReviewDialog);
        connect(m_libraryPage, &ReviewLibraryPage::openMediaRequested, this, &MainWindow::openMediaDialog);
        connect(m_libraryPage, &ReviewLibraryPage::showFolderRequested, this,
                [](const QString& folder) { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); });
        connect(m_libraryPage, &ReviewLibraryPage::libraryChanged, this, &MainWindow::saveReviewLibrary);
        connect(m_libraryPage, &ReviewLibraryPage::thumbnailWanted, this, &MainWindow::requestPreviewThumbnail);
    }
    if (isShowingReviewLibrary()) {
        m_libraryPage->refresh();
        return;
    }
    // Leave the player in a quiet state: no drawing mode, nothing playing,
    // not full screen. The project stays open; the player is one click away.
    if (m_viewer->annotateMode()) setAnnotateMode(false);
    exitVideoFullScreen();
    m_playAfterSourceOpen = false;
    if (m_playback->isPlaying()) m_playback->pause();
    m_hiddenForLibrary.clear();
    for (QWidget* widget : {static_cast<QWidget*>(m_sourcesDock), static_cast<QWidget*>(m_bookmarksDock),
                            static_cast<QWidget*>(m_notesDock), static_cast<QWidget*>(m_reviewHeaderToolbar)}) {
        if (widget && widget->isVisible()) {
            m_hiddenForLibrary.append(widget);
            widget->hide();
        }
    }
    m_statusInfo->setReadoutVisible(false);
    m_viewerZoomStatus->hide();
    statusBar()->clearMessage();
    statusBar()->hide();
    // A hidden page must not impose its minimum size on the active one.
    m_playerPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_libraryPage->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    m_pages->setCurrentWidget(m_libraryPage);
    m_commands->setLibraryActive(true);
    updateWindowTitle();
    for (auto* menu : std::as_const(m_playerViewMenus)) menu->setEnabled(false);
    m_libraryPage->refresh();
}

void MainWindow::showPlayer()
{
    if (!isShowingReviewLibrary()) return;
    m_libraryPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_playerPage->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    m_pages->setCurrentWidget(m_playerPage);
    m_commands->setLibraryActive(false);
    for (auto* menu : std::as_const(m_playerViewMenus)) menu->setEnabled(true);
    updateTransportEnabled();
    for (QWidget* widget : std::as_const(m_hiddenForLibrary)) widget->show();
    m_hiddenForLibrary.clear();
    fitReviewDocks(m_notesDock);
    m_statusInfo->setReadoutVisible(true);
    m_viewerZoomStatus->show();
    statusBar()->show();
}

bool MainWindow::saveReviewLibrary()
{
    if (QString error; !m_reviewLibrary->save(&error)) {
        statusBar()->showMessage(tr("The review library could not be saved: %1").arg(error), 6000);
        return false;
    }
    return true;
}

void MainWindow::syncReviewLibraryEntry()
{
    const review::ReviewInfo* found = m_reviewLibrary->findByProject(m_project->filePath());
    if (!found) return;
    review::ReviewInfo info = *found;
    info.clipCount = int(m_project->entries().size());
    info.previewClips.clear();
    for (const project::SourceEntry& entry : m_project->entries()) {
        if (info.previewClips.size() >= 5) break;
        if (entry.source && !entry.isMissing() && !entry.source->isImageSequence())
            info.previewClips.append(entry.source->filePath());
    }
    if (info != *found) {
        m_reviewLibrary->update(info);
        saveReviewLibrary();
        if (m_libraryPage) m_libraryPage->refresh();
    }
}

void MainWindow::offerRenameRecovery(const QString& folder)
{
    for (const QString& journal : review::interruptedJournals(folder)) {
        const auto answer = QMessageBox::question(
            this, tr("Unfinished Rename"),
            tr("A rename of clips in this folder did not finish (the computer may have shut down part way).\n\n"
               "Put the original file names back?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (answer != QMessageBox::Yes) continue;
        const review::RenameResult result = review::recoverInterrupted(journal);
        if (result.ok)
            statusBar()->showMessage(tr("Restored %n file name(s).", nullptr, result.renamed), 6000);
        else
            QMessageBox::warning(this, tr("Unfinished Rename"), result.error);
    }
}

void MainWindow::retargetRenamedClips(const QHash<QString, QString>& moved)
{
    auto key = [](const QString& path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); };
    QHash<QString, QString> byKey;
    for (auto it = moved.cbegin(); it != moved.cend(); ++it) byKey.insert(key(it.key()), it.value());
    QVector<QPair<QUuid, QString>> renamed;
    for (project::SourceEntry& entry : m_project->mutableEntries()) {
        if (!entry.source || entry.isMissing()) continue;
        const auto it = byKey.constFind(key(entry.source->filePath()));
        if (it == byKey.cend()) continue;
        // Same clip, same metadata, new file name: drawings, notes,
        // bookmarks and status stay with it.
        auto replacement = std::make_shared<media::MediaSource>(*entry.source);
        replacement->relocate(*it);
        entry.source = std::move(replacement);
        entry.missing = false;
        renamed.append({entry.id, QFileInfo(*it).fileName()});
    }
    for (const auto& [id, name] : renamed) m_project->setDisplayName(id, name);
    m_project->setModified(true);
}

void MainWindow::renameClipsFromRoster()
{
    if (m_project->entries().isEmpty()) {
        QMessageBox::information(this, tr("Rename Clips from Team List"),
                                 tr("Open a review, or add clips to the playlist, first."));
        return;
    }
    showPlayer();
    QVector<BatchRenameDialog::Clip> clips;
    for (const project::SourceEntry& entry : m_project->entries()) {
        if (!entry.source) continue;
        clips.append({entry.id, entry.source->filePath(),
                      entry.displayName.isEmpty() ? entry.source->displayName() : entry.displayName,
                      entry.source->isImageSequence()});
    }
    offerRenameRecovery(QFileInfo(clips.first().path).absolutePath());
    BatchRenameDialog dialog(clips, m_project->name(), m_settings->renameTemplate(), this);
    if (const QString last = m_settings->lastRosterPath(); !last.isEmpty() && QFileInfo::exists(last))
        dialog.loadRoster(last);
    if (dialog.exec() != QDialog::Accepted) return;
    if (!dialog.undoJournal().isEmpty()) {
        QString error;
        if (undoRosterRename(dialog.undoJournal(), &error))
            statusBar()->showMessage(tr("The last rename was undone."), 6000);
        else
            QMessageBox::warning(this, tr("Undo Rename"), error);
        return;
    }
    if (!dialog.rosterPath().isEmpty()) m_settings->setLastRosterPath(dialog.rosterPath());
    m_settings->setRenameTemplate(dialog.nameTemplate());
    QString error;
    if (!applyRosterRename(dialog.decisions(), dialog.renameOnDisk(), dialog.orderByRoster(), &error))
        QMessageBox::warning(this, tr("Rename Clips"), tr("Nothing was renamed.\n\n%1").arg(error));
    else
        statusBar()->showMessage(dialog.renameOnDisk() ? tr("Files renamed. Undo is in the same window.")
                                                       : tr("Clip display names changed. The files are unchanged."),
                                 6000);
}

namespace {
bool verifyRenameSource(const project::SourceEntry& entry, QString* error)
{
    const auto& source = *entry.source;
    const auto& identity = source.metadata().fileIdentity;
    if (!entry.isMissing() && (identity.isEmpty() || identity == platform::mediaFileIdentity(source.filePath())))
        return true;
    if (error) *error = MainWindow::tr("Relink the original file before renaming it.\n%1")
        .arg(QDir::toNativeSeparators(source.filePath()));
    return false;
}
} // namespace

bool MainWindow::applyRosterRename(const QVector<review::RenameDecision>& decisions, bool onDisk, bool reorder,
                                   QString* error)
{
    const QUuid active = m_project->currentSourceId();
    auto reactivate = [this, active] {
        const int index = m_project->indexForId(active);
        if (index >= 0 && m_project->activeIndex() != index) {
            m_project->setActiveIndex(-1);
            activatePlaylistIndex(index);
        }
    };
    if (onDisk) {
        QVector<review::RenameItem> items;
        for (const review::RenameDecision& d : decisions) {
            const int index = m_project->indexForId(d.id);
            if (d.newPath.isEmpty() || index < 0 || !m_project->entries().at(index).source) continue;
            const auto& entry = m_project->entries().at(index);
            if (!verifyRenameSource(entry, error)) return false;
            items.append({entry.source->filePath(), d.newPath});
        }
        const review::RenamePlan plan = review::planRenames(items);
        if (!plan.ok()) {
            if (error) *error = tr("Some new names cannot be used; nothing was renamed.");
            return false;
        }
        if (plan.changeCount() > 0) {
            // Do not observe intermediate names during the two-stage rename.
            closeCurrentMedia();
            const review::RenameResult result = review::executeRenames(plan);
            if (!result.ok) {
                if (error) *error = result.error;
                reactivate();
                return false;
            }
            QHash<QString, QString> moved;
            for (const review::PlannedRename& r : plan.items)
                if (r.problem == review::RenameProblem::None) moved.insert(r.from, r.to);
            retargetRenamedClips(moved);
        }
    }
    // The names shown in ATK Player (and in the notes PDF and exports).
    for (const review::RenameDecision& d : decisions) {
        const int index = m_project->indexForId(d.id);
        if (d.newName.isEmpty() || index < 0 || !m_project->entries().at(index).source) continue;
        const auto& source = m_project->entries().at(index).source;
        const QString suffix = source->isImageSequence() ? QString() : QFileInfo(source->filePath()).suffix();
        m_project->setDisplayName(d.id, suffix.isEmpty() ? d.newName : d.newName + QLatin1Char('.') + suffix);
    }
    if (reorder)
        for (int target = 0; target < decisions.size(); ++target) {
            const int from = m_project->indexForId(decisions[target].id);
            if (from >= 0 && from != target) m_project->moveSource(from, target);
        }
    // After renaming files the saved project must point at the new names.
    if (onDisk && !m_project->filePath().isEmpty()) saveProjectTo(m_project->filePath());
    reactivate();
    updateWindowTitle();
    return true;
}

bool MainWindow::undoRosterRename(const QString& journalPath, QString* error)
{
    QVector<review::RenameItem> items;
    QString state;
    if (!review::readRenameJournal(journalPath, &items, &state)) {
        if (error) *error = tr("The rename record could not be read.");
        return false;
    }
    QSet<QString> targets;
    for (const auto& item : items) targets.insert(QDir::cleanPath(item.to).toCaseFolded());
    for (const auto& entry : m_project->entries())
        if (entry.source && targets.contains(QDir::cleanPath(entry.source->filePath()).toCaseFolded())
            && !verifyRenameSource(entry, error)) return false;
    const QUuid active = m_project->currentSourceId();
    closeCurrentMedia();
    const review::RenameResult result = review::undoRenames(journalPath);
    if (result.ok) {
        QHash<QString, QString> moved;
        for (const review::RenameItem& item : items) moved.insert(item.to, item.from);
        retargetRenamedClips(moved);
        if (!m_project->filePath().isEmpty()) saveProjectTo(m_project->filePath());
    } else if (error) {
        *error = result.error;
    }
    if (const int index = m_project->indexForId(active); index >= 0) activatePlaylistIndex(index);
    updateWindowTitle();
    return result.ok;
}

void MainWindow::newReviewDialog()
{
    NewReviewDialog dialog(m_lastMediaDirectory, this);
    if (dialog.exec() != QDialog::Accepted) return;
    createReview(dialog.reviewName(), dialog.folder(), dialog.includeSubfolders(), dialog.chosenClips(),
                 dialog.projectPath());
}

namespace {
/// A clip found in a review folder as a media source with the user's image
/// defaults (and a sequence's frame range).
std::shared_ptr<media::MediaSource> sourceForClip(const review::FoundClip& clip, media::ImageSourceOptions still)
{
    auto source = std::make_shared<media::MediaSource>(clip.path);
    if (clip.sequence) {
        still.sequenceFirst = clip.sequenceFirst;
        still.sequenceLast = clip.sequenceLast;
        source->setImageOptions(still);
    } else if (source->isStillImage()) {
        source->setImageOptions(still);
    }
    return source;
}
} // namespace

bool MainWindow::createReview(const QString& name, const QString& folder, bool includeSubfolders,
                              const QVector<review::FoundClip>& clips, const QString& projectPath, bool interactive)
{
    if (clips.isEmpty() || projectPath.isEmpty()) return false;
    if (!cancelExportForProjectChange()) return false;
    if (interactive && !confirmDiscardChanges()) return false;
    exitComparison();
    beginProjectChange();
    m_playback->closeMedia();
    m_project->replace(name, QString(), {}, QUuid{});
    media::ImageSourceOptions still;
    still.holdFrames = m_settings->stillImageHoldFrames();
    still.frameRate = m_settings->imageSequenceFrameRate();
    for (const review::FoundClip& clip : clips) m_project->addSource(sourceForClip(clip, still));

    review::ReviewInfo info;
    info.name = name;
    info.folder = QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
    info.projectPath = QFileInfo(projectPath).absoluteFilePath();
    info.includeSubfolders = includeSubfolders;
    info.trackFolder = true;
    info.createdMsUtc = info.openedMsUtc = QDateTime::currentMSecsSinceEpoch();
    m_reviewLibrary->add(info); // before saving, so the save fills in its count and strip
    if (!saveProjectTo(projectPath, false, interactive)) {
        if (const review::ReviewInfo* added = m_reviewLibrary->findByProject(projectPath))
            m_reviewLibrary->remove(added->id);
        return false;
    }
    m_project->setName(name);
    saveReviewLibrary();
    m_lastMediaDirectory = info.folder;
    showPlayer();
    m_project->setActiveIndex(-1);
    activatePlaylistIndex(0);
    startPlaylistProbes();
    updateWindowTitle();
    return true;
}

bool MainWindow::openReview(const QUuid& id, bool interactive)
{
    const review::ReviewInfo* found = m_reviewLibrary->find(id);
    if (!found) return false;
    const review::ReviewInfo info = *found;
    if (interactive && !confirmDiscardChanges()) return false;
    bool missingFile = false;
    if (!openProjectImpl(info.projectPath, &missingFile)) {
        if (missingFile && interactive
            && QMessageBox::question(this, tr("Open Review"),
                   tr("The project file for \"%1\" is missing:\n%2\n\nRemove the review from the library?")
                       .arg(info.name, QDir::toNativeSeparators(info.projectPath)),
                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
            m_reviewLibrary->remove(id);
            saveReviewLibrary();
            if (m_libraryPage) m_libraryPage->refresh();
        }
        return false;
    }

    // Keep late-submission discovery confined to intact New Review folders.
    // Do not visit the old folder after a relink, even on the next open.
    const auto stillInFolder = [&info](const project::SourceEntry& entry) {
        if (entry.isMissing() || !entry.source) return false;
        const auto relative = QDir(info.folder).relativeFilePath(entry.source->filePath());
        return !QDir::isAbsolutePath(relative) && !relative.startsWith(QStringLiteral("../"))
            && (info.includeSubfolders || !relative.contains(QLatin1Char('/')));
    };
    if (interactive && info.trackFolder && !info.folder.isEmpty() && !m_project->entries().isEmpty()
        && std::all_of(m_project->entries().cbegin(), m_project->entries().cend(), stillInFolder)) {
        offerRenameRecovery(info.folder);
        QSet<QString> known;
        for (const project::SourceEntry& entry : m_project->entries())
            if (entry.source) known.insert(QDir::cleanPath(entry.source->filePath()).toCaseFolded());
        QVector<review::FoundClip> added;
        for (const review::FoundClip& clip : review::scanFolder(info.folder, info.includeSubfolders))
            if (!known.contains(QDir::cleanPath(clip.path).toCaseFolded())) added.append(clip);
        if (!added.isEmpty()) {
            QStringList names;
            for (const review::FoundClip& clip : added.mid(0, 8)) names << clip.displayName;
            if (added.size() > 8) names << tr("…and %n more", nullptr, int(added.size() - 8));
            const auto answer = QMessageBox::question(
                this, tr("New Clips"),
                tr("%n new clip(s) in the review folder:", nullptr, int(added.size())) + QStringLiteral("\n\n")
                    + names.join(QLatin1Char('\n')) + QStringLiteral("\n\n") + tr("Add them to the end of the review?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
            if (answer == QMessageBox::Yes) {
                media::ImageSourceOptions still;
                still.holdFrames = m_settings->stillImageHoldFrames();
                still.frameRate = m_settings->imageSequenceFrameRate();
                for (const review::FoundClip& clip : added) m_project->addSource(sourceForClip(clip, still));
                startPlaylistProbes();
                saveProjectTo(m_project->filePath());
            }
        }
    }
    syncReviewLibraryEntry();
    saveReviewLibrary();
    return true;
}

void MainWindow::requestThumbnail(const QUuid& sourceId)
{
    const int index = m_project->indexForId(sourceId);
    if (index < 0 || !m_thumbnailWorker) return;
    const auto& source = m_project->entries().at(index).source;
    if (!source) return;
    const QString cacheDirectory = thumbnailCacheDirectory();
    const QString path = source->filePath();
    const media::ImageSourceOptions still = source->imageOptions();
    const auto colorMode = source->videoColorMode();
    const quint64 token = m_nextThumbnailToken++;
    QMetaObject::invokeMethod(m_thumbnailWorker, [worker = m_thumbnailWorker, sourceId, path, token, still, cacheDirectory, colorMode] {
        worker->render(sourceId, path, token, still, QSize(320, 180), cacheDirectory, colorMode);
    }, Qt::QueuedConnection);
}

void MainWindow::startPlaylistProbes()
{
    for (const auto& entry : m_project->entries())
        if (entry.source && !entry.isMissing() && entry.availability == project::SourceAvailability::Unknown)
            startProbe(entry.id, entry.source->filePath());
}

void MainWindow::saveActiveReviewState()
{
    if (m_project->playingSequence() && !m_restoringSourceState && m_playback->hasMedia()
        && m_playback->metadata().isReviewSequence) {
        auto* s = m_project->sequence();
        s->position = std::clamp<qint64>(m_playback->currentFrame(), 0, s->length() - 1);
        s->range = m_timeline->playbackRange();
        s->bookmarks = m_timeline->bookmarks();
        return;
    }
    if (!m_playback->hasMedia() || m_project->activeIndex() < 0 || m_restoringSourceState) return;
    auto& entry = m_project->mutableEntries()[m_project->activeIndex()];
    entry.bookmarks = m_timeline->bookmarks();
    entry.playbackRange = m_timeline->playbackRange();
}

void MainWindow::syncInOutButtons()
{
    if (!m_setInButton || !m_setOutButton || !m_inOutToggle) return;
    const bool marked = m_timeline->hasPlaybackMarks();
    const bool kept = m_timeline->hasKeptMarks();
    for (QToolButton* button : {m_setInButton, m_setOutButton}) {
        if (button->property("markSet").toBool() == marked) continue;
        button->setProperty("markSet", marked);
        button->style()->unpolish(button);
        button->style()->polish(button);
    }
    const bool canToggle = transportReady() && (marked || kept);
    if (QAction* clear = m_commands->action(CommandId::ClearRange)) clear->setEnabled(canToggle);

    m_inOutToggle->setChecked(marked);
    m_inOutToggle->setText(marked ? tr("Range") : kept ? tr("Full (marks kept)") : tr("Full"));
    if (QAction* toggle = m_commands->action(CommandId::ToggleInOut)) {
        const QSignalBlocker blocker(toggle);
        toggle->setChecked(marked);
        toggle->setEnabled(canToggle);
    }
    m_inOutToggle->setEnabled(canToggle);
    updateInOutToolTips();
}

// QAction::changed can precede triggered(). Only refresh the hints here so
// we never overwrite the new check state with the previous timeline state.
void MainWindow::updateInOutToolTips()
{
    if (!m_setInButton || !m_setOutButton || !m_inOutToggle) return;
    const bool marked = m_timeline->hasPlaybackMarks();
    const bool kept = m_timeline->hasKeptMarks();
    const timeline::PlaybackRange& range = m_timeline->playbackRange();
    auto shortcut = [this](CommandId id) {
        const QAction* action = m_commands->action(id);
        const QString keys = action ? action->shortcut().toString(QKeySequence::NativeText) : QString();
        return keys.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(keys);
    };
    const QString clearHint = tr("Right-click to clear the in and out points.");
    m_setInButton->setToolTip(
        (marked ? tr("Set the in point to the current frame%1. In point: frame %2.")
                      .arg(shortcut(CommandId::SetRangeIn)).arg(range.startFrame + 1)
                : tr("Set the in point to the current frame%1. Playback starts here.")
                      .arg(shortcut(CommandId::SetRangeIn)))
        + (marked ? QLatin1Char('\n') + clearHint : QString()));
    m_setOutButton->setToolTip(
        (marked ? tr("Set the out point to the current frame%1. Out point: frame %2.")
                      .arg(shortcut(CommandId::SetRangeOut)).arg(range.endFrame + 1)
                : tr("Set the out point to the current frame%1. Playback stops or loops here.")
                      .arg(shortcut(CommandId::SetRangeOut)))
        + (marked ? QLatin1Char('\n') + clearHint : QString()));
    const QString toggleKeys = shortcut(CommandId::ToggleInOut);
    m_inOutToggle->setToolTip(
        marked ? tr("In and out points on (frames %1 to %2). Click to turn them off%3.")
                     .arg(range.startFrame + 1).arg(range.endFrame + 1).arg(toggleKeys)
        : kept ? tr("In and out points off. Click to turn them back on (frames %1 to %2)%3.")
                     .arg(range.startFrame + 1).arg(range.endFrame + 1).arg(toggleKeys)
               : tr("Turns the in and out points on and off%1. Set them first with In%2 and Out%3.")
                     .arg(toggleKeys, shortcut(CommandId::SetRangeIn), shortcut(CommandId::SetRangeOut)));
    if (m_playback->editOnly()) {
        const auto hint = tr("To play between In and Out, switch from Edit only to Full source above the timeline.");
        for (auto* button : {m_setInButton, m_setOutButton, m_inOutToggle})
            button->setToolTip(hint + QLatin1Char('\n') + button->toolTip());
    }
}

void MainWindow::restoreActiveReviewState()
{
    if (m_project->activeIndex() < 0) return;
    const auto& entry = m_project->entries().at(m_project->activeIndex());
    m_restoringSourceState = true;
    m_timeline->clearBookmarks();
    for (const auto& bookmark : entry.bookmarks) m_timeline->addBookmark(bookmark);
    refreshFootageCounter();
    // Zoom is transient. Only the clip's in/out marks are saved.
    m_timeline->fitViewport();
    m_timeline->setPlaybackRange(entry.playbackRange.isValid() ? entry.playbackRange : timeline::PlaybackRange{});
    if (m_timeline->hasPlaybackMarks()) m_playback->seekFrame(m_timeline->effectiveStartFrame());
    m_viewer->resetNavigationToFit();
    m_restoringSourceState = false;
    bindAnnotationsToActiveSource();
}

void MainWindow::openPlaylistSelection(int index, bool play)
{
    if (index < 0 || index >= m_project->entries().size() || m_viewer->isDrawing()) return;
    // An explicit choice must never fall through to a different clip, unlike
    // automatic playlist advancement. Finish text on its original source.
    m_viewer->commitTextEdit();
    const auto& entry = m_project->entries().at(index);
    if (!entry.canOpen()) {
        if (!entry.annotations.isEmpty()) inspectOfflineClip(entry.id);
        statusBar()->showMessage(tr("Missing media: %1").arg(entry.displayName), 5000);
        return;
    }
    if (!m_reviewOfflineId.isNull()) inspectOfflineClip({});
    if (index == m_project->activeIndex()) {
        if (m_playback->state() == playback::PlayerState::Loading) {
            m_playAfterSourceOpen = play;
            return;
        }
        if (m_playback->hasMedia() && m_playback->state() != playback::PlayerState::Error) {
            // Double-click always plays the requested clip. play() resumes
            // or restarts at the in point regardless of playlist mode.
            if (play && !m_playback->isPlaying()) m_playback->play();
            return;
        }
        // Closing the media leaves its card in the project.
        m_project->setActiveIndex(-1);
    }
    activatePlaylistIndex(index, play);
}

void MainWindow::activatePlaylistIndex(int index, bool continuePlayback)
{
    if (index < 0 || index >= m_project->entries().size() || index == m_project->activeIndex()) return;
    saveActiveReviewState();
    const auto& entry = m_project->entries().at(index);
    if (!entry.canOpen()) {
        statusBar()->showMessage(tr("Missing media: %1").arg(entry.displayName), 5000);
        if (continuePlayback && m_sources->playbackFolder().isEmpty() && index + 1 < m_project->entries().size())
            activatePlaylistIndex(index + 1, true);
        return;
    }
    if (!m_sources->playbackFolder().isEmpty() && entry.playlistFolder != m_sources->playbackFolder())
        clearFolderPlayback();
    if (m_project->playingSequence()) {
        m_project->sequence()->active = false;
        refreshSequenceUi();
    }
    if (m_shotPreview.a != entry.id) m_shotPreview = {};
    const auto source = entry.source;
    // The main transport is always A. Choosing the current B from the
    // playlist swaps the panes so the same clip never occupies both.
    if (isComparisonActive() && entry.id != m_compare->sourceAId()) {
        rememberComparison();
        const bool swap = entry.id == m_compare->sourceBId();
        const QUuid b = swap ? m_compare->sourceAId() : m_compare->sourceBId();
        if (!m_compare->setSources(entry.id, b)) return;
        if (swap) openComparisonSourceB();
        refreshComparisonUi();
    }
    m_project->setActiveIndex(index);
    m_playAfterSourceOpen = continuePlayback;
    m_restoringSourceState = true;
    m_playback->openMedia(source->filePath(), source->imageOptions(), source->videoColorMode());
}

void MainWindow::removeSelectedClips()
{
    const auto ids = m_sources->selectedSourceIds();
    if (ids.isEmpty() || m_viewer->isDrawing()) return;
    if (!finishNoteEdit()) return;
    m_viewer->commitTextEdit();
    int notes = 0, drawings = 0, cuts = 0, drafts = 0;
    for (const auto& entry : m_project->entries()) {
        if (!ids.contains(entry.id)) continue;
        for (const auto& frame : entry.annotations.frames()) {
            notes += int(frame.notes.size());
            if (!frame.items.isEmpty()) ++drawings;
        }
    }
    const auto& pending = m_notesPanel->drafts();
    for (auto i = pending.cbegin(); i != pending.cend(); ++i)
        if (ids.contains(i.key().first)) ++drafts;
    if (const auto* edit = m_project->sequence())
        for (const auto& cut : edit->cuts)
            if (ids.contains(cut.source)) ++cuts;
    const auto generation = m_projectGeneration;
    if (notes || drawings || cuts || drafts) {
        QMessageBox confirm(QMessageBox::Question, tr("Remove from Playlist"),
            tr("Remove %1 clips and their review information from this project?").arg(ids.size()),
            QMessageBox::Ok | QMessageBox::Cancel, this);
        confirm.setObjectName(QStringLiteral("ConfirmClipRemoval"));
        confirm.setInformativeText(tr("Notes: %1 · Frames with drawings: %2 · Drafts: %3 · Assigned shots: %4\n"
                                     "The media files stay on disk. Use Undo to restore the clips.")
                                       .arg(notes).arg(drawings).arg(drafts).arg(cuts));
        confirm.button(QMessageBox::Ok)->setText(tr("Remove from Playlist"));
        confirm.setDefaultButton(QMessageBox::Cancel);
        if (confirm.exec() != QMessageBox::Ok || generation != m_projectGeneration) return;
    }
    struct Removal {
        project::Project::RemovedSources sources;
        NotesPanel::Drafts drafts;
        QUuid active;
        qint64 frame = -1;
    };
    auto state = std::make_shared<Removal>();
    m_annotations->pushProjectEdit(tr("Playlist removal"), [this, state, ids, generation](bool forward) {
        if (generation != m_projectGeneration) return false;
        saveActiveReviewState();
        m_authorCounts.clear();
        auto pending = m_notesPanel->drafts();
        QUuid activate;
        if (forward) {
            const auto current = m_project->currentSourceId();
            state->active = ids.contains(current) ? current : QUuid{};
            state->frame = m_playback->currentFrame();
            state->drafts.clear();
            for (auto it = pending.begin(); it != pending.end();) {
                if (!ids.contains(it.key().first)) { ++it; continue; }
                state->drafts.insert(it.key(), it.value());
                it = pending.erase(it);
            }
            if (!state->active.isNull()) {
                // Prefer the next surviving visible clip, otherwise the previous one.
                for (int i = 0; i < m_project->entries().size(); ++i) {
                    const auto& entry = m_project->entries().at(i);
                    if (ids.contains(entry.id) || !entry.canOpen() || !inPlaybackScope(entry)) continue;
                    activate = entry.id;
                    if (i > m_project->activeIndex()) break;
                }
            }
            state->sources = m_project->removeSources(ids);
            if (state->sources.rows.isEmpty()) return false;
        } else {
            if (!m_project->restoreSources(state->sources)) return false;
            pending.insert(state->drafts);
            startPlaylistProbes();
            activate = state->active;
        }
        m_notesPanel->setDrafts(std::move(pending));
        if (m_project->playingSequence()) openSequence();
        else {
            if (m_project->sequence()) refreshSequenceUi();
            const auto next = m_project->indexForId(activate);
            if (next >= 0) {
                if (!forward) m_restoreClipFrame = {activate, state->frame};
                activatePlaylistIndex(next);
            } else if (forward && !state->active.isNull()) {
                clearFolderPlayback();
                m_playback->closeMedia();
            }
        }
        if (!forward) m_sources->restoreSelection(ids, state->active);
        refreshReviewSources();
        refreshAnnotationView();
        updateWindowTitle();
        return true;
    });
}

void MainWindow::arrangePlaylist()
{
    if (m_project->entries().isEmpty()) {
        statusBar()->showMessage(tr("Add clips to the playlist first."), 3000);
        return;
    }
    QVector<ArrangePlaylistDialog::Clip> clips;
    for (const project::SourceEntry& entry : m_project->entries()) {
        ArrangePlaylistDialog::Clip clip;
        clip.id = entry.id;
        const QString path = entry.source ? entry.source->filePath() : entry.storedPath;
        clip.name = !entry.displayName.isEmpty() ? entry.displayName
                  : entry.source                 ? entry.source->displayName()
                                                 : QFileInfo(path).fileName();
        clip.modified = QFileInfo(path).lastModified();
        if (entry.source && entry.availability == project::SourceAvailability::Ready)
            clip.durationUs = entry.source->metadata().durationUs;
        clip.category = entry.category;
        clip.status = entry.status;
        clips.append(clip);
    }
    ArrangePlaylistDialog dialog(std::move(clips), m_project->categories(), this);
    const auto selected = m_sources->selectedSourceIds();
    QVector<int> rows;
    for (int i = 0; i < m_project->entries().size(); ++i)
        if (selected.contains(m_project->entries().at(i).id)) rows.append(i);
    if (!rows.isEmpty()) dialog.selectRows(rows);
    if (dialog.exec() != QDialog::Accepted) return;
    applyPlaylistArrangement(dialog.clips(), dialog.categories());
}

void MainWindow::applyPlaylistArrangement(const QVector<ArrangePlaylistDialog::Clip>& clips,
                                          const QStringList& categories)
{
    m_project->setCategories(categories);
    QVector<QUuid> order;
    for (const ArrangePlaylistDialog::Clip& clip : clips) {
        m_project->setClipCategory(clip.id, clip.category);
        order.append(clip.id);
    }
    m_project->reorder(order);
    updateWindowTitle();
    statusBar()->showMessage(tr("Playlist arranged."), 3000);
}

bool MainWindow::confirmDiscardChanges()
{
    m_viewer->commitTextEdit();
    if (!finishNoteEdit()) return false;
    const bool changedDrafts = m_savedDrafts != m_notesPanel->drafts();
    if (!m_project->needsSavePrompt() && !changedDrafts) return true;
    const auto choice = QMessageBox::warning(this, tr("Unsaved Project"),
        changedDrafts ? tr("Save changes to the project and keep unposted drafts on this device?")
                      : tr("Save changes to the current project?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (choice == QMessageBox::Save) return saveProject();
    return choice == QMessageBox::Discard;
}

void MainWindow::newProject()
{
    if (!cancelExportForProjectChange()) return;
    if (!confirmDiscardChanges()) return;
    exitComparison();
    beginProjectChange();
    m_playback->closeMedia();
    m_project->replace(QStringLiteral("Untitled"), QString(), {}, QUuid{});
}

void MainWindow::openProjectDialog()
{
    if (!confirmDiscardChanges()) return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Project"), QString(),
                                                      project::ProjectSerializer::fileDialogFilter());
    if (!path.isEmpty()) openProjectFile(path);
}

bool MainWindow::openProjectFile(const QString& path)
{
    return openProjectImpl(path, nullptr);
}

namespace {

/// A library entry for a project that was not made with New Review.
review::ReviewInfo reviewInfoForProject(const project::Project& project, const QString& projectPath)
{
    review::ReviewInfo info;
    // A project never named says "Untitled"; its file name says more.
    const QString name = project.name();
    info.name = name.isEmpty() || name == QLatin1StringView("Untitled") ? QFileInfo(projectPath).completeBaseName()
                                                                        : name;
    // The clips' folder when they share one, for Show Folder and for offering
    // clips added there later; otherwise the project's own folder.
    QSet<QString> clipFolders;
    for (const project::SourceEntry& entry : project.entries()) {
        if (!entry.source) continue;
        clipFolders.insert(QDir::cleanPath(QFileInfo(entry.source->filePath()).absolutePath()));
        if (info.previewClips.size() < 5 && !entry.isMissing() && !entry.source->isImageSequence())
            info.previewClips.append(entry.source->filePath());
    }
    info.folder = clipFolders.size() == 1 ? *clipFolders.cbegin()
                                          : QDir::cleanPath(QFileInfo(projectPath).absolutePath());
    info.projectPath = QFileInfo(projectPath).absoluteFilePath();
    info.clipCount = int(project.entries().size());
    info.createdMsUtc = info.openedMsUtc = QDateTime::currentMSecsSinceEpoch();
    return info;
}

} // namespace

void MainWindow::addOpenedProjectToReviewLibrary()
{
    // A project opened directly (Open Project, Recent Projects, Explorer) joins
    // the Review Library too, so it is there next time. New Review and Open
    // Review already list theirs; they only get their counts brought up to date.
    if (m_project->filePath().isEmpty()) return;
    if (const review::ReviewInfo* listed = m_reviewLibrary->findByProject(m_project->filePath())) {
        // Already listed: it was just opened, which the Latest order and the
        // row's date go by.
        review::ReviewInfo opened = *listed;
        opened.openedMsUtc = QDateTime::currentMSecsSinceEpoch();
        m_reviewLibrary->update(opened);
    } else {
        m_reviewLibrary->add(reviewInfoForProject(*m_project, m_project->filePath()));
    }
    saveReviewLibrary();
    syncReviewLibraryEntry();
}

int MainWindow::addExistingReviews(const QStringList& paths, QStringList* failed)
{
    int added = 0;
    for (const QString& path : paths) {
        // Read, not opened: the player keeps what it has.
        QString error;
        auto document = readProjectDocument(path, error);
        if (!document) {
            if (error.isEmpty()) break; // canceled
            if (failed) failed->append(QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), error));
            continue;
        }
        project::Project loaded;
        std::move(*document).applyTo(loaded);
        review::ReviewInfo info = reviewInfoForProject(loaded, path);
        if (const review::ReviewInfo* existing = m_reviewLibrary->findByProject(path)) {
            // Already listed: bring it back from the archive and its counts up to date.
            const review::ReviewInfo old = *existing;
            info.id = old.id;
            info.name = old.name;
            info.starred = old.starred;
            info.includeSubfolders = old.includeSubfolders;
            info.trackFolder = old.trackFolder;
            info.folder = old.folder;
            info.createdMsUtc = old.createdMsUtc;
            info.openedMsUtc = old.openedMsUtc;
            m_reviewLibrary->update(info);
        } else {
            m_reviewLibrary->add(info);
        }
        ++added;
    }
    if (added > 0) {
        if (m_libraryPage) m_libraryPage->refresh();
        // Not written, they would be gone next time: leave the save error showing.
        if (!saveReviewLibrary()) {
            if (failed) failed->append(tr("The review library could not be saved, so the reviews will not be listed "
                                          "next time."));
            return 0;
        }
        statusBar()->showMessage(tr("Added %n review(s) to the library.", nullptr, added), 6000);
    }
    return added;
}

void MainWindow::addExistingReviewDialog()
{
    const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Add Existing Reviews"), m_lastMediaDirectory,
                                                            project::ProjectSerializer::fileDialogFilter());
    if (paths.isEmpty()) return;
    QStringList failed;
    addExistingReviews(paths, &failed);
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Add Existing Reviews"),
                             tr("Not added:\n\n%1").arg(failed.join(QLatin1Char('\n'))));
}

bool MainWindow::saveProjectTo(const QString& path, bool saveAs, bool showError)
{
    m_viewer->commitTextEdit();
    if (!finishNoteEdit()) return false;
    saveActiveReviewState();
    const QString absolutePath = QFileInfo(path).absoluteFilePath();
    const QString fileName = QFileInfo(absolutePath).fileName();
    // Say a save is under way, and then that it landed: a large project or a
    // synced folder can take a moment, and silence leaves the user guessing.
    statusBar()->showMessage(tr("Saving %1…").arg(fileName));
    statusBar()->repaint();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto result = saveAs
        ? project::ProjectSerializer::saveAs(*m_project, absolutePath)
        : project::ProjectSerializer::save(*m_project, absolutePath);
    QApplication::restoreOverrideCursor();
    m_lastProjectSaveError = result.errorMessage;
    if (!result.ok) {
        statusBar()->showMessage(tr("%1 was not saved.").arg(fileName), 8000);
        if (showError) QMessageBox::critical(this, tr("Save Project"), result.errorMessage);
        return false;
    }
    const bool savedDrafts = saveDrafts(absolutePath);
    m_project->setFilePath(absolutePath);
    if (saveAs) m_project->setName(QFileInfo(absolutePath).completeBaseName());
    m_project->setModified(false);
    m_settings->addRecentProject(absolutePath); refreshRecentProjectsMenu();
    syncReviewLibraryEntry();
    updateWindowTitle();
    if (!savedDrafts) {
        m_lastProjectSaveError = tr("The project was saved, but the drafts could not be saved on this device. "
                                    "Keep this window open and add your notes or try saving again.");
        statusBar()->showMessage(m_lastProjectSaveError, 10000);
        if (showError) QMessageBox::warning(this, tr("Save Project"), m_lastProjectSaveError);
        return false;
    }
    const auto message = m_savedDrafts.isEmpty()
        ? tr("Saved %1 at %2").arg(fileName, QLocale().toString(QTime::currentTime(), QLocale::ShortFormat))
        : tr("Saved %1. %2 unposted drafts kept on this device.").arg(fileName).arg(m_savedDrafts.size());
    statusBar()->showMessage(message, 6000);
    return true;
}

void MainWindow::refreshRecentProjectsMenu()
{
    if (!m_recentProjectsMenu) return;
    m_recentProjectsMenu->clear();
    const QStringList recent = m_settings->recentProjects();
    for (const QString& path : recent) {
        QAction* action = m_recentProjectsMenu->addAction(QFileInfo(path).fileName());
        action->setToolTip(path);
        connect(action, &QAction::triggered, this, [this, path] {
            if (confirmDiscardChanges()) openProjectFile(path);
        });
    }
    if (!recent.isEmpty()) m_recentProjectsMenu->addSeparator();
    QAction* clear = m_recentProjectsMenu->addAction(tr("Clear Recent Projects"));
    clear->setEnabled(!recent.isEmpty());
    connect(clear, &QAction::triggered, this, [this] { m_settings->clearRecentProjects(); refreshRecentProjectsMenu(); });
}

bool MainWindow::reopenLastProjectIfEnabled()
{
    if (!m_settings->reopenLastProject()) return false;
    const QString path = m_settings->lastProjectPath();
    m_suppressProjectOpenError = true;
    const bool opened = !path.isEmpty() && openProjectFile(path);
    m_suppressProjectOpenError = false;
    if (!opened) {
        m_settings->setLastProjectPath(QString());
        statusBar()->showMessage(tr("The last project could not be reopened."), 5000);
    }
    return opened;
}

void MainWindow::relinkSelectedMedia()
{
    const int index = m_sources->selectedIndex();
    if (index < 0 || index >= m_project->entries().size()) return;
    chooseRelinkFile(m_project->entries().at(index).id);
}

void MainWindow::chooseRelinkFile(const QUuid& id)
{
    const int index = m_project->indexForId(id);
    if (index < 0 || !m_project->entries().at(index).source) return;
    cancelRelink();
    const auto original = m_project->entries().at(index).source;
    const auto wasMissing = m_project->entries().at(index).isMissing();
    const auto originalOptions = original->imageOptions();
    const auto generation = m_projectGeneration;
    // Do not start the picker in the missing directory or attempt to resolve it.
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Relink %1").arg(original->displayName()), QString(), mediaFileFilter());
    if (path.isEmpty() || generation != m_projectGeneration) return;
    const int current = m_project->indexForId(id);
    if (current < 0 || m_project->entries().at(current).source != original
        || m_project->entries().at(current).isMissing() != wasMissing
        || original->imageOptions() != originalOptions) return;
    beginRelink(current, path);
}

bool MainWindow::saveProject()
{
    return m_project->filePath().isEmpty() ? saveProjectAs() : saveProjectTo(m_project->filePath());
}

bool MainWindow::saveProjectAs()
{
    QString path = QFileDialog::getSaveFileName(this, tr("Save Project As"), m_project->filePath(),
                                                project::ProjectSerializer::fileDialogFilter());
    if (path.isEmpty()) return false;
    if (!path.endsWith(QStringLiteral(".atkproj"), Qt::CaseInsensitive)) path += QStringLiteral(".atkproj");
    return saveProjectTo(path, true);
}

exporter::ExportSpec MainWindow::exportSnapshot(const QString& outputPath, bool sourceAOnly) const
{
    exporter::ExportSpec spec;
    int aIndex = m_project->activeIndex();
    if (isComparisonActive()) aIndex = m_project->indexForId(m_compare->sourceAId());
    if (aIndex < 0 || aIndex >= m_project->entries().size()) return spec;

    const auto snapshotSource = [](const project::SourceEntry& entry, qint64 start, qint64 end) {
        exporter::ExportSource result;
        result.id = entry.id;
        result.path = entry.source ? entry.source->filePath() : entry.storedPath;
        result.metadata = entry.source ? entry.source->metadata() : media::MediaMetadata{};
        if (entry.source) {
            result.still = entry.source->imageOptions();
            result.videoColorMode = entry.source->videoColorMode();
        }
        result.rangeStartFrame = start;
        result.rangeEndFrame = end;
        return result;
    };
    const auto& a = m_project->entries().at(aIndex);
    spec.sourceA = snapshotSource(a, m_timeline->effectiveStartFrame(), m_timeline->effectiveEndFrame());
    spec.bookmarks.reserve(m_timeline->bookmarks().size());
    for (const auto& bookmark : m_timeline->bookmarks()) {
        spec.bookmarks.push_back({bookmark.id, bookmark.isRange(), bookmark.frame,
            bookmark.isRange() ? bookmark.endFrame : bookmark.frame,
            bookmark.name, bookmark.note, bookmark.colorIndex});
    }
    spec.comparison = isComparisonActive() && !sourceAOnly;
    // Exports keep the viewer's tracing paper unless it is turned off there.
    if (!spec.comparison) spec.burnIns.tracingPaperPercent = m_tracingPaper;
    // Drawings and notes of Source A. On by default when there are any, so
    // "Export Review" gives the SyncSketch-style annotated video in one step.
    if (!spec.comparison && a.id == m_annotationSourceId) {
        spec.annotations = m_annotations->annotations();
        if (!spec.annotations.isEmpty()) {
            spec.burnIns.annotations = true;
            spec.burnIns.annotationNotes = true;
        }
    }
    if (isComparisonActive()) {
        // Protect B from being selected as the destination even for an
        // A-only handoff. Its picture and audio are not part of that export.
        const int bIndex = m_project->indexForId(m_compare->sourceBId());
        if (bIndex >= 0) {
            const auto& b = m_project->entries().at(bIndex);
            const qint64 last = std::max<qint64>(0, b.source->metadata().effectiveFrameCount() - 1);
            spec.sourceB = snapshotSource(b,
                b.playbackRange.enabled ? b.playbackRange.startFrame : 0,
                b.playbackRange.enabled ? b.playbackRange.endFrame : last);
        }
    }
    if (spec.comparison) {
        spec.layout = m_compare->layout();
        spec.sourceBOffsetUs = m_compare->sourceBOffsetUs();
        spec.wipePosition = m_compare->wipePosition();
        spec.blendAmount = m_compare->blendAmount();
        // Edit audio and the inferred trims are review-only, just as in
        // single-source playback. Never export a guide or stale external file.
        spec.audioMode = m_compare->audioMode() == playback::CompareAudioMode::EditMix
            ? playback::CompareAudioMode::SourceA : m_compare->audioMode();
        spec.externalAudioPath = m_compare->externalAudioPath();
        spec.externalAudioOffsetUs = m_compare->externalAudioOffsetUs();
    }
    spec.videoEncoder = exporter::FFmpegExporter::availableH264Encoder();
    if (!outputPath.isEmpty()) {
        spec.outputPath = outputPath;
    } else {
        const QFileInfo aFile(spec.sourceA.path);
        // The project's save location when one is set (and still there),
        // otherwise beside the project, or beside the clip when untitled.
        const QString directory = projectExportFolderAvailable() ? m_project->exportFolder()
            : m_project->filePath().isEmpty() ? aFile.absolutePath()
                                              : QFileInfo(m_project->filePath()).absolutePath();
        QString name = exportBaseName(spec.sourceA);
        if (spec.comparison) name += QStringLiteral("_vs_") + exportBaseName(spec.sourceB);
        spec.outputPath = QDir(directory).filePath(name + QStringLiteral("_review.mp4"));
    }
    return spec;
}

void MainWindow::rememberExportBurnIns(const std::optional<exporter::ExportBurnIns>& burnIns)
{
    if (m_project->exportBurnIns() == burnIns) return;
    m_project->setExportBurnIns(burnIns);
    updateWindowTitle();
}

void MainWindow::applySavedStillBurnIns(exporter::ExportSpec& spec) const
{
    // Stills have no play-through, hold or freeze; the rest of the review's
    // export choices carry over.
    std::optional<exporter::ExportBurnIns> saved = m_project->exportBurnIns();
    if (!saved) return;
    saved->annotationHoldFrames = 0;
    saved->annotationFreezeFrames = 0;
    if (spec.comparison) saved->tracingPaperPercent = spec.burnIns.tracingPaperPercent;
    spec.burnIns = *saved;
}

bool MainWindow::projectExportFolderAvailable() const
{
    return !m_project->exportFolder().isEmpty() && QFileInfo(m_project->exportFolder()).isDir();
}

bool MainWindow::exportInProgress() const
{
    return m_exportJob && m_exportJob->isRunning();
}

void MainWindow::exportReview(bool withNotes)
{
    if (exportInProgress()) return;
    const bool onlyA = withNotes && isComparisonActive();
    exporter::ExportSpec spec = exportSnapshot({}, onlyA);
    if (withNotes) {
        spec.burnIns.annotations = true;
        spec.burnIns.annotationNotes = true;
        const QFileInfo out(spec.outputPath);
        spec.outputPath = QDir(out.absolutePath()).filePath(out.completeBaseName().replace(
            QStringLiteral("_review"), QStringLiteral("_notes")) + QStringLiteral(".mp4"));
    }
    QStringList notice;
    const auto& path = m_playback->editPath();
    if (m_playback->editOnly() && (path.spans.size() != 1 || path.spans.first().source != spec.exportStartFrame()
                                   || path.length() != spec.frameCount()))
        notice << tr("The source range above is exported without the edit trims.");
    const bool editMix = isComparisonActive() ? m_compare->audioMode() == playback::CompareAudioMode::EditMix
        : m_playback->hasEditReview() && !m_playback->editAudio().request.path.isEmpty();
    if (editMix) notice << tr("Edit audio is excluded. Export audio: %1.").arg(spec.audioSummary());
    else if (!isComparisonActive() && m_playback->hasEditReview() && spec.sourceA.metadata.hasAudio)
        notice << tr("This silent review will be exported with the clip's own audio.");
    ExportDialog dialog(spec, this, onlyA, notice.join(QLatin1Char(' ')));
    dialog.setVisibleReviewers(visibleReviewers());
    dialog.setOpenWhenDone(m_settings->openExportsWhenDone());
    dialog.setProjectFolder(m_project->exportFolder(), !m_project->filePath().isEmpty());
    // Start from the choices this review was last exported with. "With notes"
    // still means the drawings and notes go in.
    std::optional<exporter::ExportBurnIns> saved = m_project->exportBurnIns();
    if (saved) {
        if (spec.comparison) saved->tracingPaperPercent = spec.burnIns.tracingPaperPercent;
        if (withNotes && !spec.comparison) saved->annotations = saved->annotationNotes = true;
    }
    dialog.setSavedBurnIns(saved);
    connect(&dialog, &ExportDialog::projectFolderChanged, this, [this](const QString& folder) {
        m_project->setExportFolder(folder);
        updateWindowTitle();
        statusBar()->showMessage(folder.isEmpty()
            ? tr("Exports of this project go beside the project again.")
            : tr("Exports of this project now go to %1. Save the project to keep this.")
                  .arg(QDir::toNativeSeparators(folder)), 6000);
    });
    if (dialog.exec() != QDialog::Accepted) return;
    spec.outputPath = dialog.destination();
    spec.burnIns = dialog.burnIns();
    spec.annotations = annotation::filterAuthors(spec.annotations, dialog.reviewers());
    // "Use Defaults" is for this export only: the saved choices stay.
    if (!dialog.rememberBurnIns()) rememberExportBurnIns(std::nullopt);
    else if (!dialog.defaultsForThisExportOnly()) {
        auto choices = spec.burnIns;
        if (spec.comparison) {
            // Disabled controls must not erase the last single-source choices.
            const auto previous = m_project->exportBurnIns().value_or(exporter::ExportBurnIns{});
            choices.annotations = previous.annotations;
            choices.annotationNotes = previous.annotationNotes;
            choices.annotationHoldFrames = previous.annotationHoldFrames;
            choices.annotationFreezeFrames = previous.annotationFreezeFrames;
            choices.tracingPaperPercent = previous.tracingPaperPercent;
        }
        rememberExportBurnIns(choices);
    }
    m_settings->setOpenExportsWhenDone(dialog.openWhenDone());
    m_openExportWhenDone = dialog.openWhenDone();
    if (QFileInfo::exists(spec.outputPath)
        && QMessageBox::question(this, tr("Export Review"),
            tr("Replace the existing file?\n%1").arg(QDir::toNativeSeparators(spec.outputPath)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    const QString validation = spec.validate();
    if (!validation.isEmpty()) { QMessageBox::critical(this, tr("Export Review"), validation); return; }
    startExport(std::move(spec));
}

void MainWindow::exportCurrentFrame()
{
    if (exportInProgress() || !m_playback->hasMedia()) return;
    exporter::ExportSpec spec = exportSnapshot();
    spec.kind = exporter::ExportKind::CurrentFrame;
    spec.firstFrame = m_timeline->currentFrame();
    spec.lastFrame = m_timeline->currentFrame();
    spec.imagePrefix = safeImagePrefix(exportBaseName(spec.sourceA)) + QStringLiteral("_frame");
    // Suggest a stem so switching the native file type cannot leave a stale .png.
    const QString suggested = QDir(QFileInfo(spec.outputPath).absolutePath()).filePath(
        QFileInfo(spec.imageFileName(spec.firstFrame)).completeBaseName());
    const QString png = tr("PNG Image (*.png)");
    const QString jpg = tr("JPG Image (*.jpg *.jpeg)");
    QString selected = png;
    QString path = QFileDialog::getSaveFileName(this, tr("Export Current Frame"), suggested,
        png + QStringLiteral(";;") + jpg, &selected, QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty()) return;
    // An explicit supported suffix wins. Some file dialogs append it, others don't.
    const auto suffix = exporter::parseImageFormat(QFileInfo(path).suffix());
    spec.imageFormat = suffix.value_or(selected == jpg ? exporter::ImageFormat::Jpeg : exporter::ImageFormat::Png);
    if (!suffix) path += QLatin1Char('.') + exporter::imageExtension(spec.imageFormat);
    spec.outputPath = QFileInfo(path).absoluteFilePath();
    applySavedStillBurnIns(spec);
    if (!ExportDialog::chooseImageOptions(this, tr("Export Current Frame"), spec, visibleReviewers())) return;
    const QString validation = spec.validate();
    if (!validation.isEmpty()) { QMessageBox::critical(this, tr("Export Current Frame"), validation); return; }
    if (QFileInfo::exists(spec.outputPath)
        && QMessageBox::question(this, tr("Export Current Frame"),
            tr("Replace the existing image?\n%1").arg(QDir::toNativeSeparators(spec.outputPath)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    startExport(std::move(spec));
}

void MainWindow::exportImageSequence()
{
    if (exportInProgress() || !m_playback->hasMedia()) return;
    exporter::ExportSpec spec = exportSnapshot();
    spec.kind = exporter::ExportKind::ImageSequence;
    spec.imagePrefix = safeImagePrefix(exportBaseName(spec.sourceA));
    const QString parent = QFileDialog::getExistingDirectory(
        this, tr("Choose Parent Folder for Image Sequence"), QFileInfo(spec.outputPath).absolutePath());
    if (parent.isEmpty()) return;
    spec.outputPath = QDir(parent).filePath(spec.imagePrefix + QStringLiteral("_frames"));
    applySavedStillBurnIns(spec);
    if (!ExportDialog::chooseImageOptions(this, tr("Export Image Sequence"), spec, visibleReviewers())) return;
    const QString validation = spec.validate();
    if (!validation.isEmpty()) { QMessageBox::critical(this, tr("Export Image Sequence"), validation); return; }
    startExport(std::move(spec));
}

void MainWindow::startExport(exporter::ExportSpec spec, bool showProgressUi)
{
    if (exportInProgress()) return;
    m_exportJob = std::make_unique<exporter::ExportJob>(std::move(spec), this);
    if (showProgressUi) {
        const exporter::ExportKind kind = m_exportJob->spec().kind;
        m_exportProgress = new ExportProgressDialog(
            kind == exporter::ExportKind::ReviewVideo ? QStringLiteral("MP4")
                : exporter::imageExtension(m_exportJob->spec().imageFormat).toUpper(),
            kind == exporter::ExportKind::ReviewVideo ? tr("Exporting video")
                : kind == exporter::ExportKind::CurrentFrame ? tr("Exporting frame") : tr("Exporting image sequence"),
            QDir::toNativeSeparators(m_exportJob->spec().outputPath), this);
        m_exportProgress->setWindowModality(Qt::NonModal);
        connect(m_exportProgress, &ExportProgressDialog::canceled,
                m_exportJob.get(), &exporter::ExportJob::cancel);
        connect(m_exportJob.get(), &exporter::ExportJob::progress, m_exportProgress,
                [this](int percent, qint64, qint64) {
                    if (m_exportProgress) m_exportProgress->setValue(percent);
                });
        connect(m_exportJob.get(), &exporter::ExportJob::statusChanged, m_exportProgress,
                [this](const QString& text) {
                    if (m_exportProgress) m_exportProgress->setLabelText(text);
                });
    }
    connect(m_exportJob.get(), &exporter::ExportJob::progress, this,
            [this](int percent, qint64 frame, qint64 total) {
                m_apiExportProgress = percent;
                m_apiExportFrame = frame;
                m_apiExportTotal = total;
            });
    const auto closeProgress = [this] {
        if (m_exportProgress) { m_exportProgress->finish(); m_exportProgress->deleteLater(); m_exportProgress = nullptr; }
        updateTransportEnabled();
    };
    connect(m_exportJob.get(), &exporter::ExportJob::completed, this, [this, closeProgress](const QString& path) {
        m_apiExportState = QStringLiteral("completed");
        m_apiExportProgress = 100;
        const bool renamed = m_exportJob && QFileInfo(path) != QFileInfo(m_exportJob->spec().outputPath);
        closeProgress();
        statusBar()->showMessage(renamed
            ? tr("The old file was open in another app, so this export is saved as %1").arg(QDir::toNativeSeparators(path))
            : tr("Exported %1").arg(QDir::toNativeSeparators(path)), 10000);
        if (std::exchange(m_openExportWhenDone, false)) openExportedFile(path);
    });
    connect(m_exportJob.get(), &exporter::ExportJob::cancelled, this, [this, closeProgress] {
        m_apiExportState = QStringLiteral("cancelled");
        closeProgress(); statusBar()->showMessage(tr("Export cancelled"), 4000);
    });
    connect(m_exportJob.get(), &exporter::ExportJob::failed, this,
            [this, closeProgress, showProgressUi](const QString& message) {
        m_apiExportState = QStringLiteral("failed");
        m_apiExportError = message;
        closeProgress();
        if (showProgressUi) QMessageBox::critical(this, tr("Export Review"), message);
    });
    updateTransportEnabled();
    if (m_exportProgress) m_exportProgress->show();
    m_exportJob->start();
}

void MainWindow::openExportedFile(const QString& path)
{
    // A sync client (Google Drive, OneDrive, Dropbox) grabs a new file to
    // upload it, and a viewer started in that moment gets "Access denied".
    // Wait until the file is free (readable and held by no other program),
    // checking a few times a second for up to 30 s, then open it.
    constexpr int kIntervalMs = 300;
    constexpr int kMaxAttempts = 100;
    auto attempt = std::make_shared<std::function<void(int)>>();
    // The retry holds the function alive; the function itself only refers
    // to it weakly, so nothing outlives the last retry.
    *attempt = [this, path, weak = std::weak_ptr<std::function<void(int)>>(attempt)](int tries) {
        QFile probe(path);
        const bool readable = probe.open(QIODevice::ReadOnly) && probe.size() > 0;
        // Close our own handle first: on Windows the exclusivity check would
        // otherwise see it and report the file as busy forever.
        probe.close();
        const bool free = readable && !platform::PlatformInfo::isFileOpenElsewhere(path);
        if (!free && tries < kMaxAttempts) {
            if (tries == 0)
                statusBar()->showMessage(tr("Saved %1; opening it once it is free (a sync app may be uploading it)…")
                                             .arg(QDir::toNativeSeparators(path)));
            if (auto self = weak.lock())
                QTimer::singleShot(kIntervalMs, this, [self, tries] { (*self)(tries + 1); });
            return;
        }
        m_lastOpenedExport = path;
        if (qEnvironmentVariableIsSet("ATK_NO_OPEN_EXPORTS")) return; // tests
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            statusBar()->showMessage(tr("Exported %1, but no app could open it.").arg(QDir::toNativeSeparators(path)), 8000);
        else if (tries > 0)
            statusBar()->showMessage(tr("Opened %1").arg(QDir::toNativeSeparators(path)), 6000);
    };
    (*attempt)(0);
}

bool MainWindow::notesPdfInProgress() const
{
    return (m_notesPdfJob && m_notesPdfJob->isRunning()) || m_notesBatch;
}

void MainWindow::exportReviewNotes()
{
    if (notesPdfInProgress() || !m_playback->hasMedia()) return;
    exporter::ExportSpec spec = exportSnapshot();
    // Notes belong to one source: the PDF always lists the annotated source
    // on its own, over the whole clip, whatever the comparison or range.
    spec.comparison = false;
    spec.sourceB = {};
    spec.burnIns = {};
    spec.annotations = spec.sourceA.id == m_annotationSourceId ? m_annotations->annotations()
                                                              : annotation::SourceAnnotations{};
    spec.sourceA.rangeStartFrame = 0;
    spec.sourceA.rangeEndFrame = std::max<qint64>(0, spec.sourceA.metadata.effectiveFrameCount() - 1);
    const QString suggested = QDir(QFileInfo(spec.outputPath).absolutePath())
        .filePath(exportBaseName(spec.sourceA) + QStringLiteral("_review_notes.pdf"));
    ReviewNotesDialog dialog(spec.annotations, suggested, m_tracingPaper, this, m_timeline->hasPlaybackMarks());
    dialog.setVisibleReviewers(visibleReviewers());
    dialog.setOpenWhenDone(m_settings->openExportsWhenDone());
    dialog.setDefaults(*m_settings);
    if (dialog.exec() != QDialog::Accepted) return;
    m_settings->setOpenExportsWhenDone(dialog.openWhenDone());
    const bool openWhenDone = dialog.openWhenDone();
    const exporter::ReviewNotesOptions options = dialog.options();
    if (options.outputPath.isEmpty()) return;
    const bool split = options.reviewerLayout == exporter::ReviewerLayout::SeparateFiles;
    if (!split && QFileInfo::exists(options.outputPath)
        && QMessageBox::question(this, tr("Export Review Notes"),
            tr("Replace the existing file?\n%1").arg(QDir::toNativeSeparators(options.outputPath)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;

    // Header text, decided now on the UI thread.
    m_settings->setReviewNotesImagePriority(options.combineClips, options.imagePriority);
    m_settings->setReviewNotesLosslessImages(options.losslessImages);
    m_settings->setReviewNotesText(options.includeNoteText, options.includeDrawingText);
    m_settings->setReviewNotesFrameLabels(options.animationFrames, options.includeSourceTimecode);
    const int index = m_project->indexForId(spec.sourceA.id);
    if (index < 0) return;
    if (split) {
        // The chosen path is a stem. Preserve any existing per-author PDFs
        // with the same numbered-name rule as Keep Both in batch exports.
        const auto folder = QFileInfo(options.outputPath).absolutePath();
        if (!exportNotesPdfs({spec.sourceA.id}, folder, options, false, openWhenDone))
            QMessageBox::warning(this, tr("Export Review Notes"), m_lastNotesBatchFailed.join(QLatin1Char('\n')));
        return;
    }
    QVector<exporter::ReviewNotesSource> sources{{std::move(spec), footageFor(m_project->entries().at(index)), {}}};
    auto header = notesPdfHeader(sources, options);
    m_notesPdfJob = std::make_unique<exporter::ReviewNotesJob>(std::move(sources), std::move(header), options, this);
    m_notesPdfProgress = new ExportProgressDialog(QStringLiteral("PDF"), tr("Exporting notes PDF"),
                                                  QDir::toNativeSeparators(options.outputPath), this);
    m_notesPdfProgress->setLabelText(tr("Rendering the drawn frames…"));
    m_notesPdfProgress->setWindowModality(Qt::NonModal);
    connect(m_notesPdfProgress, &ExportProgressDialog::canceled, m_notesPdfJob.get(), &exporter::ReviewNotesJob::cancel);
    connect(m_notesPdfJob.get(), &exporter::ReviewNotesJob::progress, m_notesPdfProgress, [this](int percent) {
        if (!m_notesPdfProgress) return;
        m_notesPdfProgress->setValue(percent);
        if (percent >= 90) m_notesPdfProgress->setLabelText(tr("Writing PDF…"));
    });
    const auto finish = [this] {
        m_notesPdfJob->wait(); // the worker has reported; join it
        if (m_notesPdfProgress) {
            m_notesPdfProgress->finish();
            m_notesPdfProgress->deleteLater();
            m_notesPdfProgress = nullptr;
        }
        updateTransportEnabled();
    };
    connect(m_notesPdfJob.get(), &exporter::ReviewNotesJob::completed, this,
            [this, finish, openWhenDone, requested = options.outputPath](const QString& path, int pages) {
        finish();
        statusBar()->showMessage(QFileInfo(path) != QFileInfo(requested)
            ? tr("The old PDF was open in another app, so this one is saved as %1").arg(QDir::toNativeSeparators(path))
            : tr("Exported %1 (%n page(s))", nullptr, pages).arg(QDir::toNativeSeparators(path)), 10000);
        if (openWhenDone) openExportedFile(path);
    });
    connect(m_notesPdfJob.get(), &exporter::ReviewNotesJob::cancelled, this, [this, finish] {
        finish();
        statusBar()->showMessage(tr("Export cancelled"), 4000);
    });
    connect(m_notesPdfJob.get(), &exporter::ReviewNotesJob::failed, this, [this, finish](const QString& message) {
        finish();
        QMessageBox::critical(this, tr("Export Review Notes"), message);
    });
    m_notesPdfProgress->show();
    m_notesPdfJob->start();
    updateTransportEnabled();
}

exporter::ReviewNotesDocument MainWindow::notesPdfHeader(const QVector<exporter::ReviewNotesSource>& sources,
                                                        const exporter::ReviewNotesOptions& options) const
{
    exporter::ReviewNotesDocument header;
    header.projectName = m_project->filePath().isEmpty() ? tr("Untitled project")
                                                         : QFileInfo(m_project->filePath()).completeBaseName();
    if (options.combineClips) {
        header.clipName = tr("Playlist · %n clip(s)", nullptr, int(sources.size()));
    } else {
        const auto& source = sources.first().spec.sourceA;
        const int clipIndex = m_project->indexForId(source.id);
        if (clipIndex >= 0) header.clipName = m_project->entries().at(clipIndex).displayName;
        if (header.clipName.isEmpty()) header.clipName = QFileInfo(source.path).fileName();
    }
    QStringList reviewers;
    if (options.includeNoteText) {
        for (const auto& source : sources)
            for (const auto& frame : source.spec.annotations.frames())
                for (const auto& note : frame.notes)
                    if (options.authors.accepts(note.author) && (options.includeResolved || !note.resolved)
                        && !note.author.trimmed().isEmpty()
                        && !reviewers.contains(note.author.trimmed()))
                        reviewers.append(note.author.trimmed());
    }
    header.reviewers = reviewers.join(QStringLiteral(", "));
    header.generatedText = tr("from %1").arg(QLocale().toString(QDateTime::currentDateTime(), QLocale::LongFormat));
    header.footerLeft = QStringLiteral("%1 %2").arg(QString::fromLatin1(version::kDisplayName),
                                                   QString::fromLatin1(version::kString));
    return header;
}

exporter::ExportSpec MainWindow::notesPdfSpec(const project::SourceEntry& entry) const
{
    // As Export Notes PDF: the clip on its own, over the whole clip. The open
    // clip's notes come from the editor, the rest from the project.
    exporter::ExportSpec spec;
    spec.sourceA.id = entry.id;
    spec.sourceA.path = entry.source ? entry.source->filePath() : entry.storedPath;
    spec.sourceA.metadata = entry.source ? entry.source->metadata() : media::MediaMetadata{};
    if (entry.source) {
        spec.sourceA.still = entry.source->imageOptions();
        spec.sourceA.videoColorMode = entry.source->videoColorMode();
    }
    spec.sourceA.rangeStartFrame = 0;
    spec.sourceA.rangeEndFrame = std::max<qint64>(0, spec.sourceA.metadata.effectiveFrameCount() - 1);
    spec.annotations = entry.id == m_annotationSourceId ? m_annotations->annotations() : entry.annotations;
    return spec;
}

void MainWindow::copyRetakeSheet()
{
    if (m_viewer->isDrawing() || m_project->entries().isEmpty()) return;
    const auto current = m_reviewOfflineId.isNull() ? m_project->currentSourceId() : m_reviewOfflineId;
    RetakeSheetDialog dialog(m_project->entries(), m_sources->selectedSourceIds(), current, visibleReviewers(), this);
    dialog.exec();
}

void MainWindow::exportReviewNotesBatch()
{
    if (notesPdfInProgress()) return;
    if (m_project->entries().isEmpty()) {
        QMessageBox::information(this, tr("Export Notes PDFs for Playlist"), tr("The playlist is empty."));
        return;
    }
    QVector<BatchNotesClip> clips;
    for (const project::SourceEntry& entry : m_project->entries()) {
        BatchNotesClip clip;
        clip.id = entry.id;
        clip.name = entry.displayName.isEmpty() ? QFileInfo(entry.storedPath).fileName() : entry.displayName;
        clip.annotations = entry.id == m_annotationSourceId ? m_annotations->annotations() : entry.annotations;
        clip.leaderFrames = entry.leaderFrames;
        clip.hasMarkers = !entry.footageMarkers.isEmpty();
        if (entry.missing || entry.availability == project::SourceAvailability::Missing)
            clip.unavailableReason = tr("media missing");
        else if (entry.availability == project::SourceAvailability::Error || !entry.source)
            clip.unavailableReason = tr("cannot be read");
        else if (entry.source->metadata().effectiveFrameCount() <= 0)
            clip.unavailableReason = tr("still being read");
        clips.append(std::move(clip));
    }
    // In the project's save location, or beside the project, as the review's
    // other files are.
    const QString folder = projectExportFolderAvailable()       ? m_project->exportFolder()
                         : !m_project->filePath().isEmpty() ? QFileInfo(m_project->filePath()).absolutePath()
                         : !m_lastMediaDirectory.isEmpty()  ? m_lastMediaDirectory
                                                            : QDir::homePath();
    BatchNotesPdfDialog dialog(std::move(clips), folder, m_tracingPaper, this);
    dialog.setVisibleReviewers(visibleReviewers());
    dialog.setOpenFolderWhenDone(m_settings->openExportsWhenDone());
    dialog.setDefaults(*m_settings);
    if (dialog.exec() != QDialog::Accepted) return;
    m_settings->setOpenExportsWhenDone(dialog.openFolderWhenDone());
    const QVector<QUuid> chosen = dialog.chosenClips();
    const QString target = dialog.folder();
    if (chosen.isEmpty() || target.isEmpty()) return;
    if (!QDir().mkpath(target)) {
        QMessageBox::critical(this, tr("Export Notes PDFs for Playlist"),
                              tr("The folder could not be created:\n%1").arg(QDir::toNativeSeparators(target)));
        return;
    }

    // One question for every PDF already there: the names the batch would
    // write when replacing, numbered ones for repeated clips included.
    int existing = 0;
    if (const std::unique_ptr<NotesPdfBatch> plan = planNotesPdfs(chosen, target, dialog.options(), true))
        for (const NotesPdfBatch::Item& item : std::as_const(plan->items))
            if (QFileInfo::exists(item.outputPath)) ++existing;
    bool replace = true;
    if (existing > 0) {
        QMessageBox box(QMessageBox::Question, tr("Export Notes PDFs for Playlist"),
                        tr("%n of these PDFs already exist in the folder.", nullptr, existing),
                        QMessageBox::NoButton, this);
        QPushButton* replaceButton = box.addButton(tr("Replace"), QMessageBox::AcceptRole);
        QPushButton* keepButton = box.addButton(tr("Keep Both"), QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.setInformativeText(tr("Keep Both saves the new ones as \"name (2).pdf\"."));
        box.setDefaultButton(keepButton);
        box.exec();
        if (box.clickedButton() == replaceButton) replace = true;
        else if (box.clickedButton() == keepButton) replace = false;
        else return;
    }
    const auto options = dialog.options();
    m_settings->setReviewNotesImagePriority(options.combineClips, options.imagePriority);
    m_settings->setReviewNotesLosslessImages(options.losslessImages);
    m_settings->setReviewNotesText(options.includeNoteText, options.includeDrawingText);
    m_settings->setReviewNotesFrameLabels(options.animationFrames, options.includeSourceTimecode);
    setClipLeaders(dialog.changedLeaders());
    exportNotesPdfs(chosen, target, options, replace, dialog.openFolderWhenDone());
}

bool MainWindow::exportNotesPdfs(const QVector<QUuid>& clips, const QString& folder,
                                 const exporter::ReviewNotesOptions& options, bool replaceExisting,
                                 bool openFolderWhenDone)
{
    if (notesPdfInProgress() || folder.isEmpty()) return false;
    std::unique_ptr<NotesPdfBatch> batch = planNotesPdfs(clips, folder, options, replaceExisting);
    batch->openFolderWhenDone = openFolderWhenDone;
    if (batch->items.isEmpty()) {
        m_lastNotesBatchSaved.clear();
        m_lastNotesBatchFailed = batch->failed;
        return false;
    }
    m_notesBatch = std::move(batch);
    m_notesPdfProgress = new ExportProgressDialog(QStringLiteral("PDF"), tr("Exporting notes PDFs"),
                                                  QDir::toNativeSeparators(m_notesBatch->folder), this);
    m_notesPdfProgress->setWindowModality(Qt::NonModal);
    connect(m_notesPdfProgress, &ExportProgressDialog::canceled, this, [this] {
        if (!m_notesBatch) return;
        m_notesBatch->cancelRequested = true;
        if (m_notesPdfJob) m_notesPdfJob->cancel();
    });
    m_notesPdfProgress->show();
    updateTransportEnabled();
    startNextNotesPdf();
    return true;
}

std::unique_ptr<NotesPdfBatch> MainWindow::planNotesPdfs(const QVector<QUuid>& clips, const QString& folder,
                                                         const exporter::ReviewNotesOptions& options,
                                                         bool replaceExisting) const
{
    auto batch = std::make_unique<NotesPdfBatch>();
    batch->options = options;
    batch->folder = QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
    QSet<QString> taken; // repeated file names receive (2), (3)...
    const auto addFile = [&](NotesPdfBatch::Item item, const QString& base) {
        item.header = notesPdfHeader(item.sources, options);
        QString path = QDir(batch->folder).filePath(base + QStringLiteral(".pdf"));
        for (int n = 2; taken.contains(path.toCaseFolded()) || (!replaceExisting && QFileInfo::exists(path)); ++n)
            path = QDir(batch->folder).filePath(QStringLiteral("%1 (%2).pdf").arg(base).arg(n));
        taken.insert(path.toCaseFolded());
        item.outputPath = path;
        batch->items.append(std::move(item));
    };
    const auto addPdf = [&](NotesPdfBatch::Item item, const QString& base) {
        if (options.reviewerLayout != exporter::ReviewerLayout::SeparateFiles) {
            addFile(std::move(item), base);
            return;
        }
        QMap<QString, NotesPdfBatch::Item> byAuthor;
        for (const auto& source : std::as_const(item.sources)) {
            QMap<QString, annotation::SourceAnnotations> annotations;
            auto rows = exporter::ReviewNotesJob::reviewRows(source.spec.annotations, options);
            for (auto& frame : rows) {
                const auto author = frame.items.isEmpty() ? frame.notes.first().author : frame.items.first().author;
                annotations[author].setFrame(std::move(frame));
            }
            for (auto it = annotations.begin(); it != annotations.end(); ++it) {
                auto& copy = byAuthor[it.key()].sources.emplaceBack(source);
                copy.spec.annotations = std::move(it.value());
            }
        }
        for (auto it = byAuthor.begin(); it != byAuthor.end(); ++it) {
            const auto label = it.key().isEmpty() ? tr("(Anonymous)") : it.key();
            it->name = item.name + QStringLiteral(" · ") + label;
            // Reviewers are user input and may contain path separators, or
            // have names that collapse to the same spelling on Windows.
            QString suffix = safeImagePrefix(label).left(64);
            if (!suffix.isEmpty() && suffix.back().isHighSurrogate()) suffix.chop(1);
            addFile(std::move(it.value()), base + QLatin1Char('_') + safeImagePrefix(suffix));
        }
    };
    NotesPdfBatch::Item combined;
    const QSet<QUuid> chosen(clips.cbegin(), clips.cend());
    for (int index = 0; index < m_project->entries().size(); ++index) {
        const auto& entry = m_project->entries().at(index);
        if (!chosen.contains(entry.id)) continue;
        const auto name = entry.displayName.isEmpty() ? QFileInfo(entry.storedPath).fileName() : entry.displayName;
        auto spec = notesPdfSpec(entry);
        if (exporter::ReviewNotesJob::reviewers(spec.annotations, options).isEmpty()) {
            batch->failed.append(tr("%1: nothing to list").arg(name));
            continue;
        }
        if (entry.isMissing() || entry.availability == project::SourceAvailability::Error
            || !entry.source || spec.sourceA.metadata.effectiveFrameCount() <= 0) {
            batch->failed.append(tr("%1: the media cannot be read").arg(name));
            continue;
        }
        if (options.combineClips) {
            const auto label = QStringLiteral("#%1  %2").arg(index + 1, 3, 10, QLatin1Char('0')).arg(name);
            combined.sources.append({std::move(spec), footageFor(entry), label});
        } else {
            NotesPdfBatch::Item item;
            item.name = name;
            const bool customStem = options.reviewerLayout == exporter::ReviewerLayout::SeparateFiles
                && !options.outputPath.isEmpty() && chosen.size() == 1;
            const auto base = customStem ? QFileInfo(options.outputPath).completeBaseName()
                                         : exportBaseName(spec.sourceA) + QStringLiteral("_review_notes");
            item.sources.append({std::move(spec), footageFor(entry), {}});
            addPdf(std::move(item), base);
        }
    }
    if (!combined.sources.isEmpty()) {
        combined.name = tr("Playlist · %n clip(s)", nullptr, int(combined.sources.size()));
        const auto project = QFileInfo(m_project->filePath()).completeBaseName();
        const auto base = project.isEmpty() ? QStringLiteral("playlist_review_notes")
                                            : project + QStringLiteral("_playlist_review_notes");
        addPdf(std::move(combined), base);
    }
    return batch;
}

void MainWindow::startNextNotesPdf()
{
    if (!m_notesBatch) return;
    if (m_notesBatch->cancelRequested) { finishNotesPdfBatch(true); return; }
    if (m_notesBatch->next >= m_notesBatch->items.size()) { finishNotesPdfBatch(false); return; }
    const int index = m_notesBatch->next;
    const int total = int(m_notesBatch->items.size());
    const NotesPdfBatch::Item& item = m_notesBatch->items.at(index);
    exporter::ReviewNotesOptions options = m_notesBatch->options;
    options.outputPath = item.outputPath;
    m_notesPdfJob = std::make_unique<exporter::ReviewNotesJob>(item.sources, item.header, options, this);
    if (m_notesPdfProgress) {
        m_notesPdfProgress->setLabelText(options.combineClips ? item.name
            : tr("Clip %1 of %2: %3").arg(index + 1).arg(total).arg(item.name));
        m_notesPdfProgress->setValue(100 * index / total);
    }
    connect(m_notesPdfJob.get(), &exporter::ReviewNotesJob::progress, this, [this, index, total](int percent) {
        if (m_notesPdfProgress) m_notesPdfProgress->setValue((100 * index + percent) / total);
    });
    // Each step joins the finished worker, then moves on from the event loop:
    // the job that is reporting is not replaced inside its own signal.
    const auto advance = [this] {
        m_notesPdfJob->wait();
        if (!m_notesBatch) return;
        ++m_notesBatch->next;
        QTimer::singleShot(0, this, &MainWindow::startNextNotesPdf);
    };
    connect(m_notesPdfJob.get(), &exporter::ReviewNotesJob::completed, this, [this, advance](const QString& path, int) {
        if (m_notesBatch) m_notesBatch->saved.append(path);
        advance();
    });
    connect(m_notesPdfJob.get(), &exporter::ReviewNotesJob::failed, this,
            [this, advance, name = item.name](const QString& message) {
        if (m_notesBatch) m_notesBatch->failed.append(QStringLiteral("%1: %2").arg(name, message));
        advance();
    });
    connect(m_notesPdfJob.get(), &exporter::ReviewNotesJob::cancelled, this, [this] {
        m_notesPdfJob->wait();
        if (m_notesBatch) finishNotesPdfBatch(true);
    });
    m_notesPdfJob->start();
}

void MainWindow::finishNotesPdfBatch(bool cancelled)
{
    if (!m_notesBatch) return;
    const std::unique_ptr<NotesPdfBatch> batch = std::move(m_notesBatch);
    m_lastNotesBatchSaved = batch->saved;
    m_lastNotesBatchFailed = batch->failed;
    if (m_notesPdfProgress) {
        m_notesPdfProgress->finish();
        m_notesPdfProgress->deleteLater();
        m_notesPdfProgress = nullptr;
    }
    updateTransportEnabled();
    const QString folder = QDir::toNativeSeparators(batch->folder);
    statusBar()->showMessage(cancelled
        ? tr("Export cancelled after %n PDF(s).", nullptr, int(batch->saved.size()))
        : tr("Exported %n notes PDF(s) to %1", nullptr, int(batch->saved.size())).arg(folder), 10000);
    if (!cancelled && !batch->failed.isEmpty())
        QMessageBox::warning(this, tr("Export Notes PDFs for Playlist"),
                             tr("These clips were not exported:\n\n%1").arg(batch->failed.join(QLatin1Char('\n'))));
    if (!cancelled && batch->openFolderWhenDone && !batch->saved.isEmpty()) {
        m_lastOpenedExport = batch->folder;
        if (!qEnvironmentVariableIsSet("ATK_NO_OPEN_EXPORTS")) // tests
            QDesktopServices::openUrl(QUrl::fromLocalFile(batch->folder));
    }
}

bool MainWindow::cancelExportForProjectChange()
{
    if (!exportInProgress() && !notesPdfInProgress()) return true;
    if (QMessageBox::question(this, tr("Export in Progress"),
        tr("Cancel the export before changing projects?"), QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No) != QMessageBox::Yes) return false;
    // Stop work, then join the worker, before the UI state it reports to goes.
    if (m_exportJob) { m_exportJob->cancel(); m_exportJob->wait(); }
    if (m_notesPdfJob) { m_notesPdfJob->cancel(); m_notesPdfJob->wait(); }
    if (m_notesBatch) { m_lastNotesBatchSaved = m_notesBatch->saved; m_notesBatch.reset(); }
    if (m_exportProgress) { m_exportProgress->finish(); m_exportProgress->deleteLater(); m_exportProgress = nullptr; }
    if (m_notesPdfProgress) { m_notesPdfProgress->finish(); m_notesPdfProgress->deleteLater(); m_notesPdfProgress = nullptr; }
    updateTransportEnabled();
    return true;
}

void MainWindow::showWelcomeIfFirstRun()
{
    const QString current = QString::fromLatin1(version::kString);
    if (m_settings->welcomeShownVersion() == current && m_settings->hasUpdateChoice()) {
        QTimer::singleShot(0, m_updates.get(), &UpdateNotifier::checkAtStartup);
        return;
    }
    m_settings->setWelcomeShownVersion(current);
    m_settings->sync();
    // Queued so the main window has painted before the dialog appears over it.
    QTimer::singleShot(0, this, [this] { showWelcome(true); });
}

void MainWindow::showWelcome(bool startup)
{
    const bool offer = !m_settings->hasUpdateChoice();
    auto* dialog = new WelcomeDialog(*m_commands, offer, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::finished, this, [this, dialog, offer, startup] {
        if (offer) {
            // The welcome can also be dismissed with Escape, Close or the guide button.
            m_settings->setAutomaticUpdatesEnabled(dialog->updateChecksSelected());
            m_settings->sync();
        }
        if (startup) m_updates->checkAtStartup();
    });
    dialog->open();
}

void MainWindow::chooseReferenceImage()
{
    if (m_pendingImage || m_viewer->isDrawing() || m_viewer->isPanning()) return;
    m_viewer->commitTextEdit();
    if (!canEditImage()) return;
    if (m_playback->isPlaying()) m_playback->pause();
    const auto generation = m_projectGeneration;
    const auto context = m_imagePasteContext;
    const QString path = QFileDialog::getOpenFileName(this, AnnotationToolbar::tr("Insert Image from File"),
        m_lastImageDirectory.isEmpty() ? m_lastMediaDirectory : m_lastImageDirectory,
        tr("Image Files (%1)").arg(globList(media::stillImageExtensions())));
    if (path.isEmpty() || generation != m_projectGeneration || context != m_imagePasteContext) return;
    m_lastImageDirectory = QFileInfo(path).absolutePath();
    startImageInsert(ImageInput::File, path);
}

bool MainWindow::targetsSequence(QWidget* host, const QPoint& point) const
{
    if (isShowingReviewLibrary() || !m_project->sequence()) return false;
    for (auto* target : {m_dropClips.data(), m_dropRoll.data()}) {
        if (target && target->parentWidget() == host && !target->isHidden() && target->geometry().contains(point))
            return target == m_dropRoll;
    }
    return host == this ? m_sources->mediaDropTarget(point) == SourcesPanel::DropTarget::Roll
                        : m_project->playingSequence();
}

void MainWindow::showMediaTargets(QWidget* host, const QPoint& point)
{
    // Children are transparent to the drag. The same hit test drives the
    // highlight and the drop even with the playlist dock closed.
    if (!m_dropClips || m_dropClips->isHidden()) {
        m_dropClips = dropLabel(host, QStringLiteral("DropAddClips"), tr("Add to playlist"));
        m_dropRoll = dropLabel(host, QStringLiteral("DropUpdateTakes"), tr("Update sequence takes"));
        QWidget* surface = host == this ? m_playerPage : host;
        const int width = std::min(244, std::max(1, (surface->width() - 24) / 2));
        const int height = std::max(54, 2 * m_dropClips->fontMetrics().height() + 12);
        const QPoint centre = surface->mapTo(host, QPoint(surface->width() / 2, 12));
        m_dropClips->setGeometry(QRect(centre - QPoint(width + 4, 0), QSize(width, height)));
        m_dropRoll->setGeometry(QRect(centre + QPoint(4, 0), QSize(width, height)));
        for (auto* label : {m_dropClips.data(), m_dropRoll.data()}) {
            label->show();
            label->raise();
        }
    }
    const bool roll = targetsSequence(host, point);
    if (host == this && m_sources->isVisible())
        m_sources->showDropTarget(roll ? SourcesPanel::DropTarget::Roll : SourcesPanel::DropTarget::Clips);
    for (auto* label : {m_dropClips.data(), m_dropRoll.data()}) {
        const bool active = roll == (label == m_dropRoll);
        if (!label->styleSheet().isEmpty() && label->property("target").toBool() == active) continue;
        label->setProperty("target", active);
        label->setStyleSheet(QStringLiteral("background:%1; color:%2; border:2px solid %3; border-radius:6px;")
            .arg((active ? theme::accentMuted() : theme::controlHover()).name(), theme::textPrimary().name(),
                 (active ? theme::accent() : theme::controlHover()).name()));
    }
}

void MainWindow::clearMediaTargets()
{
    if (m_dropEdit) m_dropEdit->hide();
    if (m_dropClips) m_dropClips->hide();
    if (m_dropRoll) m_dropRoll->hide();
    m_sources->showDropTarget(SourcesPanel::DropTarget::None);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    handleFileDrag(this, event);
}

void MainWindow::handleFileDrag(QWidget* host, QDragEnterEvent* event)
{
    clearMediaTargets();
    if (!(event->possibleActions() & Qt::CopyAction)) { event->ignore(); return; }
    const auto* mime = event->mimeData();
    if (!droppedSingleFile(mime, project::ProjectSerializer::fileExtension()).isEmpty()) {
        if (m_openingProject || m_viewer->isDrawing()) { event->ignore(); return; }
    } else if (const auto target = droppedEdit(mime).target(m_project->playingSequence(), m_playback->hasMedia());
               target != DroppedEdit::None) {
        if (target == DroppedEdit::Markers && !m_commands->action(CommandId::ImportEdl)->isEnabled()) {
            event->ignore();
            return;
        }
        const auto text = target == DroppedEdit::Sequence ? tr("Drop to set up sequence review")
            : target == DroppedEdit::EditAudio ? tr("Drop to set up edit audio for individual shots")
            : tr("Drop to create footage markers from the EDL");
        m_dropEdit = dropLabel(host, QStringLiteral("DropEditTarget"), text);
        m_dropEdit->setStyleSheet(QStringLiteral("background:%1; color:%2; border:2px solid %3; border-radius:6px;")
            .arg(theme::accentMuted().name(), theme::textPrimary().name(), theme::accent().name()));
        auto* surface = host == this && !isShowingReviewLibrary() ? m_playerPage : host;
        const int width = std::clamp(m_dropEdit->fontMetrics().horizontalAdvance(text) + 36, 1,
                                     std::max(1, surface->width() - 24));
        m_dropEdit->resize(width, std::max(48, m_dropEdit->heightForWidth(width) + 16));
        m_dropEdit->move(surface->mapTo(host, QPoint((surface->width() - width) / 2, 12)));
        m_dropEdit->show();
        m_dropEdit->raise();
    } else if (droppedSingleFile(mime, QStringLiteral("atkmix")).isEmpty()) {
        bool hasFolder = false;
        const auto paths = droppedMediaPaths(mime, &hasFolder);
        if (paths.isEmpty()) { event->ignore(); return; }
        if (!isShowingReviewLibrary() && m_project->sequence() && canImportRoll(paths, hasFolder))
            showMediaTargets(host, event->position().toPoint());
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

void MainWindow::dragLeaveEvent(QDragLeaveEvent* event)
{
    clearMediaTargets();
    QMainWindow::dragLeaveEvent(event);
}

void MainWindow::dragMoveEvent(QDragMoveEvent* event)
{
    // Only a drag already accepted on entry reaches the window. Keep the
    // copy cursor even when Shift changes in flight, without probing paths
    // on every mouse move. Internal playlist moves stay in the list view.
    if (event->mimeData()->hasUrls() && (event->possibleActions() & Qt::CopyAction)) {
        if (m_dropClips && !m_dropClips->isHidden())
            showMediaTargets(m_dropClips->parentWidget(), event->position().toPoint());
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        QMainWindow::dragMoveEvent(event);
    }
}

void MainWindow::dropEvent(QDropEvent* event)
{
    handleFileDrop(this, event);
}

void MainWindow::handleFileDrop(QWidget* host, QDropEvent* event)
{
    const bool roll = targetsSequence(host, event->position().toPoint());
    clearMediaTargets();
    // Reading local files must never signal a move to Explorer, even with Shift.
    if (!(event->possibleActions() & Qt::CopyAction)) { event->ignore(); return; }
    event->setDropAction(Qt::CopyAction);
    const auto path = droppedSingleFile(event->mimeData(), project::ProjectSerializer::fileExtension());
    if (!path.isEmpty()) {
        if (m_openingProject || m_viewer->isDrawing()) {
            event->ignore();
            return;
        }
        event->accept();
        // Let Explorer finish the drag before entering a modal save/open dialog.
        QMetaObject::invokeMethod(this, [this, path, generation = m_projectGeneration] {
            if (generation != m_projectGeneration || m_openingProject || m_viewer->isDrawing()) return;
            if (isVideoFullScreen()) exitVideoFullScreen();
            if (confirmDiscardChanges()) openProjectFile(path);
        }, Qt::QueuedConnection);
        return;
    }
    const auto mix = droppedSingleFile(event->mimeData(), QStringLiteral("atkmix"));
    if (!mix.isEmpty()) {
        event->accept();
        if (m_project->playingSequence()) {
            configureSequence(EditReviewProfile::fromSequence(*m_project->sequence()));
            if (auto* setup = qobject_cast<EditReviewDialog*>(m_sequenceDialog.data())) setup->loadFile(mix);
        } else m_editReview->loadSetup(mix);
        return;
    }
    const auto edit = droppedEdit(event->mimeData());
    const auto target = edit.target(m_project->playingSequence(), m_playback->hasMedia());
    if (target == DroppedEdit::Sequence) {
        event->accept();
        auto profile = m_editReview->profile();
        if (profile.edls != edit.edls) profile.otherAudio.clear();
        profile.edls = edit.edls;
        profile.guide.clear();
        profile.startTC.clear();
        profile.offset48k = 0;
        configureSequence(profile, edit.sources);
        return;
    }
    if (target == DroppedEdit::EditAudio) {
        event->accept();
        m_editReview->selectEdit(edit.edls, edit.sources);
        return;
    }
    if (target == DroppedEdit::Markers) {
        if (!m_commands->action(CommandId::ImportEdl)->isEnabled()) { event->ignore(); return; }
        event->accept();
        importEdl(edit.edls);
        return;
    }
    bool hasFolder = false;
    const QStringList paths = droppedMediaPaths(event->mimeData(), &hasFolder);
    if (paths.isEmpty()) { event->ignore(); return; }
    if (hasFolder || (roll && canImportRoll(paths, hasFolder))) {
        event->accept();
        const bool recursive = hasFolder && event->modifiers().testFlag(Qt::ShiftModifier);
        if (roll) importSequenceRoll(paths, recursive);
        else addPlaylistFolders(paths, recursive);
        return;
    }
    // A single picture on the drawing surface is a reference. Playlists,
    // mixed drops and sequences retain the normal media import behaviour.
    if (m_viewer->annotateMode() && m_viewer->isVisible() && m_viewer->window() == host
        && paths.size() == 1 && event->mimeData()->urls().size() == 1 && media::isStillImagePath(paths.first())) {
        const QPointF point = m_viewer->mapFrom(host, event->position());
        if (QRectF(m_viewer->rect()).contains(point)) {
            // Do not fall through to media import during a gesture, an edit
            // or a pending load. Explorer must never see a successful move.
            if (m_pendingImage || !canEditImage()
                || !m_viewer->transform().imageRect().contains(point)) {
                event->ignore();
                return;
            }
            event->accept();
            startImageInsert(ImageInput::File, paths.first(), m_viewer->widgetToNormalized(point));
            return;
        }
    }
    event->accept();
    m_lastMediaDirectory = QFileInfo(paths.first()).absolutePath();
    addMediaFiles(paths);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_viewer && event->type() == QEvent::ContextMenu && m_project->sequence()
        && sequenceContextMenu(static_cast<QContextMenuEvent*>(event)->globalPos())) return true;
    if (watched == m_videoFullscreenWindow) {
        // The detached viewer belongs to another top-level window.
        switch (event->type()) {
        case QEvent::DragEnter: handleFileDrag(m_videoFullscreenWindow, static_cast<QDragEnterEvent*>(event)); return true;
        case QEvent::DragMove: dragMoveEvent(static_cast<QDragMoveEvent*>(event)); return true;
        case QEvent::DragLeave: clearMediaTargets(); return true;
        case QEvent::Drop: handleFileDrop(m_videoFullscreenWindow, static_cast<QDropEvent*>(event)); return true;
        default: break;
        }
    }
    if (watched == m_viewer || watched == m_annotationToolbar) {
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::Move:
        case QEvent::Show:
        case QEvent::Hide:
            placeBrushSizePill();
            break;
        default:
            break;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::placeBrushSizePill()
{
    if (!m_brushSizePill) return;
    // Shown with the drawing tools, over the viewer's left edge and centred on
    // it, as long as the viewer has room for it.
    const QRect viewer = m_viewer->geometry();
    const QSize size = m_brushSizePill->sizeHint();
    const bool show = m_annotationToolbar->isVisibleTo(this) && m_viewer->isVisibleTo(this)
        && viewer.height() >= size.height() + 2 * theme::metrics::spacingLarge;
    if (show) {
        m_brushSizePill->resize(size);
        m_brushSizePill->move(viewer.left() + theme::metrics::spacingLarge,
                              viewer.top() + (viewer.height() - size.height()) / 2);
        m_brushSizePill->raise();
    }
    m_brushSizePill->setVisible(show);
}

void MainWindow::refreshUpdateNotice()
{
    if (m_updates) m_updates->setSuppressed(isFullScreen() || isVideoFullScreen() || m_playback->isPlaying());
}

void MainWindow::changeEvent(QEvent* event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) refreshUpdateNotice();
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (isVideoFullScreen()) exitVideoFullScreen();
    if (!cancelExportForProjectChange()) { event->ignore(); return; }
    if (!confirmDiscardChanges()) { event->ignore(); return; }
    m_updates->cancel();
    cancelRelink();
    m_userGuide.reset();
    saveApplicationLayout();
    event->accept();
}

bool MainWindow::isVideoFullScreen() const
{
    return m_videoFullscreenWindow && m_videoFullscreenWindow->isVisible();
}

void MainWindow::enterVideoFullScreen()
{
    QAction* action = m_commands->action(CommandId::ToggleVideoFullScreen);
    if (isVideoFullScreen() || !m_playback->hasMedia()) {
        if (action) {
            QSignalBlocker blocker(action);
            action->setChecked(isVideoFullScreen());
        }
        return;
    }

    const bool composite = isComparisonActive()
        && m_compare->layout() != playback::CompareLayout::SideBySide
        && m_compare->layout() != playback::CompareLayout::Stacked;
    m_fullscreenPresentation = isComparisonActive()
        ? static_cast<QWidget*>(composite ? static_cast<QWidget*>(m_compareComposite)
                                         : static_cast<QWidget*>(m_compareSplitter))
        : static_cast<QWidget*>(m_viewer);
    // Resolve the monitor while the picture is still in its original layout.
    // The main window and the clicked pane can straddle different screens.
    QScreen* targetScreen = m_videoFullScreenClick
        ? QGuiApplication::screenAt(*m_videoFullScreenClick) : nullptr;
    if (!targetScreen) {
        const QPoint center = m_fullscreenPresentation->rect().center();
        targetScreen = QGuiApplication::screenAt(m_fullscreenPresentation->mapToGlobal(center));
    }
    if (!targetScreen) targetScreen = m_fullscreenPresentation->screen();
    m_normalViewerTransform = m_viewer->transform();
    m_normalViewerBTransform = m_viewerB->transform();
    m_normalCompositeTransform = m_compareComposite->transform();
    m_normalViewerSize = m_fullscreenPresentation->size();
    if (isComparisonActive()) m_compareLayout->removeWidget(m_fullscreenPresentation);
    else m_centralLayout->removeWidget(m_viewer);

    if (!m_videoFullscreenWindow) {
        m_videoFullscreenWindow = new VideoFullscreenWindow(this);
        if (m_displayColor) m_displayColor->watch(m_videoFullscreenWindow);
        m_videoFullscreenWindow->setAcceptDrops(true);
        m_videoFullscreenWindow->installEventFilter(this);
        m_videoFullscreenWindow->installCommandActions(m_commands->allActions());
        connect(m_videoFullscreenWindow, &VideoFullscreenWindow::exitRequested,
                this, &MainWindow::exitVideoFullScreen);
    }

    m_viewer->setVideoOnlyPresentation(true);
    m_viewerB->setVideoOnlyPresentation(true);
    m_compareComposite->setVideoOnlyPresentation(true);
    m_videoFullscreenWindow->hostPresentation(m_fullscreenPresentation);
    if (composite) m_compareComposite->fitImage();
    else { m_viewer->fitImage(); if (isComparisonActive()) m_viewerB->fitImage(); }
    m_videoFullscreenWindow->showOnScreen(targetScreen);
    refreshUpdateNotice();
    m_videoFullscreenWindow->activateWindow();
    m_fullscreenPresentation->setFocus(Qt::ShortcutFocusReason);

    if (action) {
        QSignalBlocker blocker(action);
        action->setChecked(true);
    }
}

void MainWindow::exitVideoFullScreen()
{
    QAction* action = m_commands ? m_commands->action(CommandId::ToggleVideoFullScreen) : nullptr;
    if (!isVideoFullScreen()) {
        if (action) {
            QSignalBlocker blocker(action);
            action->setChecked(false);
        }
        return;
    }

    m_videoFullscreenWindow->releasePresentation();
    m_videoFullscreenWindow->hide();
    refreshUpdateNotice();
    if (isComparisonActive()) {
        m_fullscreenPresentation->setParent(m_compareHost);
        m_compareLayout->insertWidget(1, m_fullscreenPresentation, 1);
    } else {
        m_viewer->setParent(m_playerPage);
        m_centralLayout->insertWidget(0, m_viewer, 1);
    }
    m_fullscreenPresentation->resize(m_normalViewerSize);
    m_centralLayout->activate();
    m_viewer->setVideoOnlyPresentation(false);
    m_viewerB->setVideoOnlyPresentation(false);
    m_compareComposite->setVideoOnlyPresentation(false);
    m_viewer->restoreTransform(m_normalViewerTransform);
    m_viewerB->restoreTransform(m_normalViewerBTransform);
    m_compareComposite->restoreTransform(m_normalCompositeTransform);
    m_viewer->show();
    m_fullscreenPresentation->show();
    m_fullscreenPresentation = nullptr;
    activateWindow();

    if (action) {
        QSignalBlocker blocker(action);
        action->setChecked(false);
    }
}

bool MainWindow::isComparisonActive() const
{
    return m_compare && m_compare->isActive();
}

void MainWindow::updateComparisonToggle()
{
    const int a = m_project->activeIndex();
    const auto state = m_playback->state();
    // Use the same A and B as enterComparison(). Keep the exit available
    // while a different source is loading in an existing comparison.
    m_commands->action(CommandId::ToggleComparison)->setEnabled(isComparisonActive()
        || (m_playback->hasMedia() && state != playback::PlayerState::Loading
            && state != playback::PlayerState::Error && sourceUsableForComparison(a)
            && defaultComparisonBIndex(a) >= 0));
}

bool MainWindow::sourceUsableForComparison(int index) const
{
    return index >= 0 && index < m_project->entries().size()
        && m_project->entries().at(index).canOpen();
}

int MainWindow::defaultComparisonBIndex(int sourceAIndex) const
{
    for (int i = sourceAIndex + 1; i < m_project->entries().size(); ++i)
        if (sourceUsableForComparison(i)) return i;
    for (int i = sourceAIndex - 1; i >= 0; --i)
        if (sourceUsableForComparison(i)) return i;
    return -1;
}

void MainWindow::enterComparison(QUuid preferred)
{
    QAction* toggle = m_commands->action(CommandId::ToggleComparison);
    if (isComparisonActive()) return;
    // Drawing targets one source's frames; comparison shows two.
    if (m_viewer->annotateMode()) setAnnotateMode(false);
    if (isVideoFullScreen()) exitVideoFullScreen();
    const int a = m_project->activeIndex();
    int b = preferred.isNull() ? defaultComparisonBIndex(a) : m_project->indexForId(preferred);
    const auto previous = m_comparisonChoices.value(m_project->currentSourceId());
    const int remembered = m_project->indexForId(previous.b);
    const bool resume = preferred.isNull() && remembered != a && sourceUsableForComparison(remembered);
    if (resume) {
        b = remembered;
    } else if (preferred.isNull() && sourceUsableForComparison(a) && b >= 0) {
        const auto& entries = m_project->entries();
        const auto& current = entries.at(a).source->filePath();
        for (int i = 1; i < entries.size(); ++i) {
            const int candidate = int((a + i) % entries.size());
            if (sourceUsableForComparison(candidate)
                && timeline::EditReview::sameShot(current, entries.at(candidate).source->filePath())) {
                b = candidate;
                break;
            }
        }
    }
    if (!sourceUsableForComparison(a) || !sourceUsableForComparison(b)
        || !m_compare->setSources(m_project->entries().at(a).id, m_project->entries().at(b).id)) {
        if (toggle) { QSignalBlocker blocker(toggle); toggle->setChecked(false); }
        statusBar()->showMessage(tr("A/B Comparison requires two available media sources."), 5000);
        return;
    }

    m_compare->setActive(true);
    m_compareComposite->setFrameA(m_playback->currentVideoFrame());
    m_compare->setSourceBOffsetUs(resume ? previous.offsetUs : 0);
    const bool external = resume && !previous.external.isEmpty() && QFileInfo::exists(previous.external);
    m_compare->setExternalAudioPath(external ? previous.external : QString());
    m_compare->setExternalAudioOffsetUs(external ? previous.externalOffsetUs : 0);
    auto audio = m_editReview->enabled() ? playback::CompareAudioMode::EditMix : playback::CompareAudioMode::SourceA;
    if (resume && previous.audio != playback::CompareAudioMode::EditMix
        && (previous.audio != playback::CompareAudioMode::External || external))
        audio = previous.audio;
    m_compare->setAudioMode(audio);
    m_compare->setActivePane(playback::ComparePane::A);
    m_centralLayout->removeWidget(m_viewer);
    m_compareSplitter->insertWidget(0, m_viewer);
    m_compareSplitter->setSizes({1, 1});
    m_centralLayout->insertWidget(0, m_compareHost, 1);
    m_compareHost->show();
    m_compareLane = std::make_unique<playback::CompareVideoLane>();
    connect(m_compareLane.get(), &playback::CompareVideoLane::frameChanged,
            m_viewerB, &ViewerWidget::setFrame);
    connect(m_compareLane.get(), &playback::CompareVideoLane::frameChanged,
            m_compareComposite, &ComparisonCompositeWidget::setFrameB);
    connect(m_compareLane.get(), &playback::CompareVideoLane::loadingChanged, this,
            [this](bool loading) { if (loading) m_viewerB->setLoading(); });
    connect(m_compareLane.get(), &playback::CompareVideoLane::readyChanged, this,
            [this](bool ready) {
                if (!m_compareLane) return;
                if (!ready) {
                    m_editReview->setCompanion(nullptr);
                    return;
                }
                const auto& metadata = m_compareLane->metadata();
                if (!acceptOpenedMovie(m_compareLane->sourceId(), metadata)) return;
                m_viewerB->setSourceAspectRatio(metadata.resolution.height() > 0
                    ? static_cast<double>(metadata.resolution.width()) * metadata.pixelAspectRatio
                        / metadata.resolution.height() : 0.0);
                m_viewerB->resetNavigationToFit();
                matchComparisonEdit();
                refreshFootageCounter();
            });
    connect(m_compareLane.get(), &playback::CompareVideoLane::errorOccurred, this,
            [this](const QString& message) { m_viewerB->setError(message); });
    openComparisonSourceB();
    if (resume && audio != playback::CompareAudioMode::EditMix) applyComparisonAudioMode(audio);
    refreshComparisonUi();
    setComparisonLayout(m_compare->layout());
    if (toggle) { QSignalBlocker blocker(toggle); toggle->setChecked(true); }
    updateTransportEnabled();
}

void MainWindow::rememberComparison()
{
    if (!isComparisonActive()) return;
    if (sourceUsableForComparison(m_project->indexForId(m_compare->sourceAId()))
        && sourceUsableForComparison(m_project->indexForId(m_compare->sourceBId()))) {
        m_comparisonChoices.insert(m_compare->sourceAId(), ComparisonChoice{
            m_compare->sourceBId(), m_compare->sourceBOffsetUs(), m_compare->audioMode(),
            m_compare->externalAudioPath(), m_compare->externalAudioOffsetUs()});
    }
}

void MainWindow::exitComparison()
{
    if (!isComparisonActive()) return;
    rememberComparison();
    if (isVideoFullScreen()) exitVideoFullScreen();
    m_playback->clearComparisonAudioSource();
    if (!m_playback->hasEditReview())
        m_playback->clearComparisonWaveformSource(m_compare->generation());
    m_compareLane.reset();
    m_timelineWidget->setComparisonOverlap({-1, -1});
    m_compareBar->setCoverage(0, {-1, -1});
    m_compareHost->hide();
    m_centralLayout->removeWidget(m_compareHost);
    m_viewer->setParent(m_playerPage);
    m_centralLayout->insertWidget(0, m_viewer, 1);
    m_viewer->setCornerLabel(QString());
    m_viewer->setStyleSheet(QString());
    m_viewerB->setStyleSheet(QString());
    m_viewerB->clear();
    m_compareComposite->setFrameA({});
    m_compareComposite->setFrameB({});
    m_compare->setActive(false);
    m_editReview->setCompanion(nullptr);
    m_editReview->setSuspended(false);
    m_commands->action(CommandId::TogglePrecisionDither)->setEnabled(true);
    if (QAction* toggle = m_commands->action(CommandId::ToggleComparison)) {
        QSignalBlocker blocker(toggle); toggle->setChecked(false);
    }
    updateTransportEnabled();
}

void MainWindow::setComparisonLayout(playback::CompareLayout layout)
{
    if (!m_compareSplitter) return;
    const bool dual = layout == playback::CompareLayout::SideBySide
        || layout == playback::CompareLayout::Stacked;
    // The wipe, blend and difference views deliberately operate on the
    // original comparison buffers, shared with export.
    m_commands->action(CommandId::TogglePrecisionDither)->setEnabled(!isComparisonActive() || dual);
    m_compareSplitter->setVisible(dual);
    m_compareComposite->setVisible(!dual);
    if (dual) {
        m_compareSplitter->setOrientation(layout == playback::CompareLayout::SideBySide
            ? Qt::Horizontal : Qt::Vertical);
        m_compareSplitter->setSizes({1, 1});
    } else {
        m_compareComposite->setMode(layout);
    }
    for (auto pair : {std::pair{CommandId::CompareSideBySide, playback::CompareLayout::SideBySide},
                      std::pair{CommandId::CompareStacked, playback::CompareLayout::Stacked},
                      std::pair{CommandId::CompareWipe, playback::CompareLayout::Wipe},
                      std::pair{CommandId::CompareBlend, playback::CompareLayout::Blend},
                      std::pair{CommandId::CompareDifference, playback::CompareLayout::Difference}}) {
        QAction* action = m_commands->action(pair.first); QSignalBlocker blocker(action);
        action->setChecked(layout == pair.second);
    }
    refreshComparisonUi();
}

bool MainWindow::selectComparisonSourceA(const QUuid& id)
{
    if (!isComparisonActive() || id.isNull() || id == m_compare->sourceBId()) {
        refreshComparisonUi();
        return false;
    }
    const int index = m_project->indexForId(id);
    rememberComparison();
    if (!sourceUsableForComparison(index)
        || !m_compare->setSources(id, m_compare->sourceBId())) {
        refreshComparisonUi();
        return false;
    }
    activatePlaylistIndex(index, m_playback->isPlaying());
    refreshComparisonUi();
    return m_compare->sourceAId() == id && m_project->currentSourceId() == id;
}

bool MainWindow::selectComparisonSourceB(const QUuid& id)
{
    if (!isComparisonActive() || id.isNull() || id == m_compare->sourceAId()) {
        refreshComparisonUi(); return false;
    }
    const int index = m_project->indexForId(id);
    if (!sourceUsableForComparison(index)) { refreshComparisonUi(); return false; }
    const QUuid previous = m_compare->sourceBId();
    if (!m_compare->setSources(m_compare->sourceAId(), id)) {
        refreshComparisonUi();
        return false;
    }
    if (previous != id) m_compare->setSourceBOffsetUs(0);
    openComparisonSourceB();
    if (m_compare->audioMode() == playback::CompareAudioMode::SourceB)
        applyComparisonAudioMode(playback::CompareAudioMode::SourceB);
    refreshComparisonUi();
    return m_compare->sourceBId() == id;
}

void MainWindow::openComparisonSourceB()
{
    if (!isComparisonActive() || !m_compareLane) return;
    m_timelineWidget->setComparisonOverlap({-1, -1});
    m_compareBar->setCoverage(0, {-1, -1});
    syncDisplayInputs();
    m_compareComposite->setFrameB({});
    const int index = m_project->indexForId(m_compare->sourceBId());
    if (!sourceUsableForComparison(index)) return;
    const auto& entry = m_project->entries().at(index);
    // Without a playback range, the lane runs to the last frame it finds when
    // it opens the file. The playlist's probe may not have finished yet, and
    // its frame count of 0 would hold B on its first frame (any offset).
    const qint64 start = entry.playbackRange.enabled ? entry.playbackRange.startFrame : 0;
    const qint64 end = entry.playbackRange.enabled ? entry.playbackRange.endFrame : -1;
    m_viewerB->setCornerLabel(tr("B\n%1").arg(entry.displayName));
    m_compareLane->open(entry.id, entry.source, start, end);
}

void MainWindow::matchComparisonEdit()
{
    const bool ready = m_compareLane && m_compareLane->isReady()
        && m_compareLane->sourceId() == m_compare->sourceBId();
    m_editReview->setCompanion(ready ? &m_compareLane->metadata() : nullptr);
    if (ready) synchronizeComparison(m_playback->currentVideoFrame());
}

void MainWindow::synchronizeComparison(const media::VideoFrame& sourceAFrame)
{
    if (!isComparisonActive() || !m_compareLane || !m_compareLane->isReady()
        || m_compareLane->sourceId() != m_compare->sourceBId() || !sourceAFrame.isValid()) return;
    const int bIndex = m_project->indexForId(m_compare->sourceBId());
    if (!sourceUsableForComparison(bIndex)) return;
    const bool edit = m_compare->audioMode() == playback::CompareAudioMode::EditMix && m_playback->hasEditReview()
        && m_compareLane->synchronizeToEdit(m_editReview->companionPath(), m_playback->editPosition(),
                                           framesForOffsetUs(m_compare->sourceBOffsetUs()));
    QPair<qint64, qint64> common{-1, -1};
    if (!edit) {
        const auto& meta = m_playback->metadata();
        const auto first = m_timeline->effectiveStartFrame();
        const auto offset = m_compare->sourceBOffsetUs();
        m_compareLane->synchronizeToSourceFrame(sourceAFrame, meta, first, offset);
        // Variable timestamps and nonlinear edit paths have no single CFR interval.
        if (!meta.variableTimingHint && meta.frameRate.isValid())
            common = m_compareLane->overlap(meta.frameRate, first, m_timeline->effectiveEndFrame(), offset);
    }
    m_compareBar->setCoverage(m_compareLane->heldEdge(), common);
    m_timelineWidget->setComparisonOverlap(common);
}

void MainWindow::refreshComparisonUi()
{
    if (!isComparisonActive()) return;
    refreshSequenceAudio();
    m_compareBar->refresh(m_compare->sourceAId(), m_compare->sourceBId());
    const int a = m_project->indexForId(m_compare->sourceAId());
    if (a >= 0) m_viewer->setCornerLabel(tr("A\n%1").arg(m_project->entries().at(a).displayName));
    const int b = m_project->indexForId(m_compare->sourceBId());
    const bool aAudio = a >= 0 && m_project->entries().at(a).source
        && m_project->entries().at(a).source->metadata().hasAudio;
    const bool bAudio = b >= 0 && m_project->entries().at(b).source
        && m_project->entries().at(b).source->metadata().hasAudio;
    m_compareBar->setAudioState(m_compare->audioMode(), m_compare->externalAudioPath(),
                                aAudio, bAudio);
    m_compareBar->setComparisonState(m_compare->layout(),
        framesForOffsetUs(m_compare->sourceBOffsetUs()),
        framesForOffsetUs(m_compare->externalAudioOffsetUs()),
        m_compare->wipePosition(), m_compare->blendAmount(),
        !m_compare->externalAudioPath().isEmpty());
    updateExternalAudioActions();
}

qint64 MainWindow::offsetUsForFrames(int frames) const
{
    const qint64 magnitude = playback::CompareSession::frameTimeUs(
        std::abs(static_cast<qint64>(frames)), m_playback->metadata().frameRate);
    return frames < 0 ? -magnitude : magnitude;
}

int MainWindow::framesForOffsetUs(qint64 offsetUs) const
{
    const auto& rate = m_playback->metadata().frameRate;
    if (!rate.isValid()) return 0;
    const long double frames = static_cast<long double>(offsetUs) * rate.numerator
        / (static_cast<long double>(rate.denominator) * 1'000'000.0L);
    return static_cast<int>(std::llround(frames));
}

void MainWindow::setSourceBOffsetFrames(int frames)
{
    if (!isComparisonActive()) return;
    m_compare->setSourceBOffsetUs(offsetUsForFrames(frames));
    synchronizeComparison(m_playback->currentVideoFrame());
    reanchorComparisonFollowers(true);
    refreshComparisonUi();
}

void MainWindow::setExternalAudioOffsetFrames(int frames)
{
    if (!isComparisonActive() || m_compare->externalAudioPath().isEmpty()) return;
    m_compare->setExternalAudioOffsetUs(offsetUsForFrames(frames));
    reanchorComparisonFollowers(true);
    refreshComparisonUi();
}

void MainWindow::reanchorComparisonFollowers(bool waveformMappingOnly)
{
    if (!isComparisonActive()) return;
    const auto mode = m_compare->audioMode();
    if (mode != playback::CompareAudioMode::SourceB && mode != playback::CompareAudioMode::External)
        return;
    QString path; qint64 providerOriginUs = 0; bool hasAudio = false;
    QByteArray identity;
    if (mode == playback::CompareAudioMode::SourceB) {
        const int index = m_project->indexForId(m_compare->sourceBId());
        if (!sourceUsableForComparison(index)) return;
        const auto& entry = m_project->entries().at(index);
        path = entry.source ? entry.source->filePath() : QString();
        hasAudio = entry.source && entry.source->metadata().hasAudio;
        identity = m_compareLane && m_compareLane->isReady() && m_compareLane->sourceId() == entry.id
            ? m_compareLane->metadata().fileIdentity : entry.source->metadata().fileIdentity;
        const qint64 start = entry.playbackRange.enabled ? entry.playbackRange.startFrame : 0;
        providerOriginUs = playback::CompareSession::frameTimeUs(
            start, entry.source->metadata().frameRate) + m_compare->sourceBOffsetUs();
    } else {
        path = m_compare->externalAudioPath();
        hasAudio = !path.isEmpty();
        providerOriginUs = m_compare->externalAudioOffsetUs();
    }
    const qint64 masterOriginUs = playback::CompareSession::frameTimeUs(
        m_timeline->effectiveStartFrame(), m_playback->metadata().frameRate);
    m_playback->setComparisonAudioSource(path, providerOriginUs, masterOriginUs, hasAudio, identity);
    if (waveformMappingOnly) {
        m_playback->updateComparisonWaveformMapping(providerOriginUs - masterOriginUs,
                                                    m_compare->generation());
    } else {
        m_playback->setComparisonWaveformSource(path, hasAudio, providerOriginUs,
                                                masterOriginUs, m_compare->generation(), identity);
    }
}

void MainWindow::applyComparisonAudioMode(playback::CompareAudioMode mode)
{
    if (!isComparisonActive()) return;
    if (mode == playback::CompareAudioMode::EditMix) {
        // reviewStarting commits the change only after a usable setup is
        // accepted. Cancelling the dialog leaves the old provider intact.
        if (!m_editReview->enabled()) m_editReview->setReviewEnabled(true);
        refreshComparisonUi();
        return;
    }
    const bool resume = m_editReview->enabled() && m_playback->isPlaying();
    m_compare->setAudioMode(mode);
    if (m_editReview->enabled()) m_editReview->setSuspended(true);
    if (mode == playback::CompareAudioMode::SourceA) {
        m_playback->clearComparisonAudioSource();
        m_playback->clearComparisonWaveformSource(m_compare->generation());
    } else {
        reanchorComparisonFollowers(false);
    }
    if (resume && !m_playback->isPlaying()) m_playback->play();
    refreshComparisonUi();
}

void MainWindow::loadExternalAudio()
{
    if (!isComparisonActive()) return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Load External Audio"), QString(),
        tr("Audio and Media (*.wav *.mp3 *.m4a *.aac *.flac *.ogg *.opus *.mp4 *.mov);;All Files (*)"));
    if (path.isEmpty()) return;
    QString error;
    if (!media::CompareAudioWorker::validateSource(path, &error)) {
        QMessageBox::warning(this, tr("External Audio"),
                             tr("The selected file does not contain a usable audio stream."));
        return;
    }
    m_compare->setExternalAudioPath(path);
    m_compare->setExternalAudioOffsetUs(0);
    applyComparisonAudioMode(playback::CompareAudioMode::External);
}

void MainWindow::clearExternalAudio()
{
    if (!isComparisonActive()) return;
    m_compare->setExternalAudioPath(QString());
    m_compare->setExternalAudioOffsetUs(0);
    if (m_compare->audioMode() == playback::CompareAudioMode::External)
        applyComparisonAudioMode(playback::CompareAudioMode::External);
    else refreshComparisonUi();
}

ViewerWidget* MainWindow::activeViewer() const
{
    return isComparisonActive() && m_compare->activePane() == playback::ComparePane::B
        ? m_viewerB : m_viewer;
}

api::ApiResponse MainWindow::handleApiApplicationCommand(
    const QString& command, const QJsonObject& params)
{
    const auto fail = [](const QString& message) { return api::ApiResponse::failure(message); };
    const auto localFile = [&](const QString& key, bool mustExist, QString* out) {
        const QJsonValue value = params.value(key);
        if (!value.isString() || value.toString().isEmpty()) return false;
        const QString path = value.toString();
        const QFileInfo info(path);
        if (!info.isAbsolute() || path.contains(QStringLiteral("://"))) return false;
        if (mustExist && (!info.exists() || !info.isFile())) return false;
        *out = info.absoluteFilePath();
        return true;
    };
    const auto readImageOptions = [&](exporter::ExportSpec& spec) -> QString {
        const bool sequence = spec.kind == exporter::ExportKind::ImageSequence;
        const auto format = exporter::parseImageFormat(sequence
            ? params.value(QStringLiteral("format")).toString()
            : QFileInfo(spec.outputPath).suffix());
        if (format) spec.imageFormat = *format;
        else if (!sequence) return QStringLiteral("path must end in .png, .jpg or .jpeg");
        else if (params.contains(QStringLiteral("format"))) return QStringLiteral("format must be png, jpg or jpeg");
        if (params.contains(QStringLiteral("jpegQuality"))) {
            if (spec.imageFormat != exporter::ImageFormat::Jpeg)
                return QStringLiteral("jpegQuality requires JPG output");
            spec.jpegQuality = params.value(QStringLiteral("jpegQuality")).toInt(-1);
            if (spec.jpegQuality < 1 || spec.jpegQuality > 100)
                return QStringLiteral("jpegQuality must be an integer from 1 to 100");
        }
        return {};
    };
    const auto readBurnIns = [&](exporter::ExportBurnIns* out, QString* error) {
        if (!params.contains(QStringLiteral("burnIns"))) return true;
        const QJsonValue value = params.value(QStringLiteral("burnIns"));
        if (!value.isObject()) { *error = QStringLiteral("burnIns must be an object"); return false; }
        const QJsonObject object = value.toObject();
        const auto read = [&](const QString& key, bool* target) {
            if (!object.contains(key)) return true;
            if (!object.value(key).isBool()) { *error = key + QStringLiteral(" must be a boolean"); return false; }
            *target = object.value(key).toBool(); return true;
        };
        const auto readInt = [&](const QString& key, int maximum, int* target) {
            if (!object.contains(key)) return true;
            const QJsonValue v = object.value(key);
            if (!v.isDouble() || v.toDouble() < 0 || v.toDouble() > maximum || v.toDouble() != std::floor(v.toDouble())) {
                *error = key + QStringLiteral(" must be an integer from 0 to %1").arg(maximum);
                return false;
            }
            *target = v.toInt();
            return true;
        };
        if (!readInt(QStringLiteral("annotationHoldFrames"), 240, &out->annotationHoldFrames)
            || !readInt(QStringLiteral("annotationFreezeFrames"), 240, &out->annotationFreezeFrames)
            || !readInt(QStringLiteral("tracingPaper"), 100, &out->tracingPaperPercent))
            return false;
        return read(QStringLiteral("frameNumber"), &out->frameNumber)
            && read(QStringLiteral("bookmarkLabels"), &out->bookmarkLabels)
            && read(QStringLiteral("bookmarkNotes"), &out->bookmarkNotes)
            && read(QStringLiteral("annotations"), &out->annotations)
            && read(QStringLiteral("annotationNotes"), &out->annotationNotes);
    };
    const auto mayDiscard = [&] {
        return !m_project->needsSavePrompt()
            || params.value(QStringLiteral("discardUnsaved")).toBool(false);
    };
    const auto sourceAvailability = [](project::SourceAvailability value) {
        switch (value) {
        case project::SourceAvailability::Unknown: return QStringLiteral("unknown");
        case project::SourceAvailability::Probing: return QStringLiteral("probing");
        case project::SourceAvailability::Ready: return QStringLiteral("ready");
        case project::SourceAvailability::Missing: return QStringLiteral("missing");
        case project::SourceAvailability::Error: return QStringLiteral("error");
        }
        return QStringLiteral("unknown");
    };
    const auto compareLayoutName = [](playback::CompareLayout value) {
        switch (value) {
        case playback::CompareLayout::SideBySide: return QStringLiteral("side_by_side");
        case playback::CompareLayout::Stacked: return QStringLiteral("stacked");
        case playback::CompareLayout::Wipe: return QStringLiteral("wipe");
        case playback::CompareLayout::Blend: return QStringLiteral("blend");
        case playback::CompareLayout::Difference: return QStringLiteral("difference");
        }
        return QStringLiteral("side_by_side");
    };
    const auto audioModeName = [](playback::CompareAudioMode value) {
        switch (value) {
        case playback::CompareAudioMode::SourceA: return QStringLiteral("a");
        case playback::CompareAudioMode::SourceB: return QStringLiteral("b");
        case playback::CompareAudioMode::External: return QStringLiteral("external");
        }
        return QStringLiteral("a");
    };

    if (command == QLatin1StringView("get_status")) {
        QJsonObject reviewRange{
            {QStringLiteral("start"), static_cast<double>(m_timeline->effectiveStartFrame())},
            {QStringLiteral("end"), static_cast<double>(m_timeline->effectiveEndFrame())},
        };
        QJsonObject comparison{
            {QStringLiteral("enabled"), isComparisonActive()},
            {QStringLiteral("sourceAId"), m_compare->sourceAId().toString(QUuid::WithoutBraces)},
            {QStringLiteral("sourceBId"), m_compare->sourceBId().toString(QUuid::WithoutBraces)},
            {QStringLiteral("view"), compareLayoutName(m_compare->layout())},
            {QStringLiteral("bOffsetUs"), static_cast<double>(m_compare->sourceBOffsetUs())},
            {QStringLiteral("bOffsetFrames"), framesForOffsetUs(m_compare->sourceBOffsetUs())},
            {QStringLiteral("audioMode"), audioModeName(m_compare->audioMode())},
            {QStringLiteral("externalAudioLoaded"), !m_compare->externalAudioPath().isEmpty()},
            {QStringLiteral("externalAudioOffsetUs"),
             static_cast<double>(m_compare->externalAudioOffsetUs())},
        };
        return api::ApiResponse::success({
            {QStringLiteral("applicationVersion"), QString::fromLatin1(version::kString)},
            {QStringLiteral("projectName"), m_project->name()},
            {QStringLiteral("projectPath"), m_project->filePath()},
            {QStringLiteral("projectDirty"), m_project->isModified()},
            {QStringLiteral("activeSourceId"),
             m_project->currentSourceId().toString(QUuid::WithoutBraces)},
            {QStringLiteral("activeSourceIndex"), m_project->activeIndex()},
            {QStringLiteral("reviewRange"), reviewRange},
            {QStringLiteral("comparison"), comparison},
            {QStringLiteral("export"), QJsonObject{
                 {QStringLiteral("jobId"), m_apiExportJobId},
                 {QStringLiteral("state"), m_apiExportState},
                 {QStringLiteral("progress"), m_apiExportProgress / 100.0},
             }},
        });
    }

    if (command == QLatin1StringView("open_media")) {
        QString path;
        if (!localFile(QStringLiteral("path"), true, &path))
            return fail(QStringLiteral("path must be an absolute existing local file"));
        if (!mayDiscard()) return fail(QStringLiteral("current project has unsaved changes"));
        if (exportInProgress()) return fail(QStringLiteral("an export is active"));
        exitComparison();
        beginProjectChange();
        m_restoringSourceState = true;
        m_project->clear();
        m_project->setName(QStringLiteral("Untitled"));
        m_project->setFilePath({});
        m_restoringSourceState = false;
        addMediaFiles({path}, false);
        return api::ApiResponse::success({
            {QStringLiteral("accepted"), true}, {QStringLiteral("path"), path}});
    }

    if (command == QLatin1StringView("open_project")) {
        QString path;
        if (!localFile(QStringLiteral("path"), false, &path)
            || !path.endsWith(QStringLiteral(".atkproj"), Qt::CaseInsensitive))
            return fail(QStringLiteral("path must be an absolute existing .atkproj file"));
        if (!mayDiscard()) return fail(QStringLiteral("current project has unsaved changes"));
        if (exportInProgress()) return fail(QStringLiteral("an export is active"));
        m_suppressProjectOpenError = true;
        const bool opened = openProjectFile(path);
        m_suppressProjectOpenError = false;
        return opened ? api::ApiResponse::success({{QStringLiteral("accepted"), true},
                                                   {QStringLiteral("path"), path}})
                      : fail(QStringLiteral("project could not be opened"));
    }

    if (command == QLatin1StringView("new_project")) {
        if (!mayDiscard()) return fail(QStringLiteral("current project has unsaved changes"));
        if (exportInProgress()) return fail(QStringLiteral("an export is active"));
        exitComparison();
        beginProjectChange();
        m_playback->closeMedia();
        m_project->replace(QStringLiteral("Untitled"), {}, {}, {});
        return api::ApiResponse::success();
    }

    if (command == QLatin1StringView("save_project")) {
        if (m_project->filePath().isEmpty())
            return fail(QStringLiteral("untitled project requires save_project_as"));
        return saveProjectTo(m_project->filePath(), false, false)
            ? api::ApiResponse::success() : fail(m_lastProjectSaveError);
    }

    if (command == QLatin1StringView("save_project_as")) {
        QString path;
        if (!localFile(QStringLiteral("path"), false, &path)
            || !path.endsWith(QStringLiteral(".atkproj"), Qt::CaseInsensitive))
            return fail(QStringLiteral("path must be an absolute local .atkproj destination"));
        return saveProjectTo(path, true, false)
            ? api::ApiResponse::success({{QStringLiteral("path"), path}})
            : fail(m_lastProjectSaveError);
    }

    if (command == QLatin1StringView("add_media")) {
        QStringList paths;
        if (params.value(QStringLiteral("path")).isString())
            paths.append(params.value(QStringLiteral("path")).toString());
        const QJsonArray requested = params.value(QStringLiteral("paths")).toArray();
        for (const QJsonValue& value : requested) if (value.isString()) paths.append(value.toString());
        if (paths.isEmpty()) return fail(QStringLiteral("path or paths is required"));
        QStringList validated;
        for (const QString& candidate : paths) {
            const QFileInfo info(candidate);
            if (!info.isAbsolute() || candidate.contains(QStringLiteral("://"))
                || !info.exists() || !info.isFile())
                return fail(QStringLiteral("every media path must be an absolute existing local file"));
            validated.append(info.absoluteFilePath());
        }
        addMediaFiles(validated, false);
        return api::ApiResponse::success({{QStringLiteral("added"), validated.size()}});
    }

    if (command == QLatin1StringView("list_sources")) {
        QJsonArray sources;
        for (int i = 0; i < m_project->entries().size(); ++i) {
            const auto& entry = m_project->entries().at(i);
            sources.append(QJsonObject{
                {QStringLiteral("id"), entry.id.toString(QUuid::WithoutBraces)},
                {QStringLiteral("index"), i},
                {QStringLiteral("path"), entry.source ? entry.source->filePath() : entry.storedPath},
                {QStringLiteral("displayName"), entry.displayName},
                {QStringLiteral("active"), i == m_project->activeIndex()},
                {QStringLiteral("availability"), sourceAvailability(entry.availability)},
            });
        }
        return api::ApiResponse::success({{QStringLiteral("sources"), sources}});
    }

    if (command == QLatin1StringView("activate_source")) {
        int index = -1;
        if (params.value(QStringLiteral("sourceId")).isString())
            index = m_project->indexForId(QUuid(params.value(QStringLiteral("sourceId")).toString()));
        else if (params.value(QStringLiteral("index")).isDouble())
            index = params.value(QStringLiteral("index")).toInt(-1);
        if (index < 0 || index >= m_project->entries().size())
            return fail(QStringLiteral("sourceId or index does not identify a source"));
        activatePlaylistIndex(index);
        return api::ApiResponse::success({{QStringLiteral("accepted"), true},
                                          {QStringLiteral("index"), index}});
    }

    if (command == QLatin1StringView("set_comparison_enabled")) {
        if (!params.value(QStringLiteral("enabled")).isBool())
            return fail(QStringLiteral("enabled must be a boolean"));
        if (params.value(QStringLiteral("enabled")).toBool()) enterComparison();
        else exitComparison();
        if (isComparisonActive() != params.value(QStringLiteral("enabled")).toBool())
            return fail(QStringLiteral("comparison requires two available sources"));
        return api::ApiResponse::success();
    }

    if (command == QLatin1StringView("load_compare_a")
        || command == QLatin1StringView("load_compare_b")) {
        int index = -1;
        if (params.value(QStringLiteral("sourceId")).isString())
            index = m_project->indexForId(QUuid(params.value(QStringLiteral("sourceId")).toString()));
        if (index < 0 && params.value(QStringLiteral("path")).isString()) {
            const QString target = QFileInfo(params.value(QStringLiteral("path")).toString()).absoluteFilePath();
            for (int i = 0; i < m_project->entries().size(); ++i) {
                const auto& entry = m_project->entries().at(i);
                if (entry.source && QFileInfo(entry.source->filePath()).absoluteFilePath() == target) {
                    index = i; break;
                }
            }
        }
        if (!sourceUsableForComparison(index)) return fail(QStringLiteral("comparison source is unavailable"));
        if (!isComparisonActive()) enterComparison();
        if (!isComparisonActive()) return fail(QStringLiteral("comparison could not be enabled"));
        const QUuid requestedId = m_project->entries().at(index).id;
        const bool accepted = command == QLatin1StringView("load_compare_a")
            ? selectComparisonSourceA(requestedId)
            : selectComparisonSourceB(requestedId);
        if (!accepted) return fail(QStringLiteral("comparison source conflicts with the other slot"));
        return api::ApiResponse::success();
    }

    if (command == QLatin1StringView("set_compare_offset")
        || command == QLatin1StringView("set_external_audio_offset")) {
        const bool hasFrames = params.value(QStringLiteral("frameOffset")).isDouble();
        const bool hasUs = params.value(QStringLiteral("offsetUs")).isDouble();
        if (hasFrames == hasUs) return fail(QStringLiteral("specify exactly one of frameOffset or offsetUs"));
        qint64 offsetUs = hasUs ? static_cast<qint64>(params.value(QStringLiteral("offsetUs")).toDouble())
                                : offsetUsForFrames(params.value(QStringLiteral("frameOffset")).toInt());
        if (command == QLatin1StringView("set_compare_offset")) {
            if (params.value(QStringLiteral("slot")).toString(QStringLiteral("b")) != QLatin1StringView("b"))
                return fail(QStringLiteral("only comparison slot b supports an offset"));
            m_compare->setSourceBOffsetUs(offsetUs);
            synchronizeComparison(m_playback->currentVideoFrame());
        } else {
            m_compare->setExternalAudioOffsetUs(offsetUs);
        }
        reanchorComparisonFollowers(true);
        refreshComparisonUi();
        return api::ApiResponse::success({{QStringLiteral("offsetUs"), static_cast<double>(offsetUs)}});
    }

    if (command == QLatin1StringView("set_compare_view")) {
        const QString mode = params.value(QStringLiteral("mode")).toString();
        const QHash<QString, playback::CompareLayout> modes{
            {QStringLiteral("side_by_side"), playback::CompareLayout::SideBySide},
            {QStringLiteral("stacked"), playback::CompareLayout::Stacked},
            {QStringLiteral("wipe"), playback::CompareLayout::Wipe},
            {QStringLiteral("blend"), playback::CompareLayout::Blend},
            {QStringLiteral("difference"), playback::CompareLayout::Difference},
        };
        if (!modes.contains(mode)) return fail(QStringLiteral("invalid comparison view mode"));
        m_compare->setLayout(modes.value(mode));
        if (params.value(QStringLiteral("wipePosition")).isDouble())
            m_compare->setWipePosition(qRound(params.value(QStringLiteral("wipePosition")).toDouble() * 100));
        if (params.value(QStringLiteral("blendAmount")).isDouble())
            m_compare->setBlendAmount(qRound(params.value(QStringLiteral("blendAmount")).toDouble() * 100));
        return api::ApiResponse::success();
    }

    if (command == QLatin1StringView("set_compare_audio_mode")) {
        const QString mode = params.value(QStringLiteral("mode")).toString();
        if (mode == QLatin1StringView("a")) applyComparisonAudioMode(playback::CompareAudioMode::SourceA);
        else if (mode == QLatin1StringView("b")) applyComparisonAudioMode(playback::CompareAudioMode::SourceB);
        else if (mode == QLatin1StringView("external")) applyComparisonAudioMode(playback::CompareAudioMode::External);
        else return fail(QStringLiteral("audio mode must be a, b, or external"));
        return api::ApiResponse::success();
    }

    if (command == QLatin1StringView("load_external_audio")) {
        QString path;
        if (!localFile(QStringLiteral("path"), true, &path))
            return fail(QStringLiteral("path must be an absolute existing local file"));
        QString validationError;
        if (!media::CompareAudioWorker::validateSource(path, &validationError))
            return fail(QStringLiteral("file has no usable audio stream"));
        m_compare->setExternalAudioPath(path);
        applyComparisonAudioMode(playback::CompareAudioMode::External);
        return api::ApiResponse::success({{QStringLiteral("path"), path}});
    }

    if (command == QLatin1StringView("clear_external_audio")) {
        clearExternalAudio();
        return api::ApiResponse::success();
    }

    if (command == QLatin1StringView("list_bookmarks")) {
        QJsonArray bookmarks;
        for (const auto& bookmark : m_timeline->bookmarks()) {
            bookmarks.append(QJsonObject{
                {QStringLiteral("id"), QString::number(bookmark.id)},
                {QStringLiteral("type"), bookmark.isRange() ? QStringLiteral("range") : QStringLiteral("point")},
                {QStringLiteral("start"), static_cast<double>(bookmark.frame)},
                {QStringLiteral("end"), static_cast<double>(bookmark.endFrame)},
                {QStringLiteral("displayStart"), static_cast<double>(bookmark.frame + 1)},
                {QStringLiteral("displayEnd"), static_cast<double>(bookmark.endFrame + 1)},
                {QStringLiteral("name"), bookmark.name},
                {QStringLiteral("note"), bookmark.note},
                {QStringLiteral("color"), bookmark.colorIndex},
            });
        }
        return api::ApiResponse::success({{QStringLiteral("bookmarks"), bookmarks}});
    }

    if (command == QLatin1StringView("export_review")) {
        if (exportInProgress()) return fail(QStringLiteral("an export is already active"));
        QString path;
        if (!localFile(QStringLiteral("path"), false, &path)
            || !path.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive))
            return fail(QStringLiteral("path must be an absolute local .mp4 destination"));
        if (QFileInfo::exists(path) && !params.value(QStringLiteral("overwrite")).toBool(false))
            return fail(QStringLiteral("destination exists; set overwrite=true to replace it"));
        exporter::ExportSpec spec = exportSnapshot(path);
        QString burnInError;
        spec.burnIns = {}; // API contract: clean output unless burn-ins are requested
        if (!readBurnIns(&spec.burnIns, &burnInError)) return fail(burnInError);
        const QString validation = spec.validate();
        if (!validation.isEmpty()) return fail(validation);
        m_apiExportJobId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_apiExportState = QStringLiteral("running");
        m_apiExportOutputPath = path;
        m_apiExportError.clear();
        m_apiExportProgress = 0;
        m_apiExportFrame = 0;
        m_apiExportTotal = spec.frameCount();
        startExport(std::move(spec), false);
        return api::ApiResponse::success({{QStringLiteral("jobId"), m_apiExportJobId}});
    }

    if (command == QLatin1StringView("export_frame")) {
        if (exportInProgress()) return fail(QStringLiteral("an export is already active"));
        QString path;
        if (!localFile(QStringLiteral("path"), false, &path))
            return fail(QStringLiteral("path must be an absolute local .png, .jpg or .jpeg destination"));
        if (QFileInfo::exists(path) && !params.value(QStringLiteral("overwrite")).toBool(false))
            return fail(QStringLiteral("destination exists; set overwrite=true to replace it"));
        exporter::ExportSpec spec = exportSnapshot(path);
        spec.kind = exporter::ExportKind::CurrentFrame;
        if (const QString error = readImageOptions(spec); !error.isEmpty()) return fail(error);
        QString burnInError;
        spec.burnIns = {}; // API contract: clean output unless burn-ins are requested
        if (!readBurnIns(&spec.burnIns, &burnInError)) return fail(burnInError);
        qint64 frame = m_timeline->currentFrame();
        if (params.contains(QStringLiteral("frame"))) {
            const double value = params.value(QStringLiteral("frame")).toDouble(-1.0);
            if (!params.value(QStringLiteral("frame")).isDouble() || !std::isfinite(value)
                || std::trunc(value) != value || value < 0
                || value >= static_cast<double>(std::numeric_limits<qint64>::max()))
                return fail(QStringLiteral("frame must be a zero-based integer"));
            frame = static_cast<qint64>(value);
        }
        spec.firstFrame = spec.lastFrame = frame;
        const QString validation = spec.validate();
        if (!validation.isEmpty()) return fail(validation);
        m_apiExportJobId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_apiExportState = QStringLiteral("running"); m_apiExportOutputPath = path;
        m_apiExportError.clear(); m_apiExportProgress = 0; m_apiExportFrame = 0;
        m_apiExportTotal = 1; startExport(std::move(spec), false);
        return api::ApiResponse::success({{QStringLiteral("jobId"), m_apiExportJobId}});
    }

    if (command == QLatin1StringView("export_image_sequence")) {
        if (exportInProgress()) return fail(QStringLiteral("an export is already active"));
        const QString rawDirectory = params.value(QStringLiteral("directory")).toString();
        const QFileInfo destination(rawDirectory);
        if (rawDirectory.isEmpty() || !destination.isAbsolute()
            || rawDirectory.contains(QStringLiteral("://")) || !destination.absoluteDir().exists())
            return fail(QStringLiteral("directory must be an absolute local destination with an existing parent"));
        if (destination.exists())
            return fail(QStringLiteral("image-sequence destination already exists"));
        exporter::ExportSpec spec = exportSnapshot(destination.absoluteFilePath());
        spec.kind = exporter::ExportKind::ImageSequence;
        if (const QString error = readImageOptions(spec); !error.isEmpty()) return fail(error);
        QString burnInError;
        spec.burnIns = {}; // API contract: clean output unless burn-ins are requested
        if (!readBurnIns(&spec.burnIns, &burnInError)) return fail(burnInError);
        spec.imagePrefix = safeImagePrefix(params.value(QStringLiteral("prefix")).toString(
            exportBaseName(spec.sourceA)));
        const bool hasStart = params.contains(QStringLiteral("startFrame"));
        const bool hasEnd = params.contains(QStringLiteral("endFrame"));
        if (hasStart != hasEnd) return fail(QStringLiteral("startFrame and endFrame must be specified together"));
        if (hasStart) {
            const double start = params.value(QStringLiteral("startFrame")).toDouble(-1.0);
            const double end = params.value(QStringLiteral("endFrame")).toDouble(-1.0);
            if (!params.value(QStringLiteral("startFrame")).isDouble()
                || !params.value(QStringLiteral("endFrame")).isDouble()
                || !std::isfinite(start) || !std::isfinite(end)
                || std::trunc(start) != start || std::trunc(end) != end
                || start < 0 || end < start
                || end >= static_cast<double>(std::numeric_limits<qint64>::max()))
                return fail(QStringLiteral("startFrame and endFrame must be zero-based integers"));
            spec.firstFrame = static_cast<qint64>(start);
            spec.lastFrame = static_cast<qint64>(end);
        }
        const QString validation = spec.validate();
        if (!validation.isEmpty()) return fail(validation);
        m_apiExportJobId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_apiExportState = QStringLiteral("running"); m_apiExportOutputPath = spec.outputPath;
        m_apiExportError.clear(); m_apiExportProgress = 0; m_apiExportFrame = 0;
        m_apiExportTotal = spec.frameCount(); startExport(std::move(spec), false);
        return api::ApiResponse::success({{QStringLiteral("jobId"), m_apiExportJobId}});
    }

    if (command == QLatin1StringView("get_export_status")) {
        const QString requested = params.value(QStringLiteral("jobId")).toString();
        if (!requested.isEmpty() && requested != m_apiExportJobId)
            return fail(QStringLiteral("unknown export job"));
        return api::ApiResponse::success({
            {QStringLiteral("jobId"), m_apiExportJobId},
            {QStringLiteral("state"), m_apiExportState},
            {QStringLiteral("progress"), m_apiExportProgress / 100.0},
            {QStringLiteral("currentFrame"), static_cast<double>(m_apiExportFrame)},
            {QStringLiteral("totalFrames"), static_cast<double>(m_apiExportTotal)},
            {QStringLiteral("outputPath"), m_apiExportOutputPath},
            {QStringLiteral("error"), m_apiExportError},
        });
    }

    if (command == QLatin1StringView("cancel_export")) {
        if (!exportInProgress()) return fail(QStringLiteral("no export is active"));
        m_exportJob->cancel();
        return api::ApiResponse::success({{QStringLiteral("accepted"), true}});
    }

    if (command == QLatin1StringView("show_window")) {
        if (isMinimized()) showNormal(); else show();
        raise();
        activateWindow();
        return api::ApiResponse::success();
    }

    return fail(QStringLiteral("application command is not implemented: %1").arg(command));
}

void MainWindow::updateWindowTitle()
{
    const QString projectName = m_project && !m_project->filePath().isEmpty()
        ? QFileInfo(m_project->filePath()).fileName() : tr("Untitled");
    QString title = QStringLiteral("%1%2 — %3")
        .arg(m_project && m_project->isModified() ? QStringLiteral("*") : QString(),
             projectName, QString::fromLatin1(version::kDisplayName));

    setWindowTitle(title);
    if (m_libraryPage && isShowingReviewLibrary()) {
        QString current;
        const int index = m_project->activeIndex();
        if (m_project->playingSequence()) current = tr("Sequence review");
        else if (index >= 0 && index < m_project->entries().size()) {
            const auto& entry = m_project->entries().at(index);
            current = entry.displayName.isEmpty() && entry.source ? entry.source->displayName() : entry.displayName;
        }
        else if (!m_project->entries().isEmpty() || !m_project->filePath().isEmpty() || m_project->sequence())
            current = projectName;
        if (!current.isEmpty()) {
            if (m_playback->hasMedia())
                current = tr("%1 · frame %2").arg(current).arg(m_playback->currentFrame() + 1);
            if (m_project->isModified() || m_savedDrafts != m_notesPanel->drafts()) current.prepend(QLatin1Char('*'));
        }
        m_libraryPage->setPlaybackContext(current);
    }
}

// --- Drawing on frames -------------------------------------------------------

void MainWindow::setAnnotateMode(bool enabled)
{
    QAction* toggle = m_commands->action(CommandId::ToggleAnnotateMode);
    if (enabled && isComparisonActive()) {
        if (toggle) { QSignalBlocker blocker(toggle); toggle->setChecked(false); }
        statusBar()->showMessage(tr("Drawing is not available during A/B Comparison."), 4000);
        return;
    }
    if (enabled && m_project->activeIndex() < 0) {
        if (toggle) { QSignalBlocker blocker(toggle); toggle->setChecked(false); }
        const auto hint = m_project->playingSequence() ? m_sequenceBar->reviewHint() : QString();
        statusBar()->showMessage(hint.isEmpty() ? tr("Open a clip to draw on its frames.") : hint, 5000);
        return;
    }
    if (toggle && toggle->isChecked() != enabled) {
        QSignalBlocker blocker(toggle);
        toggle->setChecked(enabled);
    }
    // Drawing is done on a held frame: a stroke always lands on the frame it
    // started on, so pausing avoids the picture moving under the pen.
    if (enabled) {
        m_playAfterSourceOpen = false;
        if (m_playback->isPlaying()) m_playback->pause();
    }
    m_viewer->setAnnotateMode(enabled);
    refreshDrawingTarget();
    ++m_imagePasteContext;
    refreshImageClipboard();
    m_commands->setDrawing(enabled);
    m_annotationToolbar->setVisible(enabled);
    if (enabled) m_viewer->setFocus(Qt::OtherFocusReason);
}

void MainWindow::bindAnnotationsToActiveSource()
{
    static const annotation::SourceAnnotations kNone;
    const int index = m_project->activeIndex();
    const bool valid = index >= 0 && index < m_project->entries().size();
    const QUuid id = valid ? m_project->entries().at(index).id : QUuid();
    const annotation::SourceAnnotations& sourceData = valid ? m_project->entries().at(index).annotations : kNone;
    m_notesPanel->setReviewSource(id);
    if (id == m_annotationSourceId && m_annotations->annotations() == sourceData) return;
    // A marker selection belongs to the clip it was made on.
    if (id != m_annotationSourceId) {
        ++m_imagePasteContext;
        m_timelineWidget->clearMarkerSelection();
    }
    m_annotationSourceId = id;
    m_annotations->setClipId(id);
    using Mode = annotation::AnnotationStore::BindMode;
    // Removing the last playlist item is still an edit in this project.
    // beginProjectChange() explicitly drops the previous project's history.
    m_annotations->setAnnotations(sourceData, m_applyingReviewMerge ? Mode::RefreshProjectEdit : Mode::SwitchClip);
    if (!valid && m_viewer->annotateMode()) setAnnotateMode(false);
    updateAnnotationActions();
}

qint64 MainWindow::annotationMediaTimeUs(qint64 frameIndex) const
{
    // The decoded timestamp of the frame actually drawn on. A stroke normally
    // ends on the frame it started on (drawing pauses playback); if not, the
    // index alone is authoritative and the time is left unknown.
    return frameIndex == m_displayedFrameIndex ? m_displayedFramePtsUs : 0;
}

void MainWindow::refreshViewerAnnotations()
{
    if (m_project->playingSequence()) {
        const auto& frame = m_playback->currentVideoFrame();
        const int row = frame.sequenceSource.isNull() ? -1 : m_project->indexForId(frame.sequenceSource);
        if (row >= 0 && m_shownTake != frame.sequenceSource) {
            m_shownTake = frame.sequenceSource;
            m_takeAnnotations.reset(m_project->entries().at(row).annotations, m_layers.visible());
        }
        m_shown = row >= 0 && frame.sequenceFrame >= 0
            ? m_takeAnnotations.at(frame.sequenceFrame, m_holdMode != annotation::HoldMode::Off)
            : annotation::DisplayAnnotations{};
        m_viewer->setAnnotationFrame(m_shown.frame);
        m_viewer->setGhostFrames(m_displayedFrameIndex, {});
        return;
    }
    m_shown = m_displayedFrameIndex >= 0
        ? m_annotationView.at(m_displayedFrameIndex, m_holdMode != annotation::HoldMode::Off)
        : annotation::DisplayAnnotations{};
    m_viewer->setAnnotationFrame(m_shown.frame);
    refreshDrawingTarget();
    m_viewer->setGhostFrames(m_displayedFrameIndex,
                             annotation::ghostFramesFor(m_annotationView.visible(), m_displayedFrameIndex,
                                                        m_ghostSettings));
}

void MainWindow::refreshDrawingTarget()
{
    if (isComparisonActive()) return; // A/B labels use the same corner.
    const auto target = newDrawingFrame(m_displayedFrameIndex);
    const bool held = m_viewer->annotateMode() && target >= 0 && target != m_displayedFrameIndex
        && m_layers.editable(m_notesPanel->reviewerName());
    m_viewer->setCornerLabel(held ? tr("Adding to drawing on frame %1").arg(target + 1) : QString());
}

qint64 MainWindow::newDrawingFrame(qint64 frameIndex) const
{
    if (m_holdMode != annotation::HoldMode::AddToCurrent || frameIndex != m_displayedFrameIndex) return frameIndex;
    return m_shown.origins.value(m_notesPanel->reviewerName(), frameIndex);
}

void MainWindow::applyHoldMode(annotation::HoldMode mode, bool announce)
{
    m_holdMode = mode;
    if (mode != annotation::HoldMode::Off) m_holdOnMode = mode;
    const auto check = [this](CommandId id, bool on) {
        if (QAction* action = m_commands->action(id)) {
            QSignalBlocker blocker(action);
            action->setChecked(on);
        }
    };
    check(CommandId::ToggleHoldDrawings, mode != annotation::HoldMode::Off);
    check(CommandId::HoldDrawingsAddToCurrent, mode == annotation::HoldMode::AddToCurrent);
    check(CommandId::HoldDrawingsAddNew, mode == annotation::HoldMode::AddNew);
    check(CommandId::HoldDrawingsOff, mode == annotation::HoldMode::Off);
    m_settings->setHoldDrawings(mode);
    refreshViewerAnnotations();
    refreshHoldSpans();
    if (!announce) return;
    switch (mode) {
    case annotation::HoldMode::Off:
        statusBar()->showMessage(tr("Drawings show on their own frame only"), 2500);
        break;
    case annotation::HoldMode::AddToCurrent:
        statusBar()->showMessage(tr("Holding drawings: drawing on a held frame adds to the held drawing"), 2500);
        break;
    case annotation::HoldMode::AddNew:
        statusBar()->showMessage(tr("Holding drawings: drawing on a held frame starts a new drawing there"), 2500);
        break;
    }
}

void MainWindow::refreshHoldSpans()
{
    m_timelineWidget->setHoldSpans(
        m_holdMode == annotation::HoldMode::Off || m_annotationSourceId.isNull()
            ? QVector<annotation::HoldSpan>{}
            : annotation::holdSpans(m_annotationView.visible(), std::max<qint64>(0, m_timeline->frameCount() - 1)));
}

void MainWindow::refreshPlaybackSpeed()
{
    m_transport->setPlaybackSpeed(m_playback->playbackSpeed(),
                                  m_playback->hasMedia() ? m_timeline->frameRate() : media::FrameRate{});
}

void MainWindow::zoomViewerToPercent(qreal percent)
{
    if (isComparisonActive() && m_compare->layout() != playback::CompareLayout::SideBySide
        && m_compare->layout() != playback::CompareLayout::Stacked) m_compareComposite->zoomToPercent(percent);
    else activeViewer()->zoomToPercent(percent);
}

void MainWindow::applyTracingPaper(int percent)
{
    m_tracingPaper = std::clamp(percent, 0, 100);
    if (m_tracingPaper > 0) m_tracingPaperLevel = m_tracingPaper;
    m_viewer->setTracingPaper(m_tracingPaper);
    m_annotationToolbar->setTracingPaper(m_tracingPaper, m_tracingPaperLevel);
    if (QAction* action = m_commands->action(CommandId::ToggleTracingPaper)) {
        QSignalBlocker blocker(action);
        action->setChecked(m_tracingPaper > 0);
    }
    m_settings->setTracingPaper(m_tracingPaper);
    m_settings->setTracingPaperLevel(m_tracingPaperLevel);
}

void MainWindow::applyGhostSettings(const annotation::GhostSettings& settings)
{
    m_ghostSettings = settings;
    m_ghostSettings.before = std::clamp(m_ghostSettings.before, 0, annotation::GhostSettings::kMaxRange);
    m_ghostSettings.after = std::clamp(m_ghostSettings.after, 0, annotation::GhostSettings::kMaxRange);
    m_annotationToolbar->setGhostSettings(m_ghostSettings);
    if (QAction* action = m_commands->action(CommandId::ToggleGhosting)) {
        QSignalBlocker blocker(action);
        action->setChecked(m_ghostSettings.enabled);
    }
    m_settings->setGhostSettings(m_ghostSettings);
    refreshViewerAnnotations();
}

void MainWindow::applyAnnotationTool(const annotation::AnnotationToolSettings& settings)
{
    if (settings.tool != m_viewer->annotationTool().tool) ++m_imagePasteContext;
    m_viewer->setAnnotationTool(settings);
    m_settings->setAnnotationTool(settings);
}

void MainWindow::seekAnnotatedFrame(int direction)
{
    const QVector<int64_t> frames = m_annotationView.visible().annotatedFrames();
    if (frames.isEmpty()) {
        statusBar()->showMessage(tr("No drawings on this clip."), 2500);
        return;
    }
    const int64_t current = m_displayedFrameIndex >= 0 ? m_displayedFrameIndex : m_playback->currentFrame();
    int64_t target = -1;
    if (direction > 0) {
        const auto it = std::upper_bound(frames.cbegin(), frames.cend(), current);
        target = it != frames.cend() ? *it : frames.constFirst(); // wrap, like bookmarks
    } else {
        const auto it = std::lower_bound(frames.cbegin(), frames.cend(), current);
        target = it != frames.cbegin() ? *(it - 1) : frames.constLast();
    }
    m_playback->seekFrame(target);
}

void MainWindow::importBrushSet()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Import Photoshop Brushes"), m_lastMediaDirectory,
                                                      tr("Photoshop Brushes (*.abr);;All Files (*)"));
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 512LL * 1024 * 1024) {
        QMessageBox::warning(this, tr("Import Brushes"), tr("Could not read %1.").arg(QDir::toNativeSeparators(path)));
        return;
    }
    const QString setName = QFileInfo(path).completeBaseName();
    const annotation::AbrReadResult result = annotation::readAbr(file.readAll(), setName);
    if (!result.ok()) {
        QMessageBox::warning(this, tr("Import Brushes"), result.error);
        return;
    }
    annotation::BrushSet set;
    set.name = setName;
    set.tips = result.tips;
    QString error;
    if (!m_brushLibrary->addSet(set, &error)) {
        QMessageBox::warning(this, tr("Import Brushes"), tr("The brushes could not be saved: %1").arg(error));
        return;
    }
    m_brushLibrary->registerAll();
    m_annotationToolbar->setBrushSets(m_brushLibrary->sets());
    // Ready to paint with the first imported brush.
    auto settings = m_annotationToolbar->settings();
    settings.tool = annotation::AnnotationTool::Stamp;
    settings.brushTipId = set.tips.constFirst().id;
    m_annotationToolbar->setSettings(settings);
    applyAnnotationTool(settings);
    QString message = tr("Imported %n brush(es) from %1.", nullptr, int(set.tips.size())).arg(setName);
    if (result.skippedComputed > 0)
        message += QLatin1Char(' ') + tr("%n round brush(es) defined only by settings were skipped.", nullptr,
                                          result.skippedComputed);
    statusBar()->showMessage(message, 6000);
}

void MainWindow::removeBrushSet(const QString& name)
{
    if (QMessageBox::question(this, tr("Remove Brush Set"),
                              tr("Remove the brush set \"%1\"? Drawings already made with it keep their look "
                                 "in projects that were saved with it.").arg(name))
        != QMessageBox::Yes)
        return;
    m_brushLibrary->removeSet(name);
    m_annotationToolbar->setBrushSets(m_brushLibrary->sets());
}

void MainWindow::updateAnnotationActions()
{
    if (!m_commands || !m_annotations) return;
    const auto& history = m_annotations->history();
    if (QAction* undo = m_commands->action(CommandId::UndoAnnotation)) {
        undo->setEnabled(history.canUndo());
        undo->setText(history.canUndo() ? tr("Undo %1").arg(history.undoText()) : tr("Undo"));
    }
    if (QAction* redo = m_commands->action(CommandId::RedoAnnotation)) {
        redo->setEnabled(history.canRedo());
        redo->setText(history.canRedo() ? tr("Redo %1").arg(history.redoText()) : tr("Redo"));
    }
    updatePasteActions();
}

namespace {

/// "2 drawings and 1 note", "1 drawing", "3 notes".
QString describeContent(qsizetype drawings, qsizetype notes)
{
    const QString drawingText = drawings == 1 ? MainWindow::tr("1 drawing")
                                              : MainWindow::tr("%1 drawings").arg(drawings);
    const QString noteText = notes == 1 ? MainWindow::tr("1 note") : MainWindow::tr("%1 notes").arg(notes);
    if (drawings > 0 && notes > 0) return MainWindow::tr("%1 and %2").arg(drawingText, noteText);
    return drawings > 0 ? drawingText : noteText;
}

} // namespace

void MainWindow::copyAnnotations(bool cut)
{
    if (m_annotationSourceId.isNull() || m_displayedFrameIndex < 0) return;
    // What is on screen: a held drawing counts as this frame's.
    auto frame = m_shown.frame;
    if (cut) {
        auto protectedItem = [&](const auto& item) { return !m_layers.editable(item.author); };
        frame.items.removeIf(protectedItem);
        frame.notes.removeIf(protectedItem);
    }
    annotation::FrameAnnotation copied;
    copied.frame = frame.frame;
    copied.mediaTimeUs = frame.mediaTimeUs;
    // With a drawing picked by the Select tool, only that drawing; otherwise
    // the whole frame, drawings and notes.
    const quint64 selected = m_viewer->annotateMode() ? m_viewer->selectedItemId() : 0;
    if (selected != 0) {
        for (const annotation::AnnotationItem& item : frame.items)
            if (item.id == selected) copied.items.append(item);
    }
    if (copied.items.isEmpty()) {
        copied.items = frame.items;
        copied.notes = frame.notes;
    }
    if (copied.isEmpty()) {
        statusBar()->showMessage(tr("Nothing to %1 on this frame.").arg(cut ? tr("cut") : tr("copy")), 3000);
        return;
    }
    m_annotationClipboard = copied;
    ++m_imagePasteContext;
    m_preferInternalPaste = true;
    updateAnnotationActions();
    const QString what = describeContent(copied.items.size(), copied.notes.size());
    if (cut) {
        m_viewer->clearSelection();
        removeShownContent(copied);
        statusBar()->showMessage(tr("Cut %1. Go to another frame and paste (Ctrl+V).").arg(what), 4000);
    } else {
        statusBar()->showMessage(tr("Copied %1. Go to another frame and paste (Ctrl+V).").arg(what), 4000);
    }
}

void MainWindow::copyNote(qint64 frame, quint64 noteId, bool cut)
{
    if (m_annotationSourceId.isNull()) return;
    const annotation::FrameAnnotation content = m_annotations->frame(frame);
    for (const annotation::FrameNote& note : content.notes) {
        if (note.id != noteId) continue;
        m_annotationClipboard = annotation::FrameAnnotation{};
        m_annotationClipboard.frame = frame;
        m_annotationClipboard.notes.append(note);
        ++m_imagePasteContext;
        m_preferInternalPaste = true;
        updateAnnotationActions();
        if (cut) m_annotations->removeNote(frame, noteId);
        statusBar()->showMessage(cut ? tr("Cut the note. Go to another frame and paste (Ctrl+V).")
                                     : tr("Copied the note. Go to another frame and paste (Ctrl+V)."),
                                 4000);
        return;
    }
}

void MainWindow::pasteAnnotations()
{
    if (m_annotationSourceId.isNull() || m_displayedFrameIndex < 0) return;
    if (m_viewer->isDrawing() || m_viewer->isPanning() || m_viewer->isEditingText()
        || !m_layers.editable(m_notesPanel->reviewerName())) return;
    if (m_viewer->annotateMode() && m_clipboardHasImage && !m_preferInternalPaste) {
        startImageInsert(ImageInput::Clipboard);
        return;
    }
    if (m_annotationClipboard.isEmpty()) {
        statusBar()->showMessage(tr("Nothing to paste. Copy a drawing, a note or a frame first."), 3000);
        return;
    }
    if (!checkImageBudget(m_annotationClipboard.items)) return;
    const QVector<quint64> ids = m_annotations->pasteContent(m_displayedFrameIndex,
                                                             annotationMediaTimeUs(m_displayedFrameIndex),
                                                             m_annotationClipboard.items,
                                                             m_annotationClipboard.notes);
    if (ids.isEmpty()) {
        statusBar()->showMessage(tr("The copied drawings and notes could not be pasted (frame limit reached)."),
                                 4000);
        return;
    }
    // A single pasted drawing comes up selected, so it can be dragged into
    // place straight away with the Select tool.
    if (m_annotationClipboard.items.size() == 1 && m_viewer->annotateMode()) {
        if (m_annotationClipboard.items.first().tool == annotation::AnnotationTool::Image)
            selectPastedImage(ids.first());
        else if (m_viewer->annotationTool().tool == annotation::AnnotationTool::Select)
            m_viewer->selectItem(ids.first());
    }
    statusBar()->showMessage(tr("Pasted %1 onto frame %2.")
                                 .arg(describeContent(m_annotationClipboard.items.size(),
                                                      m_annotationClipboard.notes.size()))
                                 .arg(m_displayedFrameIndex + 1),
                             3000);
}

void MainWindow::moveAnnotatedFrame(qint64 from, qint64 to, bool copy)
{
    if (m_annotationSourceId.isNull()) return;
    const annotation::FrameAnnotation content = m_annotations->frame(from);
    const QString what = describeContent(content.items.size(), content.notes.size());
    if (!m_annotations->moveFrameContent(from, to, annotationMediaTimeUs(to), copy)) {
        statusBar()->showMessage(tr("Frame %1's notes and drawings could not be %2 to frame %3 (frame limit reached).")
                                     .arg(from + 1).arg(copy ? tr("copied") : tr("moved")).arg(to + 1),
                                 4000);
        return;
    }
    statusBar()->showMessage((copy ? tr("Copied %1 from frame %2 to frame %3.") : tr("Moved %1 from frame %2 to frame %3."))
                                 .arg(what).arg(from + 1).arg(to + 1),
                             3000);
    // Show where they landed.
    if (to != m_displayedFrameIndex) m_playback->seekFrame(to);
}

void MainWindow::moveAnnotatedFrames(const QVector<qint64>& frames, qint64 offset, bool copy)
{
    if (m_annotationSourceId.isNull() || frames.isEmpty() || offset == 0) return;
    QVector<int64_t> sources(frames.cbegin(), frames.cend());
    const auto mediaTime = [this](int64_t frame) { return annotationMediaTimeUs(frame); };
    const QString shift = (offset > 0 ? QStringLiteral("+") : QString()) + QString::number(offset);
    if (!m_annotations->moveFramesContent(sources, offset, mediaTime, copy)) {
        m_timelineWidget->revertGroupDrop();
        statusBar()->showMessage(tr("The selected notes and drawings could not be %1 %2 frames (frame limit reached).")
                                     .arg(copy ? tr("copied") : tr("moved"), shift),
                                 4000);
        return;
    }
    const QString what = frames.size() == 1 ? tr("1 frame's notes and drawings")
                                            : tr("%1 frames' notes and drawings").arg(frames.size());
    statusBar()->showMessage((copy ? tr("Copied %1 by %2 frames.") : tr("Moved %1 by %2 frames.")).arg(what, shift),
                             3000);
    // If the frame on screen was one of them, follow it.
    if (!copy && frames.contains(m_displayedFrameIndex)) m_playback->seekFrame(m_displayedFrameIndex + offset);
}

} // namespace atk::ui
