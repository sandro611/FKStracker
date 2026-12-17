#if defined(_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

#include "Editor.h"
#include "Shared.h"

namespace
{
//  Every open editor, so a theme change reaches all of them.
std::vector<FrankensteinAudioProcessorEditor*>& liveEditors()
{
    static std::vector<FrankensteinAudioProcessorEditor*> editors;
    return editors;
}

// The six effects, as they appear in the command dropdown.
juce::StringArray makeCommandNames()
{
    //  Same order as FrankensteinAudioProcessor::Command: the list position IS the command number.
    return { "---", "X Extend (Slice Count)", "4 Vibrato", "0 Arpeggio",
             "E Note Roll", "D Note Delay", "C Note Cut / Off",
             "1 Slide Up", "2 Slide Down", "7 Tremolo", "A Volume Slide",
             "8 Pan", "9 Sample Offset", "R Retrigger", "F Reverse",
             "S TIME STRETCH", "W Stretch Window", "L Note Level" };
}

//  Pattern and length names for the header dropdowns.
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

//  "volume3", "mute5" and so on, matching the parameter ids in the processor.
juce::String parameterId(const juce::String& prefix, int index)
{
    return prefix + juce::String(index + 1);
}

//  ---- Effect keys ---------------------------------------------------------------------------
//
//  Keys 1 to 9 write an effect to the highlighted line. Holding one and turning the wheel
//  over a cell edits that effect's parameters on that cell, one at a time; the wheel button
//  moves on to the next parameter.

//  Keys 1-9 as before, then one letter for every other effect (the letter is the effect's own
//  letter in the grid where it is free, otherwise a mnemonic: U = slide up, N = slide dowN).
int effectCommandForKey(int ch)
{
    if (ch >= 'a' && ch <= 'z')
        ch = ch - 'a' + 'A';

    switch (ch)
    {
        case '1':
        case 'X': return FrankensteinAudioProcessor::CmdExtend;
        case 'U': return FrankensteinAudioProcessor::CmdSlideUp;
        case 'N': return FrankensteinAudioProcessor::CmdSlideDown;
        case 'T': return FrankensteinAudioProcessor::CmdTremolo;
        case 'A': return FrankensteinAudioProcessor::CmdVolumeSlide;
        case 'P': return FrankensteinAudioProcessor::CmdPan;
        case 'O': return FrankensteinAudioProcessor::CmdSampleOffset;
        case 'W': return FrankensteinAudioProcessor::CmdStretchWindow;
        case 'L': return FrankensteinAudioProcessor::CmdLevel;
        case '2': return FrankensteinAudioProcessor::CmdVibrato;
        case '3': return FrankensteinAudioProcessor::CmdArpeggio;
        case '4': return FrankensteinAudioProcessor::CmdRoll;
        case '5': return FrankensteinAudioProcessor::CmdDelay;
        case '6': return FrankensteinAudioProcessor::CmdCut;
        case '7': return FrankensteinAudioProcessor::CmdStretch;
        case '8': return FrankensteinAudioProcessor::CmdRetrigger;
        case '9': return FrankensteinAudioProcessor::CmdReverse;
        default:  return -1;
    }
}

//  Which of the effect keys is down right now (0 if none).
int heldEffectKey()
{
    static const char keys[] = "123456789XUNTAPOWL";
    for (const char ch : keys)
        if (ch != 0 && juce::KeyPress::isKeyCurrentlyDown(ch))
            return ch;
    return 0;
}

enum class EffectField { X, Y, XY, Extra1, Extra2, Extra3, Extra4, Slices };

struct EffectParam
{
    const char* name;
    EffectField field;
    int minimum, maximum, step;
};

//  The parameters of each effect, in the order the wheel button steps through them.
const std::vector<EffectParam>& effectParameters(int command)
{
    using F = EffectField;
    static const std::vector<EffectParam> none;
    //  Extend: 0 = no override, then 1, 2, 4, 8, 16, 32 slices for this note only.
    static const std::vector<EffectParam> extend { { "SLICE COUNT (0 = OFF)", F::Slices, 0, 6, 1 } };
    static const std::vector<EffectParam> slide { { "SPEED", F::XY, 0, 255, 2 } };
    static const std::vector<EffectParam> tremolo { { "SPEED", F::X, 0, 15, 1 }, { "DEPTH", F::Y, 0, 15, 1 } };
    static const std::vector<EffectParam> volumeSlide { { "UP PER TICK", F::X, 0, 15, 1 }, { "DOWN PER TICK", F::Y, 0, 15, 1 } };
    static const std::vector<EffectParam> pan { { "PAN (128 = CENTRE)", F::XY, 0, 255, 4 } };
    static const std::vector<EffectParam> sampleOffset { { "START POSITION (OF 255)", F::XY, 0, 255, 4 } };
    static const std::vector<EffectParam> stretchWindow { { "WINDOW SIZE (0-4)", F::X, 0, 4, 1 } };
    static const std::vector<EffectParam> level { { "LEVEL (255 = FULL)", F::XY, 0, 255, 5 } };
    static const std::vector<EffectParam> vibrato { { "SPEED", F::X, 0, 15, 1 }, { "DEPTH", F::Y, 0, 15, 1 } };
    static const std::vector<EffectParam> arpeggio { { "FIRST NOTE (SEMITONES UP)", F::X, 0, 15, 1 }, { "SECOND NOTE (SEMITONES UP)", F::Y, 0, 15, 1 } };
    static const std::vector<EffectParam> roll { { "REPEATS PER LINE", F::X, 1, 15, 1 }, { "LINES", F::Y, 1, 15, 1 },
                                                 { "VOLUME STEP %", F::Extra1, -100, 100, 5 }, { "PITCH STEP", F::Extra2, -12, 12, 1 },
                                                 { "GATE %", F::Extra3, 0, 100, 5 } };
    static const std::vector<EffectParam> ticks { { "TICKS INTO THE LINE", F::X, 0, 5, 1 } };
    static const std::vector<EffectParam> stretch { { "AMOUNT", F::XY, 0, 255, 2 }, { "WINDOW (0 = DEFAULT)", F::Extra1, 0, 5, 1 },
                                                    { "START POSITION %", F::Extra2, 0, 100, 5 }, { "BLUR %", F::Extra3, 0, 100, 5 },
                                                    { "MONO %", F::Extra4, 0, 100, 5 } };
    static const std::vector<EffectParam> retrigger { { "EVERY N TICKS", F::X, 0, 15, 1 }, { "FADE PER HIT", F::Y, 0, 15, 1 } };
    static const std::vector<EffectParam> reverse { { "BACKWARDS (0 OFF, 1 ON)", F::Y, 0, 1, 1 } };

    switch (command)
    {
        case FrankensteinAudioProcessor::CmdExtend:       return extend;
        case FrankensteinAudioProcessor::CmdSlideUp:
        case FrankensteinAudioProcessor::CmdSlideDown:    return slide;
        case FrankensteinAudioProcessor::CmdTremolo:      return tremolo;
        case FrankensteinAudioProcessor::CmdVolumeSlide:  return volumeSlide;
        case FrankensteinAudioProcessor::CmdPan:          return pan;
        case FrankensteinAudioProcessor::CmdSampleOffset: return sampleOffset;
        case FrankensteinAudioProcessor::CmdStretchWindow:return stretchWindow;
        case FrankensteinAudioProcessor::CmdLevel:        return level;
        case FrankensteinAudioProcessor::CmdVibrato:    return vibrato;
        case FrankensteinAudioProcessor::CmdArpeggio:   return arpeggio;
        case FrankensteinAudioProcessor::CmdRoll:       return roll;
        case FrankensteinAudioProcessor::CmdDelay:
        case FrankensteinAudioProcessor::CmdCut:        return ticks;
        case FrankensteinAudioProcessor::CmdStretch:    return stretch;
        case FrankensteinAudioProcessor::CmdRetrigger:  return retrigger;
        case FrankensteinAudioProcessor::CmdReverse:    return reverse;
        default:                                        return none;
    }
}

constexpr int kExtendChoices[6] { 1, 2, 4, 8, 16, 32 };

int readField(const FrankensteinAudioProcessor::CommandCell& c, EffectField field)
{
    switch (field)
    {
        case EffectField::X:      return c.valueX;
        case EffectField::Y:      return c.valueY;
        case EffectField::XY:     return (juce::jlimit(0, 15, c.valueX) << 4) | juce::jlimit(0, 15, c.valueY);
        case EffectField::Slices:
        {
            const auto count = FrankensteinAudioProcessor::extendSliceCountFromValue((juce::jlimit(0, 15, c.valueX) << 4) | juce::jlimit(0, 15, c.valueY));
            int index = 0;
            for (int i = 0; i < 6; ++i)
                if (kExtendChoices[i] == count)
                    index = i + 1;
            return index;
        }
        case EffectField::Extra1: return c.extra1;
        case EffectField::Extra2: return c.extra2;
        case EffectField::Extra3: return c.extra3;
        default:                  return c.extra4;
    }
}

void writeField(FrankensteinAudioProcessor::CommandCell& c, EffectField field, int value)
{
    switch (field)
    {
        case EffectField::X:      c.valueX = value; break;
        case EffectField::Y:      c.valueY = value; break;
        case EffectField::XY:     c.valueX = (value >> 4) & 15; c.valueY = value & 15; break;
        case EffectField::Slices:
        {
            const auto count = value <= 0 ? 0 : kExtendChoices[juce::jlimit(1, 6, value) - 1];
            c.valueX = (count >> 4) & 15;
            c.valueY = count & 15;
            break;
        }
        case EffectField::Extra1: c.extra1 = value; break;
        case EffectField::Extra2: c.extra2 = value; break;
        case EffectField::Extra3: c.extra3 = value; break;
        default:                  c.extra4 = value; break;
    }
}

juce::String describeEffectValue(int command, const EffectParam& param, int value)
{
    if (param.field == EffectField::Slices)
        return value <= 0 ? juce::String("OFF  (the sampler's own slice count)")
                          : juce::String(kExtendChoices[juce::jlimit(1, 6, value) - 1]) + " slices";
    if (command == FrankensteinAudioProcessor::CmdStretch && param.field == EffectField::XY)
        return value == 0 ? juce::String("OFF")
             : value >= 255 ? juce::String("FREEZE")
                            : juce::String(value) + "  (" + juce::String(std::pow(2.0, value / 20.0), value < 40 ? 2 : 1) + "x)";
    return juce::String(value);
}

//  A command cell as it is written in the grid: the letter then two hex values.
juce::String commandText(const FrankensteinAudioProcessor::CommandCell& cell)
{
    if (cell.command == FrankensteinAudioProcessor::CmdNone)
        return "---";

    //  Letter, then one hex digit each for X and Y: S28, 4F3, C02.
    return juce::String::charToString(FrankensteinAudioProcessor::commandLetter(cell.command))
         + juce::String::toHexString(juce::jlimit(0, 15, cell.valueX)).toUpperCase()
         + juce::String::toHexString(juce::jlimit(0, 15, cell.valueY)).toUpperCase()
         + ((cell.extra1 | cell.extra2 | cell.extra3 | cell.extra4) != 0 ? "+" : "");
}

//  Shared label styling, used all over the editor.
void setupLabel(juce::Label& label, const juce::String& text)
{
    label.setText(text, juce::dontSendNotification);
    label.setFont(juce::Font(juce::FontOptions(9.0f, juce::Font::bold)));
    label.setColour(juce::Label::textColourId, dimText);
    label.setJustificationType(juce::Justification::centredLeft);
}
}

//==============================================================================
TrackerGrid::TrackerGrid(FrankensteinAudioProcessor& processorToUse) : processor(processorToUse)
{
    setSize(1000, headerHeight + FrankensteinAudioProcessor::lineCount * rowHeight);
    lastPaintedLine = processor.getPlayingLine();
}

void TrackerGrid::parentHierarchyChanged()
{
    if (isShowing() && !isTimerRunning())
        startTimerHz(8);
}

void TrackerGrid::updateRepaintTimer()
{
    const auto line = processor.getPlayingLine();
    if (line == lastPaintedLine)
        return;

    lastPaintedLine = line;
    startTimerHz(line >= 0 ? 30 : 8);
}

void TrackerGrid::setNoteInput(int note, int velocity, int slice)
{
    inputNote = juce::jlimit(0, 127, note);
    inputVelocity = juce::jlimit(1, 127, velocity);
    inputSlice = juce::jlimit(0, 31, slice);
}

void TrackerGrid::setCommandInput(FrankensteinAudioProcessor::Command command, int valueX, int valueY,
                                  int extra1, int extra2, int extra3, int extra4)
{
    inputCommand.command = juce::jlimit(0, static_cast<int>(FrankensteinAudioProcessor::numCommands) - 1,
                                        static_cast<int>(command));
    inputCommand.valueX = juce::jlimit(0, 15, valueX);
    inputCommand.valueY = juce::jlimit(0, 15, valueY);
    inputCommand.extra1 = juce::jlimit(-127, 127, extra1);
    inputCommand.extra2 = juce::jlimit(-127, 127, extra2);
    inputCommand.extra3 = juce::jlimit(-127, 127, extra3);
    inputCommand.extra4 = juce::jlimit(-127, 127, extra4);
}

void TrackerGrid::applyCommandToSelectedLine()
{
    if (selectedLine < 0 || selectedTrack < 0)
        return;

    auto cell = processor.getCell(processor.getCurrentPattern(), selectedTrack, selectedLine);

    // Update overwrites whatever the line holds: the values being edited are
    // what the line should now carry, whether or not a command was there
    // before. An empty selection clears the line.
    cell.command = inputCommand;

    processor.setCell(processor.getCurrentPattern(), selectedTrack, selectedLine, cell);
    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
}

void TrackerGrid::toggleCommandOnSelectedLine()
{
    if (selectedLine < 0 || selectedTrack < 0)
        return;

    auto cell = processor.getCell(processor.getCurrentPattern(), selectedTrack, selectedLine);

    // Write toggles: pressing it on a line that already carries the chosen
    // command clears it, so the same control adds and removes.
    if (cell.command.command == inputCommand.command
        && inputCommand.command != FrankensteinAudioProcessor::CmdNone)
    {
        cell.command = {};
    }
    else
    {
        cell.command = inputCommand;
    }

    processor.setCell(processor.getCurrentPattern(), selectedTrack, selectedLine, cell);
    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
}

//  A key that is held down repeats. The first press writes the effect; the repeats must not,
//  or they would overwrite what the wheel is editing.
bool TrackerGrid::effectKeyRepeat(int command)
{
    if (effectKeyActive && effectKeyCommand == command)
        return true;

    effectKeyActive = true;
    effectKeyCommand = command;
    effectParamCommand = -1;
    effectParamIndex = 0;
    return false;
}

void TrackerGrid::resetEffectEdit()
{
    effectKeyActive = false;
    effectKeyCommand = -1;
    effectParamCommand = -1;
    effectParamIndex = 0;
}

void TrackerGrid::announceEffectParameter(int command, const juce::String& valueText)
{
    const auto& params = effectParameters(command);
    if (params.empty() || !onStatus)
        return;

    const auto& param = params[static_cast<size_t>(effectParamIndex)];
    onStatus(FrankensteinAudioProcessor::commandName(command).toUpperCase() + "     " + param.name + "  ["
             + juce::String(effectParamIndex + 1) + " of " + juce::String(static_cast<int>(params.size())) + "]"
             + (valueText.isNotEmpty() ? "  =  " + valueText : juce::String())
             + (params.size() > 1 ? "     WHEEL BUTTON: NEXT PARAMETER" : juce::String()));
}

void TrackerGrid::nextEffectParameter()
{
    const auto command = effectCommandForKey(heldEffectKey());
    const auto& params = effectParameters(command);
    if (params.empty())
        return;

    if (command != effectParamCommand)
    {
        effectParamCommand = command;
        effectParamIndex = 0;
    }

    effectParamIndex = (effectParamIndex + 1) % static_cast<int>(params.size());

    juce::String valueText;
    if (selectedLine >= 0 && selectedTrack >= 0)
    {
        const auto cell = processor.getCell(processor.getCurrentPattern(), selectedTrack, selectedLine);
        if (cell.command.command == command)
            valueText = describeEffectValue(command, params[static_cast<size_t>(effectParamIndex)],
                                            readField(cell.command, params[static_cast<size_t>(effectParamIndex)].field));
    }
    announceEffectParameter(command, valueText);
}

//  Effect key held + wheel over a cell: change the current parameter of that effect on that cell.
void TrackerGrid::editEffectParameter(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel, int command)
{
    int line = 0;
    int track = -1;
    if (!hitTestCell(event.getPosition(), line, track) || track < 0)
        return;

    const auto& params = effectParameters(command);
    if (params.empty())
        return;

    if (command != effectParamCommand)
    {
        effectParamCommand = command;
        effectParamIndex = 0;
    }
    effectParamIndex = juce::jlimit(0, static_cast<int>(params.size()) - 1, effectParamIndex);

    selectTrack(track);
    selectedLine = line;

    const auto pattern = processor.getCurrentPattern();
    auto cell = processor.getCell(pattern, track, line);
    if (cell.command.command != command)
    {
        // The effect was not on this cell yet: it starts from nothing.
        cell.command = FrankensteinAudioProcessor::CommandCell();
        cell.command.command = command;
        if (command == FrankensteinAudioProcessor::CmdLevel)
            cell.command.valueX = cell.command.valueY = 15;          // full level
        else if (command == FrankensteinAudioProcessor::CmdPan)
            cell.command.valueX = 8;                                 // centre
    }

    const auto& param = params[static_cast<size_t>(effectParamIndex)];
    const auto direction = wheel.deltaY > 0.0f ? 1 : -1;
    const auto value = juce::jlimit(param.minimum, param.maximum, readField(cell.command, param.field) + direction * param.step);
    writeField(cell.command, param.field, value);
    processor.setCell(pattern, track, line, cell);

    announceEffectParameter(command, describeEffectValue(command, param, value));
    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
}

