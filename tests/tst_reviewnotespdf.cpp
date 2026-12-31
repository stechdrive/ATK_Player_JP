#include "annotation/AnnotationTypes.h"
#include "export/ReviewNotesLayout.h"
#include "export/ReviewNotesPdf.h"
#include "media/MediaDecoder.h"
#include "platform/PlatformInfo.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QPdfWriter>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

using namespace atk;

namespace {
QString fixture() { return QDir(QStringLiteral(ATK_TEST_MEDIA_DIR)).filePath(QStringLiteral("atk_export_120f.mkv")); }

exporter::ExportSpec specForFixture()
{
    media::MediaDecoder decoder;
    QString error;
    if (!decoder.open(fixture(), &error)) return {};
    exporter::ExportSpec spec;
    spec.sourceA.path = fixture();
    spec.sourceA.metadata = decoder.metadata();
    spec.sourceA.rangeStartFrame = 0;
    spec.sourceA.rangeEndFrame = 119;
    return spec;
}

annotation::AnnotationItem stroke(quint64 id)
{
    annotation::AnnotationItem item;
    item.id = id;
    item.tool = annotation::AnnotationTool::Marker;
    item.color = Qt::red;
    item.size = 0.05;
    item.points = {{0.2f, 0.2f, 1, 0, 0}, {0.6f, 0.5f, 1, 0, 0}};
    return item;
}

annotation::FrameNote note(quint64 id, const QString& text, bool resolved = false)
{
    return {id, text, QStringLiteral("David"), 0, resolved};
}

/// Number of pages in a PDF, read from its page tree without a PDF library.
int pdfPageCount(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return -1;
    const QByteArray data = file.readAll();
    if (!data.startsWith("%PDF")) return -1;
    int count = 0;
    for (qsizetype at = data.indexOf("/Type /Page"); at >= 0; at = data.indexOf("/Type /Page", at + 1))
        if (data.mid(at + 11, 1) != "s") ++count;
    return count;
}
} // namespace

class TestReviewNotesPdf : public QObject {
    Q_OBJECT
private slots:
    void paginateKeepsRowsWhole();
    void framesToIncludeFollowsDrawingsAndNotes();
    void writerProducesAPagePerOverflow();
    void imagesOnlyPdfDropsTheTextAndWidensThePictures();
    void landscapeFitsMeasuredPairsBeforeMovingAFrame();
    void landscapeKeepsEveryLineAndOneOriginalPerFrame();
    void jobRendersAnnotatedFramesIntoAPdf();
    void jobCancelLeavesNoFile();
    void verifyCatchesBrokenFiles();
    void writerEmbedsNativePicturesAndSelectableText();
    void pictureCompressionKeepsNativeSamplesAndText();
    void animationCaptionsMatchCounter();
    void counterScalesWithTheVisiblePicture();
    void combinedJobPreservesSeparateClips_data();
    void combinedJobPreservesSeparateClips();
    void drawnTextIsListedWithoutDuplicatingPictures();
    void authorRowsFilterPicturesAndTextTogether();
    void interruptedCombinedJobLeavesDestinationIntact();
    void jobSavesBesideAFileItCannotReplace();
    void jobSavesBesideAFileOpenInAViewer();
};

void TestReviewNotesPdf::paginateKeepsRowsWhole()
{
    using W = exporter::ReviewNotesPdfWriter;
    QCOMPARE(W::paginate({}, 100, 200), QVector<int>{});
    // Gap is 12pt: 40+12+40 fits in 100 (second row starts at 52, needs 40).
    QCOMPARE(W::paginate({40, 40, 40}, 100, 200), (QVector<int>{0, 0, 1}));
    // A row taller than a page still gets a page of its own.
    QCOMPARE(W::paginate({300, 10}, 100, 200), (QVector<int>{0, 1}));
    QCOMPARE(W::paginate({10, 300, 10}, 100, 200), (QVector<int>{0, 1, 2}));
}

void TestReviewNotesPdf::framesToIncludeFollowsDrawingsAndNotes()
{
    annotation::SourceAnnotations set;
    annotation::FrameAnnotation drawn;
    drawn.frame = 5;
    drawn.items = {stroke(1)};
    set.setFrame(drawn);
    annotation::FrameAnnotation open;
    open.frame = 2;
    open.notes = {note(2, QStringLiteral("open"))};
    set.setFrame(open);
    annotation::FrameAnnotation done;
    done.frame = 9;
    done.notes = {note(3, QStringLiteral("done"), true)};
    set.setFrame(done);

    QCOMPARE(exporter::ReviewNotesJob::framesToInclude(set, true), (QVector<qint64>{2, 5, 9}));
    QCOMPARE(exporter::ReviewNotesJob::framesToInclude(set, false), (QVector<qint64>{2, 5}));
    // Images only: just the drawn frame; a notes-only frame has nothing to show.
    QCOMPARE(exporter::ReviewNotesJob::framesToInclude(set, true, false), (QVector<qint64>{5}));
    QCOMPARE(exporter::ReviewNotesJob::framesToInclude(set, false, false), (QVector<qint64>{5}));
}

