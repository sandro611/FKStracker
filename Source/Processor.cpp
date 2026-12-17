#include "Processor.h"
#include "Editor.h"

static_assert(FrankensteinAudioProcessor::maxSlices + 1 == ft::kMaxSlicePoints && FrankensteinAudioProcessor::ticksPerLine == ft::kTicksPerLine,
              "Slice and tick constants must match TrackerEngine.h");
#define FT_SAME(a, b) (static_cast<int>(FrankensteinAudioProcessor::a) == static_cast<int>(ft::b))
static_assert(FT_SAME(CmdExtend, kExtend) && FT_SAME(CmdVibrato, kVibrato) && FT_SAME(CmdArpeggio, kArpeggio)
              && FT_SAME(CmdRoll, kRoll) && FT_SAME(CmdDelay, kDelay) && FT_SAME(CmdCut, kCut)
              && FT_SAME(CmdSlideUp, kSlideUp) && FT_SAME(CmdSlideDown, kSlideDown) && FT_SAME(CmdTremolo, kTremolo)
              && FT_SAME(CmdVolumeSlide, kVolumeSlide) && FT_SAME(CmdPan, kPan) && FT_SAME(CmdSampleOffset, kSampleOffset)
              && FT_SAME(CmdRetrigger, kRetrigger) && FT_SAME(CmdReverse, kReverse) && FT_SAME(CmdStretch, kStretch)
              && FT_SAME(CmdStretchWindow, kStretchWindow) && FT_SAME(CmdLevel, kLevel) && FT_SAME(numCommands, kNumCommands),
              "Command numbers in Processor.h and TrackerEngine.h must agree");
#undef FT_SAME

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

struct FrankensteinAudioProcessor::Sample
{
    juce::AudioBuffer<float> audio;
    juce::String name;
    double sampleRate = 44100.0;
};

namespace
{
constexpr double linesPerQuarter = 4.0;
constexpr int kSliceChoices[6] { 1, 2, 4, 8, 16, 32 };

thread_local bool gPushingParameters = false;

juce::StringArray makePatternNames()
{
    juce::StringArray names;
    for (int pattern = 0; pattern < FrankensteinAudioProcessor::patternCount; ++pattern)
        names.add(juce::String(pattern + 1).paddedLeft('0', 2));
    return names;
}

juce::StringArray makeLengthNames()
{
    return { "16 lines", "32 lines", "64 lines", "128 lines" };
}

juce::StringArray makeTimeModeNames()
{
    return { "Original speed", "Keep tempo", "Fit to lines" };
}

juce::StringArray makeSliceChoiceNames()
{
    return { "1", "2", "4", "8", "16", "32" };
}

juce::String parameterId(const juce::String& prefix, int index)
{
    return prefix + juce::String(index + 1);
}

juce::String trkParamId(int channel, const juce::String& suffix)
{
    return "trk" + juce::String(channel + 1) + "_" + suffix;
}

int sliceCountToChoiceIndex(int sliceCount)
{
    int bestIndex = 0;
    int bestDiff = std::abs(kSliceChoices[0] - sliceCount);
    for (int i = 1; i < 6; ++i)
    {
        const int diff = std::abs(kSliceChoices[i] - sliceCount);
        if (diff < bestDiff)
        {
            bestDiff = diff;
            bestIndex = i;
        }
    }
    return bestIndex;
}

void setParamPlain(juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId, float plainValue)
{
    if (auto* p = apvts.getParameter(paramId))
    {
        const float norm = p->convertTo0to1(plainValue);
        if (std::fabs(p->getValue() - norm) > 1.0e-5f)
            p->setValueNotifyingHost(norm);
    }
}

juce::NormalisableRange<float> skewedRange(float minV, float maxV, float interval, float midPoint)
{
    juce::NormalisableRange<float> range(minV, maxV, interval);
    range.setSkewForCentre(midPoint);
    return range;
}
}

juce::AudioProcessor::BusesProperties FrankensteinAudioProcessor::makeBusesProperties()
{
    auto buses = BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true);
    for (int channel = 0; channel < channelCount; ++channel)
        buses = buses.withOutput("Track " + juce::String(channel + 1), juce::AudioChannelSet::stereo(), false);   // off until the host switches it on
    return buses;
}

FrankensteinAudioProcessor::FrankensteinAudioProcessor()
    : AudioProcessor(makeBusesProperties()),
      parameters(*this, nullptr, "FRANKENSTEIN", createParameterLayout())
{
    cacheParameterPointers();
    registerParameterListeners();
    activeMidiNotes.fill(-1);
    for (int channel = 0; channel < channelCount; ++channel)
    {
        currentSamples[static_cast<size_t>(channel)].store(nullptr, std::memory_order_relaxed);
        sliceCounts[static_cast<size_t>(channel)].store(16, std::memory_order_relaxed);
        sampleMissing[static_cast<size_t>(channel)].store(false, std::memory_order_relaxed);
        expectedSampleNames[static_cast<size_t>(channel)].clear();
        fxParamDirty[static_cast<size_t>(channel)].store(true, std::memory_order_relaxed);
    }
    for (auto& settings : sampleSettings)
        buildEqualSlicePoints(settings, 16);
    initialiseEmptyPatterns();

    restoreLibraryFolder();
    restorePatternFolder();
}

FrankensteinAudioProcessor::~FrankensteinAudioProcessor()
{
    for (const auto& id : registeredTrackParamIds)
        parameters.removeParameterListener(id, this);
}

void FrankensteinAudioProcessor::ensureFormatsRegistered()
{
    std::call_once(formatsOnce, [this] { formatManager.registerBasicFormats(); });
}

juce::AudioProcessorEditor* FrankensteinAudioProcessor::createEditor()
{
    return new FrankensteinAudioProcessorEditor(*this);
}

juce::AudioProcessorValueTreeState::ParameterLayout FrankensteinAudioProcessor::createParameterLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> layout;

    layout.push_back(std::make_unique<AudioParameterChoice>(ParameterID { "pattern", 1 }, "Pattern", makePatternNames(), 0));
    layout.push_back(std::make_unique<AudioParameterChoice>(ParameterID { "length", 1 }, "Pattern length", makeLengthNames(), 2));
    layout.push_back(std::make_unique<AudioParameterChoice>(ParameterID { "clipMode", 1 }, "Clip change",
                                                            StringArray { "Free: any time", "Quantized: at clip end" }, 0));
    layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "tempo", 1 }, "Tempo", NormalisableRange<float>(40.0f, 240.0f, 0.1f), 120.0f));
    layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { "master", 1 }, "Master", NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.8f));
    layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { "run", 1 }, "Run", false));
    layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { "hostSync", 1 }, "Host sync", true));

    const std::array<float, fx::kEqBands> eqDefaults { 60.0f, 150.0f, 350.0f, 800.0f, 1800.0f, 4000.0f, 8000.0f, 12000.0f };
    const std::array<float, fx::kCrossovers> xoverDefaults { 120.0f, 1000.0f, 6000.0f };

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const String tName = "Track " + String(channel + 1);

        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { parameterId("volume", channel), 1 },
                                                               tName + " level",
                                                               NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.85f));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { parameterId("mute", channel), 1 },
                                                              tName + " mute", false));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { parameterId("direct", channel), 1 },
                                                              tName + " own output only", false));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { parameterId("solo", channel), 1 },
                                                              tName + " solo", false));

        // Sample parameters
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "trimStart"), 1 },
                                                               tName + " Trim Start", NormalisableRange<float>(0.0f, 1.0f, 0.0001f), 0.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "trimEnd"), 1 },
                                                               tName + " Trim End", NormalisableRange<float>(0.0f, 1.0f, 0.0001f), 1.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "fadeIn"), 1 },
                                                               tName + " Fade In", NormalisableRange<float>(0.0f, 1.0f, 0.0001f), 0.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "fadeOut"), 1 },
                                                               tName + " Fade Out", NormalisableRange<float>(0.0f, 1.0f, 0.0001f), 0.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "gain"), 1 },
                                                               tName + " Sample Gain", NormalisableRange<float>(0.0f, 4.0f, 0.01f), 1.0f));
        layout.push_back(std::make_unique<AudioParameterInt>(ParameterID { trkParamId(channel, "tuneSemi"), 1 },
                                                             tName + " Tune Semitones", -24, 24, 0));
        layout.push_back(std::make_unique<AudioParameterInt>(ParameterID { trkParamId(channel, "tuneCents"), 1 },
                                                             tName + " Tune Cents", -100, 100, 0));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "loop"), 1 },
                                                              tName + " Loop Slice", true));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "reverse"), 1 },
                                                              tName + " Reverse Sample", false));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "normalize"), 1 },
                                                              tName + " Normalize Sample", false));
        layout.push_back(std::make_unique<AudioParameterChoice>(ParameterID { trkParamId(channel, "timeMode"), 1 },
                                                                tName + " Time Mode", makeTimeModeNames(), 0));
        layout.push_back(std::make_unique<AudioParameterInt>(ParameterID { trkParamId(channel, "fitLines"), 1 },
                                                             tName + " Fit Lines", 0, 256, 0));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "sampleBpm"), 1 },
                                                               tName + " Sample BPM", NormalisableRange<float>(0.0f, 300.0f, 0.1f), 0.0f));
        layout.push_back(std::make_unique<AudioParameterChoice>(ParameterID { trkParamId(channel, "slices"), 1 },
                                                                tName + " Slice Count", makeSliceChoiceNames(), 4));

        // Mono / stereo output of the track
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "mono"), 1 },
                                                              tName + " Mono", false));

        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "pan"), 1 },
                                                               tName + " Pan", juce::NormalisableRange<float>(-1.0f, 1.0f, 0.01f), 0.0f));

        // HPF / LPF filters
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "hpfOn"), 1 },
                                                              tName + " HPF On", false));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "hpfFreq"), 1 },
                                                               tName + " HPF Freq", skewedRange(fx::kMinFreq, fx::kMaxFreq, 1.0f, 1000.0f), 80.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "hpfQ"), 1 },
                                                               tName + " HPF Q", skewedRange(0.3f, 10.0f, 0.01f, 1.0f), 0.707f));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "lpfOn"), 1 },
                                                              tName + " LPF On", false));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "lpfFreq"), 1 },
                                                               tName + " LPF Freq", skewedRange(fx::kMinFreq, fx::kMaxFreq, 1.0f, 1000.0f), 12000.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "lpfQ"), 1 },
                                                               tName + " LPF Q", skewedRange(0.3f, 10.0f, 0.01f, 1.0f), 0.707f));

        // 8-band EQ
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "eqOn"), 1 },
                                                              tName + " EQ On", true));
        for (int b = 0; b < fx::kEqBands; ++b)
        {
            const String bPrefix = "eq" + String(b + 1);
            const String bName = tName + " EQ" + String(b + 1);
            const float defaultQ = (b == 0 || b == fx::kEqBands - 1) ? 0.707f : 1.0f;
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, bPrefix + "_freq"), 1 },
                                                                   bName + " Freq", skewedRange(fx::kMinFreq, fx::kMaxFreq, 1.0f, 1000.0f), eqDefaults[static_cast<size_t>(b)]));
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, bPrefix + "_gain"), 1 },
                                                                   bName + " Gain", NormalisableRange<float>(-fx::kMaxEqGain, fx::kMaxEqGain, 0.1f), 0.0f));
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, bPrefix + "_q"), 1 },
                                                                   bName + " Q", skewedRange(0.2f, 10.0f, 0.01f, 1.0f), defaultQ));
        }

        // Multiband Compressor
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "compOn"), 1 },
                                                              tName + " Comp On", false));
        for (int c = 0; c < fx::kCrossovers; ++c)
        {
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "xover" + String(c + 1)), 1 },
                                                                   tName + " Crossover " + String(c + 1),
                                                                   skewedRange(40.0f, 18000.0f, 1.0f, 1000.0f),
                                                                   xoverDefaults[static_cast<size_t>(c)]));
        }
        for (int b = 0; b < fx::kCompBands; ++b)
        {
            const String bPrefix = "comp" + String(b + 1);
            const String bName = tName + " Comp B" + String(b + 1);
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, bPrefix + "_thresh"), 1 },
                                                                   bName + " Thresh", NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -20.0f));
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, bPrefix + "_ratio"), 1 },
                                                                   bName + " Ratio", skewedRange(1.0f, 20.0f, 0.1f, 4.0f), 2.0f));
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, bPrefix + "_attack"), 1 },
                                                                   bName + " Attack", skewedRange(0.5f, 300.0f, 0.1f, 20.0f), 10.0f));
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, bPrefix + "_release"), 1 },
                                                                   bName + " Release", skewedRange(5.0f, 2000.0f, 1.0f, 200.0f), 120.0f));
            layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, bPrefix + "_makeup"), 1 },
                                                                   bName + " Makeup", NormalisableRange<float>(-12.0f, 24.0f, 0.1f), 0.0f));
            layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, bPrefix + "_bypass"), 1 },
                                                                  bName + " Bypass", false));
        }

        // Saturation
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "satOn"), 1 }, tName + " Sat On", false));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "satDrive"), 1 }, tName + " Sat Drive", NormalisableRange<float>(0.0f, 36.0f, 0.1f), 6.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "satWarmth"), 1 }, tName + " Sat Warmth", NormalisableRange<float>(0.0f, 100.0f, 1.0f), 0.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "satTone"), 1 }, tName + " Sat Tone", skewedRange(500.0f, 20000.0f, 1.0f, 4000.0f), 12000.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "satMix"), 1 }, tName + " Sat Mix", NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "satOutput"), 1 }, tName + " Sat Output", NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f));

        // Echo
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "echoOn"), 1 }, tName + " Echo On", false));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "echoSync"), 1 }, tName + " Echo Sync", true));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "echoTime"), 1 }, tName + " Echo Time", skewedRange(5.0f, 2000.0f, 1.0f, 300.0f), 350.0f));
        layout.push_back(std::make_unique<AudioParameterInt>(ParameterID { trkParamId(channel, "echoLines"), 1 }, tName + " Echo Lines", 1, 16, 3));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "echoFeedback"), 1 }, tName + " Echo Feedback", NormalisableRange<float>(0.0f, 95.0f, 1.0f), 40.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "echoTone"), 1 }, tName + " Echo Tone", skewedRange(500.0f, 20000.0f, 1.0f, 4000.0f), 6000.0f));
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "echoPingPong"), 1 }, tName + " Echo Ping-Pong", true));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "echoMix"), 1 }, tName + " Echo Mix", NormalisableRange<float>(0.0f, 100.0f, 1.0f), 30.0f));

        // Reverb
        layout.push_back(std::make_unique<AudioParameterBool>(ParameterID { trkParamId(channel, "reverbOn"), 1 }, tName + " Reverb On", false));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "reverbSize"), 1 }, tName + " Reverb Size", NormalisableRange<float>(0.0f, 100.0f, 1.0f), 50.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "reverbDamping"), 1 }, tName + " Reverb Damping", NormalisableRange<float>(0.0f, 100.0f, 1.0f), 50.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "reverbPreDelay"), 1 }, tName + " Reverb Pre-Delay", NormalisableRange<float>(0.0f, 150.0f, 1.0f), 10.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "reverbWidth"), 1 }, tName + " Reverb Width", NormalisableRange<float>(0.0f, 100.0f, 1.0f), 100.0f));
        layout.push_back(std::make_unique<AudioParameterFloat>(ParameterID { trkParamId(channel, "reverbMix"), 1 }, tName + " Reverb Mix", NormalisableRange<float>(0.0f, 100.0f, 1.0f), 25.0f));
    }

    return { layout.begin(), layout.end() };
}

