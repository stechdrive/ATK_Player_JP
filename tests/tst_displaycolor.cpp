#include "ui/ApplicationSettings.h"
#include "ui/ComparisonCompositeWidget.h"
#include "ui/DisplayColor.h"
#include "ui/DisplayTransform.h"
#include "ui/MainWindow.h"
#include "ui/ViewerImagePainter.h"
#include "ui/ViewerWidget.h"

#include <QAction>
#include <QColorSpace>
#include <QDialog>
#include <QMenu>
#include <QPainter>
#include <QRgba64>
#include <QTemporaryDir>
#include <QTest>
#include <QtGui/qrgbafloat.h>
#include <algorithm>
#include <atomic>

using namespace atk;
using media::ReviewCurve;
using media::ReviewSignal;
using media::VideoCurvePolicy;
using platform::DisplayMode;
using platform::DisplayProfile;
using ui::DisplayColor;
using ui::DisplayTransform;

namespace {
QByteArray wideProfile()
{
    return QColorSpace(QColorSpace::DisplayP3).iccProfile();
}

media::VideoFrame frame(int level)
{
    media::VideoFrame result;
    result.frameIndex = 0;
    result.width = 160;
    result.height = 90;
    result.reviewSignal = ReviewSignal::Video;
    result.image = QImage(result.width, result.height, QImage::Format_RGB32);
    result.image.fill(qRgb(level, level, level));
    return result;
}

int centerGray(QWidget& view)
{
    const auto image = view.grab().toImage();
    return qRed(image.pixel(image.rect().center()));
}
} // namespace

class TestDisplayColor : public QObject {
    Q_OBJECT
private slots:
    void profilesAreValidated();
    void preciseDitherKeepsNeutralsAndIntegerCodes();
    void preciseConversionPreservesFractionalInputsThroughIcc();
    void preciseEnlargementDithersAtDeviceResolution();
    void monitorRegionsAreIndependentOfRegistrationAndNames();
    void changedBytesAndMissingProfilesInvalidateOldTransforms();
    void scalingAndFlippingPrecedeDisplayCorrection();
    void fractionalEdgesKeepTheSameSourcePixels();
    void singleOutputEnlargementFiltersBeforeCorrection();
    void automaticCurveFollowsEachSignal();
    void gammaAndComparisonDoNotChangeSourcePixels();
    void windowSettingsSurviveRestart();
};

void TestDisplayColor::profilesAreValidated()
{
    const auto profile = wideProfile();
    auto transform = DisplayTransform::fromIcc(profile);
    QVERIFY(transform);
    for (auto invalid : {QByteArray(), profile.left(128), profile.chopped(1),
                         QByteArray(256, '\0'), QByteArray("not a profile")})
        QVERIFY(!DisplayTransform::fromIcc(invalid));
    auto printer = profile;
    printer.replace(12, 4, "prtr");
    QVERIFY(!DisplayTransform::fromIcc(printer));

    QImage source(8, 4, QImage::Format_RGB32);
    source.fill(Qt::red);
    auto target = source;
    const auto key = source.cacheKey();
    QVERIFY(!DisplayTransform::convert(source, target, QRect(-1, 0, 5, 4), false, transform.get()));
    QVERIFY(DisplayTransform::convert(source, target, QRect(2, 1, 4, 2), false, transform.get()));
    QCOMPARE(source.cacheKey(), key);
    QCOMPARE(source.pixel(2, 1), qRgb(255, 0, 0));
    QCOMPARE(target.pixel(1, 1), source.pixel(1, 1));
    const auto red = target.pixel(2, 1);
    // sRGB red in Display P3, relative colorimetric.
    QVERIFY(qAbs(qRed(red) - 234) <= 1 && qAbs(qGreen(red) - 51) <= 1 && qAbs(qBlue(red) - 35) <= 1);
    QImage padded(12, 4, QImage::Format_RGB32);
    padded.fill(Qt::white);
    QImage view(padded.bits(), 8, 4, padded.bytesPerLine(), QImage::Format_RGB32);
    QVERIFY(DisplayTransform::convert(source, view, source.rect(), false, transform.get()));
    QCOMPARE(padded.pixel(7, 3), red);
    QCOMPARE(padded.pixel(8, 3), qRgb(255, 255, 255));
}

