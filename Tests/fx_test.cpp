//  Standalone tests for Source/TrackFx.h. No JUCE needed.
//
//    g++ -std=c++17 -O2 -I Source Tests/fx_test.cpp -o fx_test && ./fx_test

#include "TrackFx.h"

#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <random>
#include <vector>

static int failures = 0;
#define CHECK(cond, ...)                                                 \
    do {                                                                 \
        if (!(cond)) {                                                   \
            ++failures;                                                  \
            std::printf("FAIL  line %d  %s  ", __LINE__, #cond);        \
            std::printf(__VA_ARGS__);                                    \
            std::printf("\n");                                           \
        }                                                                \
    } while (0)

constexpr double kSR = 44100.0;
constexpr double kPi = 3.14159265358979323846;

//  Runs a sine through a TrackFx and returns the output level in dB relative to the input
//  level, measured after the filters have settled.
static double gainAt(fx::TrackFx& unit, double freq, double amplitude = 0.25)
{
    unit.reset();
    const int total = static_cast<int>(kSR * 0.6);
    std::vector<float> l(static_cast<size_t>(total)), r;
    for (int i = 0; i < total; ++i)
        l[static_cast<size_t>(i)] = static_cast<float>(amplitude * std::sin(2.0 * kPi * freq * i / kSR));
    r = l;

    unit.process(l.data(), r.data(), total);

    double sum = 0.0;
    int count = 0;
    for (int i = total / 2; i < total; ++i)
    {
        sum += static_cast<double>(l[static_cast<size_t>(i)]) * l[static_cast<size_t>(i)];
        ++count;
    }
    const double rms = std::sqrt(sum / count);
    return 20.0 * std::log10(rms / (amplitude / std::sqrt(2.0)));
}

static void testEqBell()
{
    fx::TrackFxSettings s;
    s.eq[3].freq = 1000.0f;
    s.eq[3].gain = 12.0f;
    s.eq[3].q = 1.0f;

    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);

    const double at1k = gainAt(unit, 1000.0);
    const double at100 = gainAt(unit, 100.0);
    const double at10k = gainAt(unit, 10000.0);
    std::printf("EQ bell +12 dB at 1 kHz: 1k %.2f dB, 100 Hz %.2f dB, 10k %.2f dB\n", at1k, at100, at10k);
    CHECK(std::fabs(at1k - 12.0) < 0.3, "bell centre %.2f", at1k);
    CHECK(std::fabs(at100) < 0.6 && std::fabs(at10k) < 0.6, "bell leaked: %.2f %.2f", at100, at10k);

    //  The curve the editor draws must match what the filter really does.
    const double drawn = fx::eqResponseDb(s, kSR, 1000.0);
    const double drawnOff = fx::eqResponseDb(s, kSR, 2000.0);
    unit.configure(s);
    const double measuredOff = gainAt(unit, 2000.0);
    std::printf("drawn curve: %.2f dB at 1k (measured %.2f), %.2f dB at 2k (measured %.2f)\n", drawn, at1k, drawnOff, measuredOff);
    CHECK(std::fabs(drawn - at1k) < 0.2 && std::fabs(drawnOff - measuredOff) < 0.2, "drawn curve differs from the filter");
}

static void testEqShelves()
{
    fx::TrackFxSettings s;
    s.eq[0].freq = 100.0f;
    s.eq[0].gain = 6.0f;
    s.eq[7].freq = 8000.0f;
    s.eq[7].gain = -9.0f;

    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);

    const double low = gainAt(unit, 25.0);
    const double mid = gainAt(unit, 1000.0);
    const double high = gainAt(unit, 16000.0);
    std::printf("shelves: 25 Hz %.2f dB (+6), 1 kHz %.2f dB (0), 16 kHz %.2f dB (-9)\n", low, mid, high);
    CHECK(std::fabs(low - 6.0) < 0.6, "low shelf %.2f", low);
    CHECK(std::fabs(mid) < 0.4, "shelves changed the middle %.2f", mid);
    CHECK(std::fabs(high + 9.0) < 0.8, "high shelf %.2f", high);
}

static void testFlatEqIsOff()
{
    fx::TrackFxSettings s;
    CHECK(!s.eqActive() && !s.compActive(), "a default track should have no processing");
    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);
    CHECK(!unit.isActive(), "default unit reports itself active");
}