void FrankensteinAudioProcessor::cacheParameterPointers()
{
    auto& cache = parameterPointers;
    cache.run = parameters.getRawParameterValue("run");
    cache.hostSync = parameters.getRawParameterValue("hostSync");
    cache.master = parameters.getRawParameterValue("master");
    cache.tempo = parameters.getRawParameterValue("tempo");
    cache.pattern = parameters.getRawParameterValue("pattern");
    cache.clipMode = parameters.getRawParameterValue("clipMode");
    cache.length = parameters.getRawParameterValue("length");

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        cache.volume[index] = parameters.getRawParameterValue(parameterId("volume", channel));
        cache.mute[index] = parameters.getRawParameterValue(parameterId("mute", channel));
        cache.solo[index] = parameters.getRawParameterValue(parameterId("solo", channel));
        cache.direct[index] = parameters.getRawParameterValue(parameterId("direct", channel));

        auto& sp = cache.sample[index];
        sp.trimStart = parameters.getRawParameterValue(trkParamId(channel, "trimStart"));
        sp.trimEnd = parameters.getRawParameterValue(trkParamId(channel, "trimEnd"));
        sp.fadeIn = parameters.getRawParameterValue(trkParamId(channel, "fadeIn"));
        sp.fadeOut = parameters.getRawParameterValue(trkParamId(channel, "fadeOut"));
        sp.gain = parameters.getRawParameterValue(trkParamId(channel, "gain"));
        sp.tuneSemi = parameters.getRawParameterValue(trkParamId(channel, "tuneSemi"));
        sp.tuneCents = parameters.getRawParameterValue(trkParamId(channel, "tuneCents"));
        sp.loop = parameters.getRawParameterValue(trkParamId(channel, "loop"));
        sp.reverse = parameters.getRawParameterValue(trkParamId(channel, "reverse"));
        sp.normalize = parameters.getRawParameterValue(trkParamId(channel, "normalize"));
        sp.timeMode = parameters.getRawParameterValue(trkParamId(channel, "timeMode"));
        sp.fitLines = parameters.getRawParameterValue(trkParamId(channel, "fitLines"));
        sp.sampleBpm = parameters.getRawParameterValue(trkParamId(channel, "sampleBpm"));
        sp.slices = parameters.getRawParameterValue(trkParamId(channel, "slices"));

        auto& fp = cache.fx[index];
        fp.mono = parameters.getRawParameterValue(trkParamId(channel, "mono"));
        fp.pan = parameters.getRawParameterValue(trkParamId(channel, "pan"));
        fp.hpfOn = parameters.getRawParameterValue(trkParamId(channel, "hpfOn"));
        fp.hpfFreq = parameters.getRawParameterValue(trkParamId(channel, "hpfFreq"));
        fp.hpfQ = parameters.getRawParameterValue(trkParamId(channel, "hpfQ"));
        fp.lpfOn = parameters.getRawParameterValue(trkParamId(channel, "lpfOn"));
        fp.lpfFreq = parameters.getRawParameterValue(trkParamId(channel, "lpfFreq"));
        fp.lpfQ = parameters.getRawParameterValue(trkParamId(channel, "lpfQ"));

        fp.eqOn = parameters.getRawParameterValue(trkParamId(channel, "eqOn"));
        for (int b = 0; b < fx::kEqBands; ++b)
        {
            const auto bi = static_cast<size_t>(b);
            const juce::String p = "eq" + juce::String(b + 1);
            fp.eqFreq[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_freq"));
            fp.eqGain[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_gain"));
            fp.eqQ[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_q"));
        }

        fp.compOn = parameters.getRawParameterValue(trkParamId(channel, "compOn"));
        for (int c = 0; c < fx::kCrossovers; ++c)
            fp.xover[static_cast<size_t>(c)] = parameters.getRawParameterValue(trkParamId(channel, "xover" + juce::String(c + 1)));

        for (int b = 0; b < fx::kCompBands; ++b)
        {
            const auto bi = static_cast<size_t>(b);
            const juce::String p = "comp" + juce::String(b + 1);
            fp.compThresh[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_thresh"));
            fp.compRatio[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_ratio"));
            fp.compAttack[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_attack"));
            fp.compRelease[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_release"));
            fp.compMakeup[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_makeup"));
            fp.compBypass[bi] = parameters.getRawParameterValue(trkParamId(channel, p + "_bypass"));
        }

        fp.satOn = parameters.getRawParameterValue(trkParamId(channel, "satOn"));
        fp.satDrive = parameters.getRawParameterValue(trkParamId(channel, "satDrive"));
        fp.satWarmth = parameters.getRawParameterValue(trkParamId(channel, "satWarmth"));
        fp.satTone = parameters.getRawParameterValue(trkParamId(channel, "satTone"));
        fp.satMix = parameters.getRawParameterValue(trkParamId(channel, "satMix"));
        fp.satOutput = parameters.getRawParameterValue(trkParamId(channel, "satOutput"));

        fp.echoOn = parameters.getRawParameterValue(trkParamId(channel, "echoOn"));
        fp.echoSync = parameters.getRawParameterValue(trkParamId(channel, "echoSync"));
        fp.echoTime = parameters.getRawParameterValue(trkParamId(channel, "echoTime"));
        fp.echoLines = parameters.getRawParameterValue(trkParamId(channel, "echoLines"));
        fp.echoFeedback = parameters.getRawParameterValue(trkParamId(channel, "echoFeedback"));
        fp.echoTone = parameters.getRawParameterValue(trkParamId(channel, "echoTone"));
        fp.echoPingPong = parameters.getRawParameterValue(trkParamId(channel, "echoPingPong"));
        fp.echoMix = parameters.getRawParameterValue(trkParamId(channel, "echoMix"));

        fp.reverbOn = parameters.getRawParameterValue(trkParamId(channel, "reverbOn"));
        fp.reverbSize = parameters.getRawParameterValue(trkParamId(channel, "reverbSize"));
        fp.reverbDamping = parameters.getRawParameterValue(trkParamId(channel, "reverbDamping"));
        fp.reverbPreDelay = parameters.getRawParameterValue(trkParamId(channel, "reverbPreDelay"));
        fp.reverbWidth = parameters.getRawParameterValue(trkParamId(channel, "reverbWidth"));
        fp.reverbMix = parameters.getRawParameterValue(trkParamId(channel, "reverbMix"));
    }
}

void FrankensteinAudioProcessor::registerParameterListeners()
{
    const auto add = [this](const juce::String& id)
    {
        registeredTrackParamIds.add(id);
        parameters.addParameterListener(id, this);
    };

    for (int channel = 0; channel < channelCount; ++channel)
    {
        for (const auto* s : { "trimStart", "trimEnd", "fadeIn", "fadeOut", "gain", "tuneSemi", "tuneCents",
                               "loop", "reverse", "normalize", "timeMode", "fitLines", "sampleBpm", "slices" })
            add(trkParamId(channel, s));

        for (const auto* s : { "mono", "pan", "hpfOn", "hpfFreq", "hpfQ", "lpfOn", "lpfFreq", "lpfQ", "eqOn", "compOn",
                               "xover1", "xover2", "xover3",
                               "satOn", "satDrive", "satWarmth", "satTone", "satMix", "satOutput",
                               "echoOn", "echoSync", "echoTime", "echoLines", "echoFeedback", "echoTone", "echoPingPong", "echoMix",
                               "reverbOn", "reverbSize", "reverbDamping", "reverbPreDelay", "reverbWidth", "reverbMix" })
            add(trkParamId(channel, s));

        for (int b = 0; b < fx::kEqBands; ++b)
        {
            const juce::String p = "eq" + juce::String(b + 1);
            add(trkParamId(channel, p + "_freq"));
            add(trkParamId(channel, p + "_gain"));
            add(trkParamId(channel, p + "_q"));
        }

        for (int b = 0; b < fx::kCompBands; ++b)
        {
            const juce::String p = "comp" + juce::String(b + 1);
            add(trkParamId(channel, p + "_thresh"));
            add(trkParamId(channel, p + "_ratio"));
            add(trkParamId(channel, p + "_attack"));
            add(trkParamId(channel, p + "_release"));
            add(trkParamId(channel, p + "_makeup"));
            add(trkParamId(channel, p + "_bypass"));
        }
    }
}

void FrankensteinAudioProcessor::parameterChanged(const juce::String& parameterID, float)
{
    if (gPushingParameters || !parameterID.startsWith("trk"))
        return;

    const int underscore = parameterID.indexOfChar('_');
    if (underscore <= 3)
        return;

    const int channel = parameterID.substring(3, underscore).getIntValue() - 1;
    if (channel < 0 || channel >= channelCount)
        return;

    const auto index = static_cast<size_t>(channel);
    const auto suffix = parameterID.substring(underscore + 1);

    const bool isSampleParam = (suffix == "trimStart" || suffix == "trimEnd" || suffix == "fadeIn" || suffix == "fadeOut"
                             || suffix == "gain" || suffix == "tuneSemi" || suffix == "tuneCents" || suffix == "loop"
                             || suffix == "reverse" || suffix == "normalize" || suffix == "timeMode"
                             || suffix == "fitLines" || suffix == "sampleBpm" || suffix == "slices");

    if (isSampleParam)
    {
        if (suffix == "slices")
            sliceAutomationPending[index].store(true, std::memory_order_release);
        else if (suffix == "reverse")
            reverseAutomationPending[index].store(true, std::memory_order_release);
        else if (suffix == "normalize")
            normalizeAutomationPending[index].store(true, std::memory_order_release);
        sampleUiDirty[index].store(true, std::memory_order_release);
    }
    else
    {
        fxParamDirty[index].store(true, std::memory_order_release);
        fxUiDirty[index].store(true, std::memory_order_release);
    }
}

void FrankensteinAudioProcessor::applyPendingAutomationUpdates()
{
    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        const auto& sp = parameterPointers.sample[index];

        if (sliceAutomationPending[index].exchange(false, std::memory_order_acquire))
        {
            const int choice = juce::jlimit(0, 5, juce::roundToInt(sp.slices->load()));
            const int wanted = kSliceChoices[choice];
            const juce::SpinLock::ScopedLockType lock(settingsLock);
            buildEqualSlicePoints(sampleSettings[index], wanted);
            sliceCounts[index].store(wanted, std::memory_order_relaxed);
        }

        if (reverseAutomationPending[index].exchange(false, std::memory_order_acquire))
        {
            const bool rev = sp.reverse->load() > 0.5f;
            const juce::SpinLock::ScopedLockType lock(settingsLock);
            if (sampleSettings[index].reverse != rev)
            {
                sampleSettings[index].reverse = rev;
                const auto first = sampleSettings[index].slicePoints[0];
                const auto last = sampleSettings[index].slicePoints[static_cast<size_t>(sampleSettings[index].slicePointCount - 1)];
                for (int i = 0; i < sampleSettings[index].slicePointCount; ++i)
                    sampleSettings[index].slicePoints[static_cast<size_t>(i)] = (first + last) - sampleSettings[index].slicePoints[static_cast<size_t>(i)];
                for (int i = 0; i < sampleSettings[index].slicePointCount / 2; ++i)
                    std::swap(sampleSettings[index].slicePoints[static_cast<size_t>(i)],
                              sampleSettings[index].slicePoints[static_cast<size_t>(sampleSettings[index].slicePointCount - 1 - i)]);
            }
        }

        if (normalizeAutomationPending[index].exchange(false, std::memory_order_acquire))
        {
            const bool norm = sp.normalize->load() > 0.5f;
            {
                const juce::SpinLock::ScopedLockType lock(settingsLock);
                sampleSettings[index].normalize = norm;
            }
            if (norm)
            {
                const juce::SpinLock::ScopedLockType lock(sampleLock);
                if (auto* sample = currentSamples[index].load(std::memory_order_acquire))
                {
                    const auto frames = sample->audio.getNumSamples();
                    const auto peak = frames > 0 ? sample->audio.getMagnitude(0, frames) : 0.0f;
                    if (peak > 0.0f)
                        sample->audio.applyGain(0, frames, 1.0f / peak);
                }
            }
        }
    }
}

void FrankensteinAudioProcessor::beginTrackGesture(int channel, const juce::String& suffix)
{
    if (channel < 0 || channel >= channelCount)
        return;
    if (auto* p = parameters.getParameter(trkParamId(channel, suffix)))
        p->beginChangeGesture();
}

void FrankensteinAudioProcessor::endTrackGesture(int channel, const juce::String& suffix)
{
    if (channel < 0 || channel >= channelCount)
        return;
    if (auto* p = parameters.getParameter(trkParamId(channel, suffix)))
        p->endChangeGesture();
}

bool FrankensteinAudioProcessor::consumeFxUiDirty(int channel)
{
    if (channel < 0 || channel >= channelCount)
        return false;
    return fxUiDirty[static_cast<size_t>(channel)].exchange(false, std::memory_order_acquire);
}

bool FrankensteinAudioProcessor::consumeSampleUiDirty(int channel)
{
    if (channel < 0 || channel >= channelCount)
        return false;
    applyPendingAutomationUpdates();
    return sampleUiDirty[static_cast<size_t>(channel)].exchange(false, std::memory_order_acquire);
}

fx::TrackFxSettings FrankensteinAudioProcessor::readTrackFxFromParameters(int channel) const
{
    const auto index = static_cast<size_t>(juce::jlimit(0, channelCount - 1, channel));
    const auto& fp = parameterPointers.fx[index];
    fx::TrackFxSettings s;

    s.mono = fp.mono->load() > 0.5f;
    s.pan = fp.pan->load();
    s.hpf.on = fp.hpfOn->load() > 0.5f;
    s.hpf.freq = fp.hpfFreq->load();
    s.hpf.q = fp.hpfQ->load();
    s.lpf.on = fp.lpfOn->load() > 0.5f;
    s.lpf.freq = fp.lpfFreq->load();
    s.lpf.q = fp.lpfQ->load();

    s.eqOn = fp.eqOn->load() > 0.5f;
    for (int b = 0; b < fx::kEqBands; ++b)
    {
        const auto bi = static_cast<size_t>(b);
        s.eq[bi].freq = fp.eqFreq[bi]->load();
        s.eq[bi].gain = fp.eqGain[bi]->load();
        s.eq[bi].q = fp.eqQ[bi]->load();
    }

    s.compOn = fp.compOn->load() > 0.5f;
    for (int c = 0; c < fx::kCrossovers; ++c)
        s.crossover[static_cast<size_t>(c)] = fp.xover[static_cast<size_t>(c)]->load();

    for (int b = 0; b < fx::kCompBands; ++b)
    {
        const auto bi = static_cast<size_t>(b);
        s.comp[bi].threshold = fp.compThresh[bi]->load();
        s.comp[bi].ratio = fp.compRatio[bi]->load();
        s.comp[bi].attack = fp.compAttack[bi]->load();
        s.comp[bi].release = fp.compRelease[bi]->load();
        s.comp[bi].makeup = fp.compMakeup[bi]->load();
        s.comp[bi].bypass = fp.compBypass[bi]->load() > 0.5f;
    }

    s.sat.on = fp.satOn->load() > 0.5f;
    s.sat.drive = fp.satDrive->load();
    s.sat.warmth = fp.satWarmth->load();
    s.sat.tone = fp.satTone->load();
    s.sat.mix = fp.satMix->load();
    s.sat.output = fp.satOutput->load();

    s.echo.on = fp.echoOn->load() > 0.5f;
    s.echo.sync = fp.echoSync->load() > 0.5f;
    s.echo.timeMs = fp.echoTime->load();
    s.echo.lines = juce::roundToInt(fp.echoLines->load());
    s.echo.feedback = fp.echoFeedback->load();
    s.echo.tone = fp.echoTone->load();
    s.echo.pingPong = fp.echoPingPong->load() > 0.5f;
    s.echo.mix = fp.echoMix->load();

    s.reverb.on = fp.reverbOn->load() > 0.5f;
    s.reverb.size = fp.reverbSize->load();
    s.reverb.damping = fp.reverbDamping->load();
    s.reverb.preDelay = fp.reverbPreDelay->load();
    s.reverb.width = fp.reverbWidth->load();
    s.reverb.mix = fp.reverbMix->load();

    s.sanitize();
    return s;
}

void FrankensteinAudioProcessor::pushTrackFxToParameters(int channel, const fx::TrackFxSettings& s)
{
    gPushingParameters = true;

    setParamPlain(parameters, trkParamId(channel, "mono"), s.mono ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "pan"), s.pan);
    setParamPlain(parameters, trkParamId(channel, "hpfOn"), s.hpf.on ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "hpfFreq"), s.hpf.freq);
    setParamPlain(parameters, trkParamId(channel, "hpfQ"), s.hpf.q);
    setParamPlain(parameters, trkParamId(channel, "lpfOn"), s.lpf.on ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "lpfFreq"), s.lpf.freq);
    setParamPlain(parameters, trkParamId(channel, "lpfQ"), s.lpf.q);

    setParamPlain(parameters, trkParamId(channel, "eqOn"), s.eqOn ? 1.0f : 0.0f);
    for (int b = 0; b < fx::kEqBands; ++b)
    {
        const auto bi = static_cast<size_t>(b);
        const juce::String p = "eq" + juce::String(b + 1);
        setParamPlain(parameters, trkParamId(channel, p + "_freq"), s.eq[bi].freq);
        setParamPlain(parameters, trkParamId(channel, p + "_gain"), s.eq[bi].gain);
        setParamPlain(parameters, trkParamId(channel, p + "_q"), s.eq[bi].q);
    }

    setParamPlain(parameters, trkParamId(channel, "compOn"), s.compOn ? 1.0f : 0.0f);
    for (int c = 0; c < fx::kCrossovers; ++c)
        setParamPlain(parameters, trkParamId(channel, "xover" + juce::String(c + 1)), s.crossover[static_cast<size_t>(c)]);

    for (int b = 0; b < fx::kCompBands; ++b)
    {
        const auto bi = static_cast<size_t>(b);
        const juce::String p = "comp" + juce::String(b + 1);
        setParamPlain(parameters, trkParamId(channel, p + "_thresh"), s.comp[bi].threshold);
        setParamPlain(parameters, trkParamId(channel, p + "_ratio"), s.comp[bi].ratio);
        setParamPlain(parameters, trkParamId(channel, p + "_attack"), s.comp[bi].attack);
        setParamPlain(parameters, trkParamId(channel, p + "_release"), s.comp[bi].release);
        setParamPlain(parameters, trkParamId(channel, p + "_makeup"), s.comp[bi].makeup);
        setParamPlain(parameters, trkParamId(channel, p + "_bypass"), s.comp[bi].bypass ? 1.0f : 0.0f);
    }

    setParamPlain(parameters, trkParamId(channel, "satOn"), s.sat.on ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "satDrive"), s.sat.drive);
    setParamPlain(parameters, trkParamId(channel, "satWarmth"), s.sat.warmth);
    setParamPlain(parameters, trkParamId(channel, "satTone"), s.sat.tone);
    setParamPlain(parameters, trkParamId(channel, "satMix"), s.sat.mix);
    setParamPlain(parameters, trkParamId(channel, "satOutput"), s.sat.output);

    setParamPlain(parameters, trkParamId(channel, "echoOn"), s.echo.on ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "echoSync"), s.echo.sync ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "echoTime"), s.echo.timeMs);
    setParamPlain(parameters, trkParamId(channel, "echoLines"), static_cast<float>(s.echo.lines));
    setParamPlain(parameters, trkParamId(channel, "echoFeedback"), s.echo.feedback);
    setParamPlain(parameters, trkParamId(channel, "echoTone"), s.echo.tone);
    setParamPlain(parameters, trkParamId(channel, "echoPingPong"), s.echo.pingPong ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "echoMix"), s.echo.mix);

    setParamPlain(parameters, trkParamId(channel, "reverbOn"), s.reverb.on ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "reverbSize"), s.reverb.size);
    setParamPlain(parameters, trkParamId(channel, "reverbDamping"), s.reverb.damping);
    setParamPlain(parameters, trkParamId(channel, "reverbPreDelay"), s.reverb.preDelay);
    setParamPlain(parameters, trkParamId(channel, "reverbWidth"), s.reverb.width);
    setParamPlain(parameters, trkParamId(channel, "reverbMix"), s.reverb.mix);

    gPushingParameters = false;
}

