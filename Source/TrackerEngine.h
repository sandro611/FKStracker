#pragma once

//  TrackerEngine.h
//
//  The sample/effects engine, written without any JUCE types so it can be
//  compiled and tested on its own (see Tests/engine_test.cpp).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ft
{
constexpr int kTicksPerLine  = 6;
constexpr int kMaxSlicePoints = 33;
constexpr double kLinesPerBeat = 4.0;   // matches the processor: 4 lines per quarter note

//  Command numbers. Processor.h repeats these numbers and Processor.cpp
//  static_asserts that they agree.
enum CommandId
{
    kNone = 0,
    kExtend,          // 1  X xy  override slice count (1, 2, 4, 8, 16, 32) for this note only
    kVibrato,         // 2  4 xy  x speed, y depth
    kArpeggio,        // 3  0 xy  root, +x, +y semitones on successive ticks
    kRoll,            // 4  E xy  x repeats per row, for y rows
    kDelay,           // 5  D x   start the note x ticks into the row
    kCut,             // 6  C x   fade the note out x ticks into the row
    kSlideUp,         // 7  1 xy  pitch up, xy / 32 semitones per tick
    kSlideDown,       // 8  2 xy  pitch down
    kTremolo,         // 9  7 xy  x speed, y depth
    kVolumeSlide,     // 10 A xy  x up, y down, per tick
    kPan,             // 11 8 xy  00 left, 80 centre, FF right
    kSampleOffset,    // 12 9 xy  start xy/256 of the way into the slice
    kRetrigger,       // 13 R xy  restart the note every x ticks, y fade per hit
    kReverse,         // 14 F xy  00 forward, anything else backwards
    kStretch,         // 15 S xy  time stretch. 00 off, FF freeze, else 2^(xy/20)
    kStretchWindow,   // 16 W x   stretch window size 0 (46ms) .. 4 (740ms)
    kLevel,           // 17 L xy  note level, FF = full
    kPitchSlide,      // 18 P xy  signed pitch slide per tick: 00-7F up, 80-FF down, xy / 32 semitones per tick
    kNumCommands
};

struct CommandExtras
{
    int e1 = 0, e2 = 0, e3 = 0, e4 = 0;
};

inline float fastTanh(float x)
{
    if (x > 4.97f)
        return 1.0f;
    if (x < -4.97f)
        return -1.0f;
    const float x2 = x * x;
    const float num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
    const float den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + x2 * 28.0f));
    return num / den;
}

struct SampleSource
{
    const float* left = nullptr;
    const float* right = nullptr;
    int frames = 0;
    double sampleRate = 44100.0;
};

class StretchTables
{
public:
    static constexpr int kMinLog2 = 11;   // 2048
    static constexpr int kMaxLog2 = 15;   // 32768
    static constexpr int kNumSizes = kMaxLog2 - kMinLog2 + 1;
    static constexpr int kPhaseSteps = 4096;

    struct Size
    {
        int n = 0;
        std::vector<float> window, cosT, sinT;
        std::vector<int> rev;
    };

    void prepare()
    {
        if (ready)
            return;

        const double pi = 3.14159265358979323846;
        for (int p = 0; p < kPhaseSteps; ++p)
        {
            phaseCos[static_cast<size_t>(p)] = static_cast<float>(std::cos(2.0 * pi * p / kPhaseSteps));
            phaseSin[static_cast<size_t>(p)] = static_cast<float>(std::sin(2.0 * pi * p / kPhaseSteps));
        }

        for (int l = kMinLog2; l <= kMaxLog2; ++l)
        {
            auto& s = sizes[static_cast<size_t>(l - kMinLog2)];
            const int n = 1 << l;
            s.n = n;
            s.window.resize(static_cast<size_t>(n));
            s.cosT.resize(static_cast<size_t>(n / 2));
            s.sinT.resize(static_cast<size_t>(n / 2));
            s.rev.resize(static_cast<size_t>(n));

            for (int i = 0; i < n; ++i)
                s.window[static_cast<size_t>(i)] = static_cast<float>(std::sin(pi * (i + 0.5) / n));

            for (int k = 0; k < n / 2; ++k)
            {
                s.cosT[static_cast<size_t>(k)] = static_cast<float>(std::cos(2.0 * pi * k / n));
                s.sinT[static_cast<size_t>(k)] = static_cast<float>(-std::sin(2.0 * pi * k / n));
            }

            for (int i = 0; i < n; ++i)
            {
                int r = 0;
                for (int b = 0; b < l; ++b)
                    if (i & (1 << b))
                        r |= 1 << (l - 1 - b);
                s.rev[static_cast<size_t>(i)] = r;
            }
        }
        ready = true;
    }

    const Size& size(int log2) const
    {
        return sizes[static_cast<size_t>(std::clamp(log2, kMinLog2, kMaxLog2) - kMinLog2)];
    }

    bool isReady() const { return ready; }

    std::array<float, kPhaseSteps> phaseCos {}, phaseSin {};

private:
    std::array<Size, kNumSizes> sizes;
    bool ready = false;
};

