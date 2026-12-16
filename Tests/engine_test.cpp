//  Standalone tests for Source/TrackerEngine.h. No JUCE needed.
//
//    g++ -std=c++17 -O2 -I Source Tests/engine_test.cpp -o engine_test && ./engine_test
//
//  (MSVC: cl /std:c++17 /O2 /EHsc /I Source Tests\engine_test.cpp)

#include "TrackerEngine.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static int failures = 0;
#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (!(cond)) {                                                \
            ++failures;                                               \
            std::printf("FAIL  %s:%d  %s  ", __FILE__, __LINE__, #cond); \
            std::printf(__VA_ARGS__);                                 \
            std::printf("\n");                                        \
        }                                                             \
    } while (0)

constexpr double kSR = 44100.0;
constexpr double kPi = 3.14159265358979323846;

struct Buf
{
    std::vector<float> l, r;
    ft::SampleSource src() const
    {
        ft::SampleSource s;
        s.left = l.data();
        s.right = r.data();
        s.frames = static_cast<int>(l.size());
        s.sampleRate = kSR;
        return s;
    }
};

static Buf makeSine(double hz, double seconds)
{
    Buf b;
    const int n = static_cast<int>(seconds * kSR);
    b.l.resize(static_cast<size_t>(n));
    b.r.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i)
        b.l[static_cast<size_t>(i)] = b.r[static_cast<size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * hz * i / kSR));
    return b;
}

static Buf makeNoise(double seconds)
{
    Buf b;
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    const int n = static_cast<int>(seconds * kSR);
    b.l.resize(static_cast<size_t>(n));
    b.r.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i)
    {
        b.l[static_cast<size_t>(i)] = d(rng) * 0.5f;
        b.r[static_cast<size_t>(i)] = d(rng) * 0.5f;
    }
    return b;
}

static ft::NoteParams makeNote(const Buf& b, double pitch = 0.0, bool loop = true)
{
    ft::NoteParams p;
    p.src = b.src();
    p.regionStart = p.sliceStart = 0;
    p.regionEnd = p.sliceEnd = static_cast<int>(b.l.size());
    p.hostSampleRate = kSR;
    p.pitchSemis = pitch;
    p.loop = loop;
    p.slicePoints[0] = 0.0f;
    p.slicePoints[1] = 1.0f;
    p.slicePointCount = 2;
    return p;
}

//  Dominant frequency of a mono block, via the same FFT the stretcher uses.
static double dominantHz(const std::vector<float>& x, size_t start, int log2n)
{
    ft::StretchTables t;
    t.prepare();
    const auto& sz = t.size(log2n);
    std::vector<float> re(static_cast<size_t>(sz.n)), im(static_cast<size_t>(sz.n), 0.0f);
    for (int i = 0; i < sz.n; ++i)
        re[static_cast<size_t>(i)] = x[start + static_cast<size_t>(i)] * sz.window[static_cast<size_t>(i)];
    ft::fftTransform(sz, re.data(), im.data(), false);
    int best = 1;
    float bestMag = 0.0f;
    for (int k = 1; k < sz.n / 2; ++k)
    {
        const float m = re[static_cast<size_t>(k)] * re[static_cast<size_t>(k)] + im[static_cast<size_t>(k)] * im[static_cast<size_t>(k)];
        if (m > bestMag) { bestMag = m; best = k; }
    }
    return best * kSR / sz.n;
}

static double rms(const std::vector<float>& x, size_t a, size_t b)
{
    double s = 0.0;
    for (size_t i = a; i < b; ++i) s += static_cast<double>(x[i]) * x[i];
    return std::sqrt(s / static_cast<double>(b - a));
}

//  Drives one track the way the processor does: rows of `framesPerLine`, six ticks each.
struct Rig
{
    ft::StretchTables tables;
    ft::TrackEngine track;
    double framesPerLine = 5512.5;      // 120 bpm, 4 lines per beat
    std::vector<float> out;

    Rig() { tables.prepare(); track.prepare(&tables); }

    ft::CommandExtras extras;

    void row(bool hasNote, const ft::NoteParams& p, int cmd = 0, int x = 0, int y = 0,
             double glideTarget = 0.0, bool hasGlide = false, int lines = 1)
    {
        track.setTiming(framesPerLine);
        track.processRow(hasNote, p, cmd, x, y, extras, framesPerLine, glideTarget, hasGlide);
        extras = ft::CommandExtras();
        track.tick(0);
        const double framesPerTick = framesPerLine / ft::kTicksPerLine;
        int tick = 0;
        const int total = static_cast<int>(framesPerLine * lines);
        for (int i = 0; i < total; ++i)
        {
            if (tick + 1 < ft::kTicksPerLine && i >= (tick + 1) * framesPerTick)
            {
                ++tick;
                track.tick(tick);
            }
            float l = 0.0f, r = 0.0f;
            track.render(1.0f, l, r);
            out.push_back(l);
        }
    }
};