void TestDisplayColor::preciseDitherKeepsNeutralsAndIntegerCodes()
{
    QImage src(256, 32, QImage::Format_RGBX64);
    QImage dst(src.size(), QImage::Format_RGB32);
    for (int y = 0; y < src.height(); ++y) {
        auto* row = reinterpret_cast<QRgba64*>(src.scanLine(y));
        for (int x = 0; x < src.width(); ++x)
            row[x] = QRgba64::fromArgb32(qRgb(x, 255 - x, x));
    }
    auto srgb = DisplayTransform::fromIcc(QColorSpace(QColorSpace::SRgb).iccProfile());
    QVERIFY(srgb);
    const auto key = src.cacheKey();
    QVERIFY(DisplayTransform::convertPrecise(src, dst, dst.rect(), false, srgb.get()));
    QCOMPARE(src.cacheKey(), key);
    for (int y = 0; y < dst.height(); ++y)
        for (int x = 0; x < dst.width(); ++x)
            QCOMPARE(dst.pixel(x, y), qRgb(x, 255 - x, x));

    constexpr quint16 code = 14 * 257 + 99;
    for (int y = 0; y < src.height(); ++y)
        std::fill_n(reinterpret_cast<QRgba64*>(src.scanLine(y)), src.width(),
                    QRgba64::fromRgba64(code, code, code, 65535));
    QVERIFY(DisplayTransform::convertPrecise(src, dst, dst.rect(), false, nullptr));
    int sum = 0;
    for (int y = 0; y < dst.height(); ++y) {
        for (int x = 0; x < dst.width(); ++x) {
            const auto p = dst.pixel(x, y);
            QVERIFY(p == qRgb(14, 14, 14) || p == qRgb(15, 15, 15));
            sum += qGreen(p);
        }
    }
    QVERIFY(qAbs(double(sum) / (dst.width() * dst.height()) - code / 257.) < .001);
    auto again = dst.copy();
    QVERIFY(DisplayTransform::convertPrecise(src, again, dst.rect(), false, nullptr));
    QCOMPARE(again, dst);
    QVERIFY(!DisplayTransform::convertPrecise(dst, dst, dst.rect(), false, nullptr));
    QVERIFY(!DisplayTransform::convertPrecise(src, src, src.rect(), false, nullptr));
    QVERIFY(!DisplayTransform::convertPrecise(src, dst, QRect(-1, 0, 2, 2), false, nullptr));
    QImage wrong(513, 64, QImage::Format_RGB32);
    QVERIFY(!DisplayTransform::convertPrecise(src, wrong, wrong.rect(), false, nullptr));
}

void TestDisplayColor::preciseConversionPreservesFractionalInputsThroughIcc()
{
    const QRgba64 patch = QRgba64::fromRgba64(8830, 4035, 2156, 65535);
    const QRgbaFloat32 input{patch.red() / 65535.f, patch.green() / 65535.f, patch.blue() / 65535.f, 1.f};
    QImage src(32, 32, QImage::Format_RGBX64);
    for (int y = 0; y < src.height(); ++y)
        std::fill_n(reinterpret_cast<QRgba64*>(src.scanLine(y)), src.width(), patch);
    QImage dst(src.size(), QImage::Format_RGB32);
    const auto profile = DisplayTransform::fromIcc(wideProfile());
    QVERIFY(profile);
    for (bool managed : {false, true}) {
        const auto target = managed ? QColorSpace::fromIccProfile(wideProfile()) : QColorSpace(QColorSpace::SRgb);
        for (bool gamma : {false, true}) {
            const auto source = gamma ? QColorSpace(QColorSpace::Primaries::SRgb, 2.4f)
                                      : QColorSpace(QColorSpace::SRgb);
            const auto expected = source.transformationToColorSpace(target).map(input);
            QVERIFY(DisplayTransform::convertPrecise(src, dst, dst.rect(), gamma, managed ? profile.get() : nullptr));
            int r = 0, g = 0, b = 0;
            for (int y = 0; y < dst.height(); ++y) {
                for (int x = 0; x < dst.width(); ++x) {
                    const auto p = dst.pixel(x, y);
                    r += qRed(p);
                    g += qGreen(p);
                    b += qBlue(p);
                }
            }
            const double samples = dst.width() * dst.height();
            QVERIFY(qAbs(r / samples - expected.r * 255.) < .02);
            QVERIFY(qAbs(g / samples - expected.g * 255.) < .02);
            QVERIFY(qAbs(b / samples - expected.b * 255.) < .02);
        }
    }
}