void TestReviewNotesPdf::imagesOnlyPdfDropsTheTextAndWidensThePictures()
{
    QTemporaryDir dir;
    exporter::ReviewNotesDocument doc;
    doc.projectName = QStringLiteral("Project");
    doc.clipName = QStringLiteral("clip.mov");
    QImage picture(320, 180, QImage::Format_RGB32);
    picture.fill(Qt::darkGray);
    for (int i = 0; i < 4; ++i)
        doc.rows.append({i, QStringLiteral("00:00:00:0%1").arg(i), picture,
                         {note(quint64(i + 1), QStringLiteral("Note %1").arg(i))}});
    QString error;
    const QString withText = dir.filePath(QStringLiteral("text.pdf"));
    QVERIFY2(exporter::ReviewNotesPdfWriter::write(doc, withText, &error), qPrintable(error));
    // The same four frames at full page width take more pages.
    doc.includeNoteText = false;
    const QString imagesOnly = dir.filePath(QStringLiteral("images.pdf"));
    QVERIFY2(exporter::ReviewNotesPdfWriter::write(doc, imagesOnly, &error), qPrintable(error));
    QVERIFY(exporter::ReviewNotesPdfWriter::verify(imagesOnly, &error));
    QVERIFY2(pdfPageCount(imagesOnly) > pdfPageCount(withText),
             qPrintable(QStringLiteral("%1 vs %2").arg(pdfPageCount(imagesOnly)).arg(pdfPageCount(withText))));
}

void TestReviewNotesPdf::landscapeFitsMeasuredPairsBeforeMovingAFrame()
{
    using namespace exporter::noteslayout;
    QBuffer buffer;
    QPdfWriter device(&buffer);
    device.setResolution(kResolution);
    const auto mm = [](qreal pt) { return pt * 25.4 / 72; };
    const QSizeF a4(842, 595);
    exporter::ReviewNotesDocument doc;
    doc.imagePriority = true;
    for (int i = 0; i < 5; ++i) {
        exporter::ReviewNotesRow row;
        row.nativeSize = QSize(1920, 1080);
        row.clipLabel = QStringLiteral("#%1 shot.mov").arg(i + 1);
        row.animationLabel = QStringLiteral("001 / 00+01");
        row.timecode = QStringLiteral("00:00:00:08");
        row.notes = {note(1, QStringLiteral("Hold"))};
        doc.rows.append(row);
    }
    doc.rows[1].notes.append(note(2, QStringLiteral("Eye line").repeated(6)));
    doc.rows[2].notes[0].text = QStringLiteral("Hold\n").repeated(11) + QStringLiteral("Cut");
    doc.rows[4].notes[0].text = QStringLiteral("Line\n").repeated(17) + QStringLiteral("Last");
    const auto parts = plan(doc, a4, &device);
    QCOMPARE(parts.size(), 5);
    for (int i = 0; i < 5; ++i) {
        QCOMPARE(parts[i].row, i);
        QCOMPARE(parts[i].page, i / 2);
        QVERIFY(parts[i].textOrigin.x() > parts[i].image.right());
        QVERIFY(parts[i].height <= a4.height() - 2 * kLandscapeInset);
    }
    QCOMPARE(mm(parts[0].image.width()), 150.0);
    QCOMPARE(parts[0].image.size(), parts[1].image.size());
    // Keep both reviews on page two by making room for twelve lines, not by
    // changing the font or reducing the image embedded in the PDF.
    QVERIFY(mm(parts[2].image.width()) >= 139.99);
    QVERIFY(parts[2].image.width() < parts[0].image.width());
    QCOMPARE(parts[2].image.size(), parts[3].image.size());
    QVERIFY(parts[2].height + kLandscapeGap + parts[3].height <= a4.height() - 2 * kLandscapeInset);
    QCOMPARE(mm(parts[4].image.width()), 180.0);

    doc.includeNoteText = false;
    const auto images = plan(doc, a4, &device);
    QCOMPARE(images.size(), 5);
    QCOMPARE(mm(images[2].image.width()), 150.0);
    QCOMPARE(images[2].ruleY, 0.0);
    doc.imagePriority = false;
    doc.includeNoteText = true;
    const auto compact = plan(doc, QSizeF(595, 842), &device);
    QCOMPARE(compact[0].image.width(), (595 - 2 * kMargin) * 0.45);
}

