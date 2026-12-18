# FKStracker (Minimodule)

An eight-track, sample-based tracker instrument as an x64 VST3 plugin.

Notes run down the screen, tracks run across, and each line carries a note, a
slice, a velocity and one effect command. Effects are timed
within the line, so a note can start late or stop early inside its own row.

## Clear sample

**CLEAR SAMPLE** (next to LOAD SAMPLE) removes the sample from the selected track and
resets its trim, slices and settings. The pattern is kept.

## Time and pitch

Each track's sample has a **TIME** mode (the row under the sample controls):

- **Original speed** (the default, and how older projects play): pitch and speed move
  together, like a record. Pitch a sample down and it also slows down.
- **Keep tempo**: pitch changes, the speed does not. Set **SAMPLE BPM** to the tempo
  the sample was made at and it follows the project tempo too (the host's, or the
  plugin's own), so a 120 bpm loop plays in time at 90 or 140. 0 = it just plays at
  its own speed.
- **Fit to lines**: the whole sample region is stretched to last **FIT TO LINES**
  lines (0 = the length of the pattern), at any pitch, and it keeps following the
  tempo. A two-bar loop set to 32 lines always spans exactly 32 lines.

**AUTO** works out the number of lines (or, in Keep tempo, the sample BPM) that matches
the sample's length at the current tempo. Loops are rounded to whole beats.

How it works: a time-domain stretcher (STFT/WSOLA) lays short overlapping grains of the
sample end to end at the speed the tempo asks for, nudging each one so the waveform
lines up with the last, which keeps drums and loops tight. A resampler then applies
the pitch, and the stretcher compensates, so tempo and pitch are set independently.
Unchanged, it passes the sound through as it is. Stretching a long way (beyond about
half or double speed) or pitching a long way gets noticeably more processed, and on
sustained tones it can sound slightly warbly; for extreme smearing use `S` instead.

Everything that moves pitch (the note, TUNE, slides, glide, arpeggio, vibrato, roll
pitch steps) changes pitch only in the two warped modes. `S` (time stretch) works on
top of them, and while it is on it sets the speed itself.

## Effects

Each line is divided into **6 ticks**. Tick effects (arpeggio, slides, retrigger,
delay, cut) run on those ticks; roll, vibrato and tremolo run per sample.
Values are two hex digits, `x` then `y`, so `S28` is x=2, y=8.

A track is **monophonic**: a new note fades the previous one out, like a
tracker channel. A command on a line **without a note** acts on the note that
is still sounding, so you can put slides, stretch or a cut on empty lines.
`C00` on an empty line is a note-off.

**Every effect belongs to the note it is written next to.** The track remembers
nothing: each new note starts clean (no stretch, forwards, full level, centred)
and takes only the command on its own line. Per-line effects (vibrato, slides,
arpeggio...) stop on the next line, though the pitch or volume they moved stays
with that note. Stretch, reverse, level and pan stay with their note until it
ends.

| Letter | Effect | Values | Lasts (until) |
|---|---|---|---|
| `S` | **Time stretch** | `xy` = amount: `00` off, `FF` freeze, otherwise `2^(xy/20)`. `14`=2×, `28`=4×, `3C`=8×, `50`=16×, `78`=64× | note |
| `W` | Stretch window size | `x` 0 (46 ms, punchy) to 4 (740 ms, smooth) | note |
| `0` | Arpeggio | root, `+x`, `+y` semitones, stepping each tick | line |
| `1` | Slide up | `xy`/32 semitones per tick | line |
| `2` | Slide down | `xy`/32 semitones per tick | line |
| `B` | Glide to next note | `x` speed | line |
| `4` | Vibrato | `x` speed, `y` depth | line |
| `7` | Tremolo | `x` speed, `y` depth | line |
| `A` | Volume slide | `x` up, `y` down, per tick | line |
| `L` | Note level | `00`–`FF` | note |
| `8` | Pan | `00` left, `80` centre, `FF` right | note |
| `9` | Sample offset | start `xy`/256 of the way into the slice | note |
| `R` | Retrigger | restart every `x` ticks, `y` fades each hit | line |
| `E` | Note roll | `x` repeats per line, for `y` lines | `y` lines |
| `D` | Note delay | `x` ticks (0–5) | note |
| `C` | Note cut / off | `x` ticks (0–5) | line |
| `F` | Reverse | `00` forward, anything else backwards | note |

### Extra controls

Note roll and time stretch have extra sliders under the command row (a `+` after
the command in the grid, like `S28+`, means a line uses them). Leaving them at
zero gives the plain effect.

**Note roll `E`**: `x` repeats per line, `y` lines, plus
- **Volume step**: change in level per hit, -100% to +100% (negative = decay,
  positive = crescendo).
- **Pitch step**: semitones added per hit, -12 to +12 (a rising or falling roll).
  The pitch returns to normal when the roll ends.
- **Gate**: how much of each hit sounds before it closes, 5% to 100% (0 = full).

**Time stretch `S`**: `xy` amount, plus
- **Window**: 0 = default (or `W`), 1 to 5 = 46 ms to 743 ms. Small keeps
  transients, large gives the washed-out sound.
- **Start position**: where in the slice the stretch reads from, 0 to 100%.
  With `SFF` (freeze) this holds one chosen moment of the sound.
- **Blur**: smears the spectrum, so tones turn into soft clouds.
- **Mono**: 0 = full stereo width, 100 = left and right share their phases
  (a narrow, focused sound).

On a line with no note, changing these adjusts the stretching note (a new
start position jumps there). A new window size applies the next time the
stretch starts.

### Time stretching

`S` is Sound Stretch: the sound is cut into overlapping windows,
each window's spectrum keeps its magnitudes but gets random phases, and the
windows are put back together while the read position moves through the slice
`xy`-times more slowly than the output. Pitch is unchanged, and the result
turns into a smooth, evolving texture rather than a slowed-down copy.

- Put `S28` on a line with a note to stretch that note. The next note starts
  unstretched. `S00` on an empty line turns the stretch off for the sounding note.
- With **LOOP SLICE** on, the stretched sound runs until the next note or a
  cut. With it off, the slice stretches once and ends.
- `SFF` freezes the sound at its current spot, a held drone of that moment.
- Changing `S` while a note plays crossfades between the stretched and normal
  sound.
- The note's pitch still applies, as does `F` for a backwards stretch.
- Small windows (`W0`, `W1`) keep drums recognisable; large ones (`W3`, `W4`)
  give the classic washed-out Paulstretch sound. Slides and vibrato on a
  stretched note move in steps of one window.
- Stretched notes smear their attack by half a window; that is part of the
  sound.

## Effect keys and the wheel
Don't have a Knob? Need a knob? Now you have a knob. CLICK - TURN

*Ctrl+wheel - Changes the Slice

*Shift+wheel - Changes the Note

*Alt+wheel - Changes the Velocity

Keys **1-9** write an effect to the highlighted line: `1` glide, `2` vibrato, `3` arpeggio,
`4` roll, `5` delay, `6` cut, `7` stretch, `8` retrigger, `9` reverse.

**Hold a key and turn the wheel over a cell** to set that effect on the cell under the mouse
and change its first parameter. Click the **wheel button** (while still holding the key) to
step to the next parameter, then turn the wheel again. After the last parameter it comes back
to the first. The footer shows which parameter you are on and its value. Release the key and
the next time it starts from the first parameter again.

| Key | Parameters, in order |
|---|---|
| `1` glide | speed |
| `2` vibrato | speed, depth |
| `3` arpeggio | first note, second note (semitones up) |
| `4` roll | repeats per line, lines, volume step, pitch step, gate |
| `5` delay | ticks |
| `6` cut | ticks |
| `7` stretch | amount, window, start position, blur, mono |
| `8` retrigger | every n ticks, fade per hit |
| `9` reverse | off / on |

Holding a key no longer repeats the effect onto the highlighted line (only the first press
writes it), so the wheel's edits are not overwritten.

## Editing keys

`Delete` or `Backspace` clears the selected cell (the note and its effect).
`Ctrl+C` / `Ctrl+V` copy and paste (below). `1`-`9` write a quick effect.

## Track FX: EQ and multiband compressor

The **TRACK FX** button (top right) opens the effects of the selected track over the
lower part of the window. **Every track has its own settings; nothing is shared**, so
track 1 can have a bass cut while track 4 has a compressor. They are applied to a track
after its sample and effects have played and before the tracks are mixed, and they are
saved with the project. The track dropdown in the panel switches tracks.

- **Graphic EQ**: eight points on a frequency / level graph, a low shelf, six bells and
  a high shelf. Drag a point to move it (Shift: level only, Ctrl: frequency only), use
  the wheel over it to change its width, double-click to flatten it. The curve is the
  real response of the filters. The sliders under the graph set the selected point
  exactly. **EQ ON** switches the whole EQ; a flat EQ costs no processing.
- **Multiband compressor**: four bands split by three crossovers (set the crossover
  frequencies with the sliders above the bands). The bands add back to the original
  exactly when nothing is compressed. Each band has threshold, ratio, attack, release
  and makeup gain, a bypass, and a bar showing how much it is turning the level down.
  Left and right are linked, so the stereo image does not move. **COMPRESSOR ON**
  switches it; it is off by default.
- **RESET EQ** and **RESET COMPRESSOR** put the selected track's settings back to default.

**SATURATION, ECHO, REVERB** is the panel's second page. The signal order is EQ, saturation,
compressor, echo, reverb. Each has its own switch and mix, per track like the rest.

- **Saturation**: a tanh soft clipper with drive, warmth (leans the curve to one side for
  even harmonics), a tone low-pass, mix and output level. It runs at twice the sample rate,
  so the harmonics it makes do not fold back as aliasing (measured: 96 dB down against 16 dB
  for a plain shaper). It adds 15 samples of latency to its own track, with the dry signal
  delayed to match.
- **Echo**: a stereo delay with feedback, a tone control that darkens each repeat, ping-pong,
  and mix. The time is in milliseconds, or, with **SYNC TO LINES**, a number of tracker
  lines (1 to 16), so it follows the tempo.
- **Reverb**: size, damping, pre-delay, width and mix. A classic Schroeder/Freeverb
  design: clear and smooth, not a replica of a hardware plate or hall.
- **Tails**: echo and reverb keep ringing out when you press stop.

**Channel Mode.** Each track can operate in **Stereo** (preserving the original stereo image)
or **Mono** (summing the signal to a centred mono signal).

**Track outputs.** Besides the main output, the plugin has eight more stereo outputs, "Track 1"
to "Track 8", one per track. Each carries its track after volume, mute, solo and all its
effects, but before the master level. The main mix still carries everything. **OWN OUTPUT**
(top of the FX panel) takes the selected track out of the main mix so it is not heard twice
when you route its output into a mixer channel. The status line at the right of the panel
says whether your DAW has switched that output on, and **TEST TONE** plays a one-second tone
on it (and only on it) so you can check the routing without playing the pattern.

In your DAW you route the outputs to channels:

- **Ableton Live**: on a new audio track, set *Audio From* to the track holding the plugin,
  then the second dropdown to the plugin's output ("Track 1" ...).
- **Bitwig**: on a new audio track, choose the track holding the plugin as the input
  source and pick the plugin's output from its submenu.
- **Reaper**: the extra outputs are extra channels (3/4, 5/6 ...) of the plugin's track.
  Give that track 18 channels, then send those channel pairs to other tracks.
- **FL Studio**: in the plugin wrapper's *Processing / Connections* tab, enable the outputs
  and map each to a mixer channel.
- **Cubase, Studio One, Reason, Logic (as a multi-output instrument)**: use the host's
  outputs / routing dialog for the instrument.

DAWs vary: some need the output switched on by hand, and an older Ardour only sees the
first two outputs of a VST3 plugin.

This module (`Source/TrackFx.h`) is separate from the sample engine and has its own tests.

## Oscilloscope

The small scope in the command panel shows the output of the selected track and follows
the track selection. It waits for a rising zero crossing, so a steady tone holds still,
and it flattens when the transport stops.

## Colour themes

The **theme** dropdown (top right) tints the whole interface: Yellow, Blue, Red,
Green, Orange (the original) or White. Panels pick up the colour as an undertone
and the accents take it. The choice is a user preference: it is remembered for
every project and every instance.

## Mute and solo

Each track has **M** (mute) and **S** (solo) buttons. While any track is soloed, only
soloed tracks are heard (and send MIDI); several can be soloed at once. Both are
host parameters, so they can be automated and are saved with the project.

## Clip change mode

The clip selector has two playback modes:

- **Immediate**: selecting a clip switches to it immediately.
- **Quantized**: selecting a clip queues it and the change occurs when the current
  clip reaches its end.

Quantized mode is intended for live performance and seamless pattern changes.

## Automation - Every Parameter within this plugin can be automated in the DAW.

## Mouse

- **Drag notes**: left-click and hold a note and drag it to any line. The entire
  cell moves with it (note, velocity, slice and effect), and destination lines are
  highlighted while dragging.
- **Wheel** over the grid scrolls the lines. **Shift+wheel** changes the note of the
  cell under the mouse and **Ctrl+wheel** its slice.
- **Double-click** any slider to put it back to its starting value (the effect
  sliders go to 0).
- **Drop audio files** (wav, aif, flac, ogg, mp3) onto the window to load them: over a
  track's column they go to that track, anywhere else to the selected track.
  Dropping several files fills the tracks after the one you dropped on.
- **Minimise** (the dash, top right) shrinks the window to the transport strip;
  click it again to restore.
- **ON TOP** (top right, on by default) keeps the plugin window above other
  windows. It only touches a window that holds just this plugin; if your DAW
  docks the plugin inside its main window, that window is left alone.

## Copy and paste

Select a cell in the grid, press **Ctrl+C** to copy it and select another line
(any track) and press **Ctrl+V** to paste. The whole cell comes along: note,
velocity, slice and effect. The slice number is kept within what the destination
track has. The clipboard survives closing the plugin window.

## Undo

FrankensteinTracker2 keeps the last 15 editing actions in its undo history.
Pattern edits, note edits, sample settings, slices and tracker operations can be
undone; older actions are discarded as new actions are added beyond the 15-step
limit.

## Tests

The engine (stretcher and effects) has no JUCE dependency and has its own
tests:

```
g++ -std=c++17 -O2 -I Source Tests/engine_test.cpp -o engine_test && ./engine_test
g++ -std=c++17 -O2 -I Source Tests/fx_test.cpp -o fx_test && ./fx_test
```

## Building on Windows

Requires Visual Studio 2022 and CMake 3.22 or newer. JUCE is fetched
automatically at configure time, so the first build needs a network connection.

```powershell
git clone <your-repository-url>
cd FrankensteinTracker2
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The bundle is created at:

```
build/FrankensteinTracker2_artefacts/Release/VST3/FrankensteinTracker2.vst3
```

Copy the whole `.vst3` folder into `C:\Program Files\Common Files\VST3`, then
rescan plugins in your DAW.

## Sample library

Point the plugin at a folder once and it remembers it, in a settings file under
your per-user application data directory — not inside any project, so a project
moved to another machine does not lose it.

**LIB FOLDER** chooses the folder, **SCAN** rescans it, and the list shows the
audio files in it. Double-click a filename to load it into the selected track.

**SAVE CHOPS** writes the sample and one WAV per slice into a subfolder named
after the sample. The chops are cut at the slice markers you set, so what you
see in the waveform is what lands on disk.

## Known limitations

- Samples are loaded from their file path. If the file moves, the plugin reports
  it as missing rather than reloading it — the library is the way back.
- The library scans its folder when the list is redrawn. A folder with many
  thousands of files will feel sluggish.
- Sample files are limited to 16 million frames.

## Layout

```
Source/
  Shared.h        colours, formatting helpers
  Processor.h/.cpp  audio engine, pattern state, sample library
  Editor.h/.cpp     window, layout and wiring
```

## Licence

MIT.

## Effect keys

Hold a key and turn the wheel over a tracker cell to edit that effect on the cell (the wheel
button steps to the next value). **1** or **X** Extend, **2** vibrato, **3** arpeggio, **4** roll,
**5** delay, **6** cut, **7** time stretch, **8** retrigger, **9** reverse, **U** slide up,
**N** slide down, **T** tremolo, **A** volume slide, **P** pan, **O** sample offset,
**W** stretch window, **L** note level.

**Extend** changes the slice count for that note only (1, 2, 4, 8, 16 or 32), whatever the
sampler's slice count is.

## Moving notes

Left-click a note and drag it to any line or track. The note takes its effect with it, and the cell it left is cleared. Hold **Ctrl** while dropping to copy it instead. The grid scrolls when you drag near the top or bottom edge.

## Undo, mono and the line counter

**Ctrl+Z** undoes pattern edits (notes and effects), up to 15 steps; **Ctrl+Y** (or Ctrl+Shift+Z) redoes. There are also UNDO and REDO buttons beside COPY. In **TRACK FX**, the STEREO / MONO button folds a track's output to mono after all its effects. The LCD counter next to CLEAR PATTERN shows the line being played.

## Clip change and solo

**CLIP CHANGE** (under the clip launcher): *Free* switches clips at once; *Quantized* waits until the clip that is playing has finished. While a quantized change waits, the clip still playing is marked with `>`. The TRACK FX window has a SOLO button for the track it shows.

## Building

GitHub Actions builds the plugin on every push, one workflow per system. Open the Actions tab,
pick the latest run and download the artifact:

| System | Workflow | Artifact |
|---|---|---|
| Windows (x64) | build-windows.yml | FKStracker-VST3 (`FKStracker.vst3`) |
| macOS (Apple Silicon and Intel) | build-macos.yml | FKStracker-macOS-VST3 (zip) |
| Linux (x64) | build-linux.yml | FKStracker-Linux-VST3 (tar.gz) |

Install by copying `FKStracker.vst3` to the system's VST3 folder:
Windows `C:\Program Files\Common Files\VST3`, macOS `/Library/Audio/Plug-Ins/VST3` (or `~/Library/Audio/Plug-Ins/VST3`),
Linux `~/.vst3`. On macOS, files downloaded from the internet are quarantined; run
`xattr -cr FKStracker.vst3` once on the unzipped plugin before the first scan.

To build locally: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --config Release`
(Linux needs JUCE's usual dev packages: ALSA, X11, freetype, fontconfig, GL).
Tests that need no JUCE: `g++ -std=c++17 -O2 -I Source Tests/fx_test.cpp -o fx_test && ./fx_test`
(and `engine_test.cpp` the same way).

## Pan

TRACK FX has a PAN slider in the top row for the track it shows (double-click for centre). Centre leaves the sound untouched; the pan is constant power and is applied after the effects and the mono fold. In the main window the small squares under each track are now marked **M** (mute) and **S** (solo).

## Colour themes

Yellow `#FCBA00`, Blue `#0024F0`, Red `#D12600`, Green `#72D600`, Orange `#FF5900` (default), White `#D4FFFB`. The theme colour is used exactly for the main accent; the panels, text and the track colours are derived from it.

The logo in the top left takes the colour of the theme.