void TestDisplayColor::preciseEnlargementDithersAtDeviceResolution()
{
    QImage src(73, 53, QImage::Format_RGBX64);
    QImage expanded(src.size() * 2, src.format());
    for (int y = 0; y < src.height(); ++y) {
        auto* row = reinterpret_cast<QRgba64*>(src.scanLine(y));
        auto* first = reinterpret_cast<QRgba64*>(expanded.scanLine(2 * y));
        auto* second = reinterpret_cast<QRgba64*>(expanded.scanLine(2 * y + 1));
        for (int x = 0; x < src.width(); ++x) {
            row[x] = QRgba64::fromRgba64(quint16(x * 815), quint16(y * 1193), 2156, 65535);
            first[2 * x] = first[2 * x + 1] = second[2 * x] = second[2 * x + 1] = row[x];
        }
    }
    auto profile = DisplayTransform::fromIcc(wideProfile());
    QVERIFY(profile);
    const QPoint offset(-71, 33);
    QImage expected(expanded.size(), QImage::Format_RGB32);
    QImage actual(expanded.size(), QImage::Format_RGB32);
    QVERIFY(DisplayTransform::convertPrecise(expanded, expected, expected.rect(), false, profile.get(), offset));
    actual.fill(Qt::magenta);
    const QRect middle(3, 5, 128, 86);
    QVERIFY(DisplayTransform::convertPrecise(src, actual, middle, false, profile.get(), offset));
    QCOMPARE(actual.copy(middle), expected.copy(middle));
    for (const auto& area : QRegion(actual.rect()).subtracted(middle)) {
        QCOMPARE(actual.pixel(area.topLeft()), qRgb(255, 0, 255));
        QVERIFY(DisplayTransform::convertPrecise(src, actual, area, false, profile.get(), offset));
    }
    QCOMPARE(actual, expected);
    QImage crop(middle.size(), QImage::Format_RGB32);
    QVERIFY(DisplayTransform::convertPrecise(expanded.copy(middle), crop, crop.rect(), false,
                                              profile.get(), offset + middle.topLeft()));
    QCOMPARE(crop, expected.copy(middle));
}

void TestDisplayColor::monitorRegionsAreIndependentOfRegistrationAndNames()
{
    const auto profile = wideProfile();
    const auto screens = [profile] {
        QList<DisplayProfile> result;
        int i = 0;
        for (auto mode : {DisplayMode::SDR, DisplayMode::Automatic, DisplayMode::HDR, DisplayMode::Unknown}) {
            DisplayProfile out;
            out.device = QString::number(i);
            out.name = QStringLiteral("Identical name");
            out.pixels = QRect(-100, -100 + i++ * 100, 200, 100);
            out.mode = mode;
            out.icc = profile; // ACM must not use this even if registered
            out.registeredProfile = QStringLiteral("custom.icc");
            result.append(out);
        }
        return result;
    };
    DisplayColor manager(true, VideoCurvePolicy::SRgb, this, screens);
    QTRY_COMPARE(manager.outputs().size(), 4);
    QVERIFY(manager.outputs().first().transform);
    for (int n = 1; n < 4; ++n) QVERIFY(!manager.outputs()[n].transform);
    for (int top : {-55, -32, -2, -1, 0, 80, 160}) {
        const auto result = manager.mapping(QRect(-40, top, 80, 84), ReviewCurve::SRgb);
        QCOMPARE(result.regions.size(), top < 0 ? 1 : 0);
        if (top < 0) QCOMPARE(result.regions.first().pixels, QRect(0, 0, 80, -top));
    }
    manager.setEnabled(false);
    QVERIFY(manager.mapping(QRect(-80, -80, 100, 100), ReviewCurve::Gamma24).isEmpty());
    QCOMPARE(manager.curveFor(ReviewSignal::Video, false), ReviewCurve::Default);
}

void TestDisplayColor::changedBytesAndMissingProfilesInvalidateOldTransforms()
{
    std::atomic<int> version{0};
    DisplayColor manager(true, VideoCurvePolicy::SRgb, this, [&] {
        DisplayProfile profile;
        profile.mode = DisplayMode::SDR;
        profile.effectiveProfile = QStringLiteral("same-name.icc");
        const auto rev = version.load();
        if (rev == 0) profile.icc = wideProfile();
        if (rev == 1) profile.icc = QColorSpace(QColorSpace::AdobeRgb).iccProfile();
        return QList<DisplayProfile>{profile};
    });
    QTRY_COMPARE(manager.outputs().size(), 1);
    const auto first = manager.outputs().first().transform;
    QVERIFY(first);
    version.store(1);
    manager.refresh();
    QTRY_VERIFY(manager.outputs().first().transform && manager.outputs().first().transform != first);
    version.store(2);
    manager.refresh();
    manager.refresh();
    QTRY_VERIFY(!manager.outputs().first().transform);
    version.store(0);
    manager.refresh();
    QTRY_VERIFY(manager.outputs().first().transform);
}