//  With the thresholds at 0 dB and ratio 1 the compressor does nothing, so the four bands
//  must add back up to the input at every frequency.
static void testCrossoverSumsFlat()
{
    fx::TrackFxSettings s;
    s.compOn = true;
    for (auto& b : s.comp)
    {
        b.threshold = 0.0f;
        b.ratio = 1.0f;
    }

    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);

    double worst = 0.0;
    double worstFreq = 0.0;
    for (const double f : { 30.0, 60.0, 100.0, 120.0, 140.0, 300.0, 700.0, 1000.0, 1200.0, 3000.0, 5800.0, 6000.0, 6400.0, 10000.0, 16000.0 })
    {
        const double g = gainAt(unit, f);
        if (std::fabs(g) > worst) { worst = std::fabs(g); worstFreq = f; }
    }
    std::printf("crossover sum: worst deviation from flat %.3f dB (at %.0f Hz)\n", worst, worstFreq);
    CHECK(worst < 0.3, "the bands do not sum flat: %.3f dB at %.0f Hz", worst, worstFreq);
}

static void testCompressionAmount()
{
    //  A 1 kHz sine at -12 dBFS peak sits in band 2 (120 Hz to 1 kHz is band 1... 1 kHz is the
    //  top of band 1, so use 2 kHz, band 2). Threshold -30, ratio 4: 18 dB over, so about
    //  13.5 dB of reduction.
    fx::TrackFxSettings s;
    s.compOn = true;
    for (auto& b : s.comp)
        b.threshold = 0.0f, b.ratio = 1.0f;
    s.comp[2].threshold = -30.0f;
    s.comp[2].ratio = 4.0f;
    s.comp[2].attack = 1.0f;
    s.comp[2].release = 50.0f;

    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);

    const double amplitude = std::pow(10.0, -12.0 / 20.0);
    const double g = gainAt(unit, 2500.0, amplitude);
    const double reduction = unit.gainReductionDb(2);
    std::printf("compressor: 2.5 kHz at -12 dB, threshold -30 ratio 4: level change %.2f dB, meter %.2f dB (expect about -13.5)\n", g, reduction);
    CHECK(g < -11.5 && g > -15.5, "compression amount %.2f", g);
    CHECK(reduction > 11.0 && reduction < 16.0, "meter %.2f", reduction);
}

static void testBandsAreIndependent()
{
    //  Loud low tone and quiet high tone. Only the low band may be turned down.
    fx::TrackFxSettings s;
    s.compOn = true;
    for (auto& b : s.comp)
        b.threshold = 0.0f, b.ratio = 1.0f;
    s.comp[0].threshold = -30.0f;
    s.comp[0].ratio = 10.0f;
    s.comp[0].attack = 1.0f;

    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);

    const int total = static_cast<int>(kSR * 0.8);
    std::vector<float> l(static_cast<size_t>(total)), r;
    for (int i = 0; i < total; ++i)
        l[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(2.0 * kPi * 60.0 * i / kSR) + 0.05 * std::sin(2.0 * kPi * 8000.0 * i / kSR));
    r = l;
    unit.process(l.data(), r.data(), total);

    //  Measure the 8 kHz part with a one-pole high-pass-ish trick: difference of neighbours.
    double high = 0.0, low = 0.0;
    int n = 0;
    for (int i = total / 2; i < total - 1; ++i, ++n)
    {
        const double d = l[static_cast<size_t>(i + 1)] - l[static_cast<size_t>(i)];
        high += d * d;
        low += static_cast<double>(l[static_cast<size_t>(i)]) * l[static_cast<size_t>(i)];
    }
    low = std::sqrt(low / n);
    std::printf("independent bands: low band meter %.1f dB, high band meter %.1f dB, 60 Hz level %.3f (was 0.354)\n",
                unit.gainReductionDb(0), unit.gainReductionDb(3), low);
    CHECK(unit.gainReductionDb(0) > 10.0, "low band not compressed");
    CHECK(unit.gainReductionDb(3) < 0.5, "high band was touched: %.2f", unit.gainReductionDb(3));
    CHECK(low < 0.2, "low tone not turned down");
}