bool TrackerGrid::copySelectedCell()
{
    if (selectedLine < 0 || selectedTrack < 0)
        return false;

    processor.clipboardCell = processor.getCell(processor.getCurrentPattern(), selectedTrack, selectedLine);
    processor.hasClipboardCell = true;
    return true;
}

bool TrackerGrid::pasteToSelectedCell()
{
    if (!processor.hasClipboardCell || selectedLine < 0 || selectedTrack < 0)
        return false;

    auto cell = processor.clipboardCell;

    // The slice number means "slice n of this track's sample", so keep it inside
    // what the destination track actually has.
    cell.slice = juce::jlimit(0, juce::jmax(0, processor.getSliceCount(selectedTrack) - 1), cell.slice);

    processor.setCell(processor.getCurrentPattern(), selectedTrack, selectedLine, cell);
    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
    return true;
}

bool TrackerGrid::deleteSelectedCell()
{
    if (selectedLine < 0 || selectedTrack < 0)
        return false;

    // The effect belongs to its note, so the whole cell goes: note, velocity,
    // slice and command.
    processor.setCell(processor.getCurrentPattern(), selectedTrack, selectedLine, {});
    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
    return true;
}

void TrackerGrid::copyPatternToPattern(int fromPattern, int toPattern)
{
    if (fromPattern == toPattern)
        return;
    if (fromPattern < 0 || fromPattern >= FrankensteinAudioProcessor::patternCount)
        return;
    if (toPattern < 0 || toPattern >= FrankensteinAudioProcessor::patternCount)
        return;

    const auto length = processor.getPatternLength();

    // Every track and line is copied, clearing lines the source leaves empty so
    // the target becomes an exact copy rather than a merge. One undo step.
    processor.beginUndoGroup();
    for (int track = 0; track < FrankensteinAudioProcessor::channelCount; ++track)
    {
        for (int line = 0; line < length; ++line)
        {
            const auto cell = processor.getCell(fromPattern, track, line);
            processor.setCell(toPattern, track, line, cell);
        }
        for (int line = length; line < FrankensteinAudioProcessor::lineCount; ++line)
            processor.setCell(toPattern, track, line, {});
    }
    processor.endUndoGroup();

    repaint();
}

void TrackerGrid::setSelectedTrack(int track)
{
    selectTrack(juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1, track));
}

void TrackerGrid::setSelectedLine(int line)
{
    selectedLine = juce::jlimit(0, processor.getPatternLength() - 1, line);
    repaint();
}

void TrackerGrid::selectTrack(int track)
{
    if (selectedTrack == track)
        return;
    selectedTrack = track;
    repaint();
    if (onTrackSelected)
        onTrackSelected(selectedTrack);
}

juce::String TrackerGrid::noteName(int note) const
{
    return juce::MidiMessage::getMidiNoteName(note, true, true, 3);
}

bool TrackerGrid::hitTestCell(juce::Point<int> position, int& line, int& track) const
{
    if (position.y < headerHeight)
        return false;

    line = (position.y - headerHeight) / rowHeight;
    if (line < 0 || line >= processor.getPatternLength())
        return false;

    if (position.x < lineNumberWidth)
    {
        track = -1;
        return true;
    }

    const auto trackWidth = static_cast<float>(getWidth() - lineNumberWidth)
                          / static_cast<float>(FrankensteinAudioProcessor::channelCount);
    track = static_cast<int>(static_cast<float>(position.x - lineNumberWidth) / trackWidth);
    if (track < 0 || track >= FrankensteinAudioProcessor::channelCount)
    {
        track = -1;
        return true;
    }
    return true;
}

void TrackerGrid::paint(juce::Graphics& g)
{
    updateRepaintTimer();

    const auto trackWidth = static_cast<float>(juce::jmax(1, getWidth() - lineNumberWidth))
                          / static_cast<float>(FrankensteinAudioProcessor::channelCount);

    // Only what is in the clip is drawn. The grid is 128 lines tall but a window shows a
    // dozen of them, and a repaint of one row should not redraw the rest.
    const auto clip = g.getClipBounds();

    g.fillAll(background);

    if (clip.getY() < headerHeight)
    {
        g.setColour(panel);
        g.fillRect(0, 0, getWidth(), headerHeight);
        g.setColour(lineColour);
        g.drawHorizontalLine(headerHeight - 1, 0.0f, static_cast<float>(getWidth()));

        g.setColour(dimText);
        g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
        g.drawText("LINE", 8, 0, lineNumberWidth - 12, headerHeight, juce::Justification::centredLeft);

        for (int track = 0; track < FrankensteinAudioProcessor::channelCount; ++track)
        {
            const auto x = static_cast<float>(lineNumberWidth) + trackWidth * static_cast<float>(track);
            const auto trackIndex = static_cast<size_t>(track);
            const auto sample = processor.getSampleView(track);
            auto title = sample.name.isNotEmpty() ? sample.name : "EMPTY";
            title = juce::String(track + 1).paddedLeft('0', 2) + "  " + title;
            if (sample.settings.reverse)
                title = title + "  [REV]";
            g.setColour(track == selectedTrack ? trackColours[trackIndex] : dimText);
            g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
            g.drawText(title, static_cast<int>(x + 5.0f), 0, juce::jmax(1, static_cast<int>(trackWidth - 10.0f)),
                       headerHeight, juce::Justification::centredLeft, true);
        }
    }

    for (int track = 0; track < FrankensteinAudioProcessor::channelCount; ++track)
    {
        const auto x = static_cast<float>(lineNumberWidth) + trackWidth * static_cast<float>(track);
        g.setColour(track == selectedTrack ? trackColours[static_cast<size_t>(track)].withAlpha(0.8f) : lineColour);
        g.drawVerticalLine(static_cast<int>(x), static_cast<float>(clip.getY()), static_cast<float>(clip.getBottom()));
    }

    const auto currentPattern = processor.getCurrentPattern();
    const auto patternLength = processor.getPatternLength();
    const auto activeLine = processor.getPlayingLine();

    const auto firstVisible = juce::jmax(0, (clip.getY() - headerHeight) / rowHeight);
    const auto lastVisible = juce::jmin(FrankensteinAudioProcessor::lineCount - 1, (clip.getBottom() - headerHeight) / rowHeight);

    for (int line = firstVisible; line <= lastVisible; ++line)
    {
        const auto y = headerHeight + line * rowHeight;
        const auto active = line == activeLine;
        const auto selected = line == selectedLine;
        const auto outsidePattern = line >= patternLength;

        if (active)
        {
            g.setColour(accent.withAlpha(0.13f));
            g.fillRect(0, y, getWidth(), rowHeight);
        }
        else if (line % 16 == 0)
        {
            g.setColour(panel.withAlpha(0.72f));
            g.fillRect(0, y, getWidth(), rowHeight);
        }
        else if (line % 4 == 0)
        {
            g.setColour(panel.withAlpha(0.30f));
            g.fillRect(0, y, getWidth(), rowHeight);
        }

        // A single click highlights the whole line across every track.
        if (selected && !active)
        {
            g.setColour(accent.withAlpha(0.10f));
            g.fillRect(0, y, getWidth(), rowHeight);
        }
        if (selected)
        {
            g.setColour(accent.withAlpha(0.55f));
            g.drawHorizontalLine(y, 0.0f, static_cast<float>(getWidth()));
            g.drawHorizontalLine(y + rowHeight - 1, 0.0f, static_cast<float>(getWidth()));
        }

        g.setColour(outsidePattern ? dimText.withAlpha(0.4f) : dimText);
        g.setFont(juce::Font(juce::FontOptions(10.0f, line % 16 == 0 ? juce::Font::bold : juce::Font::plain)));
        g.drawText(juce::String(line + 1).paddedLeft('0', 3), 8, y, lineNumberWidth - 12, rowHeight,
                   juce::Justification::centredLeft);
        g.setColour(lineColour.withAlpha(line % 4 == 3 ? 0.85f : 0.38f));
        g.drawHorizontalLine(y + rowHeight - 1, 0.0f, static_cast<float>(getWidth()));

        if (outsidePattern)
            continue;

        for (int track = 0; track < FrankensteinAudioProcessor::channelCount; ++track)
        {
            const auto x = static_cast<float>(lineNumberWidth) + trackWidth * static_cast<float>(track);
            const auto cell = processor.getCell(currentPattern, track, line);
            const auto hasCommand = cell.command.command != FrankensteinAudioProcessor::CmdNone;

            if (cell.note < 0 && !hasCommand)
                continue;

            const auto cellBounds = juce::Rectangle<float>(x + 4.0f, static_cast<float>(y + 3), trackWidth - 8.0f,
                                                            static_cast<float>(rowHeight - 6));
            g.setColour(trackColours[static_cast<size_t>(track)].withAlpha(hasCommand ? 0.22f : 0.14f));
            g.fillRoundedRectangle(cellBounds, 3.0f);
            g.setColour(trackColours[static_cast<size_t>(track)]);
            g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));

            const auto value = cell.note < 0
                ? juce::String("---")
                : noteName(cell.note) + " " + juce::String(cell.slice + 1).paddedLeft('0', 2)
                      + " " + hexByte(cell.velocity);
            auto textBounds = cellBounds.toNearestInt().reduced(4, 0);
            if (hasCommand)
                textBounds.setRight(textBounds.getRight() - 44);
            g.drawText(value, textBounds, juce::Justification::centredLeft, true);

            if (hasCommand)
            {
                g.setColour(commandColour);
                g.setFont(juce::Font(juce::FontOptions(9.0f, juce::Font::bold)));
                auto commandBounds = cellBounds.toNearestInt().reduced(2, 0);
                commandBounds.setLeft(commandBounds.getRight() - 42);
                g.drawText(commandText(cell.command), commandBounds,
                           juce::Justification::centredRight, true);
            }
        }
    }

    // A note being dragged: the cell it came from is dimmed, the cell it would land on is outlined.
    if (dragActive)
    {
        g.setColour(background.withAlpha(0.55f));
        g.fillRect(cellRect(dragFromLine, dragFromTrack));
        const auto target = cellRect(dragToLine, dragToTrack).toFloat();
        g.setColour(accent.withAlpha(0.25f));
        g.fillRoundedRectangle(target, 3.0f);
        g.setColour(accent);
        g.drawRoundedRectangle(target.reduced(0.5f), 3.0f, 1.5f);
    }
}

juce::Rectangle<int> TrackerGrid::cellRect(int line, int track) const
{
    const auto trackWidth = static_cast<float>(juce::jmax(1, getWidth() - lineNumberWidth))
                          / static_cast<float>(FrankensteinAudioProcessor::channelCount);
    return juce::Rectangle<float>(static_cast<float>(lineNumberWidth) + trackWidth * static_cast<float>(track) + 2.0f,
                                  static_cast<float>(headerHeight + line * rowHeight) + 3.0f,
                                  trackWidth - 4.0f, static_cast<float>(rowHeight - 6)).toNearestInt();
}

void TrackerGrid::mouseDown(const juce::MouseEvent& event)
{
    // With an effect key held, the wheel button steps to the next parameter of that effect.
    if (event.mods.isMiddleButtonDown() && heldEffectKey() != 0)
    {
        nextEffectParameter();
        return;
    }

    int line = 0;
    int track = -1;
    if (!hitTestCell(event.getPosition(), line, track))
    {
        if (event.y < headerHeight && event.x >= lineNumberWidth)
        {
            const auto trackWidth = static_cast<float>(getWidth() - lineNumberWidth)
                                  / static_cast<float>(FrankensteinAudioProcessor::channelCount);
            const auto headerTrack = static_cast<int>(static_cast<float>(event.x - lineNumberWidth) / trackWidth);
            if (headerTrack >= 0 && headerTrack < FrankensteinAudioProcessor::channelCount)
                selectTrack(headerTrack);
        }
        return;
    }

    selectedLine = line;
    if (track >= 0)
        selectTrack(track);

    // A left click on a note may turn into a drag (see mouseDrag).
    dragPending = false;
    dragActive = false;
    if (event.mods.isLeftButtonDown() && !event.mods.isPopupMenu() && track >= 0
        && processor.getCell(processor.getCurrentPattern(), track, line).note >= 0)
    {
        dragPending = true;
        dragFromLine = dragToLine = line;
        dragFromTrack = dragToTrack = track;
        beginDragAutoRepeat(40);
    }

    // Clicking a cell hands keyboard focus to the editor, which owns the shortcuts.
    if (auto* editor = findParentComponentOfClass<juce::AudioProcessorEditor>())
        editor->grabKeyboardFocus();

    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
}

void TrackerGrid::mouseDrag(const juce::MouseEvent& event)
{
    if (!dragPending && !dragActive)
        return;

    if (!dragActive)
    {
        if (event.getDistanceFromDragStart() < 5)
            return;
        dragActive = true;
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    }

    dragCopy = event.mods.isCtrlDown() || event.mods.isCommandDown();

    // Near the top or bottom edge of the window, keep scrolling so any line can be reached.
    if (auto* viewport = findParentComponentOfClass<juce::Viewport>())
        viewport->autoScroll(event.getEventRelativeTo(viewport).x, event.getEventRelativeTo(viewport).y, 24, 12);

    const auto trackWidth = static_cast<float>(juce::jmax(1, getWidth() - lineNumberWidth))
                          / static_cast<float>(FrankensteinAudioProcessor::channelCount);
    const auto position = event.getPosition();
    dragToLine = juce::jlimit(0, processor.getPatternLength() - 1,
                              position.y < headerHeight ? 0 : (position.y - headerHeight) / rowHeight);
    dragToTrack = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1,
                               static_cast<int>(std::floor(static_cast<float>(position.x - lineNumberWidth) / trackWidth)));

    if (onStatus)
        onStatus(dragCopy ? "COPY NOTE   release on a line to copy it there"
                          : "MOVE NOTE   release on a line to move it there   (hold Ctrl to copy)");
    repaint();
}

void TrackerGrid::mouseUp(const juce::MouseEvent&)
{
    const auto wasDragging = dragActive;
    dragPending = false;
    dragActive = false;
    setMouseCursor(juce::MouseCursor::NormalCursor);

    if (!wasDragging)
        return;

    if (dragToLine == dragFromLine && dragToTrack == dragFromTrack)
    {
        repaint();
        return;
    }

    const auto pattern = processor.getCurrentPattern();
    auto cell = processor.getCell(pattern, dragFromTrack, dragFromLine);
    if (cell.note < 0)
    {
        repaint();
        return;
    }

    // The slice number means "slice n of this track's sample", so keep it inside the target track.
    cell.slice = juce::jlimit(0, juce::jmax(0, processor.getSliceCount(dragToTrack) - 1), cell.slice);

    // The effect belongs to its note, so the whole cell travels with it.
    processor.beginUndoGroup();
    processor.setCell(pattern, dragToTrack, dragToLine, cell);
    if (!dragCopy)
        processor.setCell(pattern, dragFromTrack, dragFromLine, {});
    processor.endUndoGroup();

    selectedLine = dragToLine;
    selectTrack(dragToTrack);
    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
}

void TrackerGrid::mouseDoubleClick(const juce::MouseEvent& event)
{
    int line = 0;
    int track = -1;
    if (!hitTestCell(event.getPosition(), line, track) || track < 0)
        return;

    selectedLine = line;
    selectTrack(track);

    auto cell = processor.getCell(processor.getCurrentPattern(), track, line);
    if (event.mods.isRightButtonDown() || event.mods.isAltDown())
    {
        cell = {};
    }
    else if (cell.note >= 0)
    {
        cell.note = -1;
    }
    else
    {
        cell.note = inputNote;
        cell.velocity = inputVelocity;
        cell.slice = juce::jlimit(0, processor.getSliceCount(track) - 1, inputSlice);
    }

    processor.setCell(processor.getCurrentPattern(), track, line, cell);
    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
}

void TrackerGrid::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    // A plain wheel scrolls the lines (the viewport around the grid does it).
    // Shift+wheel changes the note of the cell under the mouse, Ctrl+wheel its slice,
    // Alt+wheel its velocity.
    // With an effect key (1 to 9) held, the wheel edits that effect's parameter instead.
    if (!(event.mods.isCtrlDown() || event.mods.isCommandDown() || event.mods.isShiftDown() || event.mods.isAltDown()))
    {
        if (const auto key = heldEffectKey(); key != 0)
        {
            editEffectParameter(event, wheel, effectCommandForKey(key));
            return;
        }

        resetEffectEdit();        // no key down: forget a release that was missed
        juce::Component::mouseWheelMove(event, wheel);
        return;
    }

    int line = 0;
    int track = -1;
    if (!hitTestCell(event.getPosition(), line, track) || track < 0)
        return;

    selectTrack(track);
    selectedLine = line;
    auto cell = processor.getCell(processor.getCurrentPattern(), track, line);
    const auto direction = wheel.deltaY > 0.0f ? 1 : -1;
    if (cell.note >= 0)
    {
        if (event.mods.isAltDown())
        {
            // Velocity: four steps per notch.
            cell.velocity = juce::jlimit(1, 127, cell.velocity + direction * 4);
            if (onStatus)
                onStatus("VELOCITY " + juce::String(cell.velocity) + "  (hex " + hexByte(cell.velocity) + ")");
        }
        else if (event.mods.isShiftDown())
            cell.note = juce::jlimit(0, 127, cell.note + direction);
        else
            cell.slice = (cell.slice + direction + processor.getSliceCount(track)) % processor.getSliceCount(track);
        processor.setCell(processor.getCurrentPattern(), track, line, cell);
    }
    else if (event.mods.isShiftDown())
    {
        inputNote = juce::jlimit(0, 127, inputNote + direction);
    }
    repaint();
    if (onCellSelected)
        onCellSelected(selectedLine, selectedTrack);
}