void TestReviewNotesPdf::landscapeKeepsEveryLineAndOneOriginalPerFrame()
{
    using namespace exporter::noteslayout;
    QBuffer buffer;
    QPdfWriter device(&buffer);
    device.setResolution(kResolution);
    exporter::ReviewNotesDocument doc;
    doc.imagePriority = true;
    doc.pageSize = QPageSize(QPageSize::Letter);
    for (const auto size : {QSize(1280, 720), QSize(720, 1280), QSize(1440, 1080)}) {
        exporter::ReviewNotesRow row;
        row.image = QImage(size, QImage::Format_RGB32);
        row.image.fill(Qt::darkGray);
        row.clipLabel = QStringLiteral("#%1 scene").arg(doc.rows.size());
        row.animationLabel = QStringLiteral("C001 024 / 01+00\nC002 003 / 00+03");
        row.timecode = QStringLiteral("00:00:01:07");
        row.notes = {note(1, QStringLiteral("Check"))};
        doc.rows.append(row);
    }
    auto& first = doc.rows[0];
    first.notes[0].author = QStringLiteral("Long reviewer name");
    first.notes[0].text = QStringLiteral("Z").repeated(1800) + QStringLiteral("\nHold\n").repeated(35)
        + QStringLiteral("Final");
    first.drawingText = {QStringLiteral("Arrow")};
    const QSizeF letter(792, 612);
    const auto parts = plan(doc, letter, &device);
    QVERIFY(parts.size() > doc.rows.size());
    QString text;
    int pictures = 0;
    for (const auto& part : parts) {
        QVERIFY(part.height <= letter.height() - 2 * kLandscapeInset);
        QCOMPARE(part.lines.first().main.text, doc.rows[part.row].clipLabel);
        if (!part.image.isEmpty()) {
            QCOMPARE(part.row, pictures++);
            const auto size = doc.rows[part.row].image.size();
            QCOMPARE(part.image.width() / part.image.height(), double(size.width()) / size.height());
        } else {
            QCOMPARE(part.row, 0);
        }
        if (part.row == 0)
            for (const auto& line : part.lines) text += line.main.text;
    }
    QCOMPARE(pictures, 3);
    QVERIFY(text.contains(first.notes[0].author));
    QCOMPARE(text.count(QLatin1Char('Z')), 1800);
    QCOMPARE(text.count(QStringLiteral("Hold")), 35);
    QVERIFY(text.contains(QStringLiteral("Final")));
    QVERIFY(text.contains(QStringLiteral("Arrow")));

    QTemporaryDir dir;
    const auto path = dir.filePath(QStringLiteral("landscape.pdf"));
    int pages = 0;
    QString error;
    QVERIFY2(exporter::ReviewNotesPdfWriter::write(doc, path, &error, &pages), qPrintable(error));
    QCOMPARE(pages, parts.last().page + 1);
    QCOMPARE(pdfPageCount(path), pages);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto bytes = file.readAll();
    const auto box = bytes.indexOf("/MediaBox");
    QVERIFY(box >= 0);
    const auto bounds = bytes.mid(box, bytes.indexOf(']', box) - box).simplified().split(' ');
    QCOMPARE(bounds.size(), 5);
    QCOMPARE(bounds[3].toDouble(), 792.0);
    QCOMPARE(bounds[4].toDouble(), 612.0);
    QCOMPARE(bytes.count("/Subtype /Image"), 3);
    QVERIFY2(exporter::ReviewNotesPdfWriter::verifyBytes(bytes, &error, {{1280, 720}, {720, 1280}, {1440, 1080}}),
             qPrintable(error));
}

void TestReviewNotesPdf::writerProducesAPagePerOverflow()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    exporter::ReviewNotesDocument doc;
    doc.projectName = QStringLiteral("Project");
    doc.clipName = QStringLiteral("clip.mov");
    QImage picture(320, 180, QImage::Format_RGB32);
    picture.fill(Qt::darkGray);
    for (int i = 0; i < 12; ++i)
        doc.rows.append({i, QStringLiteral("00:00:00:%1").arg(i, 2, 10, QLatin1Char('0')), picture,
                         {note(quint64(i + 1), QStringLiteral("Note %1").arg(i))}});

    const QString one = dir.filePath(QStringLiteral("one.pdf"));
    doc.rows.resize(1);
    QString error;
    QVERIFY2(exporter::ReviewNotesPdfWriter::write(doc, one, &error), qPrintable(error));
    QCOMPARE(pdfPageCount(one), 1);

    // Twelve 16:9 rows (about 140pt each on A4) cannot fit on one page.
    for (int i = 1; i < 12; ++i)
        doc.rows.append({i, QString(), picture, {note(quint64(i + 1), QStringLiteral("Note %1").arg(i))}});
    const QString many = dir.filePath(QStringLiteral("many.pdf"));
    QVERIFY2(exporter::ReviewNotesPdfWriter::write(doc, many, &error), qPrintable(error));
    QVERIFY(pdfPageCount(many) >= 3);
}

void TestReviewNotesPdf::jobRendersAnnotatedFramesIntoAPdf()
{
    exporter::ExportSpec spec = specForFixture();
    QVERIFY(!spec.sourceA.path.isEmpty());
    annotation::FrameAnnotation a;
    a.frame = 10;
    a.items = {stroke(1)};
    a.notes = {note(2, QStringLiteral("Push the pose further"))};
    spec.annotations.setFrame(a);
    annotation::FrameAnnotation b;
    b.frame = 40;
    b.notes = {note(3, QStringLiteral("Resolved already"), true)};
    spec.annotations.setFrame(b);

    QTemporaryDir dir;
    exporter::ReviewNotesOptions options;
    options.outputPath = dir.filePath(QStringLiteral("notes.pdf"));
    exporter::ReviewNotesDocument header;
    header.projectName = QStringLiteral("Test project");
    header.clipName = QStringLiteral("atk_export_120f.mkv");
    exporter::ReviewNotesJob job(spec, header, options);
    QSignalSpy completed(&job, &exporter::ReviewNotesJob::completed);
    QSignalSpy failed(&job, &exporter::ReviewNotesJob::failed);
    job.start();
    QVERIFY(completed.wait(30000) || !failed.isEmpty());
    QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
    QCOMPARE(completed.first().at(0).toString(), options.outputPath);
    const int pages = completed.first().at(1).toInt();
    QCOMPARE(pages, 1);
    QCOMPARE(pdfPageCount(options.outputPath), pages);
    QVERIFY(!QFile::exists(options.outputPath + QStringLiteral(".partial")));
}

