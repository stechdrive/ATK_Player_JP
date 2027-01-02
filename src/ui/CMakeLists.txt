# ---------------------------------------------------------------------------
# atk_ui -- widgets.
#
# Depends on atk_core; nothing in atk_core depends on this target. The
# dependency runs in one direction only, so the models can be tested, and later
# driven by the external API, with no UI present.
# ---------------------------------------------------------------------------

set(ATK_UI_SOURCES
    AnnotationToolbar.cpp
    ApplicationSettings.cpp
    ArrangePlaylistDialog.cpp
    BatchRenameDialog.cpp
    BookmarkPanel.cpp
    BrushSizePill.cpp
    BurnInOptionsWidget.cpp
    CompareBar.cpp
    ComparisonCompositeWidget.cpp
    DisplayColor.cpp
    DisplayTransform.cpp
    ExportDialog.cpp
    ExportUi.cpp
    EdlImportDialog.cpp
    EditReviewDialog.cpp
    EditReviewBar.cpp
    ReviewAudioButton.cpp
    SequenceBar.cpp
    SequenceTakeDialog.cpp
    MainWindowSequence.cpp
    FootageMarkerDialog.cpp
    FrameFieldStyle.cpp
    FrameNumberInput.cpp
    IconProvider.cpp
    Language.cpp
    MainWindow.cpp
    MainWindowDisplayColor.cpp
    MainWindowImages.cpp
    MainWindowProject.cpp
    MainWindowRelink.cpp
    MainWindowMediaFiles.cpp
    MainWindowNoteAuthors.cpp
    MainWindowLayers.cpp
    MainWindowDrafts.cpp
    MainWindowReviewMerge.cpp
    ReviewMergeDialog.cpp
    ReviewMergeDialog.h
    ReviewAuthorPicker.cpp
    ReviewAuthorPicker.h
    RetakeSheetDialog.cpp
    RetakeSheetDialog.h
    MainWindowFootage.cpp
    MediaInformationDialog.cpp
    NewReviewDialog.cpp
    NotesPanel.cpp
    PlaylistCardDelegate.cpp
    PlaylistFolderImport.cpp
    ReviewHeaderBar.cpp
    ReviewLibraryPage.cpp
    ReviewNotesDialog.cpp
    BatchNotesPdfDialog.cpp
    ClipLeaderMenu.cpp
    NotesPdfContent.cpp
    PreferencesDialog.cpp
    Resources.cpp
    SourcesPanel.cpp
    SourcesPanelFolders.cpp
    StatusInfoBar.cpp
    Theme.cpp
    TimelineWidget.cpp
    TimelineFootage.cpp
    TimelineWheel.cpp
    TransportControls.cpp
    ViewerImagePainter.cpp
    ViewerTransform.cpp
    ViewerVolume.cpp
    ViewerWidget.cpp
    VideoFullscreenWindow.cpp
    UserGuideWindow.cpp
    UpdateNotifier.cpp
    WelcomeDialog.cpp
    commands/CommandRegistry.cpp
    atk_resources.qrc
)

set(ATK_UI_HEADERS
    AnnotationToolbar.h
    ApplicationSettings.h
    ArrangePlaylistDialog.h
    BatchRenameDialog.h
    BookmarkPanel.h
    BrushSizePill.h
    BurnInOptionsWidget.h
    CompareBar.h
    ComparisonCompositeWidget.h
    DisplayColor.h
    DisplayTransform.h
    ExportDialog.h
    ExportUi.h
    EdlImportDialog.h
    EditReviewDialog.h
    EditReviewBar.h
    ReviewAudioButton.h
    SequenceBar.h
    SequenceTakeDialog.h
    FootageMarkerDialog.h
    FootageOverlay.h
    FrameFieldStyle.h
    FrameNumberInput.h
    IconProvider.h
    Language.h
    MainWindow.h
    MediaInformationDialog.h
    NewReviewDialog.h
    NotesPanel.h
    PlaylistCardDelegate.h
    PlaylistFolderImport.h
    ReviewHeaderBar.h
    ReviewLibraryPage.h
    ReviewNotesDialog.h
    BatchNotesPdfDialog.h
    ClipLeaderMenu.h
    NotesPdfContent.h
    PreferencesDialog.h
    Resources.h
    SourcesPanel.h
    StatusInfoBar.h
    Theme.h
    TimelineWidget.h
    TimelineWheel.h
    TransportControls.h
    ViewerImagePainter.h
    ViewerPanGesture.h
    ViewerTransform.h
    ViewerVolume.h
    ViewerWidget.h
    VideoFullscreenWindow.h
    UserGuideWindow.h
    UpdateNotifier.h
    WelcomeDialog.h
    commands/CommandRegistry.h
)

if(WIN32)
    list(APPEND ATK_UI_SOURCES
        ../platform/windows/DisplayProfile_Windows.cpp
        ../platform/windows/VideoPresenter_Windows.cpp
    )
endif()

add_library(atk_ui STATIC ${ATK_UI_SOURCES} ${ATK_UI_HEADERS})
add_library(ATK::ui ALIAS atk_ui)

target_link_libraries(atk_ui
    PUBLIC
        ATK::core
        Qt6::Widgets
)
if(WIN32)
    target_link_libraries(atk_ui PRIVATE d3d11 dxgi dwmapi)
endif()

# The Windows installer and build tree deliberately skip translation
# deployment. Keep the Japanese UI (including standard dialogs) in resources.
find_package(Qt6 REQUIRED COMPONENTS LinguistTools)
set(atk_ts "${PROJECT_SOURCE_DIR}/translations/atk_ja.ts")
set(atk_qm "${CMAKE_CURRENT_BINARY_DIR}/atk_ja.qm")
add_custom_command(OUTPUT "${atk_qm}"
    COMMAND Qt6::lrelease -nounfinished "${atk_ts}" -qm "${atk_qm}"
    DEPENDS "${atk_ts}" Qt6::lrelease
    VERBATIM)
set_source_files_properties("${atk_qm}" PROPERTIES QT_RESOURCE_ALIAS "atk_ja.qm")
set(atk_catalogs "${atk_qm}")
set(qt_ja "${Qt6Core_DIR}/../../../translations/qtbase_ja.qm")
if(EXISTS "${qt_ja}")
    set_source_files_properties("${qt_ja}" PROPERTIES QT_RESOURCE_ALIAS "qtbase_ja.qm")
    list(APPEND atk_catalogs "${qt_ja}")
endif()
qt_add_resources(atk_ui atk_catalogs PREFIX "/i18n" FILES ${atk_catalogs})

atk_set_compiler_warnings(atk_ui)

set_target_properties(atk_ui PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    FOLDER "Libraries"
    POSITION_INDEPENDENT_CODE ON
)