inline void fftTransform(const StretchTables::Size& t, float* re, float* im, bool inverse)
{
    const int n = t.n;
    for (int i = 0; i < n; ++i)
    {
        const int j = t.rev[static_cast<size_t>(i)];
        if (j > i)
        {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }

    for (int len = 2; len <= n; len <<= 1)
    {
        const int half = len >> 1;
        const int step = n / len;
        for (int i = 0; i < n; i += len)
        {
            for (int k = 0; k < half; ++k)
            {
                const float wr = t.cosT[static_cast<size_t>(k * step)];
                const float wi = inverse ? -t.sinT[static_cast<size_t>(k * step)]
                                         :  t.sinT[static_cast<size_t>(k * step)];
                const int a = i + k;
                const int b = a + half;
                const float tr = re[b] * wr - im[b] * wi;
                const float ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
            }
        }
    }
}

class Stretcher
{
public:
    void allocate()
    {
        const size_t maxN = static_cast<size_t>(1) << StretchTables::kMaxLog2;
        for (size_t c = 0; c < 2; ++c)
        {
            re[c].assign(maxN, 0.0f);
            im[c].assign(maxN, 0.0f);
            outBuf[c].assign(maxN / 2, 0.0f);
            tail[c].assign(maxN / 2, 0.0f);
        }
        mag.assign(maxN / 2 + 1, 0.0f);
        magRight.assign(maxN / 2 + 1, 0.0f);
        magTmp.assign(maxN / 2 + 1, 0.0f);
        prefix.assign(maxN / 2 + 2, 0.0);
    }

    bool isAllocated() const { return !re[0].empty(); }

    void start(const StretchTables* t, int log2Size, const SampleSource& s, int regionStart, int regionEnd,
               bool loopRegion, bool backwards, double startPosition, double readRate, uint32_t seedValue)
    {
        if (t == nullptr || !t->isReady() || !isAllocated() || regionEnd - regionStart < 2)
        {
            running = false;
            finished = true;
            return;
        }

        tables = t;
        size = &t->size(log2Size);
        n = size->n;
        half = n / 2;
        src = s;
        rs = regionStart;
        rend = regionEnd;
        loop = loopRegion;
        reverse = backwards;
        pos = startPosition;
        rate = readRate;
        seed = seedValue | 1u;

        for (size_t c = 0; c < 2; ++c)
            std::fill(tail[c].begin(), tail[c].begin() + half, 0.0f);

        outIndex = half;
        exhausted = false;
        finished = false;
        running = true;
    }

    void stop() { running = false; }

    void setStretch(double factor, bool freezeOn)
    {
        stretch = std::max(0.01, factor);
        freeze = freezeOn;
    }

    void setRate(double r) { rate = r; }
    void setReverse(bool r) { reverse = r; }
    void setBlur(float amount) { blur = std::clamp(amount, 0.0f, 1.0f); }
    void setMono(float amount) { mono = std::clamp(amount, 0.0f, 1.0f); }
    void seek(double position) { pos = position; }
    bool isRunning() const { return running; }
    bool isFinished() const { return finished; }

    double currentPosition() const
    {
        const double centre = pos + (reverse ? -1.0 : 1.0) * half * rate;
        return std::clamp(centre, static_cast<double>(rs), static_cast<double>(std::max(rs, rend - 1)));
    }

    void render(float& l, float& r)
    {
        if (!running || finished)
        {
            l = r = 0.0f;
            return;
        }

        if (outIndex >= half)
            generateHop();

        l = outBuf[0][static_cast<size_t>(outIndex)];
        r = outBuf[1][static_cast<size_t>(outIndex)];

        if (++outIndex >= half && exhausted)
            finished = true;
    }

    static constexpr float kOutputGain = 1.41421356f;

private:
    uint32_t nextRandomBits()
    {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    }

    void fillWindows(float* left, float* right, bool& inside)
    {
        const double dir = reverse ? -1.0 : 1.0;
        const double step = dir * rate;
        const double len = static_cast<double>(rend - rs);
        const float* w = size->window.data();
        double rel = pos - rs;

        if (loop)
        {
            rel = std::fmod(rel, len);
            if (rel < 0.0)
                rel += len;
        }

        for (int i = 0; i < n; ++i)
        {
            double r = rel;
            rel += step;

            if (loop)
            {
                while (r >= len)
                    r -= len;
                while (r < 0.0)
                    r += len;
            }
            else if (r < 0.0 || r >= len)
            {
                left[i] = 0.0f;
                right[i] = 0.0f;
                continue;
            }

            inside = true;
            int i0 = static_cast<int>(r);
            if (i0 >= static_cast<int>(len))
                i0 = static_cast<int>(len) - 1;
            const float f = static_cast<float>(r - i0);
            int i1 = i0 + 1;
            if (i1 >= static_cast<int>(len))
                i1 = loop ? 0 : static_cast<int>(len) - 1;

            left[i] = (src.left[rs + i0] * (1.0f - f) + src.left[rs + i1] * f) * w[i];
            right[i] = (src.right[rs + i0] * (1.0f - f) + src.right[rs + i1] * f) * w[i];
        }
    }

    void blurMagnitudes(float* m)
    {
        const int count = half + 1;
        const int radius = std::max(1, static_cast<int>(std::lround(static_cast<double>(blur) * blur * (n / 64.0))));
        float* out = magTmp.data();

        prefix[0] = 0.0;
        double before = 0.0;
        for (int i = 0; i < count; ++i)
        {
            prefix[static_cast<size_t>(i + 1)] = prefix[static_cast<size_t>(i)] + m[i];
            before += static_cast<double>(m[i]) * m[i];
        }

        double after = 0.0;
        for (int k = 0; k < count; ++k)
        {
            const int lo = std::max(0, k - radius);
            const int hi = std::min(count - 1, k + radius);
            out[k] = static_cast<float>((prefix[static_cast<size_t>(hi + 1)] - prefix[static_cast<size_t>(lo)]) / (hi - lo + 1));
            after += static_cast<double>(out[k]) * out[k];
        }

        const float scale = after > 1.0e-20 ? static_cast<float>(std::sqrt(before / after)) : 1.0f;
        for (int k = 0; k < count; ++k)
            m[k] = out[k] * scale;
    }

    void generateHop()
    {
        bool inside = false;
        const float* w = size->window.data();
        float* A = re[0].data();
        float* B = im[0].data();
        float* magL = mag.data();
        float* magR = magRight.data();

        fillWindows(A, B, inside);
        fftTransform(*size, A, B, false);

        const int mask = n - 1;
        for (int k = 0; k <= half; ++k)
        {
            const float zr = A[k], zi = B[k];
            const float cr = A[(n - k) & mask], ci = B[(n - k) & mask];
            const float lr = 0.5f * (zr + cr), li = 0.5f * (zi - ci);
            const float rr = 0.5f * (zi + ci), ri = 0.5f * (cr - zr);
            magL[k] = std::sqrt(lr * lr + li * li);
            magR[k] = std::sqrt(rr * rr + ri * ri);
        }

        if (blur > 0.0f)
        {
            blurMagnitudes(magL);
            blurMagnitudes(magR);
        }

        const float wide = 1.0f - mono;
        const float* cosTable = tables->phaseCos.data();
        const float* sinTable = tables->phaseSin.data();
        constexpr int phaseMask = StretchTables::kPhaseSteps - 1;

        A[0] = magL[0];
        B[0] = magR[0];
        A[half] = magL[half];
        B[half] = magR[half];

        for (int k = 1; k < half; ++k)
        {
            const int angleL = static_cast<int>(nextRandomBits() >> 20) & phaseMask;
            int angleR = angleL;
            if (wide > 0.0f)
                angleR = (angleL + static_cast<int>(wide * static_cast<float>(nextRandomBits() >> 20))) & phaseMask;

            const float lr = magL[k] * cosTable[angleL], li = magL[k] * sinTable[angleL];
            const float rr = magR[k] * cosTable[angleR], ri = magR[k] * sinTable[angleR];

            A[k] = lr - ri;
            B[k] = li + rr;
            A[n - k] = lr + ri;
            B[n - k] = rr - li;
        }

        fftTransform(*size, A, B, true);

        const float g = kOutputGain / static_cast<float>(n);
        for (int c = 0; c < 2; ++c)
        {
            const float* in = c == 0 ? A : B;
            float* o = outBuf[static_cast<size_t>(c)].data();
            float* t = tail[static_cast<size_t>(c)].data();
            for (int i = 0; i < half; ++i)
            {
                o[i] = t[i] + in[i] * w[i] * g;
                t[i] = in[half + i] * w[half + i] * g;
            }
        }

        if (!loop && !inside)
            exhausted = true;

        const double dir = reverse ? -1.0 : 1.0;
        if (!freeze)
            pos += dir * static_cast<double>(half) * rate / stretch;

        if (loop)
        {
            const double len = static_cast<double>(rend - rs);
            double rel = std::fmod(pos - rs, len);
            if (rel < 0.0)
                rel += len;
            pos = rs + rel;
        }

        outIndex = 0;
    }

    const StretchTables* tables = nullptr;
    const StretchTables::Size* size = nullptr;
    SampleSource src;
    int rs = 0, rend = 0, n = 0, half = 0, outIndex = 0;
    bool loop = false, reverse = false, running = false, finished = true, exhausted = false, freeze = false;
    double pos = 0.0, rate = 1.0, stretch = 1.0;
    float blur = 0.0f, mono = 0.0f;
    uint32_t seed = 1u;
    std::array<std::vector<float>, 2> re, im, outBuf, tail;
    std::vector<float> mag, magRight, magTmp;
    std::vector<double> prefix;
};

class Warper
{
public:
    static constexpr int kGrain = 2048;
    static constexpr int kHop = kGrain / 2;
    static constexpr int kRing = 8192;

    void allocate()
    {
        window.resize(kGrain);
        for (int i = 0; i < kGrain; ++i)
            window[static_cast<size_t>(i)] = 0.5f - 0.5f * static_cast<float>(std::cos(6.283185307179586 * i / kGrain));

        for (size_t c = 0; c < 2; ++c)
        {
            ring[c].assign(kRing, 0.0f);
            tail[c].assign(kHop, 0.0f);
            grain[c].assign(kGrain, 0.0f);
        }
    }

    bool isAllocated() const { return !window.empty(); }

    void start(const SampleSource& s, int regionStart, int regionEnd, bool loopRegion, bool backwards, double startPos)
    {
        src = s;
        rs = regionStart;
        re = std::max(regionStart + 1, regionEnd);
        loop = loopRegion;
        dir = backwards ? -1 : 1;
        nominal = startPos;
        first = true;
        ringWrite = 0;
        readPos = 0.0;
        endIndex = -1;
        finished = !isAllocated();
        prevChosen = 0;

        for (size_t c = 0; c < 2; ++c)
            std::fill(tail[c].begin(), tail[c].end(), 0.0f);
    }

    bool isFinished() const { return finished; }
    double position() const { return nominal; }

    void render(float& l, float& r, double rate, double speed)
    {
        if (finished || !isAllocated())
        {
            l = r = 0.0f;
            return;
        }

        const auto base = static_cast<long>(std::floor(readPos));
        while (endIndex < 0 && ringWrite < base + 3)
            generateHop(speed);

        const auto f = static_cast<float>(readPos - static_cast<double>(base));
        l = cubic(0, base, f);
        r = cubic(1, base, f);

        readPos += rate;
        if (endIndex >= 0 && readPos >= static_cast<double>(endIndex))
            finished = true;
    }

private:
    float readRing(size_t c, long index) const
    {
        if (index < 0 || index >= ringWrite)
            return 0.0f;
        return ring[c][static_cast<size_t>(index) & (kRing - 1)];
    }

    float cubic(size_t c, long base, float f) const
    {
        const float y0 = readRing(c, base - 1);
        const float y1 = readRing(c, base);
        const float y2 = readRing(c, base + 1);
        const float y3 = readRing(c, base + 2);
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }

    bool resolve(long& index) const
    {
        if (loop)
        {
            const long len = re - rs;
            long rel = (index - rs) % len;
            if (rel < 0)
                rel += len;
            index = rs + rel;
            return true;
        }
        return index >= rs && index < re;
    }

    float monoAt(long index) const
    {
        if (!resolve(index))
            return 0.0f;
        return 0.5f * (src.left[index] + src.right[index]);
    }

    long findBestStart(long nominalIndex, long target) const
    {
        constexpr int refCount = kHop / 4;
        std::array<float, refCount> ref {};

        const long reach = 4L * (refCount - 1);
        const long lowest = std::min(nominalIndex - 512, target) - (dir < 0 ? reach : 0);
        const long highest = std::max(nominalIndex + 512, target) + (dir > 0 ? reach : 0);
        const bool direct = lowest >= rs && highest < re;
        const float* left = src.left;
        const float* right = src.right;

        const auto at = [&](long index)
        {
            return direct ? 0.5f * (left[index] + right[index]) : monoAt(index);
        };

        for (int j = 0; j < refCount; ++j)
            ref[static_cast<size_t>(j)] = at(target + static_cast<long>(dir) * 4 * j);

        const auto score = [&](long candidate)
        {
            double dot = 0.0, energy = 1.0e-9;
            for (int j = 0; j < refCount; ++j)
            {
                const double v = at(candidate + static_cast<long>(dir) * 4 * j);
                dot += v * ref[static_cast<size_t>(j)];
                energy += v * v;
            }
            return dot / std::sqrt(energy);
        };

        long best = nominalIndex;
        double bestScore = -1.0e30;
        for (int k = -64; k <= 64; ++k)
        {
            const long candidate = nominalIndex + 8L * k;
            const double s = score(candidate);
            if (s > bestScore)
            {
                bestScore = s;
                best = candidate;
            }
        }

        const long coarse = best;
        for (int d = -7; d <= 7; ++d)
        {
            if (d == 0)
                continue;
            const double s = score(coarse + d);
            if (s > bestScore)
            {
                bestScore = s;
                best = coarse + d;
            }
        }
        return best;
    }

    void generateHop(double speed)
    {
        const auto nominalIndex = static_cast<long>(std::lround(nominal));
        long chosen = nominalIndex;
        if (!first)
            chosen = findBestStart(nominalIndex, prevChosen + static_cast<long>(dir) * kHop);

        const bool grainInside = loop || (dir > 0 ? chosen < re : chosen >= rs);

        for (int i = 0; i < kGrain; ++i)
        {
            long index = chosen + static_cast<long>(dir) * i;
            float l = 0.0f, r = 0.0f;
            if (resolve(index))
            {
                l = src.left[index];
                r = src.right[index];
            }

            const float w = (first && i < kHop) ? 1.0f : window[static_cast<size_t>(i)];
            grain[0][static_cast<size_t>(i)] = l * w;
            grain[1][static_cast<size_t>(i)] = r * w;
        }

        for (size_t c = 0; c < 2; ++c)
        {
            for (int i = 0; i < kHop; ++i)
                ring[c][static_cast<size_t>(ringWrite + i) & (kRing - 1)] = tail[c][static_cast<size_t>(i)] + grain[c][static_cast<size_t>(i)];
            for (int i = 0; i < kHop; ++i)
                tail[c][static_cast<size_t>(i)] = grain[c][static_cast<size_t>(kHop + i)];
        }

        ringWrite += kHop;
        prevChosen = chosen;
        first = false;
        nominal += static_cast<double>(dir) * kHop * speed;

        if (loop)
        {
            const double len = static_cast<double>(re - rs);
            double rel = std::fmod(nominal - rs, len);
            if (rel < 0.0)
                rel += len;
            nominal = rs + rel;

            long wrapped = prevChosen;
            resolve(wrapped);
            prevChosen = wrapped;
        }

        if (!grainInside && endIndex < 0)
            endIndex = ringWrite;
    }

    SampleSource src;
    int rs = 0, re = 1, dir = 1;
    bool loop = true, first = true, finished = true;
    double nominal = 0.0, readPos = 0.0;
    long ringWrite = 0, endIndex = -1, prevChosen = 0;
    std::vector<float> window;
    std::array<std::vector<float>, 2> ring, tail, grain;
};

struct NoteParams
{
    SampleSource src;
    int regionStart = 0, regionEnd = 0;
    int sliceStart = 0, sliceEnd = 0;
    float gain = 1.0f, fadeIn = 0.0f, fadeOut = 0.0f, velocity = 1.0f;
    bool loop = true, reverse = false;
    double pitchSemis = 0.0;
    int startTick = 0;
    double startFraction = 0.0;
    int timeMode = 0;
    int fitLines = 16;
    double sampleBpm = 0.0;
    double hostSampleRate = 44100.0;
    std::array<float, kMaxSlicePoints> slicePoints {};
    int slicePointCount = 2;
};

struct StretchSettings
{
    int amount = 0;
    int window = 3;
    float position = 0.0f;
    float blur = 0.0f;
    float mono = 0.0f;
};

struct TrackState
{
    StretchSettings stretch;
    bool reverse = false;
    float level = 1.0f;
    float panL = 1.0f, panR = 1.0f;

    void setPan(float pan)
    {
        const float p = std::clamp(pan, -1.0f, 1.0f);
        const float angle = (p + 1.0f) * 0.78539816f;
        panL = 1.41421356f * std::cos(angle);
        panR = 1.41421356f * std::sin(angle);
    }
};

inline double stretchFactorFor(int value)
{
    return std::exp2(static_cast<double>(value) / 20.0);
}

class Voice
{
public:
    Stretcher st;
    Warper warp;
    double framesPerLine = 5512.5;

    bool active = false;
    bool started = false;
    bool releasing = false;

    void trigger(const NoteParams& p, const TrackState& ts, const StretchTables* t, uint32_t seed)
    {
        np = p;
        tables = t;
        stretchSeed = seed;

        active = true;
        started = p.startTick <= 0;
        startTick = p.startTick;
        releasing = false;
        relGain = 1.0f;
        relStep = 0.0f;

        level = ts.level;
        panL = ts.panL;
        panR = ts.panR;

        srRatio = p.src.sampleRate / std::max(1.0, p.hostSampleRate);
        pitch = p.pitchSemis;
        lastSemis = 1.0e30;
        loop = p.loop;
        backwards = p.reverse != ts.reverse;

        clearRowEffects();
        cutTick = -1;
        rollEveryFrames = 0.0;
        rollRowsLeft = 0;
        rollCounter = 0.0;
        retrigGain = 1.0f;
        clearRoll();
        vibPhase = tremPhase = 0.0;

        const double sliceLen = static_cast<double>(std::max(1, p.sliceEnd - p.sliceStart));
        const double offset = std::clamp(p.startFraction, 0.0, 0.999) * sliceLen;
        pos = backwards ? static_cast<double>(p.sliceEnd - 1) - offset
                        : static_cast<double>(p.sliceStart) + offset;

        directDone = false;
        if (np.timeMode != 0)
            restartWarp(pos);
        wS = 0.0f;
        wTarget = 0.0f;
        stretchValue = 0;
        windowIndex = ts.stretch.window;
        st.stop();

        updateRate();
        if (ts.stretch.amount > 0)
            setStretch(ts.stretch, true);
    }

    void beginRow()
    {
        if (!active)
            return;
        clearRowEffects();
        cutTick = -1;
        if (rollRowsLeft > 0 && --rollRowsLeft == 0)
            clearRoll();
    }

    void beginRelease(int frames)
    {
        if (releasing || !active)
            return;
        releasing = true;
        relGain = 1.0f;
        relStep = 1.0f / static_cast<float>(std::max(1, frames));
    }

    void setReverse(bool r)
    {
        backwards = r;
        st.setReverse(r);
        if (np.timeMode != 0 && wTarget < 0.5f)
            restartWarp(pos);
    }

    void setLevel(float v) { level = std::clamp(v, 0.0f, 1.0f); }
    void addLevel(float delta) { level = std::clamp(level + delta, 0.0f, 1.0f); }

    void setPan(float left, float right)
    {
        panL = left;
        panR = right;
    }

    void setStretch(const StretchSettings& s, bool immediate)
    {
        windowIndex = std::clamp(s.window, 0, StretchTables::kNumSizes - 1);
        stretchBlur = s.blur;
        stretchMono = s.mono;
        const double sliceLen = static_cast<double>(std::max(1, np.sliceEnd - np.sliceStart));
        const double seekTo = np.sliceStart + std::clamp(static_cast<double>(s.position), 0.0, 1.0) * (sliceLen - 1.0);

        if (s.amount <= 0)
        {
            stretchValue = 0;
            if (wTarget > 0.5f || wS > 0.0f)
            {
                if (st.isRunning())
                    pos = st.currentPosition();
                directDone = false;
                if (np.timeMode != 0)
                    restartWarp(pos);
                wTarget = 0.0f;
                if (immediate)
                {
                    wS = 0.0f;
                    st.stop();
                }
            }
            return;
        }

        stretchValue = s.amount;
        const bool freezeOn = s.amount >= 255;
        st.setStretch(freezeOn ? 1.0 : stretchFactorFor(s.amount), freezeOn);
        st.setBlur(stretchBlur);
        st.setMono(stretchMono);

        if (wTarget < 0.5f)
        {
            beginStretch(s.position > 0.0f ? seekTo : pos);
            wTarget = 1.0f;
            if (immediate)
                wS = 1.0f;
        }
        else if (s.position > 0.0f)
        {
            st.seek(seekTo);
        }
    }

    void applyCommand(int command, int x, int y, const CommandExtras& ex, double lineFrames)
    {
        const int v = (x << 4) | y;
        switch (command)
        {
            case kVibrato:
                vibSpeed = x;
                vibDepth = y;
                break;
            case kArpeggio:
                arpX = x;
                arpY = y;
                break;
            case kRoll:
                rollEveryFrames = lineFrames / static_cast<double>(std::max(1, x));
                rollRowsLeft = std::max(1, y);
                rollCounter = 0.0;
                rollHits = 0;
                rollVolStep = std::clamp(ex.e1, -100, 100) / 100.0f;
                rollPitchStep = std::clamp(ex.e2, -24, 24);
                rollGate = std::clamp(ex.e3, 0, 100) / 100.0;
                rollGain = 1.0f;
                rollPitchOffset = 0.0;
                gateEnv = 1.0f;
                break;
            case kCut:
                cutTick = x;
                break;
            case kSlideUp:
                slidePerTick = v / 32.0;
                break;
            case kSlideDown:
                slidePerTick = -v / 32.0;
                break;
            case kPitchSlide:
                slidePerTick = (v < 128 ? v : v - 256) / 32.0;
                break;
            case kTremolo:
                tremSpeed = x;
                tremDepth = y;
                break;
            case kRetrigger:
                retrigEvery = std::max(0, x);
                retrigDecay = 1.0f - static_cast<float>(y) / 16.0f;
                break;
            default:
                break;
        }
    }

    void tick(int t)
    {
        if (!active)
            return;

        if (!started)
        {
            if (t < startTick)
                return;
            started = true;
        }

        if (cutTick >= 0 && t >= cutTick && !releasing)
            beginRelease(64);

        if (arpX > 0 || arpY > 0)
        {
            const int phase = t % 3;
            arpSemis = phase == 0 ? 0.0 : (phase == 1 ? arpX : arpY);
        }
        else
        {
            arpSemis = 0.0;
        }

        if (t > 0)
        {
            pitch += slidePerTick;
            if (retrigEvery > 0 && t % retrigEvery == 0)
                retrigger();
        }
    }

    void render(float trackGain, float& outL, float& outR)
    {
        if (!active || !started)
            return;

        float relG = 1.0f;
        if (releasing)
        {
            relGain -= relStep;
            if (relGain <= 0.0f)
            {
                active = false;
                return;
            }
            relG = relGain;
        }

        const double hostRate = std::max(1.0, np.hostSampleRate);
        double semis = pitch + arpSemis + rollPitchOffset;
        if (vibSpeed > 0 && vibDepth > 0)
        {
            semis += static_cast<double>(vibDepth) * 0.07 * std::sin(vibPhase);
            vibPhase += 6.283185307179586 * (vibSpeed * 0.5) / hostRate;
            if (vibPhase > 6.283185307179586)
                vibPhase -= 6.283185307179586;
        }

        if (semis != lastSemis)
        {
            lastSemis = semis;
            rate = std::clamp(srRatio * std::exp2(semis / 12.0), 1.0 / 32.0, 16.0);
        }

        float trem = 1.0f;
        if (tremSpeed > 0 && tremDepth > 0)
        {
            trem = 1.0f - (static_cast<float>(tremDepth) / 15.0f)
                              * (0.5f + 0.5f * static_cast<float>(std::sin(tremPhase)));
            tremPhase += 6.283185307179586 * (tremSpeed * 0.5) / hostRate;
            if (tremPhase > 6.283185307179586)
                tremPhase -= 6.283185307179586;
        }

        if (rollEveryFrames > 0.0)
        {
            rollCounter += 1.0;
            if (rollCounter >= rollEveryFrames)
            {
                rollCounter -= rollEveryFrames;
                rollHit();
            }

            if (rollGate > 0.0)
            {
                const float target = rollCounter < rollEveryFrames * rollGate ? 1.0f : 0.0f;
                gateEnv += std::clamp(target - gateEnv, -1.0f / 48.0f, 1.0f / 48.0f);
            }
        }

        float dl = 0.0f, dr = 0.0f, sl = 0.0f, sr = 0.0f;

        if (wS < 1.0f && !directDone)
        {
            if (np.timeMode != 0)
                renderWarp(dl, dr);
            else
                renderDirect(dl, dr);
        }

        if (wS > 0.0f || wTarget > 0.5f)
        {
            st.setRate(rate);
            st.render(sl, sr);
        }

        constexpr float xfStep = 1.0f / 512.0f;
        if (wS < wTarget)
            wS = std::min(wTarget, wS + xfStep);
        else if (wS > wTarget)
            wS = std::max(wTarget, wS - xfStep);

        if (wTarget < 0.5f && wS <= 0.0f && st.isRunning())
            st.stop();

        const float outLeft = dl * (1.0f - wS) + sl * wS;
        const float outRight = dr * (1.0f - wS) + sr * wS;

        const float g = np.velocity * trackGain * level * np.gain * retrigGain * rollGain * gateEnv * trem * relG;
        outL += outLeft * g * panL;
        outR += outRight * g * panR;

        if (wTarget < 0.5f && wS <= 0.0f && directDone)
            active = false;
        else if (wTarget > 0.5f && wS >= 1.0f && st.isFinished())
            active = false;
    }

    double playhead() const
    {
        return (wTarget > 0.5f && st.isRunning()) ? st.currentPosition() : pos;
    }

    void readout(int& slice, float& within) const
    {
        const double length = static_cast<double>(std::max(1, np.regionEnd - np.regionStart));
        const float fraction = static_cast<float>(std::clamp((playhead() - np.regionStart) / length, 0.0, 1.0));

        int found = 0;
        for (int i = 1; i < np.slicePointCount; ++i)
            if (fraction >= np.slicePoints[static_cast<size_t>(i - 1)])
                found = i - 1;
        found = std::clamp(found, 0, std::max(0, np.slicePointCount - 2));

        const float a = np.slicePoints[static_cast<size_t>(found)];
        const float b = np.slicePoints[static_cast<size_t>(found + 1)];
        slice = found;
        within = b > a ? std::clamp((fraction - a) / (b - a), 0.0f, 1.0f) : 0.0f;
    }

    double currentPitchSemis() const { return pitch; }
    bool isStretching() const { return wTarget > 0.5f; }

private:
    void clearRowEffects()
    {
        arpX = arpY = 0;
        arpSemis = 0.0;
        vibSpeed = vibDepth = 0;
        tremSpeed = tremDepth = 0;
        slidePerTick = 0.0;
        retrigEvery = 0;
        retrigDecay = 1.0f;
    }

    void updateRate()
    {
        rate = std::clamp(srRatio * std::exp2((pitch + arpSemis) / 12.0), 1.0 / 32.0, 16.0);
    }

    void beginStretch(double fromPosition)
    {
        st.start(tables, StretchTables::kMinLog2 + windowIndex + (np.hostSampleRate >= 88000.0 ? 1 : 0),
                 np.src, np.sliceStart, np.sliceEnd, loop, backwards, fromPosition, rate, stretchSeed);

        const bool freezeOn = stretchValue >= 255;
        st.setStretch(freezeOn ? 1.0 : stretchFactorFor(stretchValue), freezeOn);
        st.setBlur(stretchBlur);
        st.setMono(stretchMono);
        stretchSeed = stretchSeed * 1664525u + 1013904223u;
    }

    void clearRoll()
    {
        rollEveryFrames = 0.0;
        rollRowsLeft = 0;
        rollHits = 0;
        rollVolStep = 0.0f;
        rollPitchStep = 0;
        rollGate = 0.0;
        rollGain = 1.0f;
        rollPitchOffset = 0.0;
        gateEnv = 1.0f;
    }

    void rollHit()
    {
        retrigger();
        ++rollHits;
        rollGain = std::clamp(1.0f + rollVolStep * static_cast<float>(rollHits), 0.0f, 2.0f);
        rollPitchOffset = static_cast<double>(rollPitchStep) * rollHits;
    }

    void retrigger()
    {
        pos = backwards ? static_cast<double>(np.sliceEnd - 1) : static_cast<double>(np.sliceStart);
        directDone = false;
        if (np.timeMode != 0)
            restartWarp(pos);
        retrigGain *= retrigDecay;
        if (wTarget > 0.5f)
            beginStretch(pos);
    }

    void restartWarp(double from)
    {
        if (!warp.isAllocated())
            return;
        warp.start(np.src, np.sliceStart, np.sliceEnd, loop, backwards, from);
    }

    float trimFade(int idx) const
    {
        float fade = 1.0f;
        const float fromStart = static_cast<float>(idx - np.regionStart);
        const float toEnd = static_cast<float>(np.regionEnd - idx);
        if (np.fadeIn > 0.0f && fromStart < np.fadeIn)
            fade *= std::clamp(fromStart / np.fadeIn, 0.0f, 1.0f);
        if (np.fadeOut > 0.0f && toEnd < np.fadeOut)
            fade *= std::clamp(toEnd / np.fadeOut, 0.0f, 1.0f);
        return fade;
    }

    void renderWarp(float& l, float& r)
    {
        double t;
        if (np.timeMode == 2)
        {
            const double lines = static_cast<double>(std::max(1, np.fitLines));
            t = static_cast<double>(std::max(1, np.regionEnd - np.regionStart)) / (lines * std::max(1.0, framesPerLine));
        }
        else
        {
            const double hostBpm = 60.0 * np.hostSampleRate / (kLinesPerBeat * std::max(1.0, framesPerLine));
            t = srRatio * (np.sampleBpm > 0.0 ? hostBpm / np.sampleBpm : 1.0);
        }

        const double speed = std::clamp(t / rate, 0.02, 32.0);
        warp.render(l, r, rate, speed);

        pos = warp.position();
        const float fade = trimFade(std::clamp(static_cast<int>(pos), np.sliceStart, np.sliceEnd - 1));
        l *= fade;
        r *= fade;

        if (warp.isFinished())
            directDone = true;
    }

    void renderDirect(float& l, float& r)
    {
        const int ss = np.sliceStart;
        const int se = np.sliceEnd;
        const int idx = std::clamp(static_cast<int>(pos), ss, se - 1);
        const int next = std::min(idx + 1, se - 1);
        const float f = static_cast<float>(pos - static_cast<double>(idx));

        float fade = 1.0f;
        const float fromStart = static_cast<float>(idx - np.regionStart);
        const float toEnd = static_cast<float>(np.regionEnd - idx);
        if (np.fadeIn > 0.0f && fromStart < np.fadeIn)
            fade *= std::clamp(fromStart / np.fadeIn, 0.0f, 1.0f);
        if (np.fadeOut > 0.0f && toEnd < np.fadeOut)
            fade *= std::clamp(toEnd / np.fadeOut, 0.0f, 1.0f);

        l = (np.src.left[idx] * (1.0f - f) + np.src.left[next] * f) * fade;
        r = (np.src.right[idx] * (1.0f - f) + np.src.right[next] * f) * fade;

        pos += backwards ? -rate : rate;

        if (pos >= static_cast<double>(se) || pos < static_cast<double>(ss))
        {
            if (loop)
            {
                const double len = static_cast<double>(se - ss);
                double rel = std::fmod(pos - ss, len);
                if (rel < 0.0)
                    rel += len;
                pos = ss + rel;
            }
            else
            {
                directDone = true;
            }
        }
    }

    NoteParams np;
    const StretchTables* tables = nullptr;
    uint32_t stretchSeed = 1u;

    double pos = 0.0, rate = 1.0, srRatio = 1.0, pitch = 0.0, arpSemis = 0.0, lastSemis = 1.0e30;
    bool loop = true, backwards = false, directDone = false;

    int startTick = 0, cutTick = -1;
    float relGain = 1.0f, relStep = 0.0f;

    int stretchValue = 0, windowIndex = 3;
    float wS = 0.0f, wTarget = 0.0f;
    float level = 1.0f, panL = 1.0f, panR = 1.0f;

    int arpX = 0, arpY = 0, vibSpeed = 0, vibDepth = 0, tremSpeed = 0, tremDepth = 0;
    double slidePerTick = 0.0, vibPhase = 0.0, tremPhase = 0.0;
    int retrigEvery = 0;
    float retrigDecay = 1.0f, retrigGain = 1.0f;
    double rollEveryFrames = 0.0, rollCounter = 0.0, rollGate = 0.0, rollPitchOffset = 0.0;
    int rollRowsLeft = 0, rollHits = 0, rollPitchStep = 0;
    float rollVolStep = 0.0f, rollGain = 1.0f, gateEnv = 1.0f;
    float stretchBlur = 0.0f, stretchMono = 0.0f;
};

class TrackEngine
{
public:
    TrackState ts;

    void prepare(const StretchTables* t)
    {
        tables = t;
        for (auto& v : voices)
        {
            if (!v.st.isAllocated())
                v.st.allocate();
            if (!v.warp.isAllocated())
                v.warp.allocate();
            v.active = false;
        }
    }

    void reset()
    {
        for (auto& v : voices)
        {
            v.active = false;
            v.st.stop();
        }
        volumeSlide = 0.0f;
        ts = TrackState();
    }

    void setTiming(double framesPerLine)
    {
        for (auto& v : voices)
            v.framesPerLine = framesPerLine;
    }

    void cutCurrent()
    {
        current().beginRelease(128);
    }

    void processRow(bool hasNote, NoteParams params, int command, int x, int y, const CommandExtras& ex,
                    double framesPerLine, double /*unused1*/ = 0.0, bool /*unused2*/ = false)
    {
        const int v = (x << 4) | y;
        current().beginRow();
        volumeSlide = 0.0f;

        if (hasNote)
            ts = TrackState();

        switch (command)
        {
            case kStretch:
                ts.stretch.amount = v;
                if (ex.e1 > 0)
                    ts.stretch.window = std::clamp(ex.e1 - 1, 0, StretchTables::kNumSizes - 1);
                ts.stretch.position = std::clamp(ex.e2, 0, 100) / 100.0f;
                ts.stretch.blur = std::clamp(ex.e3, 0, 100) / 100.0f;
                ts.stretch.mono = std::clamp(ex.e4, 0, 100) / 100.0f;
                break;
            case kStretchWindow: ts.stretch.window = std::clamp(x, 0, StretchTables::kNumSizes - 1); break;
            case kReverse:       ts.reverse = v != 0; break;
            case kLevel:         ts.level = static_cast<float>(v) / 255.0f; break;
            case kPan:           ts.setPan((static_cast<float>(v) - 128.0f) / 127.0f); break;
            default: break;
        }

        if (hasNote)
        {
            if (command == kSampleOffset)
                params.startFraction = static_cast<double>(v) / 256.0;
            if (command == kDelay)
                params.startTick = std::clamp(x, 0, kTicksPerLine - 1);

            current().beginRelease(128);
            index ^= 1;
            current().trigger(params, ts, tables, seedCounter);
            seedCounter = seedCounter * 1664525u + 1013904223u;
        }

        auto& voice = current();
        if (!voice.active)
            return;

        if (!hasNote)
        {
            switch (command)
            {
                case kStretch:       voice.setStretch(ts.stretch, false); break;
                case kReverse:       voice.setReverse(ts.reverse); break;
                case kLevel:         voice.setLevel(ts.level); break;
                case kPan:           voice.setPan(ts.panL, ts.panR); break;
                default: break;
            }
        }

        if (command == kVolumeSlide)
            volumeSlide = static_cast<float>(x - y) / 64.0f;

        voice.applyCommand(command, x, y, ex, framesPerLine);
    }

    void tick(int t)
    {
        current().tick(t);
        if (t > 0 && volumeSlide != 0.0f)
            current().addLevel(volumeSlide);
    }

    void render(float trackGain, float& l, float& r)
    {
        for (auto& v : voices)
            v.render(trackGain, l, r);
    }

    Voice& current() { return voices[static_cast<size_t>(index)]; }
    const Voice& current() const { return voices[static_cast<size_t>(index)]; }

private:
    std::array<Voice, 2> voices;
    int index = 0;
    float volumeSlide = 0.0f;
    uint32_t seedCounter = 12345u;
    const StretchTables* tables = nullptr;
};

}  // namespace ft