void TestReviewNotesPdf::jobCancelLeavesNoFile()
{
    exporter::ExportSpec spec = specForFixture();
    for (qint64 f = 0; f < 60; ++f) {
        annotation::FrameAnnotation frame;
        frame.frame = f;
        frame.items = {stroke(quint64(f + 1))};
        spec.annotations.setFrame(frame);
    }
    QTemporaryDir dir;
    exporter::ReviewNotesOptions options;
    options.outputPath = dir.filePath(QStringLiteral("cancelled.pdf"));
    exporter::ReviewNotesJob job(spec, {}, options);
    QSignalSpy cancelled(&job, &exporter::ReviewNotesJob::cancelled);
    job.start();
    job.cancel();
    job.wait();
    QCoreApplication::processEvents();
    QVERIFY(!QFile::exists(options.outputPath));
    QVERIFY(!QFile::exists(options.outputPath + QStringLiteral(".partial")));
}

void TestReviewNotesPdf::verifyCatchesBrokenFiles()
{
    QTemporaryDir dir;
    exporter::ReviewNotesDocument doc;
    doc.projectName = QStringLiteral("Project");
    QImage picture(320, 180, QImage::Format_RGB32);
    picture.fill(Qt::darkGray);
    doc.rows.append({0, QStringLiteral("00:00:00:00"), picture, {note(1, QStringLiteral("Résumé ✓ 日本"), true)}});
    const QString good = dir.filePath(QStringLiteral("good.pdf"));
    QString error;
    QVERIFY(exporter::ReviewNotesPdfWriter::write(doc, good, &error));
    QVERIFY2(exporter::ReviewNotesPdfWriter::verify(good, &error), qPrintable(error));

    QFile file(good);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    file.close();
    auto broken = [&](const QByteArray& data) {
        const QString path = dir.filePath(QStringLiteral("broken.pdf"));
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        out.write(data);
        out.close();
        QString why;
        return !exporter::ReviewNotesPdfWriter::verify(path, &why) && !why.isEmpty();
    };
    QVERIFY(broken(bytes.left(bytes.size() / 2)));          // truncated
    QVERIFY(broken(QByteArray()));                         // empty
    QVERIFY(broken(QByteArray("hello") + bytes.mid(5)));   // no header
    QByteArray shifted = bytes;
    shifted.insert(bytes.size() / 3, "garbage ");          // objects moved
    QVERIFY(broken(shifted));
    QVERIFY(!exporter::ReviewNotesPdfWriter::verify(dir.filePath(QStringLiteral("missing.pdf")), &error));
}

void TestReviewNotesPdf::writerEmbedsNativePicturesAndSelectableText()
{
    QTemporaryDir dir;
    exporter::ReviewNotesDocument doc;
    doc.projectName = QStringLiteral("Project");
    doc.clipName = QStringLiteral("clip.mov");
    for (const auto size : {QSize(3840, 2160), QSize(1921, 1081), QSize(720, 1920)}) {
        QImage picture(size, QImage::Format_RGB32);
        picture.fill(Qt::darkGray);
        doc.rows.append({0, QStringLiteral("00:00:00:00"), picture,
                         {note(1, QStringLiteral("視線を少し上へ\n2コマ早く"))}});
    }
    QString error;
    int pages = 0;
    const QString path = dir.filePath(QStringLiteral("notes.pdf"));
    QVERIFY2(exporter::ReviewNotesPdfWriter::write(doc, path, &error, &pages), qPrintable(error));
    QCOMPARE(pdfPageCount(path), pages);
    QVERIFY(exporter::ReviewNotesPdfWriter::verify(path, &error));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto bytes = file.readAll();
    file.close();
    QVERIFY(bytes.contains("/FontFile"));
    QVERIFY(bytes.contains("/ToUnicode"));
    QCOMPARE(bytes.count("/Subtype /Image"), 3);
    QVERIFY(exporter::ReviewNotesPdfWriter::verifyBytes(bytes, &error, {QSize(1921, 1081)}));
    QVERIFY(!exporter::ReviewNotesPdfWriter::verifyBytes(bytes, &error, {QSize(1280, 720)}));
    auto noMap = bytes;
    noMap.replace("/ToUnicode", "/NoUnicode"); // preserve all xref offsets
    QVERIFY(!exporter::ReviewNotesPdfWriter::verifyBytes(noMap, &error, {QSize(1921, 1081)}));
    for (const auto& row : std::as_const(doc.rows)) {
        QVERIFY(bytes.contains("/Width " + QByteArray::number(row.image.width())));
        QVERIFY(bytes.contains("/Height " + QByteArray::number(row.image.height())));
    }
    // A bad row cannot silently flatten the page or overwrite a good file.
    doc.rows[0].nativeSize = QSize(1280, 720);
    QVERIFY(!exporter::ReviewNotesPdfWriter::write(doc, path, &error));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), bytes);
    file.close();
    doc.rows[0].nativeSize = {};
    doc.rows[0].notes[0].text = QStringLiteral("1行目\n2行目\n").repeated(90);
    QVERIFY2(exporter::ReviewNotesPdfWriter::write(doc, path, &error, &pages), qPrintable(error));
    QVERIFY(pages >= 4);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll().count("/Subtype /Image"), 3);
}

