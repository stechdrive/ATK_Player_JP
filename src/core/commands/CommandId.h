#pragma once

namespace atk::commands {

/// Every user-invokable action in ATK Player.
///
/// UI widgets never handle key presses directly; they trigger a CommandId. The
/// mapping from key sequence to command lives in one table
/// (CommandDefinitions.cpp) so that user-configurable hotkeys can be added in
/// M2 without touching any widget.
enum class CommandId {
    // File
    ShowReviewLibrary,
    NewReview,
    RenameFromRoster,
    OpenMedia,
    NewProject,
    AddMediaToPlaylist,
    OpenProject,
    MergeReviews,
    SaveProject,
    SaveProjectAs,
    ExportReview,
    ExportCurrentFrame,
    ExportImageSequence,
    ExportReviewNotes,
    ExportNotesVideo,
    ExportReviewNotesBatch,
    CopyRetakeSheet,
    CloseSource,
    Quit,

    // Edit
    Preferences,
    ImportEdl,

    // Drawing (Edit menu)
    ToggleAnnotateMode,
    UndoAnnotation,
    RedoAnnotation,
    ClearFrameAnnotations,
    CopyAnnotations,
    CutAnnotations,
    PasteAnnotations,
    IncreaseBrushSize,
    DecreaseBrushSize,
    ToggleAnnotationsVisible,
    ToggleTracingPaper,
    ToggleGhosting,
    ToggleHoldDrawings,
    HoldDrawingsAddToCurrent,
    HoldDrawingsAddNew,
    HoldDrawingsOff,
    ToggleDragMarkers,
    NextAnnotatedFrame,
    PreviousAnnotatedFrame,

    // Playback transport
    PlayPause,
    Stop,
    PreviousFrame,
    NextFrame,
    StepBackFiveFrames,
    StepForwardFiveFrames,
    FirstFrame,
    LastFrame,
    ToggleLoop,
    PlaylistPlayThrough,
    PlaylistStopAfterClip,
    PlaylistLoopClip,
    PlaylistLoopAll,
    SkipBack10Seconds,
    SkipForward10Seconds,
    DecreasePlaybackSpeed,
    IncreasePlaybackSpeed,
    ResetPlaybackSpeed,
    PreviousPlaylistItem,
    NextPlaylistItem,
    RemovePlaylistItem,
    MovePlaylistItemUp,
    MovePlaylistItemDown,
    RelinkMedia,

    // Range and annotation
    SetRangeIn,
    SetRangeOut,
    ClearRange,
    ToggleInOut,
    AddBookmark,
    AddRangeBookmark,
    NextBookmark,
    PreviousBookmark,
    DeleteBookmark,
    ToggleBookmarkSnap,

    // Audio
    ToggleMute,
    ToggleAudioScrub,
    ToggleFrameStepAudio,
    VolumeUp,
    VolumeDown,
    LoadExternalAudio,
    ClearExternalAudio,
    ExternalAudioOffsetBackOneFrame,
    ExternalAudioOffsetForwardOneFrame,
    ResetExternalAudioOffset,

    // View
    ZoomIn,
    ZoomOut,
    ZoomFit,
    ZoomActualSize,
    FlipHorizontal,
    ToggleFootageCounter,
    AddFootageMarker,
    AdjustFootageOffset,
    PreviousFootageMarker,
    NextFootageMarker,
    MediaInformation,
    ToggleFullScreen,
    ToggleVideoFullScreen,
    ToggleCinemaMode,
    ToggleComparison,
    CompareSideBySide,
    CompareStacked,
    CompareWipe,
    CompareBlend,
    CompareDifference,
    CompareBOffsetBackOneFrame,
    CompareBOffsetForwardOneFrame,
    ResetCompareBOffset,
    ToggleSourcesPanel,
    ToggleBookmarksPanel,
    ToggleNotesPanel,
    TimelineZoomIn,
    TimelineZoomOut,
    TimelineZoomFit,

    // Help
    ShowWelcome,
    About,
    UserGuide,
    CheckForUpdates,
    OpenReleases,
};

} // namespace atk::commands
