# openClapper

Pitched, four-layer clap synthesizer instrument plugin. Combines a multi-hand pre-clap flam, a MIDI-tuned resonant body, a shaped noise tail, and a transient layer with built-in effects, MIDI roll triggers, and multi-output routing.

[Download latest release](https://github.com/alanmarcero/openClapper/releases/latest) | [Install with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager/releases/latest) | [All plugins](https://alanmarcero.com/plugins)

![openClapper](docs/screenshots/preview.png)

## Features and controls

openClapper is a 24-voice polyphonic drum synthesizer that reports 64 samples of latency from its lookahead brickwall limiter (or 0 samples when Zero-Latency mode is enabled in Setup). The interface is organized into four pages: Clap, Layers, Effects, and MIDI.

| Section | Controls and behavior |
| --- | --- |
| Pre-clap flam | 1 to 5 micro-bursts constrained within 5 ms by default (or up to 16 staggered ensemble hands with `Pre-Clap Crowd` and 0 to 85 ms pre-beat lead-in with `Pre-Clap Shift`), spacing (0 to 5 ms), burst decay (2 to 35 ms), timing/pitch humanize (0% to 100%), pan spread (0% to 100%), and level |
| Tuned body | Coupled modal palm resonator tuned to the incoming MIDI note with key tracking (0% to 100%) around C3 (MIDI 60), resonance Q (0.5 to 12.0), decay (15 to 1200 ms), pitch sweep (-24 to +24 st over 3 to 600 ms), dual-cavity `Body Formant` (-100% to +100%), HPF/LPF, Impact punch (0% to 100%), and level |
| Noise tail | Five textures (White, Pink with independent stereo filters, Velvet, Lo-Fi on a shared 12 kHz clock, and Granular), attack (0 to 5 ms), hold (0 to 90 ms), decay (20 to 2200 ms), decay curve (-100% to +100%), HPF/LPF, pitched Noise tone resonance, stereo width (0% to 200%), and level |
| Transient | Four click shapes (Needle, Crack, Thump, Snap), frequency (1 to 12 kHz), decay (0.2 to 20 ms), and level |
| Effects | Oversampled/ADAA distortion (Tape, Tube, Hard Clip, Wavefold with drive, tone, mix), stereo compressor (threshold, 1:1 to 20:1 ratio, attack, release, makeup, mix), gated stereo reverb (size, 50 to 2500 ms decay, damping, 0 to 1400 ms gate, mix), tempo-synced dotted-sixteenth echo (138 BPM fallback), and host-synced reverse swell (Off, Beat End, Beat 4 Auto, 1/2 Beat, 1/4 Beat) |
| Output | 3-band stereo EQ (low shelf, mid peak, high shelf, +/-12 dB with note-snapped frequency bands), stereo width (0% to 200%), output gain (-36 to +12 dB), peak and gain-reduction meter, and brickwall limiter (ceiling -12 to 0 dB, release 5 to 100 ms, 64-sample lookahead) |
| MIDI and performance | One-shot mode or Hold notes ADSR (attack/decay 0 to 10 s, sustain 0% to 100%, release 0 to 20 s), key and velocity trigger zones, choke groups 0-16, host-synced Roll & fill (1/8, 1/16, 1/32, 1/16 triplet, 1 to 32 hits), and per-layer mute, solo, and velocity response (0% to 200% on Body, Noise, and Transient) |

Additional workflow and routing features:

- Multi-output bus layout provides the main stereo Output plus four auxiliary stereo buses (Body, Noise, Transient, Pre-clap) tapped before shared effects and stereo width.
- Lock in renders the current clap hit into an internal buffer and plays back that frozen sample until toggled off.
- Drag WAV exports the current clap directly into a DAW track or folder. Audition C3 previews the sound from any page.
- 88 read-only factory presets span 13 styles (16 Uplifting, 8 each in Rolling, Progressive, Psy, Tech, and Classic, plus 32 calibrated presets across House, Pop, Dubstep, Synthwave, Crowd, World, and Pre-Shifted), alongside a Patch Library browser and Setup / Extended Settings. User presets save, rename, delete, search, and favorite under `~/Documents/Alan Marcero/openClapper/Presets`.
- Undo/Redo (Cmd/Ctrl+Z, Shift+Cmd/Ctrl+Z) and A/B compare slots with copy actions.
- Right-click (or Alt-click) any parameter control to assign MIDI CC 0-127, open the Value submenu, or toggle Lock Param across preset loads. Default MIDI CCs remain supported when unmapped: CC 7 (master volume), CC 74 (noise brightness), CC 120 (all sound off), CC 121 (reset controllers), and CC 123 (all notes off).
- Fixed-aspect resizable editor window with session-saved scale and beat-synced hand indicator.

## Screenshots

Layers view:

![openClapper Layers view](assets/openClapper-screenshot-advanced.png)

Effects view:

![openClapper Effects view](assets/openClapper-effects.png)

MIDI and envelope view:

![openClapper MIDI and envelope view](assets/openClapper-performance.png)

## Installation

Recommended: install and keep the plugin updated with [OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager/releases/latest).

Manual install (Windows x64):

1. Download `openClapper-Windows.zip` from the [latest release](https://github.com/alanmarcero/openClapper/releases/latest).
2. Extract the formats you use:
   - VST3: copy `openClapper.vst3` to `C:\Program Files\Common Files\VST3`.
   - CLAP: copy `openClapper.clap` to `C:\Program Files\Common Files\CLAP`.
   - LV2: copy `openClapper.lv2` to `C:\Program Files\Common Files\LV2`.
   - Standalone: run `openClapper.exe` from any folder.
3. Rescan plugins in your DAW.

Standard plugin folders on other platforms (when using custom builds):

- macOS VST3: `~/Library/Audio/Plug-Ins/VST3` or `/Library/Audio/Plug-Ins/VST3`
- macOS AU: `~/Library/Audio/Plug-Ins/Components` or `/Library/Audio/Plug-Ins/Components`
- macOS LV2: `~/Library/Audio/Plug-Ins/LV2` or `/Library/Audio/Plug-Ins/LV2`
- Linux VST3 / LV2: `~/.vst3` and `~/.lv2`

## Formats and platforms

`CMakeLists.txt` defines the following JUCE plugin targets:

| Platform | Target formats |
| --- | --- |
| macOS | VST3, AU, CLAP, LV2, Standalone |
| Windows | VST3, CLAP, LV2, Standalone |
| Linux | VST3, CLAP, LV2, Standalone |

Beta status: all plugins in this collection are in beta and may change substantially between releases. Prebuilt GitHub releases currently ship Windows x64 binaries (`openClapper-Windows.zip` with VST3, CLAP, LV2, and Standalone). Prebuilt macOS and Linux packages are not kept up to date yet; build from source on those platforms if needed.

## Build from source

Requirements: CMake 3.22 or newer, a C++20 compiler, and Git (CMake fetches JUCE 8.0.9 and Catch2 v3.9.1 automatically via `FetchContent`). On Linux, install the standard JUCE X11, ALSA, and FreeType development libraries.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build --output-on-failure
```

On Windows or other multi-config generators, pass `-C Release` to `ctest`:

```bash
ctest --test-dir build -C Release --output-on-failure
```

CMake options: `-DOC_BUILD_PLUGIN=OFF` builds only the core DSP library and unit tests; `-DOC_BUILD_TESTS=OFF` skips Catch2 and test targets.

## License

GNU Affero General Public License v3.0 (AGPL-3.0). See [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md). JUCE remains under its own license.