static void testTracksDoNotShare()
{
    //  Two units with different settings must not affect each other.
    fx::TrackFxSettings a, b;
    a.eq[3].gain = 12.0f;
    b.eq[3].gain = -12.0f;

    fx::TrackFx ua, ub;
    ua.prepare(kSR);
    ub.prepare(kSR);
    ua.configure(a);
    ub.configure(b);
    const double ga = gainAt(ua, 800.0), gb = gainAt(ub, 800.0);
    std::printf("two tracks: %.1f dB and %.1f dB\n", ga, gb);
    CHECK(ga > 10.0 && gb < -10.0, "settings leaked between units");
}

static void testSerialisation()
{
    fx::TrackFxSettings s;
    s.eqOn = false;
    s.compOn = true;
    s.eq[2].freq = 432.5f;
    s.eq[2].gain = -7.25f;
    s.eq[2].q = 2.5f;
    s.crossover = { 200.0f, 1500.0f, 7000.0f };
    s.comp[1].threshold = -33.5f;
    s.comp[1].ratio = 6.0f;
    s.comp[2].bypass = true;

    const auto text = fx::toString(s);
    fx::TrackFxSettings back;
    CHECK(fx::fromString(text, back), "could not read back: %s", text.c_str());
    CHECK(back.eqOn == s.eqOn && back.compOn == s.compOn, "flags");
    CHECK(std::fabs(back.eq[2].freq - 432.5f) < 1e-3f && std::fabs(back.eq[2].gain + 7.25f) < 1e-3f, "eq values");
    CHECK(std::fabs(back.crossover[1] - 1500.0f) < 1e-3f && back.comp[2].bypass, "comp values");
    CHECK(std::fabs(back.comp[1].threshold + 33.5f) < 1e-3f, "threshold");

    fx::TrackFxSettings untouched;
    CHECK(!fx::fromString("nonsense", untouched) && !fx::fromString("1 1 1 5", untouched), "bad text accepted");
    std::printf("saved form: %zu characters\n", text.size());
}

static void testSanitise()
{
    fx::TrackFxSettings s;
    s.eq[1].gain = 80.0f;
    s.eq[1].freq = 5.0f;
    s.crossover = { 5000.0f, 100.0f, 200.0f };
    s.comp[0].ratio = 0.1f;
    s.sanitize();
    CHECK(s.eq[1].gain <= 18.0f && s.eq[1].freq >= 20.0f, "eq not clamped");
    CHECK(s.crossover[0] < s.crossover[1] && s.crossover[1] < s.crossover[2], "crossovers not kept in order");
    CHECK(s.comp[0].ratio >= 1.0f, "ratio not clamped");
}

static void testStaysFiniteOnLoudNoise()
{
    fx::TrackFxSettings s;
    s.compOn = true;
    for (auto& band : s.eq) band.gain = 15.0f;
    for (auto& b : s.comp) { b.threshold = -40.0f; b.ratio = 20.0f; b.attack = 0.5f; b.makeup = 12.0f; }

    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    std::vector<float> l(44100), r(44100);
    for (auto& v : l) v = d(rng);
    r = l;
    unit.process(l.data(), r.data(), 44100);
    bool finite = true;
    for (float v : l) finite = finite && std::isfinite(v);
    CHECK(finite, "output went non-finite");
}

static void testCpu()
{
    fx::TrackFxSettings s;
    s.compOn = true;
    for (auto& band : s.eq) band.gain = 4.0f;
    for (auto& b : s.comp) b.threshold = -30.0f, b.ratio = 3.0f;

    fx::TrackFx units[8];
    for (auto& u : units) { u.prepare(kSR); u.configure(s); }

    std::mt19937 rng(9);
    std::uniform_real_distribution<float> d(-0.5f, 0.5f);
    const int block = 512;
    std::vector<float> l(block), r(block);
    const int blocks = static_cast<int>(3.0 * kSR / block);
    const auto t0 = std::chrono::steady_clock::now();
    double sink = 0.0;
    for (int b = 0; b < blocks; ++b)
        for (auto& u : units)
        {
            for (auto& v : l) v = d(rng);
            r = l;
            u.process(l.data(), r.data(), block);
            sink += l[7];
        }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("8 tracks, EQ (8 bands) + 4-band compressor, 3 s of audio: %.3f s of CPU (%.1f%% of real time) [%g]\n", secs, secs / 3.0 * 100.0, sink);
    CHECK(secs < 3.0, "too slow");
}