static void testFftRoundTrip()
{
    ft::StretchTables t;
    t.prepare();
    const auto& sz = t.size(12);
    std::vector<float> re(static_cast<size_t>(sz.n)), im(static_cast<size_t>(sz.n), 0.0f), orig;
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    for (auto& v : re) { v = d(rng); orig.push_back(v); }
    ft::fftTransform(sz, re.data(), im.data(), false);
    ft::fftTransform(sz, re.data(), im.data(), true);
    double err = 0.0;
    for (size_t i = 0; i < re.size(); ++i) err = std::max(err, static_cast<double>(std::fabs(re[i] / sz.n - orig[i])));
    CHECK(err < 1e-4, "fft round trip error %g", err);
    std::printf("fft round trip max error: %g\n", err);
}

static void testStretchPreservesPitchAndLevel()
{
    const auto sine = makeSine(440.0, 1.0);
    ft::StretchTables tables;
    tables.prepare();
    ft::Stretcher st;
    st.allocate();
    st.start(&tables, 14, sine.src(), 0, static_cast<int>(sine.l.size()), true, false, 0.0, 1.0, 7u);
    st.setStretch(8.0, false);

    std::vector<float> out;
    for (int i = 0; i < static_cast<int>(8.0 * kSR); ++i)
    {
        float l, r;
        st.render(l, r);
        CHECK(std::isfinite(l) && std::isfinite(r), "non-finite output at %d", i);
        out.push_back(l);
    }

    const double hz = dominantHz(out, static_cast<size_t>(4 * kSR), 14);
    const double level = rms(out, static_cast<size_t>(2 * kSR), static_cast<size_t>(7 * kSR));
    const double expected = 0.5 / std::sqrt(2.0);
    std::printf("stretch 8x of 440 Hz sine: dominant %.1f Hz, rms %.4f (input rms %.4f)\n", hz, level, expected);
    CHECK(std::fabs(hz - 440.0) < 8.0, "pitch drifted: %.1f Hz", hz);
    CHECK(level > expected * 0.8 && level < expected * 1.2, "level off: %.4f vs %.4f", level, expected);
}

static void testStretchOnNoiseLevel()
{
    const auto noise = makeNoise(2.0);
    ft::StretchTables tables;
    tables.prepare();
    ft::Stretcher st;
    st.allocate();
    st.start(&tables, 13, noise.src(), 0, static_cast<int>(noise.l.size()), true, false, 0.0, 1.0, 9u);
    st.setStretch(4.0, false);
    std::vector<float> out;
    for (int i = 0; i < static_cast<int>(6.0 * kSR); ++i)
    {
        float l, r;
        st.render(l, r);
        out.push_back(l);
    }
    const double inRms = rms(noise.l, 0, noise.l.size());
    const double outRms = rms(out, static_cast<size_t>(1 * kSR), static_cast<size_t>(5 * kSR));
    std::printf("noise level: in %.4f out %.4f (ratio %.3f)\n", inRms, outRms, outRms / inRms);
    CHECK(outRms / inRms > 0.85 && outRms / inRms < 1.15, "level ratio %.3f", outRms / inRms);
}

static void testStretchLengthOneShot()
{
    const auto sine = makeSine(220.0, 0.5);
    ft::StretchTables tables;
    tables.prepare();
    ft::Stretcher st;
    st.allocate();
    st.start(&tables, 13, sine.src(), 0, static_cast<int>(sine.l.size()), false, false, 0.0, 1.0, 3u);
    st.setStretch(10.0, false);
    int frames = 0;
    while (!st.isFinished() && frames < static_cast<int>(60 * kSR))
    {
        float l, r;
        st.render(l, r);
        ++frames;
    }
    const double seconds = frames / kSR;
    std::printf("0.5 s one-shot at 10x lasted %.2f s\n", seconds);
    CHECK(seconds > 4.5 && seconds < 7.5, "one-shot length %.2f s", seconds);
}

static void testFreeze()
{
    auto sine = makeSine(330.0, 1.0);
    ft::StretchTables tables;
    tables.prepare();
    ft::Stretcher st;
    st.allocate();
    st.start(&tables, 13, sine.src(), 0, static_cast<int>(sine.l.size()), false, false, 22050.0, 1.0, 5u);
    st.setStretch(1.0, true);
    std::vector<float> out;
    for (int i = 0; i < static_cast<int>(10.0 * kSR); ++i)
    {
        float l, r;
        st.render(l, r);
        out.push_back(l);
    }
    CHECK(!st.isFinished(), "freeze ended");
    CHECK(rms(out, static_cast<size_t>(8 * kSR), static_cast<size_t>(9 * kSR)) > 0.2, "freeze went silent");
    std::printf("freeze: still sounding after 10 s, 330 Hz -> %.1f Hz\n", dominantHz(out, static_cast<size_t>(8 * kSR), 13));
}

