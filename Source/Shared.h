#pragma once

#include <JuceHeader.h>
#include <array>
#include <cmath>
#include <functional>

//  ---- Colours ------------------------------------------------------------------------
//
//  The interface is drawn from one orange palette (the "base"). A colour theme
//  does not use a second palette: it moves every colour's hue to the theme's and
//  scales its saturation, so the dark panels pick up the theme's undertone and
//  the accents take its colour. The names below are variables, not constants, so
//  the theme can change while the window is open.

struct ColourTheme
{
    const char* name;
    juce::uint32 accentArgb;   // the theme's main colour, exactly as chosen
    float panelTint;           // how strongly the dark panels pick up the accent's hue (1 = as the base palette)
};

inline const std::array<ColourTheme, 6> colourThemes { {
    { "Yellow", 0xFFFCBA00, 1.00f },     // #FCBA00
    { "Blue",   0xFF0024F0, 0.95f },     // #0024F0
    { "Red",    0xFFD12600, 1.05f },     // #D12600
    { "Green",  0xFF72D600, 0.85f },     // #72D600
    { "Orange", 0xFFFF5900, 1.00f },     // #FF5900
    { "White",  0xFFD4FFFB, 0.06f }      // #D4FFFB
} };

inline constexpr int baseColourTheme = 4;   // Orange

inline const juce::Colour baseBackground    = juce::Colour::fromRGB(12, 10, 9);
inline const juce::Colour basePanel         = juce::Colour::fromRGB(20, 17, 14);
inline const juce::Colour basePanelRaised   = juce::Colour::fromRGB(28, 24, 20);
inline const juce::Colour baseLineColour    = juce::Colour::fromRGB(40, 35, 30);
inline const juce::Colour baseTextColour    = juce::Colour::fromRGB(214, 205, 196);
inline const juce::Colour baseDimText       = juce::Colour::fromRGB(116, 105, 94);
inline const juce::Colour baseAccent        = juce::Colour::fromRGB(236, 146, 62);   // the main orange
inline const juce::Colour baseWarnColour    = juce::Colour::fromRGB(240, 190, 90);   // amber, for trim handles
inline const juce::Colour baseCommandColour = juce::Colour::fromRGB(224, 122, 96);   // warmer red-orange

// Eight track colours, all close together, so the panel reads as one instrument
// rather than a rainbow.
inline const std::array<juce::Colour, 8> baseTrackColours {
    juce::Colour::fromRGB(236, 146, 62),  juce::Colour::fromRGB(228, 122, 74),
    juce::Colour::fromRGB(244, 176, 88),  juce::Colour::fromRGB(214, 108, 66),
    juce::Colour::fromRGB(250, 196, 118), juce::Colour::fromRGB(222, 136, 84),
    juce::Colour::fromRGB(238, 162, 70),  juce::Colour::fromRGB(206, 116, 92)
};

//  The colours the interface actually paints with. applyColourTheme() fills them in.
inline juce::Colour background    = baseBackground;
inline juce::Colour panel         = basePanel;
inline juce::Colour panelRaised   = basePanelRaised;
inline juce::Colour lineColour    = baseLineColour;
inline juce::Colour textColour    = baseTextColour;
inline juce::Colour dimText       = baseDimText;
inline juce::Colour accent        = baseAccent;
inline juce::Colour warnColour    = baseWarnColour;
inline juce::Colour commandColour = baseCommandColour;
inline std::array<juce::Colour, 8> trackColours = baseTrackColours;

inline int currentColourTheme = baseColourTheme;

//  A base-palette colour as it looks in a theme.
inline juce::Colour retint(juce::Colour base, int theme)
{
    const auto& t = colourThemes[static_cast<size_t>(juce::jlimit(0, static_cast<int>(colourThemes.size()) - 1, theme))];

    const juce::Colour themeAccent(t.accentArgb);

    //  The base accent becomes the theme's accent exactly.
    if (base == baseAccent)
        return themeAccent;

    float accentH = 0.0f, accentS = 0.0f, accentB = 0.0f;
    themeAccent.getHSB(accentH, accentS, accentB);
    float baseH = 0.0f, baseS = 0.0f, baseB = 0.0f;
    baseAccent.getHSB(baseH, baseS, baseB);

    float h = 0.0f, s = 0.0f, b = 0.0f;
    base.getHSB(h, s, b);

    //  Every colour keeps its place relative to the accent on the colour wheel.
    h = std::fmod(h + (accentH - baseH) + 1.0f, 1.0f);

    if (s >= 0.45f)
    {
        //  A colourful colour (amber, the command colour, the track colours) follows the accent's
        //  saturation and brightness.
        s = juce::jlimit(0.0f, 1.0f, s * (baseS > 0.0f ? accentS / baseS : 1.0f));
        b = juce::jlimit(0.0f, 1.0f, b * (baseB > 0.0f ? accentB / baseB : 1.0f));
    }
    else
    {
        //  The dark panels and the text only take the hue.
        s = juce::jlimit(0.0f, 1.0f, s * t.panelTint);
    }
    return juce::Colour::fromHSV(h, s, b, base.getFloatAlpha());
}

inline void applyColourTheme(int theme)
{
    currentColourTheme = juce::jlimit(0, static_cast<int>(colourThemes.size()) - 1, theme);

    background    = retint(baseBackground, currentColourTheme);
    panel         = retint(basePanel, currentColourTheme);
    panelRaised   = retint(basePanelRaised, currentColourTheme);
    lineColour    = retint(baseLineColour, currentColourTheme);
    textColour    = retint(baseTextColour, currentColourTheme);
    dimText       = retint(baseDimText, currentColourTheme);
    accent        = retint(baseAccent, currentColourTheme);     // exactly the theme's colour
    warnColour    = retint(baseWarnColour, currentColourTheme);
    commandColour = retint(baseCommandColour, currentColourTheme);

    for (size_t i = 0; i < trackColours.size(); ++i)
        trackColours[i] = retint(baseTrackColours[i], currentColourTheme);
}