void FrankensteinAudioProcessor::pushSampleSettingsToParameters(int channel, const SampleSettings& settings, int totalFrames)
{
    gPushingParameters = true;

    if (totalFrames > 0)
    {
        const int endFrame = settings.endFrame > 0 ? settings.endFrame : totalFrames;
        const float region = static_cast<float>(juce::jmax(1, endFrame - settings.startFrame));
        setParamPlain(parameters, trkParamId(channel, "trimStart"), static_cast<float>(settings.startFrame) / static_cast<float>(totalFrames));
        setParamPlain(parameters, trkParamId(channel, "trimEnd"), static_cast<float>(endFrame) / static_cast<float>(totalFrames));
        setParamPlain(parameters, trkParamId(channel, "fadeIn"), settings.fadeInFrames / region);
        setParamPlain(parameters, trkParamId(channel, "fadeOut"), settings.fadeOutFrames / region);
    }
    else
    {
        setParamPlain(parameters, trkParamId(channel, "trimStart"), 0.0f);
        setParamPlain(parameters, trkParamId(channel, "trimEnd"), 1.0f);
        setParamPlain(parameters, trkParamId(channel, "fadeIn"), 0.0f);
        setParamPlain(parameters, trkParamId(channel, "fadeOut"), 0.0f);
    }

    setParamPlain(parameters, trkParamId(channel, "gain"), settings.gain);
    setParamPlain(parameters, trkParamId(channel, "tuneSemi"), static_cast<float>(settings.tuneSemitones));
    setParamPlain(parameters, trkParamId(channel, "tuneCents"), static_cast<float>(settings.tuneCents));
    setParamPlain(parameters, trkParamId(channel, "loop"), settings.loopSlices ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "reverse"), settings.reverse ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "normalize"), settings.normalize ? 1.0f : 0.0f);
    setParamPlain(parameters, trkParamId(channel, "timeMode"), static_cast<float>(settings.timeMode));
    setParamPlain(parameters, trkParamId(channel, "fitLines"), static_cast<float>(settings.fitLines));
    setParamPlain(parameters, trkParamId(channel, "sampleBpm"), settings.sampleBpm);
    setParamPlain(parameters, trkParamId(channel, "slices"), static_cast<float>(sliceCountToChoiceIndex(sliceCountFromPoints(settings))));

    gPushingParameters = false;
}

fx::TrackFxSettings FrankensteinAudioProcessor::getTrackFx(int channel) const
{
    return readTrackFxFromParameters(channel);
}

void FrankensteinAudioProcessor::setTrackFx(int channel, const fx::TrackFxSettings& settings)
{
    auto clean = settings;
    clean.sanitize();
    const int c = juce::jlimit(0, channelCount - 1, channel);
    pushTrackFxToParameters(c, clean);
    fxParamDirty[static_cast<size_t>(c)].store(true, std::memory_order_release);
}

bool FrankensteinAudioProcessor::isTrackOutputActive(int channel) const
{
    const auto* bus = getBus(false, 1 + juce::jlimit(0, channelCount - 1, channel));
    return bus != nullptr && bus->isEnabled() && bus->getNumberOfChannels() > 0;
}

void FrankensteinAudioProcessor::syncTrackFx(int channel)
{
    const auto index = static_cast<size_t>(channel);
    if (fxParamDirty[index].exchange(false, std::memory_order_acquire))
        fxUnits[index].configure(readTrackFxFromParameters(channel));
}

