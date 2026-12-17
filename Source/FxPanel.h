#pragma once

#include <array>
#include <functional>
#include <memory>
#include <vector>

#include "Processor.h"
#include "Shared.h"

class FxPanel final : public juce::Component, private juce::Timer
{
public:
    explicit FxPanel(FrankensteinAudioProcessor& processorToUse);
    ~FxPanel() override;

    struct ParamSpec
    {
        const char* name;
        double minimum, maximum, step, defaultValue, skewMidPoint;
        const char* suffix;
    };

    void setTrack(int newTrack);
    void reload() { setTrack(track); }
    int getTrack() const { return track; }

    std::function<void()> onClose;
    std::function<void(int)> onTrackChanged;

    void paint(juce::Graphics& graphics) override;
    void resized() override;
    void visibilityChanged() override;

private:
    class EqGraph;

    void timerCallback() override;

    void showPage(int newPage);
    void commit(bool refresh = true);
    double sampleRate() const;
    void refreshControls();
    void refreshLabels();
    juce::String bandName(int band) const;

    FrankensteinAudioProcessor& processor;
    int track = 0;
    fx::TrackFxSettings current;
    bool updating = false;

    std::unique_ptr<EqGraph> graph;

    juce::ComboBox trackBox;
    juce::TextButton eqOnButton { "EQ ON" };
    juce::TextButton compOnButton { "COMPRESSOR ON" };
    juce::TextButton resetEqButton { "RESET EQ" };
    juce::TextButton resetCompButton { "RESET COMPRESSOR" };
    juce::TextButton closeButton { "CLOSE" };

    juce::Label bandLabel, freqLabel, gainLabel, qLabel;
    WheelSlider freqSlider, gainSlider, qSlider;

    // Highpass / Lowpass filters
    juce::TextButton hpfOnButton { "HPF" };
    juce::TextButton lpfOnButton { "LPF" };
    juce::Label hpfFreqLabel, hpfQLabel, lpfFreqLabel, lpfQLabel;
    WheelSlider hpfFreqSlider, hpfQSlider, lpfFreqSlider, lpfQSlider;

    std::array<juce::Label, fx::kCrossovers> crossoverLabels;
    std::array<WheelSlider, fx::kCrossovers> crossoverSliders;

    static constexpr int paramsPerBand = 5;
    std::array<std::array<juce::Label, paramsPerBand>, fx::kCompBands> compLabels;
    std::array<std::array<WheelSlider, paramsPerBand>, fx::kCompBands> compSliders;
    std::array<juce::TextButton, fx::kCompBands> bypassButtons;

    int page = 0;
    juce::TextButton eqPageButton { "EQ + COMPRESSOR" };
    juce::TextButton fxPageButton { "SATURATION, ECHO, REVERB" };
    juce::TextButton ownOutputButton { "OWN OUTPUT" };
    juce::TextButton monoButton { "STEREO" };
    juce::TextButton soloButton { "SOLO" };
    juce::Label panLabel;
    WheelSlider panSlider;
    static juce::String panText(float pan);
    void syncSoloButton();
    juce::TextButton resetEffectsButton { "RESET EFFECTS" };
    juce::TextButton testToneButton { "TEST TONE" };
    juce::Label outputStatusLabel;
    bool outputWasActive = false;
    void refreshOutputStatus(bool force);
    juce::TextButton satOnButton { "SATURATION ON" };
    juce::TextButton echoOnButton { "ECHO ON" };
    juce::TextButton reverbOnButton { "REVERB ON" };
    juce::TextButton echoSyncButton { "SYNC TO LINES" };
    juce::TextButton echoPingPongButton { "PING-PONG" };
    static constexpr int effectParams = 5;
    std::array<WheelSlider, effectParams> satSliders, echoSliders, reverbSliders;
    std::array<juce::Label, effectParams> satLabels, echoLabels, reverbLabels;
    std::array<juce::Rectangle<int>, 3> effectHeaders;
    juce::Rectangle<int> orderNoteArea;
    std::vector<juce::Component*> pageOne, pageTwo;

    std::array<juce::Rectangle<int>, fx::kCompBands> bandHeaders;
    juce::Rectangle<int> eqTitleArea, compTitleArea;
    std::array<float, fx::kCompBands> shownReduction {};
};