void TestDisplayColor::scalingAndFlippingPrecedeDisplayCorrection()
{
    const auto transform = DisplayTransform::fromIcc(wideProfile());
    QVERIFY(transform);
    ui::ViewerImagePainter blitter;
    QImage input(640, 360, QImage::Format_RGB32);
    input.fill(Qt::red);
    {
        QPainter p(&input);
        p.fillRect(320, 0, 320, 360, Qt::green);
    }
    const auto key = input.cacheKey();
    for (qreal ratio : {1.0, 1.25, 1.5, 2.0}) {
        const QSize logical(320, 180);
        const auto size = (QSizeF(logical) * ratio).toSize();
        for (bool flipped : {false, true}) {
            const int seam = size.height() / 2 + 1;
            QImage rendered(size, QImage::Format_RGB32);
            rendered.setDevicePixelRatio(ratio);
            rendered.fill(Qt::black);
            ui::DisplayMapping mapping;
            mapping.regions.append({QRect(0, seam, size.width(), size.height() - seam), transform});
            QPainter p(&rendered);
            blitter.drawForDisplay(p, QRectF(QPointF(), logical), input, ratio / 2, flipped, logical, mapping);
            p.end();
            const int x = flipped ? size.width() * 3 / 4 : size.width() / 4;
            QCOMPARE(rendered.pixel(x, seam - 1), qRgb(255, 0, 0));
            QVERIFY(qAbs(qRed(rendered.pixel(x, seam)) - 234) <= 1);
            QCOMPARE(rendered.pixel(x, seam), rendered.pixel(x, size.height() - 1));
            QCOMPARE(rendered.pixel(size.width() - x, seam - 1), qRgb(0, 255, 0));
            QVERIFY(rendered.pixel(size.width() - x, seam) != qRgb(0, 255, 0));
        }
    }
    QCOMPARE(input.cacheKey(), key);
}

void TestDisplayColor::fractionalEdgesKeepTheSameSourcePixels()
{
    const auto transform = DisplayTransform::fromIcc(wideProfile());
    QVERIFY(transform);
    ui::ViewerImagePainter raw, managed;
    QImage input(640, 360, QImage::Format_RGB32);
    for (int y = 0; y < input.height(); ++y)
        for (int x = 0; x < input.width(); ++x)
            input.setPixel(x, y, qRgb((3 * x + 2 * y) % 255, x % 255, y % 255));

    // Include a 256 x 144 picture at y = 26.5, a fractional device-pixel
    // ratio, a zoomed crop and an exact 1:1 full-screen blit.
    struct View { QSize size; qreal ratio; qreal zoom; };
    for (const View& view : {View{{256, 197}, 1., 0.4}, View{{503, 311}, 1.25, 0.8},
                             View{{513, 267}, 1.5, 2.1375}, View{{512, 288}, 1.25, 1.}}) {
        const auto size = (QSizeF(view.size) * view.ratio).toSize();
        QRectF target(QPointF(), QSizeF(input.size()) * (view.zoom / view.ratio));
        target.moveCenter(QRectF(QPointF(), view.size).center());
        const QRect upper(0, 0, size.width(), size.height() / 2 - 1);
        ui::DisplayMapping mapping;
        mapping.regions.append({upper, transform});
        for (bool flip : {false, true}) {
            QImage expected(size, QImage::Format_RGB32);
            expected.setDevicePixelRatio(view.ratio);
            expected.fill(Qt::black);
            QImage actual = expected;
            QPainter reference(&expected);
            raw.drawForDisplay(reference, target, input, view.zoom, flip, view.size, {});
            reference.end();
            QVERIFY(DisplayTransform::convert(expected, expected, upper, false, transform.get()));
            QPainter output(&actual);
            managed.drawForDisplay(output, target, input, view.zoom, flip, view.size, mapping);
            output.end();
            QCOMPARE(actual, expected);
        }
    }
    QImage coverage(3, 1, QImage::Format_ARGB32_Premultiplied);
    coverage.fill(Qt::transparent);
    coverage.setPixel(1, 0, qPremultiply(qRgba(255, 0, 0, 128)));
    coverage.setPixel(2, 0, qRgb(255, 0, 0));
    QVERIFY(DisplayTransform::convert(coverage, coverage, coverage.rect(), false, transform.get()));
    QCOMPARE(coverage.pixel(0, 0), 0u);
    QCOMPARE(coverage.pixel(1, 0), qPremultiply((coverage.pixel(2, 0) & 0xffffffu) | 0x80000000u));
}

