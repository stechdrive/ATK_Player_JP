#include "platform/RefreshCadence.h"

#include <QTest>

#include <chrono>
#include <cmath>

using atk::platform::RefreshCadence;
using namespace std::chrono_literals;

namespace {
using Time = RefreshCadence::Time;

auto elapsed(int n, double hz)
{
    return std::chrono::nanoseconds(std::llround(n * 1e9 / hz));
}
} // namespace

class TestRefreshCadence : public QObject {
    Q_OBJECT
private slots:
    void rationalRates_data();
    void rationalRates();
    void followsFractionalDrift();
    void preparedPicturesUseTheNearestRefresh_data();
    void preparedPicturesUseTheNearestRefresh();
    void preparedPicturesTrackSoundThroughDrift();
    void preparedPicturesIgnoreCallbackNoise();
    void lateNotificationDoesNotExposeNextPictureEarly();
    void delayedNotificationsPreserveHolds();
    void jitterDoesNotToggleAtTheBoundary();
    void discontinuitiesAndUntimedPictures();
};

void TestRefreshCadence::rationalRates_data()
{
    QTest::addColumn<double>("rate");
    QTest::addColumn<double>("hz");
    QTest::addColumn<int>("pair");
    QTest::newRow("cinema") << 24.0 << 60.0 << 5;
    QTest::newRow("ntsc") << 24000.0 / 1001 << 60000.0 / 1001 << 5;
    QTest::newRow("half") << 30000.0 / 1001 << 60000.0 / 1001 << 4;
    QTest::newRow("one-to-one") << 60000.0 / 1001 << 60000.0 / 1001 << 2;
    QTest::newRow("pal") << 25.0 << 50.0 << 4;
    QTest::newRow("120Hz") << 24.0 << 120.0 << 10;
    QTest::newRow("144Hz") << 24.0 << 144.0 << 12;
}

void TestRefreshCadence::rationalRates()
{
    QFETCH(double, rate);
    QFETCH(double, hz);
    QFETCH(int, pair);
    RefreshCadence output;
    const auto start = Time{} + 10s;
    QList<int> shown;
    for (int tick = 0; tick < 1000; ++tick) {
        const auto sample = start + elapsed(tick, hz) + (tick % 7 == 1 ? 1ms : 0ms);
        const auto due = start + elapsed(1, hz) / 10 + elapsed(int(shown.size()), rate);
        const bool available = due <= sample;
        const bool ready = output.advance(sample, hz, available ? due : Time{});
        if (available && ready) shown.append(tick);
    }
    QVERIFY(shown.size() > 150);
    for (int i = 2; i < shown.size(); ++i) {
        QCOMPARE(shown[i] - shown[i - 2], pair);
        QVERIFY(shown[i] - shown[i - 1] >= pair / 2);
        QVERIFY(shown[i] - shown[i - 1] <= (pair + 1) / 2);
    }
}

void TestRefreshCadence::followsFractionalDrift()
{
    RefreshCadence output;
    const auto start = Time{} + 5s;
    int frame = 0;
    int previous = 0;
    for (int tick = 0; tick < 30030; ++tick) {
        const auto sample = start + elapsed(tick, 60.0);
        const auto due = start + 1ms + elapsed(frame, 24000.0 / 1001);
        const bool available = due <= sample;
        const bool ready = output.advance(sample, 60.0, available ? due : Time{});
        if (!available || !ready) continue;
        if (frame) QVERIFY(tick - previous == 2 || tick - previous == 3);
        QVERIFY(sample - due < 22ms);
        previous = tick;
        ++frame;
    }
    QCOMPARE(frame, 12000);
}

void TestRefreshCadence::preparedPicturesUseTheNearestRefresh_data()
{
    rationalRates_data();
}

void TestRefreshCadence::preparedPicturesUseTheNearestRefresh()
{
    QFETCH(double, rate);
    QFETCH(double, hz);
    QFETCH(int, pair);
    const auto start = Time{} + 2s;
    const auto period = elapsed(1, hz);
    // A completed picture is already in the presenter when a slot opens.
    for (int phase : {1, 25, 43, 51, 75, 98}) {
        RefreshCadence output;
        QList<int> shown;
        for (int tick = 0; tick < 1200; ++tick) {
            const auto slot = start + elapsed(tick, hz);
            const auto due = start + 2 * period + period * phase / 100
                + elapsed(int(shown.size()), rate);
            if (!output.advance(slot, hz, due, true)) continue;
            const auto error = slot + period - due;
            QVERIFY(error >= -period / 2 - 1us);
            QVERIFY(error <= period / 2 + 1001us);
            shown.append(tick);
        }
        QVERIFY(shown.size() > 150);
        for (int i = 2; i < shown.size(); ++i)
            QCOMPARE(shown.at(i) - shown.at(i - 2), pair);
    }
}