//  ---- Saturation, echo, reverb ----------------------------------------------------------------

static double binLevel(const std::vector<float>& x, size_t start, int n, double freq)
{
    double re = 0.0, im = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * i / (n - 1));
        const double v = x[start + static_cast<size_t>(i)] * w;
        re += v * std::cos(2.0 * kPi * freq * i / kSR);
        im += v * std::sin(2.0 * kPi * freq * i / kSR);
    }
    return std::sqrt(re * re + im * im) / n;
}

static void testSaturationHarmonics()
{
    fx::TrackFxSettings s;
    s.sat.on = true;
    s.sat.mix = 100.0f;
    s.sat.tone = 20000.0f;

    const int total = 44100;
    auto run = [&](float drive, float warmth)
    {
        s.sat.drive = drive;
        s.sat.warmth = warmth;
        fx::TrackFx unit;
        unit.prepare(kSR);
        unit.configure(s);
        std::vector<float> l(static_cast<size_t>(total)), r;
        for (int i = 0; i < total; ++i)
            l[static_cast<size_t>(i)] = static_cast<float>(0.4 * std::sin(2.0 * kPi * 1000.0 * i / kSR));
        r = l;
        unit.process(l.data(), r.data(), total);
        return l;
    };

    const auto gentle = run(0.0f, 0.0f);
    const auto hot = run(24.0f, 0.0f);
    const auto warm = run(12.0f, 80.0f);

    const auto third = [&](const std::vector<float>& x) { return 20.0 * std::log10(binLevel(x, 20000, 8192, 3000.0) / binLevel(x, 20000, 8192, 1000.0) + 1e-9); };
    const auto second = [&](const std::vector<float>& x) { return 20.0 * std::log10(binLevel(x, 20000, 8192, 2000.0) / binLevel(x, 20000, 8192, 1000.0) + 1e-9); };
    std::printf("saturation: 3rd harmonic %.1f dB at 0 dB drive, %.1f dB at 24 dB drive; 2nd harmonic with warmth %.1f dB (without %.1f)\n",
                third(gentle), third(hot), second(warm), second(hot));
    CHECK(third(hot) > third(gentle) + 12.0, "drive did not add harmonics");
    CHECK(second(warm) > second(hot) + 15.0, "warmth did not add even harmonics");

    float peak = 0.0f;
    for (float v : hot) peak = std::max(peak, std::fabs(v));
    CHECK(peak < 1.3f, "saturated output is not bounded (%.2f)", peak);
}

static void testSaturationAliasing()
{
    //  7 kHz driven hard: its 5th harmonic (35 kHz) folds to 9.1 kHz if nothing prevents it.
    //  The oversampled shaper must show far less there than a plain shaper does.
    const int total = 44100;
    const double gain = std::pow(10.0, 24.0 / 20.0);
    std::vector<float> naive(static_cast<size_t>(total));
    for (int i = 0; i < total; ++i)
        naive[static_cast<size_t>(i)] = static_cast<float>(std::tanh(gain * 0.4 * std::sin(2.0 * kPi * 7000.0 * i / kSR)));

    fx::TrackFxSettings s;
    s.sat.on = true;
    s.sat.drive = 24.0f;
    s.sat.tone = 20000.0f;
    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);
    std::vector<float> l(static_cast<size_t>(total)), r;
    for (int i = 0; i < total; ++i)
        l[static_cast<size_t>(i)] = static_cast<float>(0.4 * std::sin(2.0 * kPi * 7000.0 * i / kSR));
    r = l;
    unit.process(l.data(), r.data(), total);

    const double aliasNaive = 20.0 * std::log10(binLevel(naive, 20000, 8192, 9100.0) / binLevel(naive, 20000, 8192, 7000.0));
    const double aliasOver = 20.0 * std::log10(binLevel(l, 20000, 8192, 9100.0) / binLevel(l, 20000, 8192, 7000.0));
    std::printf("aliasing at 9.1 kHz: plain shaper %.1f dB, oversampled %.1f dB (relative to the tone)\n", aliasNaive, aliasOver);
    CHECK(aliasOver < aliasNaive - 10.0, "oversampling did not reduce aliasing");
}

