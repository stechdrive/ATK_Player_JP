# ATK Player JP

ATK Player JP は、アニメーション制作のための映像チェックプレイヤーです。

**開発・配布　stechdrive**<br>
David Shepstone 氏の [ATK Player](https://github.com/dshepstone/ATK_Player) をもとに開発しています。

**[Windows 11 版をダウンロード（64 ビット・ポータブル ZIP）](https://github.com/stechdrive/ATK_Player_JP/releases/latest/download/ATK-Player-JP-Windows-x64.zip)**　｜　[起動方法](#起動方法)　｜　[リリースノート](https://github.com/stechdrive/ATK_Player_JP/releases/latest)

## 主な機能

### コマ送り・コマ戻しと音声スクラブ

タイムラインをドラッグしてセリフや効果音の入りを探し、左右の矢印キーで絵と音のタイミングを1コマずつ確認できます。初期設定では、コマ送りでもコマ戻しでも、移動先の1コマ分の音が鳴ります。

### 音付きでバラチェック

撮影から届いたカットに音が入っていなくても、編集で使った区間のセリフや効果音を聞きながらチェックできます。

1. プレイヤー上部の **［編集］→［編集音声チェックの設定…］** を開き、［EDLを選択…］で映像 EDL を選びます。V1、V2 などがある場合はまとめて選びます。
2. ［音源］で同じ編集版の AAF 内蔵 MIX か WAVE を選びます。SE や台詞が別々の WAVE なら、聴きたいファイルに切り替えられます。一覧にない場合は［音源を選択…］で指定します。
3. ［編集fps］と［音声の開始TC］を確認し、［スレート（コマ）］に本編より前のコマ数を入れます。最初から本編なら 0 です。［編集尺だけを再生する］をオンにして **［チェック開始］** を押します。
4. **［ファイル］→［プレイリストにメディアを追加…］** でカットの動画を追加します。見たいカットを選んで `Enter` で開き、カット番号と緑の使用範囲を確認して `Space` で再生します。

クリップを開いた状態で映像 EDL と音源を一緒にドロップしても設定画面が開きます。EDL だけなら尺マーカーの作成に進みます。手を離す前にウィンドウ上部で行き先を確認できます。元の音に戻すには［編集］→［編集音声チェック］をオフにします。

修正前後の口パクを比べるときは、両テイクを追加して **［表示］→［A/B比較］** を選びます。「A/B同期」が出たら、同じ音で両方の絵を見比べられます。詳しい手順は **F1 →「音付きでバラチェックする」** をご覧ください。

### 通しチェックとロールの差し替え

**［編集］→［通しチェックの設定…］** で映像 EDL を開くと、カットを編集順に確認できます。未着のカットには、指定した通し映像の該当場面が映ります。通し映像がなくても、カット番号と尺でつながりを確認できます。

新しいロールのフォルダーを **［通しのテイクを更新］** にドロップすると、ファイル名からカットとテイクを照合します。上下キーでカットを移動し、気になる箇所は **［バラチェック］** で描き込みやメモを付け、**［通しチェックに戻る］** で元の位置から続けられます。採用したテイクはプロジェクト（`.atkproj`）に保存できます。

### 素材本来のピクセルを確認できる拡大表示

マウスホイールで動画や静止画、連番画像を拡大・縮小できます。線や塗りをピクセル単位で確認するには、`Ctrl+1` で等倍にするか、下段の倍率メニューで 200% や 400% を選びます。いずれも隣のピクセルと色を混ぜずに表示します。

125% など、整数倍以外の倍率で拡大すると、元のピクセルの境界をまたぐ部分だけを補間します。全画面表示でも手動の拡大でも、細い線や文字の太さのむらを抑えます。縮小時は滑らかに表示します。

### カットごとの尺表示

プレイリストで素材を右クリックし、［本編開始位置］→［スレート8コマ］を選ぶと、素材の9コマ目から本編を001と数えます。編集済みの映像では、各カットの先頭で［表示］→［尺マーカーを追加］を選びます。

カットの頭を3コマ詰めた場合は、編集後の最初の絵で［表示］→［このフレームをNコマ目にする…］を選び、1始まりなら「4」を入力します。同じ編集版の映像と EDL があれば、［編集］→［EDLから尺マーカーを作成…］でまとめて区切れます。

### 画面への描き込みとメモ

［編集］→［コマに描き込む］で線や矢印を描けます。［表示］→［メモパネル］で指示を入力し、［追加］を押すと今のコマに残せます。一覧からメモを選ぶと、そのコマに移動します。

### 修正指示の PDF 出力

1カットなら［ファイル］→［メモをPDFに書き出す…］、複数なら［ファイル］→［メモをPDFに一括書き出し…］を選びます。メモの PDF はイン点・アウト点の外も含めた全尺が対象です。［出力形式］で［一覧PDF（プレイリスト順に詰めて配置）］を選ぶと、複数カットの指示を1つの PDF にまとめられます。

画像は元の解像度を保ちます。容量を抑えて送るときは標準の JPEG、描き込みの細い線や色をそのまま渡すときは可逆圧縮を選べます。

リテイク表に転記する場合は、指示を1カット1行にまとめてコピーできます。

### A/B 比較

修正前後の映像を並べて、同時に再生したり、1コマずつ見比べたりできます。ワイプ、ブレンド、差分表示も選べます。

## 起動方法

1. ダウンロードした ZIP を右クリックし、**［すべて展開］→［展開］** を選びます。
2. 展開したフォルダー内の **`ATKPlayer.exe`** をダブルクリックします。
3. 「ATK Player JP へようこそ」が出たら **［使い始める］** を押します。

インストールや管理者権限は不要です。起動後は **［ヘルプ］→［操作マニュアル］**（`F1`）で目的別の手順を開けます。`Ctrl+F` で操作名や症状を検索し、`Alt+←` で元の場所に戻れます。

### 「Windows によって PC が保護されました」と表示されたら

JP 版にはデジタル署名がないため、初回起動時に [Microsoft Defender SmartScreen](https://learn.microsoft.com/ja-jp/windows/apps/package-and-deploy/smartscreen-reputation) の警告が出ることがあります。

**［詳細情報］** を開き、アプリ名が `ATKPlayer.exe` であることを確認して **［実行］** を選びます。発行元は「不明な発行元」と表示されることがあります。

## 使い方

動画ファイルをプレイヤーのウィンドウにドラッグ＆ドロップします。映像の上で **マウスの中ボタン（ホイール）** をクリックすると再生し、もう一度クリックすると一時停止します。`Space` キーでも切り替えられます。描き込み中の中ボタンは表示位置の移動専用です。

映像の上でホイールを回すと拡大・縮小、**`Shift` を押しながら回すと音量を5%ずつ調整**できます。全画面表示やA/B比較でも使えます。

複数のカットを順番に確認するときは、**［ファイル］→［フォルダーからレビューを作成…］** で素材のフォルダーを指定します。**［再生］→［クリップごとに停止］** を選ぶと、各カットの最後で再生が止まります。

| 操作 | 初期設定のキー |
| --- | --- |
| メディアを開く | `Ctrl + O` |
| 再生・一時停止 | `Space` |
| 1コマ戻す・進める | `←` / `→` |
| 5コマ戻す・進める | `Shift + ←` / `Shift + →` |
| 尺カウンターの表示・非表示 | `F7` |
| カットの先頭に尺マーカーを付ける | `F` |
| タイムシートに合わせてコマ番号を指定する | `Shift + F` |
| 描き込みのオン・オフ | `D` |
| メモパネルの表示・非表示 | `F6` |
| プロジェクトを保存する | `Ctrl + S` |

- [日本語操作マニュアル（HTML）](docs/USER_GUIDE_JA.html) はダウンロードしてブラウザーでも読めます。
- [ポータブル版の使い方](packaging/windows/portable-ja.txt)

## アップデート

新しい版があると、メニューバーにお知らせが表示されます。お知らせをクリックすると、現在の版と最新版を確認できます。更新するには[配布ページから最新版をダウンロード](https://github.com/stechdrive/ATK_Player_JP/releases/latest)してください。

- **自動確認**　初期設定ではオンです。初回と、前回の確認から7日以上たって最初に起動したときにGitHubの公開情報を確認します。
- **通知を止める**　［編集］→［環境設定…］→［一般］で［起動時にGitHubで新しい版を確認する（7日ごと）］のチェックを外し、［OK］を押します。
- **今すぐ確認する**　［ヘルプ］→［GitHubでアップデートを確認…］を選びます。

## ライセンス

ATK Player JP と、開発のもとになった [ATK Player 0.6.1](https://github.com/dshepstone/ATK_Player/commit/3e99f1072cdc6fad69e95a229f3fb3d9f01f89af) はともに [MIT ライセンス](LICENSE) です。アイコンや依存ライブラリには[それぞれのライセンス](docs/THIRD_PARTY_LICENSES.md)が適用されます。

ATK Player JP is a video player for animation review, developed and distributed by stechdrive. It is based on [ATK Player by David Shepstone](https://github.com/dshepstone/ATK_Player).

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
`INSTALL.txt` and the licence notices.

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

Set **In** (`I`) and **Out** (`O`) next to the loop button to play or export a section, including both endpoints. Click **Range** to play the full clip. Click **Full** to restore the marks, or right-click a button and choose **Clear In/Out Points** to remove them.

Roll the wheel over the timeline to zoom. When zoomed in, drag the scroll bar below the ruler to move along the clip. Double-click the scroll bar to fit the timeline. Zooming and scrolling leave the playback, loop and export bounds unchanged.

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
| Set In / Out | `I` / `O` |
| Toggle In/Out Points | `\` |
| Timeline Zoom In / Out | `=` / `-` |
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
| [docs/ROADMAP.md](docs/ROADMAP.md) | Development milestones |
| [docs/API.md](docs/API.md) | Local API protocol and commands |
| [docs/STILL_IMAGE_SOURCES.md](docs/STILL_IMAGE_SOURCES.md) | Still-image sources design and image-sequence plan |
| [docs/THIRD_PARTY_LICENSES.md](docs/THIRD_PARTY_LICENSES.md) | Third-party dependency and distribution information |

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