void TestRefreshCadence::preparedPicturesTrackSoundThroughDrift()
{
    RefreshCadence output;
    const auto start = Time{} + 10s;
    constexpr double rate = 24000.0 / 1001;
    constexpr double hz = 59.997;
    const auto period = elapsed(1, hz);
    int frame = 0, previous = 0, repeats = 0, previousGap = 0;
    auto errorSum = 0ns;
    for (int tick = 0; tick < 18000; ++tick) {
        const auto slot = start + elapsed(tick, hz);
        const auto due = start + 32ms + elapsed(frame, rate);
        const auto wake = slot + ((tick % 5 == 3) ? 6ms : 0ms);
        const auto jitter = frame % 3 == 0 ? -100us : 100us;
        if (!output.advance(wake, hz, due + jitter, true)) continue;
        const auto error = slot + period - due;
        QVERIFY(std::chrono::abs(error) < period / 2 + 1300us);
        errorSum += error;
        if (frame) {
            const int gap = tick - previous;
            QVERIFY(gap == 2 || gap == 3);
            if (gap == previousGap) ++repeats;
            previousGap = gap;
        }
        previous = tick;
        ++frame;
    }
    QVERIFY(frame > 7100);
    QVERIFY(std::chrono::abs(errorSum / frame) < 1ms);
    // The rate mismatch requires an occasional extra refresh, never a
    // burst of phase changes as the clocks pass a decision boundary.
    QVERIFY(repeats >= 32 && repeats <= 36);
}

void TestRefreshCadence::preparedPicturesIgnoreCallbackNoise()
{
    RefreshCadence output;
    const auto start = Time{} + 3s;
    const auto period = elapsed(1, 60.);
    for (int i = 0; i < 600; ++i) {
        const auto slot = start + i * period;
        const auto jitter = i % 2 ? 120us : -120us;
        const auto wake = slot + (i % 3 == 2 ? 5ms : 0ms);
        QVERIFY(output.advance(wake, 60., slot + period + period / 2 - 500us + jitter, true));
    }
}

void TestRefreshCadence::lateNotificationDoesNotExposeNextPictureEarly()
{
    // A paint spanning most of one period can delay the free-slot event.
    // The next scan-out is now only a few ms away, not a whole period.
    const auto start = Time{} + 3s;
    const auto p = elapsed(1, 60.);
    for (int missed : {0, 1, 2}) {
        RefreshCadence output;
        QVERIFY(output.advance(start, 60., {}));
        const auto slot = start + (missed + 1) * p;
        const auto due = slot + 38ms;
        QVERIFY(!output.advance(slot + 14ms, 60., due, true));
        QVERIFY(output.advance(slot + p, 60., due, true));
    }
}

void TestRefreshCadence::delayedNotificationsPreserveHolds()
{
    const auto start = Time{} + 3s;
    for (double hz : {60., 120., 144.}) {
        const auto period = elapsed(1, hz);
        const int pair = std::lround(hz / 12.);
        for (int phase : {10, 30, 60, 80}) {
            RefreshCadence output;
            QList<int> shown;
            for (int tick = 0; tick < 1200; ++tick) {
                const auto slot = start + elapsed(tick, hz);
                const auto delay = tick % 17 == 5 ? period * 9 / 10 : 0ns;
                const auto due = start + 2 * period + period * phase / 100
                    + elapsed(int(shown.size()), 24.);
                if (output.advance(slot + delay, hz, due, true)) shown.append(tick);
            }
            QVERIFY(shown.size() > 150);
            for (int i = 2; i < shown.size(); ++i) {
                QCOMPARE(shown.at(i) - shown.at(i - 2), pair);
                const int gap = shown.at(i) - shown.at(i - 1);
                QVERIFY(gap >= pair / 2 && gap <= (pair + 1) / 2);
            }
        }
    }
}

void TestRefreshCadence::jitterDoesNotToggleAtTheBoundary()
{
    RefreshCadence output;
    const auto start = Time{} + 10s;
    for (int tick = 0; tick < 500; ++tick) {
        const auto slot = start + elapsed(tick, 60.0);
        const auto due = slot - 4ms + (tick % 2 ? 500us : -500us);
        const auto wake = slot + (tick % 5 == 3 ? 4ms : 0ms);
        QVERIFY(output.advance(wake, 60.0, due));
    }
}

void TestRefreshCadence::discontinuitiesAndUntimedPictures()
{
    RefreshCadence output;
    const auto start = Time{} + 10s;
    QVERIFY(output.advance(start, 60.0, {}));
    QVERIFY(!output.advance(start + 17ms, 60.0, start + 17ms));
    QVERIFY(output.advance(start + 33ms, 60.0, start + 17ms));
    QVERIFY(output.advance(start + 500ms, 60.0, start + 71ms));
    QVERIFY(output.advance(start + 505ms, 144.0, start + 502ms));
    QVERIFY(output.advance(start + 506ms, 0.0, start + 506ms));
    QVERIFY(output.advance(start + 507ms, 60.0, {}));
}

QTEST_GUILESS_MAIN(TestRefreshCadence)
#include "tst_refreshcadence.moc"
