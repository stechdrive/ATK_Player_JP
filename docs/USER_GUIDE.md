# ATK Player User Guide — Reviewing a Class or Team

This guide walks through a typical review: turning a folder of submitted clips
into a review, naming the clips after the people who made them, playing them
back, and sending notes. For installation see the [README](../README.md); for
every menu command and its shortcut see **Edit → Preferences → Shortcuts**.
Search by command, current shortcut or default shortcut.

---

## 1. The Review Library

Start ATK Player from the Start Menu or its icon and the **Review Library**
opens: every review you have made, newest first.

- **All Reviews / Starred / Archived** on the left. Star the reviews you are
  working on; archive finished ones to keep the list short (they are not
  deleted).
- **Search** finds reviews by name or folder.
- Each row shows the review's first clips, how many clips it holds, when it
  was last opened and its folder (a long path is shortened in the middle;
  hover it for the full path). **Open** (or a double-click) opens it in the player; **⋯**
  has Show Folder, Archive and Remove from Library. Removing a review from the
  library never deletes its clips or its project file.
- **Add Existing…** lists `.atkproj` projects you already have (choose one or
  several) without opening them; open them from the list as usual.
- Drop a single `.atkproj` file on the library or player, or choose
  **File → Open Project…**. This switches to the saved playlist and adds
  the project to the library. Choose **Save** if prompted to keep current
  changes. To open media directly, choose **Open Clips…**.

Opening a clip from Explorer (double-click), from Maya or Harmony, or through
the local API goes straight to the player; the library only appears when ATK
Player is started on its own. You can turn it off under **Edit → Preferences**,
and return to it at any time with **File → Review Library** (`Ctrl+Shift+H`).
Opening the library pauses playback. You can search, open a review or save
the current project while the player shortcuts and editing commands are off.
Choose **Return to Player** above the list to resume at the same frame,
including in an unsaved project.

The library is a small list kept with your ATK Player settings
(`reviews.json` in the application data folder). The reviews themselves are
ordinary `.atkproj` project files next to the clips.

## 2. Making a review from a folder

**New Review** (`Ctrl+Shift+N`, or the button in the library):

1. **Browse…** to the folder that holds the clips. It is searched in the
   background, so a network or OneDrive folder never freezes the window.
   Tick **Include clips in subfolders** if each person has their own folder.
2. Untick any clips you don't want. **Order by name** sorts the way people
   expect (`shot2` before `shot10`); **Order by date modified** puts the
   oldest first. Image sequences (`walk.0001.png`…) appear as one clip.
3. Name the review and click **Create Review**. ATK Player saves
   `<folder>/<name>.atkproj` and opens it.

When you reopen a folder review from the library with all links intact,
ATK Player offers to add late submissions. Opening a regular project does
not start a folder search.

### Relinking moved media

If a project opens with missing media, the dialog shows the count. Choose
a clip and click **Relink Media** to locate it, or choose **Open Anyway**
and use **Relink Media** on its playlist card later.

ATK Player checks exact filenames in the chosen destination for missing
clips from the same original folder. Check **Show Details** for other
takes that share a filename. Choose **Relink All** or **Only This Clip**.
Other folders, existing valid links and unresolved clips stay as they were.
Press **Ctrl+S** to save the new paths.

The check skips directory listings and subfolders. For an image sequence
it checks a few representative numbers within the saved range. If these
pictures are missing, select an existing frame in that range manually.

## 3. Naming clips after people (Rename from Team List)

Students and staff rarely name files consistently. **File → Rename Clips from
Team List…**, or the rename button in the review header, matches each clip to
a person on a list and renames it.

### The list

Any of these work; ATK Player reads the first sheet:

- **Excel**: `.xlsx`, `.xlsm`, and older `.xls` (Excel 97–2003) workbooks.
- **CSV** or **text** (comma, semicolon or tab separated), as saved by Excel,
  Google Sheets or a student information system.

Class lists exported as reports are fine: title rows, course details and
signature lines are skipped. ATK Player finds the row with headings such as
**ID**, **Name**, **First Name** or **Last Name**, and leaves out lines with
neither a name nor an ID. If it guesses the columns wrongly, choose them in
the window.

### Matching

Each clip is matched to one person, best match first:

| How the clip is named | Match |
|---|---|
| Contains the person's ID (`8834796_walk.mp4`) | High |
| First and last name, any order or separator (`Logel_Jordan`, `jordan-logel`) | High |
| Initial and last name (`JLogel`, `logel_j`) | High |
| Last name only, when nobody else shares it | Medium |
| Last name one letter off (`Smtih`) | **Check** — a suggestion only |

Change any match in the table. If a person has **two clips** (a resubmission,
or a copy you already renamed), the second one says **Second clip for …**;
pick the person there to give that clip the name instead. People with no clip
are listed below the table.

### What gets renamed

- **Only the names shown in ATK Player** (the default). The playlist, the
  Notes PDF and exports use the new names; the files are untouched.