void TestReviewNotesPdf::pictureCompressionKeepsNativeSamplesAndText()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    exporter::ReviewNotesDocument doc;
    QVERIFY(!doc.losslessImages);
    doc.imagePriority = true;
    // Odd widths exercise the padding in RGB888 scanlines. Use different
    // content on every row, including both sides of a page break.
    for (int i = 0; i < 3; ++i) {
        QImage image(321 + i * 2, 179, QImage::Format_RGB32);
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                image.setPixel(x, y, qRgb(x * 7 + i * 53, y * 5, (x ^ y) * 3));
        doc.rows.append({i, QString(), image, {note(quint64(i + 1), QStringLiteral("輪郭を確認"))}});
    }
    const auto path = dir.filePath(QStringLiteral("compression.pdf"));
    for (const bool lossless : {false, true}) {
        doc.losslessImages = lossless;
        int pages = 0;
        QString error;
        QVERIFY2(exporter::ReviewNotesPdfWriter::write(doc, path, &error, &pages), qPrintable(error));
        QCOMPARE(pages, 2);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto pdf = file.readAll();
        QVERIFY(pdf.contains("/ToUnicode"));
        QCOMPARE(pdf.count("/Subtype /Image"), 3);
        qsizetype at = 0;
        for (const auto& row : std::as_const(doc.rows)) {
            const auto image = pdf.indexOf("/Subtype /Image", at);
            QVERIFY(image >= at);
            const auto stream = pdf.indexOf("\nstream\n", image);
            QVERIFY(stream > image);
            const auto dict = pdf.mid(image, stream - image);
            const auto rgb = row.image.convertToFormat(QImage::Format_RGB888);
            QVERIFY(dict.contains("/Width " + QByteArray::number(rgb.width()) + '\n'));
            QVERIFY(dict.contains("/Height " + QByteArray::number(rgb.height()) + '\n'));
            at = pdf.indexOf("\nendstream\n", stream + 8);
            QVERIFY(at > stream + 8);
            const auto bytes = pdf.mid(stream + 8, at - stream - 8);
            const auto lengthId = dict.mid(dict.indexOf("/Length ")).split(' ').value(1);
            QVERIFY(!lengthId.isEmpty());
            QVERIFY(pdf.mid(at).startsWith("\nendstream\nendobj\n" + lengthId + " 0 obj\n"
                                           + QByteArray::number(bytes.size()) + "\nendobj\n"));
            if (!lossless) {
                QVERIFY(dict.contains("/Filter /DCTDecode"));
                QCOMPARE(QImage::fromData(bytes, "JPEG").size(), rgb.size());
                // Quality 88 luminance quantization and 1x1 sampling for all three components.
                QVERIFY(bytes.contains(QByteArray::fromHex("ffdb0043000403030303020403030304040405060a")));
                const auto sof = bytes.indexOf(QByteArray::fromHex("ffc0001108"));
                QVERIFY(sof >= 0);
                QCOMPARE(bytes.mid(sof + 9, 10), QByteArray::fromHex("03011100021101031101"));
                continue;
            }
            QVERIFY(dict.contains("/Filter /FlateDecode"));
            QVERIFY(dict.contains("/Predictor 15 /Colors 3 /BitsPerComponent 8 /Columns "
                                  + QByteArray::number(rgb.width()) + ' '));
            const int stride = 3 * rgb.width();
            const int size = (stride + 1) * rgb.height();
            QByteArray input(4, '\0');
            qToBigEndian(quint32(size), input.data());
            const auto filtered = qUncompress(input + bytes);
            QCOMPARE(filtered.size(), size);
            QByteArray line(stride, '\0');
            for (int y = 0; y < rgb.height(); ++y) {
                const auto* src = filtered.constData() + y * (stride + 1);
                QCOMPARE(int(src[0]), y == 0 ? 0 : 2);
                for (int x = 0; x < stride; ++x)
                    line[x] = char(uchar(line[x]) + uchar(src[1 + x]));
                QCOMPARE(line, QByteArray(reinterpret_cast<const char*>(rgb.constScanLine(y)), stride));
            }
        }
    }
}

void TestReviewNotesPdf::animationCaptionsMatchCounter()
{
    exporter::ReviewNotesSource source;
    source.spec.sourceA.metadata.frameRate = {24, 1};
    auto& counter = source.counter;
    counter.visible = false; // the caption works even with the image counter off
    counter.leaderFrames = 8;
    QCOMPARE(source.animationLabel(2), QStringLiteral("Leader 3/8"));
    QCOMPARE(source.animationLabel(55), QStringLiteral("048 / 02+00"));
    QVERIFY(counter.markers.change({}, timeline::FootageMarker{56, 48, "C023", true}));
    QCOMPARE(source.animationLabel(56), QStringLiteral("C023  048 / 02+00"));
    timeline::FootageMarker incoming{60, 1, "C024", true};
    incoming.outgoing = timeline::FootageOverlap{2, 52, "C023"};
    QVERIFY(counter.markers.change({}, incoming));
    QCOMPARE(source.animationLabel(60), QStringLiteral("C023  052 / 02+04\nC024  001 / 00+01"));
    QCOMPARE(source.animationLabel(62), QStringLiteral("C024  003 / 00+03"));
    QVERIFY(counter.markers.change({}, timeline::FootageMarker{63, 1, {}, true, true}));
    QCOMPARE(source.animationLabel(63), QStringLiteral("No counter (source frame 64)"));
    for (auto rate : {media::FrameRate{24000, 1001}, media::FrameRate{30000, 1001}}) {
        source.spec.sourceA.metadata.frameRate = rate;
        QCOMPARE(source.animationLabel(60), counter.textAt(60, rate));
    }
    source.spec.sourceA.metadata.frameRate = {};
    QCOMPARE(source.animationLabel(60), QStringLiteral("No counter (source frame 61)"));
}