void TestDisplayColor::singleOutputEnlargementFiltersBeforeCorrection()
{
    const auto transform = DisplayTransform::fromIcc(wideProfile());
    QVERIFY(transform);
    // Mixing adjacent dark and bright columns before the nonlinear
    // display transform must give the same result as the raw draw below.
    QImage source(112, 63, QImage::Format_RGB32);
    for (int y = 0; y < source.height(); ++y)
        for (int x = 0; x < source.width(); ++x)
            source.setPixel(x, y, qRgb(x % 2 ? 255 : 0, 4 * y, (x ^ y) * 2));
    const auto key = source.cacheKey();
    const QSize viewport(360, 198);
    const QRectF picture(3.25, -1.75, 355.6, 200.025);
    constexpr qreal ratio = 1.25;
    const qreal zoom = picture.width() * ratio / source.width();
    ui::ViewerImagePainter raw, managed;
    for (bool manual : {false, true}) {
        for (bool flipped : {false, true}) {
            QImage expected((QSizeF(viewport) * ratio).toSize(), QImage::Format_RGB32);
            expected.setDevicePixelRatio(ratio);
            expected.fill(Qt::black);
            QImage actual = expected;
            QPainter reference(&expected);
            raw.drawForDisplay(reference, picture, source, zoom, flipped, viewport, {});
            reference.end();
            QVERIFY(DisplayTransform::convert(expected, expected, expected.rect(),
                                              true, manual ? transform.get() : nullptr));
            ui::DisplayMapping mapping;
            mapping.gamma24 = true;
            if (manual) mapping.regions.append({actual.rect(), transform});
            QPainter painter(&actual);
            managed.drawForDisplay(painter, picture, source, zoom, flipped, viewport, mapping);
            painter.end();
            QCOMPARE(actual, expected);
        }
    }
    QCOMPARE(source.cacheKey(), key);
}

void TestDisplayColor::automaticCurveFollowsEachSignal()
{
    DisplayColor manager(true, VideoCurvePolicy::Auto, this, [] { return QList<DisplayProfile>{}; });
    QCOMPARE(manager.curveFor(ReviewSignal::Bt709, false), ReviewCurve::Gamma24);
    QCOMPARE(manager.curveFor(ReviewSignal::Video, true), ReviewCurve::SRgb);
    QCOMPARE(manager.curveFor(ReviewSignal::SRgb, false), ReviewCurve::SRgb);
    QCOMPARE(manager.curveFor(ReviewSignal::Unsupported, true), ReviewCurve::Default);
    manager.setSourceCurves(ReviewCurve::SRgb, ReviewCurve::Gamma24);
    QCOMPARE(manager.curveFor(ReviewSignal::Bt709, false), ReviewCurve::SRgb);
    QCOMPARE(manager.defaultFor(ReviewSignal::Bt709), ReviewCurve::Gamma24);
    QCOMPARE(manager.curveFor(ReviewSignal::Video, true), ReviewCurve::Gamma24);
    QCOMPARE(manager.curveFor(ReviewSignal::Unsupported, true), ReviewCurve::Default);
    manager.setSourceCurves(ReviewCurve::Default, ReviewCurve::Default);
    QCOMPARE(manager.curveFor(ReviewSignal::Bt709, true), ReviewCurve::Gamma24);
    manager.setEnabled(false);
    QCOMPARE(manager.curveFor(ReviewSignal::Bt709, true), ReviewCurve::Default);
    manager.setEnabled(true);
    manager.setDefaultCurve(VideoCurvePolicy::SRgb);
    QCOMPARE(manager.curveFor(ReviewSignal::Bt709, true), ReviewCurve::SRgb);
}