void TrackerGrid::timerCallback()
{
    // The playing line moved: only the row it left and the row it reached change.
    const auto line = processor.getPlayingLine();
    if (line == lastPaintedLine)
        return;

    for (const auto row : { lastPaintedLine, line })
        if (row >= 0 && row < FrankensteinAudioProcessor::lineCount)
            repaint(0, headerHeight + row * rowHeight, getWidth(), rowHeight);

    if (line < 0 || lastPaintedLine < 0)
        repaint();      // playback started or stopped: the whole picture may change
}

//==============================================================================
OscilloscopeView::OscilloscopeView(FrankensteinAudioProcessor& processorToUse) : processor(processorToUse)
{
    setOpaque(false);
    startTimerHz(30);
}

void OscilloscopeView::setTrack(int newTrack)
{
    track = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1, newTrack);
    repaint();
}

void OscilloscopeView::timerCallback()
{
    if (!isShowing())
        return;

    processor.copyScope(track, snapshot.data(), snapshotSize);

    // Quiet and was quiet: nothing to redraw.
    float peak = 0.0f;
    for (const auto value : snapshot)
        peak = juce::jmax(peak, std::abs(value));
    const auto silent = peak < 0.0005f;
    if (silent && wasSilent)
        return;
    wasSilent = silent;

    // The newest rising zero crossing that still leaves a whole window after it. Searching
    // back from the newest keeps the picture the most recent sound.
    start = 0;
    for (int i = snapshotSize - windowSize - 1; i > 0; --i)
        if (snapshot[static_cast<size_t>(i - 1)] <= 0.0f && snapshot[static_cast<size_t>(i)] > 0.0f)
        {
            start = i;
            break;
        }

    repaint();
}

void OscilloscopeView::paint(juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    g.setColour(background.withAlpha(0.85f));
    g.fillRoundedRectangle(area, 4.0f);
    g.setColour(lineColour);
    g.drawRoundedRectangle(area.reduced(0.5f), 4.0f, 1.0f);

    const auto inner = area.reduced(4.0f, 5.0f);
    const auto middle = inner.getCentreY();
    g.setColour(lineColour.brighter(0.2f));
    g.drawHorizontalLine(static_cast<int>(middle), inner.getX(), inner.getRight());

    g.setColour(dimText);
    g.setFont(juce::Font(juce::FontOptions(9.0f)));
    g.drawText("SCOPE  T" + juce::String(track + 1), getLocalBounds().reduced(6, 2), juce::Justification::topLeft);

    // One min-max line per pixel column, so a window of 1024 samples fits any width.
    const auto columns = juce::jmax(1, static_cast<int>(inner.getWidth()));
    const auto half = inner.getHeight() * 0.5f;
    g.setColour(trackColours[static_cast<size_t>(track)]);

    juce::Path path;
    for (int column = 0; column < columns; ++column)
    {
        const auto from = start + column * windowSize / columns;
        const auto to = juce::jmin(snapshotSize, start + (column + 1) * windowSize / columns + 1);
        float low = 1.0f, high = -1.0f;
        for (int i = from; i < to; ++i)
        {
            low = juce::jmin(low, snapshot[static_cast<size_t>(i)]);
            high = juce::jmax(high, snapshot[static_cast<size_t>(i)]);
        }
        if (low > high)
            low = high = 0.0f;

        const auto x = inner.getX() + static_cast<float>(column);
        const auto top = middle - juce::jlimit(-1.0f, 1.0f, high) * half;
        const auto bottom = middle - juce::jlimit(-1.0f, 1.0f, low) * half;
        path.startNewSubPath(x, top);
        path.lineTo(x, juce::jmax(bottom, top + 1.0f));
    }
    g.strokePath(path, juce::PathStrokeType(1.0f));
}

SampleWaveformView::SampleWaveformView(FrankensteinAudioProcessor& processorToUse) : processor(processorToUse)
{
}

void SampleWaveformView::parentHierarchyChanged()
{
    if (isShowing() && !isTimerRunning())
        startTimerHz(4);
}

void SampleWaveformView::setTrack(int trackToUse)
{
    track = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1, trackToUse);
    repaint();
}

void SampleWaveformView::refreshSampleBounds()
{
    const auto sample = processor.getSampleView(track);
    sampleFrames = sample.buffer != nullptr ? sample.buffer->getNumSamples() : 0;
    if (sampleFrames > 0)
    {
        regionStartFraction = static_cast<float>(sample.settings.startFrame) / static_cast<float>(sampleFrames);
        const auto endFrame = sample.settings.endFrame > 0 ? sample.settings.endFrame : sampleFrames;
        regionEndFraction = static_cast<float>(endFrame) / static_cast<float>(sampleFrames);
    }
    else
    {
        regionStartFraction = 0.0f;
        regionEndFraction = 1.0f;
    }
}

bool SampleWaveformView::hitTestMarker(juce::Point<int> position, int& markerIndex) const
{
    markerIndex = -1;
    if (sampleFrames <= 0 || inner.getWidth() <= 1.0f)
        return false;

    const auto settings = processor.getSampleSettings(track);
    const auto markerCount = settings.slicePointCount > 1 ? settings.slicePointCount : 2;

    auto bestDistance = 8.0f;
    for (int i = 0; i < markerCount; ++i)
    {
        const auto fraction = settings.slicePoints[static_cast<size_t>(i)];
        const auto x = inner.getX() + (regionStartFraction + fraction * (regionEndFraction - regionStartFraction)) * inner.getWidth();
        const auto distance = std::abs(static_cast<float>(position.x) - x);
        if (distance < bestDistance)
        {
            bestDistance = distance;
            markerIndex = i;
        }
    }

    return markerIndex >= 0;
}

void SampleWaveformView::applyMarkerDrag(int markerIndex, float fraction)
{
    auto settings = processor.getSampleSettings(track);
    if (sampleFrames <= 0 || settings.slicePointCount < 2)
        return;

    fraction = juce::jlimit(0.0f, 1.0f, fraction);

    if (markerIndex == 0)
    {
        const auto frame = juce::roundToInt(fraction * static_cast<float>(sampleFrames));
        const auto endFrame = settings.endFrame > 0 ? settings.endFrame : sampleFrames;
        settings.startFrame = juce::jlimit(0, juce::jmax(0, endFrame - 1), frame);
        settings.endFrame = endFrame;
    }
    else if (markerIndex == settings.slicePointCount - 1)
    {
        const auto frame = juce::roundToInt(fraction * static_cast<float>(sampleFrames));
        settings.endFrame = juce::jlimit(settings.startFrame + 1, sampleFrames, frame);
    }
    else
    {
        processor.setSlicePoint(track, markerIndex, fraction);
        repaint();
        if (onEdit)
            onEdit();
        return;
    }

    processor.setSampleSettings(track, settings);
    repaint();
    if (onEdit)
        onEdit();
}

void SampleWaveformView::mouseDown(const juce::MouseEvent& event)
{
    int marker = -1;
    if (hitTestMarker(event.getPosition(), marker))
    {
        draggingMarker = marker;
        return;
    }

    if (sampleFrames > 0 && inner.contains(event.getPosition().toFloat()))
    {
        const auto fraction = juce::jlimit(0.0f, 1.0f,
            (static_cast<float>(event.x) - inner.getX()) / juce::jmax(1.0f, inner.getWidth()));
        const auto regionFraction = juce::jlimit(0.0f, 1.0f,
            (fraction - regionStartFraction) / juce::jmax(0.0001f, regionEndFraction - regionStartFraction));

        auto nearest = -1;
        auto bestDistance = 1.0f;
        const auto settings = processor.getSampleSettings(track);
        for (int i = 0; i < settings.slicePointCount; ++i)
        {
            const auto distance = std::abs(settings.slicePoints[static_cast<size_t>(i)] - regionFraction);
            if (distance < bestDistance)
            {
                bestDistance = distance;
                nearest = i;
            }
        }
        if (nearest >= 0)
            applyMarkerDrag(nearest, regionFraction);
    }
}

void SampleWaveformView::mouseDrag(const juce::MouseEvent& event)
{
    if (draggingMarker < 0 || sampleFrames <= 0)
        return;

    const auto clamped = juce::jlimit(static_cast<int>(inner.getX()), static_cast<int>(inner.getRight()), event.x);
    const auto fraction = (static_cast<float>(clamped) - inner.getX()) / juce::jmax(1.0f, inner.getWidth());
    const auto regionFraction = juce::jlimit(0.0f, 1.0f,
        (fraction - regionStartFraction) / juce::jmax(0.0001f, regionEndFraction - regionStartFraction));
    applyMarkerDrag(draggingMarker, regionFraction);
}

void SampleWaveformView::mouseUp(const juce::MouseEvent&)
{
    draggingMarker = -1;
}