int FrankensteinAudioProcessor::extendSliceCountFromValue(int v)
{
    if (v <= 0)
        return 0;

    int best = kSliceChoices[0];
    int bestDiff = std::abs(best - v);
    for (int choice : kSliceChoices)
    {
        const int diff = std::abs(choice - v);
        if (diff < bestDiff)
        {
            bestDiff = diff;
            best = choice;
        }
    }
    return best;
}

juce::String FrankensteinAudioProcessor::commandName(int command)
{
    switch (command)
    {
        case CmdExtend:        return "Extend (Slice Count)";
        case CmdVibrato:       return "Vibrato";
        case CmdArpeggio:      return "Arpeggio";
        case CmdRoll:          return "Note Roll";
        case CmdDelay:         return "Note Delay";
        case CmdCut:           return "Note Cut";
        case CmdSlideUp:       return "Slide Up";
        case CmdSlideDown:     return "Slide Down";
        case CmdTremolo:       return "Tremolo";
        case CmdVolumeSlide:   return "Volume Slide";
        case CmdPan:           return "Pan";
        case CmdSampleOffset:  return "Sample Offset";
        case CmdRetrigger:     return "Retrigger";
        case CmdReverse:       return "Reverse";
        case CmdStretch:       return "Time Stretch";
        case CmdStretchWindow: return "Stretch Window";
        case CmdLevel:         return "Note Level";
        default:               return "---";
    }
}

char FrankensteinAudioProcessor::commandLetter(int command)
{
    switch (command)
    {
        case CmdExtend:        return 'X';
        case CmdVibrato:       return '4';
        case CmdArpeggio:      return '0';
        case CmdRoll:          return 'E';
        case CmdDelay:         return 'D';
        case CmdCut:           return 'C';
        case CmdSlideUp:       return '1';
        case CmdSlideDown:     return '2';
        case CmdTremolo:       return '7';
        case CmdVolumeSlide:   return 'A';
        case CmdPan:           return '8';
        case CmdSampleOffset:  return '9';
        case CmdRetrigger:     return 'R';
        case CmdReverse:       return 'F';
        case CmdStretch:       return 'S';
        case CmdStretchWindow: return 'W';
        case CmdLevel:         return 'L';
        default:               return '-';
    }
}

void FrankensteinAudioProcessor::initialiseEmptyPatterns()
{
    const juce::SpinLock::ScopedLockType lock(patternLock);
    for (auto& pattern : patternBank)
        for (auto& track : pattern)
            for (auto& cell : track)
                cell = {};
}

void FrankensteinAudioProcessor::prepareToPlay(double sampleRate, int)
{
    preparedSampleRate = juce::jmax(1.0, sampleRate);
    internalPpq = 0.0;
    lastAbsoluteLine = -1;
    lastPattern = -1;
    lastPatternLength = 0;
    playingLine.store(-1, std::memory_order_relaxed);

    ensureFormatsRegistered();
    stretchTables.prepare();
    for (auto& engine : engines)
    {
        engine.prepare(&stretchTables);
        engine.reset();
    }

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        fxUnits[index].prepare(preparedSampleRate);
        trackBuffers[index * 2].assign(static_cast<size_t>(maxBlockFrames), 0.0f);
        trackBuffers[index * 2 + 1].assign(static_cast<size_t>(maxBlockFrames), 0.0f);
        fxParamDirty[index].store(true, std::memory_order_release);
    }

    lineClock = 0.0;
    tickIndex = 0;
    lineActive = false;
    activeMidiNotes.fill(-1);
}

void FrankensteinAudioProcessor::releaseResources()
{
    for (auto& engine : engines)
        engine.reset();

    lineActive = false;
    activeMidiNotes.fill(-1);
}

bool FrankensteinAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto output = layouts.getMainOutputChannelSet();
    if (output != juce::AudioChannelSet::mono() && output != juce::AudioChannelSet::stereo())
        return false;

    for (int bus = 1; bus < layouts.outputBuses.size(); ++bus)
    {
        const auto set = layouts.outputBuses[bus];
        if (!set.isDisabled() && set != juce::AudioChannelSet::mono() && set != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

int FrankensteinAudioProcessor::getCurrentPattern() const
{
    return juce::jlimit(0, patternCount - 1, juce::roundToInt(parameterPointers.pattern->load()));
}

int FrankensteinAudioProcessor::getPatternLength() const
{
    static constexpr int lengths[] { 16, 32, 64, 128 };
    const auto choice = juce::jlimit(0, 3, juce::roundToInt(parameterPointers.length->load()));
    return lengths[choice];
}

FrankensteinAudioProcessor::Cell FrankensteinAudioProcessor::getCell(int pattern, int channel, int line) const
{
    const juce::SpinLock::ScopedLockType lock(patternLock);
    return patternBank[static_cast<size_t>(juce::jlimit(0, patternCount - 1, pattern))]
                     [static_cast<size_t>(juce::jlimit(0, channelCount - 1, channel))]
                     [static_cast<size_t>(juce::jlimit(0, lineCount - 1, line))];
}

void FrankensteinAudioProcessor::setCell(int pattern, int channel, int line, Cell cell)
{
    if (pattern < 0 || pattern >= patternCount || channel < 0 || channel >= channelCount || line < 0 || line >= lineCount)
        return;

    cell.note = cell.note < 0 ? -1 : juce::jlimit(0, 127, cell.note);
    cell.velocity = juce::jlimit(1, 127, cell.velocity);
    cell.slice = juce::jlimit(0, 31, cell.slice);
    cell.command.command = juce::jlimit(0, numCommands - 1, cell.command.command);
    cell.command.valueX = juce::jlimit(0, 255, cell.command.valueX);
    cell.command.valueY = juce::jlimit(0, 255, cell.command.valueY);
    cell.command.extra1 = juce::jlimit(-127, 127, cell.command.extra1);
    cell.command.extra2 = juce::jlimit(-127, 127, cell.command.extra2);
    cell.command.extra3 = juce::jlimit(-127, 127, cell.command.extra3);
    cell.command.extra4 = juce::jlimit(-127, 127, cell.command.extra4);

    noteEditForUndo(pattern, channel, line);

    const juce::SpinLock::ScopedLockType lock(patternLock);
    patternBank[static_cast<size_t>(pattern)][static_cast<size_t>(channel)][static_cast<size_t>(line)] = cell;
}

std::shared_ptr<FrankensteinAudioProcessor::Pattern> FrankensteinAudioProcessor::snapshotPattern(int pattern) const
{
    auto copy = std::make_shared<Pattern>();
    const juce::SpinLock::ScopedLockType lock(patternLock);
    *copy = patternBank[static_cast<size_t>(juce::jlimit(0, patternCount - 1, pattern))];
    return copy;
}

void FrankensteinAudioProcessor::recordUndo(int pattern)
{
    undoSteps.push_back({ pattern, snapshotPattern(pattern) });
    while (static_cast<int>(undoSteps.size()) > undoLimit)
        undoSteps.pop_front();
    redoSteps.clear();
}

void FrankensteinAudioProcessor::noteEditForUndo(int pattern, int channel, int line)
{
    if (undoGroupDepth > 0)
    {
        if (std::find(undoGroupPatterns.begin(), undoGroupPatterns.end(), pattern) == undoGroupPatterns.end())
        {
            undoGroupPatterns.push_back(pattern);
            recordUndo(pattern);
        }
        return;
    }

    // Repeated edits of one cell in quick succession (turning the wheel on it) are one step.
    const auto now = juce::Time::getMillisecondCounter();
    const auto sameCell = pattern == lastEditPattern && channel == lastEditChannel && line == lastEditLine
                          && now - lastEditTime < 800;
    lastEditPattern = pattern;
    lastEditChannel = channel;
    lastEditLine = line;
    lastEditTime = now;
    if (!sameCell)
        recordUndo(pattern);
}

void FrankensteinAudioProcessor::beginUndoGroup()
{
    if (undoGroupDepth++ == 0)
        undoGroupPatterns.clear();
}

void FrankensteinAudioProcessor::endUndoGroup()
{
    if (undoGroupDepth > 0 && --undoGroupDepth == 0)
    {
        undoGroupPatterns.clear();
        lastEditPattern = -1;
    }
}

void FrankensteinAudioProcessor::clearUndoHistory()
{
    undoSteps.clear();
    redoSteps.clear();
    undoGroupDepth = 0;
    undoGroupPatterns.clear();
    lastEditPattern = -1;
}

bool FrankensteinAudioProcessor::undo(int& patternChanged)
{
    if (undoSteps.empty())
        return false;
    auto step = undoSteps.back();
    undoSteps.pop_back();

    redoSteps.push_back({ step.pattern, snapshotPattern(step.pattern) });
    while (static_cast<int>(redoSteps.size()) > undoLimit)
        redoSteps.pop_front();

    {
        const juce::SpinLock::ScopedLockType lock(patternLock);
        patternBank[static_cast<size_t>(step.pattern)] = *step.data;
    }
    lastEditPattern = -1;
    patternChanged = step.pattern;
    return true;
}

bool FrankensteinAudioProcessor::redo(int& patternChanged)
{
    if (redoSteps.empty())
        return false;
    auto step = redoSteps.back();
    redoSteps.pop_back();

    undoSteps.push_back({ step.pattern, snapshotPattern(step.pattern) });
    while (static_cast<int>(undoSteps.size()) > undoLimit)
        undoSteps.pop_front();

    {
        const juce::SpinLock::ScopedLockType lock(patternLock);
        patternBank[static_cast<size_t>(step.pattern)] = *step.data;
    }
    lastEditPattern = -1;
    patternChanged = step.pattern;
    return true;
}

void FrankensteinAudioProcessor::clearCurrentPattern()
{
    const auto pattern = getCurrentPattern();
    if (undoGroupDepth == 0)
        recordUndo(pattern);
    const juce::SpinLock::ScopedLockType lock(patternLock);
    for (auto& track : patternBank[static_cast<size_t>(pattern)])
        for (auto& cell : track)
            cell = {};
}

bool FrankensteinAudioProcessor::loadSample(int channel, const juce::File& file, juce::String& errorMessage)
{
    return loadSample(channel, file, errorMessage, true);
}

bool FrankensteinAudioProcessor::loadSample(int channel, const juce::File& file, juce::String& errorMessage,
                                            bool resetSettings)
{
    if (channel < 0 || channel >= channelCount || !file.existsAsFile())
    {
        errorMessage = "Choose an existing audio file.";
        return false;
    }

    ensureFormatsRegistered();
    std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
    if (reader == nullptr)
    {
        errorMessage = "This audio format could not be opened.";
        return false;
    }

    constexpr juce::int64 maximumFrames = 16000000;
    if (reader->lengthInSamples <= 0 || reader->lengthInSamples > maximumFrames)
    {
        errorMessage = "Sample is empty or longer than the 16-million-frame limit.";
        return false;
    }

    const auto numSamples = static_cast<int>(reader->lengthInSamples);
    auto sample = std::make_unique<Sample>();
    sample->audio.setSize(2, numSamples, false, false, true);
    sample->sampleRate = reader->sampleRate;
    sample->name = file.getFileName();
    reader->read(&sample->audio, 0, numSamples, 0, true, true);
    if (reader->numChannels < 2)
        sample->audio.copyFrom(1, 0, sample->audio, 0, 0, numSamples);

    if (const auto settings = getSampleSettings(channel); settings.normalize)
    {
        const auto peak = sample->audio.getMagnitude(0, numSamples);
        if (peak > 0.0f)
            sample->audio.applyGain(0, numSamples, 1.0f / peak);
    }

    auto* samplePointer = sample.get();
    {
        const juce::SpinLock::ScopedLockType lock(sampleLock);
        sampleStorage.push_back(std::move(sample));
        samplePaths[static_cast<size_t>(channel)] = file.getFullPathName();
        currentSamples[static_cast<size_t>(channel)].store(samplePointer, std::memory_order_release);
    }

    sampleMissing[static_cast<size_t>(channel)].store(false, std::memory_order_relaxed);
    expectedSampleNames[static_cast<size_t>(channel)].clear();

    if (resetSettings)
    {
        SampleSettings copy;
        {
            const juce::SpinLock::ScopedLockType lock(settingsLock);
            auto& settings = sampleSettings[static_cast<size_t>(channel)];
            const auto sliceCount = juce::jmax(1, sliceCountFromPoints(settings));
            settings.startFrame = 0;
            settings.endFrame = numSamples;
            settings.gain = 1.0f;
            settings.fadeInFrames = 0.0f;
            settings.fadeOutFrames = 0.0f;
            settings.reverse = false;
            buildEqualSlicePoints(settings, sliceCount);
            sliceCounts[static_cast<size_t>(channel)].store(sliceCount, std::memory_order_relaxed);
            copy = settings;
        }
        pushSampleSettingsToParameters(channel, copy, numSamples);
    }

    errorMessage.clear();
    return true;
}

void FrankensteinAudioProcessor::clearSample(int channel)
{
    if (channel < 0 || channel >= channelCount)
        return;

    const auto index = static_cast<size_t>(channel);
    {
        const juce::SpinLock::ScopedLockType lock(sampleLock);
        currentSamples[index].store(nullptr, std::memory_order_release);
        samplePaths[index].clear();
    }

    sampleMissing[index].store(false, std::memory_order_relaxed);
    expectedSampleNames[index].clear();

    SampleSettings fresh;
    buildEqualSlicePoints(fresh, 1);
    {
        const juce::SpinLock::ScopedLockType lock(settingsLock);
        sampleSettings[index] = fresh;
        sliceCounts[index].store(1, std::memory_order_relaxed);
    }
    pushSampleSettingsToParameters(channel, fresh, 0);

    engineResetRequested[index].store(true);
}

void FrankensteinAudioProcessor::copyScope(int channel, float* destination, int count) const
{
    count = juce::jlimit(1, scopeSize, count);
    if (channel < 0 || channel >= channelCount)
    {
        std::fill(destination, destination + count, 0.0f);
        return;
    }

    const auto index = static_cast<size_t>(channel);
    const auto end = scopePublished[index].load(std::memory_order_acquire);
    for (int i = 0; i < count; ++i)
        destination[i] = scopeRing[index][static_cast<size_t>((end - count + i) & (scopeSize - 1))];
}

FrankensteinAudioProcessor::SampleView FrankensteinAudioProcessor::getSampleView(int channel) const
{
    if (channel < 0 || channel >= channelCount)
        return {};

    auto* sample = currentSamples[static_cast<size_t>(channel)].load(std::memory_order_acquire);
    if (sample == nullptr)
        return {};

    SampleView view;
    view.buffer = &sample->audio;
    view.name = sample->name;
    view.sampleRate = sample->sampleRate;
    view.sliceCount = getSliceCount(channel);
    view.settings = getSampleSettings(channel);
    view.playingSlice = getPlayingSlice(channel);
    view.playingPosition = playingPositions[static_cast<size_t>(channel)].load(std::memory_order_relaxed);
    return view;
}

int FrankensteinAudioProcessor::getPlayingSlice(int channel) const
{
    if (channel < 0 || channel >= channelCount)
        return -1;
    return playingSlices[static_cast<size_t>(channel)].load(std::memory_order_relaxed);
}

bool FrankensteinAudioProcessor::isSampleMissing(int channel) const
{
    if (channel < 0 || channel >= channelCount)
        return false;
    return sampleMissing[static_cast<size_t>(channel)].load(std::memory_order_relaxed);
}

juce::String FrankensteinAudioProcessor::getExpectedSampleName(int channel) const
{
    if (channel < 0 || channel >= channelCount)
        return {};
    const auto& full = expectedSampleNames[static_cast<size_t>(channel)];
    return full.isNotEmpty() ? juce::File(full).getFileName() : juce::String();
}

juce::String FrankensteinAudioProcessor::getSamplePath(int channel) const
{
    if (channel < 0 || channel >= channelCount)
        return {};
    const juce::SpinLock::ScopedLockType lock(sampleLock);
    return samplePaths[static_cast<size_t>(channel)];
}

juce::File FrankensteinAudioProcessor::librarySettingsFile()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
             .getChildFile("FrankensteinTracker")
             .getChildFile("library.txt");
}

juce::File FrankensteinAudioProcessor::getLibraryFolder() const
{
    const juce::SpinLock::ScopedLockType lock(libraryLock);
    return libraryFolder;
}

void FrankensteinAudioProcessor::setLibraryFolder(const juce::File& folder, bool saveToDisk)
{
    {
        const juce::SpinLock::ScopedLockType lock(libraryLock);
        libraryFolder = folder;
    }

    if (saveToDisk && folder.isDirectory())
    {
        const auto settings = librarySettingsFile();
        settings.getParentDirectory().createDirectory();
        settings.replaceWithText(folder.getFullPathName());
    }
}

void FrankensteinAudioProcessor::restoreLibraryFolder()
{
    const auto settings = librarySettingsFile();
    if (!settings.existsAsFile())
        return;

    const juce::File saved(settings.loadFileAsString().trim());
    if (saved.isDirectory())
        setLibraryFolder(saved, false);
}

juce::StringArray FrankensteinAudioProcessor::getLibraryEntries() const
{
    const auto folder = getLibraryFolder();
    if (!folder.isDirectory())
        return {};

    juce::StringArray entries;
    for (const auto& item : juce::RangedDirectoryIterator(folder, false, "*.wav;*.aif;*.aiff;*.flac;*.ogg",
                                                          juce::File::findFiles))
        entries.add(item.getFile().getFileName());

    entries.sort(true);
    return entries;
}

juce::File FrankensteinAudioProcessor::libraryEntryFile(const juce::String& name) const
{
    const auto folder = getLibraryFolder();
    if (!folder.isDirectory() || name.isEmpty())
        return {};
    return folder.getChildFile(name);
}

bool FrankensteinAudioProcessor::loadLibraryEntry(int channel, const juce::String& name, juce::String& errorMessage)
{
    const auto file = libraryEntryFile(name);
    if (!file.existsAsFile())
    {
        errorMessage = "That file is no longer in the library folder.";
        return false;
    }

    return loadSample(channel, file, errorMessage);
}

juce::String FrankensteinAudioProcessor::exportCurrentSample(int channel, juce::String& errorMessage)
{
    if (channel < 0 || channel >= channelCount)
    {
        errorMessage = "No track selected.";
        return {};
    }

    const auto baseName = libraryEntryBaseName(channel);
    if (baseName.isEmpty())
    {
        errorMessage = "Load a sample into this track first.";
        return {};
    }

    const auto folder = getLibraryFolder();
    if (!folder.isDirectory())
    {
        errorMessage = "Choose a library folder first.";
        return {};
    }

    const auto target = folder.getChildFile(baseName);
    if (!target.createDirectory())
    {
        errorMessage = "The chops folder could not be created.";
        return {};
    }

    const juce::SpinLock::ScopedLockType lock(sampleLock);
    auto* sample = currentSamples[static_cast<size_t>(channel)].load(std::memory_order_acquire);
    if (sample == nullptr || sample->audio.getNumSamples() <= 0)
    {
        errorMessage = "Load a sample into this track first.";
        return {};
    }

    const auto settings = getSampleSettings(channel);
    const auto totalFrames = sample->audio.getNumSamples();
    const auto regionStart = juce::jlimit(0, totalFrames - 1, settings.startFrame);
    const auto regionEnd = juce::jlimit(regionStart + 1, totalFrames,
                                        settings.endFrame > 0 ? settings.endFrame : totalFrames);
    const auto regionLength = static_cast<float>(regionEnd - regionStart);
    const auto sliceCount = juce::jmax(1, settings.slicePointCount - 1);

    {
        const auto fullFile = target.getChildFile(baseName + ".wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wav.createWriterFor(new juce::FileOutputStream(fullFile), sample->sampleRate, 2, 24, {}, 0));
        if (writer == nullptr)
        {
            errorMessage = "The sample could not be written.";
            return {};
        }

        juce::AudioBuffer<float> region(2, regionEnd - regionStart);
        region.copyFrom(0, 0, sample->audio, 0, regionStart, regionEnd - regionStart);
        region.copyFrom(1, 0, sample->audio, 1, regionStart, regionEnd - regionStart);
        writer->writeFromAudioSampleBuffer(region, 0, region.getNumSamples());
        writer.reset();
    }

    int written = 0;
    for (int slice = 0; slice < sliceCount; ++slice)
    {
        const auto startFraction = settings.slicePoints[static_cast<size_t>(slice)];
        const auto endFraction = settings.slicePoints[static_cast<size_t>(slice + 1)];
        auto start = regionStart + juce::roundToInt(startFraction * regionLength);
        auto end = regionStart + juce::roundToInt(endFraction * regionLength);
        start = juce::jlimit(regionStart, regionEnd - 1, start);
        end = juce::jlimit(start + 1, regionEnd, end);
        if (end <= start)
            continue;

        const auto chopName = baseName + "_chop" + juce::String(slice + 1).paddedLeft('0', 2) + ".wav";
        const auto chopFile = target.getChildFile(chopName);

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wav.createWriterFor(new juce::FileOutputStream(chopFile), sample->sampleRate, 2, 24, {}, 0));
        if (writer == nullptr)
            continue;

        juce::AudioBuffer<float> chop(2, end - start);
        chop.copyFrom(0, 0, sample->audio, 0, start, end - start);
        chop.copyFrom(1, 0, sample->audio, 1, start, end - start);
        writer->writeFromAudioSampleBuffer(chop, 0, chop.getNumSamples());
        writer.reset();
        ++written;
    }

    errorMessage.clear();
    return target.getFullPathName() + "|" + juce::String(written);
}

juce::String FrankensteinAudioProcessor::libraryEntryBaseName(int channel) const
{
    auto name = getSamplePath(channel);
    if (name.isEmpty())
    {
        const auto view = getSampleView(channel);
        name = view.name;
    }
    if (name.isEmpty())
        return {};

    auto base = juce::File(name).getFileNameWithoutExtension();
    if (base.isEmpty())
        base = "sample";

    return juce::File::createLegalFileName(base);
}

juce::File FrankensteinAudioProcessor::patternFolderSettingsFile()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
             .getChildFile("FrankensteinTracker")
             .getChildFile("patterns.txt");
}