static void testPitchCorrect()
{
    //  Note 12 semitones up should read twice as fast: 220 -> 440 Hz.
    const auto sine = makeSine(220.0, 1.0);
    Rig rig;
    rig.row(true, makeNote(sine, 12.0), 0, 0, 0, 0.0, false, 4);
    const double hz = dominantHz(rig.out, 4000, 13);
    std::printf("+12 semitones on 220 Hz: %.1f Hz\n", hz);
    CHECK(std::fabs(hz - 440.0) < 12.0, "pitch %.1f", hz);
}

static void testMonophonic()
{
    //  Second note must replace the first; after the fade only the new pitch sounds.
    const auto a = makeSine(220.0, 1.0);
    const auto b = makeSine(660.0, 1.0);
    Rig rig;
    rig.row(true, makeNote(a), 0, 0, 0, 0.0, false, 1);
    rig.row(true, makeNote(b), 0, 0, 0, 0.0, false, 1);
    const size_t start = static_cast<size_t>(rig.framesPerLine) + 600;
    const double hz = dominantHz(rig.out, start, 12);
    std::printf("after second note: %.1f Hz (expect ~660)\n", hz);
    CHECK(std::fabs(hz - 660.0) < 25.0, "old note still sounding: %.1f Hz", hz);
}

static void testDelayAndCut()
{
    const auto sine = makeSine(440.0, 1.0);
    {
        Rig rig;
        rig.row(true, makeNote(sine), ft::kDelay, 3, 0, 0.0, false, 1);   // half way into the row
        size_t first = 0;
        while (first < rig.out.size() && std::fabs(rig.out[first]) < 1e-6f) ++first;
        const double expected = rig.framesPerLine * 3.0 / 6.0;
        std::printf("D03: first sound at frame %zu (expect ~%.0f)\n", first, expected);
        CHECK(std::fabs(static_cast<double>(first) - expected) < 400.0, "delay timing %zu", first);
    }
    {
        Rig rig;
        rig.row(true, makeNote(sine), ft::kCut, 2, 0, 0.0, false, 1);     // a third of the way
        size_t last = 0;
        for (size_t i = 0; i < rig.out.size(); ++i)
            if (std::fabs(rig.out[i]) > 1e-4f) last = i;
        const double expected = rig.framesPerLine * 2.0 / 6.0;
        std::printf("C02: last sound at frame %zu (expect ~%.0f + 64 fade)\n", last, expected);
        CHECK(std::fabs(static_cast<double>(last) - expected) < 400.0, "cut timing %zu", last);
    }
}

static void testCutOnEmptyRowIsNoteOff()
{
    const auto sine = makeSine(440.0, 1.0);
    Rig rig;
    rig.row(true, makeNote(sine), 0, 0, 0, 0.0, false, 1);
    ft::NoteParams none;
    rig.row(false, none, ft::kCut, 0, 0, 0.0, false, 2);
    const size_t tailStart = static_cast<size_t>(rig.framesPerLine) + 400;
    CHECK(rms(rig.out, tailStart, rig.out.size()) < 1e-4, "C00 on an empty row did not stop the note");
}

static void testSlideChangesPitchAndStays()
{
    const auto sine = makeSine(220.0, 1.0);
    Rig rig;
    rig.row(true, makeNote(sine), 0, 0, 0, 0.0, false, 1);
    const double before = dominantHz(rig.out, 1000, 12);
    ft::NoteParams none;
    rig.row(false, none, ft::kSlideUp, 0x2, 0x0, 0.0, false, 1);    // 0x20/32 = 1 semitone per tick
    rig.row(false, none, 0, 0, 0, 0.0, false, 1);                   // slide stops, pitch stays
    const double after = dominantHz(rig.out, rig.out.size() - 5000, 12);
    const double expectedRatio = std::exp2(5.0 / 12.0);             // 5 ticks of +1 semitone
    std::printf("slide up: %.1f Hz -> %.1f Hz (ratio %.3f, expect %.3f)\n", before, after, after / before, expectedRatio);
    CHECK(std::fabs(after / before - expectedRatio) < 0.06, "slide ratio %.3f", after / before);
}

static double zeroCrossHz(const std::vector<float>& x, size_t a, size_t b)
{
    int crossings = 0;
    for (size_t i = a + 1; i < b; ++i)
        if ((x[i - 1] < 0.0f) != (x[i] < 0.0f)) ++crossings;
    return crossings / 2.0 / (static_cast<double>(b - a) / kSR);
}