void SampleWaveformView::mouseMove(const juce::MouseEvent& event)
{
    int marker = -1;
    const auto hovering = hitTestMarker(event.getPosition(), marker);
    if (hovering != (hoverMarker >= 0) || marker != hoverMarker)
    {
        hoverMarker = hovering ? marker : -1;
        setMouseCursor(hovering ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void SampleWaveformView::mouseDoubleClick(const juce::MouseEvent&)
{
    processor.setSliceCount(track, processor.getSliceCount(track));
    repaint();
    if (onEdit)
        onEdit();
}

void SampleWaveformView::paint(juce::Graphics& g)
{
    refreshSampleBounds();

    auto bounds = getLocalBounds().toFloat();
    g.setColour(panel);
    g.fillRoundedRectangle(bounds, 6.0f);
    g.setColour(lineColour);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 6.0f, 1.0f);

    const auto sample = processor.getSampleView(track);
    if (sample.buffer == nullptr || sample.buffer->getNumSamples() <= 1)
    {
        g.setColour(dimText);
        g.setFont(juce::Font(juce::FontOptions(10.0f)));
        g.drawText("Load a WAV, AIFF, FLAC or OGG sample to edit it here", getLocalBounds().reduced(8),
                   juce::Justification::centredLeft);
        return;
    }

    inner = bounds.reduced(8.0f, 7.0f);
    const auto centerY = inner.getCentreY();
    const auto halfHeight = inner.getHeight() * 0.40f;
    const auto sampleCount = sample.buffer->getNumSamples();
    const auto width = juce::jmax(1, static_cast<int>(inner.getWidth()));
    const auto& settings = sample.settings;

    const auto regionX = inner.getX() + regionStartFraction * inner.getWidth();
    const auto regionRight = inner.getX() + regionEndFraction * inner.getWidth();
    g.setColour(background.withAlpha(0.55f));
    g.fillRect(inner.getX(), inner.getY(), juce::jmax(0.0f, regionX - inner.getX()), inner.getHeight());
    g.fillRect(regionRight, inner.getY(), juce::jmax(0.0f, inner.getRight() - regionRight), inner.getHeight());

    // The slice being sounded right now, lit behind the waveform. Its span comes
    // from the marker list, so hand-dragged slices highlight correctly.
    const auto playingSlice = sample.playingSlice;
    if (playingSlice >= 0 && playingSlice + 1 < settings.slicePointCount)
    {
        const auto startFraction = settings.slicePoints[static_cast<size_t>(playingSlice)];
        const auto endFraction = settings.slicePoints[static_cast<size_t>(playingSlice + 1)];
        const auto sliceX = regionX + startFraction * (regionRight - regionX);
        const auto sliceRight = regionX + endFraction * (regionRight - regionX);
        g.setColour(trackColours[static_cast<size_t>(track)].withAlpha(0.28f));
        g.fillRect(juce::Rectangle<float>(sliceX, inner.getY(),
                                          juce::jmax(1.0f, sliceRight - sliceX), inner.getHeight()));
    }

    g.setColour(lineColour.withAlpha(0.75f));
    g.drawHorizontalLine(static_cast<int>(centerY), inner.getX(), inner.getRight());
    g.setColour(trackColours[static_cast<size_t>(track)]);
    for (int x = 0; x < width; ++x)
    {
        const auto start = x * sampleCount / width;
        const auto end = juce::jmax(start + 1, (x + 1) * sampleCount / width);
        auto minimum = 1.0f;
        auto maximum = -1.0f;
        for (auto index = start; index < juce::jmin(sampleCount, end); ++index)
        {
            const auto value = sample.buffer->getSample(0, index);
            minimum = juce::jmin(minimum, value);
            maximum = juce::jmax(maximum, value);
        }
        const auto px = inner.getX() + static_cast<float>(x);
        g.drawLine(px, centerY - maximum * halfHeight, px, centerY - minimum * halfHeight, 1.0f);
    }

    if (settings.fadeInFrames > 0.0f || settings.fadeOutFrames > 0.0f)
    {
        const auto framesPerPixel = static_cast<float>(sampleCount) / juce::jmax(1.0f, inner.getWidth());
        g.setColour(warnColour.withAlpha(0.8f));
        if (settings.fadeInFrames > 0.0f)
        {
            juce::Path fadeIn;
            fadeIn.startNewSubPath(regionX, inner.getBottom());
            fadeIn.lineTo(regionX + settings.fadeInFrames / framesPerPixel, inner.getY());
            g.strokePath(fadeIn, juce::PathStrokeType(1.2f));
        }
        if (settings.fadeOutFrames > 0.0f)
        {
            juce::Path fadeOut;
            fadeOut.startNewSubPath(regionRight - settings.fadeOutFrames / framesPerPixel, inner.getY());
            fadeOut.lineTo(regionRight, inner.getBottom());
            g.strokePath(fadeOut, juce::PathStrokeType(1.2f));
        }
    }

    for (int i = 0; i < settings.slicePointCount; ++i)
    {
        const auto fraction = settings.slicePoints[static_cast<size_t>(i)];
        const auto x = inner.getX() + (regionStartFraction + fraction * (regionEndFraction - regionStartFraction)) * inner.getWidth();
        const auto isTrimHandle = i == 0 || i == settings.slicePointCount - 1;
        const auto isHovered = i == hoverMarker || i == draggingMarker;

        g.setColour(isTrimHandle ? warnColour : accent.withAlpha(0.7f));
        g.drawVerticalLine(static_cast<int>(x), inner.getY(), inner.getBottom());

        if (isTrimHandle || isHovered)
        {
            g.setColour(isTrimHandle ? warnColour : accent);
            g.fillRect(x - 1.5f, inner.getY() - 4.0f, 3.0f, 8.0f);
            g.fillRect(x - 1.5f, inner.getBottom() - 4.0f, 3.0f, 8.0f);
        }
    }

    const auto regionFrames = juce::jmax(0, (settings.endFrame > 0 ? settings.endFrame : sampleCount) - settings.startFrame);
    g.setColour(dimText);
    g.setFont(juce::Font(juce::FontOptions(9.0f)));
    g.drawText("TRIM", static_cast<int>(regionX + 3.0f), static_cast<int>(inner.getY()) + 1, 40, 12,
               juce::Justification::centredLeft);
    g.drawText(formatSeconds(regionFrames, sample.sampleRate), getLocalBounds().reduced(8),
               juce::Justification::bottomRight);
}

void SampleWaveformView::timerCallback()
{
    if (draggingMarker >= 0 || !isShowing())
        return;

    // Repaint while a slice is sounding so the highlight follows the playhead.
    const auto sample = processor.getSampleView(track);
    const auto frames = sample.buffer != nullptr ? sample.buffer->getNumSamples() : 0;
    if (frames != sampleFrames)
    {
        repaint();
        return;
    }
    if (frames > 0)
    {
        const auto endFrame = sample.settings.endFrame > 0 ? sample.settings.endFrame : frames;
        const auto startFraction = static_cast<float>(sample.settings.startFrame) / static_cast<float>(frames);
        const auto endFraction = static_cast<float>(endFrame) / static_cast<float>(frames);
        if (startFraction != regionStartFraction || endFraction != regionEndFraction
            || sample.playingSlice != playingSliceShown)
        {
            playingSliceShown = sample.playingSlice;
            repaint();
        }
    }
}

//==============================================================================
FrankensteinAudioProcessorEditor::FrankensteinAudioProcessorEditor(FrankensteinAudioProcessor& processorToUse)
    : AudioProcessorEditor(&processorToUse), processor(processorToUse), grid(processorToUse), waveform(processorToUse), scope(processorToUse), lineLcd(processorToUse), fxPanel(processorToUse)
{
    // Every control is built from the original palette, then the saved theme is
    // applied at the end. That way a theme is always worked out from the base
    // colours and never from a colour that was already tinted.
    if (liveEditors().empty())
        loadSavedColourTheme();
    const auto wantedTheme = currentColourTheme;
    applyColourTheme(baseColourTheme);

    setSize(1280, 900);
    setResizable(true, true);
    setResizeLimits(1100, 760, 1900, 1300);

    minimiseButton.setButtonText(juce::String::fromUTF8("\xe2\x80\x93"));        // en dash
    minimiseButton.setTooltip("Minimise: shrink the window to the transport strip. Click again to restore");
    minimiseButton.setColour(juce::TextButton::buttonColourId, panelRaised);
    minimiseButton.setColour(juce::TextButton::textColourOffId, textColour);
    minimiseButton.onClick = [this] { toggleMinimised(); };
    addAndMakeVisible(minimiseButton);
    addAndMakeVisible(scope);

    pinButton.setButtonText("ON TOP");
    pinButton.setClickingTogglesState(true);
    pinButton.setToggleState(processor.alwaysOnTop.load(), juce::dontSendNotification);
    pinButton.setTooltip("Keep the plugin window above other windows (Windows)");
    pinButton.setColour(juce::TextButton::buttonColourId, panelRaised);
    pinButton.setColour(juce::TextButton::buttonOnColourId, accent.darker(0.5f));
    pinButton.setColour(juce::TextButton::textColourOffId, dimText);
    pinButton.setColour(juce::TextButton::textColourOnId, textColour);
    pinButton.onClick = [this]
    {
        processor.alwaysOnTop.store(pinButton.getToggleState());
        applyAlwaysOnTop();
    };
    addAndMakeVisible(pinButton);

    // The EQ and multiband compressor of the selected track open in a panel over the lower part of the window.
    fxButton.setClickingTogglesState(true);
    fxButton.setTooltip("Open the EQ and multiband compressor of the selected track. Every track has its own");
    fxButton.setColour(juce::TextButton::buttonColourId, panelRaised);
    fxButton.setColour(juce::TextButton::buttonOnColourId, accent.darker(0.45f));
    fxButton.setColour(juce::TextButton::textColourOffId, textColour);
    fxButton.setColour(juce::TextButton::textColourOnId, textColour);
    fxButton.onClick = [this] { showFxPanel(fxButton.getToggleState()); };
    addAndMakeVisible(fxButton);

    fxPanel.onClose = [this] { showFxPanel(false); };
    fxPanel.onTrackChanged = [this](int track)
    {
        if (selectedTrackBox.getSelectedId() - 1 != track)
            selectedTrackBox.setSelectedId(track + 1, juce::sendNotification);
    };
    addChildComponent(fxPanel);

    for (size_t i = 0; i < colourThemes.size(); ++i)
        themeBox.addItem(colourThemes[i].name, static_cast<int>(i) + 1);
    styleCombo(themeBox);
    themeBox.setTooltip("Colour theme");
    themeBox.setSelectedId(baseColourTheme + 1, juce::dontSendNotification);
    themeBox.onChange = [this]
    {
        applyColourTheme(themeBox.getSelectedId() - 1);
        saveColourTheme();

        // Not inside the combo box's own callback: its colours are about to change, which
        // makes it rebuild itself. Do it once the callback has returned.
        juce::MessageManager::callAsync([]
        {
            for (auto* editor : liveEditors())
                editor->remapColours();
        });
    };
    addAndMakeVisible(themeBox);

    brandLabel.setText("FKStracker", juce::dontSendNotification);
    brandLabel.setFont(juce::Font(juce::FontOptions(22.0f, juce::Font::bold)));
    brandLabel.setColour(juce::Label::textColourId, textColour);
    addAndMakeVisible(brandLabel);
    subtitleLabel.setText("Minimodule", juce::dontSendNotification);
    subtitleLabel.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
    subtitleLabel.setColour(juce::Label::textColourId, dimText);
    subtitleLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(subtitleLabel);

    auto setupLabel = [this](juce::Label& label, const juce::String& value)
    {
        label.setText(value, juce::dontSendNotification);
        label.setFont(juce::Font(juce::FontOptions(9.0f, juce::Font::bold)));
        label.setColour(juce::Label::textColourId, dimText);
        addAndMakeVisible(label);
    };

    setupLabel(patternLabel, "PATTERN");
    setupLabel(clipLabel, "CLIP LAUNCHER");
    setupLabel(clipModeLabel, "CLIP CHANGE");
    setupLabel(lengthLabel, "LINES");
    setupLabel(effectLabel, "COMMAND");
    setupLabel(commandValueXLabel, "VALUE X");
    setupLabel(commandValueYLabel, "VALUE Y");
    setupLabel(selectedCellLabel, "LINE 001  /  TRACK 01");
    setupLabel(trackLabel, "SAMPLE TRACK");
    setupLabel(sliceLabel, "SLICE COUNT");
    setupLabel(noteLabel, "NOTE INPUT");
    setupLabel(velocityLabel, "VELOCITY");
    setupLabel(tempoLabel, "TEMPO");
    setupLabel(masterLabel, "MASTER");
    setupLabel(sampleNameLabel, "No sample loaded");
    setupLabel(editSectionLabel, "SAMPLE EDIT  —  DRAG ORANGE HANDLES TO TRIM, GREEN LINES TO SLICE");
    setupLabel(trimStartLabel, "TRIM IN");
    setupLabel(trimEndLabel, "TRIM OUT");
    setupLabel(fadeInLabel, "FADE IN");
    setupLabel(fadeOutLabel, "FADE OUT");
    setupLabel(gainLabel, "GAIN");
    setupLabel(tuneLabel, "TUNE");

    // Time: how the sample is played against the tempo.
    setupLabel(timeModeLabel, "TIME");
    timeModeBox.addItem("Original speed (pitch moves tempo)", 1);
    timeModeBox.addItem("Keep tempo (pitch only)", 2);
    timeModeBox.addItem("Fit to lines (follows tempo)", 3);
    styleCombo(timeModeBox);
    timeModeBox.setSelectedId(1, juce::dontSendNotification);
    timeModeBox.setTooltip("Original speed: pitching a sample changes its tempo, like a record.\n"
                           "Keep tempo: pitch changes, the speed does not.\n"
                           "Fit to lines: the whole sample is stretched to last a set number of lines, at any pitch.");
    addAndMakeVisible(timeModeBox);

    setupLabel(fitLinesLabel, "");
    fitLinesSlider.setRange(0.0, 256.0, 1.0);
    fitLinesSlider.setValue(0.0, juce::dontSendNotification);
    styleSlider(fitLinesSlider);
    fitLinesSlider.setTooltip("Fit to lines: how many lines the sample lasts. 0 = the whole pattern");
    addAndMakeVisible(fitLinesSlider);

    setupLabel(sampleBpmLabel, "");
    sampleBpmSlider.setRange(0.0, 300.0, 0.1);
    sampleBpmSlider.setValue(0.0, juce::dontSendNotification);
    styleSlider(sampleBpmSlider);
    sampleBpmSlider.setTooltip("Keep tempo: the tempo the sample was made at. With it set, the sample follows the project tempo. 0 = off");
    addAndMakeVisible(sampleBpmSlider);

    fitAutoButton.setButtonText("AUTO");
    fitAutoButton.setTooltip("Work out the number of lines (or the sample BPM) that matches the sample's length at the project tempo");
    fitAutoButton.setColour(juce::TextButton::buttonColourId, panelRaised);
    fitAutoButton.setColour(juce::TextButton::textColourOffId, textColour);
    addAndMakeVisible(fitAutoButton);
    setupLabel(hotkeyLabel, "KEYS   quick effects: 1 or X extend, 2 vibrato, 3 arp, 4 roll, 5 delay, 6 cut, 7 stretch, 8 retrigger, 9 reverse, U slide up, N slide down, T tremolo, A volume slide, P pan, O offset, W window, L level (hold the key + wheel over a cell, wheel button = next value)   Enter write   Drag a note to move it (Ctrl: copy)   Ctrl+Z undo (15 steps)   Ctrl+Y redo   Del delete note   Ctrl+C / Ctrl+V copy / paste   Wheel scroll   Ctrl+Wheel slice");
    defaultFooter = "CLICK: highlight line    DOUBLE CLICK: write / clear note    WHEEL: scroll    SHIFT + WHEEL: transpose    CTRL + WHEEL: slice    ALT + WHEEL: velocity    "
                    "HOLD 1-9 + WHEEL: edit effect    + WHEEL BUTTON: next parameter    RIGHT CLICK: clear cell";
    setupLabel(footerLabel, defaultFooter);
    grid.onStatus = [this](const juce::String& text) { showFooterMessage(text); };

    runButton.setClickingTogglesState(true);
    runButton.setColour(juce::TextButton::buttonColourId, panelRaised);
    runButton.setColour(juce::TextButton::buttonOnColourId, accent.darker(0.55f));
    runButton.setColour(juce::TextButton::textColourOffId, textColour);
    runButton.setColour(juce::TextButton::textColourOnId, accent);
    addAndMakeVisible(runButton);

    hostSyncButton.setColour(juce::ToggleButton::textColourId, textColour);
    hostSyncButton.setColour(juce::ToggleButton::tickColourId, accent);
    addAndMakeVisible(hostSyncButton);

    patternBox.addItemList(makePatternNames(), 1);
    lengthBox.addItemList(makeLengthNames(), 1);
    styleCombo(patternBox);
    styleCombo(clipModeBox);
    clipModeBox.addItem("Free: any time", 1);
    clipModeBox.addItem("Quantized: at clip end", 2);
    clipModeBox.setTooltip("Free: a clip change happens at once. Quantized: it waits until the clip that is playing has finished");
    addAndMakeVisible(clipModeBox);
    styleCombo(lengthBox);
    addAndMakeVisible(patternBox);
    addAndMakeVisible(lengthBox);

    for (int pattern = 0; pattern < FrankensteinAudioProcessor::patternCount; ++pattern)
    {
        auto& clip = clipButtons[static_cast<size_t>(pattern)];
        clip.setButtonText(juce::String(pattern + 1).paddedLeft('0', 2));
        clip.setTooltip("Launch Clip " + juce::String(pattern + 1) + " / Pattern " + juce::String(pattern + 1));
        clip.setClickingTogglesState(true);
        clip.setColour(juce::TextButton::buttonColourId, panelRaised);
        clip.setColour(juce::TextButton::buttonOnColourId, accent.darker(0.55f));
        clip.setColour(juce::TextButton::textColourOffId, textColour);
        clip.setColour(juce::TextButton::textColourOnId, accent);
        addAndMakeVisible(clip);
        clip.onClick = [this, pattern] { patternBox.setSelectedId(pattern + 1, juce::sendNotification); };
    }

    for (int track = 0; track < FrankensteinAudioProcessor::channelCount; ++track)
    {
        const auto index = static_cast<size_t>(track);
        const auto trackName = "TRACK " + juce::String(track + 1).paddedLeft('0', 2);
        trackLabels[index].setText(trackName, juce::dontSendNotification);
        trackLabels[index].setFont(juce::Font(juce::FontOptions(9.0f, juce::Font::bold)));
        trackLabels[index].setColour(juce::Label::textColourId, trackColours[index]);
        addAndMakeVisible(trackLabels[index]);

        trackGains[index].setRange(0.0, 1.0, 0.001);
        styleSlider(trackGains[index]);
        addAndMakeVisible(trackGains[index]);

        trackMutes[index].setButtonText("M");
        trackMutes[index].setTooltip("Mute this sample track");
        trackMutes[index].setColour(juce::ToggleButton::textColourId, dimText);
        trackMutes[index].setColour(juce::ToggleButton::tickColourId, accent);
        addAndMakeVisible(trackMutes[index]);

        trackSolos[index].setButtonText("S");
        trackSolos[index].setTooltip("Solo this sample track: only soloed tracks are heard");
        trackSolos[index].setColour(juce::ToggleButton::textColourId, dimText);
        trackSolos[index].setColour(juce::ToggleButton::tickColourId, juce::Colour(0xffe8c547));
        addAndMakeVisible(trackSolos[index]);
        trackSoloAttachments[index] = std::make_unique<ButtonAttachment>(processor.parameters, parameterId("solo", track), trackSolos[index]);

        trackGainAttachments[index] = std::make_unique<SliderAttachment>(processor.parameters, parameterId("volume", track), trackGains[index]);
        trackMuteAttachments[index] = std::make_unique<ButtonAttachment>(processor.parameters, parameterId("mute", track), trackMutes[index]);
    }

    for (int track = 0; track < FrankensteinAudioProcessor::channelCount; ++track)
        selectedTrackBox.addItem("Track " + juce::String(track + 1).paddedLeft('0', 2), track + 1);
    styleCombo(selectedTrackBox);
    selectedTrackBox.setSelectedId(1, juce::dontSendNotification);
    addAndMakeVisible(selectedTrackBox);

    for (const auto slices : { 1, 2, 4, 8, 16, 32 })
        sliceBox.addItem(juce::String(slices) + " slices", slices);
    styleCombo(sliceBox);
    sliceBox.setSelectedId(processor.getSliceCount(0), juce::dontSendNotification);
    addAndMakeVisible(sliceBox);

    for (int note = 0; note < 128; ++note)
        noteInputBox.addItem(juce::MidiMessage::getMidiNoteName(note, true, true, 3), note + 1);
    noteInputBox.setSelectedId(61, juce::dontSendNotification);
    styleCombo(noteInputBox);
    addAndMakeVisible(noteInputBox);

    // One command column: the command, then its two hex values.
    commandBox.addItemList(makeCommandNames(), 1);
    styleCombo(commandBox);
    commandBox.setSelectedId(1, juce::dontSendNotification);
    commandBox.setTooltip("The command written to the highlighted line");
    addAndMakeVisible(commandBox);

    commandValueX.setRange(0.0, 15.0, 1.0);
    commandValueX.setValue(0.0, juce::dontSendNotification);
    styleSlider(commandValueX);
    addAndMakeVisible(commandValueX);

    commandValueY.setRange(0.0, 15.0, 1.0);
    commandValueY.setValue(0.0, juce::dontSendNotification);
    styleSlider(commandValueY);
    addAndMakeVisible(commandValueY);

    for (size_t i = 0; i < commandExtra.size(); ++i)
    {
        commandExtra[i].setRange(0.0, 100.0, 1.0);
        commandExtra[i].setValue(0.0, juce::dontSendNotification);
        styleSlider(commandExtra[i]);
        addChildComponent(commandExtra[i]);
        setupLabel(commandExtraLabel[i], "");
        addChildComponent(commandExtraLabel[i]);
    }

    velocitySlider.setRange(1.0, 127.0, 1.0);
    velocitySlider.setValue(100.0, juce::dontSendNotification);
    styleSlider(velocitySlider);
    addAndMakeVisible(velocitySlider);

    tempoSlider.setRange(40.0, 240.0, 0.1);
    tempoSlider.setValue(120.0, juce::dontSendNotification);
    styleSlider(tempoSlider, " BPM");
    addAndMakeVisible(tempoSlider);

    masterSlider.setRange(0.0, 1.0, 0.001);
    masterSlider.setValue(0.8, juce::dontSendNotification);
    styleSlider(masterSlider);
    addAndMakeVisible(masterSlider);

    for (auto* slider : { &trimStartSlider, &trimEndSlider, &fadeInSlider, &fadeOutSlider })
    {
        slider->setRange(0.0, 1.0, 0.0001);
        styleSlider(*slider);
        addAndMakeVisible(*slider);
    }
    gainSlider.setRange(0.0, 4.0, 0.01);
    gainSlider.setValue(1.0, juce::dontSendNotification);
    styleSlider(gainSlider, " x");
    addAndMakeVisible(gainSlider);

    tuneSemiSlider.setRange(-24.0, 24.0, 1.0);
    tuneSemiSlider.setValue(0.0, juce::dontSendNotification);
    styleSlider(tuneSemiSlider);
    addAndMakeVisible(tuneSemiSlider);

    tuneCentsSlider.setRange(-100.0, 100.0, 1.0);
    tuneCentsSlider.setValue(0.0, juce::dontSendNotification);
    styleSlider(tuneCentsSlider);
    addAndMakeVisible(tuneCentsSlider);

    for (auto* button : { &normalizeButton, &reverseSampleButton, &clearTrimButton })
    {
        button->setColour(juce::TextButton::buttonColourId, panelRaised);
        button->setColour(juce::TextButton::textColourOffId, textColour);
        addAndMakeVisible(*button);
    }
    normalizeButton.setTooltip("Scale the sample so its loudest peak sits at full scale");
    reverseSampleButton.setTooltip("Flip the whole sample end to end");
    clearTrimButton.setTooltip("Reset trim and fades back to the whole file");

    loopButton.setColour(juce::ToggleButton::textColourId, textColour);
    loopButton.setColour(juce::ToggleButton::tickColourId, accent);
    loopButton.setTooltip("When off, a slice plays once and stops instead of sustaining");
    addAndMakeVisible(loopButton);

    for (auto* button : { &loadSampleButton, &clearSampleButton, &chopButton, &clearButton, &writeCommandButton, &updateCommandButton, &libraryFolderButton, &libraryRefreshButton, &saveChopsButton, &patternFolderButton, &savePatternButton, &loadPatternButton })
    {
        button->setColour(juce::TextButton::buttonColourId, panelRaised);
        button->setColour(juce::TextButton::textColourOffId, textColour);
        addAndMakeVisible(*button);
    }
    chopButton.setTooltip("Redistribute the slice markers evenly across the trimmed region");
    updateCommandButton.setTooltip("Overwrite the highlighted line with the chosen command and its values");
    writeCommandButton.setTooltip("Add the chosen command to the highlighted line, or clear it if it is already there");
    libraryFolderButton.setTooltip("Choose the folder the sample library reads from");
    libraryRefreshButton.setTooltip("Rescan the library folder");
    saveChopsButton.setTooltip("Write the sample and one file per slice into the library folder");
    patternFolderButton.setTooltip("Choose the folder pattern files are saved into and loaded from");
    savePatternButton.setTooltip("Write the current pattern to a file, so it survives closing the project");
    loadPatternButton.setTooltip("Read a pattern file back into the plugin");

    // The library panel: a folder button, a rescan, and the file list. It sits
    // beside the waveform, which is why the waveform is a fixed width below.
    setupLabel(libraryLabel, "SAMPLE LIBRARY");
    libraryList.setColour(juce::ListBox::backgroundColourId, panel);
    libraryList.setColour(juce::ListBox::outlineColourId, lineColour);
    libraryList.setOutlineThickness(1);
    libraryList.setRowHeight(16);
    addAndMakeVisible(libraryList);

    // Pattern copy: choose a source and a target, then copy the whole pattern.
    setupLabel(copyLabel, "COPY PATTERN");
    for (int pattern = 0; pattern < FrankensteinAudioProcessor::patternCount; ++pattern)
    {
        copyFromBox.addItem(juce::String(pattern + 1).paddedLeft('0', 2), pattern + 1);
        copyToBox.addItem(juce::String(pattern + 1).paddedLeft('0', 2), pattern + 1);
    }
    styleCombo(copyFromBox);
    styleCombo(copyToBox);
    copyFromBox.setSelectedId(1, juce::dontSendNotification);
    copyToBox.setSelectedId(2, juce::dontSendNotification);
    copyFromBox.setTooltip("Pattern to copy from");
    copyToBox.setTooltip("Pattern to copy into - replaced entirely");
    addAndMakeVisible(copyFromBox);
    addAndMakeVisible(copyToBox);

    copyPatternButton.setColour(juce::TextButton::buttonColourId, panelRaised);
    copyPatternButton.setColour(juce::TextButton::textColourOffId, textColour);
    copyPatternButton.setTooltip("Replace the target pattern with a copy of the source");
    addAndMakeVisible(copyPatternButton);

    for (auto* button : { &undoButton, &redoButton })
    {
        button->setColour(juce::TextButton::buttonColourId, panelRaised);
        button->setColour(juce::TextButton::textColourOffId, textColour);
        addAndMakeVisible(*button);
    }
    undoButton.setTooltip("Undo the last pattern edit (Ctrl+Z), up to 15 steps");
    redoButton.setTooltip("Redo (Ctrl+Y)");
    undoButton.onClick = [this] { performUndo(false); };
    redoButton.onClick = [this] { performUndo(true); };

    addAndMakeVisible(lineLcd);
    addAndMakeVisible(clipModeLabel);
    startTimerHz(10);

    trackerViewport.setViewedComponent(&grid, false);
    trackerViewport.setScrollBarsShown(true, false);
    trackerViewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
    trackerViewport.setSingleStepSizes(24, 48);       // one wheel notch = two lines
    addAndMakeVisible(trackerViewport);
    addAndMakeVisible(waveform);

    patternAttachment = std::make_unique<ComboAttachment>(processor.parameters, "pattern", patternBox);
    clipModeAttachment = std::make_unique<ComboAttachment>(processor.parameters, "clipMode", clipModeBox);
    lengthAttachment = std::make_unique<ComboAttachment>(processor.parameters, "length", lengthBox);
    runAttachment = std::make_unique<ButtonAttachment>(processor.parameters, "run", runButton);
    syncAttachment = std::make_unique<ButtonAttachment>(processor.parameters, "hostSync", hostSyncButton);
    tempoAttachment = std::make_unique<SliderAttachment>(processor.parameters, "tempo", tempoSlider);
    masterAttachment = std::make_unique<SliderAttachment>(processor.parameters, "master", masterSlider);

    setWantsKeyboardFocus(true);

    const auto updateNoteInput = [this]
    {
        grid.setNoteInput(noteInputBox.getSelectedId() - 1, static_cast<int>(velocitySlider.getValue()), sliceBox.getSelectedId() - 1);
    };
    noteInputBox.onChange = updateNoteInput;
    velocitySlider.onValueChange = updateNoteInput;

    const auto updateCommandInput = [this]
    {
        const auto command = static_cast<FrankensteinAudioProcessor::Command>(commandBox.getSelectedId() - 1);

        // Each command uses its two values differently, so the panel names them
        // for the command that is selected rather than always saying X and Y.
        juce::String labelX = "VALUE X";
        juce::String labelY = "VALUE Y";
        switch (command)
        {
            case FrankensteinAudioProcessor::CmdExtend:      labelX = "SLICES HI";   labelY = "SLICES LO";   break;
            case FrankensteinAudioProcessor::CmdVibrato:     labelX = "SPEED";       labelY = "DEPTH";       break;
            case FrankensteinAudioProcessor::CmdArpeggio:    labelX = "+ SEMITONES"; labelY = "+ SEMITONES"; break;
            case FrankensteinAudioProcessor::CmdRoll:        labelX = "REPEATS/ROW"; labelY = "ROWS";        break;
            case FrankensteinAudioProcessor::CmdDelay:       labelX = "TICKS (0-5)"; labelY = "(unused)";    break;
            case FrankensteinAudioProcessor::CmdCut:         labelX = "TICKS (0-5)"; labelY = "(unused)";    break;
            case FrankensteinAudioProcessor::CmdSlideUp:     labelX = "SPEED HI";    labelY = "SPEED LO";    break;
            case FrankensteinAudioProcessor::CmdSlideDown:   labelX = "SPEED HI";    labelY = "SPEED LO";    break;
            case FrankensteinAudioProcessor::CmdTremolo:     labelX = "SPEED";       labelY = "DEPTH";       break;
            case FrankensteinAudioProcessor::CmdVolumeSlide: labelX = "UP";          labelY = "DOWN";        break;
            case FrankensteinAudioProcessor::CmdPan:         labelX = "PAN HI"; labelY = "PAN LO";   break;
            case FrankensteinAudioProcessor::CmdSampleOffset:labelX = "OFFSET HI";   labelY = "OFFSET LO";   break;
            case FrankensteinAudioProcessor::CmdRetrigger:   labelX = "EVERY TICKS"; labelY = "FADE/HIT";  break;
            case FrankensteinAudioProcessor::CmdReverse:     labelX = "0/0 = FWD";   labelY = "ELSE = BACK"; break;
            case FrankensteinAudioProcessor::CmdStretch:     labelX = "AMOUNT HI"; labelY = "AMOUNT LO"; break;
            case FrankensteinAudioProcessor::CmdStretchWindow: labelX = "SIZE 0-4"; labelY = "(unused)"; break;
            case FrankensteinAudioProcessor::CmdLevel:       labelX = "LEVEL HI";    labelY = "LEVEL LO";    break;
            default: break;
        }
        // Extend: say how many slices the two values come to.
        if (command == FrankensteinAudioProcessor::CmdExtend)
        {
            const auto count = FrankensteinAudioProcessor::extendSliceCountFromValue((static_cast<int>(commandValueX.getValue()) << 4)
                                                                                    | static_cast<int>(commandValueY.getValue()));
            labelX = count == 0 ? juce::String("EXTEND OFF") : "EXTEND " + juce::String(count) + " SLICES";
            labelY = "(08 = 8, 10 = 16, 20 = 32)";
        }

        // The stretch amount is a number, so say what it comes to.
        if (command == FrankensteinAudioProcessor::CmdStretch)
        {
            const auto amount = (static_cast<int>(commandValueX.getValue()) << 4) | static_cast<int>(commandValueY.getValue());
            labelX = amount == 0 ? juce::String("STRETCH OFF")
                   : amount >= 255 ? juce::String("STRETCH FREEZE")
                                   : "STRETCH " + juce::String(std::pow(2.0, amount / 20.0), amount < 40 ? 2 : 1) + "x";
            labelY = "(coarse x, fine y)";
        }

        commandValueXLabel.setText(labelX, juce::dontSendNotification);
        commandValueYLabel.setText(labelY, juce::dontSendNotification);

        if (configuredExtraCommand != static_cast<int>(command))
            configureExtraControls(static_cast<int>(command), true);
        updateExtraLabels();

        commitCommand();
    };
    commandBox.onChange = updateCommandInput;
    commandValueX.onValueChange = updateCommandInput;
    commandValueY.onValueChange = updateCommandInput;
    // Double-clicking a slider puts it back to its starting value. (Sliders tied to
    // a plugin parameter, like the track volumes, tempo and master, already return
    // to that parameter's default.)
    commandValueX.setDoubleClickReturnValue(true, 0.0);
    commandValueY.setDoubleClickReturnValue(true, 0.0);
    velocitySlider.setDoubleClickReturnValue(true, 100.0);
    gainSlider.setDoubleClickReturnValue(true, 1.0);
    tuneSemiSlider.setDoubleClickReturnValue(true, 0.0);
    tuneCentsSlider.setDoubleClickReturnValue(true, 0.0);
    trimStartSlider.setDoubleClickReturnValue(true, 0.0);
    trimEndSlider.setDoubleClickReturnValue(true, 1.0);
    fadeInSlider.setDoubleClickReturnValue(true, 0.0);
    fadeOutSlider.setDoubleClickReturnValue(true, 0.0);
    fitLinesSlider.setDoubleClickReturnValue(true, 0.0);
    sampleBpmSlider.setDoubleClickReturnValue(true, 0.0);

    for (auto& extra : commandExtra)
        extra.onValueChange = updateCommandInput;
    configureExtraControls(commandBox.getSelectedId() - 1, true);

    trimStartSlider.onValueChange = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        const auto sample = processor.getSampleView(track);
        if (sample.buffer == nullptr)
            return;
        auto settings = sample.settings;
        const auto frames = sample.buffer->getNumSamples();
        const auto endFrame = settings.endFrame > 0 ? settings.endFrame : frames;
        settings.endFrame = endFrame;
        settings.startFrame = juce::jlimit(0, juce::jmax(0, endFrame - 1),
                                          juce::roundToInt(trimStartSlider.getValue() * static_cast<double>(frames)));
        processor.setSampleSettings(track, settings);
        commitSampleSettings();
    };
    trimEndSlider.onValueChange = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        const auto sample = processor.getSampleView(track);
        if (sample.buffer == nullptr)
            return;
        auto settings = sample.settings;
        const auto frames = sample.buffer->getNumSamples();
        settings.endFrame = juce::jlimit(settings.startFrame + 1, frames,
                                        juce::roundToInt(trimEndSlider.getValue() * static_cast<double>(frames)));
        processor.setSampleSettings(track, settings);
        commitSampleSettings();
    };
    fadeInSlider.onValueChange = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        auto settings = processor.getSampleSettings(track);
        const auto region = static_cast<float>(juce::jmax(1, settings.endFrame - settings.startFrame));
        settings.fadeInFrames = static_cast<float>(fadeInSlider.getValue()) * region;
        processor.setSampleSettings(track, settings);
        commitSampleSettings();
    };
    fadeOutSlider.onValueChange = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        auto settings = processor.getSampleSettings(track);
        const auto region = static_cast<float>(juce::jmax(1, settings.endFrame - settings.startFrame));
        settings.fadeOutFrames = static_cast<float>(fadeOutSlider.getValue()) * region;
        processor.setSampleSettings(track, settings);
        commitSampleSettings();
    };
    gainSlider.onValueChange = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        auto settings = processor.getSampleSettings(track);
        settings.gain = static_cast<float>(gainSlider.getValue());
        processor.setSampleSettings(track, settings);
        commitSampleSettings();
    };
    tuneSemiSlider.onValueChange = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        auto settings = processor.getSampleSettings(track);
        settings.tuneSemitones = static_cast<int>(tuneSemiSlider.getValue());
        processor.setSampleSettings(track, settings);
        commitSampleSettings();
    };
    tuneCentsSlider.onValueChange = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        auto settings = processor.getSampleSettings(track);
        settings.tuneCents = static_cast<int>(tuneCentsSlider.getValue());
        processor.setSampleSettings(track, settings);
        commitSampleSettings();
    };
    const auto commitTime = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        auto settings = processor.getSampleSettings(track);
        settings.timeMode = timeModeBox.getSelectedId() - 1;
        settings.fitLines = static_cast<int>(fitLinesSlider.getValue());
        settings.sampleBpm = static_cast<float>(sampleBpmSlider.getValue());
        processor.setSampleSettings(track, settings);
        updateTimeControls();
        commitSampleSettings();
    };
    timeModeBox.onChange = commitTime;
    fitLinesSlider.onValueChange = commitTime;
    sampleBpmSlider.onValueChange = commitTime;

    fitAutoButton.onClick = [this]
    {
        const auto track = selectedTrackBox.getSelectedId() - 1;
        auto settings = processor.getSampleSettings(track);
        const auto sample = processor.getSampleView(track);
        if (sample.buffer == nullptr || sample.sampleRate <= 0.0)
            return;

        const auto endFrame = settings.endFrame > 0 ? settings.endFrame : sample.buffer->getNumSamples();
        const auto seconds = static_cast<double>(juce::jmax(1, endFrame - settings.startFrame)) / sample.sampleRate;

        // Frames per line at the project tempo; before the first block has run, assume 120 bpm.
        const auto framesPerLine = processor.getFramesPerLine() > 0.0 ? processor.getFramesPerLine()
                                                                       : processor.getSampleRate() * 60.0 / (120.0 * 4.0);
        const auto secondsPerLine = framesPerLine / juce::jmax(1.0, processor.getSampleRate());

        // A loop is whole beats long, so round to a multiple of 4 lines; a hit shorter
        // than that rounds to the nearest line.
        auto lines = seconds / secondsPerLine;
        lines = lines >= 6.0 ? std::round(lines / 4.0) * 4.0 : std::round(lines);
        const auto n = juce::jlimit(1, 256, static_cast<int>(lines));

        if (settings.timeMode == 1)
            settings.sampleBpm = static_cast<float>(juce::jlimit(20.0, 300.0, n * 15.0 / seconds));   // 4 lines = 1 beat
        else
        {
            settings.timeMode = 2;
            settings.fitLines = n;
        }

        processor.setSampleSettings(track, settings);
        refreshSampleControls();
        commitSampleSettings();
    };

    loopButton.onClick = [this]
    {
        if (updatingFromModel)
            return;
        const auto track = selectedTrackBox.getSelectedId() - 1;
        auto settings = processor.getSampleSettings(track);
        settings.loopSlices = loopButton.getToggleState();
        processor.setSampleSettings(track, settings);
        commitSampleSettings();
    };
    normalizeButton.onClick = [this]
    {
        processor.normaliseSample(selectedTrackBox.getSelectedId() - 1);
        commitSampleSettings();
    };
    reverseSampleButton.onClick = [this]
    {
        const auto track = selectedTrackBox.getSelectedId() - 1;
        processor.reverseSample(track);
        processor.setSliceCount(track, processor.getSliceCount(track));
        commitSampleSettings();
    };
    clearTrimButton.onClick = [this]
    {
        processor.clearTrim(selectedTrackBox.getSelectedId() - 1);
        commitSampleSettings();
    };

    waveform.onEdit = [this]
    {
        refreshSampleEditLabels();
        grid.repaint();
    };

    patternBox.onChange = [this]
    {
        if (updatingFromModel)
            return;

        grid.repaint();
        refreshClipButtons();
        refreshCellSelection(grid.getSelectedLine(), grid.getSelectedTrack());
    };
    lengthBox.onChange = [this]
    {
        if (updatingFromModel)
            return;

        grid.repaint();
        refreshCellSelection(grid.getSelectedLine(), grid.getSelectedTrack());
    };
    selectedTrackBox.onChange = [this]
    {
        if (updatingFromModel)
            return;

        const auto track = selectedTrackBox.getSelectedId() - 1;
        grid.setSelectedTrack(track);
        waveform.setTrack(track);
        scope.setTrack(track);
        if (fxPanel.isVisible() && fxPanel.getTrack() != track)
            fxPanel.setTrack(track);

        // The slice box follows the newly selected track. Wrapped in the flag so
        // this is not mistaken for the user choosing a slice count - that path
        // is what flattened a restored count to 1.
        updatingFromModel = true;
        sliceBox.setSelectedId(processor.getSliceCount(track), juce::dontSendNotification);
        updatingFromModel = false;

        grid.setNoteInput(noteInputBox.getSelectedId() - 1, static_cast<int>(velocitySlider.getValue()), sliceBox.getSelectedId() - 1);
        refreshCellSelection(grid.getSelectedLine(), track);
        refreshSampleControls();
    };
    sliceBox.onChange = [this]
    {
        // Setting the box from the processor also fires this. Without the flag,
        // a reopen would write the box's contents back as the user's choice -
        // which is how a restored slice count got flattened to 1.
        if (updatingFromModel)
            return;

        const auto track = selectedTrackBox.getSelectedId() - 1;
        processor.setSliceCount(track, sliceBox.getSelectedId());
        grid.setNoteInput(noteInputBox.getSelectedId() - 1, static_cast<int>(velocitySlider.getValue()), sliceBox.getSelectedId() - 1);
        grid.repaint();
        waveform.repaint();
        refreshSampleEditLabels();
    };
    grid.onTrackSelected = [this](int track)
    {
        selectedTrackBox.setSelectedId(track + 1, juce::sendNotification);
    };
    grid.onCellSelected = [this](int line, int track) { refreshCellSelection(line, track); };

    loadSampleButton.onClick = [this] { chooseSampleFile(); };
    addAndMakeVisible(clearSampleButton);
    clearSampleButton.setTooltip("Remove the loaded sample from the selected track and reset its trim, slices and settings. The pattern is kept");
    clearSampleButton.onClick = [this]
    {
        processor.clearSample(selectedTrackBox.getSelectedId() - 1);
        refreshEverythingFromProcessor();
        grid.repaint();
        waveform.repaint();
    };
    libraryFolderButton.onClick = [this] { chooseLibraryFolder(); };
    libraryRefreshButton.onClick = [this] { refreshLibraryList(); };
    saveChopsButton.onClick = [this] { exportChops(); };
    patternFolderButton.onClick = [this] { choosePatternFolder(); };
    savePatternButton.onClick = [this] { savePattern(); };
    loadPatternButton.onClick = [this] { loadPattern(); };

    libraryModel = std::make_unique<LibraryListModel>(processor);
    libraryModel->onEntryDoubleClicked = [this](const juce::String& name)
    {
        loadLibraryEntryNamed(name);
    };
    libraryList.setModel(libraryModel.get());
    refreshLibraryList();
    chopButton.onClick = [this]
    {
        const auto track = selectedTrackBox.getSelectedId() - 1;
        processor.setSliceCount(track, sliceBox.getSelectedId());
        waveform.repaint();
        grid.repaint();
        refreshSampleEditLabels();
    };
    updateCommandButton.onClick = [this] { grid.applyCommandToSelectedLine(); };
    writeCommandButton.onClick = [this] { grid.toggleCommandOnSelectedLine(); };
    copyPatternButton.onClick = [this]
    {
        grid.copyPatternToPattern(copyFromBox.getSelectedId() - 1, copyToBox.getSelectedId() - 1);
        patternBox.setSelectedId(copyToBox.getSelectedId(), juce::sendNotification);
        refreshClipButtons();
        refreshCellSelection(grid.getSelectedLine(), grid.getSelectedTrack());
    };
    clearButton.onClick = [this]
    {
        processor.clearCurrentPattern();
        grid.repaint();
        refreshCellSelection(grid.getSelectedLine(), grid.getSelectedTrack());
    };

    refreshClipButtons();
    refreshCellSelection(grid.getSelectedLine(), grid.getSelectedTrack());
    refreshSampleControls();
    refreshCommandPanel();

    // When the host restores a project it does so after this editor exists, so
    // every value read above is a default. The processor says when the state has
    // landed, and the whole UI is re-read then. No timer, and nothing polls.
    processor.onStateRestored = [this] { refreshEverythingFromProcessor(); };

    // Finally the theme: remember every colour as built (the base palette), then
    // tint them all for the saved theme.
    liveEditors().push_back(this);
    captureBaseColours();
    applyColourTheme(wantedTheme);
    themeBox.setSelectedId(wantedTheme + 1, juce::dontSendNotification);
    remapColours();
}