juce::File FrankensteinAudioProcessor::getPatternFolder() const
{
    const juce::SpinLock::ScopedLockType lock(patternLockFolder);
    return patternFolder;
}

void FrankensteinAudioProcessor::setPatternFolder(const juce::File& folder, bool saveToDisk)
{
    {
        const juce::SpinLock::ScopedLockType lock(patternLockFolder);
        patternFolder = folder;
    }

    if (saveToDisk && folder.isDirectory())
    {
        const auto settings = patternFolderSettingsFile();
        settings.getParentDirectory().createDirectory();
        settings.replaceWithText(folder.getFullPathName());
    }
}

void FrankensteinAudioProcessor::restorePatternFolder()
{
    const auto settings = patternFolderSettingsFile();
    if (!settings.existsAsFile())
        return;

    const juce::File saved(settings.loadFileAsString().trim());
    if (saved.isDirectory())
        setPatternFolder(saved, false);
}

juce::String FrankensteinAudioProcessor::savePatternToFile(const juce::String& name, juce::String& errorMessage)
{
    const auto folder = getPatternFolder();
    if (!folder.isDirectory())
    {
        errorMessage = "Choose a folder for pattern files first.";
        return {};
    }

    auto base = name.trim();
    if (base.isEmpty())
        base = "pattern";
    base = juce::File::createLegalFileName(base);

    const auto file = folder.getChildFile(base + ".fpat");
    juce::StringArray lines;

    lines.add("FT2PATTERN 1");
    lines.add("pattern=" + juce::String(getCurrentPattern()));
    lines.add("length=" + juce::String(getPatternLength()));

    {
        const juce::SpinLock::ScopedLockType lock(patternLock);
        for (int p = 0; p < patternCount; ++p)
            for (int t = 0; t < channelCount; ++t)
                for (int l = 0; l < lineCount; ++l)
                {
                    const auto& cell = patternBank[static_cast<size_t>(p)]
                                                  [static_cast<size_t>(t)]
                                                  [static_cast<size_t>(l)];
                    if (cell.note < 0 && cell.command.command == CmdNone)
                        continue;

                    lines.add("cell=" + juce::String(p) + "," + juce::String(t) + "," + juce::String(l)
                              + "," + juce::String(cell.note) + "," + juce::String(cell.velocity)
                              + "," + juce::String(cell.slice) + "," + juce::String(cell.command.command)
                              + "," + juce::String(cell.command.valueX) + "," + juce::String(cell.command.valueY)
                              + "," + juce::String(cell.command.extra1) + "," + juce::String(cell.command.extra2)
                              + "," + juce::String(cell.command.extra3) + "," + juce::String(cell.command.extra4));
                }
    }

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto settings = getSampleSettings(channel);
        juce::String points;
        for (int i = 0; i < settings.slicePointCount; ++i)
            points << juce::String(settings.slicePoints[static_cast<size_t>(i)], 6) << ",";

        lines.add("track=" + juce::String(channel)
                  + "," + getSamplePath(channel)
                  + "," + juce::String(settings.startFrame)
                  + "," + juce::String(settings.endFrame)
                  + "," + juce::String(settings.gain)
                  + "," + juce::String(settings.fadeInFrames)
                  + "," + juce::String(settings.fadeOutFrames)
                  + "," + juce::String(settings.reverse ? 1 : 0)
                  + "," + juce::String(settings.loopSlices ? 1 : 0)
                  + "," + points);
    }

    if (!file.replaceWithText(lines.joinIntoString("\n")))
    {
        errorMessage = "The pattern file could not be written.";
        return {};
    }

    errorMessage.clear();
    return file.getFullPathName();
}