static void testSaturationDryMixAndLatency()
{
    //  Mix 0 must give back the input, delayed by the filter latency and nothing else.
    fx::TrackFxSettings s;
    s.sat.on = true;
    s.sat.mix = 0.0f;
    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);

    std::vector<float> l(2000, 0.0f), r(2000, 0.0f);
    l[100] = r[100] = 0.5f;
    unit.process(l.data(), r.data(), 2000);
    size_t peak = 0;
    for (size_t i = 0; i < l.size(); ++i) if (std::fabs(l[i]) > std::fabs(l[peak])) peak = i;
    std::printf("saturation dry path: impulse at 100 comes out at %zu (amplitude %.3f)\n", peak, l[peak]);
    CHECK(std::fabs(l[peak] - 0.5f) < 1e-4f, "dry path changed the level");

    //  Wet path at a gentle drive is nearly linear, so its impulse must land on the same sample.
    fx::TrackFxSettings w;
    w.sat.on = true;
    w.sat.mix = 100.0f;
    w.sat.drive = 0.0f;
    w.sat.tone = 20000.0f;
    fx::TrackFx wetUnit;
    wetUnit.prepare(kSR);
    wetUnit.configure(w);
    std::vector<float> a(2000, 0.0f), b(2000, 0.0f);
    a[100] = b[100] = 0.01f;
    wetUnit.process(a.data(), b.data(), 2000);
    size_t wetPeak = 0;
    for (size_t i = 0; i < a.size(); ++i) if (std::fabs(a[i]) > std::fabs(a[wetPeak])) wetPeak = i;
    std::printf("saturation wet path: peak at %zu, dry path peak at %zu\n", wetPeak, peak);
    CHECK(std::llabs(static_cast<long long>(wetPeak) - static_cast<long long>(peak)) <= 1, "wet and dry are out of time with each other");
}

static size_t peakIndex(const std::vector<float>& x, size_t from, size_t to)
{
    size_t best = from;
    for (size_t i = from; i < to; ++i)
        if (std::fabs(x[i]) > std::fabs(x[best])) best = i;
    return best;
}

static void testEchoTiming()
{
    fx::TrackFxSettings s;
    s.echo.on = true;
    s.echo.sync = false;
    s.echo.timeMs = 100.0f;
    s.echo.feedback = 50.0f;
    s.echo.tone = 20000.0f;
    s.echo.pingPong = false;
    s.echo.mix = 100.0f;

    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);
    const int total = 30000;
    std::vector<float> l(static_cast<size_t>(total), 0.0f), r(static_cast<size_t>(total), 0.0f);
    l[10] = r[10] = 1.0f;
    unit.process(l.data(), r.data(), total);

    const size_t first = peakIndex(l, 100, 6000);
    const size_t second = peakIndex(l, first + 500, 14000);
    std::printf("echo 100 ms, feedback 50%%: repeats at %zu and %zu (expect %d and %d), levels %.2f and %.2f\n",
                first, second, 10 + 4410, 10 + 8820, l[first], l[second]);
    CHECK(std::llabs(static_cast<long long>(first) - 4420) <= 3, "first echo at %zu", first);
    CHECK(std::llabs(static_cast<long long>(second) - 8830) <= 3, "second echo at %zu", second);
    CHECK(l[first] > 0.9f && std::fabs(l[second] - 0.5f) < 0.1f, "echo levels %.2f %.2f", l[first], l[second]);
}

static void testEchoSyncFollowsLineLength()
{
    fx::TrackFxSettings s;
    s.echo.on = true;
    s.echo.sync = true;
    s.echo.lines = 2;
    s.echo.feedback = 0.0f;
    s.echo.tone = 20000.0f;
    s.echo.pingPong = false;
    s.echo.mix = 100.0f;

    for (const double line : { 5512.5, 11025.0 })
    {
        fx::TrackFx unit;
        unit.prepare(kSR);
        unit.setLineLength(line);
        unit.configure(s);
        const int total = 60000;
        std::vector<float> l(static_cast<size_t>(total), 0.0f), r(static_cast<size_t>(total), 0.0f);
        l[10] = r[10] = 1.0f;
        unit.process(l.data(), r.data(), total);
        const size_t at = peakIndex(l, 100, 55000);
        std::printf("echo synced to 2 lines of %.0f frames: repeat at %zu (expect %.0f)\n", line, at, 10 + 2 * line);
        CHECK(std::fabs(static_cast<double>(at) - (10 + 2 * line)) < 4.0, "synced echo at %zu", at);
    }
}

