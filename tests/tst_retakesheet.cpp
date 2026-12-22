#include "project/Project.h"
#include "review/RetakeSheet.h"
#include "timeline/CutName.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QXmlStreamReader>

using namespace atk;
using namespace atk::annotation;
using namespace atk::review;

namespace {

project::SourceEntry clip(const QString& name)
{
    project::SourceEntry entry;
    entry.source = std::make_shared<media::MediaSource>(name);
    entry.displayName = QStringLiteral("C999_T7");
    entry.reviewOffline = true;
    entry.missing = true;
    return entry;
}

void note(project::SourceEntry& entry, qint64 frame, const QString& author,
          const QString& text, bool resolved = false)
{
    auto group = entry.annotations.frame(frame);
    group.notes.append({entry.annotations.maxItemId() + 1, text, author, 17, resolved, QUuid::createUuid()});
    entry.annotations.setFrame(group);
}

void drawing(project::SourceEntry& entry, qint64 frame, const QString& author, AnnotationTool tool,
             const QString& text = {})
{
    auto group = entry.annotations.frame(frame);
    AnnotationItem item;
    item.id = entry.annotations.maxItemId() + 1;
    item.reviewId = QUuid::createUuid();
    item.author = author;
    item.tool = tool;
    item.text = text;
    group.items.append(item);
    entry.annotations.setFrame(group);
}

} // namespace

class TestRetakeSheet final : public QObject {
    Q_OBJECT
private slots:
    void names();
    void combine();
    void markerBoundaries();
    void takeAndUnknown();
    void numbering();
    void htmlAndText();
};

void TestRetakeSheet::names()
{
    const auto media = [](const QString& name) { return timeline::identifyCut(name, timeline::CutNameSource::Media); };
    for (const QString& name : {QStringLiteral("023.mov"), QStringLiteral("C023_T02.mp4"),
                              QStringLiteral("作品_09_023_T1_F098.MOV"), QStringLiteral("2026.cut-023.take2.mp4")})
        QCOMPARE(media(name).cut, QStringLiteral("023"));
    QCOMPARE(media("C023_T02.mp4").take, QStringLiteral("T02"));
    QCOMPARE(media("作品_EP_009_023_T1B.mov").cut, QStringLiteral("023"));
    QCOMPARE(media("作品_EP_009_023_T1B.mov").take, QStringLiteral("T1B"));
    QCOMPARE(media("作品_09_001a.mov").cut, QStringLiteral("001A"));
    QCOMPARE(media("C023_C024_T1.mov").cut, QString());
    QCOMPARE(timeline::identifyCut("AN_030_034_T2_F023.mov", timeline::CutNameSource::Edl).markerLabel(),
             QStringLiteral("C030_034"));
    QCOMPARE(media("C023_F090.mov").take, QString());
    QCOMPARE(media("001a.mov").cut, QStringLiteral("001A"));
    QCOMPARE(media("030_034.mp4").cut, QStringLiteral("030_034"));
    QCOMPARE(media("test_030_034_T3.mov").cut, QStringLiteral("030_034"));
    QCOMPARE(media("C030_034_T1.mov").markerLabel(), QStringLiteral("C030_034"));
    QCOMPARE(media("EC.mov").cut, QStringLiteral("EC"));
    for (const QString& name : QStringList{"EP_012_T2.mp4", "ALL01.mov", "R4_6_ALL01_T2.mov",
                                           "ALL_001_T1.mov", "作品_09.mp4", "作品_09_T1_F024.mov",
                                           "作品_第12話.mov", "Roll4-6.mov", "F100.mov", "OP_023_T1.mov"})
        QVERIFY2(media(name).cut.isEmpty(), qPrintable(name));
}