static void testArpeggioUsesTicks()
{
    const auto sine = makeSine(220.0, 1.0);
    Rig rig;
    rig.row(true, makeNote(sine), ft::kArpeggio, 12, 0, 0.0, false, 1);   // ticks: root, +12, root, root, +12, root
    const size_t tick = static_cast<size_t>(rig.framesPerLine / 6.0);
    const double t0 = zeroCrossHz(rig.out, 100, tick - 100);
    const double t1 = zeroCrossHz(rig.out, tick + 100, 2 * tick - 100);
    const double t2 = zeroCrossHz(rig.out, 2 * tick + 100, 3 * tick - 100);
    const double t4 = zeroCrossHz(rig.out, 4 * tick + 100, 5 * tick - 100);
    std::printf("arp ticks 0,1,2,4: %.0f %.0f %.0f %.0f Hz\n", t0, t1, t2, t4);
    CHECK(std::fabs(t0 - 220.0) < 45.0 && std::fabs(t1 - 440.0) < 60.0, "tick 0/1 wrong");
    CHECK(std::fabs(t2 - 220.0) < 45.0 && std::fabs(t4 - 440.0) < 60.0, "tick 2/4 wrong");
}

static void testRollAndRetrigger()
{
    //  A decaying click so a restart is visible as a jump in level.
    Buf b;
    b.l.resize(44100);
    b.r.resize(44100);
    for (size_t i = 0; i < b.l.size(); ++i)
        b.l[i] = b.r[i] = static_cast<float>(std::exp(-static_cast<double>(i) / 800.0));
    auto count = [](const std::vector<float>& o)
    {
        int hits = 0;
        for (size_t i = 1; i < o.size(); ++i)
            if (o[i] > o[i - 1] + 0.3f) ++hits;
        return hits;
    };

    {
        Rig rig;
        auto p = makeNote(b, 0.0, false);
        rig.row(true, p, ft::kRoll, 4, 1, 0.0, false, 1);
        const int hits = count(rig.out);
        std::printf("roll 4 per row: %d restarts (expect 3 after the first hit)\n", hits);
        CHECK(hits >= 3 && hits <= 4, "roll restarts %d", hits);
    }
    {
        Rig rig;
        auto p = makeNote(b, 0.0, false);
        rig.row(true, p, ft::kRetrigger, 2, 0, 0.0, false, 1);               // every 2 ticks -> ticks 2 and 4
        const int hits = count(rig.out);
        std::printf("retrigger every 2 ticks: %d restarts (expect 2)\n", hits);
        CHECK(hits == 2, "retrigger restarts %d", hits);
    }
}

static void testReverse()
{
    Buf ramp;
    ramp.l.resize(20000);
    ramp.r.resize(20000);
    for (size_t i = 0; i < ramp.l.size(); ++i)
        ramp.l[i] = ramp.r[i] = static_cast<float>(i) / 20000.0f;
    Rig rig;
    auto p = makeNote(ramp, 0.0, false);
    rig.row(true, p, ft::kReverse, 0, 1, 0.0, false, 1);
    CHECK(rig.out[10] > 0.9f, "reverse did not start at the end (%.3f)", rig.out[10]);
    CHECK(rig.out[3000] < rig.out[10], "reverse is not descending");
}

static void testSampleOffset()
{
    Buf ramp;
    ramp.l.resize(20000);
    ramp.r.resize(20000);
    for (size_t i = 0; i < ramp.l.size(); ++i)
        ramp.l[i] = ramp.r[i] = static_cast<float>(i) / 20000.0f;
    Rig rig;
    rig.row(true, makeNote(ramp, 0.0, false), ft::kSampleOffset, 8, 0, 0.0, false, 1);   // 0x80 -> halfway
    CHECK(rig.out[5] > 0.45f && rig.out[5] < 0.55f, "offset start %.3f", rig.out[5]);
}

static void testStretchThroughRowCommand()
{
    //  S28 (= 40/20 -> 2^2 = 4x) on a note; sound must continue well past the 0.5 s sample.
    const auto sine = makeSine(330.0, 0.5);
    Rig rig;
    rig.row(true, makeNote(sine, 0.0, false), ft::kStretch, 2, 8, 0.0, false, 1);
    rig.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 6);                 // 7 rows ~ 0.9 s... keep going
    for (int i = 0; i < 8; ++i)
        rig.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 1);
    const size_t at = static_cast<size_t>(1.5 * kSR);
    std::printf("S28 on a 0.5 s sample: level at 1.5 s = %.4f, %.1f Hz\n", rms(rig.out, at, at + 4000), dominantHz(rig.out, at, 12));
    CHECK(rms(rig.out, at, at + 4000) > 0.05, "stretched note ended early");
    CHECK(std::fabs(dominantHz(rig.out, at, 12) - 330.0) < 15.0, "stretched pitch wrong");
}