void TestReviewNotesPdf::counterScalesWithTheVisiblePicture()
{
    review::FootageOverlay overlay;
    timeline::FootageMarker marker{47, 48, "C023", true};
    marker.outgoing = timeline::FootageOverlap{3, 99, "C022"};
    QVERIFY(overlay.markers.change({}, marker));
    const auto bounds = [&overlay](QSize size, QRectF picture = {}) {
        QImage image(size, QImage::Format_RGB32);
        QPainter painter(&image);
        return overlay.paint(painter, picture.isEmpty() ? QRectF(image.rect()) : picture, 47, {24, 1});
    };
    const QSize base(960, 540);
    for (int font : {10, 20, 72}) {
        overlay.fontSize = font;
        for (bool left : {true, false}) {
            overlay.left = left;
            overlay.reserveBurnIn = false;
            const auto low = bounds(base);
            overlay.reserveBurnIn = true;
            const auto normal = bounds(base);
            QVERIFY(!normal.isEmpty() && QRectF(QPointF(), base).contains(normal));
            QVERIFY(normal.bottom() < low.bottom());
            QVERIFY(left ? normal.left() < 20 : normal.right() > 940);
            for (qreal factor : {0.5, 1.25, 2.0}) {
                const auto scaled = bounds(base * factor);
                QCOMPARE(scaled.x() / factor, normal.x());
                QCOMPARE(scaled.y() / factor, normal.y());
                QCOMPARE(scaled.width() / factor, normal.width());
                QCOMPARE(scaled.height() / factor, normal.height());
            }
            QCOMPARE(bounds({1100, 660}, QRectF(70, 60, 960, 540)), normal.translated(70, 60));
            QCOMPARE(bounds(base, QRectF(-200, -170, 1500, 900)), normal);
        }
    }
    overlay.visible = false;
    QVERIFY(bounds(base).isEmpty());
}

void TestReviewNotesPdf::combinedJobPreservesSeparateClips_data()
{
    QTest::addColumn<bool>("landscape");
    QTest::addColumn<int>("pages");
    QTest::newRow("compact") << false << 1;
    QTest::newRow("large images") << true << 2;
}

void TestReviewNotesPdf::combinedJobPreservesSeparateClips()
{
    QFETCH(bool, landscape);
    QFETCH(int, pages);
    auto spec = specForFixture();
    QVERIFY(!spec.sourceA.path.isEmpty());
    annotation::FrameAnnotation frame;
    frame.frame = 8;
    frame.notes = {note(1, QStringLiteral("タイムシートを確認"))};
    spec.annotations.setFrame(frame);
    QVector<exporter::ReviewNotesSource> sources;
    for (int leader : {8, 0, 12}) {
        review::FootageOverlay counter;
        counter.leaderFrames = leader;
        sources.append({spec, counter, QStringLiteral("Cut %1").arg(leader)});
    }
    QTemporaryDir dir;
    exporter::ReviewNotesOptions options;
    options.combineClips = options.animationFrames = options.includeFootage = true;
    options.imagePriority = landscape;
    options.outputPath = dir.filePath(QStringLiteral("combined.pdf"));
    exporter::ReviewNotesJob job(sources, {}, options);
    QSignalSpy completed(&job, &exporter::ReviewNotesJob::completed);
    QSignalSpy failed(&job, &exporter::ReviewNotesJob::failed);
    job.start();
    QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty() || !failed.isEmpty(), 30000);
    QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
    QCOMPARE(completed.first().at(1).toInt(), pages);
    QCOMPARE(pdfPageCount(options.outputPath), pages);
    QFile file(options.outputPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto bytes = file.readAll();
    QCOMPARE(bytes.count("/Subtype /Image"), 3);
    QVERIFY(bytes.contains("/ToUnicode"));
}

void TestReviewNotesPdf::drawnTextIsListedWithoutDuplicatingPictures()
{
    auto spec = specForFixture();
    annotation::FrameAnnotation frame;
    frame.frame = 1;
    annotation::AnnotationItem text;
    text.id = 1;
    text.tool = annotation::AnnotationTool::Text;
    text.points = {{0.1f, 0.1f}};
    text.text = QStringLiteral("チェック\n").repeated(75);
    frame.items = {text};
    spec.annotations.setFrame(frame);
    QTemporaryDir dir;
    for (int mask = 0; mask < 4; ++mask) {
        exporter::ReviewNotesOptions options;
        QVERIFY(options.includeNoteText);
        QVERIFY(!options.includeDrawingText);
        options.outputPath = dir.filePath(QStringLiteral("drawing.pdf"));
        options.includeNoteText = (mask & 1) != 0;
        options.includeDrawingText = (mask & 2) != 0;
        exporter::ReviewNotesJob job(spec, {}, options);
        QSignalSpy completed(&job, &exporter::ReviewNotesJob::completed);
        QSignalSpy failed(&job, &exporter::ReviewNotesJob::failed);
        job.start();
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty() || !failed.isEmpty(), 30000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
        QCOMPARE(completed.first().at(1).toInt() > 1, options.includeDrawingText);
        QFile pdf(options.outputPath);
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QCOMPARE(pdf.readAll().count("/Subtype /Image"), 1);
    }
}

