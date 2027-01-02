# ATK Player JP の社内利用と配布

対象は stechdrive が開発・配布する Windows x64 版の ATK Player JP。ATK Player 0.6.1（`3e99f10`）をもとにしている。このページは利用と配布の手順を説明するもので、法的判断や配布承認を示すものではない。

## ポータブル版を使う

Windows 11 x64 用の **ATK Player JP** は [最新の Release](https://github.com/stechdrive/ATK_Player_JP/releases/latest) から `ATK-Player-JP-Windows-x64.zip` を入手する。[起動手順と SmartScreen の案内](../README.md)は README に掲載している。ビルドしたアプリや ZIP は Git 管理外。

1. 書き込みができる場所に ZIP 全体を展開し、フォルダー直下の `ATKPlayer.exe` を起動する。通常の Windows アカウントで使える。インストーラー、レジストリへのファイル関連付け、環境変数の設定は不要。
2. EXE と並ぶ `portable.flag` が設定の保存先を切り替える。設定は `data/ATKPlayer.ini`、レビュー一覧は `data/reviews.json` に記録する。ブラシとサムネイルも `data` 内に保存する。書き込みできないときは起動時に案内を表示して終了する。通常版と従来の試用版の設定は引き継がない。
3. 動画やプロジェクトを持ち出す場合は、プレイヤーの下に作業用フォルダーを作り、そこにプロジェクトを保存する。素材はプロジェクトと同じフォルダーか、その下にまとめる。例として `作業/チェック.atkproj` から `作業/素材/確認.mov` を参照する構成なら、フォルダーごと移動しても使える。外部のパスはそのまま保持し、自動コピーは行わない。
4. 本人が更新するときは新しい版を別フォルダーに展開する。終了後に旧版の `data` と必要な作品フォルダーだけを移す。新旧の DLL を混ぜない。別の人には **未使用の ZIP** を渡す。使用済みのフォルダーには履歴やサムネイルが残る。

通常版の設定を使うローカル用のビルドには `portable.flag` を置かない。

プロジェクトの保存形式は使った機能によって決まる。尺マーカーには v5、EDL由来の情報や尺の非表示区間には v6、参考画像には v7、本編開始位置の個別指定には v8 以上が必要。新しい指示や記入者レイヤーを保存すると v9 になり、jp.11 以前では開けない。旧版と併用するときは **Ctrl+Shift+S** で別名保存して原本を残す。

初回の「ようこそ」から、またはプレイヤーで **F1** を押すと [日本語操作マニュアル](USER_GUIDE_JA.html) が別ウィンドウで開く。プレイヤーを起動せずに読むときは、EXE と同じ場所の `操作マニュアル.html` をブラウザーで開く。

プレイヤー本体は未署名。Windows や社内の実行制限に従う。保存場所の切り替えはこのアプリの設定が対象で、Windows の最近使ったファイルやシステムの一時記録までは制御しない。

## 利用範囲

| 使い方 | 実務上の扱い |
| --- | --- |
| 自分の PC で改修・試用 | 公開、GitHub の Fork、改修内容の本家への送付は不要。 |
| 同じ法人が自社の環境で従業員向けに複製 | FSF の解釈では組織内部の複製。受け取ったときのライセンスと文書は保管する。 |
| 個人として作ったものを会社へ渡す、他社や外注先に渡す | 別の主体への提供として下記の配布条件を満たす形で準備する。同じ制作チームや共有ドライブに所属していても判断は変わり得る。 |

組織内部に関する根拠は [GNU ライセンス FAQ の InternalDistribution](https://www.gnu.org/licenses/gpl-faq.html#InternalDistribution)（[確認した保存版](https://archive.ph/oD2Yw)）。個人の開発か職務上の開発か、雇用・委託契約、法人関係によって判断が変わる。会社に渡す前に改修分の権利帰属と社内のソフトウェア利用規程も確認する。

## 著作権と表示

原作の [ATK Player](https://github.com/dshepstone/ATK_Player) と JP 改修分を同じ [MIT ライセンス](../LICENSE) で扱う。原作の権利表示と許諾文・免責文を維持し、改修分の名義を追記した。利用、変更、再配布、販売が可能で、ソース公開義務はない。[MIT 原文](https://opensource.org/license/mit)

```text
Copyright (c) 2026 David Shepstone
Copyright (c) 2026 stechdrive (ATK Player JP modifications)
```

「ヘルプ → ATK Player JP について」から、オフラインで両方の表示と各ライセンスの全文を読める。ようこそ画面の「ライセンス」も同じ画面を開く。元のサイトは同梱文書の原作出典として記載した。本家のサポート窓口には誘導しない。公開を検討するときは本家の公式版に見えない説明にし、名称・ロゴの使用条件も別途確認する。

## ポータブル版の実行環境

| 部品 | 今回の構成 |
| --- | --- |
| [Qt 6.12.1](https://www.qt.io/blog/qt-6.12.1-released) | 6.9.3 から更新。Core、Gui、Widgets、Multimedia、Network、Svg とプラグイン12本。動的リンク。標準ボタンの日本語訳と Windows 起動コードは [BSD-3-Clause](../packaging/windows/licenses/Qt-BSD-3-Clause.txt)。 |
| [FFmpeg 9.1](https://ffmpeg.org/download.html) | 9.0.1 から更新。vcpkg ポート第3版の avcodec-63、avformat-63、avutil-61、swresample-7、swscale-10 を動的リンク。GPL、nonfree、x264、x265、fdk-aac は無効。FFmpeg のネットワーク機能も無効。プレイヤーのローカル連携 API は別の機能で、初期値はオフ。 |
| [zlib 1.4](https://www.zlib.net/) | FFmpeg が読み込む `libz.dll`。旧版は 1.3.2 の `z.dll`。Qt 側も内蔵 zlib 1.4、libpng 1.6.59、libjpeg-turbo 3.2.1 のキットに更新。 |
| [Microsoft Visual C++ ランタイム](https://learn.microsoft.com/en-us/cpp/windows/choosing-a-deployment-method) | VS の x64 [再頒布用ファイル](https://learn.microsoft.com/en-us/visualstudio/releases/2026/redistribution) から 14.51.36247.0 の5本を EXE の横に同梱。アプリ側で更新する。 |
| アイコン | 原作のロゴと Lucide 0.460.0 の既存アイコンを使用。[ISC 表記](../assets/icons/lucide/LICENSE) を同梱。 |

メモのPDFでは、Qtキットに含まれる libjpeg-turbo をプレイヤーに静的リンクしてJPEG画像を作成する。著作権表示とライセンスは配布物の `licenses/dependencies/Qt-qtbase-NOTICES.txt` に含まれる。

映像処理は vcpkg でビルドした FFmpeg のみを使う。Qt Multimedia は Windows 用の `windowsmediaplugin.dll` を含む。Qt キット側の別の FFmpeg、`ffmpegmediaplugin.dll`、`ffmpeg.exe`、`ffprobe.exe`、テストプログラムは同梱しない。更新後も、出所を確認した素材・プロジェクトを使う。

## 配布時に渡すもの

1. EXE、DLL、`plugins`、`licenses`、`qt.conf`、`portable.flag` を含むフォルダー全体。著作権・許諾・免責の全文、Qt・FFmpeg の LGPL、LGPL v3 が参照する GPL v3、BSD、ISC、zlib の表記も維持する。
2. `licenses/dependencies` に対応するソース一式、パッチ、ビルド設定、著作権表記、部品表とハッシュ一覧を用意する。受取人が確実に利用できるよう本体と一緒に渡す。最新版のダウンロード URL だけで済ませない。[Qt の LGPL 条件](https://www.qt.io/development/open-source-lgpl-obligations) と [FFmpeg の配布チェックリスト](https://ffmpeg.org/legal.html) を参照。
3. 利用者が互換 DLL を入れ替えて動かせる構成を保つ。LGPL ライブラリの変更をデバッグするためのリバースエンジニアリングを社内規則・配布条件で一律に禁じない。個人の改修コードを公開 GitHub に置く必要はない。
4. 同梱した Microsoft Visual C++ ランタイムも更新時に見直す。開発環境がない別の PC での起動、動画・静止画・音声、書き出しは別途確認する。社外提供や商品化を検討する際は H.264・AAC 等の特許条件、署名や社内の審査を確認する。[FFmpeg の特許に関する説明](https://ffmpeg.org/legal.html)
5. 公開 ZIP には検証用の動画を含めない。制作素材、ビルドマシンの絶対パス、個人情報が混入していないことを確認する。FFmpeg のビルド設定にはローカルパスが含まれる。配布用の作成時は個人情報を含まないビルド場所を選ぶ。

## 配布物の再作成

- Qt の DLL とプラグイン、Microsoft のランタイムは、配布元のファイルと署名を照合する。
- FFmpeg の構成、ライセンス、ハッシュ、パッチ適用済みのソースと vcpkg ポートをビルド入力と照合する。プレイヤー本体のソースと WiX をポータブル用資料に含めない。
- アプリ本体と DLL の依存関係を確認する。
- 更新時には [Qt キット](../packaging/windows/prepare-qt.ps1)、[vcpkg の基準コミット](../vcpkg.json)、[ソースの版・ハッシュ](../packaging/windows/dependency-sources.json)、[対応資料の準備](../packaging/windows/prepare-dependency-materials.py)、[実行ファイルの配置](../packaging/windows/make-portable.ps1) と各通知を同時に見直す。

### 新しいビルドを作る

[開発環境の準備](BUILDING.md) に従い、`QT_ROOT` と `VCPKG_ROOT` を設定する。Windows x64 の Developer PowerShell 7.2 以降で、リポジトリのルートから実行する。以下は初回用の例。既存のビルド環境を再利用する場合は、専用のビルド先・依存ライブラリの保存先に読み替える。

```powershell
$env:ATK_VCPKG_INSTALLED_DIR = "$PWD/build/portable-deps"
cmake --preset windows-debug "-DATK_VERSION_SUFFIX=jp.9"
cmake --build --preset windows-debug
ctest --preset windows-debug --output-on-failure
python -B -m unittest discover -s packaging/windows/tests
python -X utf8 packaging/windows/prepare-dependency-materials.py --runtime-only `
    --qt-root "$env:QT_ROOT" --ffmpeg-runtime "$env:ATK_VCPKG_INSTALLED_DIR/x64-windows/bin" `
    --cache build/portable-cache --output build/portable-materials
cmake --preset windows-release "-DATK_VERSION_SUFFIX=jp.9" `
    "-DATK_DEPENDENCY_MATERIALS_DIR=$PWD/build/portable-materials"
cmake --build --preset windows-release
ctest --preset windows-release --output-on-failure
./packaging/windows/make-portable.ps1 -BuildDirectory build/windows-release `
    -Destination build/ATK-Player-JP-Portable-new
```

各コマンドが成功してから次に進む。準備用スクリプトは `--output` で指定した専用フォルダーを再生成する。そこに私物や作品を入れない。作成先は毎回新しい名前を使う。必要なら `-RuntimeDirectory` に同じ MSVC ツールセットの `x64/Microsoft.VC*.CRT` ディレクトリを指定する。確認用動画を付ける場合だけ `-SamplePath` にテスト用 MOV を1つ指定する。インストール登録、関連付け、公開は行わない。

## JP 版を GitHub Releases で公開する

[公開先](https://github.com/stechdrive/ATK_Player_JP/releases/latest)には検証済みの最新版だけを残す。公開するのは Windows x64 の ZIP と照合用ファイルの2点。GitHub がタグから作る `Source code` は別途表示される。本家の MSI 配布ワークフローはこのリポジトリでは実行しない。

### 公開専用のビルド

1. 公開先の履歴、今回の差分と作成者のメールアドレスを確認する。リポジトリ直下の `AGENTS.md` は本家由来の開発規約。端末ごとの設定、使った後のアプリ、制作素材、ビルド成果物を Git に入れない。
2. FFmpeg と zlib にはビルドパスが残る。個人名や作業場所を含まない専用の作業領域で、固定バージョンの vcpkg を `R:\vcpkg`、依存先を `R:\deps` としてビルドする。このドライブ名は公開ビルド時の仮の名前で、利用者の PC には不要。過去のバイナリを流用しないように、依存ライブラリのビルド時は `$env:VCPKG_BINARY_SOURCES = 'clear'` を使う。既存のドライブや環境を上書きしない。
3. 上の手順で Debug と Release を構成し、両方で全テストを実行する。依存ソースは必ず公開用の DLL に合わせて生成する。依存ライブラリ更新時は、公式キット・署名・ソース・ライセンス・個人情報の有無を確認し、[照合リスト](../packaging/windows/portable-vendor.sha256)とスクリプトの対象ファイルを見直す。署名済みの公式ファイルに記録されたベンダーのパスは変更しない。
4. 公開専用の空の出力先を使う。次は `0.6.1-jp.9` の例で、更新時はバージョンとビルド先を合わせる。

```powershell
$tag = '0.6.1-jp.9'
$dir = "build/releases/$tag"
$zip = "$dir/ATK-Player-JP-Windows-x64.zip"
./packaging/windows/make-portable.ps1 -BuildDirectory build/windows-release `
    -Destination "$dir/ATK-Player-JP-$tag-Windows-x64" -PublicRelease
python -B -X utf8 packaging/windows/publish_portable.py $tag $zip
```

`-PublicRelease` はローカルの動画を受け付けない。ZIP には版ごとに名前の違うフォルダーが1つ入る。ファイル名とハッシュ、空の `data`、アプリの版、ローカルで作ったバイナリやビルド記録のパス、FFmpeg の構成を照合する。検査でエラーになった ZIP は配布しない。展開と起動の確認にはコピーを使う。

### 公開と旧版の整理

GitHub CLI が使える環境で、確認した内容を作業ブランチにコミットし、JP リポジトリへ push する。作業ツリーがクリーンで、GitHub 側のブランチ先頭と手元のコミットが一致していることを確認する。次のコマンドだけが公開と旧版の削除を行う。

```powershell
python -B -X utf8 packaging/windows/publish_portable.py $tag $zip --publish
```

- リリース本文にはバージョンと日本時間のリリース日、ダウンロード先、注意事項、照合値、ライセンスを載せる。機能ごとの告知は載せない。日をまたいで同じ下書きや公開処理を再開するときは `--release-date YYYY-MM-DD` で当初の日付を指定する。
- 下書きに2ファイルを添付し、GitHub 側の SHA-256 と説明文を照合する。タグは `v` を付けず、ビルドしたコミットに作成する。
- 最新版として公開した後、ログイン不要のダウンロード URL から2ファイルを取得し、手元のファイルと照合する。失敗した場合は旧版を残す。公開処理の途中で止まった場合、同じ版と同じファイルで再実行できる。内容の異なる下書きやタグがあるときは状況を確認する。
- 照合後は、同じ手順で公開した旧 JP 版の Release と配布用 ZIP・照合用 `.zip.sha256` を自動で削除し、最新版だけが残ったことを確認する。ソースのタグ、ブランチ、コミットは残す。別の下書き、想定外のファイルや名称、新しいバージョン、処理中のファイルの差し替えを検出した場合は処理を中止する。