static void testEchoPingPong()
{
    fx::TrackFxSettings s;
    s.echo.on = true;
    s.echo.sync = false;
    s.echo.timeMs = 100.0f;
    s.echo.feedback = 80.0f;
    s.echo.tone = 20000.0f;
    s.echo.pingPong = true;
    s.echo.mix = 100.0f;

    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);
    const int total = 20000;
    std::vector<float> l(static_cast<size_t>(total), 0.0f), r(static_cast<size_t>(total), 0.0f);
    l[10] = r[10] = 1.0f;
    unit.process(l.data(), r.data(), total);
    const double firstL = std::fabs(l[peakIndex(l, 4000, 5000)]), firstR = std::fabs(r[peakIndex(r, 4000, 5000)]);
    const double secondL = std::fabs(l[peakIndex(l, 8400, 9400)]), secondR = std::fabs(r[peakIndex(r, 8400, 9400)]);
    std::printf("ping-pong: first repeat L %.2f R %.2f, second repeat L %.2f R %.2f\n", firstL, firstR, secondL, secondR);
    CHECK(firstL > 0.5 && firstR < 0.1, "first repeat should be on the left");
    CHECK(secondR > 0.3 && secondL < 0.1, "second repeat should bounce to the right");
}

static void testReverbDecay()
{
    const auto energy = [](const std::vector<float>& x, size_t from, size_t to)
    {
        double e = 0.0;
        for (size_t i = from; i < to; ++i) e += static_cast<double>(x[i]) * x[i];
        return 10.0 * std::log10(e / static_cast<double>(to - from) + 1e-20);
    };

    double decayShort = 0.0, decayLong = 0.0;
    for (const float size : { 10.0f, 90.0f })
    {
        fx::TrackFxSettings s;
        s.reverb.on = true;
        s.reverb.size = size;
        s.reverb.mix = 100.0f;
        s.reverb.preDelay = 0.0f;
        fx::TrackFx unit;
        unit.prepare(kSR);
        unit.configure(s);
        const int total = static_cast<int>(kSR * 6.0);
        std::vector<float> l(static_cast<size_t>(total), 0.0f), r(static_cast<size_t>(total), 0.0f);
        l[0] = r[0] = 1.0f;
        unit.process(l.data(), r.data(), total);

        bool finite = true;
        for (float v : l) finite = finite && std::isfinite(v);
        CHECK(finite, "reverb produced non-finite values");

        const double early = energy(l, 2000, 6000);
        const double late = energy(l, static_cast<size_t>(kSR * 2.0), static_cast<size_t>(kSR * 2.2));
        const double drop = early - late;
        std::printf("reverb size %.0f%%: level %.1f dB early, %.1f dB at 2 s (falls %.1f dB)\n", size, early, late, drop);
        (size < 50.0f ? decayShort : decayLong) = drop;
    }
    CHECK(decayLong < decayShort - 15.0, "a bigger size should die away more slowly (%.1f vs %.1f dB)", decayLong, decayShort);
    CHECK(decayShort > 25.0, "a small room should be gone by 2 s");
}

