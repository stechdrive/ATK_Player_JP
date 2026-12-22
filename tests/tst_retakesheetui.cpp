#include "project/ProjectSerializer.h"
#include "ui/Language.h"
#include "ui/MainWindow.h"
#include "ui/NotesPanel.h"
#include "ui/RetakeSheetDialog.h"
#include "ui/SourcesPanel.h"
#include "ui/Theme.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using namespace atk;
using namespace atk::annotation;
using namespace atk::project;
using namespace atk::ui;

namespace {

SourceEntry offline(const QString& name)
{
    SourceEntry entry;
    entry.source = std::make_shared<media::MediaSource>(QStringLiteral("//archive.invalid/チェック/") + name);
    entry.displayName = QStringLiteral("表示名_C777_T2");
    entry.reviewOffline = entry.missing = true;
    entry.availability = SourceAvailability::Missing;
    return entry;
}

void add(SourceEntry& clip, qint64 frame, const QString& who, const QString& text, bool resolved = false)
{
    auto f = clip.annotations.frame(frame);
    f.notes.append({clip.annotations.maxItemId() + 1, text, who, 1700000000123, resolved, QUuid::createUuid()});
    clip.annotations.setFrame(f);
}

void draw(SourceEntry& clip, qint64 frame, const QString& who, const QString& text = {})
{
    auto f = clip.annotations.frame(frame);
    AnnotationItem item;
    item.id = clip.annotations.maxItemId() + 1;
    item.reviewId = QUuid::createUuid();
    item.author = who;
    item.tool = text.isEmpty() ? AnnotationTool::Pen : AnnotationTool::Text;
    item.text = text;
    item.points = {{0.2f, 0.3f}};
    if (text.isEmpty()) item.points.append({0.3f, 0.5f});
    f.items.append(item);
    clip.annotations.setFrame(f);
}

QVector<SourceEntry> examples()
{
    auto first = offline("C023_T1.mov");
    add(first, 8, "監督", "目線を右へ");
    draw(first, 8, "監督", "目線を右へ");
    draw(first, 15, "監督", "髪の影を薄く");
    auto second = offline("023_T1.mp4");
    add(second, 8, "演出", "目線が合っていないので調整");
    draw(second, 8, "作監");
    draw(second, 8, "作監");
    auto feature = offline("ALL01.mov");
    feature.footageMarkers.change({}, timeline::FootageMarker{80, 1, "C001A", true});
    feature.footageMarkers.change({}, timeline::FootageMarker{220, 9, "030_034"});
    add(feature, 86, "演出", "振り向きを2コマ早く");
    add(feature, 88, "監督", "背景の明度を確認", true);
    add(feature, 229, "作監", "右手の形を調整");
    draw(feature, 230, {}, "袖口の線を確認");
    return {first, second, feature};
}

QPushButton* button(QWidget& dialog, const char* id)
{
    auto* value = dialog.findChild<QPushButton*>(QString::fromLatin1(id));
    Q_ASSERT(value);
    return value;
}

void capture(QWidget& widget, const QString& name)
{
    const QString folder = qEnvironmentVariable("ATK_PROOF_DIR");
    if (folder.isEmpty()) return;
    QApplication::processEvents();
    QVERIFY(widget.grab().save(QDir(folder).filePath(name + QStringLiteral(".png"))));
}

void clipboardExample(const QString& name)
{
    const auto* data = QApplication::clipboard()->mimeData();
    QVERIFY(data && data->hasText() && data->hasHtml() && !data->hasImage());
    const QString folder = qEnvironmentVariable("ATK_PROOF_DIR");
    if (folder.isEmpty()) return;
    for (auto ext : {QStringLiteral(".html"), QStringLiteral(".tsv")}) {
        QFile file(QDir(folder).filePath(name + ext));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto content = (ext == ".html" ? data->html() : data->text()).toUtf8();
        QCOMPARE(file.write(content), content.size());
    }
}

} // namespace

class TestRetakeSheetUi final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void groupedCopy();
    void filterReviewersAndClips();
    void manualCutsAndTakes();
    void closingWhileEditing();
    void entryPointsPreserveProject();
private:
    Language m_language;
};

void TestRetakeSheetUi::initTestCase()
{
    QVERIFY(m_language.install(QStringLiteral("ja")));
    qApp->setStyleSheet(theme::styleSheet(true));
}

