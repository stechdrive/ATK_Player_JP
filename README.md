# ATK Player JP

[David Shepstone の ATK Player](https://github.com/dshepstone/ATK_Player) をもとに、stechdrive がアニメの映像チェック用に改修した非公式の日本語版です。[原版 0.6.1 のコミット](https://github.com/dshepstone/ATK_Player/commit/3e99f1072cdc6fad69e95a229f3fb3d9f01f89af) までの履歴を引き継いでいます。

## Windows 11 用ダウンロード（64 ビット・ポータブル版）

**[最新版の ZIP をダウンロード](https://github.com/stechdrive/ATK_Player_JP/releases/latest/download/ATK-Player-JP-Windows-x64.zip)**　｜　[バージョン・SHA-256 を確認](https://github.com/stechdrive/ATK_Player_JP/releases/latest)

1. [JP 版の最新リリース](https://github.com/stechdrive/ATK_Player_JP/releases/latest) で、配布元が `stechdrive/ATK_Player_JP` であることを確認します。**Assets**（添付ファイル）を開き、[ATK-Player-JP-Windows-x64.zip](https://github.com/stechdrive/ATK_Player_JP/releases/latest/download/ATK-Player-JP-Windows-x64.zip) を保存します。`.sha256` は照合用のテキストで、`Source code` は開発用です。
2. 下の手順で ZIP の SHA-256 を確認してから、ZIP を右クリックし、**［すべて展開］→［展開］** を選びます。
3. 展開したフォルダー内の **`ATKPlayer.exe`** をダブルクリックします。インストールや管理者権限は不要です。起動後は **F1** で日本語マニュアルを開けます。

### ダウンロードした ZIP の確認

エクスプローラーで、ZIP を保存したフォルダーを開きます。上部のアドレスバーに `powershell` と入力して Enter を押し、開いた画面に次の1行を貼り付けて Enter を押します。

```powershell
(Get-FileHash -LiteralPath '.\ATK-Player-JP-Windows-x64.zip' -Algorithm SHA256).Hash
```

表示された64文字がリリースページの **SHA-256** とすべて一致することを確認します。英字の大文字・小文字は区別しません。一致しない場合は起動しないでください。この確認でわかるのは配布された ZIP と同じ内容かどうかです。

### 「Windows によって PC が保護されました」と表示されたら

JP 版の `ATKPlayer.exe` にはデジタル署名がないため、初回起動時に Microsoft Defender SmartScreen の警告が出ることがあります。

- 配布元と SHA-256 を確認し、信頼できると判断した場合だけ、**［詳細情報］** を選びます。アプリ名が **`ATKPlayer.exe`** であることを確認し、**［実行］** を選びます。発行元は「不明な発行元」と表示されることがあります。
- **［実行］がない、会社の制限がある、ウイルスを検出した、判断に迷う** ときは中止してください。Windows の保護機能はオフにせず、会社の PC では管理者に確認してください。

更新時は別のフォルダーに展開し、アプリを終了してから旧版の `data` を移します。別の人に渡すときは履歴やサムネイルが残らないよう、ダウンロードした未使用の ZIP を渡してください。Releases には最新版だけを掲載します。過去のソースは Git の履歴とタグから確認できます。

参考　[Microsoft の SmartScreen 解説](https://learn.microsoft.com/ja-jp/windows/apps/package-and-deploy/smartscreen-reputation) ・ [Get-FileHash](https://learn.microsoft.com/ja-jp/powershell/module/microsoft.powershell.utility/get-filehash)

## JP 版でできること

- **日本語で操作**　メニューやツールチップを日本語化しました。**F1** で操作マニュアルを別ウィンドウに開けます。
- **フォルダーから素材を追加**　プレイリストにフォルダーをドロップすると、読み込める動画と静止画を名前順に追加します。**Shift** を押しながらドロップするとサブフォルダーも対象になります。連番はまとめて再生するか、1枚ずつ追加するかを選べます。
- **マウスで選択・再生**　プレイリストで **Shift＋クリック** は範囲選択、**Ctrl＋クリック** は個別の追加・解除、ダブルクリックは再生です。映像上では中クリックで再生・一時停止、中ドラッグで表示位置を移動、左ダブルクリックで全画面表示を切り替えます。描き込み中は中ボタンを移動専用にし、左ボタンで絵や文字を編集できます。
- **音を聞きながらコマ送り**　**← / →** で1コマ、**Shift + ← / →** で5コマ移動します。移動先の1コマ分の音を確認できます。
- **再生範囲を指定**　**I** でイン点、**O** でアウト点を設定します。描き込み中も使えます。`[` と `]` でブラシの太さを変えられます。［クリップごとに停止］では末尾で停止した後、**Space** で表示中のクリップのイン点または先頭から再生します。
- **カットごとの尺を確認**　**F7** でコマ数と秒＋コマを重ねて表示します。**F** で尺マーカーを置き、**Shift + F** で現在の絵を素材の何コマ目にするか指定します。**↑ / ↓** で前後のマーカーに移動できます。
- **修正指示を画像で共有**　描き込みやメモを焼き込んだ1枚の画像や連番を、PNG または画質を調整できる JPG で書き出せます。
- **参考画像を重ねる**　**D** で描き込みをオンにして、画像ファイルを映像上にドロップするか、コピーして **Ctrl+V** で貼り付けます。ツールバーからも挿入でき、位置・大きさ・角度・不透明度を調整できます。
- **描き込みとメモを修正**　文字は入力中も縁取りされます。［選択］で文字や線、図形を選び、パレットから色を変更できます。**F6** のメモでは記入者名を1件ずつ、またはプロジェクト全体で一括変更できます。
- **レビューをPDFで共有**　［メモをPDFに一括書き出し］で［一覧PDF］を選ぶと、プレイリスト順にカットを並べます。［画像優先（横向き・自動調整）］はコメント量に応じて1ページに1〜2件、［コンパクト（縦向き）］は短い指示をまとめて掲載します。画像は原寸で埋め込まれ、コメントは選択してコピーできます。
- **タイムシートに合わせる**　クリップごとに頭ボールドを8コマ、なし、任意のコマ数から選べます。PDFの本編コマ表示と尺カウンターに反映されます。
- **リンク切れを修復**　プロジェクトを開いたときに見つからない素材があれば件数を表示します。1本を再リンクすると、同じフォルダーから移動した同名の素材もまとめて再リンクできます。

**プロジェクトの互換性**　本編開始位置の個別指定には v8 以上（jp.11 以降）、参考画像の埋め込みには v7 以上（jp.10 以降）が必要です。旧版用の原本は **Ctrl+Shift+S** で別名保存して残してください。

**開発版のレビュー統合**　**F6** の記入者名をコメントと描き込みで共有します。［ファイル］→［レビュー情報を統合］で各自の `.atkproj` を選び、元の素材名とコマを基準に指示をまとめます。映像がなくても取り込めます。記入者ごとの表示・ロックやPDFの分け方は[操作ガイド](docs/USER_GUIDE_JA.html#merge)をご覧ください。新しい指示の識別情報やレイヤーを含むプロジェクトは **v9** で保存され、jp.11 以前では開けません。

Windows での再生処理を見直し、ハードウェアデコードを選べるようにしました。プレイリストに2本目の動画を追加したときの A/B 比較も修正しています。

## 使い方とビルド

- [日本語操作マニュアル（HTML）](docs/USER_GUIDE_JA.html) はダウンロードしてブラウザーでも読めます。
- [Windows でのビルド手順](docs/BUILDING.md) ・ [JP 版のビルドとポータブル版の作成](docs/JP_DISTRIBUTION.md)
- [改修内容と検証結果](docs/JA_REVIEW.md) ・ [作成したポータブル版の使い方](packaging/windows/portable-ja.txt)

## 原作とライセンス

原作は David Shepstone、JP 版の改修は stechdrive です。原作と改修分はともに [MIT ライセンス](LICENSE) です。アイコンや依存ライブラリには[それぞれのライセンス](docs/THIRD_PARTY_LICENSES.md)が適用されます。JP 版独自の不具合は、原版の窓口への報告をお控えください。

ATK Player JP is an unofficial Japanese edition maintained by stechdrive for animation review. It is based on [ATK Player 0.6.1 by David Shepstone](https://github.com/dshepstone/ATK_Player). The modified source code is available under MIT. [Releases](https://github.com/stechdrive/ATK_Player_JP/releases/latest) contains the latest unsigned Windows x64 portable build. The original project's downloads and support channels cover the original edition.

<details>
<summary>原版の説明を読む（英語） / Original project overview</summary>

以下の配布先、署名方針、サポート窓口は原版のものです。

## ATK Player

ATK Player is an open-source, frame-accurate video playback and animation review application designed for animators, students, educators, and production workflows.

**Latest release: ATK Player 0.6.1**

ATK Player is **Animation Tool Kit — Media Player**, the companion application for the Animation Tool Kit Maya tools series. Created by David Shepstone.

ATK Player is built for the way animators actually review their work: scrubbing a few seconds back and forth, stepping frame by frame, marking frames that need attention, comparing takes, and quickly sending review material back into a production workflow.

It is an **animation review tool first and a media player second**.

> **Independent project**
>
> ATK Player is inspired by the workflows of professional animation review players. It is independently developed and contains no third-party proprietary source code, assets, or branding.

---

## Download

The latest Windows release is available from:

**[Download ATK Player](https://github.com/dshepstone/ATK_Player/releases/latest)**

### Windows Installer

Download `ATK-Player-v0.6.1-Windows.zip` from the release, extract it, and run
`ATK-Player-0.6.1-Windows-x64.msi` from the extracted folder. The ZIP also holds
`INSTALL.txt`, the MSI's SHA-256 checksum and the licence notices.

The installer:

- installs ATK Player under `C:\Program Files\ATK Player`
- adds ATK Player to the Windows Start Menu
- registers ATK Player with Windows Installed Apps
- associates `.atkproj` project files with ATK Player
- includes the required Qt and FFmpeg runtime components
- includes project MIT, Qt LGPL and FFmpeg LGPL texts and third-party notices

A portable (no-install) package was last published with 0.2.0; current releases
ship the installer only.

### Windows Requirements

- **Windows 11 x64** is the currently verified release platform
- Microsoft Visual C++ 2015–2022 Redistributable (x64)

### Unsigned Build Notice

ATK Player 0.6.1 is currently distributed without a commercial Windows code-signing certificate.

Windows may therefore display an **Unknown Publisher** or Microsoft Defender SmartScreen warning when launching the installer.

SHA-256 checksum files are provided with the GitHub Release so downloaded files can be independently verified.

ATK Player is preparing to apply to SignPath Foundation for trusted Windows code signing. Approval and signed releases are still pending. See the [Code signing policy](CODE_SIGNING_POLICY.md) for maintainer roles, future release approval, and privacy information.

To install anyway: when **Windows protected your PC** appears, click **More info** → **Run anyway** (or right-click the MSI → **Properties** → tick **Unblock** first). See [packaging/windows/CODE_SIGNING.md](packaging/windows/CODE_SIGNING.md) for the plan to ship signed builds.

---

## Features

### Review Library and Class Reviews

Started on its own, ATK Player opens the **Review Library**: every review you
have made, with search, starring, archiving and thumbnails. Clips opened from
Explorer, Maya, Harmony or the local API go straight to the player.

- **New Review from Folder** (`Ctrl+Shift+N`): turn a folder of submitted
  clips into an ordered review, with optional subfolders and natural name
  order; late submissions are offered when the review is reopened
- **Rename Clips from Team List**: match clips to a class or staff list
  (Excel `.xlsx`/`.xls`, or CSV) by ID or name, then rename the shown names or
  the files themselves, with checks, undo and crash recovery
- **Playlist playback modes**: Play Through Playlist, Stop After Each Clip,
  Loop This Clip or Loop Whole Playlist
- **Clip status** (Not reviewed, In review, Needs changes, Approved) on each
  playlist card

See the **[User Guide](docs/USER_GUIDE.md)** for a walkthrough.

### Frame-Accurate Playback

ATK Player is designed around frame-accurate animation review rather than approximate media-player seeking.

- Frame-accurate video playback
- Synchronized audio playback
- Exact forward and backward frame stepping
- Direct frame-number navigation
- Frame, timecode, and frame-rate display
- Exact rational frame-rate handling
- Timeline scrubbing with a live frame-number readout above the playhead
- Review-range playback
- Looping
- Playback speed from 0.1x to 2x, shown as the frame rate played at (`<` / `>` / `K`)
- Whole-clip playback
- Quick ±10 second navigation

Internal frame indexing is zero-based where appropriate for automation and APIs, while artist-facing UI frame numbers are presented in a familiar one-based form.

### Audio Review

ATK Player includes animation-focused audio tools for timing, dialogue, and lip-sync review.

- Audible timeline scrubbing
- Reverse audio while scrubbing backward
- Optional frame-step audio
- Progressive waveform generation
- Waveform normalization for useful visual review
- Persistent volume and mute controls
- Audio synchronization after seeks and range changes

### Still Images

Single image files open anywhere a video does: Open Media, Add to Playlist,
Relink, drag and drop onto the window, projects, A/B comparison and every
export kind.

- PNG, JPEG, TIFF, BMP, TGA, WebP and OpenEXR
- Each still is held for a set number of frames at 24 fps (default 48; at least 10)
- **Preferences → Review → Still image duration** sets the hold for newly added stills
- A source keeps its hold in the project, so changing the preference never moves saved bookmarks
- File names containing digits or `%` always open exactly one file, never a sequence
- Transparent pixels are shown over black; EXR is displayed with an sRGB transfer (no colour management)

### Image Sequences

- Open any numbered frame (`shot.1001.exr`) and choose **Image Sequence** to load the whole run as one source
- Plays at the rate set in **Preferences → Review** (23.976–60 fps; default 24)
- Each sequence keeps its own rate; right-click it in the Sources panel → **Frame Rate…** to change it
- Missing frames hold the previous frame and are counted in Media Information
- Saved in projects as one path (`shot.%04d.exr`) plus its frame range

See [docs/STILL_IMAGE_SOURCES.md](docs/STILL_IMAGE_SOURCES.md) for the design.

### Flip Horizontal

**View → Flip Horizontal** (`H`) mirrors the picture in the viewer, for video and images alike, including both A/B panes and the composite modes. It is a viewing aid only: it is reset when a source opens, is not saved, and never affects exports. A **FLIPPED H** badge shows while it is on. It has a button in the bottom bar and, as **Flip Canvas**, on the drawing row.

### Timeline and Review Ranges

The timeline provides a dedicated animation-review range that controls playback, looping, waveform display, and review operations.

- Inclusive Start and End frames
- Direct numeric range input
- Timeline range handles
- Range body panning
- Fit Entire Timeline
- Frame ruler
- Exact playhead synchronization
- Looping within the selected review range

### Bookmarks and Notes

Bookmarks allow review comments to stay associated with exact frames or frame ranges.

- Point Bookmarks
- Range Bookmarks
- Bookmark names
- Review notes
- Bookmark colours
- Previous / Next Bookmark navigation
- Bookmark timeline display
- Bookmark range activation
- Optional snapping

Bookmarks and review ranges are stored with project sources.

### Projects and Playlists

ATK Player projects use the `.atkproj` format.

Projects support:

- Multiple media sources
- Ordered playlists shown as thumbnail cards
- Playlist playback modes (play through, stop after each clip, loop clip, loop playlist)
- Per-clip review status
- Drag-and-drop reordering
- Current-source tracking
- Per-source bookmarks
- Per-source review ranges
- Relative media paths where possible
- Missing-media detection
- Media relinking
- Recent Projects
- Optional reopen-last-project behavior
- Portable human-readable JSON project files

Missing media remains represented in the project instead of silently discarding review information.

### A/B Comparison

ATK Player includes synchronized A/B animation comparison using **Source A as the master playback clock**.

Comparison layouts include:

- Side-by-Side
- Stacked
- Wipe
- Blend
- Difference

Additional comparison tools include:

- Source A / Source B selection
- Independent viewer transforms
- Source B frame offset
- External Audio source
- External Audio offset
- A / B / External audio selection
- Comparison waveform mapping
- Fullscreen comparison review

Identical-rate, zero-offset A/B sources are mapped frame-for-frame without cumulative timing drift.

### Viewer Navigation

The viewer includes animation-review navigation independent of playback timing.

- Fit Viewer
- True 100% pixel view
- A zoom button in the bottom bar showing the level, with 25%, 50%, 200% and 400% presets
- Mouse-wheel zoom
- Middle-mouse pan
- Cursor-anchored zoom
- Smooth minification
- Pixel-oriented sampling above 100%
- Persistent viewer state during playback and stepping

### Fullscreen Review

Two fullscreen modes are available:

- **Full Screen Application** — `F11`
- **Video Full Screen** — `Ctrl+Shift+F`

Video Full Screen displays the active video or comparison presentation without the application interface.

Press `Esc` to leave video-only fullscreen.

---

## Export

ATK Player provides offline review export independent of viewer size, zoom, window layout, or playback state.

### Review Video

**File → Export Review…**

Exports the active inclusive review range to H.264/AAC MP4.

Export supports:

- Single-source review
- A/B comparison layouts
- Selected A/B/External soundtrack
- Offline rendering
- Progress reporting
- Cancellation
- Atomic destination replacement

### Current Frame

**Export Current Frame…**

Save the current frame as a lossless PNG (default) or a JPEG (`.jpg` or `.jpeg`). Choose the file type in the save dialog, then select the drawings and frame notes to include. JPEG quality ranges from 1 to 100 and starts at 90.

### Image Sequence

**Export Image Sequence…**

Choose the parent folder, then PNG or JPG for the inclusive review range. The new folder is named `<clip>_frames` for PNG or `<clip>_frames_jpg` for JPG. The quality setting applies to the entire JPEG sequence.

### Burn-ins

Optional review burn-ins include:

- Frame number
- Bookmark label
- Bookmark range information
- Bookmark note
- Bookmark colour accents

Clean output without burn-ins remains the default.

---

## Media Information

**View → Media Information…**

Displays information about the active media including:

- Source name
- Type (video or still image)
- Duration
- Resolution
- Frame count
- Frame rate
- Video codec
- Pixel format
- Audio codec
- Channel layout
- Sample rate

Media Information can be copied to the clipboard for troubleshooting or review notes.

---

## Local API

ATK Player includes an optional local automation API for production tools and DCC integrations.

The API:

- is **disabled by default**
- listens only on the local loopback interface
- uses protocol version 1
- uses newline-delimited JSON messages
- uses zero-based API frame indices
- supports playback and review commands
- supports project operations
- supports bookmark operations
- supports A/B comparison
- supports review export
- supports still and image-sequence export

The default port is:

`45571`

See:

**[docs/API.md](docs/API.md)**

for the protocol and command reference.

---

## Maya Integration

ATK Player includes a Python client and Autodesk Maya review integration.

The integration can send animation review media to ATK Player while maintaining explicit scene-frame mapping between Maya and ATK.

Integration files are located under:

`integrations/`

See the integration documentation and source files for setup details.

---

## Toon Boom Harmony Integration

ATK Player includes a Toon Boom Harmony review workflow.

The integration has been validated with:

**Toon Boom Harmony Premium 25**

The workflow supports:

- full-scene review
- custom frame-range review
- movie export with audio
- launch/open in ATK Player
- Harmony-to-ATK frame mapping
- ATK-to-Harmony jump-back
- replacement of previous generated preview media
- Local API connection testing

Harmony frames remain one-based while ATK's internal/API frame mapping remains zero-based relative to the exported review range.

---

## High-Value Default Shortcuts

| Action | Shortcut |
|---|---|
| Review Library | `Ctrl+Shift+H` |
| New Review from Folder | `Ctrl+Shift+N` |
| Play / Pause | `Space` |
| Loop | `L` |
| Slower / Faster / Normal Speed | `<` / `>` / `K` |
| Hold Drawings | `Shift+H` |
| Draw on Frame | `D` |
| Notes Panel | `F6` |
| Previous Frame | `Left` |
| Next Frame | `Right` |
| Add Point Bookmark | `B` |
| Previous Bookmark | `Alt+Left` |
| Next Bookmark | `Alt+Right` |
| Fit Entire Timeline | `F` |
| Fit Viewer | `Ctrl+0` |
| Viewer 100% | `Ctrl+1` |
| Full Screen Application | `F11` |
| Video Full Screen | `Ctrl+Shift+F` |
| Stop | `Esc` |

The Bookmarks panel starts closed so the viewer gets the full width; open it with `F5` or **View → Bookmarks Panel**. Range Bookmark creation is explicit in the Bookmarks panel. `Shift+B` is unassigned by default.

Shortcuts can be customized under:

**Edit → Preferences → Shortcuts**

---

## Current Release Status

### ATK Player 0.6.1

**Drawing keeps up with the pen.** On displays scaled above 100%, such as 4K
pen displays, ink now shows across the whole picture while you draw, and large
brushes no longer fall behind. See
[docs/RELEASE_NOTES_0.6.1.md](docs/RELEASE_NOTES_0.6.1.md).

### ATK Player 0.6.0

**Arrange Playlist** with categories, group headings and a one-category
filter; **[ In** / **Out ]** marks with an On/Off switch; **Cinema mode** for a
wider picture without full screen; export choices remembered per review; the
frame number always on the playhead; and smoother scrubbing over drawings. See
[docs/RELEASE_NOTES_0.6.0.md](docs/RELEASE_NOTES_0.6.0.md).

### ATK Player 0.5.9

**Bigger play controls** with `Space` playing from anywhere in the player,
**Save** and **Save As** buttons in the top row, and a **save location you set
once per review** in the Export window. The Review Library fits the window
with long folder paths shortened. See
[docs/RELEASE_NOTES_0.5.9.md](docs/RELEASE_NOTES_0.5.9.md).

### ATK Player 0.5.8

**Move several frames' notes at once**: Shift+drag across the timeline to
select a group of note and drawing markers (shown in blue), then drag the
group along the timeline. The current frame is now a large yellow number, and
**Open Folder** opens the playing clip's folder with the clip selected. See
[docs/RELEASE_NOTES_0.5.8.md](docs/RELEASE_NOTES_0.5.8.md).

### ATK Player 0.5.7

The new **ATK application icon**, sharp at every size, on the window, taskbar,
Start Menu, installer and project files. See
[docs/RELEASE_NOTES_0.5.7.md](docs/RELEASE_NOTES_0.5.7.md).

### ATK Player 0.5.6

**Export Notes PDFs for Playlist** saves a Notes PDF for each chosen clip into
one folder. See [docs/RELEASE_NOTES_0.5.6.md](docs/RELEASE_NOTES_0.5.6.md).

### ATK Player 0.5.5

Status bar messages now show, so Save and Save As confirm in the status bar,
and the Review Library's **Add Existing…** button lists projects you already
have. See [docs/RELEASE_NOTES_0.5.5.md](docs/RELEASE_NOTES_0.5.5.md).

### ATK Player 0.5.4

Fixes ATK Player failing to start, with no window, after it was closed
maximized, and confirms in the status bar when a project is saved. See
[docs/RELEASE_NOTES_0.5.4.md](docs/RELEASE_NOTES_0.5.4.md).

### ATK Player 0.5.3

Hold drawings until the next drawing, a playback speed control, a zoom button,
Flip Canvas on the drawing row, a numbered playlist, and a Drag Markers switch
for moving notes and drawings along the timeline. See
[docs/RELEASE_NOTES_0.5.3.md](docs/RELEASE_NOTES_0.5.3.md).

### ATK Player 0.5.2

Copy, cut and paste drawings and notes between frames, and drag a frame's
notes and drawings along the timeline to another frame. See
[docs/RELEASE_NOTES_0.5.2.md](docs/RELEASE_NOTES_0.5.2.md).

### ATK Player 0.5.1

Free transform for drawings: select a drawing to resize, rotate or reshape it
with handles, as in Photoshop. See
[docs/RELEASE_NOTES_0.5.1.md](docs/RELEASE_NOTES_0.5.1.md).

### ATK Player 0.5.0

Reviewing a whole class or team: the Review Library, reviews made from a
folder, renaming clips from a class or team list, playlist playback modes, clip
status and a refreshed interface. See
[docs/RELEASE_NOTES_0.5.0.md](docs/RELEASE_NOTES_0.5.0.md) and the
[User Guide](docs/USER_GUIDE.md).

### ATK Player 0.4.1

A drawing performance update: drawing stays quick however many strokes are on the frame, and imported Photoshop brushes redraw much faster. See [docs/RELEASE_NOTES_0.4.1.md](docs/RELEASE_NOTES_0.4.1.md).

### ATK Player 0.4.0

Drawing and review notes: draw on frames with pressure-sensitive pencils, pens, brushes and imported Photoshop brushes, type text, write frame notes in a SyncSketch-style side panel, use tracing paper and onion-skin ghosts, and export the review as an annotated MP4 or a Review Notes PDF. See [docs/RELEASE_NOTES_0.4.0.md](docs/RELEASE_NOTES_0.4.0.md).

### ATK Player 0.3.0

Still images, image sequences and Flip Horizontal: open PNG, JPEG, TIFF, BMP, TGA, WebP and EXR files or whole numbered render sequences at a chosen frame rate, and mirror the viewer for any source. See [docs/RELEASE_NOTES_0.3.0.md](docs/RELEASE_NOTES_0.3.0.md).

### ATK Player 0.2.1

A polish release: a first-run welcome screen, a live frame number above the playhead while scrubbing, save prompts only when there is review work to keep, and the Bookmarks panel closed by default. See [docs/RELEASE_NOTES_0.2.1.md](docs/RELEASE_NOTES_0.2.1.md).

### ATK Player 0.2.0

The first public Windows release includes milestones M0 through M6:

- **M0** — Application framework
- **M1** — FFmpeg video/audio playback
- **M2** — Animation review tools
- **M3** — Projects and playlists
- **M4** — A/B comparison
- **M5** — Export and external API
- **M6** — Windows MSI packaging

The Windows MSI installer and portable distribution have completed release validation.

Future platform milestones:

- **M7** — macOS
- **M8** — Linux

See:

**[docs/ROADMAP.md](docs/ROADMAP.md)**

for the development roadmap.

---

## Platform Support

| Platform | Status |
|---|---|
| Windows 11 x64 | **Supported and currently verified** |
| Windows 10 x64 | Not currently part of the verified release matrix |
| macOS | Planned — M7 |
| Linux | Planned — M8 |

The source architecture is designed for multiple platforms, but the current public binary release is for Windows x64.

Operating-system-specific implementation code is isolated under:

`src/platform/<os>/`

---

## Building from Source

Full build instructions are available in:

**[docs/BUILDING.md](docs/BUILDING.md)**

### Windows Development Requirements

Current development configuration uses:

- Windows 11
- Visual Studio 2022
- MSVC x64
- CMake
- Ninja
- Qt 6.9.3
- vcpkg
- FFmpeg 9.0.1

ATK Player uses C++20.

### Qt

Set the Qt installation through `QT_ROOT` or the project's supported local configuration.

Example:

```powershell
setx QT_ROOT "C:\Qt\6.9.3\msvc2022_64"
```

Do not commit developer-specific Qt paths to the repository.

### Configure

From a Visual Studio 2022 developer environment:

```powershell
cmake --preset windows-debug
```

### Build

```powershell
cmake --build --preset windows-debug
```

### Test

```powershell
ctest --test-dir build/windows-debug --output-on-failure
```

### Release Build

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
ctest --test-dir build/windows-release --output-on-failure
```

See `docs/BUILDING.md` for the complete dependency and packaging workflow.

---

## Windows Packaging

Windows packaging is located under:

`packaging/windows/`

The release pipeline uses:

- CMake install staging
- Qt deployment tooling
- dynamically linked Qt runtime libraries
- dynamically linked FFmpeg runtime libraries
- WiX Toolset v4
- per-machine MSI installation
- SHA-256 release checksums

The installed application location is:

```text
C:\Program Files\ATK Player
```

The installer creates a Start Menu shortcut and registers `.atkproj` files with ATK Player.

It does **not** take over general media associations such as `.mp4`, `.mov`, `.mkv`, or `.avi`.

See:

**[packaging/windows/README.md](packaging/windows/README.md)**

for packaging details.

---

## Repository Layout

```text
.github/workflows/  GitHub Actions build and release validation
.vscode/            VS Code development configuration

assets/icons/       Application and UI icons

cmake/              CMake helper modules

src/core/           Versioning, logging and shared core infrastructure
src/app/            Application startup and executable
src/ui/             Main window, viewer, timeline and controls
src/media/          Media metadata, FFmpeg decoding and frame/audio data
src/playback/       Playback controller, clock and comparison state
src/timeline/       Timeline, bookmarks, ranges and timecode
src/project/        .atkproj project model and serialization
src/export/         Offline video, still and image-sequence export
src/api/            Local external-control API
src/platform/       Windows / macOS / Linux platform implementations

integrations/       Python, Maya and Toon Boom Harmony integrations

tests/              Automated test suites
docs/               Architecture, build, API, roadmap and licence documentation
packaging/          Windows installer and distribution tooling
```

Read:

**[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)**

before making structural changes. It documents layer boundaries, threading, ownership, decoder behavior, and timing architecture.

---

## Documentation

| Document | Contents |
|---|---|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Architecture, layer boundaries, ownership and threading |
| [docs/BUILDING.md](docs/BUILDING.md) | Build prerequisites, presets and development setup |
| [docs/ROADMAP.md](docs/ROADMAP.md) | Development milestones |
| [docs/API.md](docs/API.md) | Local API protocol and commands |
| [docs/STILL_IMAGE_SOURCES.md](docs/STILL_IMAGE_SOURCES.md) | Still-image sources design and image-sequence plan |
| [docs/THIRD_PARTY_LICENSES.md](docs/THIRD_PARTY_LICENSES.md) | Third-party dependency and distribution information |
| [packaging/windows/README.md](packaging/windows/README.md) | Windows installer and packaging workflow |

---

## Architecture Principles

ATK Player follows several important architectural rules.

### Frame Accuracy

Frame identity is based on actual presentation timestamps and rational frame-rate mapping rather than approximate floating-point frame durations.

### Decoder Ownership

FFmpeg decoder contexts are owned by dedicated decoder workers and do not run on the GUI thread.

### Bounded Memory

Decoded-frame caches and playback queues are explicitly bounded.

### Generation Safety

Source changes and seek operations use generation identifiers so stale asynchronous decoder results cannot replace newer state.

### A/B Synchronization

Source A is the sole comparison playback clock.

Source B follows Source A through deterministic timestamp/frame mapping rather than maintaining an independent playback clock.

### Project Portability

`.atkproj` files are human-readable JSON and prefer relative media paths where possible.

### Local Automation

The Local API is intentionally loopback-only and disabled by default.

---

## Open Source and Third-Party Software

ATK Player is open-source software released under the **MIT License**.

See:

**[LICENSE](LICENSE)**

The Windows distribution also uses open-source third-party runtime components.

Major components include:

### Qt 6.9.3

- GNU Lesser General Public License v3
- dynamically linked
- runtime libraries remain separate from ATK Player

### FFmpeg 9.0.1

- GNU Lesser General Public License v2.1 or later as built for ATK Player
- dynamically linked
- supplied through the project's pinned vcpkg configuration
- optional GPL/nonfree features are not enabled in the distributed build
- x264, x265, and fdk-aac are not enabled

Project and major dependency licence texts and third-party notices are included with the Windows binary distributions. The prepared packaging path also bundles matching dependency source. The [SignPath readiness audit](docs/SIGNPATH_READINESS_AUDIT.md) documents that coverage and remaining asset, account and release-provenance checks; existing releases have not been repackaged.

See:

**[docs/THIRD_PARTY_LICENSES.md](docs/THIRD_PARTY_LICENSES.md)**

and:

**[packaging/windows/THIRD_PARTY_NOTICES.txt](packaging/windows/THIRD_PARTY_NOTICES.txt)**

for more information.

---

## Security

ATK Player's Local API is disabled by default and binds only to the local loopback interface when enabled.

Security issues should not be disclosed through a public issue.

See:

**[SECURITY.md](SECURITY.md)**

for vulnerability-reporting information.

---

## Issues and Feedback

Bug reports, workflow feedback, and feature requests are welcome through GitHub Issues.

When reporting a playback or media problem, useful information includes:

- ATK Player version
- Windows version
- media container
- video codec
- frame rate
- resolution
- audio codec
- whether the issue occurs during playback, stepping, scrubbing, comparison, or export

The **Media Information** window can provide much of this information.

---

## Contributing

Contributions and well-scoped pull requests are welcome.

Before making architectural changes, please review:

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- [docs/BUILDING.md](docs/BUILDING.md)
- [AGENTS.md](AGENTS.md)

Changes should preserve ATK Player's core requirements around:

- frame accuracy
- deterministic playback
- bounded memory
- decoder-thread ownership
- source-generation safety
- Source A comparison clock authority
- portable build configuration

---

## Licence

Copyright © 2026 David Shepstone.

ATK Player is released under the **MIT License**.

See [LICENSE](LICENSE) for the full licence text.

</details>