void TestRetakeSheet::combine()
{
    auto a = clip("//old-nas.invalid/A/C023_T1.mov");
    auto b = clip("other/023_T1.mp4");
    note(a, 5, "監督", "目線を右へ");
    drawing(a, 5, "監督", AnnotationTool::Text, "目線を右へ");
    drawing(a, 5, "監督", AnnotationTool::Pen);
    drawing(a, 6, "監督", AnnotationTool::Text, "髪の影を薄く");
    note(b, 5, "演出", "目線を右へ");
    drawing(b, 5, "演出", AnnotationTool::Text, "目線が合っていないので調整");
    drawing(b, 5, "作監", AnnotationTool::Pen);
    drawing(b, 5, "作監", AnnotationTool::Image);
    drawing(b, 5, "作監", AnnotationTool::Arrow);
    note(b, 7, "監督", "目線を右へ", true);
    note(b, 9, {}, "旧メモ");
    const auto data = retakeInstructions({a, b});
    QCOMPARE(data.size(), 6);
    QCOMPARE(data.at(0).directions(true), QStringList{"目線を右へ"});
    QCOMPARE(data.at(3).directions(true).size(), 1);
    const auto rows = retakeRows(data, {0, 1, 2, 3, 4, 5}, true);
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().cut, QStringLiteral("023"));
    QCOMPARE(rows.first().take, QStringLiteral("T1"));
    QCOMPARE(rows.first().body, QStringLiteral(
        "【監督】\n①目線を右へ\n②髪の影を薄く\n③目線を右へ\n\n"
        "【演出】\n①目線を右へ\n②目線が合っていないので調整\n\n"
        "【作監】\n①See on-screen directions (023_T1.mp4, source frame 6)\n\n【Anonymous】\n①旧メモ"));
    const auto subset = retakeRows(data, {1, 4}, false);
    QCOMPARE(subset.first().body, QStringLiteral("【監督】\n①髪の影を薄く"));
    QCOMPARE(retakeRows(data, {4}, false).size(), 0);
    QCOMPARE(b.annotations.frame(5).items.size(), 4);
}

void TestRetakeSheet::markerBoundaries()
{
    auto movie = clip("EP09_ALL01.mov");
    const timeline::FootageMarker m1{5, 23, "C001A", true};
    timeline::FootageMarker m2{20, 124, "030_034"};
    m2.outgoing = timeline::FootageOverlap{2, 14, "C001A"};
    QVERIFY(movie.footageMarkers.change({}, m1));
    QVERIFY(movie.footageMarkers.change({}, m2));
    QVERIFY(movie.footageMarkers.change({}, timeline::FootageMarker{40, 1, {}, true, true}));
    QVERIFY(movie.footageMarkers.change({}, timeline::FootageMarker{60, 99, "023"}));
    for (auto i : {0, 5, 19, 20, 21, 22, 39, 40, 59, 60}) note(movie, i, "A", QString::number(i));
    const auto data = retakeInstructions({movie});
    QCOMPARE(data.size(), 10);
    QVERIFY(data[0].cut.isEmpty());
    QCOMPARE(data[1].cut, QStringLiteral("001A"));
    QCOMPARE(data[2].cut, QStringLiteral("001A"));
    QVERIFY(data[3].cut.isEmpty() && data[3].origin == CutOrigin::Overlap);
    QVERIFY(data[4].marker.contains("030_034") && data[4].marker.contains("C001A"));
    QCOMPARE(data[5].cut, QStringLiteral("030_034"));
    QCOMPARE(data[6].cut, QStringLiteral("030_034"));
    QVERIFY(data[7].cut.isEmpty() && data[8].cut.isEmpty());
    QCOMPARE(data[9].cut, QStringLiteral("023"));
    auto single = clip("C042_T2.mov");
    QVERIFY(single.footageMarkers.change({}, timeline::FootageMarker{3, 8, {}}));
    note(single, 7, "B", "on a counter offset");
    QCOMPARE(retakeInstructions({single}).first().cut, QStringLiteral("042"));
}