bool FrankensteinAudioProcessor::loadPatternFromFile(const juce::File& file, juce::String& errorMessage)
{
    if (!file.existsAsFile())
    {
        errorMessage = "That pattern file is not there.";
        return false;
    }

    const auto lines = juce::StringArray::fromLines(file.loadFileAsString());
    if (lines.isEmpty() || !lines[0].startsWith("FT2PATTERN"))
    {
        errorMessage = "That is not a pattern file for this plugin.";
        return false;
    }

    juce::StringArray cellLines, trackLines;
    int savedPattern = -1, savedLength = 0;

    for (const auto& line : lines)
    {
        if (line.startsWith("pattern="))
            savedPattern = line.fromFirstOccurrenceOf("pattern=", false, false).getIntValue();
        else if (line.startsWith("length="))
            savedLength = line.fromFirstOccurrenceOf("length=", false, false).getIntValue();
        else if (line.startsWith("cell="))
            cellLines.add(line.fromFirstOccurrenceOf("cell=", false, false));
        else if (line.startsWith("track="))
            trackLines.add(line.fromFirstOccurrenceOf("track=", false, false));
    }

    clearUndoHistory();   // loading a pattern file replaces everything

    {
        const juce::SpinLock::ScopedLockType lock(patternLock);
        for (auto& pattern : patternBank)
            for (auto& track : pattern)
                for (auto& cell : track)
                    cell = {};

        for (const auto& entry : cellLines)
        {
            auto f = juce::StringArray::fromTokens(entry, ",", "");
            if (f.size() < 9)
                continue;

            const auto p = f[0].getIntValue(), t = f[1].getIntValue(), l = f[2].getIntValue();
            if (p < 0 || p >= patternCount || t < 0 || t >= channelCount || l < 0 || l >= lineCount)
                continue;

            Cell cell;
            cell.note = f[3].getIntValue();
            cell.velocity = f[4].getIntValue();
            cell.slice = f[5].getIntValue();
            cell.command.command = juce::jlimit(0, numCommands - 1, f[6].getIntValue());
            cell.command.valueX = f[7].getIntValue();
            cell.command.valueY = f[8].getIntValue();
            if (f.size() >= 13)
            {
                cell.command.extra1 = juce::jlimit(-127, 127, f[9].getIntValue());
                cell.command.extra2 = juce::jlimit(-127, 127, f[10].getIntValue());
                cell.command.extra3 = juce::jlimit(-127, 127, f[11].getIntValue());
                cell.command.extra4 = juce::jlimit(-127, 127, f[12].getIntValue());
            }
            patternBank[static_cast<size_t>(p)][static_cast<size_t>(t)][static_cast<size_t>(l)] = cell;
        }
    }

    for (const auto& entry : trackLines)
    {
        auto f = juce::StringArray::fromTokens(entry, ",", "");
        if (f.size() < 10)
            continue;

        const auto channel = f[0].getIntValue();
        if (channel < 0 || channel >= channelCount)
            continue;

        SampleSettings settings;
        const juce::File sampleFile(f[1]);
        if (f[1].isNotEmpty() && sampleFile.existsAsFile())
        {
            juce::String error;
            loadSample(channel, sampleFile, error, false);
        }

        settings.startFrame = f[2].getIntValue();
        settings.endFrame = f[3].getIntValue();
        settings.gain = f[4].getFloatValue();
        settings.fadeInFrames = f[5].getFloatValue();
        settings.fadeOutFrames = f[6].getFloatValue();
        settings.reverse = f[7].getIntValue() != 0;
        settings.loopSlices = f[8].getIntValue() != 0;

        auto points = juce::StringArray::fromTokens(f[9], ",", "");
        settings.slicePointCount = juce::jlimit(2, maxSlices + 1, points.size());
        for (int i = 0; i < settings.slicePointCount && i < points.size(); ++i)
            settings.slicePoints[static_cast<size_t>(i)] = points[i].getFloatValue();
        settings.slicePoints[0] = 0.0f;
        settings.slicePoints[static_cast<size_t>(settings.slicePointCount - 1)] = 1.0f;

        setSampleSettings(channel, settings);
    }

    if (savedPattern >= 0 && savedPattern < patternCount)
        if (auto* p = parameters.getParameter("pattern"))
            p->setValueNotifyingHost(static_cast<float>(savedPattern)
                                     / static_cast<float>(patternCount - 1));

    if (savedLength > 0)
        if (auto* p = parameters.getParameter("length"))
        {
            static constexpr int lengths[] { 16, 32, 64, 128 };
            for (int i = 0; i < 4; ++i)
                if (lengths[i] == savedLength)
                    p->setValueNotifyingHost(static_cast<float>(i) / 3.0f);
        }

    errorMessage.clear();
    return true;
}

juce::StringArray FrankensteinAudioProcessor::getPatternFileNames() const
{
    const auto folder = getPatternFolder();
    if (!folder.isDirectory())
        return {};

    juce::StringArray names;
    for (const auto& item : juce::RangedDirectoryIterator(folder, false, "*.fpat", juce::File::findFiles))
        names.add(item.getFile().getFileNameWithoutExtension());

    names.sort(true);
    return names;
}

void FrankensteinAudioProcessor::buildEqualSlicePoints(SampleSettings& settings, int sliceCount)
{
    sliceCount = juce::jlimit(1, maxSlices, sliceCount);
    settings.slicePointCount = sliceCount + 1;
    for (int i = 0; i <= sliceCount; ++i)
        settings.slicePoints[static_cast<size_t>(i)] = static_cast<float>(i) / static_cast<float>(sliceCount);
    settings.slicePoints[0] = 0.0f;
    settings.slicePoints[static_cast<size_t>(sliceCount)] = 1.0f;
}

int FrankensteinAudioProcessor::sliceCountFromPoints(const SampleSettings& settings)
{
    return juce::jlimit(1, maxSlices, settings.slicePointCount - 1);
}

void FrankensteinAudioProcessor::setSliceCount(int channel, int count)
{
    if (channel < 0 || channel >= channelCount)
        return;

    auto closest = kSliceChoices[0];
    for (const auto choice : kSliceChoices)
        if (std::abs(choice - count) < std::abs(closest - count))
            closest = choice;

    {
        const juce::SpinLock::ScopedLockType lock(settingsLock);
        buildEqualSlicePoints(sampleSettings[static_cast<size_t>(channel)], closest);
    }
    sliceCounts[static_cast<size_t>(channel)].store(closest, std::memory_order_relaxed);

    gPushingParameters = true;
    setParamPlain(parameters, trkParamId(channel, "slices"), static_cast<float>(sliceCountToChoiceIndex(closest)));
    gPushingParameters = false;
}

int FrankensteinAudioProcessor::getSliceCount(int channel) const
{
    if (channel < 0 || channel >= channelCount)
        return 1;
    return sliceCounts[static_cast<size_t>(channel)].load(std::memory_order_relaxed);
}

bool FrankensteinAudioProcessor::setSlicePoint(int channel, int index, float fraction)
{
    if (channel < 0 || channel >= channelCount)
        return false;

    const juce::SpinLock::ScopedLockType lock(settingsLock);
    auto& settings = sampleSettings[static_cast<size_t>(channel)];
    if (index <= 0 || index >= settings.slicePointCount - 1)
        return false;

    const auto lower = settings.slicePoints[static_cast<size_t>(index - 1)] + 0.001f;
    const auto upper = settings.slicePoints[static_cast<size_t>(index + 1)] - 0.001f;
    if (upper <= lower)
        return false;

    settings.slicePoints[static_cast<size_t>(index)] = juce::jlimit(lower, upper, fraction);
    return true;
}

float FrankensteinAudioProcessor::getSlicePoint(int channel, int index) const
{
    if (channel < 0 || channel >= channelCount)
        return 0.0f;

    const juce::SpinLock::ScopedLockType lock(settingsLock);
    const auto& settings = sampleSettings[static_cast<size_t>(channel)];
    if (index < 0 || index >= settings.slicePointCount)
        return 0.0f;
    return settings.slicePoints[static_cast<size_t>(index)];
}

FrankensteinAudioProcessor::SampleSettings FrankensteinAudioProcessor::getSampleSettings(int channel) const
{
    if (channel < 0 || channel >= channelCount)
        return {};

    const juce::SpinLock::ScopedLockType lock(settingsLock);
    return sampleSettings[static_cast<size_t>(channel)];
}

void FrankensteinAudioProcessor::setSampleSettings(int channel, SampleSettings settings)
{
    if (channel < 0 || channel >= channelCount)
        return;

    auto* sample = currentSamples[static_cast<size_t>(channel)].load(std::memory_order_acquire);
    const auto totalFrames = sample != nullptr ? sample->audio.getNumSamples() : 0;

    if (totalFrames > 0)
    {
        settings.endFrame = settings.endFrame > 0 ? settings.endFrame : totalFrames;
        settings.endFrame = juce::jlimit(1, totalFrames, settings.endFrame);
        settings.startFrame = juce::jlimit(0, settings.endFrame - 1, settings.startFrame);
        const auto region = static_cast<float>(settings.endFrame - settings.startFrame);
        settings.fadeInFrames = juce::jlimit(0.0f, region, settings.fadeInFrames);
        settings.fadeOutFrames = juce::jlimit(0.0f, region, settings.fadeOutFrames);
    }
    settings.gain = juce::jlimit(0.0f, 4.0f, settings.gain);
    settings.tuneSemitones = juce::jlimit(-24, 24, settings.tuneSemitones);
    settings.tuneCents = juce::jlimit(-100, 100, settings.tuneCents);
    settings.timeMode = juce::jlimit(0, 2, settings.timeMode);
    settings.fitLines = juce::jlimit(0, 256, settings.fitLines);
    settings.sampleBpm = juce::jlimit(0.0f, 300.0f, settings.sampleBpm);
    settings.slicePointCount = juce::jlimit(2, maxSlices + 1, settings.slicePointCount);
    for (int i = 0; i < settings.slicePointCount; ++i)
        settings.slicePoints[static_cast<size_t>(i)] = juce::jlimit(0.0f, 1.0f, settings.slicePoints[static_cast<size_t>(i)]);
    settings.slicePoints[0] = 0.0f;
    settings.slicePoints[static_cast<size_t>(settings.slicePointCount - 1)] = 1.0f;

    {
        const juce::SpinLock::ScopedLockType lock(settingsLock);
        sampleSettings[static_cast<size_t>(channel)] = settings;
    }
    sliceCounts[static_cast<size_t>(channel)].store(sliceCountFromPoints(settings), std::memory_order_relaxed);
    pushSampleSettingsToParameters(channel, settings, totalFrames);
}

void FrankensteinAudioProcessor::normaliseSample(int channel)
{
    if (channel < 0 || channel >= channelCount)
        return;

    auto settings = getSampleSettings(channel);
    settings.normalize = !settings.normalize;

    if (settings.normalize)
    {
        const juce::SpinLock::ScopedLockType lock(sampleLock);
        if (auto* sample = currentSamples[static_cast<size_t>(channel)].load(std::memory_order_acquire))
        {
            const auto frames = sample->audio.getNumSamples();
            const auto peak = frames > 0 ? sample->audio.getMagnitude(0, frames) : 0.0f;
            if (peak > 0.0f)
                sample->audio.applyGain(0, frames, 1.0f / peak);
        }
    }

    setSampleSettings(channel, settings);
}

void FrankensteinAudioProcessor::reverseSample(int channel)
{
    if (channel < 0 || channel >= channelCount)
        return;

    SampleSettings copy;
    {
        const juce::SpinLock::ScopedLockType lock(settingsLock);
        auto& settings = sampleSettings[static_cast<size_t>(channel)];
        settings.reverse = !settings.reverse;

        const auto first = settings.slicePoints[0];
        const auto last = settings.slicePoints[static_cast<size_t>(settings.slicePointCount - 1)];
        for (int i = 0; i < settings.slicePointCount; ++i)
            settings.slicePoints[static_cast<size_t>(i)] = (first + last) - settings.slicePoints[static_cast<size_t>(i)];

        for (int i = 0; i < settings.slicePointCount / 2; ++i)
            std::swap(settings.slicePoints[static_cast<size_t>(i)],
                      settings.slicePoints[static_cast<size_t>(settings.slicePointCount - 1 - i)]);
        copy = settings;
    }

    auto* sample = currentSamples[static_cast<size_t>(channel)].load(std::memory_order_acquire);
    pushSampleSettingsToParameters(channel, copy, sample != nullptr ? sample->audio.getNumSamples() : 0);
}

void FrankensteinAudioProcessor::clearTrim(int channel)
{
    if (channel < 0 || channel >= channelCount)
        return;

    auto* sample = currentSamples[static_cast<size_t>(channel)].load(std::memory_order_acquire);
    auto settings = getSampleSettings(channel);
    settings.startFrame = 0;
    settings.endFrame = sample != nullptr ? sample->audio.getNumSamples() : 0;
    settings.fadeInFrames = 0.0f;
    settings.fadeOutFrames = 0.0f;
    setSampleSettings(channel, settings);
}

int FrankensteinAudioProcessor::lineForPpq(double ppq)
{
    return static_cast<int>(std::floor(ppq * linesPerQuarter + 1.0e-9));
}

double FrankensteinAudioProcessor::ppqForLine(int line)
{
    return static_cast<double>(line) / linesPerQuarter;
}

bool FrankensteinAudioProcessor::isTrackAudible(int channel) const
{
    const auto index = static_cast<size_t>(channel);
    if (parameterPointers.mute[index]->load() > 0.5f)
        return false;

    auto anySolo = false;
    for (const auto* solo : parameterPointers.solo)
        if (solo->load() > 0.5f)
            anySolo = true;

    return !anySolo || parameterPointers.solo[index]->load() > 0.5f;
}