void TestRetakeSheetUi::groupedCopy()
{
    if (QApplication::platformName() != QStringLiteral("offscreen"))
        QSKIP("Use the private Qt offscreen clipboard only.");
    const auto cleanup = qScopeGuard([] { QApplication::clipboard()->clear(); });
    const auto clips = examples();
    RetakeSheetDialog dialog(clips, {clips[0].id, clips[2].id}, clips[0].id, {});
    dialog.show();
    QVERIFY(QTest::qWaitForWindowActive(&dialog));
    auto* input = dialog.findChild<QTableView*>("RetakeInstructions");
    QCOMPARE(input->model()->rowCount(), 8);
    QCOMPARE(input->model()->index(4, 4).data().toString(), QStringLiteral("001A"));
    QCOMPARE(input->model()->index(6, 4).data().toString(), QStringLiteral("030_034"));
    const auto detail = input->model()->index(0, 7).data(Qt::ToolTipRole).toString();
    QVERIFY(detail.contains("F6 ") && detail.contains("D "));
    capture(dialog, QStringLiteral("selection"));
    button(dialog, "RetakeNext")->click();
    auto* rows = dialog.findChild<QTableWidget*>("RetakePreview");
    QCOMPARE(rows->rowCount(), 3);
    QCOMPARE(rows->item(0, 0)->text(), QStringLiteral("023"));
    QCOMPARE(rows->item(0, 1)->text(), QStringLiteral("T1"));
    QCOMPARE(rows->item(2, 1)->text(), QString());
    auto* body = dialog.findChild<QPlainTextEdit*>("RetakeBody");
    QCOMPARE(body->toPlainText(), QStringLiteral(
        "【監督】\n①目線を右へ\n②髪の影を薄く\n\n【演出】\n①目線が合っていないので調整\n\n"
        "【作監】\n①画面指示参照（023_T1.mp4・素材9コマ目）"));
    capture(dialog, QStringLiteral("preview"));
    const auto edited = body->toPlainText() + QStringLiteral("\n②\"目線\"\t<右> & 左\n③改行の確認");
    body->setPlainText(edited);
    rows->setCurrentCell(2, 0);
    QVERIFY(body->toPlainText().contains(QStringLiteral("【匿名】")));
    rows->setCurrentCell(0, 0);
    QCOMPARE(body->toPlainText(), edited);
    auto* cut = dialog.findChild<QLineEdit*>("RetakeCut");
    cut->setText("001A");
    QVERIFY(!button(dialog, "RetakeCopyAll")->isEnabled());
    cut->setText("023");
    auto* take = dialog.findChild<QLineEdit*>("RetakeTake");
    take->setText("T01");
    button(dialog, "RetakeCopyAll")->click();
    clipboardExample("all");
    QVERIFY(dialog.isVisible());
    const auto* data = QApplication::clipboard()->mimeData();
    QCOMPARE(data->html().count("colspan=\"3\""), 3);
    QVERIFY(data->text().startsWith("023\tT01\t\"【監督】"));
    QVERIFY(!data->text().contains("archive.invalid"));
    button(dialog, "RetakeCopyCuts")->click();
    clipboardExample("cut");
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("023\n001A\n030_034"));
    button(dialog, "RetakeCopyBodies")->click();
    clipboardExample("body");
    QVERIFY(!QApplication::clipboard()->text().contains("T01"));
    QCOMPARE(QApplication::clipboard()->mimeData()->html().count("<td "), 3);
    dialog.findChild<QCheckBox*>("RetakeMerged")->click();
    button(dialog, "RetakeCopyAll")->click();
    clipboardExample("unmerged");
    QVERIFY(!QApplication::clipboard()->mimeData()->html().contains("colspan"));
    button(dialog, "RetakeBack")->click();
    button(dialog, "RetakeNext")->click();
    QCOMPARE(body->toPlainText(), edited);
    QCOMPARE(take->text(), QStringLiteral("T01"));
    QCOMPARE(clips.first().annotations.frame(8).notes.first().text, QStringLiteral("目線を右へ"));
}