void TestRetakeSheet::takeAndUnknown()
{
    auto a = clip("C023_T1.mov");
    auto b = clip("C023_T2.mov");
    auto c = clip("ALL01.mov");
    auto d = clip("ALL01.mov");
    note(a, 9, "A", "one");
    note(b, 9, "A", "two");
    note(c, 9, "A", "three");
    note(c, 10, "A", "four");
    note(d, 9, "A", "five");
    auto data = retakeInstructions({a, b, c, d});
    auto rows = retakeRows(data, {0, 1, 2, 3, 4}, true);
    QCOMPARE(rows.size(), 4);
    QVERIFY(rows[0].mixedTakes() && rows[0].take.isEmpty());
    QCOMPARE(rows[0].takes, (QStringList{"T1", "T2"}));
    QVERIFY(rows[1].cut.isEmpty() && rows[2].cut.isEmpty() && rows[3].cut.isEmpty());
    data[2].cut = data[3].cut = "001A";
    data[4].cut = "030_034";
    rows = retakeRows(data, {0, 2, 3, 4}, true);
    QCOMPARE(rows.size(), 3);
    QCOMPARE(rows[1].body, QStringLiteral("【A】\n①three\n②four"));
    QCOMPARE(rows[2].cut, QStringLiteral("030_034"));
    QVERIFY(!rows[0].mixedTakes());
}

void TestRetakeSheet::numbering()
{
    auto a = clip("C023.mov");
    for (int i = 1; i <= 51; ++i) note(a, 1, {}, QString::number(i));
    const auto text = retakeRows(retakeInstructions({a}), {0}, true).first().body;
    QVERIFY(text.contains(QStringLiteral("⑳20\n㉑21")));
    QVERIFY(text.contains(QStringLiteral("㉟35\n㊱36")));
    QVERIFY(text.endsWith(QStringLiteral("㊿50\n（51）51")));
}

void TestRetakeSheet::htmlAndText()
{
    const QVector<RetakeRow> rows{{"023", "T1", "【監督】\n①\"Q\"\t<test> & </td>\n\n【演出】\n①右"},
                                  {"001A", {}, "【作監】\n①補足"}, {"030_034", "T2", "①絵を参照"}};
    for (auto mode : {RetakeColumns::All, RetakeColumns::Cut, RetakeColumns::Body}) {
        for (bool merge : {true, false}) {
            const auto data = retakeClipboard(rows, mode, merge);
            QXmlStreamReader xml(data.html);
            int index = -1;
            int column = 0;
            int cells = 0;
            while (!xml.atEnd()) {
                xml.readNext();
                if (!xml.isStartElement()) continue;
                if (xml.name() == QLatin1String("tr")) {
                    ++index;
                    column = mode == RetakeColumns::Body ? 2 : 0;
                }
                if (xml.name() != QLatin1String("td")) continue;
                ++cells;
                const auto& actual = rows.at(index);
                auto record = QJsonDocument::fromJson(xml.attributes().value("data-sheets-value").toUtf8()).object();
                QCOMPARE(record.value("1").toInt(), 2);
                QCOMPARE(record.value("2").toString(), column == 0 ? actual.cut : column == 1 ? actual.take : actual.body);
                QCOMPARE(xml.attributes().value("colspan").toInt(), (column == 2 && merge) ? 3 : 0);
                ++column;
            }
            QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
            QCOMPARE(index, 2);
            QCOMPARE(cells, mode == RetakeColumns::All ? 9 : 3);
            if (mode == RetakeColumns::Cut) QCOMPARE(data.text, QStringLiteral("023\n001A\n030_034"));
            else {
                QVERIFY(data.text.contains(QStringLiteral("\"【監督】\n①\"\"Q\"\"\t<test> & </td>\n\n【演出】\n①右\"")));
                QCOMPARE(data.text.contains(QStringLiteral("\n001A\t\t")), mode == RetakeColumns::All);
                QVERIFY(data.html.contains(QStringLiteral("&lt;/td&gt;")));
            }
        }
    }
    const auto special = retakeClipboard({{"=x", "+2", "@y"}}, RetakeColumns::All, false);
    QCOMPARE(special.text, QStringLiteral("'=x\t'+2\t'@y"));
    QVERIFY(!special.html.contains("data-sheets-formula"));
}

QTEST_GUILESS_MAIN(TestRetakeSheet)
#include "tst_retakesheet.moc"
