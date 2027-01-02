# ---------------------------------------------------------------------------
# atk_core -- everything with behaviour and no widgets.
#
# Media, playback, timeline, project, export, comparison, the API dispatcher and
# the platform abstraction. It links Qt Core and Qt Gui (for QImage and QColor)
# but NOT Qt Widgets, which is what mechanically enforces the rule that core
# logic cannot reach into the UI.
# ---------------------------------------------------------------------------

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/core/Version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/core/Version.h"
    @ONLY
)

set(ATK_CORE_SOURCES
    core/Logging.cpp
    core/UpdateChecker.cpp
    core/commands/CommandDefinitions.cpp

    media/MediaMetadata.cpp
    media/MediaSource.cpp
    media/ImageSource.cpp
    media/FrameCache.cpp
    media/PlaybackQueue.cpp
    media/AudioSourceReader.cpp
    media/WaveformData.cpp
    media/WaveformWorker.cpp
    media/FrameAudioRange.cpp
    media/AafMix.cpp
    media/EditAudio.cpp
    media/EditAudioSelection.cpp
    media/EditAudioSync.cpp
    media/WaveformMatch.cpp
    media/ScrubAudioWorker.cpp
    media/CompareAudioWorker.cpp
    audio/ScrubAudioEngine.cpp
    media/MediaDecoder.cpp
    media/SequenceDecoder.cpp
    media/MovieStamp.cpp
    media/DecoderWorker.cpp
    media/PlaylistProbeWorker.cpp
    media/ThumbnailWorker.cpp
    media/ffmpeg/FFmpegUtil.cpp
    media/ffmpeg/VideoColorConversion.cpp

    audio/AudioRingBuffer.cpp
    audio/AudioOutput.cpp

    playback/PlaybackClock.cpp
    playback/PlaybackController.cpp
    playback/PlaybackEditReview.cpp
    playback/ComparisonCompositor.cpp

    annotation/AnnotationImage.cpp
    annotation/AnnotationTypes.cpp
    annotation/AnnotationTransform.cpp
    annotation/AnnotationGhosting.cpp
    annotation/AnnotationHold.cpp
    annotation/ReviewLayers.cpp
    annotation/AnnotationStore.cpp
    annotation/AnnotationEraser.cpp
    annotation/AbrReader.cpp
    annotation/BrushLibrary.cpp
    annotation/BrushTip.cpp
    annotation/AnnotationRenderer.cpp
    annotation/AnnotationToolSettings.cpp
    annotation/StrokeBuilder.cpp

    timeline/Bookmark.cpp
    timeline/Edl.cpp
    timeline/EditReview.cpp
    timeline/ReviewSequence.cpp
    project/SequenceJson.cpp
    timeline/CutName.cpp
    timeline/EdlPlan.cpp
    timeline/FootageMarkers.cpp
    timeline/Timecode.cpp
    timeline/TimelineModel.cpp
    timeline/TimelineViewport.cpp

    project/Project.cpp
    project/ProjectSerializer.cpp
    project/ReviewMerge.cpp
    project/MediaRelink.cpp

    review/BatchRename.cpp
    review/CompoundFile.cpp
    review/FolderScanner.cpp
    review/FootageOverlay.cpp
    review/SequenceImport.cpp
    review/PlaylistImport.cpp
    review/ReviewLibrary.cpp
    review/RetakeSheet.cpp
    review/Roster.cpp
    review/RosterMatcher.cpp
    review/ZipArchive.cpp

    export/ExportSpec.cpp
    export/ExportBurnInRenderer.cpp
    export/ExportRenderer.cpp
    export/ExportJob.cpp
    export/ReviewNotesLayout.cpp
    export/ReviewPdfImages.cpp
    export/ReviewNotesPdf.cpp
    export/FFmpegExporter.cpp

    api/ApiCommands.cpp
    api/ApiServer.cpp

    playback/CompareSession.cpp
    playback/CompareVideoLane.cpp
)