static void testStretchSwitchIsClickFree()
{
    const auto sine = makeSine(220.0, 3.0);
    Rig rig;
    rig.row(true, makeNote(sine), 0, 0, 0, 0.0, false, 3);
    const size_t before = rig.out.size();
    rig.row(false, ft::NoteParams {}, ft::kStretch, 3, 0, 0.0, false, 3);       // S30 -> 48 -> 5.3x
    rig.row(false, ft::NoteParams {}, ft::kStretch, 0, 0, 0.0, false, 3);       // back to normal
    double biggest = 0.0;
    for (size_t i = before - 5; i + 1 < rig.out.size(); ++i)
        biggest = std::max(biggest, static_cast<double>(std::fabs(rig.out[i + 1] - rig.out[i])));
    std::printf("largest sample-to-sample step across stretch on/off: %.3f\n", biggest);
    CHECK(biggest < 0.2, "stretch switch clicked (%.3f)", biggest);
    CHECK(std::isfinite(biggest), "non-finite");
}

static void testEffectsDoNotLeakToNextNote()
{
    //  Short non-looping noise burst. Stretched it rings for seconds; plain it ends in 0.2 s.
    auto burst = makeNoise(0.2);
    auto n = makeNote(burst, 0.0, false);
    {
        Rig rig;
        rig.row(true, n, ft::kStretch, 4, 0, 0.0, false, 1);        // S40 = 16x on note 1
        rig.row(true, n, 0, 0, 0, 0.0, false, 6);                   // note 2: no command
        const size_t from = static_cast<size_t>(rig.framesPerLine) + 12000;
        const double tail = rms(rig.out, from, rig.out.size());
        std::printf("note after an S40 note, level in its last rows: %.5f\n", tail);
        CHECK(tail < 1e-3, "stretch leaked into the next note (%.5f)", tail);
    }
    {
        Rig rig;                                                    // reverse / level / pan must not carry either
        rig.row(true, n, ft::kLevel, 2, 0, 0.0, false, 1);          // L20: quiet
        rig.row(true, n, 0, 0, 0, 0.0, false, 1);
        const size_t second = static_cast<size_t>(rig.framesPerLine);
        const double quiet = rms(rig.out, 100, 2000);
        const double normal = rms(rig.out, second + 100, second + 2000);
        std::printf("level: first note %.4f, second note %.4f\n", quiet, normal);
        CHECK(normal > quiet * 3.0, "level leaked into the next note");
    }
    {
        Rig rig;
        rig.row(true, n, ft::kStretch, 4, 0, 0.0, false, 1);
        rig.track.reset();                                          // transport stop
        rig.out.clear();
        rig.row(true, n, 0, 0, 0, 0.0, false, 6);
        const double tail = rms(rig.out, 12000, rig.out.size());
        CHECK(tail < 1e-3, "stretch survived a transport stop (%.5f)", tail);
    }
    {
        //  Changing the command on the same note replaces the effect.
        Rig rig;
        rig.row(true, n, ft::kStretch, 4, 0, 0.0, false, 1);
        rig.row(true, n, ft::kVibrato, 4, 4, 0.0, false, 6);
        const double tail = rms(rig.out, static_cast<size_t>(rig.framesPerLine) + 12000, rig.out.size());
        CHECK(tail < 1e-3, "old stretch still applied after the command changed (%.5f)", tail);
    }
}

static double peakIn(const std::vector<float>& x, size_t a, size_t b)
{
    float p = 0.0f;
    for (size_t i = a; i < b && i < x.size(); ++i) p = std::max(p, std::fabs(x[i]));
    return p;
}

static Buf makeClick()
{
    Buf b;
    b.l.resize(44100);
    b.r.resize(44100);
    for (size_t i = 0; i < b.l.size(); ++i)
        b.l[i] = b.r[i] = static_cast<float>(std::exp(-static_cast<double>(i) / 400.0));
    return b;
}

static void testRollVolumeStep()
{
    const auto click = makeClick();
    Rig rig;
    rig.extras.e1 = -25;                                   // each hit 25% quieter
    rig.row(true, makeNote(click, 0.0, false), ft::kRoll, 4, 1, 0.0, false, 1);
    const size_t slot = static_cast<size_t>(rig.framesPerLine / 4.0);
    const double p0 = peakIn(rig.out, 0, slot - 50);
    const double p1 = peakIn(rig.out, slot + 20, 2 * slot - 50);
    const double p3 = peakIn(rig.out, 3 * slot + 20, 4 * slot - 50);
    std::printf("roll volume step -25%%: hit peaks %.3f %.3f ... %.3f\n", p0, p1, p3);
    CHECK(p1 < p0 * 0.85 && p3 < p1 * 0.8, "roll volume did not fall");
}

static void testRollPitchStep()
{
    const auto sine = makeSine(220.0, 1.0);
    Rig rig;
    rig.extras.e2 = 12;                                    // each hit an octave higher
    rig.row(true, makeNote(sine, 0.0, true), ft::kRoll, 3, 1, 0.0, false, 1);
    const size_t slot = static_cast<size_t>(rig.framesPerLine / 3.0);
    const double h0 = zeroCrossHz(rig.out, 200, slot - 200);
    const double h1 = zeroCrossHz(rig.out, slot + 200, 2 * slot - 200);
    const double h2 = zeroCrossHz(rig.out, 2 * slot + 200, 3 * slot - 200);
    std::printf("roll pitch step +12: %.0f %.0f %.0f Hz\n", h0, h1, h2);
    CHECK(h1 > h0 * 1.7 && h2 > h1 * 1.7, "roll pitch did not climb");
}