//  Keeps the host's plugin window above other windows. Windows only; elsewhere
//  the host owns window stacking and this does nothing.
void FrankensteinAudioProcessorEditor::applyAlwaysOnTop()
{
#if defined(_WIN32)
    auto* peer = getPeer();
    if (peer == nullptr)
        return;

    auto* child = static_cast<HWND>(peer->getNativeHandle());
    auto* root = child != nullptr ? GetAncestor(child, GA_ROOT) : nullptr;
    if (root == nullptr)
        return;

    // Only the window that holds just this plugin is touched. A floating plugin
    // window is owned by the host's main window, or is about the size of the
    // editor. If the plugin is docked inside the host's main window, that window
    // is left alone rather than pinning the whole host.
    RECT bounds {};
    GetWindowRect(root, &bounds);
    const auto looksLikePluginWindow = GetWindow(root, GW_OWNER) != nullptr
        || ((bounds.right - bounds.left) <= getWidth() + 80 && (bounds.bottom - bounds.top) <= getHeight() + 140);

    if (!looksLikePluginWindow)
        return;

    SetWindowPos(root, processor.alwaysOnTop.load() ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#endif
}

void FrankensteinAudioProcessorEditor::parentHierarchyChanged()
{
    // The native window only exists once the host has attached the editor, and
    // the host may still be placing it, so apply the pin a moment later.
    juce::Component::SafePointer<FrankensteinAudioProcessorEditor> safeThis(this);
    juce::Timer::callAfterDelay(250, [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->applyAlwaysOnTop();
    });
}

//  Shrinks the window to the transport strip and back.
void FrankensteinAudioProcessorEditor::showFxPanel(bool show)
{
    fxButton.setToggleState(show, juce::dontSendNotification);
    if (show)
    {
        fxPanel.setTrack(selectedTrackBox.getSelectedId() - 1);
        fxPanel.setBounds(14, 140, getWidth() - 28, juce::jmax(300, getHeight() - 150));
        fxPanel.toFront(false);
    }
    fxPanel.setVisible(show);
}

void FrankensteinAudioProcessorEditor::toggleMinimised()
{
    constexpr int minimisedHeight = 116;

    if (!minimised)
    {
        heightBeforeMinimise = getHeight();
        minimised = true;
        setResizeLimits(760, minimisedHeight, 1900, 1300);
        setSize(getWidth(), minimisedHeight);
    }
    else
    {
        minimised = false;
        setResizeLimits(1100, 760, 1900, 1300);
        setSize(getWidth(), juce::jlimit(760, 1300, heightBeforeMinimise));
    }

    minimiseButton.setButtonText(minimised ? juce::String::fromUTF8("\xe2\x96\xa1")      // white square
                                           : juce::String::fromUTF8("\xe2\x80\x93"));    // en dash
}

//  ---- Dropping audio files onto the window -------------------------------------------

namespace
{
bool isAudioFileName(const juce::String& path)
{
    static const juce::StringArray extensions { ".wav", ".aif", ".aiff", ".flac", ".ogg", ".mp3" };
    for (const auto& extension : extensions)
        if (path.endsWithIgnoreCase(extension))
            return true;
    return false;
}
}

//  Over a track's column the file goes to that track; anywhere else it goes to the selected one.
int FrankensteinAudioProcessorEditor::trackForDropPoint(juce::Point<int> point) const
{
    const auto viewportX = 20;
    const auto lineNumberWidth = 54;
    const auto trackWidth = (getWidth() - 40 - lineNumberWidth) / FrankensteinAudioProcessor::channelCount;
    const auto firstTrackX = viewportX + lineNumberWidth;

    if (point.y >= 186 && point.x >= firstTrackX && trackWidth > 0)
    {
        const auto track = (point.x - firstTrackX) / trackWidth;
        if (track >= 0 && track < FrankensteinAudioProcessor::channelCount)
            return track;
    }

    return juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1, selectedTrackBox.getSelectedId() - 1);
}

