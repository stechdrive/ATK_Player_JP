"""The portable HTML and the embedded reader share one offline article."""
from pathlib import Path
import re
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[3]
GUIDE = ROOT / "docs" / "USER_GUIDE_JA.html"


class UserGuideTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.html = GUIDE.read_text(encoding="utf-8")
        # Keep the subset shared with Qt well formed, including table cells.
        cls.body = ET.fromstring(cls.html[cls.html.index("<body>"):cls.html.index("</body>") + 7])
        cls.article = "".join(cls.body.find("main").itertext())
        intro = ROOT / "packaging" / "windows" / "portable-ja.txt"
        cls.quick_start = intro.read_text(encoding="utf-8-sig")

    def test_contents_match_reader_headings(self):
        self.assertEqual(self.html.count("<main>"), 1)
        self.assertEqual(self.html.count("</main>"), 1)
        headings = [(h.attrib["id"], h.text) for h in self.body.findall("main/h2")]
        links = [(a.attrib["href"], a.text) for a in self.body.findall("nav/ol/li/a")]
        self.assertTrue(headings)
        self.assertEqual(links, [("#" + key, title) for key, title in headings])
        self.assertEqual(len({key for key, _ in headings}), len(headings))

    def test_all_links_stay_inside_the_guide(self):
        headings = self.body.findall("main/h2") + self.body.findall("main/h3")
        targets = {"#" + h.attrib["id"] for h in headings}
        self.assertEqual(len(targets), len(headings))
        for link in self.body.iter("a"):
            self.assertIn(link.attrib["href"], targets)
        self.assertNotRegex(self.html, re.compile(
            r"<(?:script|link|iframe|object|embed)\b|\bsrc\s*=|@import\b|url\s*\(", re.I))

    def test_getting_started_uses_own_footage(self):
        for text in (self.article, self.quick_start):
            self.assertNotRegex(text, r"(?i)\bsamples\b|ATK_24fps_116F|付属の動画|試用\s*MOV|サンプル動画")
        for term in ("手持ちの動画", "Ctrl+O", "Space", "イン点", "アウト点"):
            self.assertIn(term, self.article)

    def test_quick_start_opens_the_player_before_dropping_a_video(self):
        self.assertLessEqual(len(self.quick_start.splitlines()), 20)
        for excluded in ("ZIP", "すべて展開", "EDL", "配布元から入手"):
            self.assertNotIn(excluded, self.quick_start)
        for text in (self.quick_start, self.article.split("まず1カットを確認する")[-1]):
            for term in ("ATKPlayer.exe をダブルクリック", "ATK Player JP へようこそ", "［使い始める］",
                         "ウィンドウに", "ドラッグ＆ドロップ", "Space"):
                self.assertIn(term, text)
                text = text.split(term, 1)[1]
        for term in ("中ボタン", "F1", "操作マニュアル.html", "SmartScreen", "［詳細情報］", "［実行］"):
            self.assertIn(term, self.quick_start)

    def test_mouse_help_has_a_direct_entry_and_drawing_exception(self):
        index = self.body.find("main/table")
        self.assertIn("マウスで操作する", index.findtext("./tr/td/a[@href='#mouse']"))
        self.assertIn("中ボタン", index.find("./tr/td/a[@href='#mouse']/../..").findall("td")[1].text)
        section = self.html.split('<h3 id="mouse">')[1].split("</h3>", 1)[1].split("<h3", 1)[0]
        for term in ("再生", "一時停止", "ホイール", "ドラッグ", "左ダブルクリック", "描き込み", "移動専用",
                     'href="#volume"', "Shift", "音量"):
            self.assertIn(term, section)
        self.assertIn('href="#mouse"', self.html.split('<h2 id="draw">')[1].split("<h2", 1)[0])

    def test_wheel_volume_and_timeline_gestures_are_distinct(self):
        section = self.html.split('<h3 id="volume">')[1].split("<h3", 1)[0]
        for term in ("映像の上", "Shift", "ホイール", "5%", "ミュート中", "タイムライン", "スクロールバー", "左右"):
            self.assertIn(term, section)

    def test_timeline_zoom_is_independent_of_playback_and_export(self):
        self.assertNotIn("範囲バー", self.article)
        section = self.html.split('<h2 id="range">')[1].split("<h2", 1)[0]
        for term in ("［全尺］", "［区間］", "［イン］", "［アウト］", "スクロールバーをドラッグ",
                     "スクロールバーをダブルクリック", "再生・書き出しの範囲は変わりません"):
            self.assertIn(term, section)
        export = self.html.split('<h3 id="export-range">')[1].split("<h3", 1)[0]
        self.assertIn("［全尺］", export)
        self.assertNotIn("［タイムライン全体を表示］", export)

    def test_update_notice_explains_the_default_and_how_to_disable_it(self):
        section = self.html.split('<h3 id="update-notice">')[1].split("<h3", 1)[0]
        for term in ("初期設定でオン", "チェックを外して", "［編集］→［環境設定…］→［一般］",
                     "7日", "手動", "メニューバー"):
            self.assertIn(term, section)

    def test_bracketed_labels_match_the_japanese_ui(self):
        catalog = ET.parse(ROOT / "translations" / "atk_ja.ts")
        # Omit menu accelerators, but keep the exact ellipses and qualifiers
        # that distinguish a command, a dialog title and a check box.
        labels = set()
        for translation in catalog.iter("translation"):
            label = re.sub(r"\(&[A-Z]\)", "", "".join(translation.itertext()))
            labels.add(label.strip("[] "))
        # The Edit menu combines the current history entry with Undo / Redo.
        main = next(c for c in catalog.iter("context") if c.findtext("name") == "atk::ui::MainWindow")
        history = {m.findtext("source"): m.findtext("translation") for m in main.findall("message")}
        for entry in ("Playlist removal", "Roll assignments"):
            for command in ("Undo %1", "Redo %1"):
                labels.add(history[command].replace("%1", history[entry]))
            self.assertIn("［編集］→［" + history["Undo %1"].replace("%1", history[entry]) + "］", self.article)
        # Qt supplies both standard dialog labels (OK and Show Details)
        # from qtbase_ja.qm. The other exceptions are the icon and language switch.
        labels.update(("＋", "OK", "詳細を表示", "General", "日本語"))
        # The final SmartScreen instructions refer to Windows controls.
        for text in (self.article, self.quick_start.partition("（SmartScreen）")[0]):
            referenced = set(re.findall(r"［([^［］]+)］", text))
            self.assertTrue(referenced)
            self.assertEqual(referenced - labels, set())

    def test_slate_explained_only_on_first_use(self):
        self.assertEqual(self.article.count("ボールド"), 1)
        self.assertEqual(self.article.index("スレート"), self.article.index("スレート（ボールド）"))
        self.assertNotIn("ボールド", self.quick_start)
        self.assertNotIn("ボールド", (ROOT / "translations" / "atk_ja.ts").read_text(encoding="utf-8"))

    def test_index_leads_to_edit_audio_procedure(self):
        index = self.body.find("main/table")
        row = index.find("./tr/td/a[@href='#edit-audio']/../..")
        self.assertIsNotNone(row)
        route = "［編集］→［編集音声チェックの設定…］"
        self.assertIn("音付きでバラチェック", row.findtext("td/a"))
        self.assertEqual(row.findall("td")[1].text, route)
        start = self.html.index('<h2 id="edit-audio">')
        procedure = self.html[start:self.html.index("</ol>", start)]
        for step in (route, "［EDLを選択…］", "［音源を選択…］", "［編集fps］", "［音声の開始TC］",
                     "［スレート（コマ）］", "［チェック開始］", "［ファイル］→［プレイリストにメディアを追加…］",
                     "緑の使用範囲", "Space"):
            self.assertIn(step, procedure)
            procedure = procedure.split(step, 1)[1]

    def test_sequence_review_has_direct_routes_and_return_instructions(self):
        index = self.body.find("main/table")
        for anchor in ("sequence", "sequence-reference", "sequence-roll", "sequence-return"):
            self.assertIsNotNone(index.find(f"./tr/td/a[@href='#{anchor}']"))
        chapter = self.html.split('<h2 id="sequence">')[1].split("<h2", 1)[0]
        for label in ("［編集］→［通しチェックの設定…］", "［通しチェックを作成］",
                      "［取り込み結果…］", "今回の要確認", "未解決 計", "［変更カットだけに移動］", "［前のテイクと比較］", "［通しチェックに戻る］",
                      "同名", "使用コマ", "通し映像", ".atkproj", "［表示］→［プレイリスト］", "F4",
                      "［バラチェック］の一覧", "［通しチェック］にドロップ", "EDLにない動画"):
            self.assertIn(label, chapter)

    def test_cut_navigation_is_linked_from_the_index_and_shortcut_table(self):
        self.assertIsNotNone(self.body.find("main/table/tr/td/a[@href='#sequence-cuts']"))
        section = self.html.split('<h3 id="sequence-cuts">')[1].split("<h3", 1)[0]
        shortcuts = self.html.split('<h2 id="keys">')[1]
        for key, direction in (("↑", "前"), ("↓", "次")):
            command = f"［表示］→［{direction}のカットへ］"
            self.assertIn(f"<code>{key}</code>（{command}）", section)
            row = shortcuts.split(f"<tr><td><code>{key}</code></td>", 1)[1].split("</tr>", 1)[0]
            self.assertIn('href="#sequence-cuts"', row)
            self.assertIn(command, row)
            self.assertIn(f"［表示］→［{direction}の尺マーカーへ］", row)
        for term in ("再生中", "一時停止中", "［変更カットだけに移動］", "バラチェック"):
            self.assertIn(term, section)

    def test_reference_movie_and_coverage_instructions(self):
        section = self.html.split('<h3 id="sequence-reference">')[1].split("<h3", 1)[0]
        for step in ("［編集］→［通しチェックの設定…］", "［通し映像］", "［動画を選択…］",
                     "［編集fps］", "［音源を選択…］", "［通し映像の開始TC］", "埋め込みTC",
                     "［詳細を表示］", "不足する区間", "どのカットとも重ならない", "［解除］", "［適用］"):
            self.assertIn(step, section)
        self.assertNotIn("仮V編", self.article)
        catalog = (ROOT / "translations" / "atk_ja.ts").read_text(encoding="utf-8")
        self.assertNotIn("仮V編", catalog)

    def test_separate_waves_have_a_timing_route(self):
        self.assertIsNotNone(self.body.find("main/table/tr/td/a[@href='#mix-stems']"))
        section = self.html.split('<h3 id="mix-stems">')[1].split("<h3", 1)[0]
        for step in ("SEや台詞", "［編集］→［通しチェックの設定…］", "［編集］→［編集音声チェックの設定…］",
                     "［音源］", "［音源を選択…］", "［音声の開始TC］", "00:59:50:00", "01:00:00:00",
                     "［自動で合わせる］", "BWF", "同期音", "波形の一致を確認", "波形の一致は未確認",
                     "タイムラインの上に［音源］", "チェックが付いたファイル",
                     "［同期調整（48 kHz）］", "［設定を保存…］", ".atkmix", "［設定を開く…］"):
            self.assertIn(step, section)

    def test_playlist_uses_the_sequence_mix_without_repeating_setup(self):
        audio = self.html.split('<h2 id="edit-audio">')[1].split("<ol>", 1)[0]
        self.assertIn('href="#sequence-return"', audio)
        section = self.html.split('<h3 id="sequence-return">')[1].split("<h3", 1)[0].split("<h2", 1)[0]
        for step in ("通しの音でバラチェック", "ダブルクリック", "旧テイク", "［TCを選択］",
                     "素材の音に戻す", "［編集］→［編集音声チェック］", "Ctrl+Alt+M"):
            self.assertIn(step, section)

    def test_folder_playback_has_a_direct_route_and_an_exit(self):
        index = self.body.find("main/table")
        self.assertIsNotNone(index.find("./tr/td/a[@href='#play-folder']"))
        section = self.html.split('<h3 id="play-folder">')[1].split("<h3", 1)[0]
        for step in ("［表示］→［プレイリスト］", "F4", "［バラチェック］", "フォルダー名",
                     "［すべて展開］", "［すべて畳む］", "▶", "［このフォルダーだけ連続再生］",
                     "［解除］", "［すべてのカテゴリ］", "Shift", "Ctrl+S"):
            self.assertIn(step, section)

    def test_reopen_project_by_drop(self):
        section = self.html.split('<h3 id="save-project">')[1].split("<h3", 1)[0]
        for step in (".atkproj", "1件だけ", "ドロップ", "［ファイル］→［プロジェクトを開く…］",
                     "プレイリストごと切り替わります", "通しチェックを含むプロジェクト（v10）", "Ctrl+Shift+S"):
            self.assertIn(step, section)

    def test_japanese_substitutions_and_file_filters(self):
        catalog = ET.parse(ROOT / "translations" / "atk_ja.ts")
        tokens = re.compile(r"%L?(?:\d+|n)|\{[^{}\n]+\}|\*\.\w+|;;")
        for message in catalog.iter("message"):
            source = message.findtext("source")
            translation = message.find("translation")
            with self.subTest(source=source):
                for target in translation.findall("numerusform") or [translation]:
                    self.assertCountEqual(tokens.findall(source), tokens.findall(target.text or ""))

    def test_reader_uses_the_standalone_document(self):
        resource = ROOT / "src" / "ui" / "atk_resources.qrc"
        qrc = ET.parse(resource)
        filename = qrc.findtext("./qresource[@prefix='/help']/file[@alias='USER_GUIDE_JA.html']")
        self.assertTrue(filename)
        self.assertEqual((resource.parent / filename).resolve(), GUIDE)


if __name__ == "__main__":
    unittest.main()