static void testRollGate()
{
    const auto sine = makeSine(440.0, 1.0);
    Rig rig;
    rig.extras.e3 = 25;                                    // each hit sounds for a quarter of its slot
    rig.row(true, makeNote(sine, 0.0, true), ft::kRoll, 2, 1, 0.0, false, 1);
    const size_t slot = static_cast<size_t>(rig.framesPerLine / 2.0);
    const double open = rms(rig.out, 100, static_cast<size_t>(slot * 0.2));
    const double closed = rms(rig.out, static_cast<size_t>(slot * 0.5), static_cast<size_t>(slot * 0.9));
    std::printf("roll gate 25%%: open %.3f closed %.5f\n", open, closed);
    CHECK(open > 0.2 && closed < 0.01, "gate did not close");
}

static void testRollRevertsAfterItEnds()
{
    const auto sine = makeSine(220.0, 3.0);
    Rig rig;
    rig.extras.e2 = 12;
    rig.row(true, makeNote(sine, 0.0, true), ft::kRoll, 3, 1, 0.0, false, 1);
    rig.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 2);
    const double hz = zeroCrossHz(rig.out, rig.out.size() - 3000, rig.out.size() - 200);
    std::printf("pitch after the roll ended: %.0f Hz (expect 220)\n", hz);
    CHECK(std::fabs(hz - 220.0) < 40.0, "roll pitch step stayed after the roll");
}

static void testStretchPosition()
{
    //  First half 220 Hz, second half 880 Hz. Freeze at 70% must hold the 880.
    Buf b;
    b.l.resize(88200);
    b.r.resize(88200);
    for (size_t i = 0; i < b.l.size(); ++i)
        b.l[i] = b.r[i] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * (i < 44100 ? 220.0 : 880.0) * static_cast<double>(i) / kSR));
    Rig rig;
    rig.extras.e2 = 70;
    rig.row(true, makeNote(b, 0.0, true), ft::kStretch, 15, 15, 0.0, false, 1);
    rig.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 3);
    const double hz = dominantHz(rig.out, rig.out.size() - 9000, 12);
    std::printf("S freeze starting at 70%%: %.0f Hz (expect 880)\n", hz);
    CHECK(std::fabs(hz - 880.0) < 25.0, "stretch position ignored (%.0f Hz)", hz);
}

static void testStretchMonoAndBlur()
{
    auto noise = makeNoise(2.0);
    noise.r = noise.l;                                     // identical channels, so only the phases can differ
    ft::StretchTables tables;
    tables.prepare();
    auto run = [&](float mono, float blur, std::vector<float>& l, std::vector<float>& r)
    {
        ft::Stretcher st;
        st.allocate();
        st.start(&tables, 13, noise.src(), 0, static_cast<int>(noise.l.size()), true, false, 0.0, 1.0, 21u);
        st.setStretch(4.0, false);
        st.setMono(mono);
        st.setBlur(blur);
        for (int i = 0; i < static_cast<int>(3.0 * kSR); ++i)
        {
            float a, b;
            st.render(a, b);
            CHECK(std::isfinite(a) && std::isfinite(b), "non-finite with mono/blur");
            l.push_back(a);
            r.push_back(b);
        }
    };

    std::vector<float> l, r;
    run(1.0f, 0.0f, l, r);
    double diff = 0.0;
    for (size_t i = 20000; i < l.size(); ++i) diff = std::max(diff, static_cast<double>(std::fabs(l[i] - r[i])));
    std::printf("mono 100%% on identical channels: largest L-R difference %.6f\n", diff);
    CHECK(diff < 1e-3, "mono phases not shared (%.5f)", diff);

    const auto inRms = rms(noise.l, 0, noise.l.size());
    for (float blur : { 0.3f, 1.0f })
    {
        std::vector<float> bl, br;
        run(0.0f, blur, bl, br);
        const double level = rms(bl, static_cast<size_t>(0.5 * kSR), bl.size());
        std::printf("blur %.0f%%: level ratio %.3f\n", blur * 100.0, level / inRms);
        CHECK(level / inRms > 0.7 && level / inRms < 1.3, "blur changed the level (%.3f)", level / inRms);
    }
}

//  How long, in seconds, does a note keep sounding?
static double soundingSeconds(const std::vector<float>& out)
{
    size_t last = 0;
    for (size_t i = 0; i < out.size(); ++i)
        if (std::fabs(out[i]) > 2e-3f) last = i;
    return static_cast<double>(last) / kSR;
}