bool FrankensteinAudioProcessorEditor::isInterestedInFileDrag(const juce::StringArray& files)
{
    for (const auto& file : files)
        if (isAudioFileName(file))
            return true;
    return false;
}

void FrankensteinAudioProcessorEditor::fileDragEnter(const juce::StringArray&, int x, int y)
{
    dropTrack = trackForDropPoint({ x, y });
    repaint();
}

void FrankensteinAudioProcessorEditor::fileDragMove(const juce::StringArray&, int x, int y)
{
    const auto track = trackForDropPoint({ x, y });
    if (track != dropTrack)
    {
        dropTrack = track;
        repaint();
    }
}

void FrankensteinAudioProcessorEditor::fileDragExit(const juce::StringArray&)
{
    dropTrack = -1;
    repaint();
}

void FrankensteinAudioProcessorEditor::filesDropped(const juce::StringArray& files, int x, int y)
{
    const auto firstTrack = trackForDropPoint({ x, y });
    dropTrack = -1;

    // One file goes to the track it was dropped on; several fill the tracks after it.
    auto track = firstTrack;
    juce::String problems;
    for (const auto& path : files)
    {
        if (!isAudioFileName(path))
            continue;
        if (track >= FrankensteinAudioProcessor::channelCount)
        {
            problems << "No free track left for " << juce::File(path).getFileName() << "\n";
            continue;
        }

        juce::String error;
        if (processor.loadSample(track, juce::File(path), error))
        {
            selectedTrackBox.setSelectedId(track + 1, juce::sendNotification);
            ++track;
        }
        else
        {
            problems << juce::File(path).getFileName() << ": " << error << "\n";
        }
    }

    refreshSampleControls();
    repaint();

    if (problems.isNotEmpty())
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Sample could not be loaded", problems);
}

void FrankensteinAudioProcessorEditor::paintOverChildren(juce::Graphics& g)
{
    if (dropTrack < 0)
        return;

    const auto lineNumberWidth = 54;
    const auto trackWidth = (getWidth() - 40 - lineNumberWidth) / FrankensteinAudioProcessor::channelCount;
    const auto area = juce::Rectangle<int>(20 + lineNumberWidth + dropTrack * trackWidth, 186, trackWidth, getHeight() - 186);

    g.setColour(accent.withAlpha(0.18f));
    g.fillRect(area);
    g.setColour(accent);
    g.drawRect(area, 2);
    g.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    g.drawText("DROP TO LOAD INTO TRACK " + juce::String(dropTrack + 1), area.withHeight(40), juce::Justification::centred);
}

//  ---- Colour themes ---------------------------------------------------------------------

namespace
{
//  JUCE keeps a component's colours as properties named "jcclr_" + the colour id in hex.
//
//  Only components this editor created are visited. A combo box, slider or list box
//  builds and throws away helper components of its own (the text label inside a combo
//  box, the rows of a list) every time one of its colours changes. Remembering those
//  helpers and touching them later is touching freed memory, so they are left out: the
//  parent rebuilds them from its own colours.
void collectColours(juce::Component& component, std::vector<ThemedColour>& into)
{
    const auto& properties = component.getProperties();
    for (int i = 0; i < properties.size(); ++i)
    {
        const auto name = properties.getName(i).toString();
        if (name.startsWith("jcclr_"))
        {
            ThemedColour entry;
            entry.component = &component;
            entry.colourId = name.substring(6).getHexValue32();
            entry.base = juce::Colour(static_cast<juce::uint32>(static_cast<juce::int64>(properties.getValueAt(i))));
            into.push_back(entry);
        }
    }

    if (dynamic_cast<juce::ComboBox*>(&component) != nullptr || dynamic_cast<juce::Slider*>(&component) != nullptr
        || dynamic_cast<juce::ListBox*>(&component) != nullptr || dynamic_cast<juce::Button*>(&component) != nullptr
        || dynamic_cast<juce::Label*>(&component) != nullptr || dynamic_cast<juce::Viewport*>(&component) != nullptr)
        return;

    for (auto* child : component.getChildren())
        collectColours(*child, into);
}
}

void FrankensteinAudioProcessorEditor::captureBaseColours()
{
    baseColours.clear();
    collectColours(*this, baseColours);
}

void FrankensteinAudioProcessorEditor::remapColours()
{
    for (const auto& entry : baseColours)
        if (auto* component = entry.component.getComponent())
            component->setColour(entry.colourId, retint(entry.base, currentColourTheme));

    themeBox.setSelectedId(currentColourTheme + 1, juce::dontSendNotification);
    grid.repaint();
    waveform.repaint();
    repaint();
}

FrankensteinAudioProcessorEditor::~FrankensteinAudioProcessorEditor()
{
    stopTimer();
    auto& editors = liveEditors();
    editors.erase(std::remove(editors.begin(), editors.end(), this), editors.end());

    // The processor outlives the window. Leaving this set would call into a
    // destroyed editor the next time the host restores state.
    processor.onStateRestored = nullptr;
}

// One place that re-reads the entire UI from the processor. Called when state
// has been restored, so every control agrees with the project rather than
// holding whatever it was constructed with.
void FrankensteinAudioProcessorEditor::refreshEverythingFromProcessor()
{
    const auto track = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1,
                                    selectedTrackBox.getSelectedId() - 1);

    // One flag around the whole refresh. Every control set here fires its own
    // change handler, and each of those writes its value back to the processor
    // as though the user had chosen it. Setting the flag for the whole body
    // means no individual update can be forgotten - which is what happened
    // before, one control at a time.
    updatingFromModel = true;

    sliceBox.setSelectedId(processor.getSliceCount(track), juce::dontSendNotification);
    waveform.setTrack(track);
    scope.setTrack(track);
    fxPanel.reload();
    refreshSampleControls();

    // The pattern and length come from the parameter tree, which the host has
    // just replaced, so the boxes follow it.
    if (auto* patternParam = processor.parameters.getParameter("pattern"))
        patternBox.setSelectedId(juce::roundToInt(patternParam->getValue() * (FrankensteinAudioProcessor::patternCount - 1)) + 1,
                                 juce::dontSendNotification);
    if (auto* lengthParam = processor.parameters.getParameter("length"))
        lengthBox.setSelectedId(juce::roundToInt(lengthParam->getValue() * 3.0f) + 1,
                                juce::dontSendNotification);

    refreshClipButtons();
    refreshCellSelection(grid.getSelectedLine(), grid.getSelectedTrack());
    refreshCommandPanel();

    // The library folder is stored outside the project, so it is read back too.
    refreshLibraryList();

    updatingFromModel = false;

    grid.repaint();
    repaint();
}

void FrankensteinAudioProcessorEditor::commitCommand()
{
    // The panel is the source of truth while editing; the grid holds what gets
    // written when Update Command is pressed.
    grid.setCommandInput(static_cast<FrankensteinAudioProcessor::Command>(commandBox.getSelectedId() - 1),
                         static_cast<int>(commandValueX.getValue()),
                         static_cast<int>(commandValueY.getValue()),
                         static_cast<int>(commandExtra[0].getValue()),
                         static_cast<int>(commandExtra[1].getValue()),
                         static_cast<int>(commandExtra[2].getValue()),
                         static_cast<int>(commandExtra[3].getValue()));
}

//  Which extra controls a command has, what they are called and their ranges.
//  An unused control is hidden. Resetting puts them back to their defaults.
//  Labels and which time controls apply to the chosen mode.
void FrankensteinAudioProcessorEditor::updateTimeControls()
{
    const auto mode = timeModeBox.getSelectedId() - 1;
    const auto lines = static_cast<int>(fitLinesSlider.getValue());
    const auto bpm = sampleBpmSlider.getValue();

    fitLinesLabel.setText(lines == 0 ? juce::String("LINES   pattern (" + juce::String(processor.getPatternLength()) + ")")
                                     : "LINES   " + juce::String(lines),
                          juce::dontSendNotification);
    sampleBpmLabel.setText(bpm <= 0.0 ? juce::String("SAMPLE BPM  off")
                                      : "SAMPLE BPM  " + juce::String(bpm, 1),
                           juce::dontSendNotification);

    const auto hasSample = processor.getSampleView(juce::jmax(0, selectedTrackBox.getSelectedId() - 1)).buffer != nullptr;
    fitLinesSlider.setEnabled(hasSample && mode == 2);
    fitLinesLabel.setEnabled(mode == 2);
    sampleBpmSlider.setEnabled(hasSample && mode == 1);
    sampleBpmLabel.setEnabled(mode == 1);
    fitAutoButton.setEnabled(hasSample && mode != 0);
}

void FrankensteinAudioProcessorEditor::configureExtraControls(int command, bool resetValues)
{
    struct Spec { const char* name; double lo, hi, step; };
    std::array<Spec, 4> specs { { { "", 0, 1, 1 }, { "", 0, 1, 1 }, { "", 0, 1, 1 }, { "", 0, 1, 1 } } };
    int used = 0;

    if (command == FrankensteinAudioProcessor::CmdRoll)
    {
        specs[0] = { "VOLUME STEP", -100, 100, 5 };   // % added per hit
        specs[1] = { "PITCH STEP", -12, 12, 1 };      // semitones per hit
        specs[2] = { "GATE", 0, 100, 5 };             // % of each hit that sounds
        used = 3;
    }
    else if (command == FrankensteinAudioProcessor::CmdStretch)
    {
        specs[0] = { "WINDOW", 0, 5, 1 };             // 0 default, 1..5 = size 0..4
        specs[1] = { "START POSITION", 0, 100, 1 };   // % into the slice
        specs[2] = { "BLUR", 0, 100, 1 };
        specs[3] = { "MONO", 0, 100, 1 };             // 0 = full stereo width
        used = 4;
    }

    configuredExtraCommand = command;
    for (size_t i = 0; i < commandExtra.size(); ++i)
    {
        const auto visible = static_cast<int>(i) < used;
        commandExtra[i].setRange(specs[i].lo, specs[i].hi, specs[i].step);
        commandExtra[i].setDoubleClickReturnValue(true, 0.0);
        if (resetValues)
            commandExtra[i].setValue(0.0, juce::dontSendNotification);
        commandExtraName[i] = specs[i].name;
        commandExtra[i].setVisible(visible);
        commandExtraLabel[i].setVisible(visible);
    }
    updateExtraLabels();
}