set(ATK_CORE_HEADERS
    core/Logging.h
    core/UpdateChecker.h
    core/PortablePaths.h
    core/commands/CommandId.h
    core/commands/CommandDefinitions.h

    media/MediaMetadata.h
    media/MediaSource.h
    media/ImageSource.h
    media/VideoColor.h
    media/VideoFrame.h
    media/AudioBuffer.h
    media/MediaLibraryInfo.h
    media/DecodeGeneration.h
    media/FrameCache.h
    media/PlaybackQueue.h
    media/AudioSourceReader.h
    media/WaveformData.h
    media/WaveformWorker.h
    media/FrameAudioRange.h
    media/AafMix.h
    media/EditAudio.h
    media/EditAudioProbe.h
    media/EditAudioSync.h
    media/WaveformMatch.h
    media/ScrubAudioWorker.h
    media/CompareAudioWorker.h
    audio/ScrubAudioEngine.h
    media/MediaDecoder.h
    media/SequenceDecoder.h
    media/MovieStamp.h
    media/DecoderWorker.h
    media/PlaylistProbeWorker.h
    media/ThumbnailWorker.h
    media/ffmpeg/FFmpegUtil.h
    media/ffmpeg/VideoColorConversion.h
    media/ffmpeg/FFmpegRaii.h

    audio/AudioRingBuffer.h
    audio/AudioOutput.h

    playback/PlaybackClock.h
    playback/PlaybackController.h
    playback/EditMix.h
    playback/ComparisonCompositor.h

    annotation/AnnotationImage.h
    annotation/AnnotationTypes.h
    annotation/AnnotationTransform.h
    annotation/AnnotationGhosting.h
    annotation/AnnotationHold.h
    annotation/ReviewLayers.h
    annotation/AnnotationStore.h
    annotation/AnnotationEraser.h
    annotation/AbrReader.h
    annotation/BrushLibrary.h
    annotation/BrushTip.h
    annotation/AnnotationRenderer.h
    annotation/AnnotationToolSettings.h
    annotation/StrokeBuilder.h

    timeline/Bookmark.h
    timeline/Edl.h
    timeline/EditReview.h
    timeline/ReviewSequence.h
    project/SequenceJson.h
    timeline/CutName.h
    timeline/FootageMarkers.h
    timeline/PlaybackRange.h
    timeline/Timecode.h
    timeline/TimelineModel.h
    timeline/TimelineViewport.h

    project/Project.h
    project/ProjectSerializer.h
    project/ReviewMerge.h
    project/MediaRelink.h
    review/BatchRename.h
    review/CompoundFile.h
    review/FolderScanner.h
    review/FootageOverlay.h
    review/SequenceImport.h
    review/PlaylistImport.h
    review/ReviewLibrary.h
    review/RetakeSheet.h
    review/Roster.h
    review/RosterMatcher.h
    review/ZipArchive.h

    export/ExportBurnIns.h
    export/ExportSpec.h
    export/ExportBurnInRenderer.h
    export/ExportRenderer.h
    export/ExportJob.h
    export/ReviewNotesLayout.h
    export/ReviewPdfImages.h
    export/ReviewNotesPdf.h
    export/FFmpegExporter.h

    api/ApiCommands.h
    api/ApiServer.h

    playback/CompareSession.h
    playback/CompareVideoLane.h

    platform/ClockedAudioStream.h
    platform/CompoundStorage.h
    platform/MediaFile.h
    platform/PlatformInfo.h
    platform/VideoDevice.h
)

# Exactly one platform implementation is compiled. Adding a platform means
# adding a file here and nothing else.
if(WIN32)
    list(APPEND ATK_CORE_SOURCES platform/windows/ClockedAudioStream_Windows.cpp
                                 platform/windows/CompoundStorage_Windows.cpp
                                 platform/windows/MediaFile_Windows.cpp
                                 platform/windows/PlatformInfo_Windows.cpp
                                 platform/windows/VideoDevice_Windows.cpp)
elseif(APPLE)
    list(APPEND ATK_CORE_SOURCES platform/macos/PlatformInfo_Mac.cpp)
elseif(UNIX)
    list(APPEND ATK_CORE_SOURCES platform/linux/PlatformInfo_Linux.cpp)
else()
    message(FATAL_ERROR "No platform implementation for this system.")
endif()

add_library(atk_core STATIC ${ATK_CORE_SOURCES} ${ATK_CORE_HEADERS})
add_library(ATK::core ALIAS atk_core)

target_include_directories(atk_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

target_link_libraries(atk_core
    PUBLIC
        Qt6::Core
        Qt6::Gui
        # Audio output only. Still no Qt6::Widgets, so core code remains unable
        # to include a widget header.
        Qt6::Multimedia
        Qt6::Network
    PRIVATE
        ${FFMPEG_LIBRARIES}
        $<$<PLATFORM_ID:Windows>:ole32>
        $<$<PLATFORM_ID:Windows>:uuid>
)

# Public media headers expose FFmpeg handles. Treat vendor headers as system
# includes, keeping our full warning level on the code that uses them.
target_include_directories(atk_core SYSTEM PUBLIC ${FFMPEG_INCLUDE_DIRS})
target_link_directories(atk_core PRIVATE ${FFMPEG_LIBRARY_DIRS})

# Set PDF quality and chroma sampling independently.
if(TARGET Qt6::BundledLibjpeg)
    target_link_libraries(atk_core PRIVATE Qt6::BundledLibjpeg)
    target_compile_definitions(atk_core PRIVATE ATK_QT_JPEG)
else()
    target_link_libraries(atk_core PRIVATE JPEG::JPEG)
endif()

atk_set_compiler_warnings(atk_core)

set_target_properties(atk_core PROPERTIES
    AUTOMOC ON
    FOLDER "Libraries"
    POSITION_INDEPENDENT_CODE ON
)

add_subdirectory(ui)
add_subdirectory(app)