//  The chosen theme is a user preference, kept beside the library folder setting
//  rather than in the project.
inline juce::File colourThemeFile()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
             .getChildFile("FrankensteinTracker")
             .getChildFile("theme.txt");
}

inline void loadSavedColourTheme()
{
    const auto file = colourThemeFile();
    if (!file.existsAsFile())
        return;

    const auto name = file.loadFileAsString().trim();
    for (size_t i = 0; i < colourThemes.size(); ++i)
        if (name.equalsIgnoreCase(colourThemes[i].name))
            applyColourTheme(static_cast<int>(i));
}

inline void saveColourTheme()
{
    const auto file = colourThemeFile();
    file.getParentDirectory().createDirectory();
    file.replaceWithText(colourThemes[static_cast<size_t>(currentColourTheme)].name);
}

inline juce::String hexByte(int value)
{
    return juce::String::toHexString(juce::jlimit(0, 255, value)).toUpperCase().paddedLeft('0', 2);
}

inline juce::String formatSeconds(int frames, double sampleRate)
{
    if (sampleRate <= 0.0)
        return juce::String(frames) + " fr";
    return juce::String(static_cast<double>(frames) / sampleRate, 3) + " s";
}

//  A small square toggle with a letter in it (M for mute, S for solo). Lit squares are filled.
class LetterToggle final : public juce::ToggleButton
{
public:
    void paintButton(juce::Graphics& g, bool highlighted, bool) override
    {
        const auto area = getLocalBounds().toFloat().reduced(2.0f);
        const auto on = getToggleState();
        const auto fill = findColour(juce::ToggleButton::tickColourId);

        g.setColour(on ? fill : panelRaised);
        g.fillRoundedRectangle(area, 3.0f);
        g.setColour(on ? fill : (highlighted ? textColour : lineColour.brighter(0.35f)));
        g.drawRoundedRectangle(area.reduced(0.5f), 3.0f, 1.2f);

        g.setColour(on ? background : (highlighted ? textColour : findColour(juce::ToggleButton::textColourId)));
        g.setFont(juce::Font(juce::FontOptions(juce::jmin(13.0f, area.getHeight() * 0.62f), juce::Font::bold)));
        g.drawText(getButtonText(), getLocalBounds(), juce::Justification::centred, false);
    }
};

//  Slider with middle-click + wheel control:
//  Hover over any slider, click the wheel (or hold it) and turn.
//  Moving off the slider or middle-clicking again disarms wheel control.
class WheelSlider final : public juce::Slider
{
public:
    WheelSlider()
    {
        setScrollWheelEnabled(false);
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isMiddleButtonDown())
        {
            if (!isEnabled())
                return;
            middleHeld = true;
            movedWhileHeld = false;
            wheelArmed = !wheelArmed;
            repaint();
            return;
        }
        juce::Slider::mouseDown(event);
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        if (middleHeld)
        {
            middleHeld = false;
            if (movedWhileHeld)
            {
                wheelArmed = false;
                repaint();
            }
            return;
        }
        juce::Slider::mouseUp(event);
    }

    void mouseExit(const juce::MouseEvent& event) override
    {
        if (wheelArmed && !middleHeld)
        {
            wheelArmed = false;
            repaint();
        }
        juce::Slider::mouseExit(event);
    }

    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
    {
        if (!isEnabled())
            return;

        if (wheelArmed || event.mods.isMiddleButtonDown())
        {
            if (middleHeld)
                movedWhileHeld = true;

            const double delta = std::abs(wheel.deltaY) >= std::abs(wheel.deltaX) ? wheel.deltaY : wheel.deltaX;
            if (std::abs(delta) < 1.0e-6)
                return;

            const double dir = delta > 0.0 ? 1.0 : -1.0;
            const double minV = getMinimum();
            const double maxV = getMaximum();
            const double span = maxV - minV;
            const double step = getInterval();

            double nextVal = getValue();
            if (step >= 1.0 && span <= 256.0)
            {
                const double mult = (event.mods.isShiftDown() || span <= 32.0) ? 1.0 : 4.0;
                nextVal = juce::jlimit(minV, maxV, nextVal + dir * step * mult);
            }
            else
            {
                const double notch = event.mods.isShiftDown() ? 0.005 : 0.025;
                const double prop = juce::jlimit(0.0, 1.0, valueToProportionOfLength(nextVal) + dir * notch);
                nextVal = proportionOfLengthToValue(prop);
                if (step > 0.0)
                    nextVal = snapValue(nextVal, juce::Slider::notDragging);
                nextVal = juce::jlimit(minV, maxV, nextVal);
            }

            if (onWheelGestureStart)
                onWheelGestureStart();
            setValue(nextVal, juce::sendNotificationSync);
            if (onWheelGestureEnd)
                onWheelGestureEnd();
            return;
        }

        if (auto* parent = getParentComponent())
            parent->mouseWheelMove(event.getEventRelativeTo(parent), wheel);
    }

    void paint(juce::Graphics& g) override
    {
        juce::Slider::paint(g);
        if (wheelArmed)
        {
            g.setColour(accent);
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 2.5f, 1.5f);
        }
    }

    std::function<void()> onWheelGestureStart;
    std::function<void()> onWheelGestureEnd;

private:
    bool wheelArmed = false;
    bool middleHeld = false;
    bool movedWhileHeld = false;
};