void FrankensteinAudioProcessorEditor::updateExtraLabels()
{
    const auto command = commandBox.getSelectedId() - 1;
    for (size_t i = 0; i < commandExtra.size(); ++i)
    {
        const auto v = static_cast<int>(commandExtra[i].getValue());
        juce::String value = juce::String(v);

        if (command == FrankensteinAudioProcessor::CmdRoll)
        {
            if (i == 0) value = (v > 0 ? "+" : "") + value + "% / hit";
            if (i == 1) value = (v > 0 ? "+" : "") + value + " st / hit";
            if (i == 2) value = v == 0 ? juce::String("full") : value + "%";
        }
        else if (command == FrankensteinAudioProcessor::CmdStretch)
        {
            static const char* sizes[] = { "default", "46 ms", "93 ms", "186 ms", "372 ms", "743 ms" };
            if (i == 0) value = sizes[juce::jlimit(0, 5, v)];
            if (i == 1) value = v == 0 ? juce::String("start") : value + "%";
            if (i == 2) value = v == 0 ? juce::String("off") : value + "%";
            if (i == 3) value = v == 0 ? juce::String("wide") : value + "%";
        }

        commandExtraLabel[i].setText(commandExtraName[i] + "   " + value, juce::dontSendNotification);
    }
}

void FrankensteinAudioProcessorEditor::refreshCommandPanel()
{
    // Mirror the highlighted line, so stepping through lines shows what each
    // one already carries.
    const auto cell = processor.getCell(processor.getCurrentPattern(),
                                        grid.getSelectedTrack(), grid.getSelectedLine());

    updatingFromModel = true;
    commandBox.setSelectedId(cell.command.command + 1, juce::dontSendNotification);
    commandValueX.setValue(cell.command.valueX, juce::dontSendNotification);
    commandValueY.setValue(cell.command.valueY, juce::dontSendNotification);
    configureExtraControls(cell.command.command, true);
    commandExtra[0].setValue(cell.command.extra1, juce::dontSendNotification);
    commandExtra[1].setValue(cell.command.extra2, juce::dontSendNotification);
    commandExtra[2].setValue(cell.command.extra3, juce::dontSendNotification);
    commandExtra[3].setValue(cell.command.extra4, juce::dontSendNotification);
    updateExtraLabels();
    updatingFromModel = false;

    commitCommand();
}

void FrankensteinAudioProcessorEditor::commitSampleSettings()
{
    refreshSampleEditLabels();

    // The slice count lives in the processor, so the box follows it rather than
    // holding a stale value from construction.
    const auto track = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1,
                                    selectedTrackBox.getSelectedId() - 1);
    sliceBox.setSelectedId(processor.getSliceCount(track), juce::dontSendNotification);

    waveform.repaint();
    grid.repaint();
}

void FrankensteinAudioProcessorEditor::refreshSampleEditLabels()
{
    const auto track = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1, selectedTrackBox.getSelectedId() - 1);
    const auto sample = processor.getSampleView(track);
    const auto& settings = sample.settings;
    const auto frames = sample.buffer != nullptr ? sample.buffer->getNumSamples() : 0;
    const auto endFrame = settings.endFrame > 0 ? settings.endFrame : frames;

    updatingFromModel = true;
    if (frames > 0)
    {
        trimStartSlider.setValue(static_cast<double>(settings.startFrame) / static_cast<double>(frames), juce::dontSendNotification);
        trimEndSlider.setValue(static_cast<double>(endFrame) / static_cast<double>(frames), juce::dontSendNotification);
        const auto region = static_cast<double>(juce::jmax(1, endFrame - settings.startFrame));
        fadeInSlider.setValue(static_cast<double>(settings.fadeInFrames) / region, juce::dontSendNotification);
        fadeOutSlider.setValue(static_cast<double>(settings.fadeOutFrames) / region, juce::dontSendNotification);
    }
    gainSlider.setValue(settings.gain, juce::dontSendNotification);
    tuneSemiSlider.setValue(settings.tuneSemitones, juce::dontSendNotification);
    tuneCentsSlider.setValue(settings.tuneCents, juce::dontSendNotification);
    loopButton.setToggleState(settings.loopSlices, juce::dontSendNotification);
    timeModeBox.setSelectedId(settings.timeMode + 1, juce::dontSendNotification);
    fitLinesSlider.setValue(settings.fitLines, juce::dontSendNotification);
    sampleBpmSlider.setValue(settings.sampleBpm, juce::dontSendNotification);
    normalizeButton.setToggleState(settings.normalize, juce::dontSendNotification);
    reverseSampleButton.setToggleState(settings.reverse, juce::dontSendNotification);
    updatingFromModel = false;

    trimStartLabel.setText("TRIM IN  " + formatSeconds(settings.startFrame, sample.sampleRate), juce::dontSendNotification);
    trimEndLabel.setText("TRIM OUT  " + formatSeconds(endFrame, sample.sampleRate), juce::dontSendNotification);
    fadeInLabel.setText("FADE IN  " + formatSeconds(juce::roundToInt(settings.fadeInFrames), sample.sampleRate), juce::dontSendNotification);
    fadeOutLabel.setText("FADE OUT  " + formatSeconds(juce::roundToInt(settings.fadeOutFrames), sample.sampleRate), juce::dontSendNotification);
    gainLabel.setText("GAIN  " + juce::String(settings.gain, 2) + " x", juce::dontSendNotification);
    tuneLabel.setText("TUNE  " + juce::String(settings.tuneSemitones) + " st  " + juce::String(settings.tuneCents) + " c",
                      juce::dontSendNotification);
}

//  While a quantized clip change waits, the clip that is still sounding is marked with ">".
void FrankensteinAudioProcessorEditor::timerCallback()
{
    const auto selected = juce::jlimit(0, FrankensteinAudioProcessor::patternCount - 1, patternBox.getSelectedId() - 1);
    const auto playing = processor.getPlayingPattern();
    const auto marker = playing != selected ? playing : -1;
    if (marker != shownPlayingClip)
    {
        shownPlayingClip = marker;
        for (int pattern = 0; pattern < FrankensteinAudioProcessor::patternCount; ++pattern)
        {
            const auto number = juce::String(pattern + 1).paddedLeft('0', 2);
            clipButtons[static_cast<size_t>(pattern)].setButtonText(pattern == marker ? "> " + number : number);
        }
    }
}

void FrankensteinAudioProcessorEditor::refreshClipButtons()
{
    const auto selectedPattern = juce::jlimit(0, FrankensteinAudioProcessor::patternCount - 1, patternBox.getSelectedId() - 1);
    for (int pattern = 0; pattern < FrankensteinAudioProcessor::patternCount; ++pattern)
        clipButtons[static_cast<size_t>(pattern)].setToggleState(pattern == selectedPattern, juce::dontSendNotification);
}

void FrankensteinAudioProcessorEditor::refreshCellSelection(int line, int track)
{
    line = juce::jlimit(0, processor.getPatternLength() - 1, line);
    track = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1, track);
    grid.setSelectedLine(line);

    selectedCellLabel.setText("LINE " + juce::String(line + 1).paddedLeft('0', 3)
                                   + "  /  TRACK " + juce::String(track + 1).paddedLeft('0', 2),
                               juce::dontSendNotification);

    refreshCommandPanel();
}

void FrankensteinAudioProcessorEditor::refreshSampleControls()
{
    const auto track = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1, selectedTrackBox.getSelectedId() - 1);
    const auto sample = processor.getSampleView(track);
    sampleNameLabel.setText(sample.name.isNotEmpty() ? sample.name : "No sample loaded", juce::dontSendNotification);
    sampleNameLabel.setTooltip(processor.getSamplePath(track));
    chopButton.setEnabled(sample.buffer != nullptr);
    clearSampleButton.setEnabled(sample.buffer != nullptr);
    const auto hasSample = sample.buffer != nullptr;
    for (auto* control : { static_cast<juce::Component*>(&trimStartSlider), static_cast<juce::Component*>(&trimEndSlider),
                           static_cast<juce::Component*>(&fadeInSlider), static_cast<juce::Component*>(&fadeOutSlider),
                           static_cast<juce::Component*>(&gainSlider), static_cast<juce::Component*>(&tuneSemiSlider),
                           static_cast<juce::Component*>(&tuneCentsSlider), static_cast<juce::Component*>(&normalizeButton),
                           static_cast<juce::Component*>(&reverseSampleButton), static_cast<juce::Component*>(&clearTrimButton),
                           static_cast<juce::Component*>(&loopButton), static_cast<juce::Component*>(&timeModeBox),
                           static_cast<juce::Component*>(&fitLinesSlider), static_cast<juce::Component*>(&sampleBpmSlider),
                           static_cast<juce::Component*>(&fitAutoButton) })
        control->setEnabled(hasSample);
    updateTimeControls();

    waveform.setTrack(track);
    waveform.repaint();
    grid.repaint();
    refreshSampleEditLabels();
}

// ---- sample library panel -------------------------------------------------

LibraryListModel::LibraryListModel(FrankensteinAudioProcessor& processorToUse)
    : processor(processorToUse)
{
}

int LibraryListModel::getNumRows()
{
    return processor.getLibraryEntries().size();
}

void LibraryListModel::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (row < 0 || row >= getNumRows())
        return;

    if (selected)
    {
        g.setColour(accent.withAlpha(0.18f));
        g.fillRect(0, 0, width, height);
    }

    g.setColour(textColour);
    g.setFont(juce::Font(juce::FontOptions(11.0f)));
    g.drawText(processor.getLibraryEntries()[row], 6, 0, width - 12, height,
               juce::Justification::centredLeft, true);
}

void LibraryListModel::listBoxItemDoubleClicked(int row, const juce::MouseEvent&)
{
    if (row < 0 || row >= getNumRows())
        return;
    if (onEntryDoubleClicked)
        onEntryDoubleClicked(processor.getLibraryEntries()[row]);
}

void FrankensteinAudioProcessorEditor::refreshLibraryList()
{
    const auto folder = processor.getLibraryFolder();
    libraryFolderButton.setButtonText(folder.isDirectory() ? folder.getFileName()
                                                           : "LIB FOLDER");

    const auto entries = processor.getLibraryEntries();
    libraryLabel.setText(entries.isEmpty()
                             ? "SAMPLE LIBRARY"
                             : "SAMPLE LIBRARY  -  " + juce::String(entries.size())
                                   + (entries.size() == 1 ? " file" : " files"),
                         juce::dontSendNotification);
    libraryList.updateContent();
    libraryList.repaint();
}

void FrankensteinAudioProcessorEditor::chooseLibraryFolder()
{
    libraryChooser = std::make_unique<juce::FileChooser>("Choose the sample library folder",
                                                         processor.getLibraryFolder(),
                                                         juce::String(), true);
    juce::Component::SafePointer<FrankensteinAudioProcessorEditor> safeThis(this);
    libraryChooser->launchAsync(juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectDirectories,
                                [safeThis](const juce::FileChooser& chooser)
    {
        if (safeThis == nullptr)
            return;

        const auto folder = chooser.getResult();
        if (!folder.isDirectory())
            return;

        safeThis->processor.setLibraryFolder(folder, true);
        safeThis->refreshLibraryList();
    });
}

void FrankensteinAudioProcessorEditor::loadLibraryEntryNamed(const juce::String& name)
{
    const auto track = selectedTrackBox.getSelectedId() - 1;
    juce::String error;
    if (!processor.loadLibraryEntry(track, name, error))
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Sample could not be loaded", error);
        return;
    }
    refreshSampleControls();
}

void FrankensteinAudioProcessorEditor::exportChops()
{
    const auto track = selectedTrackBox.getSelectedId() - 1;
    juce::String error;
    const auto result = processor.exportCurrentSample(track, error);
    if (result.isEmpty())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Chops were not saved", error);
        return;
    }

    const auto folder = result.upToFirstOccurrenceOf("|", false, false);
    const auto count = result.fromFirstOccurrenceOf("|", false, false);
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                           "Chops saved",
                                           count + " chop files written to\n" + folder);
    refreshLibraryList();
}

// ---- pattern files --------------------------------------------------------

void FrankensteinAudioProcessorEditor::choosePatternFolder()
{
    patternChooser = std::make_unique<juce::FileChooser>("Choose the folder for pattern files",
                                                         processor.getPatternFolder(),
                                                         juce::String(), true);
    juce::Component::SafePointer<FrankensteinAudioProcessorEditor> safeThis(this);
    patternChooser->launchAsync(juce::FileBrowserComponent::openMode
                                    | juce::FileBrowserComponent::canSelectDirectories,
                                [safeThis](const juce::FileChooser& chooser)
    {
        if (safeThis == nullptr)
            return;

        const auto folder = chooser.getResult();
        if (!folder.isDirectory())
            return;

        safeThis->processor.setPatternFolder(folder, true);
        safeThis->patternFolderButton.setButtonText(folder.getFileName());
    });
}

void FrankensteinAudioProcessorEditor::savePattern()
{
    // The name is asked for rather than guessed, so two patterns can live side
    // by side in the folder.
    auto* window = new juce::AlertWindow("Save pattern",
                                         "Name for this pattern file:",
                                         juce::MessageBoxIconType::NoIcon);
    window->addTextEditor("name", "pattern", juce::String());
    window->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    juce::Component::SafePointer<FrankensteinAudioProcessorEditor> safeThis(this);
    window->enterModalState(true, juce::ModalCallbackFunction::create(
        [safeThis, window](int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(window);
            if (safeThis == nullptr || result == 0)
                return;

            const auto name = owned->getTextEditorContents("name");
            juce::String error;
            const auto written = safeThis->processor.savePatternToFile(name, error);

            if (written.isEmpty())
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       "Pattern was not saved", error);
                return;
            }

            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                                   "Pattern saved", written);
        }), true);
}

void FrankensteinAudioProcessorEditor::loadPattern()
{
    const auto folder = processor.getPatternFolder();
    if (!folder.isDirectory())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "No pattern folder",
                                               "Choose a folder for pattern files first.");
        return;
    }

    patternLoadChooser = std::make_unique<juce::FileChooser>("Load a pattern file",
                                                             folder,
                                                             "*.fpat");
    juce::Component::SafePointer<FrankensteinAudioProcessorEditor> safeThis(this);
    patternLoadChooser->launchAsync(juce::FileBrowserComponent::openMode
                                        | juce::FileBrowserComponent::canSelectFiles,
                                    [safeThis](const juce::FileChooser& chooser)
    {
        if (safeThis == nullptr)
            return;

        const auto file = chooser.getResult();
        if (!file.existsAsFile())
            return;

        juce::String error;
        if (!safeThis->processor.loadPatternFromFile(file, error))
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   "Pattern was not loaded", error);
            return;
        }

        // Everything on screen is stale now, so re-read the lot.
        safeThis->refreshEverythingFromProcessor();
    });
}

void FrankensteinAudioProcessorEditor::chooseSampleFile()
{
    const auto track = juce::jlimit(0, FrankensteinAudioProcessor::channelCount - 1, selectedTrackBox.getSelectedId() - 1);
    fileChooser = std::make_unique<juce::FileChooser>("Load sample into Track " + juce::String(track + 1), juce::File(),
                                                      "*.wav;*.aif;*.aiff;*.flac;*.ogg");
    juce::Component::SafePointer<FrankensteinAudioProcessorEditor> safeThis(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safeThis, track](const juce::FileChooser& chooser)
    {
        if (safeThis == nullptr)
            return;
        const auto file = chooser.getResult();
        if (!file.existsAsFile())
            return;

        juce::String error;
        if (!safeThis->processor.loadSample(track, file, error))
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Sample could not be loaded", error);
            return;
        }
        safeThis->refreshSampleControls();
    });
}

void FrankensteinAudioProcessorEditor::showFooterMessage(const juce::String& text)
{
    footerLabel.setText(text, juce::dontSendNotification);
    const auto token = ++footerToken;

    // Back to the usual hints a few seconds after the last change.
    juce::Component::SafePointer<FrankensteinAudioProcessorEditor> safeThis(this);
    juce::Timer::callAfterDelay(3500, [safeThis, token]
    {
        if (safeThis != nullptr && safeThis->footerToken == token)
            safeThis->footerLabel.setText(safeThis->defaultFooter, juce::dontSendNotification);
    });
}

bool FrankensteinAudioProcessorEditor::keyPressed(const juce::KeyPress& key)
{
    const auto code = key.getKeyCode();
    const auto character = key.getTextCharacter();

    // Delete or Backspace removes the selected cell: the note and its effect.
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey)
        return grid.deleteSelectedCell();

    // Ctrl+C copies the selected cell (note, velocity, slice and effect);
    // Ctrl+V pastes it onto the selected line. Cmd works the same on a Mac.
    if ((key.getModifiers().isCtrlDown() || key.getModifiers().isCommandDown())
        && !key.getModifiers().isAltDown())
    {
        if (code == 'C' || code == 'c')
            return grid.copySelectedCell();

        if (code == 'V' || code == 'v')
            return grid.pasteToSelectedCell();

        if (code == 'Z' || code == 'z')
            return performUndo(key.getModifiers().isShiftDown());

        if (code == 'Y' || code == 'y')
            return performUndo(true);
    }

    //  1-9 and the effect letters pick a command and write it to the line; hold the key and
    //  turn the wheel over a cell to edit it. The list is also reachable with the arrows.
    const auto plainKey = !key.getModifiers().isCtrlDown() && !key.getModifiers().isCommandDown() && !key.getModifiers().isAltDown();
    if (plainKey && ((character >= '1' && character <= '9') || juce::CharacterFunctions::isLetter(character)))
    {
        const auto command = effectCommandForKey(static_cast<int>(character));
        if (command < 0)
            return false;

        // Holding the key repeats it; only the first press writes the effect.
        if (grid.effectKeyRepeat(command))
            return true;

        commandBox.setSelectedId(command + 1, juce::sendNotification);
        commitCommand();
        grid.applyCommandToSelectedLine();
        return true;
    }

    if (code == juce::KeyPress::returnKey)
    {
        grid.applyCommandToSelectedLine();
        return true;
    }

    if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey)
    {
        const auto direction = code == juce::KeyPress::upKey ? 1 : -1;
        const auto commandCount = static_cast<int>(FrankensteinAudioProcessor::numCommands);
        const auto next = juce::jlimit(1, commandCount, commandBox.getSelectedId() + direction);
        commandBox.setSelectedId(next, juce::sendNotification);
        commitCommand();
        return true;
    }

    return false;
}