static void testReverbMixAndWidth()
{
    {
        fx::TrackFxSettings s;
        s.reverb.on = true;
        s.reverb.mix = 0.0f;
        fx::TrackFx unit;
        unit.prepare(kSR);
        unit.configure(s);
        std::vector<float> l(1000), r(1000);
        for (size_t i = 0; i < l.size(); ++i) l[i] = static_cast<float>(std::sin(i * 0.1));
        r = l;
        const auto copy = l;
        unit.process(l.data(), r.data(), 1000);
        double worst = 0.0;
        for (size_t i = 0; i < l.size(); ++i) worst = std::max(worst, static_cast<double>(std::fabs(l[i] - copy[i])));
        CHECK(worst < 1e-6, "mix 0 changed the signal (%g)", worst);
    }

    for (const float width : { 0.0f, 100.0f })
    {
        fx::TrackFxSettings s;
        s.reverb.on = true;
        s.reverb.mix = 100.0f;
        s.reverb.width = width;
        fx::TrackFx unit;
        unit.prepare(kSR);
        unit.configure(s);
        std::vector<float> l(20000, 0.0f), r(20000, 0.0f);
        l[0] = r[0] = 1.0f;
        unit.process(l.data(), r.data(), 20000);
        double diff = 0.0, level = 0.0;
        for (size_t i = 3000; i < 20000; ++i) { diff += std::fabs(l[i] - r[i]); level += std::fabs(l[i]); }
        std::printf("reverb width %.0f%%: left/right difference is %.0f%% of the level\n", width, 100.0 * diff / level);
        if (width == 0.0f) CHECK(diff / level < 0.01, "width 0 should be mono");
        else CHECK(diff / level > 0.3, "width 100 should be wide");
    }
}

static void testEffectsStayBounded()
{
    fx::TrackFxSettings s;
    s.compOn = true;
    s.sat.on = true; s.sat.drive = 30.0f;
    s.echo.on = true; s.echo.feedback = 95.0f; s.echo.mix = 100.0f;
    s.reverb.on = true; s.reverb.size = 100.0f; s.reverb.mix = 100.0f;
    fx::TrackFx unit;
    unit.prepare(kSR);
    unit.configure(s);
    std::mt19937 rng(3);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    float worst = 0.0f;
    bool finite = true;
    for (int b = 0; b < 400; ++b)
    {
        std::vector<float> l(512), r(512);
        for (auto& v : l) v = d(rng);
        r = l;
        unit.process(l.data(), r.data(), 512);
        for (float v : l) { finite = finite && std::isfinite(v); worst = std::max(worst, std::fabs(v)); }
    }
    std::printf("all effects on, loud noise for 4 s: largest output %.1f\n", worst);
    CHECK(finite, "non-finite output with all effects on");
    CHECK(worst < 40.0f, "output ran away (%.1f)", worst);
}

static void testSerialisationV2AndV1()
{
    fx::TrackFxSettings s;
    s.sat.on = true; s.sat.drive = 14.5f; s.sat.warmth = 33.0f; s.sat.tone = 9000.0f; s.sat.mix = 70.0f; s.sat.output = -3.0f;
    s.echo.on = true; s.echo.sync = false; s.echo.timeMs = 275.0f; s.echo.lines = 5; s.echo.feedback = 62.0f; s.echo.tone = 4000.0f; s.echo.pingPong = false; s.echo.mix = 44.0f;
    s.reverb.on = true; s.reverb.size = 77.0f; s.reverb.damping = 20.0f; s.reverb.preDelay = 33.0f; s.reverb.width = 60.0f; s.reverb.mix = 18.0f;

    fx::TrackFxSettings back;
    CHECK(fx::fromString(fx::toString(s), back), "version 2 text not read");
    CHECK(back.sat.on && std::fabs(back.sat.drive - 14.5f) < 1e-3f && std::fabs(back.sat.output + 3.0f) < 1e-3f, "saturation values");
    CHECK(back.echo.on && !back.echo.sync && !back.echo.pingPong && back.echo.lines == 5 && std::fabs(back.echo.timeMs - 275.0f) < 1e-3f, "echo values");
    CHECK(back.reverb.on && std::fabs(back.reverb.preDelay - 33.0f) < 1e-3f && std::fabs(back.reverb.mix - 18.0f) < 1e-3f, "reverb values");

    //  A track saved before these effects existed (version 1) must still load, with them off.
    fx::TrackFxSettings old;
    old.eq[2].gain = 5.0f;
    std::string v1 = fx::toString(old);
    v1[0] = '1';
    v1 = v1.substr(0, v1.find(" 0 ", v1.size() / 2 + 100) > v1.size() ? v1.size() : v1.size());
    //  Cut the three new blocks off the end: they are 6 + 8 + 6 = 20 values.
    for (int i = 0; i < 20; ++i) v1 = v1.substr(0, v1.rfind(' '));
    fx::TrackFxSettings loaded;
    loaded.sat.on = true;
    CHECK(fx::fromString(v1, loaded), "version 1 text not read: %s", v1.c_str());
    CHECK(std::fabs(loaded.eq[2].gain - 5.0f) < 1e-3f && !loaded.sat.on && !loaded.echo.on && !loaded.reverb.on, "old project should load with the new effects off");
}

