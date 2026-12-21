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

    def test_contents_match_reader_headings(self):
        self.assertEqual(self.html.count("<main>"), 1)
        self.assertEqual(self.html.count("</main>"), 1)
        headings = [(h.attrib["id"], h.text) for h in self.body.findall("main/h2")]
        links = [(a.attrib["href"], a.text) for a in self.body.findall("nav/ol/li/a")]
        self.assertTrue(headings)
        self.assertEqual(links, [("#" + key, title) for key, title in headings])
        self.assertEqual(len({key for key, _ in headings}), len(headings))

    def test_all_links_stay_inside_the_guide(self):
        targets = {"#" + h.attrib["id"] for h in self.body.findall("main/h2")}
        for link in self.body.iter("a"):
            self.assertIn(link.attrib["href"], targets)
        self.assertNotRegex(self.html, re.compile(
            r"<(?:script|link|iframe|object|embed)\b|\bsrc\s*=|@import\b|url\s*\(", re.I))

    def test_getting_started_uses_own_footage(self):
        intro = ROOT / "packaging" / "windows" / "portable-ja.txt"
        for text in ("".join(self.body.find("main").itertext()), intro.read_text(encoding="utf-8-sig")):
            self.assertNotRegex(text, r"(?i)\bsamples\b|ATK_24fps_116F|付属の動画|試用\s*MOV|サンプル動画")
            for term in ("手持ちの動画", "Ctrl+O", "Space", "イン点", "アウト点"):
                self.assertIn(term, text)

    def test_bracketed_labels_match_the_japanese_ui(self):
        catalog = ET.parse(ROOT / "translations" / "atk_ja.ts")
        # The guide omits menu accelerators, ellipses, and explanatory
        # parentheses after some checkbox labels. ASCII [ and ] adjust the brush size.
        labels = set()
        for translation in catalog.iter("translation"):
            label = re.sub(r"\(&[A-Z]\)", "", "".join(translation.itertext()))
            label = label.strip("[] ").rstrip("…")
            labels.update((label, label.partition("（")[0]))
        # Qt supplies both standard dialog labels (OK and Show Details)
        # from qtbase_ja.qm. The other exceptions are the icon and language switch.
        labels.update(("＋", "OK", "詳細を表示", "General", "日本語"))
        article = "".join(self.body.find("main").itertext())
        referenced = set(re.findall(r"［([^［］]+)］", article))
        self.assertTrue(referenced)
        self.assertEqual(referenced - labels, set())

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