static void testKeepTempoPitchShift()
{
    const auto sine = makeSine(220.0, 2.0);
    struct Case { double semis; int mode; const char* name; };
    for (const auto& c : { Case { 12.0, 0, "varispeed +12" }, Case { 12.0, 1, "keep tempo +12" },
                           Case { -12.0, 0, "varispeed -12" }, Case { -12.0, 1, "keep tempo -12" } })
    {
        Rig rig;
        auto n = makeNote(sine, c.semis, false);
        n.timeMode = c.mode;
        rig.row(true, n, 0, 0, 0, 0.0, false, 1);
        for (int i = 0; i < 40; ++i)
            rig.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 1);

        const double seconds = soundingSeconds(rig.out);
        const double hz = dominantHz(rig.out, static_cast<size_t>(0.4 * kSR), 13);
        const double expectHz = 220.0 * std::exp2(c.semis / 12.0);
        std::printf("%-16s sample lasts %.2f s, pitch %.0f Hz (expect %.0f)\n", c.name, seconds, hz, expectHz);

        if (c.mode == 1)
            CHECK(seconds > 1.85 && seconds < 2.3, "%s: length changed to %.2f s", c.name, seconds);
        CHECK(std::fabs(hz - expectHz) < expectHz * 0.06, "%s: pitch %.0f Hz", c.name, hz);
    }
}

static void testFitToLines()
{
    const auto sine = makeSine(220.0, 1.0);              // 1 s long
    Rig rig;
    auto n = makeNote(sine, 0.0, false);
    n.timeMode = 2;
    n.fitLines = 16;                                      // 16 lines of 5512.5 frames = 2 s
    rig.row(true, n, 0, 0, 0, 0.0, false, 1);
    for (int i = 0; i < 30; ++i)
        rig.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 1);
    const double seconds = soundingSeconds(rig.out);
    const double hz = dominantHz(rig.out, static_cast<size_t>(0.5 * kSR), 13);
    std::printf("fit 1 s sample to 16 lines: lasts %.2f s (expect 2.0), pitch %.0f Hz (expect 220)\n", seconds, hz);
    CHECK(seconds > 1.85 && seconds < 2.2, "fit length %.2f s", seconds);
    CHECK(std::fabs(hz - 220.0) < 8.0, "fit changed the pitch (%.0f Hz)", hz);

    //  Same sample, 4 lines: squeezed to a quarter... half of its length.
    Rig fast;
    auto n2 = n;
    n2.fitLines = 4;
    fast.row(true, n2, 0, 0, 0, 0.0, false, 1);
    for (int i = 0; i < 20; ++i)
        fast.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 1);
    const double s2 = soundingSeconds(fast.out);
    std::printf("fit to 4 lines: lasts %.2f s (expect 0.5)\n", s2);
    CHECK(s2 > 0.42 && s2 < 0.62, "squeeze length %.2f s", s2);
}

static void testFollowsHostTempo()
{
    const auto sine = makeSine(220.0, 1.0);
    for (double hostBpm : { 120.0, 60.0, 240.0 })
    {
        Rig rig;
        rig.framesPerLine = kSR * 60.0 / (hostBpm * 4.0);
        auto n = makeNote(sine, 0.0, false);
        n.timeMode = 1;
        n.sampleBpm = 120.0;                              // the sample was made at 120
        rig.row(true, n, 0, 0, 0, 0.0, false, 1);
        for (int i = 0; i < 60; ++i)
            rig.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 1);
        const double seconds = soundingSeconds(rig.out);
        const double expect = 120.0 / hostBpm;
        std::printf("sample at 120 bpm, host %.0f bpm: lasts %.2f s (expect %.2f)\n", hostBpm, seconds, expect);
        CHECK(std::fabs(seconds - expect) < expect * 0.12, "tempo follow length %.2f s", seconds);
    }
}

static void testWarpKeepsTransient()
{
    //  A drum-like hit: sharp attack then decay. Stretched 2x it must still start with its full attack.
    Buf b;
    b.l.resize(44100);
    b.r.resize(44100);
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    for (size_t i = 0; i < b.l.size(); ++i)
        b.l[i] = b.r[i] = d(rng) * static_cast<float>(std::exp(-static_cast<double>(i) / 2500.0)) * 0.9f;

    Rig rig;
    auto n = makeNote(b, 0.0, false);
    n.timeMode = 2;
    n.fitLines = 16;                                      // stretch to 2 s
    rig.row(true, n, 0, 0, 0, 0.0, false, 1);
    const double peak = peakIn(rig.out, 0, 600);
    std::printf("transient peak after 2x warp: %.3f (source peak ~0.9)\n", peak);
    CHECK(peak > 0.6, "attack was softened (%.3f)", peak);
    for (size_t i = 0; i < rig.out.size(); ++i)
        CHECK(std::isfinite(rig.out[i]), "non-finite warp output");
}