void TestDisplayColor::gammaAndComparisonDoNotChangeSourcePixels()
{
    DisplayColor manager(true, VideoCurvePolicy::Gamma24, this, [] { return QList<DisplayProfile>{}; });
    QCOMPARE(manager.curveFor(ReviewSignal::SRgb, false), ReviewCurve::SRgb);
    QCOMPARE(manager.curveFor(ReviewSignal::Video, false), ReviewCurve::Gamma24);
    QCOMPARE(manager.curveFor(ReviewSignal::Unsupported, false), ReviewCurve::Default);
    const auto a = frame(128), b = frame(121);
    const auto key = a.image.cacheKey();
    ui::ViewerWidget viewer;
    viewer.resize(320, 180);
    viewer.setDisplayColor(&manager);
    viewer.setFrame(a);
    viewer.show();
    viewer.fitImage();
    QCOMPARE(centerGray(viewer), 121);
    viewer.setAnnotateMode(true);
    QCOMPARE(centerGray(viewer), 121);
    manager.setSourceCurves(ReviewCurve::SRgb, ReviewCurve::Default);
    QCOMPARE(centerGray(viewer), 128);
    manager.setSourceCurves(ReviewCurve::Gamma24, ReviewCurve::SRgb);
    QCOMPARE(centerGray(viewer), 121);

    ui::ComparisonCompositeWidget composite;
    composite.resize(320, 180);
    composite.setDisplayColor(&manager);
    composite.setFrameA(a);
    composite.setFrameB(b);
    composite.setMode(playback::CompareLayout::Difference);
    composite.show();
    composite.fitImage();
    QCOMPARE(centerGray(composite), 0);
    manager.setEnabled(false);
    QCOMPARE(centerGray(composite), 7);
    QCOMPARE(centerGray(viewer), 128);
    manager.setEnabled(true);
    QCOMPARE(centerGray(composite), 0);
    auto hdr = b;
    hdr.reviewSignal = ReviewSignal::Unsupported;
    QVERIFY(composite.supportsDisplayCorrection());
    composite.setFrameB(hdr);
    QVERIFY(!composite.supportsDisplayCorrection());
    QCOMPARE(centerGray(composite), 7);
    QCOMPARE(a.image.cacheKey(), key);
    QCOMPARE(a.image.pixel(0, 0), qRgb(128, 128, 128));
}

void TestDisplayColor::windowSettingsSurviveRestart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("settings.ini"));
    {
        ui::MainWindow window(path);
        auto* menu = window.findChild<QMenu*>(QStringLiteral("DisplayColorMenu"));
        if (!platform::hasDisplayProfiles) {
            QVERIFY(!menu);
            return;
        }
        QVERIFY(menu);
        auto action = [menu](const char* id) { return menu->findChild<QAction*>(QString::fromLatin1(id)); };
        QVERIFY(action("DisplayColorAuto") && action("DisplayColorAuto")->isChecked());
        QVERIFY(action("DefaultVideoSRgb") && action("DefaultVideoSRgb")->isChecked());
        QVERIFY(action("DefaultVideoGamma24") && action("DisplayColorOff") && action("DisplayProfileStatus"));
        action("DefaultVideoGamma24")->trigger();
        action("DisplayColorOff")->trigger();
        menu->aboutToShow();
        auto* defaultMenu = menu->findChild<QMenu*>(QStringLiteral("DefaultVideoCurve"));
        QVERIFY(defaultMenu && !defaultMenu->isEnabled());
        action("DisplayProfileStatus")->trigger();
        auto* status = window.findChild<QDialog*>(QStringLiteral("DisplayProfileDialog"));
        QVERIFY(status && status->isVisible());
        status->close();
    }
    {
        const ui::ApplicationSettings settings(path);
        QVERIFY(!settings.displayColorEnabled());
        QCOMPARE(settings.defaultVideoCurve(), VideoCurvePolicy::Gamma24);
    }
    {
        ui::MainWindow window(path);
        auto* automatic = window.findChild<QAction*>(QStringLiteral("DefaultVideoAuto"));
        QVERIFY(automatic && !automatic->isChecked());
        window.findChild<QAction*>(QStringLiteral("DisplayColorAuto"))->trigger();
        automatic->trigger();
    }
    const ui::ApplicationSettings settings(path);
    QVERIFY(settings.displayColorEnabled());
    QCOMPARE(settings.defaultVideoCurve(), VideoCurvePolicy::Auto);
}

QTEST_MAIN(TestDisplayColor)
#include "tst_displaycolor.moc"