void TestRetakeSheetUi::filterReviewersAndClips()
{
    const auto clips = examples();
    RetakeSheetDialog dialog(clips, {clips[0].id, clips[1].id}, clips[2].id, AuthorFilter::only("演出"));
    dialog.show();
    auto* source = dialog.findChild<QTableView*>("RetakeInstructions")->model();
    auto* scope = dialog.findChild<QComboBox*>("RetakeScope");
    auto* authors = dialog.findChild<QComboBox*>("ReviewAuthorScope");
    auto* menu = dialog.findChild<QMenu*>("ReviewAuthorMenu");
    auto* next = button(dialog, "RetakeNext");
    QCOMPARE(authors->currentIndex(), 1);
    QCOMPARE(source->rowCount(), 2);
    scope->setCurrentIndex(1);
    QCOMPARE(source->rowCount(), 1);
    scope->setCurrentIndex(2);
    QCOMPARE(source->rowCount(), 1);
    QCOMPARE(source->index(0, 4).data().toString(), QStringLiteral("001A"));
    authors->setCurrentIndex(0);
    QCOMPARE(source->rowCount(), 4);
    dialog.findChild<QCheckBox*>("RetakeResolved")->click();
    QCOMPARE(source->rowCount(), 3);
    scope->setCurrentIndex(0);
    QCOMPARE(source->rowCount(), 7);
    authors->setCurrentIndex(2);
    QCOMPARE(source->rowCount(), 0);
    QVERIFY(!next->isEnabled());
    for (auto* a : menu->actions())
        if (a->data().toString() == QStringLiteral("作監")) a->setChecked(true);
    QCOMPARE(source->rowCount(), 2);
    button(dialog, "RetakeNone")->click();
    QVERIFY(!next->isEnabled());
    button(dialog, "RetakeAll")->click();
    next->click();
    auto* rows = dialog.findChild<QTableWidget*>("RetakePreview");
    QCOMPARE(rows->rowCount(), 2);
    auto* body = dialog.findChild<QPlainTextEdit*>("RetakeBody");
    QVERIFY(body->toPlainText().startsWith(QStringLiteral("【作監】\n①画面指示参照")));
    QVERIFY(!body->toPlainText().contains(QStringLiteral("監督")));
    body->setPlainText("customized");
    button(dialog, "RetakeBack")->click();
    authors->setCurrentIndex(0);
    next->click();
    QVERIFY(!body->toPlainText().contains("customized"));
    QVERIFY(body->toPlainText().contains(QStringLiteral("監督")));
    rows->setCurrentCell(1, 0);
    QVERIFY(!body->toPlainText().contains(QStringLiteral("背景")));
    button(dialog, "RetakeBack")->click();
    authors->setCurrentIndex(2);
    next->click();
    QCOMPARE(body->toPlainText(), QStringLiteral("customized"));
}

void TestRetakeSheetUi::manualCutsAndTakes()
{
    auto clips = examples();
    clips[1].source = std::make_shared<media::MediaSource>("C023_T2.mov");
    auto other = offline("第9話_ALL01.mov");
    add(other, 1000, "A", "one");
    add(other, 1200, "B", "two");
    add(other, 1300, "A", "three");
    clips.append(other);
    RetakeSheetDialog dialog(clips, {}, {}, {});
    dialog.show();
    QVERIFY(QTest::qWaitForWindowActive(&dialog));
    auto* table = dialog.findChild<QTableView*>("RetakeInstructions");
    auto* model = table->model();
    auto* next = button(dialog, "RetakeNext");
    QVERIFY(!next->isEnabled());
    const int first = model->rowCount() - 3;
    QCOMPARE(model->index(first, 4).data().toString(), QStringLiteral("未判定"));
    capture(dialog, QStringLiteral("unknown"));
    button(dialog, "RetakeMissing")->click();
    auto* edit = table->findChild<QLineEdit*>();
    QVERIFY(edit);
    edit->setText("079");
    QTest::keyClick(edit, Qt::Key_Return);
    QTRY_COMPARE(model->index(first, 4).data().toString(), QStringLiteral("079"));
    QVERIFY(!next->isEnabled());
    table->selectionModel()->select(QItemSelection(model->index(first + 1, 0), model->index(first + 2, 0)),
                                    QItemSelectionModel::Rows | QItemSelectionModel::ClearAndSelect);
    QTimer::singleShot(0, &dialog, [] {
        auto* input = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        if (!input) {
            if (auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget())) d->reject();
            QFAIL("Expected a cut number dialog");
        }
        input->setTextValue("080");
        input->accept();
    });
    button(dialog, "RetakeAssign")->click();
    QCOMPARE(model->index(first + 1, 4).data().toString(), QStringLiteral("080"));
    QCOMPARE(model->index(first + 2, 4).data().toString(), QStringLiteral("080"));
    QVERIFY(next->isEnabled());
    next->click();
    auto* rows = dialog.findChild<QTableWidget*>("RetakePreview");
    QCOMPARE(rows->rowCount(), 5);
    auto* confirm = dialog.findChild<QCheckBox*>("RetakeConfirmTakes");
    QVERIFY(confirm->isVisible() && !confirm->isChecked());
    QVERIFY(dialog.findChild<QLineEdit*>("RetakeTake")->text().isEmpty());
    QVERIFY(!button(dialog, "RetakeCopyAll")->isEnabled());
    QVERIFY(!button(dialog, "RetakeCopyBodies")->isEnabled());
    capture(dialog, QStringLiteral("takes"));
    confirm->click();
    QVERIFY(button(dialog, "RetakeCopyAll")->isEnabled());
    confirm->click();
    button(dialog, "RetakeBack")->click();
    for (int i : {2, 3})
        QVERIFY(model->setData(model->index(i, 0), Qt::Unchecked, Qt::CheckStateRole));
    next->click();
    QVERIFY(!confirm->isVisible());
    QVERIFY(button(dialog, "RetakeCopyAll")->isEnabled());
    QCOMPARE(rows->item(0, 1)->text(), QStringLiteral("T1"));
    QCOMPARE(rows->item(3, 0)->text(), QStringLiteral("079"));
    QCOMPARE(rows->item(4, 0)->text(), QStringLiteral("080"));
}

