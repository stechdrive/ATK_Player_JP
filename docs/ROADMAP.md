# Roadmap

Milestones are ordered by dependency, not by preference. Each one should leave
the application in a state that runs and is worth using — no milestone is a
half-landed refactor.

**Released:** M0–M6 (0.2.x), still images and image sequences (0.3.0),
M9 — Annotation and Review Notes (0.4.x), and M10 — Review Library and
Interface Refresh (0.5.0). **Next:** M7 — macOS and M8 — Linux.

---

## M0 — Application Framework ✅

Establish an architecture that the rest of the work can be built on top of
incrementally.

- [x] CMake project with `atk_core`, `atk_ui`, `ATKPlayer` and test targets
- [x] `CMakePresets.json` for Ninja + MSVC and the Visual Studio generator
- [x] Qt 6 main window: menu bar, sources panel, viewer, timeline, transport,
      status readout
- [x] Reusable `ViewerWidget` and `TimelineWidget`
- [x] Central command table driving menus, shortcuts and transport buttons from
      one definition
- [x] Default shortcuts: Space, ←, →, Home, End, L, I, O, B
- [x] Transport that visibly changes state, with stepping, seeking, looping and
      in/out ranges wired to the timeline model
- [x] Placeholder architecture for media, playback, projects, export, A/B
      comparison and the external API
- [x] Platform abstraction with Windows, macOS and Linux implementations
- [x] Logging with per-subsystem categories and a startup banner
- [x] Version defined once in CMake and surfaced in the title bar
- [x] Unit tests for the core library
- [x] Documentation: architecture, building, roadmap, API, licences
- [x] Windows CI workflow
- [x] Portable presets: Qt located through `QT_ROOT`, no machine path committed
- [x] VS Code configure / build / test / run / debug workflow

---

## M1 — FFmpeg Single Video Playback

Make the player play something. This is the milestone that turns the framework
into an application.

- Link FFmpeg dynamically, LGPL components only
- Implement `FFmpegDecoder`: probe, seek, decode
- Populate `MediaMetadata` — resolution, exact rational frame rate, duration,
  frame count
- Decode on a dedicated thread feeding `FrameCache`; the UI thread never blocks
- File → Open Media, with drag and drop onto the viewer
- Real-time playback at the source frame rate, with dropped-frame handling
- Frame-accurate seeking and stepping
- Viewer fit modes: fit in window, 1:1, and the aspect-ratio handling that goes
  with them

**Capabilities this milestone delivers**

| | |
|---|---|
| Formats | MOV, MP4, MKV, AVI and anything else the LGPL FFmpeg build demuxes |
| Decoding | `libavformat`, `libavcodec`, `libswscale`, `libswresample` |
| Audio | Decoded and played in sync with the master clock |
| Stepping | Frame-accurate in both directions, no drift after seeking |
| Clock | `PlaybackClock` driving real frames rather than a placeholder extent |
| Cache | `FrameCache` fed by the decode thread, sized against a byte budget |

The Phase 0 placeholder extent disappears here: `setFrameCount()` clears
`isPlaceholder()`, so the **NO MEDIA** marking removes itself the first time a
file opens.

**Done when** a 1080p clip opens, plays at the correct rate, and stepping lands
on exactly the frame the status bar reports.

---

## M2 — Animation Review Tools ✅ COMPLETE

Make it a review tool rather than a viewer. **Complete; ready for human acceptance.**

Delivered so far:

- **Audible timeline scrubbing.** Dragging the timeline plays short faded grains
  at the media position under the cursor, from a dedicated audio path that never
  touches the playback clock.
- **Waveform on the timeline.** Amplitude peaks generated in the background and
  drawn above the track, so dialogue, silence and impacts are visible and the
  playhead crosses both.
- **Optional frame-step audio.** A separate, default-off command gives forward
  and backward arrow stepping centred review grains without compromising the
  exact visual navigation queue.
- **Active animation-review range.** In and out points control playback,
  looping and exports. Turning them off restores the whole clip.
- **Animation timeline controls.** The wheel zooms at the pointer. A scroll bar
  appears below the ruler while zoomed in. Panning and fitting the timeline
  preserve playback bounds.