- **The files on disk**, when you choose it. Everything is checked before any
  file is renamed (illegal or duplicate names, names already taken), and
  ATK Player asks you to confirm. Drawings, notes and statuses stay with their
  clips, and the project is saved pointing at the new names.

The **name pattern** builds each name, for example `{last}_{first}` or
`{order:02}_{last}_{first}`. You can use `{order}`, `{id}`, `{first}`,
`{last}`, `{full}`, `{original}` (the current name), `{review}`, `{date}`
and `{col:Heading}` for any other column of the list.

**Put the review in team-list order** sorts the playlist to match the list,
with unmatched clips last.

### Undo and safety

**Undo Last Rename** in the rename window puts every file back. A rename is
recorded before it starts, so if the computer stops part way through, ATK
Player offers to put the original names back the next time the review or the
rename window opens.

On Windows a file cannot be renamed while any program has it open. ATK Player
lets go of its own copy first and waits a few seconds for antivirus, Windows
Search or OneDrive to finish with a file. If another program still has a clip
open, nothing is renamed and you are told which file.

## 4. Playing the review

The **playlist** on the left shows a card for each clip: its number in a
strip down the left edge, a thumbnail, the frame count, and badges for notes,
drawings and status. **In viewer** marks the displayed clip, even when a
different card is selected. Click a card to select it, press `Enter` to open it or double-click to
play it. Shift-click selects a range and Ctrl-click adds or removes individual
cards. Drag the selection or use the arrows to move it. The minus button removes
selected clips from the playlist and leaves the files on disk. Hidden clips
keep their places when you reorder a filtered list. `F4` shows or hides the panel.
Check the counts if removing clips would affect notes, drawings, drafts or
adopted takes. Use **Edit > Undo** (`Ctrl+Z`) before closing the project to
restore the clips in their original order with their review information.

**Add a folder** by dropping it on the playlist or clicking the folder with a
plus sign. Hold `Shift` while dropping or clicking to include subfolders.
You can drop several folders and files together. Within each folder, readable
clips are added in natural order (`cut2` before `cut10`). Hidden files,
unsupported formats, duplicate paths and files without a readable first
picture are skipped. The current clip stays open. An empty playlist opens
the first clip. When numbered images are found, choose **Image Sequences**
or **Individual Images** once for the whole drop. Cancel to add none of them.

**Play one folder.** Open **View > Playlist** (`F4`) and drop the folders onto
the clip list (**Individual clips** when a sequence is present). A single new
folder opens immediately. Several new folders start collapsed. Click a
folder name to show or hide its clips, or use **Expand all** or **Collapse all**.
Clips from subfolders included with `Shift` stay under the dropped parent.
Drop a folder again to add new clips to the end of that group.
Files dropped individually stay outside the groups. Save the project to
keep the groups. Importing folders or rolls leaves categories up to you.

Press **▶** on the right of a folder, even when collapsed, or right-click
and choose **Play only this folder**. Playback starts with its first playable
clip and stops after its last. On a collapsed folder, 2/4 means the second
of four clips is open. If a category filter is active, only matching
clips play. Folding alone does not change playback. Click **Clear** above
the list to resume normal playback. Opening a clip outside that folder or
returning to **Sequence** also clears the restriction.
Choose **Playback > Loop This Folder** to repeat just that group. The button
beside Play shows the folder. Click its **×** to clear it even with the
playlist hidden. **Play Through Playlist** and **Loop Whole Playlist** also
clear the folder restriction. A category filter still applies.