static void testWarpLoopsAndStaysFinite()
{
    const auto noise = makeNoise(0.5);
    Rig rig;
    auto n = makeNote(noise, -7.0, true);
    n.timeMode = 1;
    rig.row(true, n, 0, 0, 0, 0.0, false, 1);
    for (int i = 0; i < 24; ++i)
        rig.row(false, ft::NoteParams {}, 0, 0, 0, 0.0, false, 1);
    bool finite = true;
    for (float v : rig.out) finite = finite && std::isfinite(v);
    CHECK(finite, "looping warp produced non-finite output");
    CHECK(rms(rig.out, rig.out.size() - 20000, rig.out.size()) > 0.05, "looping warp went silent");
    std::printf("looping warp still sounding after %.1f s\n", rig.out.size() / kSR);
}

static void testCpuCost()
{
    const auto noise = makeNoise(3.0);
    ft::StretchTables tables;
    tables.prepare();
    ft::Stretcher st[8];
    for (auto& s : st) { s.allocate(); s.start(&tables, 14, noise.src(), 0, static_cast<int>(noise.l.size()), true, false, 0.0, 1.0, 11u); s.setStretch(20.0, false); }
    const int frames = static_cast<int>(2.0 * kSR);
    double sum = 0.0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i)
        for (auto& s : st) { float l, r; s.render(l, r); sum += l; }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("8 stretchers, 2 s of audio: %.3f s of CPU (%.1f%% of real time)  [%g]\n", secs, secs / 2.0 * 100.0, sum);
    CHECK(secs < 2.0, "stretching is slower than real time");
}

static void testWarpCpu()
{
    const auto noise = makeNoise(4.0);
    ft::StretchTables tables;
    tables.prepare();
    ft::TrackEngine tracks[8];
    for (auto& tr : tracks) tr.prepare(&tables);
    const double framesPerLine = 5512.5;
    for (auto& tr : tracks)
    {
        auto n = makeNote(noise, -5.0, true);
        n.timeMode = 2;
        n.fitLines = 24;
        tr.setTiming(framesPerLine);
        tr.processRow(true, n, 0, 0, 0, ft::CommandExtras(), framesPerLine, 0.0, false);
    }
    const int frames = static_cast<int>(3.0 * kSR);
    double sum = 0.0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i)
        for (auto& tr : tracks) { float l = 0, r = 0; tr.render(1.0f, l, r); sum += l; }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("8 warped tracks, 3 s of audio: %.3f s of CPU (%.1f%% of real time)  [%g]\n", secs, secs / 3.0 * 100.0, sum);
}

static void testPlainCpu()
{
    const auto noise = makeNoise(4.0);
    ft::StretchTables tables;
    tables.prepare();
    ft::TrackEngine tracks[8];
    for (auto& tr : tracks) tr.prepare(&tables);
    for (auto& tr : tracks)
    {
        auto n = makeNote(noise, 3.0, true);
        tr.processRow(true, n, ft::kVibrato, 4, 4, ft::CommandExtras(), 5512.5, 0.0, false);
    }
    const int frames = static_cast<int>(5.0 * kSR);
    double sum = 0.0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i)
        for (auto& tr : tracks) { float l = 0, r = 0; tr.render(1.0f, l, r); sum += l; }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("8 plain tracks with vibrato, 5 s of audio: %.3f s of CPU (%.2f%% of real time)  [%g]\n", secs, secs / 5.0 * 100.0, sum);
}

static void testFastTanh()
{
    double worst = 0.0;
    for (int i = -8000; i <= 8000; ++i)
    {
        const float x = static_cast<float>(i) / 1000.0f;
        worst = std::max(worst, static_cast<double>(std::fabs(ft::fastTanh(x) - std::tanh(x))));
    }
    std::printf("fastTanh worst error over -8..8: %.2e\n", worst);
    CHECK(worst < 2e-4, "fastTanh error %g", worst);
}

int main()
{
    testFastTanh();
    testFftRoundTrip();
    testStretchPreservesPitchAndLevel();
    testStretchOnNoiseLevel();
    testStretchLengthOneShot();
    testFreeze();
    testPitchCorrect();
    testMonophonic();
    testDelayAndCut();
    testCutOnEmptyRowIsNoteOff();
    testSlideChangesPitchAndStays();
    testArpeggioUsesTicks();
    testRollAndRetrigger();
    testReverse();
    testSampleOffset();
    testStretchThroughRowCommand();
    testStretchSwitchIsClickFree();
    testKeepTempoPitchShift();
    testFitToLines();
    testFollowsHostTempo();
    testWarpKeepsTransient();
    testWarpLoopsAndStaysFinite();
    testRollVolumeStep();
    testRollPitchStep();
    testRollGate();
    testRollRevertsAfterItEnds();
    testStretchPosition();
    testStretchMonoAndBlur();
    testEffectsDoNotLeakToNextNote();
    testCpuCost();
    testWarpCpu();
    testPlainCpu();

    if (failures == 0)
        std::printf("\nALL TESTS PASSED\n");
    else
        std::printf("\n%d CHECK(S) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