- **Session bookmarks.** Stable single-frame markers, exact click navigation,
  wrapping next/previous commands, deletion, and default-on pixel-based scrub
  snapping. The dockable editor now manages names, multiline notes, palette
  colours and exact one-based frame positions. Inclusive ranges are created
  explicitly in the panel by typing Start/End or copying the active review
  range, then render as labelled, capped bands in a compact timeline strip and
  set the in and out points on activation.
- **Viewer zoom and pan.** Viewer Fit, device-pixel 100%, cursor-anchored wheel
  zoom, bounded middle-mouse pan, double-click Fit, and a compact status-bar
  percentage. Navigation persists through playback and frame changes and is
  deliberately independent of the timeline and playback state.
- **Application polish and preferences.** A central QSettings service persists
  review toggles, volume, shortcut overrides and optional window/dock layout.
  Edit → Preferences provides predictable draft/OK/Cancel semantics, conflict-
  checked configurable shortcuts, clear/reset actions and deterministic full
  reset. Native Qt command icons replace transport text glyphs and tooltips show
  current effective shortcuts.

The supplied 32×32 ATK Player PNG is embedded for runtime application/window
identity. A true multi-resolution Windows `.ico` remains M6 packaging work when
a larger master asset is available.

**Capabilities this milestone delivers:** timeline scrubbing with audio
scrubbing, bookmarks with names/notes/colours, In/Out points, loop ranges, and
viewer zoom and pan.

### Future Review Enhancements

These are deliberately beyond M2 and do not block M3: viewer magnification,
reverse/shuttle playback, onion skinning/previous-frame ghosting, and finer
cache controls.

---

## M3 — Projects and Playlists ✅ COMPLETE

Make a review session something you can save and hand to someone else.

- [x] Versioned `.atkproj` v1 JSON with atomic saves and relative media paths
- [x] Playlist multi-add, remove, drag reorder, Move Up/Down and source switching
- [x] Per-source Point/Range Bookmarks, metadata and active review ranges
- [x] Stable source UUIDs and missing-media retention/foundation
- [x] Loop-aware continuous playlist playback
- [x] Timestamp-derived ±10-second transport and persistent volume/mute popup
- [x] Recent projects and optional safe reopening of the last session
- [x] Transactional FFmpeg-validated missing-media relink workflow
- [x] Progressive background playlist metadata and explicit availability states
- [x] Stable UUID/path/token routing across reorder, removal, relink and project switch

---

## M4 — A/B Comparison

- [x] Transient `CompareSession` with stable A/B source UUIDs
- [x] Secondary video-only decode lane driven by A's single master clock
- [x] Playlist-ordered A/B selection with unavailable-source handling
- [x] Timestamp/rational mapping for unequal frame rates and source ranges
- [x] Side-by-Side and Stacked layouts
- [x] Independent A/B viewer transforms and active-pane commands
- [x] Selectable Source A, Source B, or independent External comparison audio
- [x] One-output follower routing with timestamp-mapped scrub/step audio
- [x] Selected A/B/External waveform mapped onto Source A comparison time
- [x] Fixed-pair replay from the Source A review-range start
- [x] Grouped Sources / Audio / Layout comparison toolbar
- [x] Fixed-pair range/Loop behavior
- [x] User-facing source offset controls
- [x] User-facing External Audio offset controls
- [x] Wipe comparison
- [x] Difference/blend display
- [x] Comparison video fullscreen
- [x] Composite viewer transform and comparison interaction polish

**Status:** COMPLETE. M4 provides synchronized A/B/External review from one
Source A clock, frame-oriented time offsets, five presentation modes, selected
waveform/audio mapping, and comparison video fullscreen.

---

## M5 — Export and External API ✅ COMPLETE

The milestone that connects ATK Player to the rest of a pipeline.

- [x] First export foundation: active-range H.264/AAC MP4 for single-source and
      all five A/B comparison layouts, using Source A native timestamps
- [x] Independent offline decode/render/encode job with immutable settings,
      progress, cancellation, temporary output and atomic replacement
- [x] Exact CFR packet timing and final-frame duration, verified by independent
      decoded-frame counts at integer and fractional rates