void TestRetakeSheetUi::closingWhileEditing()
{
    auto clip = offline("ALL01.mov");
    add(clip, 10, "A", "unassigned");
    RetakeSheetDialog dialog({clip}, {}, {}, {});
    dialog.show();
    QVERIFY(QTest::qWaitForWindowActive(&dialog));
    button(dialog, "RetakeMissing")->click();
    auto* edit = dialog.findChild<QTableView*>("RetakeInstructions")->findChild<QLineEdit*>();
    QVERIFY(edit && edit->isVisible());
    edit->setText("123");
    // Leave the cell open while the dialog is destroyed.
}

void TestRetakeSheetUi::entryPointsPreserveProject()
{
    QTemporaryDir dir;
    const auto clips = examples();
    MainWindow window(dir.filePath("settings.ini"));
    window.resize(1320, 780);
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    auto* project = window.project();
    auto* action = window.findChild<QAction*>("file.copyRetakeSheet");
    QVERIFY(action && !action->isEnabled() && !action->icon().isNull());
    project->replace("Review", {}, clips, {}, {}, {}, {}, {"作監"});
    project->setActiveIndex(-1);
    auto* panel = window.findChild<NotesPanel*>();
    auto* fromNotes = button(window, "NotesCopyRetakeSheet");
    QVERIFY(action->isEnabled() && fromNotes->isEnabled());
    if (!panel->isVisible()) window.findChild<QAction*>("view.toggleNotes")->trigger();
    QTRY_VERIFY(fromNotes->isVisible());
    auto* list = window.findChild<SourcesPanel*>()->list();
    list->clearSelection();
    list->item(1)->setSelected(true);
    list->item(2)->setSelected(true);
    const auto save = [&] {
        const auto path = dir.filePath("before.atkproj");
        if (!ProjectSerializer::save(*project, path).ok) return QByteArray{};
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return QByteArray{};
        return file.readAll();
    };
    const auto before = save();
    QVERIFY(!before.isEmpty());
    const auto author = panel->reviewerName();
    QSignalSpy changes(project, &Project::annotationsChanged);
    int inspected = 0;
    for (bool menu : {true, false}) {
        QTimer::singleShot(0, &window, [&] {
            auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dlg);
            const auto close = qScopeGuard([dlg] { dlg->reject(); });
            auto* sheet = qobject_cast<RetakeSheetDialog*>(dlg);
            QVERIFY(sheet);
            auto* scope = sheet->findChild<QComboBox*>("RetakeScope");
            QVERIFY(scope && scope->itemText(1).contains("2"));
            scope->setCurrentIndex(1);
            button(*sheet, "RetakeNext")->click();
            sheet->findChild<QLineEdit*>("RetakeCut")->setText("888");
            sheet->findChild<QPlainTextEdit*>("RetakeBody")->setPlainText("for this copy only");
            ++inspected;
        });
        if (menu) action->trigger();
        else fromNotes->click();
    }
    QCOMPARE(inspected, 2);
    QCOMPARE(changes.count(), 0);
    QCOMPARE(author, panel->reviewerName());
    QCOMPARE(project->lockedAuthors(), QSet<QString>{"作監"});
    QCOMPARE(save(), before);
    QVERIFY(!project->isModified());
}

QTEST_MAIN(TestRetakeSheetUi)
#include "tst_retakesheetui.moc"