void TestReviewNotesPdf::authorRowsFilterPicturesAndTextTogether()
{
    auto spec = specForFixture();
    annotation::FrameAnnotation mixed;
    mixed.frame = 12;
    auto first = stroke(1);
    first.author = QStringLiteral("A");
    auto second = stroke(2);
    second.author = QStringLiteral("B");
    second.color = Qt::blue;
    for (auto& p : second.points) p.y += 0.35f;
    auto text = stroke(3);
    text.tool = annotation::AnnotationTool::Text;
    text.points = {{0.25f, 0.4f}};
    text.author = first.author;
    text.text = QStringLiteral("Drawing-A");
    mixed.items = {first, second, text};
    mixed.notes = {{4, "Note-A", "A", 123}, {5, "Resolved-B", "B", 456, true}, {6, "Note-C", "C", 789}};
    spec.annotations.setFrame(mixed);
    annotation::FrameAnnotation comments;
    comments.frame = 18;
    comments.notes = {{7, "Comment-Only", "B", 111}, {8, "Anonymous-Only", {}, 222}};
    spec.annotations.setFrame(comments);
    using Job = exporter::ReviewNotesJob;
    using Layout = exporter::ReviewerLayout;
    exporter::ReviewNotesOptions options;
    options.includeResolved = false;
    auto rows = Job::reviewRows(spec.annotations, options);
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[0].items, mixed.items);
    QCOMPARE(rows[0].notes.size(), 2);
    QCOMPARE(rows[1], comments);
    options.reviewerLayout = Layout::SeparateImages;
    rows = Job::reviewRows(spec.annotations, options);
    QCOMPARE(rows.size(), 5);
    QCOMPARE(rows[0].items.size(), 2);
    QCOMPARE(rows[0].notes.size(), 1);
    QCOMPARE(rows[0].notes.first().text, QStringLiteral("Note-A"));
    QCOMPARE(rows[1].items.first(), second);
    QVERIFY(rows[1].notes.isEmpty());
    QVERIFY(rows[2].items.isEmpty());
    QCOMPARE(rows[2].notes.first().text, QStringLiteral("Note-C"));
    QCOMPARE(rows[3].notes.first().text, QStringLiteral("Anonymous-Only"));
    QCOMPARE(rows[4].notes.first().text, QStringLiteral("Comment-Only"));
    options.includeNoteText = false;
    QCOMPARE(Job::reviewRows(spec.annotations, options).size(), 2);
    QCOMPARE(Job::reviewers(spec.annotations, options), QSet<QString>({"A", "B"}));
    options.authors = annotation::AuthorFilter::only("C");
    QVERIFY(Job::reviewRows(spec.annotations, options).isEmpty());
    options.includeNoteText = true;
    QCOMPARE(Job::reviewRows(spec.annotations, options).size(), 1);
    options.authors = annotation::AuthorFilter::only({});
    rows = Job::reviewRows(spec.annotations, options);
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().frame, 18);
    options.authors = {{"C", ""}, false};
    options.includeDrawingText = true;
    options.animationFrames = true;
    options.includeFootage = true;
    options.imagePriority = true;
    options.combineClips = true;
    QTemporaryDir dir;
    const auto target = qEnvironmentVariable("ATK_PROOF_DIR", dir.path());
    for (const auto layout : {Layout::Overlay, Layout::SeparateImages}) {
        const bool separate = layout == Layout::SeparateImages;
        options.reviewerLayout = layout;
        options.outputPath = QDir(target).filePath(separate ? "rows.pdf" : "overlay.pdf");
        exporter::ReviewNotesSource src{spec, {}, QStringLiteral("#001 C001_T1.mov")};
        Job job({src}, {}, options);
        QSignalSpy completed(&job, &Job::completed);
        QSignalSpy failed(&job, &Job::failed);
        job.start();
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty() || !failed.isEmpty(), 30000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
        QFile pdf(options.outputPath);
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        const auto data = pdf.readAll();
        QCOMPARE(data.count("/Subtype /Image"), separate ? 3 : 2);
        QVERIFY(data.contains("/ToUnicode"));
    }
}