- [x] Image sequence and single-frame export
- [x] Burn-in of frame numbers, bookmarks and notes
- [x] Export runs off the UI thread with progress and cancellation
- [x] Implement `ApiServer`: newline-delimited JSON over a **loopback-only** TCP
      socket, off by default
- [x] Python client library in `integrations/python/`
- [x] Maya integration built on the Python client
- [x] Harmony integration via a Qt Script bridge to the Local API

**Capabilities this milestone delivers:** FFmpeg encoding for export, a Python
client library, and Maya and Harmony integrations built on top of it.

**Status:** COMPLETE. MP4 review export, current-frame and PNG image-sequence
output, burn-ins, local API transport, Python client, Maya playblast handoff and
the Harmony 25 script adapter are implemented. The Harmony integration completed
real human acceptance with Toon Boom Harmony Premium 25.0.0 build 23967 on
Windows 11, including full/custom-range review, reverse jump, preview cleanup,
failure handling, and synchronized audio playback. M6 packaging is next.

---

## M6 — Windows MSI Installer

- [x] WiX v4 per-machine x64 MSI definition in `packaging/windows/`
- [x] CMake install staging with Qt and required FFmpeg runtimes
- [x] Installed open-source licence texts and third-party notices
- [x] Start Menu shortcut and `.atkproj` association
- [x] Stable major-upgrade identity and clean uninstall ownership
- [x] Optional trusted SHA-256 signing architecture; RC1 remains unsigned
- [x] Manual/tagged release CI builds and verifies MSI/checksum artifacts

**Status:** COMPLETE. The 0.2.0-rc1 MSI passed real human acceptance covering
installation, installed launch, playback and audio, project association, Media
Information, export, A/B comparison, installed licences, uninstall, user-data
retention, and reinstall.

---

## M7 — macOS

- Build and test the existing source tree on macOS
- Complete `PlatformInfo_Mac.cpp`, including display-sleep inhibition
- `.app` bundle with the correct `Info.plist`, a `.dmg`, notarisation
- Native menu-bar placement and macOS keyboard conventions
- Retina / high-DPI verification in the viewer
- macOS CI job

---

## M8 — Linux

- Build and test on Ubuntu LTS as the reference distribution
- Complete `PlatformInfo_Linux.cpp`, including D-Bus screensaver inhibition
- AppImage as the primary distribution, with `.deb` if there is demand
- Wayland and X11 verification
- Linux CI job

---

## M9 — Annotation and Review Notes ✅ COMPLETE

- [x] Pressure-sensitive drawing tools, text, shapes and imported Photoshop brushes
- [x] Frame notes panel, tracing paper and onion-skin ghosts
- [x] Notes PDF and annotated MP4 export
- [x] Drawing cost independent of the number of strokes on a frame (0.4.1)

Released in 0.4.0 and 0.4.1. Plan: [ANNOTATION_PLAN.md](ANNOTATION_PLAN.md).

---

## M10 — Review Library and Interface Refresh ✅ COMPLETE

- [x] Visual system: teal accent, Lucide icon set, refreshed stylesheet
- [x] Drawing row with icon tools, Tool options pop-up and size/opacity pill
- [x] Playlist thumbnail cards with note, drawing and status badges
- [x] Review header, clip status, grouped bottom bar, images-only Notes PDF
- [x] Review Library start page and New Review from a folder; launch routing
- [x] Rename clips from a team list (CSV, `.xlsx`, `.xls`) with checks, undo and recovery
- [x] Playlist playback modes
- [x] Polish: keyboard paths, accessibility names, high-DPI icons, timeline time labels, user guide
- [x] Windows Debug and Release: CI build and full test suite pass on the merged head (run 38341193368); owner review on Windows

Plan: [REVIEW_LIBRARY_AND_UI_PLAN.md](REVIEW_LIBRARY_AND_UI_PLAN.md).
User guide: [USER_GUIDE.md](USER_GUIDE.md).

---

## Not scheduled

Ideas that are worth keeping but do not have a milestone yet:

- Colour management (OCIO), for review that has to match a grading pipeline
- DPX image sequences
- Editable clip-status labels, and a clip note not tied to a frame
- Network review sessions with a synchronised remote playhead
- A GPU decode and display path