**Arrange Playlist**: the list button at the bottom right of the playlist (or
**Arrange Playlist…** on a card's right-click menu) opens a window for bulk
reordering. Pick several clips with `Shift` or `Ctrl`, then move them together
with the up, down, top and bottom arrows, or drag them. To send clips to a
particular place, type its number in **Move to #** and press `Enter`, or just
type the number on the list (double-clicking a clip's number works too). **Sort by** reorders
the whole list by name (numbers in order, so `shot2` comes before `shot10`),
file date, length, category or review status, or reverses it.

**Categories**: name your own groups, such as class sections or shot types,
with **New…** in the Arrange window, then pick clips and **Set for Selected**.
A clip can have one category or none. Sorting by category groups the clips in
the order the categories were made. The category shows as a tag on the clip's
card, and a card's right-click **Category** menu files one clip quickly.
Categories and the order are saved with the review; nothing changes until you
click **Apply**.

When clips have categories, the playlist shows a heading above each group with its name and clip count. Use the category box under the **PLAYLIST** title to show one category at a time (or **No category** for the unfiled clips); **All categories** shows everything again. While a filter is on, playing through the playlist skips clips that are hidden.

What happens at the end of each clip is set with the arrow beside the
**Loop** button (also in the **Playback** menu):

| Choice | At the end of a clip |
|---|---|
| **Play Through Playlist** (default) | Goes on to the next clip; stops after the last |
| **Stop After Each Clip** | Stops at the end of the range. Play restarts the displayed clip at its in point or, if none is set, its first frame. |
| **Loop This Clip** | Plays the clip again |
| **Loop Whole Playlist** | Goes on to the next clip; the last goes back to the first |

In **Stop After Each Clip**, pressing `Space`, middle-clicking the video or
clicking **Play** controls the displayed clip even if you select one or more
other clips in the playlist. If you pause partway through, playback resumes
where you paused. Double-click a different clip to play it.

The **Loop** button itself (`L`) switches between your loop choice and your
non-loop choice, and both choices are remembered.
During folder playback, `L` toggles looping for that folder. In a narrow
window, click **•••** at the right of the playback controls for more tools.

**Playback speed**: the speed button beside Loop shows the rate the clip
plays at, such as `24fps`, or `12fps` at half speed. Its menu offers 0.1x to
2x; `<` and `>` step slower and faster, and `K` returns to normal speed. Away
from normal speed the clip plays without sound. Frame stepping and scrubbing
are not affected.

**Playing**: the play button is the large one in the middle of the bottom
bar, between the step and skip buttons. `Space` plays and pauses wherever you
are in the player, including just after typing a frame number; only fields
you type text into, such as notes, take the space instead.

Middle-click the picture to play or pause. Drag with the middle button to pan.
Double-click the picture to enter or leave Video Full Screen. Double-clicking
the footage counter opens its editor. In drawing mode the middle button only
pans and left clicks stay with the drawing tools. Use `Ctrl+0` to fit the image.

On Windows, playback uses the display's refresh cycle when available. A
24 fps clip on a 60 Hz screen normally holds each picture for two or three
refreshes. The player does not generate intermediate pictures. Pausing and
stepping still show individual source frames. If synchronized output is
unavailable, playback continues in the regular viewer.

On supported Windows systems, when you play a single clip with sound at
normal speed, the player draws the next frame in advance and times its
display to the audio device's playback position. A/B comparison and visible
annotations use the regular drawing path.

**Saving**: the **Save** and **Save As** buttons at the top right, beside
Export, save the review project (`Ctrl+S` / `Ctrl+Shift+S`).

**Current frame**: the large yellow number to the left of the timeline is the
frame on screen. Click it, type a frame number and press `Enter` to go there.
The frame number also sits on top of the playhead at all times, outlined; it
fills in yellow while you drag the playhead.

**Set a playback range.** Go to the first frame you want and click **In** (`I`)
beside the loop control. Go to the last frame and click **Out** (`O`).
The brackets on the timeline show the section that plays, loops and exports,
including both endpoints. You can still click or step outside the marks.
Playing from outside the range starts at the in point.

Click **Range** to use the entire clip. Click **Full (marks kept)** to
restore the range. **Full** on its own means there are no saved marks.
The `\` key also switches between them. Right-click any of the three buttons
and choose **Clear In/Out Points** to remove both marks. Each clip saves its
own marks in the review project.

**Zoom the timeline.** Roll the wheel over the ruler or use **View > Timeline
Zoom In** (`=`) and **View > Timeline Zoom Out** (`-`). A horizontal scroll bar
appears below the ruler only when zoomed in. Drag it, middle-drag the timeline
or hold `Shift` and roll the wheel to pan. Double-click the scroll bar or
choose **View > Fit Entire Timeline** to see the whole clip. These operations
keep your playback and export range intact.

**Open Folder**: the button beside the clip name at the top (and the folder
icon at the top right) opens the clip's folder in Explorer (Windows) or Finder
(macOS) with the clip selected.

**Zoom**: the zoom button near the right of the bottom bar shows the zoom level
(**Fit**, or a percentage). Its menu zooms in and out, fits the picture, or
picks 25%, 50%, 100%, 200% or 400%. The button beside it fits the picture.

In ATK Player JP, use 100% (`Ctrl+1`) or a whole-number multiple such as
200% or 400% to inspect individual pixels. At 200%, each source pixel fills
a 2×2 block. At fractional enlargements such as 125%, only screen pixels
that span a source pixel boundary blend colours in proportion to the area
covered. This keeps fine lines and lettering more even with both manual
zoom and full-screen Fit.

**Cinema mode**: the wide-rectangle button at the right of the bottom bar (or
`C`, or **View > Cinema Mode**) widens the picture without going full screen.
The playlist and waveform disappear. The frame track, markers, In/Out
controls and playback buttons stay available. Press `C` again to restore
the previous layout.

Frame stepping (`Left` / `Right`), in and out points (`I` / `O`), bookmarks (`B`)
and A/B comparison work as described in the README.

### Checking individual takes against the edit

If the project already has a sequence with a mix, press `F4` and double-click
a matching clip under **Individual clips**. The sequence supplies the sound.
For a standalone playlist, set up the edit and audio as follows.

1. Choose **Edit > Set Up Edit Audio Review...**. Click **Select EDLs…**
   and select the picture EDLs (V1, V2, …) together. If the mix is missing
   or incorrect, click **Select audio…** and choose a WAV or an AAF with
   the mix from the same edit.
2. Check the audio filename, edit frame rate and **Audio start TC**. This
   is the non-drop record timecode at the very start of the audio, including
   any countdown. **Audio source** normally starts with the embedded AAF mix.
3. In **Slate (frames)**, enter the number of frames before the first picture.
   Use zero for clips without a slate. Set the tail length separately.
   Select **Play the edited range only**
   and click **Start review**.
4. Choose **File > Add Media to Playlist...** to add the shot movies.
   Select a take, press `Enter` to open it,
   check the cut and green range, and press `Space` to play or pause.

You can also drop the picture EDLs and mix together. A label shows what
will open before you release the files. EDLs alone create footage markers
on an open clip. With no clip open, EDLs alone set up sequence review.
During sequence playback, EDLs with or without audio open sequence setup.
In the setup dialog, **Auto**
checks the EDL folder, nearby audio bins and the corresponding dated media
folder. Choose a file by name in **Audio source**. Use **Select audio…** for
a file outside the list or a movie with sound.
On Windows the AAF reader supports one embedded PCM WAVE or a stereo pair
of mono WAVEs from one master, starting at zero with no intervening edits.

To hear effects, dialogue or music alone, choose that WAV in **Audio source**.
Return to the embedded AAF mix to hear everything. Once two or more sources
are set up, click **Audio** above the timeline to switch at the current
frame. The button shows the selected file, including the parent folder
when names match. Wait for **Loading** to clear before checking sync.

ATK checks the BWF timestamp
and EDL audio placement and compares short sections with the mix. The countdown
sync pop is optional. **Waveform matched** means that multiple sections agree.
If the sound is sparse, the recorded time may be available without a match.
Check an audible cue against the picture. If the field is blank, supply the
matching AAF and click **Auto-align** or enter **Audio start TC** manually.
Include any leading silence. For picture starting at 01:00:00:00, a mix
with a ten-second countdown starts at 00:59:50:00.

A positive sync adjustment selects later audio, in samples at 48 kHz.
Save the setup as an `.atkmix` file and drop it on
the player to review its settings again. It includes absolute paths to the
EDLs and selected audio files and remembers each start position. Per-take choices last only until you change clips.

Use constant-rate movies at the edit rate. The production, episode and
cut must match the EDL clip name. For example, `012_T1.mov` and `012_T2.mp4`
share a cut. An optional F suffix counts all frames in each file. If the shot occurs
more than once in the edit, choose a record timecode.

Press `Alt+,` or `Alt+.` to compare picture matches. A composite may already
incorporate the gaps removed from the pencil test. Check the continuous
choices first. **Offline edit** follows the earlier jumps and repeats where
the media permits them. **Manual start** counts from 1 after the slate.
The bar flags overlaps, repeats, speed changes and other uncertain matches.
It does not render effects.

**Edit only** plays the selection in record order. **Full source** follows
the movie, leaving unused frames silent and mapping repeats to their first
use. The strip and waveform show the source ranges. REC shows the current
record timecode. Use normal speed to hear the mix, or enable **Step audio**
to check individual pictures.

Add both takes to the playlist, open the earlier take, then choose
**View > A/B Comparison**. ATK first looks for another take of the same shot
for B. To compare any two clips, select them in the A and B lists. Reopening
comparison for A in this session restores the last available B, offset and
audio selection. The timeline stripe shows the overlap for constant-rate
sources. Orange marks the regions where B holds its first or last frame.
Check the held-frame notice even in Difference and Blend views.

With edit review enabled, **Edit audio**
plays one mix for both pictures. Check the A/B sync indicator and B's
range. Both follow the same REC timecode even when their source ranges
differ. If B cannot be matched, only A follows the edit. Change B or
check the picture match before judging sync. The comparison audio menu
also lets you listen to A, B or an external file.

Review only affects playback. Markers, annotations and export ranges keep
their original timing. To export a comparison, select A, B or external
audio. With **Edit audio** selected the export uses A's original audio.

### Check a sequence and replace takes

1. Choose **Edit > Set Up Sequence Review...** and select the picture EDLs
   together. Select a mix, check its start TC, the edit rate and the slate
   length. To start with just the picture EDLs, check **Review without audio**.
   If dialogue, effects and music arrive as separate WAVs, use **Audio source**
   to listen to one at a time. Click **Apply** to change an existing sequence.
   A saved project remembers the start position for each selected source.
2. Click **Create sequence**. ATK checks movies already in the playlist.
   Press **F4** to show the playlist. Drop a roll folder on the pinned
   **Sequence** row, or on the picture while reviewing the sequence.
   Hold Shift to include subfolders. Use Space to play in edit order.
   An unavailable shot keeps its
   duration and displays a card when there is no reference picture.
3. Drop each new roll in turn. A unique higher take with matching production,
   episode, shot and take series replaces the earlier picture. Choose
   **Navigate changed cuts only** to limit the cut list and arrows to the latest changes.
   Playback still includes surrounding shots. Choose **••• > Last import…**
   below the picture to see replacements, ties and skipped movies.
   The report separates shots flagged by this import from all pending shots.
   **Choose take** shows how many are still pending.
   To undo the assignments, press `Ctrl+Z` after import. The new clips remain
   available and takes manually changed since the import keep their selections.
4. Click **Choose take…** and select **Check match** to resolve ties or inspect
   trims. Check the folder, file and picture range. **Review A** and
   **Compare A/B** let you preview candidates before clicking **Adopt**.
   Lock a take to keep it on later imports. Keep previous files in their own
   folders so you can still compare them.
5. Click **Review shot** to draw or write notes at the corresponding source
   frame, or **Compare previous** to see the adopted and previous takes.
   **Back to sequence** and the pinned playlist row return to the saved
   edit frame.

#### Jump between cuts during sequence review

Press **Down** to jump to the next cut. **Up** returns to the start of the
current cut or, at its first frame, to the preceding cut. During playback,
press **Up** again quickly to go back another cut without pausing. You can
also use **View > Previous Cut** and **View > Next Cut**, or the arrows on
either side of the cut list below the picture.
**Navigate changed cuts only** limits these jumps to the last roll. When reviewing an
individual clip the same keys follow its footage markers.

#### Use a full-length reference movie

In **Edit > Set Up Sequence Review...**, click **Select movie…** next to
**Reference**. Choose a constant-rate movie of the same edit at the edit
frame rate. Any filename and folder will work. The movie fills in shots
without a take. To hear its audio as well, select it under **Select audio…**.

Check **Reference TC** against the first picture. For a picture starting
at 01:00:00:00 with a ten-second audio countdown, set the audio start to
00:59:50:00. If the movie has no embedded TC, a blank field uses the mix
start, or the first EDL event for a silent review. Enter a different TC if
needed.

The range check covers visible shots. Bars and credits outside those shots
can be absent. For partial coverage, click **Show details** to see each
missing interval and frame count. You can still proceed. If no shot overlaps,
correct the TC, select another movie or click **Clear**. Play the edit to
confirm the pictures and cut points.

#### Switch between the sequence and individual clips

The same playlist holds the sequence and **Individual clips**. Drop movies
or folders on the clip list to add them without changing the adopted takes.
When dragging over the picture, release on **Add to playlist** or
**Update sequence takes**. Outside those targets, the picture accepts
updates during sequence playback and additions during individual review.
This also works for movies outside the edit. Double-click a clip to play it,
or select it and press Enter to open it paused. Click **Sequence** to return
to your place in the edit.

When the sequence has a mix, matching clips play with the same edit audio,
including previous takes and clips played with a folder's **▶** button.
Opening a clip from the list starts at the beginning of its edit, while
**Review shot** opens the frame you were watching. For a repeated shot,
choose its record timecode if **Choose TC** appears. Movies outside the edit
keep their own sound. Click **×** on the edit audio bar to use the original
sound for this and subsequent clips. Use **Edit > Edit Audio Review**
(`Ctrl+Alt+M`) or return to the sequence and reopen a clip to restore the mix.

Use **File > Save Project** to keep the clips, edit, takes, trims, locks,
marks and bookmarks in one `.atkproj` file. Projects with a sequence use
format v10. Use **Save As** to keep an original that opens in older versions.
Keep the movies and audio files available.
Dissolves, fades to and from black or white, and selected wipes are previews.
Check titles, speed changes and composites against the editorial reference.

## 5. Notes, drawings and status

- **Draw on Frame** (`D`, the palette button at the left of the bottom bar)
  shows the drawing row: pencil, pen, brush, marker,
  custom (imported Photoshop) brushes, line, arrow, rectangle, ellipse, text,
  eraser and select, with colour and size (`[` / `]`). Tracing paper (`T`),
  ghosts (`G`), Hold Drawings, Drag Markers and Flip Canvas (`H`) sit in the
  bottom bar; Flip Canvas is also on the drawing row.
- **Text** shows a dark outline around light letters and a light outline
  around dark letters as you type, including during IME composition.
  Double-click a label with the select tool to edit it with the same outline.
  Finished labels and exports keep their usual dark outline.
- **Add a reference image** while drawing with `D`. Choose **Insert Image
  from File**, or copy a picture or one image file and press `Ctrl+V` over
  the viewer or click **Paste Image**. This centres the image in the visible
  picture. To position it directly, drop one image file onto the picture.
  With drawing off, on the playlist, or with several files, dropping files
  adds media to the playlist. The inserted reference image is
  selected immediately. Drag to move, drag a corner or side to resize, or
  drag the round handle to rotate. Hold `Shift` on corners to keep the
  aspect ratio or on the rotation handle to snap to 15 degrees. Hold `Alt`
  to scale about the centre. **Image opacity** affects the selected image
  independently of the brush. The eraser leaves it in place. Press `Delete`
  to remove it. A newer copy of a drawing or note takes priority for
  `Ctrl+V`. **Paste Image** always uses the system clipboard.
  PNG data is embedded once per distinct image. Projects with images use
  format v7 or newer and require a compatible player. Use **Save As** to keep a copy
  for older builds. Images follow drawing hold and burn-in settings.
- **Hold Drawings** (`Shift+H`, the pin button): a drawing stays on screen on
  the frames after it until that reviewer draws again. A
  faint bar under the timeline shows how far each one holds. The arrow beside
  the button chooses what drawing on a held frame does: **Add to Current
  Drawing** adds the strokes to the held drawing, on the frame it was drawn
  on. The top left of the viewer identifies the frame you will edit.
  **Add New Drawing** starts a new drawing on the frame on screen, which
  then holds from there. Erasing, moving or clearing a held drawing changes it
  where it was drawn. **Don't Hold Drawings** turns it off. Holding is a view
  setting: exports keep their own "keep on screen" choice.
- **Adjust a drawing** with the select tool: click it to show its handles.
  Choose a colour from the toolbar to recolour the selected stroke, shape or
  text without retyping. Its size and opacity stay the same. Pasted images
  and the colour of the next brush stroke are unaffected.
  Drag the square handles to resize it (`Shift` keeps its proportions, `Alt`
  resizes from the centre) and the round knob above it to rotate it (`Shift`
  snaps to 15°). Lines and arrows have a handle on each end; text resizes from
  its corners. Drag the drawing itself to move it, press `Esc` during a drag to
  put it back, and `Ctrl+Z` to undo.
- **Copy, cut and paste between frames** with the copy, cut and paste buttons
  on the drawing row, or `Ctrl+C`, `Ctrl+X` and `Ctrl+V`. With a drawing
  picked by the select tool, they copy or cut just that drawing; with nothing
  picked, everything on the frame, drawings and notes. Go to another frame,
  or another clip, and paste: everything lands in the same place on the
  picture. A single pasted drawing comes up selected, so you can drag it into
  position straight away. To copy one written note, right-click it in the
  Notes panel and choose **Copy Note** or **Cut Note**, then paste.
- **Drag a frame's notes and drawings to another frame** on the timeline: the
  small orange marks under the track show which frames have them. Turn on
  **Drag Markers** (the button with arrows pointing apart; off by default) and
  the marks grow into handles: drag one to another frame to move everything
  there, or hold `Ctrl` while you let go to copy instead. Clicking a mark goes
  to that frame whether Drag Markers is on or off. Each paste, cut or drag is
  one undo step.
- **Move several frames' notes at once**, like keys in Maya's time slider:
  hold `Shift` and drag across the timeline to select every mark in that
  range (it is shaded blue), or `Shift`+click marks to add or remove them one
  at a time. Then drag inside the blue band to slide the whole group along
  the timeline; each frame keeps its own notes and drawings, and the group
  keeps its spacing. Hold `Ctrl` while you let go to copy instead. Click
  outside the band or press `Esc` to clear the selection. This works whether
  Drag Markers is on or off, and the whole move is one undo step.
- The **Notes** panel (`F6`, or **Notes** at the top right) starts closed so
  the picture stays large. Notes can be searched and sorted; `Ctrl+.` and
  `Ctrl+,` jump between frames with notes or drawings.
  When space is tight, switch between the **Notes** and **Bookmarks** tabs.
- Press `Ctrl+S` to keep unfinished notes as local drafts on this device.
  Reopen the same project at the same location and select **Notes > Drafts**
  to return to the clip and frame. Press **Submit** or `Enter` and save
  again to include a note in the project. Drafts stay out of exports.
- Right-click a note and choose **Change Author** to correct one name. For a
  project-wide correction, choose **Change Authors in Project** from the same
  menu or use the person-and-pencil button at the top of the panel. Select
  the old name and check the counts before applying the change. Exact matches
  include filtered and resolved notes across all clips. Leave the new name
  blank for anonymous notes. Your name for future posts stays the same.
  `Ctrl+Z` undoes the entire change and `Ctrl+Shift+Z` redoes it.
- Set each clip's **status** (Not reviewed, In review, Needs changes,
  Approved) in the review header. It shows on the playlist card and is saved
  in the project.

### Bringing multiple reviewers together

Set **Reviewer name** in **Notes** (`F6`) before you start. Check the name
before sharing a file, as it can initially come from Windows. A blank name
means anonymous. New comments, drawings and reference images use this name.
Editing or moving an instruction keeps its author. Pasting creates a new
instruction. Send your saved `.atkproj` to the coordinator.

1. Start with your own playlist or use `Ctrl+N`. Choose **File → Merge
   Reviews** and select the projects together. You can fill in missing names
   per file. Existing names stay intact.
2. Check the match table. Only the original filename is used. Ignoring the
   final extension matches `C001_T1.mov` with `C001_T1.mp4`, keeping
   `C001_T2` distinct. Matching ignores case unless you enable **Match letter
   case**. Confirm ambiguous destinations. Source frame numbers must refer
   to the same pictures. Match the slate length and frame rate before merging.
3. Choose how to handle different edits of the same instruction. Identical
   imports are skipped. **Keep both** preserves both versions. Confirm to
   append new cuts and merge instructions in place on existing ones. The
   existing playlist order, links, markers, slate lengths and ranges stay intact.
   Use `Ctrl+Z` to undo the merge or `Ctrl+Shift+Z` to redo it.
4. Use **Save As** to keep the originals. Files with new instruction IDs,
   reviewer layers, locks or offline imports use format v9 or later. Versions 1–8
   still open. Legacy entries use their clip and local instruction IDs
   together. Copies made independently may look identical and remain distinct.

On Windows, new clips with directly accessible local media can play after
confirmation. Network references, missing clips and image sequences remain
offline. In Notes choose the offline clip and click a drawing card for a
16:9 preview. Right-click its playlist entry and choose **Relink Media**
when the footage is available.

The Notes panel groups exact names across the project. Double-click a name
to solo or restore it, or use **Show All**. Locks are saved. Visibility is
temporary. A new named reviewer other than yourself is initially locked
unless you turn that option off. Show and unlock a layer before editing.
If you cannot add comments or draw after isolating someone else, use
**Show All** and check that your own name is unlocked. Hidden drawings
also disappear from onion skins. The eraser skips hidden and locked layers.
To correct one drawing, select it and use **Change Drawing Author**. For a
bulk change, choose notes, drawings or both in **Change Authors in Project**.

### Copy for Retake Sheet

Choose **Copy for Retake Sheet** in File or Notes (F6). The dialog starts
with the entire playlist, including offline clips and resolved comments.
Switch to selected clips or the current clip to narrow the scope. If you
hid or isolated reviewers, choose **All reviewers** to include everyone
without changing the viewer. Excluding resolved comments keeps drawings
on those frames.

Check **cut** against the original filename. For example, `C023_T02.mp4`
gives cut `023` and take `T02`. For an edited reel such as `ALL01.mov`,
check the label on the active EDL or manual marker. **Next unassigned cut**
opens the next missing number for editing. Assign or uncheck ambiguous
frames such as dissolves. Double-click an existing number to correct it.

**Preview by cut** shows one row per cut, in order of first occurrence.
Each notes cell has a heading and numbered instructions for each reviewer.
Within one clip, frame and reviewer, comments precede distinct drawing text.
Artwork alone gets a reference to the file and one-based source frame.
Check mixed takes and reading order. Finalize the selection before editing,
as regrouping rebuilds the affected cells. Edits are local to this dialog.

- **Copy new rows** into column D of empty rows. This writes cut, take
  (possibly blank) and notes starting in D, E and F.
- To keep column E, check the row order and paste **Copy cut only** in D
  and **Copy notes only** in F. Leave **Match merged F–H cells** checked
  for a horizontal merge per row. Turn it off for unmerged cells.
- Use ordinary paste. For plain-text paste, format D as text first to keep
  leading zeroes. The player only copies to the clipboard. It never looks
  up or changes rows in a spreadsheet.

## 6. Sending the review

The **Export** button in the review header holds:

- **Export Notes PDF…** lists reviewed frames in order. **Include text notes**
  includes F6 comments and comment-only frames by default. **Also list text
  from the image in the text column** adds a selectable copy of D text and
  starts off. Drawings stay in the picture. Turn both off for pictures with
  frame captions only. Single and playlist exports share these preferences.
- **Export Notes Video (MP4)…**: the clip with its drawings and notes burned in.
  During A/B comparison, **File > Export Source A with Notes (MP4)…**
  exports A with its own audio and notes. **File > Export Comparison Video…**
  renders both pictures. Drawings and frame notes are unavailable for
  comparison exports.
- **Export Notes PDFs for Playlist…** saves one PDF per checked clip as
  `<clip>_review_notes.pdf`. Choose **One continuous PDF in playlist order**
  to fit the reviews together in `<project>_playlist_review_notes.pdf`.
  Each row shows its playlist number and clip name. Clips with nothing to
  list are greyed out. Choose **Replace** or **Keep Both** for existing files.
- **Copy for Retake Sheet…** sends one row per cut to the clipboard.
- **Export Review…** and **Export Current Frame…**, described in the README.

The **File** menu has all of these plus **Export Image Sequence…**.

Choose all, visible or selected reviewers for PDFs, stills, sequences
and videos. When you have isolated reviewers in Notes, the dialog starts
with the visible set. PDFs can overlay one frame, separate each reviewer's
image and comments within one document, or write separate PDFs with names
appended to the filenames. Continuous PDFs group the chosen playlist clips
for each reviewer. Offline reviews remain in the project and are listed
as unavailable before batch export.

Both PDF dialogs offer **Page layout** for A4 and US Letter. **Compact
(portrait)** is the initial choice for single and per-clip PDFs, which share
one setting. Continuous PDFs start with **Large images (landscape, auto-fit)**
and remember their own choice. For 16:9 pictures on landscape A4, two rows
normally fit at 150 mm wide. The app rewraps the comments and tries widths
down to 140 mm before moving a row to the next page. One review can use up
to 180 mm. Extra-long notes continue with the frame caption on the next
page. Both layouts preserve the original image dimensions.

For timing sheets, right-click one or more playlist clips and choose **First
animation frame**. An **8-frame slate** makes source frame 9 animation
frame 001. Choose **No slate** for a clip that starts on 001, use **Custom
slate length…** or set the displayed frame to 001. Footage markers and EDL intervals
take priority. **Follow counter preferences** removes a clip override.
Explicit clip starts require project format v8 or newer. Save a separate copy for
older builds. In the batch dialog, highlight rows to edit their starts.
Changes to checked rows apply to the project when you start the export.
Undo restores the previous starts together.

In either PDF dialog, **Animation (follow footage counter)** prints these
counts alongside optional source timecode. Notes during the slate stay
listed. **Show footage counter on pictures** starts with the viewer's F7
setting each time. Changing it affects only that export. The outside caption
still works with this option off and uses the viewer's count, including
cut labels and both sides of a dissolve.

The counter's default is 20 px at 1920 × 1080. Its lettering, backing and
margins scale with the picture, so the fitted viewer and embedded image
use the same proportions. Lines, text and pasted images appear in front of
the counter in both. In a PDF reader with image support, use its copy-image or extract-image
command to get the original pixel dimensions. Captions, comments and the
text of drawing labels are selectable when included. Higher resolutions
can increase file size.

For **Export Current Frame…**, select PNG or JPG in the save dialog. For a
sequence, choose a parent folder and then select **Image format**. PNG is
lossless and selected by default. **JPG quality** starts at 90 (1–100).
Lower it for smaller files. Check **Drawings on their frames** and **Frame
notes** to include the marks on the frames where they were made. The viewer's
drawing hold does not extend them onto other exported images.

Sequences use a new `<clip>_frames` (PNG) or `<clip>_frames_jpg` (JPG) folder
and preserve one-based source numbering. Choose a different parent if the
folder already exists.

**Set a save location once per review**: in the Export Review window, click
**Set Save Location…** and choose a folder. It is saved in the project, so
every later export of that review, including frames, image sequences and
Notes PDFs, starts in that folder instead of beside the project. Save the
project afterwards to keep it. **Browse…** still picks a different place for
one export, and **Clear** goes back to saving beside the project.

**Keep the burn-in choices for a review**: the Export Review window's
**Drawings, notes and burn-ins** choices (frame number, bookmarks, drawings,
frame notes, play-through, hold or freeze, tracing paper) are remembered for
the review or playlist while **Remember these choices for this review** is
ticked. Every later export of it, including Export Current Frame and Export
Image Sequence, starts from them, and they are saved in the project, so the
review still has them next time it is opened. Opening a different review or a
clip on its own starts from the standard choices again. **Use Defaults** goes
back to the standard choices for one export.

## Keyboard reference

| Action | Shortcut |
|---|---|
| Review Library | `Ctrl+Shift+H` |
| New Review from Folder | `Ctrl+Shift+N` |
| Play / Pause | `Space` |
| Toggle Edit Audio Review | `Ctrl+Alt+M` |
| Previous / next picture match | `Alt+,` / `Alt+.` |
| Previous / Next Frame | `Left` / `Right` |
| Loop on/off | `L` |
| Set in point / out point | `I` / `O` |
| In/out points on/off | `\` |
| Draw on Frame | `D` |
| Copy / Cut / Paste drawings and notes | `Ctrl+C` / `Ctrl+X` / `Ctrl+V` |
| Brush size | `[` / `]` |
| Tracing Paper / Ghosts | `T` / `G` |
| Hold Drawings on/off | `Shift+H` |
| Flip Canvas | `H` |
| Slower / Faster / Normal speed | `<` / `>` / `K` |
| Zoom in / out / Fit / 100% | `Ctrl+=` / `Ctrl+-` / `Ctrl+0` / `Ctrl+1` |
| Next / Previous note or drawing | `Ctrl+.` / `Ctrl+,` |
| Playlist / Bookmarks / Notes panels | `F4` / `F5` / `F6` |
| Cinema mode | `C` |

In the Review Library, `Tab` moves between reviews and their buttons, the
arrow keys switch between All, Starred and Archived, and `Space` or `Enter`
presses the focused button (for example **Open**).