void FrankensteinAudioProcessor::beginLine(int absoluteLine, int sampleOffset, int blockFrames,
                                           juce::MidiBuffer& outputMidi, double framesPerLine)
{
    auto patternIndex = playingPattern.load(std::memory_order_relaxed);
    const auto length = getPatternLength();
    const auto line = ((absoluteLine % length) + length) % length;

    // Quantized clip change: the clip that was playing has just finished (this is line 1 of the
    // next pass), so the selected clip takes over here.
    if (line == 0 && parameterPointers.clipMode->load() > 0.5f)
    {
        const auto selected = getCurrentPattern();
        if (selected != patternIndex)
        {
            patternIndex = selected;
            playingPattern.store(selected, std::memory_order_relaxed);
            lastPattern = selected;
        }
    }
    const auto framesPerTick = framesPerLine / static_cast<double>(ft::kTicksPerLine);

    {
        const juce::SpinLock::ScopedLockType lock(patternLock);
        for (int channel = 0; channel < channelCount; ++channel)
            lineSnapshot[static_cast<size_t>(channel)] = patternBank[static_cast<size_t>(patternIndex)]
                                                                    [static_cast<size_t>(channel)]
                                                                    [static_cast<size_t>(line)];
    }

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto trackIndex = static_cast<size_t>(channel);
        const auto cell = lineSnapshot[trackIndex];
        const auto muted = !isTrackAudible(channel);
        const auto command = cell.command.command;
        const auto x = juce::jlimit(0, 15, cell.command.valueX);
        const auto y = juce::jlimit(0, 15, cell.command.valueY);

        if (activeMidiNotes[trackIndex] >= 0)
        {
            outputMidi.addEvent(juce::MidiMessage::noteOff(channel + 1, activeMidiNotes[trackIndex]), sampleOffset);
            activeMidiNotes[trackIndex] = -1;
        }

        const auto playsNote = cell.note >= 0 && !muted;

        if (playsNote)
        {
            const auto delayTicks = command == CmdDelay ? juce::jlimit(0, ft::kTicksPerLine - 1, x) : 0;
            const auto midiOffset = juce::jlimit(0, juce::jmax(0, blockFrames - 1),
                                                 sampleOffset + juce::roundToInt(delayTicks * framesPerTick));

            outputMidi.addEvent(juce::MidiMessage::noteOn(channel + 1, cell.note,
                                                          static_cast<juce::uint8>(cell.velocity)), midiOffset);
            activeMidiNotes[trackIndex] = cell.note;
        }

        auto& engine = engines[trackIndex];
        ft::NoteParams params;
        auto hasNote = false;

        auto* sample = currentSamples[trackIndex].load(std::memory_order_acquire);
        auto settings = getSampleSettings(channel);

        const auto& sp = parameterPointers.sample[trackIndex];
        settings.gain = sp.gain->load();
        settings.tuneSemitones = juce::roundToInt(sp.tuneSemi->load());
        settings.tuneCents = juce::roundToInt(sp.tuneCents->load());
        settings.loopSlices = sp.loop->load() > 0.5f;
        settings.reverse = sp.reverse->load() > 0.5f;
        settings.timeMode = juce::jlimit(0, 2, juce::roundToInt(sp.timeMode->load()));
        settings.fitLines = juce::roundToInt(sp.fitLines->load());
        settings.sampleBpm = sp.sampleBpm->load();

        const int paramSlices = kSliceChoices[juce::jlimit(0, 5, juce::roundToInt(sp.slices->load()))];
        if (paramSlices != sliceCountFromPoints(settings))
            buildEqualSlicePoints(settings, paramSlices);

        if (playsNote && sample != nullptr && sample->audio.getNumSamples() > 0)
        {
            const auto totalFrames = sample->audio.getNumSamples();
            settings.startFrame = juce::jlimit(0, totalFrames - 1, juce::roundToInt(sp.trimStart->load() * static_cast<float>(totalFrames)));
            settings.endFrame = juce::jlimit(settings.startFrame + 1, totalFrames, juce::roundToInt(sp.trimEnd->load() * static_cast<float>(totalFrames)));
            const auto reg = static_cast<float>(settings.endFrame - settings.startFrame);
            settings.fadeInFrames = juce::jlimit(0.0f, reg, sp.fadeIn->load() * reg);
            settings.fadeOutFrames = juce::jlimit(0.0f, reg, sp.fadeOut->load() * reg);

            // Extend (X): override slice count ONLY for this note
            if (command == CmdExtend)
            {
                const int extSlices = extendSliceCountFromValue((x << 4) | y);
                if (extSlices > 0)
                    buildEqualSlicePoints(settings, extSlices);
            }

            const auto sliceCount = juce::jmax(1, settings.slicePointCount - 1);
            const auto slice = juce::jlimit(0, sliceCount - 1, cell.slice);

            const auto regionStart = settings.startFrame;
            const auto regionEnd = settings.endFrame;
            const auto regionLength = static_cast<float>(regionEnd - regionStart);

            auto start = regionStart + juce::roundToInt(settings.slicePoints[static_cast<size_t>(slice)] * regionLength);
            auto end = regionStart + juce::roundToInt(settings.slicePoints[static_cast<size_t>(slice + 1)] * regionLength);
            start = juce::jlimit(regionStart, regionEnd - 1, start);
            end = juce::jlimit(start + 1, regionEnd, end);

            if (end > start)
            {
                params.src.left = sample->audio.getReadPointer(0);
                params.src.right = sample->audio.getReadPointer(1);
                params.src.frames = totalFrames;
                params.src.sampleRate = sample->sampleRate;
                params.regionStart = regionStart;
                params.regionEnd = regionEnd;
                params.sliceStart = start;
                params.sliceEnd = end;
                params.gain = settings.gain;
                params.fadeIn = settings.fadeInFrames;
                params.fadeOut = settings.fadeOutFrames;
                params.velocity = static_cast<float>(cell.velocity) / 127.0f;
                params.loop = settings.loopSlices;
                params.reverse = settings.reverse;
                params.hostSampleRate = preparedSampleRate;
                params.pitchSemis = static_cast<double>(cell.note - 60 + settings.tuneSemitones)
                                  + static_cast<double>(settings.tuneCents) / 100.0;
                params.timeMode = settings.timeMode;
                params.fitLines = settings.fitLines > 0 ? settings.fitLines : length;
                params.sampleBpm = static_cast<double>(settings.sampleBpm);
                params.slicePoints = settings.slicePoints;
                params.slicePointCount = settings.slicePointCount;
                hasNote = true;
            }
        }

        if (cell.note >= 0 && !hasNote)
            engine.cutCurrent();

        ft::CommandExtras extras;
        extras.e1 = cell.command.extra1;
        extras.e2 = cell.command.extra2;
        extras.e3 = cell.command.extra3;
        extras.e4 = cell.command.extra4;

        engine.setTiming(framesPerLine);
        engine.processRow(hasNote, params, command, x, y, extras, framesPerLine);
        engine.tick(0);
    }

    lineClock = 0.0;
    tickIndex = 0;
    lineActive = true;
    playingLine.store(line, std::memory_order_relaxed);
}

void FrankensteinAudioProcessor::stopVoices(juce::MidiBuffer& outputMidi)
{
    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        if (activeMidiNotes[index] >= 0)
            outputMidi.addEvent(juce::MidiMessage::noteOff(channel + 1, activeMidiNotes[index]), 0);
        activeMidiNotes[index] = -1;
        engines[index].reset();
    }
    lastAbsoluteLine = -1;
    lineActive = false;
    playingLine.store(-1, std::memory_order_relaxed);
    for (int channel = 0; channel < channelCount; ++channel)
        playingSlices[static_cast<size_t>(channel)].store(-1, std::memory_order_relaxed);
}

void FrankensteinAudioProcessor::finishBlock(juce::AudioBuffer<float>& buffer, int sampleCount, float master)
{
    std::array<bool, channelCount> ownOutput {};

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        syncTrackFx(channel);
        fxUnits[index].setLineLength(fxFramesPerLine);

        float* left = trackBuffers[index * 2].data();
        float* right = trackBuffers[index * 2 + 1].data();

        if (fxUnits[index].isActive())
        {
            fxUnits[index].process(left, right, sampleCount);
            for (int band = 0; band < fx::kCompBands; ++band)
                gainReduction[index][static_cast<size_t>(band)].store(fxUnits[index].gainReductionDb(band), std::memory_order_relaxed);
        }
        else
        {
            for (auto& meter : gainReduction[index])
                meter.store(0.0f, std::memory_order_relaxed);
        }

        auto head = scopeHead[index];
        for (int i = 0; i < sampleCount; ++i)
        {
            scopeRing[index][static_cast<size_t>(head)] = 0.5f * (left[i] + right[i]);
            head = (head + 1) & (scopeSize - 1);
        }
        scopeHead[index] = head;
        scopePublished[index].store(head, std::memory_order_release);

        if (auto* bus = getBus(false, 1 + channel); bus != nullptr && bus->isEnabled() && bus->getNumberOfChannels() > 0)
        {
            auto trackOutput = getBusBuffer(buffer, false, 1 + channel);
            trackOutput.copyFrom(0, 0, left, sampleCount);
            if (trackOutput.getNumChannels() > 1)
                trackOutput.copyFrom(1, 0, right, sampleCount);

            if (outputTestRequested[index].exchange(false))
                testToneLeft[index] = juce::roundToInt(preparedSampleRate * 1.0);

            if (testToneLeft[index] > 0)
            {
                const auto length = juce::jmin(sampleCount, testToneLeft[index]);
                const auto step = 6.283185307179586 * 440.0 / preparedSampleRate;
                for (int i = 0; i < length; ++i)
                {
                    const auto tone = static_cast<float>(0.25 * std::sin(testTonePhase[index]));
                    testTonePhase[index] += step;
                    for (int c = 0; c < trackOutput.getNumChannels(); ++c)
                        trackOutput.addSample(c, i, tone);
                }
                testToneLeft[index] -= length;
                if (testToneLeft[index] <= 0)
                    testTonePhase[index] = 0.0;
            }

            ownOutput[index] = parameterPointers.direct[index]->load() > 0.5f;
        }
    }

    auto mainOutput = getBusBuffer(buffer, false, 0);
    if (mainOutput.getNumChannels() > 0)
    {
        float* outLeft = mainOutput.getWritePointer(0);
        float* outRight = mainOutput.getNumChannels() > 1 ? mainOutput.getWritePointer(1) : nullptr;
        for (int i = 0; i < sampleCount; ++i)
        {
            float mixedLeft = 0.0f;
            float mixedRight = 0.0f;
            for (size_t channel = 0; channel < channelCount; ++channel)
            {
                if (ownOutput[channel])
                    continue;
                mixedLeft += trackBuffers[channel * 2][static_cast<size_t>(i)];
                mixedRight += trackBuffers[channel * 2 + 1][static_cast<size_t>(i)];
            }
            outLeft[i] = ft::fastTanh(mixedLeft * master);
            if (outRight != nullptr)
                outRight[i] = ft::fastTanh(mixedRight * master);
        }
    }
}

void FrankensteinAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    juce::MidiBuffer generatedMidi;

    const auto hostSync = parameterPointers.hostSync->load() > 0.5f;
    const auto isRunning = parameterPointers.run->load() > 0.5f;
    const auto master = parameterPointers.master->load();
    const auto tempoParameter = parameterPointers.tempo->load();
    const auto selectedPattern = getCurrentPattern();
    const auto quantizedClips = parameterPointers.clipMode->load() > 0.5f;
    const auto lengthNow = getPatternLength();

    std::array<float, channelCount> trackGains {};
    for (int channel = 0; channel < channelCount; ++channel)
    {
        trackGains[static_cast<size_t>(channel)] = isTrackAudible(channel)
            ? parameterPointers.volume[static_cast<size_t>(channel)]->load()
            : 0.0f;
    }

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto index = static_cast<size_t>(channel);
        if (engineResetRequested[index].exchange(false))
            engines[index].reset();
    }

    auto bpm = static_cast<double>(tempoParameter);
    auto ppqStart = internalPpq;
    auto running = isRunning;
    if (hostSync)
    {
        running = false;
        if (auto* transport = getPlayHead())
        {
            if (const auto position = transport->getPosition())
            {
                running = position->getIsPlaying();
                bpm = position->getBpm().orFallback(bpm);
                ppqStart = position->getPpqPosition().orFallback(0.0);
            }
        }
    }

    // Which clip sounds. Free: the selected one, at once. Quantized: while running, a newly
    // selected clip is picked up when the clip that plays has finished (see beginLine); while
    // stopped the playing clip simply follows the selection.
    if (!running || bpm <= 0.0 || !quantizedClips)
        playingPattern.store(selectedPattern, std::memory_order_relaxed);

    const auto patternNow = playingPattern.load(std::memory_order_relaxed);
    if (patternNow != lastPattern || lengthNow != lastPatternLength)
    {
        lastAbsoluteLine = -1;
        lastPattern = patternNow;
        lastPatternLength = lengthNow;
    }

    lastBpm.store(bpm, std::memory_order_relaxed);

    if (!running || bpm <= 0.0)
    {
        stopVoices(generatedMidi);

        const auto stoppedFrames = buffer.getNumSamples();
        if (stoppedFrames <= maxBlockFrames)
        {
            for (auto& block : trackBuffers)
                std::fill(block.begin(), block.begin() + stoppedFrames, 0.0f);
            finishBlock(buffer, stoppedFrames, master);
        }

        midiMessages.swapWith(generatedMidi);
        return;
    }

    const auto sampleCount = buffer.getNumSamples();
    if (sampleCount > maxBlockFrames)
    {
        midiMessages.swapWith(generatedMidi);
        return;
    }
    const auto secondsPerQuarter = 60.0 / bpm;

    const auto samplesPerQuarter = juce::jmax(1.0, preparedSampleRate * secondsPerQuarter);
    const auto ppqAtEnd = ppqStart + static_cast<double>(sampleCount) / samplesPerQuarter;
    const auto lastLineInBlock = lineForPpq(ppqAtEnd);

    auto nextLine = lineForPpq(ppqStart);
    if (nextLine <= lastAbsoluteLine)
        nextLine = lastAbsoluteLine + 1;

    const auto framesPerLine = samplesPerQuarter / linesPerQuarter;
    const auto framesPerTick = framesPerLine / static_cast<double>(ft::kTicksPerLine);

    for (auto& engine : engines)
        engine.setTiming(framesPerLine);
    fxFramesPerLine = framesPerLine;

    int sampleIndex = 0;
    while (sampleIndex < sampleCount)
    {
        auto nextBoundary = sampleCount;
        if (nextLine <= lastLineInBlock)
        {
            const auto linePpq = ppqForLine(nextLine);
            const auto offset = static_cast<int>(std::llround((linePpq - ppqStart) * samplesPerQuarter));
            nextBoundary = juce::jlimit(sampleIndex, sampleCount, offset);
        }

        for (; sampleIndex < nextBoundary; ++sampleIndex)
        {
            if (lineActive && tickIndex + 1 < ft::kTicksPerLine
                && lineClock >= static_cast<double>(tickIndex + 1) * framesPerTick)
            {
                ++tickIndex;
                for (auto& engine : engines)
                    engine.tick(tickIndex);
            }

            for (int channel = 0; channel < channelCount; ++channel)
            {
                const auto index = static_cast<size_t>(channel);
                float trackLeft = 0.0f;
                float trackRight = 0.0f;
                engines[index].render(trackGains[index], trackLeft, trackRight);
                trackBuffers[index * 2][static_cast<size_t>(sampleIndex)] = trackLeft;
                trackBuffers[index * 2 + 1][static_cast<size_t>(sampleIndex)] = trackRight;
            }

            lineClock += 1.0;
        }

        if (nextBoundary < sampleCount)
        {
            beginLine(nextLine, sampleIndex, sampleCount, generatedMidi, framesPerLine);
            lastAbsoluteLine = nextLine;
            ++nextLine;
        }
    }

    finishBlock(buffer, sampleCount, master);

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto& voice = engines[static_cast<size_t>(channel)].current();
        if (voice.active && voice.started)
        {
            int slice = 0;
            float within = 0.0f;
            voice.readout(slice, within);
            playingSlices[static_cast<size_t>(channel)].store(slice, std::memory_order_relaxed);
            playingPositions[static_cast<size_t>(channel)].store(within, std::memory_order_relaxed);
        }
    }

    if (!hostSync)
        internalPpq = ppqAtEnd;

    midiMessages.swapWith(generatedMidi);
}

void FrankensteinAudioProcessor::getStateInformation(juce::MemoryBlock& destinationData)
{
    auto state = parameters.copyState();

    for (auto old = state.getChildWithName("TrackerData"); old.isValid();
         old = state.getChildWithName("TrackerData"))
        state.removeChild(old, nullptr);

    for (auto old = state.getChildWithName("TrackFx"); old.isValid(); old = state.getChildWithName("TrackFx"))
        state.removeChild(old, nullptr);

    juce::ValueTree effects("TrackFx");
    for (int channel = 0; channel < channelCount; ++channel)
        effects.setProperty("t" + juce::String(channel), juce::String(fx::toString(getTrackFx(channel))), nullptr);
    state.addChild(effects, -1, nullptr);

    juce::ValueTree tracker("TrackerData");

    juce::String encoded;
    int written = 0;
    {
        const juce::SpinLock::ScopedLockType lock(patternLock);
        for (int pattern = 0; pattern < patternCount; ++pattern)
        {
            for (int track = 0; track < channelCount; ++track)
            {
                for (int line = 0; line < lineCount; ++line)
                {
                    const auto& cell = patternBank[static_cast<size_t>(pattern)]
                                                  [static_cast<size_t>(track)]
                                                  [static_cast<size_t>(line)];

                    if (cell.note < 0 && cell.command.command == CmdNone)
                        continue;

                    encoded << pattern << ':' << track << ':' << line
                            << ':' << cell.note << ':' << cell.velocity << ':' << cell.slice
                            << ':' << cell.command.command
                            << ':' << cell.command.valueX
                            << ':' << cell.command.valueY
                            << ':' << cell.command.extra1
                            << ':' << cell.command.extra2
                            << ':' << cell.command.extra3
                            << ':' << cell.command.extra4;
                    encoded << ',';
                    ++written;
                }
            }
        }
    }
    tracker.setProperty("cells", encoded, nullptr);
    tracker.setProperty("cellCount", written, nullptr);

    for (int channel = 0; channel < channelCount; ++channel)
    {
        const auto settings = getSampleSettings(channel);
        juce::ValueTree track("Track");
        track.setProperty("index", channel, nullptr);
        const auto savedPath = getSamplePath(channel);
        track.setProperty("path", savedPath, nullptr);
        track.setProperty("startFrame", settings.startFrame, nullptr);
        track.setProperty("endFrame", settings.endFrame, nullptr);
        track.setProperty("gain", settings.gain, nullptr);
        track.setProperty("fadeIn", settings.fadeInFrames, nullptr);
        track.setProperty("fadeOut", settings.fadeOutFrames, nullptr);
        track.setProperty("reverse", settings.reverse, nullptr);
        track.setProperty("normalize", settings.normalize, nullptr);
        track.setProperty("loopSlices", settings.loopSlices, nullptr);
        track.setProperty("tuneSemitones", settings.tuneSemitones, nullptr);
        track.setProperty("tuneCents", settings.tuneCents, nullptr);
        track.setProperty("timeMode", settings.timeMode, nullptr);
        track.setProperty("fitLines", settings.fitLines, nullptr);
        track.setProperty("sampleBpm", settings.sampleBpm, nullptr);
        track.setProperty("sliceCount", settings.slicePointCount, nullptr);

        juce::String slicePoints;
        for (int i = 0; i < settings.slicePointCount; ++i)
            slicePoints << juce::String(settings.slicePoints[static_cast<size_t>(i)], 6) << ',';
        track.setProperty("slicePoints", slicePoints, nullptr);

        tracker.addChild(track, -1, nullptr);
    }

    state.addChild(tracker, -1, nullptr);

    juce::MemoryOutputStream stream(destinationData, false);
    state.writeToStream(stream);
}

void FrankensteinAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    clearUndoHistory();
    auto state = juce::ValueTree::readFromData(data, static_cast<size_t>(sizeInBytes));
    if (!state.isValid())
        return;

    auto parameterState = state.hasType("FRANKENSTEIN") ? state
                                                        : state.getChildWithName("FRANKENSTEIN");
    auto tracker = state.getChildWithName("TrackerData");
    if (!tracker.isValid() && parameterState.isValid())
        tracker = parameterState.getChildWithName("TrackerData");
    auto effects = state.getChildWithName("TrackFx");
    if (!effects.isValid() && parameterState.isValid())
        effects = parameterState.getChildWithName("TrackFx");

    if (parameterState.isValid())
    {
        auto parametersOnly = parameterState.createCopy();
        for (auto old = parametersOnly.getChildWithName("TrackerData"); old.isValid();
             old = parametersOnly.getChildWithName("TrackerData"))
            parametersOnly.removeChild(old, nullptr);
        for (auto old = parametersOnly.getChildWithName("TrackFx"); old.isValid();
             old = parametersOnly.getChildWithName("TrackFx"))
            parametersOnly.removeChild(old, nullptr);
        gPushingParameters = true;
        parameters.replaceState(parametersOnly);
        gPushingParameters = false;
    }

    for (int channel = 0; channel < channelCount; ++channel)
    {
        fx::TrackFxSettings loaded;
        if (effects.isValid())
        {
            if (fx::fromString(effects.getProperty("t" + juce::String(channel)).toString().toStdString(), loaded))
                setTrackFx(channel, loaded);
        }
        fxParamDirty[static_cast<size_t>(channel)].store(true, std::memory_order_release);
    }

    if (!tracker.isValid())
    {
        if (onStateRestored)
            onStateRestored();
        return;
    }

    const auto encoded = tracker.getProperty("cells").toString();
    if (encoded.isNotEmpty())
    {
        const juce::SpinLock::ScopedLockType lock(patternLock);
        for (auto& pattern : patternBank)
            for (auto& track : pattern)
                for (auto& cell : track)
                    cell = {};

        auto tokens = juce::StringArray::fromTokens(encoded, ",", "");
        for (const auto& token : tokens)
        {
            if (token.isEmpty())
                continue;

            auto fields = juce::StringArray::fromTokens(token, ":", "");
            if (fields.size() < 9)
                continue;

            const auto pattern = fields[0].getIntValue();
            const auto track = fields[1].getIntValue();
            const auto line = fields[2].getIntValue();
            if (pattern < 0 || pattern >= patternCount || track < 0 || track >= channelCount || line < 0 || line >= lineCount)
                continue;

            Cell cell;
            cell.note = fields[3].getIntValue();
            cell.velocity = fields[4].getIntValue();
            cell.slice = fields[5].getIntValue();
            cell.command.command = juce::jlimit(0, numCommands - 1, fields[6].getIntValue());
            cell.command.valueX = fields[7].getIntValue();
            cell.command.valueY = fields[8].getIntValue();
            if (fields.size() >= 13)
            {
                cell.command.extra1 = juce::jlimit(-127, 127, fields[9].getIntValue());
                cell.command.extra2 = juce::jlimit(-127, 127, fields[10].getIntValue());
                cell.command.extra3 = juce::jlimit(-127, 127, fields[11].getIntValue());
                cell.command.extra4 = juce::jlimit(-127, 127, fields[12].getIntValue());
            }
            patternBank[static_cast<size_t>(pattern)][static_cast<size_t>(track)][static_cast<size_t>(line)] = cell;
        }
    }

    for (int index = 0; index < tracker.getNumChildren(); ++index)
    {
        const auto track = tracker.getChild(index);
        if (!track.hasType("Track"))
            continue;

        auto channel = index;
        if (const auto storedIndex = track.getProperty("index");
            storedIndex.isInt() || storedIndex.isDouble())
        {
            const auto asInt = static_cast<int>(storedIndex);
            if (asInt >= 0 && asInt < channelCount)
                channel = asInt;
        }
        if (channel < 0 || channel >= channelCount)
            continue;

        SampleSettings settings;
        settings.startFrame = static_cast<int>(track.getProperty("startFrame"));
        settings.endFrame = static_cast<int>(track.getProperty("endFrame"));
        settings.gain = static_cast<float>(track.getProperty("gain"));
        settings.fadeInFrames = static_cast<float>(track.getProperty("fadeIn"));
        settings.fadeOutFrames = static_cast<float>(track.getProperty("fadeOut"));
        settings.reverse = static_cast<bool>(track.getProperty("reverse"));
        settings.normalize = static_cast<bool>(track.getProperty("normalize"));
        settings.loopSlices = static_cast<bool>(track.getProperty("loopSlices"));
        settings.tuneSemitones = static_cast<int>(track.getProperty("tuneSemitones"));
        settings.tuneCents = static_cast<int>(track.getProperty("tuneCents"));
        settings.timeMode = static_cast<int>(track.getProperty("timeMode"));
        settings.fitLines = static_cast<int>(track.getProperty("fitLines"));
        settings.sampleBpm = static_cast<float>(static_cast<double>(track.getProperty("sampleBpm")));

        settings.slicePointCount = juce::jlimit(2, maxSlices + 1, static_cast<int>(track.getProperty("sliceCount")));

        const auto encodedPoints = track.getProperty("slicePoints").toString();
        auto points = juce::StringArray::fromTokens(encodedPoints, ",", "");
        for (int i = 0; i < settings.slicePointCount && i < points.size(); ++i)
            settings.slicePoints[static_cast<size_t>(i)] = points[i].getFloatValue();
        settings.slicePoints[0] = 0.0f;
        settings.slicePoints[static_cast<size_t>(settings.slicePointCount - 1)] = 1.0f;

        const auto path = track.getProperty("path").toString();
        if (path.isNotEmpty())
        {
            expectedSampleNames[static_cast<size_t>(channel)] = path;
            samplePaths[static_cast<size_t>(channel)] = path;
        }

        setSampleSettings(channel, settings);

        if (path.isNotEmpty())
        {
            const juce::File file(path);
            if (file.existsAsFile())
            {
                juce::String error;
                loadSample(channel, file, error, false);
                setSampleSettings(channel, settings);
            }
            else
            {
                sampleMissing[static_cast<size_t>(channel)].store(true, std::memory_order_relaxed);
            }
        }
    }

    if (onStateRestored)
        onStateRestored();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new FrankensteinAudioProcessor();
}
