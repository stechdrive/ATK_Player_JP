#include "core/commands/CommandDefinitions.h"

#include <QCoreApplication>

#include <algorithm>
#include <array>

namespace atk::commands {
namespace {

using C = CommandCategory;

// ---------------------------------------------------------------------------
// The command table.
//
// Default playback shortcuts:
//   Space  Play/Pause      Home  First Frame     I  Set In Point
//   Left   Previous Frame  End   Last Frame      O  Set Out Point
//   Right  Next Frame      L     Toggle Loop     B  Add Bookmark
//   Esc    Stop / cancel the current temporary action
//
// Brush size uses [ and ] only while drawing. I and O work in both modes.
//
// Adding a command means adding one row here; menus, shortcuts and the API
// command surface all derive from this array.
// ---------------------------------------------------------------------------
constexpr std::array kCommands{
    // File
    CommandDefinition{ CommandId::ShowReviewLibrary,  "file.reviewLibrary",    QT_TRANSLATE_NOOP("Command", "Review Library"),       C::File,     "Ctrl+Shift+H", false },
    CommandDefinition{ CommandId::NewReview,          "file.newReview",        QT_TRANSLATE_NOOP("Command", "New Review from Folder..."),C::File,  "Ctrl+Shift+N", false },
    CommandDefinition{ CommandId::RenameFromRoster,   "file.renameFromRoster", QT_TRANSLATE_NOOP("Command", "Rename Clips from Team List..."),C::File, nullptr,      false },
    CommandDefinition{ CommandId::OpenMedia,          "file.openMedia",        QT_TRANSLATE_NOOP("Command", "Open Media..."),        C::File,     "Ctrl+O",       false },
    CommandDefinition{ CommandId::NewProject,         "file.newProject",       QT_TRANSLATE_NOOP("Command", "New Project"),          C::File,     "Ctrl+N",       false },
    CommandDefinition{ CommandId::AddMediaToPlaylist, "file.addMediaPlaylist", QT_TRANSLATE_NOOP("Command", "Add Media to Playlist..."),C::File,   nullptr,        false },
    CommandDefinition{ CommandId::OpenProject,        "file.openProject",      QT_TRANSLATE_NOOP("Command", "Open Project..."),      C::File,     "Ctrl+Shift+O", false },
    CommandDefinition{ CommandId::MergeReviews,       "file.mergeReviews",     QT_TRANSLATE_NOOP("Command", "Merge Reviews..."),     C::File,     nullptr,        false },
    CommandDefinition{ CommandId::SaveProject,        "file.saveProject",      QT_TRANSLATE_NOOP("Command", "Save Project"),         C::File,     "Ctrl+S",       false },
    CommandDefinition{ CommandId::SaveProjectAs,      "file.saveProjectAs",    QT_TRANSLATE_NOOP("Command", "Save Project As..."),   C::File,     "Ctrl+Shift+S", false },
    CommandDefinition{ CommandId::ExportReview,       "file.exportReview",     QT_TRANSLATE_NOOP("Command", "Export Review..."),     C::File,     nullptr,        false },
    CommandDefinition{ CommandId::ExportCurrentFrame, "file.exportCurrentFrame",QT_TRANSLATE_NOOP("Command", "Export Current Frame..."),C::File,   nullptr,        false },
    CommandDefinition{ CommandId::ExportImageSequence,"file.exportImageSequence",QT_TRANSLATE_NOOP("Command", "Export Image Sequence..."),C::File,  nullptr,        false },
    CommandDefinition{ CommandId::ExportReviewNotes,  "file.exportReviewNotes", QT_TRANSLATE_NOOP("Command", "Export Notes PDF..."),  C::File,     nullptr,        false },
    CommandDefinition{ CommandId::ExportNotesVideo,   "file.exportNotesVideo", QT_TRANSLATE_NOOP("Command", "Export Notes Video (MP4)..."),C::File,nullptr,      false },
    CommandDefinition{ CommandId::ExportReviewNotesBatch,"file.exportReviewNotesBatch",QT_TRANSLATE_NOOP("Command", "Export Notes PDFs for Playlist..."),C::File,nullptr,false },
    CommandDefinition{ CommandId::CopyRetakeSheet,    "file.copyRetakeSheet",   QT_TRANSLATE_NOOP("Command", "Copy for Retake Sheet..."), C::File, nullptr, false },
    CommandDefinition{ CommandId::CloseSource,        "file.closeSource",      QT_TRANSLATE_NOOP("Command", "Close Source"),         C::File,     "Ctrl+W",       false },
    CommandDefinition{ CommandId::Quit,               "file.quit",             QT_TRANSLATE_NOOP("Command", "Quit"),                 C::File,     "Ctrl+Q",       false },

    // Edit
    CommandDefinition{ CommandId::Preferences,        "edit.preferences",      QT_TRANSLATE_NOOP("Command", "Preferences..."),       C::Edit,     "Ctrl+K",       false },
    CommandDefinition{ CommandId::ImportEdl,          "edit.importEdl",        QT_TRANSLATE_NOOP("Command", "Create Footage Markers from EDL..."), C::Edit, nullptr, false },
    CommandDefinition{ CommandId::ConfigureReviewSequence, "edit.configureReviewSequence", QT_TRANSLATE_NOOP("Command", "Set Up Sequence Review..."), C::Edit, nullptr, false },
    CommandDefinition{ CommandId::ConfigureEditReview,"edit.configureEditReview", QT_TRANSLATE_NOOP("Command", "Set Up Edit Audio Review..."), C::Edit, nullptr, false },
    CommandDefinition{ CommandId::ToggleEditReview,   "edit.toggleEditReview", QT_TRANSLATE_NOOP("Command", "Edit Audio Review"), C::Edit, "Ctrl+Alt+M", true },
    CommandDefinition{ CommandId::PreviousEditChoice, "edit.previousEditChoice", QT_TRANSLATE_NOOP("Command", "Previous Picture Match"), C::Edit, "Alt+,", false },
    CommandDefinition{ CommandId::NextEditChoice,     "edit.nextEditChoice", QT_TRANSLATE_NOOP("Command", "Next Picture Match"), C::Edit, "Alt+.", false },

    // Drawing
    CommandDefinition{ CommandId::ToggleAnnotateMode, "draw.annotateMode",     QT_TRANSLATE_NOOP("Command", "Draw on Frame"),        C::Edit,     "D",            true  },
    CommandDefinition{ CommandId::UndoAnnotation,     "draw.undo",             QT_TRANSLATE_NOOP("Command", "Undo"),         C::Edit,     "Ctrl+Z",       false },
    CommandDefinition{ CommandId::RedoAnnotation,     "draw.redo",             QT_TRANSLATE_NOOP("Command", "Redo"),         C::Edit,     "Ctrl+Shift+Z", false },
    CommandDefinition{ CommandId::ClearFrameAnnotations,"draw.clearFrame",     QT_TRANSLATE_NOOP("Command", "Clear Drawings on Frame"),C::Edit,   nullptr,        false },
    CommandDefinition{ CommandId::CopyAnnotations,    "draw.copy",             QT_TRANSLATE_NOOP("Command", "Copy Drawing or Frame"), C::Edit,    "Ctrl+C",       false },
    CommandDefinition{ CommandId::CutAnnotations,     "draw.cut",              QT_TRANSLATE_NOOP("Command", "Cut Drawing or Frame"),  C::Edit,    "Ctrl+X",       false },
    CommandDefinition{ CommandId::PasteAnnotations,   "draw.paste",            QT_TRANSLATE_NOOP("Command", "Paste to This Frame"),   C::Edit,    "Ctrl+V",       false },
    CommandDefinition{ CommandId::IncreaseBrushSize,  "draw.brushSizeUp",      QT_TRANSLATE_NOOP("Command", "Increase Brush Size"),  C::Edit,     "]",            false },
    CommandDefinition{ CommandId::DecreaseBrushSize,  "draw.brushSizeDown",    QT_TRANSLATE_NOOP("Command", "Decrease Brush Size"),  C::Edit,     "[",            false },
    CommandDefinition{ CommandId::ToggleAnnotationsVisible,"draw.showAnnotations",QT_TRANSLATE_NOOP("Command", "Show Drawings"),   C::Edit,     nullptr,        true  },
    CommandDefinition{ CommandId::ToggleTracingPaper, "draw.tracingPaper",     QT_TRANSLATE_NOOP("Command", "Tracing Paper"),        C::Edit,     "T",            true  },
    CommandDefinition{ CommandId::ToggleGhosting,     "draw.ghosting",         QT_TRANSLATE_NOOP("Command", "Ghost Drawings"),       C::Edit,     "G",            true  },
    CommandDefinition{ CommandId::ToggleHoldDrawings, "draw.holdDrawings",     QT_TRANSLATE_NOOP("Command", "Hold Drawings"),        C::Edit,     "Shift+H",      true  },
    CommandDefinition{ CommandId::HoldDrawingsAddToCurrent,"draw.holdAddToCurrent",QT_TRANSLATE_NOOP("Command", "Add to Current Drawing"),C::Edit, nullptr,     true  },
    CommandDefinition{ CommandId::HoldDrawingsAddNew, "draw.holdAddNew",       QT_TRANSLATE_NOOP("Command", "Add New Drawing"),      C::Edit,     nullptr,        true  },
    CommandDefinition{ CommandId::HoldDrawingsOff,    "draw.holdOff",          QT_TRANSLATE_NOOP("Command", "Don't Hold Drawings"),  C::Edit,     nullptr,        true  },
    CommandDefinition{ CommandId::ToggleDragMarkers,  "draw.dragMarkers",      QT_TRANSLATE_NOOP("Command", "Drag Markers"),         C::Edit,     nullptr,        true  },
    CommandDefinition{ CommandId::NextAnnotatedFrame, "draw.nextFrame",        QT_TRANSLATE_NOOP("Command", "Next Note or Drawing"),     C::Edit,     "Ctrl+.",       false },
    CommandDefinition{ CommandId::PreviousAnnotatedFrame,"draw.previousFrame", QT_TRANSLATE_NOOP("Command", "Previous Note or Drawing"), C::Edit,     "Ctrl+,",       false },

    // Playback
    CommandDefinition{ CommandId::PlayPause,          "playback.playPause",    QT_TRANSLATE_NOOP("Command", "Play / Pause"),         C::Playback, "Space",        false },
    CommandDefinition{ CommandId::Stop,               "playback.stop",         QT_TRANSLATE_NOOP("Command", "Stop"),                 C::Playback, "Esc",          false },
    CommandDefinition{ CommandId::PreviousFrame,      "playback.previousFrame",QT_TRANSLATE_NOOP("Command", "Previous Frame"),       C::Playback, "Left",         false },
    CommandDefinition{ CommandId::NextFrame,          "playback.nextFrame",    QT_TRANSLATE_NOOP("Command", "Next Frame"),           C::Playback, "Right",        false },
    CommandDefinition{ CommandId::StepBackFiveFrames, "playback.stepBackFive", QT_TRANSLATE_NOOP("Command", "Step Back 5 Frames"),  C::Playback, "Shift+Left",   false },
    CommandDefinition{ CommandId::StepForwardFiveFrames, "playback.stepForwardFive", QT_TRANSLATE_NOOP("Command", "Step Forward 5 Frames"), C::Playback, "Shift+Right", false },
    CommandDefinition{ CommandId::FirstFrame,         "playback.firstFrame",   QT_TRANSLATE_NOOP("Command", "First Frame"),          C::Playback, "Home",         false },
    CommandDefinition{ CommandId::LastFrame,          "playback.lastFrame",    QT_TRANSLATE_NOOP("Command", "Last Frame"),           C::Playback, "End",          false },
    CommandDefinition{ CommandId::ToggleLoop,         "playback.toggleLoop",   QT_TRANSLATE_NOOP("Command", "Loop"),                 C::Playback, "L",            true  },
    CommandDefinition{ CommandId::PlaylistPlayThrough,  "playback.playThroughPlaylist", QT_TRANSLATE_NOOP("Command", "Play Through Playlist"), C::Playback, nullptr, true },
    CommandDefinition{ CommandId::PlaylistStopAfterClip,"playback.stopAfterEachClip",   QT_TRANSLATE_NOOP("Command", "Stop After Each Clip"),  C::Playback, nullptr, true },
    CommandDefinition{ CommandId::PlaylistLoopClip,     "playback.loopClip",            QT_TRANSLATE_NOOP("Command", "Loop This Clip"),        C::Playback, nullptr, true },
    CommandDefinition{ CommandId::PlaylistLoopAll,      "playback.loopPlaylist",        QT_TRANSLATE_NOOP("Command", "Loop Whole Playlist"),   C::Playback, nullptr, true },
    CommandDefinition{ CommandId::SkipBack10Seconds,  "playback.skipBack10",   QT_TRANSLATE_NOOP("Command", "Skip Back 10 Seconds"), C::Playback, nullptr,        false },
    CommandDefinition{ CommandId::SkipForward10Seconds,"playback.skipForward10",QT_TRANSLATE_NOOP("Command", "Skip Forward 10 Seconds"),C::Playback,nullptr,        false },
    CommandDefinition{ CommandId::DecreasePlaybackSpeed,"playback.speedDown",  QT_TRANSLATE_NOOP("Command", "Slower"),               C::Playback, "<",            false },
    CommandDefinition{ CommandId::IncreasePlaybackSpeed,"playback.speedUp",    QT_TRANSLATE_NOOP("Command", "Faster"),               C::Playback, ">",            false },
    CommandDefinition{ CommandId::ResetPlaybackSpeed, "playback.speedReset",   QT_TRANSLATE_NOOP("Command", "Normal Speed"),         C::Playback, "K",            false },
    CommandDefinition{ CommandId::PreviousPlaylistItem,"playlist.previous",    QT_TRANSLATE_NOOP("Command", "Previous Playlist Item"),C::Playback,nullptr,        false,
                       QT_TRANSLATE_NOOP("Command", "Previous Cut") },
    CommandDefinition{ CommandId::NextPlaylistItem,   "playlist.next",         QT_TRANSLATE_NOOP("Command", "Next Playlist Item"),  C::Playback, nullptr,        false,
                       QT_TRANSLATE_NOOP("Command", "Next Cut") },
    CommandDefinition{ CommandId::RemovePlaylistItem, "playlist.remove",       QT_TRANSLATE_NOOP("Command", "Remove Playlist Item"),C::Playback, nullptr,        false },
    CommandDefinition{ CommandId::MovePlaylistItemUp, "playlist.moveUp",       QT_TRANSLATE_NOOP("Command", "Move Playlist Item Up"),C::Playback,nullptr,        false },
    CommandDefinition{ CommandId::MovePlaylistItemDown,"playlist.moveDown",    QT_TRANSLATE_NOOP("Command", "Move Playlist Item Down"),C::Playback,nullptr,      false },
    CommandDefinition{ CommandId::RelinkMedia,          "playlist.relink",      QT_TRANSLATE_NOOP("Command", "Relink Media..."),       C::Playback, nullptr,      false },
    CommandDefinition{ CommandId::SetRangeIn,         "playback.setRangeIn",   QT_TRANSLATE_NOOP("Command", "Set In Point"),         C::Playback, "I",            false },
    CommandDefinition{ CommandId::SetRangeOut,        "playback.setRangeOut",  QT_TRANSLATE_NOOP("Command", "Set Out Point"),        C::Playback, "O",            false },
    CommandDefinition{ CommandId::ClearRange,         "playback.clearRange",   QT_TRANSLATE_NOOP("Command", "Clear In/Out Points"),  C::Playback, nullptr,        false },
    CommandDefinition{ CommandId::ToggleInOut,        "playback.toggleInOut",  QT_TRANSLATE_NOOP("Command", "In/Out Points On"),     C::Playback, "\\",           true  },
    CommandDefinition{ CommandId::AddBookmark,        "playback.addBookmark",  QT_TRANSLATE_NOOP("Command", "Add Bookmark"),         C::Playback, "B",            false },
    CommandDefinition{ CommandId::AddRangeBookmark,   "playback.addRangeBookmark",QT_TRANSLATE_NOOP("Command", "Create Range Bookmark..."),C::Playback, nullptr,        false },
    CommandDefinition{ CommandId::NextBookmark,       "playback.nextBookmark", QT_TRANSLATE_NOOP("Command", "Next Bookmark"),        C::Playback, "Alt+Right",    false },
    CommandDefinition{ CommandId::PreviousBookmark,   "playback.prevBookmark", QT_TRANSLATE_NOOP("Command", "Previous Bookmark"),    C::Playback, "Alt+Left",     false },
    CommandDefinition{ CommandId::DeleteBookmark,     "playback.deleteBookmark",QT_TRANSLATE_NOOP("Command", "Delete Bookmark"),     C::Playback, "Ctrl+Shift+B", false },
    CommandDefinition{ CommandId::ToggleBookmarkSnap, "playback.snapBookmarks", QT_TRANSLATE_NOOP("Command", "Snap to Bookmarks"),   C::Playback, nullptr,        true  },

    // Audio
    CommandDefinition{ CommandId::ToggleMute,         "audio.toggleMute",      QT_TRANSLATE_NOOP("Command", "Mute"),                 C::Audio,    "M",            true  },
    CommandDefinition{ CommandId::ToggleAudioScrub,   "audio.toggleScrub",     QT_TRANSLATE_NOOP("Command", "Audio Scrub"),          C::Audio,    nullptr,        true  },
    CommandDefinition{ CommandId::ToggleFrameStepAudio,"audio.toggleFrameStep",QT_TRANSLATE_NOOP("Command", "Frame-step Audio"),     C::Audio,    nullptr,        true  },
    CommandDefinition{ CommandId::VolumeUp,           "audio.volumeUp",        QT_TRANSLATE_NOOP("Command", "Volume Up"),            C::Audio,    "Ctrl+Up",      false },
    CommandDefinition{ CommandId::VolumeDown,         "audio.volumeDown",      QT_TRANSLATE_NOOP("Command", "Volume Down"),          C::Audio,    "Ctrl+Down",    false },
    CommandDefinition{ CommandId::LoadExternalAudio,  "audio.loadExternal",   QT_TRANSLATE_NOOP("Command", "Load External Audio..."), C::Audio, nullptr, false },
    CommandDefinition{ CommandId::ClearExternalAudio, "audio.clearExternal",  QT_TRANSLATE_NOOP("Command", "Clear External Audio"), C::Audio, nullptr, false },
    CommandDefinition{ CommandId::ExternalAudioOffsetBackOneFrame, "audio.externalOffsetBackFrame", QT_TRANSLATE_NOOP("Command", "External Audio Offset -1 Frame"), C::Audio, nullptr, false },
    CommandDefinition{ CommandId::ExternalAudioOffsetForwardOneFrame, "audio.externalOffsetForwardFrame", QT_TRANSLATE_NOOP("Command", "External Audio Offset +1 Frame"), C::Audio, nullptr, false },
    CommandDefinition{ CommandId::ResetExternalAudioOffset, "audio.externalOffsetReset", QT_TRANSLATE_NOOP("Command", "Reset External Audio Offset"), C::Audio, nullptr, false },

    // View
    CommandDefinition{ CommandId::ZoomIn,             "view.zoomIn",           QT_TRANSLATE_NOOP("Command", "Zoom In"),              C::View,     "Ctrl+=",       false },
    CommandDefinition{ CommandId::ZoomOut,            "view.zoomOut",          QT_TRANSLATE_NOOP("Command", "Zoom Out"),             C::View,     "Ctrl+-",       false },
    CommandDefinition{ CommandId::ZoomFit,            "view.zoomFit",          QT_TRANSLATE_NOOP("Command", "Viewer Fit"),           C::View,     "Ctrl+0",       false },
    CommandDefinition{ CommandId::ZoomActualSize,     "view.zoomActualSize",   QT_TRANSLATE_NOOP("Command", "Viewer 100%"),          C::View,     "Ctrl+1",       false },
    CommandDefinition{ CommandId::FlipHorizontal,     "view.flipHorizontal",   QT_TRANSLATE_NOOP("Command", "Flip Horizontal"),      C::View,     "H",            true  },
    CommandDefinition{ CommandId::TogglePrecisionDither, "view.precisionDither", QT_TRANSLATE_NOOP("Command", "High Precision with Dithering"), C::View, "F8", true },
    CommandDefinition{ CommandId::ToggleReviewCurve, "view.toggleReviewCurve", QT_TRANSLATE_NOOP("Command", "Switch Between sRGB and Gamma 2.4"), C::View, "F9", false },
    CommandDefinition{ CommandId::ResetReviewCurve, "view.resetReviewCurve", QT_TRANSLATE_NOOP("Command", "Reset Clip Colour Space to Default"), C::View, "Shift+F9", false },
    CommandDefinition{ CommandId::ToggleFootageCounter, "view.footageCounter", QT_TRANSLATE_NOOP("Command", "Footage Counter"), C::View, "F7", true },
    CommandDefinition{ CommandId::AddFootageMarker,  "view.addFootageMarker", QT_TRANSLATE_NOOP("Command", "Add Footage Marker"), C::View, "F", false },
    CommandDefinition{ CommandId::AdjustFootageOffset, "view.adjustFootageOffset", QT_TRANSLATE_NOOP("Command", "Set Frame Number for Counter..."), C::View, "Shift+F", false },
    CommandDefinition{ CommandId::PreviousFootageMarker, "view.previousFootageMarker", QT_TRANSLATE_NOOP("Command", "Previous Footage Marker"), C::View, "Up", false,
                       QT_TRANSLATE_NOOP("Command", "Previous Cut") },
    CommandDefinition{ CommandId::NextFootageMarker, "view.nextFootageMarker", QT_TRANSLATE_NOOP("Command", "Next Footage Marker"), C::View, "Down", false,
                       QT_TRANSLATE_NOOP("Command", "Next Cut") },
    CommandDefinition{ CommandId::MediaInformation,  "view.mediaInformation", QT_TRANSLATE_NOOP("Command", "Media Information..."), C::View, nullptr, false },
    CommandDefinition{ CommandId::ToggleFullScreen,   "view.toggleFullScreen", QT_TRANSLATE_NOOP("Command", "Full Screen Application"), C::View,  "F11",          true  },
    CommandDefinition{ CommandId::ToggleVideoFullScreen,"view.toggleVideoFullScreen",QT_TRANSLATE_NOOP("Command", "Video Full Screen"), C::View, "Ctrl+Shift+F", true },
    CommandDefinition{ CommandId::ToggleCinemaMode,   "view.toggleCinemaMode", QT_TRANSLATE_NOOP("Command", "Cinema Mode"),          C::View,     "C",            true  },
    CommandDefinition{ CommandId::ToggleComparison,    "view.toggleComparison", QT_TRANSLATE_NOOP("Command", "A/B Comparison"), C::View, nullptr, true },
    CommandDefinition{ CommandId::CompareSideBySide,  "view.compareSideBySide", QT_TRANSLATE_NOOP("Command", "Comparison Side by Side"), C::View, nullptr, true },
    CommandDefinition{ CommandId::CompareStacked,     "view.compareStacked", QT_TRANSLATE_NOOP("Command", "Comparison Stacked"), C::View, nullptr, true },
    CommandDefinition{ CommandId::CompareWipe,        "view.compareWipe", QT_TRANSLATE_NOOP("Command", "Comparison Wipe"), C::View, nullptr, true },
    CommandDefinition{ CommandId::CompareBlend,       "view.compareBlend", QT_TRANSLATE_NOOP("Command", "Comparison Blend"), C::View, nullptr, true },
    CommandDefinition{ CommandId::CompareDifference,  "view.compareDifference", QT_TRANSLATE_NOOP("Command", "Comparison Difference"), C::View, nullptr, true },
    CommandDefinition{ CommandId::CompareBOffsetBackOneFrame, "view.compareBOffsetBackFrame", QT_TRANSLATE_NOOP("Command", "B Offset -1 Frame"), C::View, nullptr, false },
    CommandDefinition{ CommandId::CompareBOffsetForwardOneFrame, "view.compareBOffsetForwardFrame", QT_TRANSLATE_NOOP("Command", "B Offset +1 Frame"), C::View, nullptr, false },
    CommandDefinition{ CommandId::ResetCompareBOffset, "view.compareBOffsetReset", QT_TRANSLATE_NOOP("Command", "Reset B Offset"), C::View, nullptr, false },
    CommandDefinition{ CommandId::ToggleSourcesPanel, "view.toggleSources",    QT_TRANSLATE_NOOP("Command", "Sources Panel"),        C::View,     "F4",           true  },
    CommandDefinition{ CommandId::ToggleBookmarksPanel,"view.toggleBookmarks", QT_TRANSLATE_NOOP("Command", "Bookmarks Panel"),      C::View,     "F5",           true  },
    CommandDefinition{ CommandId::ToggleNotesPanel,   "view.toggleNotes",      QT_TRANSLATE_NOOP("Command", "Notes Panel"),          C::View,     "F6",           true  },
    CommandDefinition{ CommandId::TimelineZoomIn,     "view.timelineZoomIn",   QT_TRANSLATE_NOOP("Command", "Timeline Zoom In"),     C::View,     "=",            false },
    CommandDefinition{ CommandId::TimelineZoomOut,    "view.timelineZoomOut",  QT_TRANSLATE_NOOP("Command", "Timeline Zoom Out"),    C::View,     "-",            false },
    CommandDefinition{ CommandId::TimelineZoomFit,    "view.timelineZoomFit",  QT_TRANSLATE_NOOP("Command", "Fit Entire Timeline"), C::View,     nullptr,        false },

    // Help
    CommandDefinition{ CommandId::UserGuide,          "help.userGuide",        QT_TRANSLATE_NOOP("Command", "User Guide (Japanese)"), C::Help,     "F1",           false },
    CommandDefinition{ CommandId::ShowWelcome,        "help.welcome",          QT_TRANSLATE_NOOP("Command", "Welcome to ATK Player JP"), C::Help,    nullptr,        false },
    CommandDefinition{ CommandId::CheckForUpdates,    "help.checkUpdates",     QT_TRANSLATE_NOOP("Command", "Check for Updates on GitHub..."), C::Help, nullptr, false },
    CommandDefinition{ CommandId::OpenReleases,       "help.openReleases",     QT_TRANSLATE_NOOP("Command", "Open GitHub Releases ↗"), C::Help, nullptr, false },
    CommandDefinition{ CommandId::About,              "help.about",            QT_TRANSLATE_NOOP("Command", "About ATK Player JP"),     C::Help,     nullptr,        false },
};

} // namespace

QString CommandDefinition::title(bool sequence) const
{
    return QCoreApplication::translate("Command", sequence && sequenceName ? sequenceName : displayName);
}

QString CommandDefinition::shortcutTitle() const
{
    return sequenceName ? title() + QStringLiteral(" / ") + title(true) : title();
}

std::span<const CommandDefinition> allCommands()
{
    return { kCommands.data(), kCommands.size() };
}

bool isDrawingShortcut(CommandId id)
{
    return id == CommandId::IncreaseBrushSize || id == CommandId::DecreaseBrushSize;
}

const CommandDefinition* find(CommandId id)
{
    const auto it = std::find_if(kCommands.begin(), kCommands.end(),
                                 [id](const CommandDefinition& d) { return d.id == id; });
    return it == kCommands.end() ? nullptr : &(*it);
}

const CommandDefinition* find(QStringView key)
{
    const auto it = std::find_if(kCommands.begin(), kCommands.end(),
                                 [key](const CommandDefinition& d) {
                                     return QLatin1StringView(d.key) == key;
                                 });
    return it == kCommands.end() ? nullptr : &(*it);
}

QString categoryTitle(CommandCategory category)
{
    switch (category) {
    case CommandCategory::File:     return QCoreApplication::translate("Command", "&File");
    case CommandCategory::Edit:     return QCoreApplication::translate("Command", "&Edit");
    case CommandCategory::Playback: return QCoreApplication::translate("Command", "&Playback");
    case CommandCategory::Audio:    return QCoreApplication::translate("Command", "&Audio");
    case CommandCategory::View:     return QCoreApplication::translate("Command", "&View");
    case CommandCategory::Help:     return QCoreApplication::translate("Command", "&Help");
    }
    return {};
}

} // namespace atk::commands