static void testFullChainCpu()
{
    fx::TrackFxSettings s;
    s.compOn = true;
    for (auto& band : s.eq) band.gain = 3.0f;
    for (auto& b : s.comp) b.threshold = -30.0f, b.ratio = 3.0f;
    s.sat.on = true; s.echo.on = true; s.reverb.on = true;

    fx::TrackFx units[8];
    for (auto& u : units) { u.prepare(kSR); u.configure(s); }
    std::mt19937 rng(9);
    std::uniform_real_distribution<float> d(-0.5f, 0.5f);
    const int block = 512;
    std::vector<float> l(block), r(block);
    const int blocks = static_cast<int>(3.0 * kSR / block);
    const auto t0 = std::chrono::steady_clock::now();
    double sink = 0.0;
    for (int b = 0; b < blocks; ++b)
        for (auto& u : units)
        {
            for (auto& v : l) v = d(rng);
            r = l;
            u.process(l.data(), r.data(), block);
            sink += l[7];
        }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("8 tracks, every effect on (EQ, saturation, compressor, echo, reverb), 3 s: %.3f s of CPU (%.1f%% of real time) [%g]\n", secs, secs / 3.0 * 100.0, sink);
    CHECK(secs < 3.0, "too slow");
}

static void testPanAndMono()
{
    //  Centre: untouched. Hard left / right: the far side is silent. Mono: both sides equal.
    const int n = 2048;
    auto run = [&](float pan, bool mono, std::vector<float>& l, std::vector<float>& r)
    {
        fx::TrackFxSettings s;
        s.pan = pan;
        s.mono = mono;
        fx::TrackFx unit;
        unit.prepare(kSR);
        unit.configure(s);
        l.assign(n, 0.5f);
        r.assign(n, 0.25f);
        for (int block = 0; block < 4; ++block)     // let the gains settle
            unit.process(l.data() + block * 512, r.data() + block * 512, 512);
    };

    std::vector<float> l, r;
    run(0.0f, false, l, r);
    CHECK(std::fabs(l[n - 1] - 0.5f) < 1e-6f && std::fabs(r[n - 1] - 0.25f) < 1e-6f, "centred pan changed the sound");
    run(-1.0f, false, l, r);
    CHECK(std::fabs(r[n - 1]) < 1e-4f && l[n - 1] > 0.5f, "hard left should silence the right side");
    run(1.0f, false, l, r);
    CHECK(std::fabs(l[n - 1]) < 1e-4f && r[n - 1] > 0.25f, "hard right should silence the left side");
    run(0.0f, true, l, r);
    CHECK(std::fabs(l[n - 1] - r[n - 1]) < 1e-6f && std::fabs(l[n - 1] - 0.375f) < 1e-6f, "mono should average the sides");

    fx::TrackFxSettings s, back;
    s.pan = -0.35f;
    s.mono = true;
    CHECK(fx::fromString(fx::toString(s), back) && std::fabs(back.pan + 0.35f) < 1e-4f && back.mono, "pan / mono not saved");
    std::printf("pan and mono ok\n");
}

int main()
{
    testPanAndMono();
    testFlatEqIsOff();
    testEqBell();
    testEqShelves();
    testCrossoverSumsFlat();
    testCompressionAmount();
    testBandsAreIndependent();
    testTracksDoNotShare();
    testSerialisation();
    testSanitise();
    testStaysFiniteOnLoudNoise();
    testCpu();
    testSaturationHarmonics();
    testSaturationAliasing();
    testSaturationDryMixAndLatency();
    testEchoTiming();
    testEchoSyncFollowsLineLength();
    testEchoPingPong();
    testReverbDecay();
    testReverbMixAndWidth();
    testEffectsStayBounded();
    testSerialisationV2AndV1();
    testFullChainCpu();

    if (failures == 0)
        std::printf("\nALL FX TESTS PASSED\n");
    else
        std::printf("\n%d CHECK(S) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