//  An effect key was let go: the next time it is held, editing starts at the first parameter.
bool FrankensteinAudioProcessorEditor::keyStateChanged(bool)
{
    if (heldEffectKey() == 0)
        grid.resetEffectEdit();
    return false;
}

void FrankensteinAudioProcessorEditor::styleSlider(juce::Slider& slider, const juce::String& suffix)
{
    slider.setSliderStyle(juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    slider.setColour(juce::Slider::trackColourId, accent);
    slider.setColour(juce::Slider::thumbColourId, textColour);
    slider.setColour(juce::Slider::backgroundColourId, panelRaised);
    slider.setColour(juce::Slider::textBoxTextColourId, textColour);
    slider.setTextValueSuffix(suffix);
}

void FrankensteinAudioProcessorEditor::styleCombo(juce::ComboBox& combo)
{
    combo.setColour(juce::ComboBox::backgroundColourId, panelRaised);
    combo.setColour(juce::ComboBox::textColourId, textColour);
    combo.setColour(juce::ComboBox::outlineColourId, lineColour);
    combo.setColour(juce::ComboBox::arrowColourId, accent);
    combo.setColour(juce::PopupMenu::backgroundColourId, panel);
    combo.setColour(juce::PopupMenu::textColourId, textColour);
    combo.setColour(juce::PopupMenu::highlightedBackgroundColourId, accent.darker(0.65f));
}

void FrankensteinAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(background);

    const auto width = static_cast<float>(getWidth() - 28);

    g.setColour(panel);
    g.fillRoundedRectangle(14.0f, 10.0f, width, 48.0f, 6.0f);    // header
    g.fillRoundedRectangle(14.0f, 62.0f, width, 52.0f, 6.0f);    // transport
    g.fillRoundedRectangle(14.0f, 118.0f, width, 52.0f, 6.0f);   // sample row
    g.fillRoundedRectangle(14.0f, 178.0f, width, 56.0f, 6.0f);   // track strips
    g.fillRoundedRectangle(14.0f, 240.0f, width, 34.0f, 6.0f);   // clip launcher
    g.fillRoundedRectangle(14.0f, 282.0f, width, 100.0f, 6.0f);  // command column
    g.fillRoundedRectangle(14.0f, 390.0f, width, 158.0f, 6.0f);  // sample edit, library, pattern files and time controls

    g.setColour(accent);
    g.fillRoundedRectangle(22.0f, 20.0f, 3.0f, 26.0f, 1.5f);
}

void FrankensteinAudioProcessorEditor::resized()
{
    const auto left = 22;

    themeBox.setBounds(getWidth() - 232, 10, 100, 24);
    fxButton.setBounds(getWidth() - 318, 10, 80, 24);
    fxPanel.setBounds(14, 140, getWidth() - 28, juce::jmax(300, getHeight() - 150));

    // The scope sits in the command panel, to the right of the selected-cell label and
    // above the extra controls (which start at y 340).
    const auto scopeX = juce::jmax(680, getWidth() - 486);
    scope.setBounds(scopeX, 288, juce::jmax(120, getWidth() - 230 - scopeX), 48);
    minimiseButton.setBounds(getWidth() - 46, 10, 32, 24);
    pinButton.setBounds(getWidth() - 126, 10, 74, 24);

    brandLabel.setBounds(34, 12, 160, 28);
    subtitleLabel.setBounds(34, 38, 138, 14);

    runButton.setBounds(left, 74, 70, 30);
    hostSyncButton.setBounds(100, 74, 100, 30);
    patternLabel.setBounds(214, 64, 84, 12);
    patternBox.setBounds(214, 78, 84, 28);
    lengthLabel.setBounds(306, 64, 104, 12);
    lengthBox.setBounds(306, 78, 104, 28);
    tempoLabel.setBounds(420, 64, 150, 12);
    tempoSlider.setBounds(420, 80, 170, 24);
    masterLabel.setBounds(602, 64, 130, 12);
    masterSlider.setBounds(602, 80, 140, 24);
    noteLabel.setBounds(754, 64, 120, 12);
    noteInputBox.setBounds(754, 78, 104, 28);
    velocityLabel.setBounds(866, 64, 100, 12);
    velocitySlider.setBounds(866, 80, 92, 24);
    clearButton.setBounds(getWidth() - 156, 78, 134, 28);
    lineLcd.setBounds(getWidth() - 292, 67, 126, 56);

    trackLabel.setBounds(left, 122, 100, 12);
    selectedTrackBox.setBounds(left, 138, 96, 28);
    loadSampleButton.setBounds(126, 138, 112, 28);
    clearSampleButton.setBounds(244, 138, 112, 28);
    sampleNameLabel.setBounds(362, 138, 112, 28);
    sliceLabel.setBounds(482, 122, 100, 12);
    sliceBox.setBounds(482, 138, 92, 28);
    chopButton.setBounds(582, 138, 124, 28);
    // The library panel shares the sample row with the waveform, so the
    // waveform takes a fixed span and the list sits to its right.
    waveform.setBounds(716, 126, juce::jmax(140, getWidth() - 738), 42);

    const auto viewportX = 20;
    const auto viewportWidth = getWidth() - 40;
    const auto lineNumberWidth = 54;
    const auto trackWidth = (viewportWidth - lineNumberWidth) / FrankensteinAudioProcessor::channelCount;
    for (int track = 0; track < FrankensteinAudioProcessor::channelCount; ++track)
    {
        const auto index = static_cast<size_t>(track);
        const auto x = viewportX + lineNumberWidth + track * trackWidth;
        trackLabels[index].setBounds(x + 4, 190, 72, 13);
        trackMutes[index].setBounds(x + 3, 206, 26, 25);
        trackSolos[index].setBounds(x + 29, 206, 26, 25);
        trackGains[index].setBounds(x + 57, 205, juce::jmax(30, trackWidth - 63), 26);

    }

    clipLabel.setBounds(left, 250, 140, 14);
    const auto clipStartX = 140;
    const auto clipGap = 3;
    const auto clipWidth = juce::jmax(34, (getWidth() - clipStartX - 28 - (FrankensteinAudioProcessor::patternCount - 1) * clipGap)
                                              / FrankensteinAudioProcessor::patternCount);
    for (int pattern = 0; pattern < FrankensteinAudioProcessor::patternCount; ++pattern)
        clipButtons[static_cast<size_t>(pattern)].setBounds(clipStartX + pattern * (clipWidth + clipGap), 246, clipWidth, 24);

    // Command column: the command, its two values, and the write button, all on
    // one row under the label.
    effectLabel.setBounds(left, 290, 92, 14);
    commandBox.setBounds(left, 306, 150, 26);
    commandValueXLabel.setBounds(left + 162, 290, 110, 14);
    commandValueX.setBounds(left + 162, 307, 130, 24);
    commandValueYLabel.setBounds(left + 304, 290, 110, 14);
    commandValueY.setBounds(left + 304, 307, 130, 24);
    selectedCellLabel.setBounds(left + 448, 304, 200, 24);
    writeCommandButton.setBounds(getWidth() - 216, 292, 172, 26);
    updateCommandButton.setBounds(getWidth() - 216, 324, 172, 26);
    hotkeyLabel.setBounds(left, 386, juce::jmax(240, getWidth() - 66), 12);

    // Extra controls sit to the right of the copy row; a command shows only the ones it has.
    const auto extraX = left + 430;
    const auto extraWidth = juce::jmax(90, (getWidth() - extraX - 230) / 4 - 8);
    for (size_t i = 0; i < commandExtra.size(); ++i)
    {
        const auto x = extraX + static_cast<int>(i) * (extraWidth + 8);
        commandExtraLabel[i].setBounds(x, 340, extraWidth, 14);
        commandExtra[i].setBounds(x, 356, extraWidth, 24);
    }

    // Copy row, under the command row so the two do not crowd each other.
    copyLabel.setBounds(left, 362, 110, 14);
    copyFromBox.setBounds(left + 116, 358, 70, 24);
    copyToBox.setBounds(left + 194, 358, 70, 24);
    copyPatternButton.setBounds(left + 272, 357, 132, 26);
    // Top bar, in the free space between the title and the buttons at the right.
    undoButton.setBounds(getWidth() - 490, 10, 76, 24);     // just left of TRACK FX
    redoButton.setBounds(getWidth() - 406, 10, 76, 24);
    clipModeLabel.setBounds(250, 10, 78, 24);
    clipModeBox.setBounds(330, 10, 176, 24);

    editSectionLabel.setBounds(26, 398, getWidth() - 56, 13);

    trimStartLabel.setBounds(26, 418, 170, 13);
    trimStartSlider.setBounds(26, 432, 190, 22);
    trimEndLabel.setBounds(226, 418, 170, 13);
    trimEndSlider.setBounds(226, 432, 190, 22);
    fadeInLabel.setBounds(426, 418, 170, 13);
    fadeInSlider.setBounds(426, 432, 190, 22);
    fadeOutLabel.setBounds(626, 418, 170, 13);
    fadeOutSlider.setBounds(626, 432, 190, 22);
    clearTrimButton.setBounds(834, 432, 134, 24);

    gainLabel.setBounds(26, 458, 130, 13);
    gainSlider.setBounds(26, 472, 180, 22);
    tuneLabel.setBounds(218, 458, 220, 13);
    tuneSemiSlider.setBounds(218, 472, 180, 22);
    tuneCentsSlider.setBounds(410, 472, 168, 22);
    normalizeButton.setBounds(594, 470, 120, 24);
    reverseSampleButton.setBounds(722, 470, 104, 24);
    loopButton.setBounds(834, 470, 124, 24);

    // The library panel gets its own column on the right, x 980 onwards. The
    // sample-edit controls above are kept clear of it: CLEAR TRIM sits under
    // the edit block and LOOP SLICE ends well before this column starts.
    const auto libX = 980;
    const auto libRight = getWidth() - 26;
    libraryLabel.setBounds(libX, 398, juce::jmax(120, libRight - libX), 13);
    libraryFolderButton.setBounds(libX, 414, 100, 24);
    libraryRefreshButton.setBounds(libX + 106, 414, 62, 24);
    saveChopsButton.setBounds(libX + 174, 414, 90, 24);
    libraryList.setBounds(libX, 444, juce::jmax(140, libRight - libX), 50);

    // One row for the time controls (left) and the pattern files (right). It starts
    // below the REVERSE / LOOP SLICE row (which ends at y 494), labels above the controls.
    const auto rowLabelY = 502;
    const auto rowY = 516;
    timeModeLabel.setBounds(26, rowLabelY, 120, 12);
    timeModeBox.setBounds(26, rowY, 228, 26);
    fitLinesLabel.setBounds(268, rowLabelY, 150, 12);
    fitLinesSlider.setBounds(268, rowY, 140, 26);
    sampleBpmLabel.setBounds(422, rowLabelY, 130, 12);
    sampleBpmSlider.setBounds(422, rowY, 118, 26);
    fitAutoButton.setBounds(548, rowY, 56, 26);

    patternFolderButton.setBounds(640, rowY, 124, 26);
    savePatternButton.setBounds(772, rowY, 104, 26);
    loadPatternButton.setBounds(884, rowY, 104, 26);

    const auto gridTop = 556;
    trackerViewport.setBounds(viewportX, gridTop, viewportWidth, juce::jmax(160, getHeight() - gridTop - 32));
    grid.setSize(viewportWidth, 31 + FrankensteinAudioProcessor::lineCount * 24);
    footerLabel.setBounds(left, getHeight() - 24, getWidth() - 44, 18);
}


//  ---- Undo --------------------------------------------------------------------------------

bool FrankensteinAudioProcessorEditor::performUndo(bool redo)
{
    int pattern = 0;
    const auto done = redo ? processor.redo(pattern) : processor.undo(pattern);
    if (!done)
    {
        showFooterMessage(redo ? "NOTHING TO REDO" : "NOTHING TO UNDO");
        return true;
    }

    // Show the pattern that changed.
    if (patternBox.getSelectedId() != pattern + 1)
        patternBox.setSelectedId(pattern + 1, juce::sendNotificationSync);

    grid.repaint();
    refreshClipButtons();
    refreshCellSelection(grid.getSelectedLine(), grid.getSelectedTrack());
    showFooterMessage(redo ? "REDO" : "UNDO");
    return true;
}

//  ---- LCD line counter ---------------------------------------------------------------------

namespace
{
    //  Seven segments a..g as bits 0..6.
    constexpr int kDigitSegments[10] { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };

    void drawSevenSegment(juce::Graphics& g, juce::Rectangle<float> area, int mask, juce::Colour on, juce::Colour off)
    {
        const auto thickness = juce::jmax(2.5f, area.getWidth() * 0.18f);
        const auto half = thickness * 0.5f;

        const auto segment = [&](float cx, float cy, bool horizontal, float length, bool lit)
        {
            const auto l = length * 0.5f;
            juce::Path p;
            if (horizontal)
            {
                p.startNewSubPath(cx - l, cy);
                p.lineTo(cx - l + half, cy - half);
                p.lineTo(cx + l - half, cy - half);
                p.lineTo(cx + l, cy);
                p.lineTo(cx + l - half, cy + half);
                p.lineTo(cx - l + half, cy + half);
            }
            else
            {
                p.startNewSubPath(cx, cy - l);
                p.lineTo(cx + half, cy - l + half);
                p.lineTo(cx + half, cy + l - half);
                p.lineTo(cx, cy + l);
                p.lineTo(cx - half, cy + l - half);
                p.lineTo(cx - half, cy - l + half);
            }
            p.closeSubPath();
            g.setColour(lit ? on : off);
            g.fillPath(p);
        };

        const auto x0 = area.getX() + half;
        const auto x1 = area.getRight() - half;
        const auto y0 = area.getY() + half;
        const auto y1 = area.getBottom() - half;
        const auto ym = area.getCentreY();
        const auto cx = area.getCentreX();
        const auto horizontalLength = (x1 - x0) - 1.5f;
        const auto verticalLength = (ym - y0) - 1.5f;

        segment(cx, y0, true, horizontalLength, (mask & 1) != 0);                 // a  top
        segment(x1, (y0 + ym) * 0.5f, false, verticalLength, (mask & 2) != 0);    // b  top right
        segment(x1, (ym + y1) * 0.5f, false, verticalLength, (mask & 4) != 0);    // c  bottom right
        segment(cx, y1, true, horizontalLength, (mask & 8) != 0);                 // d  bottom
        segment(x0, (ym + y1) * 0.5f, false, verticalLength, (mask & 16) != 0);   // e  bottom left
        segment(x0, (y0 + ym) * 0.5f, false, verticalLength, (mask & 32) != 0);   // f  top left
        segment(cx, ym, true, horizontalLength, (mask & 64) != 0);                // g  middle
    }
}

PlayLineLcd::PlayLineLcd(FrankensteinAudioProcessor& processorToUse) : processor(processorToUse)
{
    setInterceptsMouseClicks(false, false);
    startTimerHz(30);
}

void PlayLineLcd::timerCallback()
{
    const auto line = processor.getPlayingLine();
    const auto length = processor.getPatternLength();
    if (line != shownLine || length != shownLength)
    {
        shownLine = line;
        shownLength = length;
        repaint();
    }
}

void PlayLineLcd::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(background);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(lineColour);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 4.0f, 1.0f);

    g.setFont(juce::Font(juce::FontOptions(9.0f, juce::Font::bold)));
    g.setColour(dimText);
    g.drawText("LINE", 9, 4, 50, 11, juce::Justification::centredLeft, false);
    g.drawText("OF " + juce::String(shownLength).paddedLeft('0', 3), getWidth() - 59, 4, 50, 11,
               juce::Justification::centredRight, false);

    const auto stopped = shownLine < 0;
    const auto value = juce::jlimit(0, 999, shownLine + 1);
    const int digits[3] { value / 100 % 10, value / 10 % 10, value % 10 };

    const auto on = accent;
    const auto off = accent.withAlpha(0.09f);

    constexpr float gap = 8.0f;
    const auto area = juce::Rectangle<float>(10.0f, 19.0f, bounds.getWidth() - 20.0f, bounds.getHeight() - 26.0f);
    const auto digitWidth = (area.getWidth() - gap * 2.0f) / 3.0f;
    for (int i = 0; i < 3; ++i)
    {
        const auto cell = juce::Rectangle<float>(area.getX() + static_cast<float>(i) * (digitWidth + gap), area.getY(),
                                                 digitWidth, area.getHeight());
        drawSevenSegment(g, cell, stopped ? 0x40 : kDigitSegments[digits[i]], on, off);
    }
}
