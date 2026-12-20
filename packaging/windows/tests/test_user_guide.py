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

    def test_reader_uses_the_standalone_document(self):
        resource = ROOT / "src" / "ui" / "atk_resources.qrc"
        qrc = ET.parse(resource)
        filename = qrc.findtext("./qresource[@prefix='/help']/file[@alias='USER_GUIDE_JA.html']")
        self.assertTrue(filename)
        self.assertEqual((resource.parent / filename).resolve(), GUIDE)


if __name__ == "__main__":
    unittest.main()