void TestReviewNotesPdf::interruptedCombinedJobLeavesDestinationIntact()
{
    auto spec = specForFixture();
    annotation::FrameAnnotation frame;
    frame.frame = 8;
    frame.notes = {note(1, QStringLiteral("open"))};
    spec.annotations.setFrame(frame);
    QTemporaryDir dir;
    exporter::ReviewNotesOptions options;
    options.combineClips = true;
    options.outputPath = dir.filePath(QStringLiteral("existing.pdf"));
    QFile file(options.outputPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("previous");
    file.close();
    enum class Interruption { Missing, Replaced, Cancel };
    for (auto interruption : {Interruption::Missing, Interruption::Replaced, Interruption::Cancel}) {
        const bool cancel = interruption == Interruption::Cancel;
        QVector<exporter::ReviewNotesSource> sources{{spec, {}, QStringLiteral("A")}, {spec, {}, QStringLiteral("B")}};
        if (interruption == Interruption::Missing)
            sources[1].spec.sourceA.path = dir.filePath(QStringLiteral("missing.mov"));
        if (interruption == Interruption::Replaced)
            sources[1].spec.sourceA.metadata.fileIdentity.append('x');
        exporter::ReviewNotesJob job(sources, {}, options);
        QSignalSpy completed(&job, &exporter::ReviewNotesJob::completed);
        QSignalSpy cancelled(&job, &exporter::ReviewNotesJob::cancelled);
        QSignalSpy failed(&job, &exporter::ReviewNotesJob::failed);
        if (cancel) connect(&job, &exporter::ReviewNotesJob::progress, &job, &exporter::ReviewNotesJob::cancel);
        job.start();
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty() || !cancelled.isEmpty() || !failed.isEmpty(), 30000);
        QVERIFY(completed.isEmpty());
        QCOMPARE(cancelled.size(), cancel ? 1 : 0);
        QCOMPARE(failed.size(), cancel ? 0 : 1);
        if (interruption == Interruption::Replaced)
            QVERIFY(failed.first().first().toString().contains(QFileInfo(fixture()).fileName()));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("previous"));
        file.close();
    }
}

// When the chosen PDF cannot be replaced (on Windows: it is open in a viewer,
// often because the last export opened it), the job saves "name (2).pdf".
void TestReviewNotesPdf::jobSavesBesideAFileItCannotReplace()
{
    exporter::ExportSpec spec = specForFixture();
    annotation::FrameAnnotation a;
    a.frame = 10;
    a.items = {stroke(1)};
    spec.annotations.setFrame(a);
    QTemporaryDir dir;
    exporter::ReviewNotesOptions options;
    options.outputPath = dir.filePath(QStringLiteral("notes.pdf"));
    // A directory in the way can never be replaced by a file: stands in for a
    // locked file portably.
    QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("notes.pdf/inside")));
    exporter::ReviewNotesJob job(spec, {}, options);
    QSignalSpy completed(&job, &exporter::ReviewNotesJob::completed);
    QSignalSpy failed(&job, &exporter::ReviewNotesJob::failed);
    job.start();
    QVERIFY(completed.wait(30000) || !failed.isEmpty());
    QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
    const QString saved = completed.first().at(0).toString();
    QCOMPARE(QFileInfo(saved).fileName(), QStringLiteral("notes (2).pdf"));
    QString error;
    QVERIFY(exporter::ReviewNotesPdfWriter::verify(saved, &error));
    QCOMPARE(exporter::numberedSibling(options.outputPath), dir.filePath(QStringLiteral("notes (3).pdf")));
}

// A viewer holding the last PDF open: on Windows the new PDF must not replace
// it (the viewer would show "access denied"); elsewhere replacing is safe.
void TestReviewNotesPdf::jobSavesBesideAFileOpenInAViewer()
{
    exporter::ExportSpec spec = specForFixture();
    annotation::FrameAnnotation a;
    a.frame = 10;
    a.items = {stroke(1)};
    spec.annotations.setFrame(a);
    QTemporaryDir dir;
    exporter::ReviewNotesOptions options;
    options.outputPath = dir.filePath(QStringLiteral("open.pdf"));
    {
        QFile previous(options.outputPath);
        QVERIFY(previous.open(QIODevice::WriteOnly));
        previous.write("%PDF-old");
    }
    QFile viewer(options.outputPath);
    QVERIFY(viewer.open(QIODevice::ReadOnly)); // the "viewer"
#ifdef Q_OS_WIN
    const bool lockedWhileOpen = true;  // Windows refuses an exclusive open
#else
    const bool lockedWhileOpen = false; // open files never block replacement here
#endif
    QCOMPARE(platform::PlatformInfo::isFileOpenElsewhere(options.outputPath), lockedWhileOpen);
    exporter::ReviewNotesJob job(spec, {}, options);
    QSignalSpy completed(&job, &exporter::ReviewNotesJob::completed);
    QSignalSpy failed(&job, &exporter::ReviewNotesJob::failed);
    job.start();
    QVERIFY(completed.wait(30000) || !failed.isEmpty());
    QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
    const QString saved = completed.first().at(0).toString();
#ifdef Q_OS_WIN
    QCOMPARE(QFileInfo(saved).fileName(), QStringLiteral("open (2).pdf"));
    QCOMPARE(viewer.readAll(), QByteArray("%PDF-old")); // the open file was left alone
#else
    QCOMPARE(QFileInfo(saved).fileName(), QStringLiteral("open.pdf"));
#endif
    viewer.close();
    QString error;
    QVERIFY(exporter::ReviewNotesPdfWriter::verify(saved, &error));
    QVERIFY(!platform::PlatformInfo::isFileOpenElsewhere(saved));
    QVERIFY(!platform::PlatformInfo::isFileOpenElsewhere(dir.filePath(QStringLiteral("missing.pdf"))));
}

QTEST_MAIN(TestReviewNotesPdf)
#include "tst_reviewnotespdf.moc"
