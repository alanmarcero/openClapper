# Changelog

## v3.15.0

- Rebuilt the factory preset bank to 128 sample-calibrated claps emphasizing Club, Trance, Uplifting, and Psy styles across `Uplifting`, `Trance`, `Club`, `Psy`, `Progressive`, `Pre-Shifted`, `Crowd & Ensemble`, and `Classic Trance`, matched against real drum samples and exercising `Pre-Clap Shift`, `Pre-Clap Crowd` (up to 16 hands), dual-cavity `Body Formant`, `Granular` noise, and `Snap` transients throughout the bank.

## v3.14.0

- Refined `Body Formant` dual-cavity palm resonances (`870-2350 Hz` cupped and flat palm formants) to cross-fade down 340 Hz and 440 Hz chest knock as formant shifts engage, keeping 0% neutral behavior bit-identical.
- Expanded the factory preset bank from 56 to 88 claps across `House`, `Pop`, `Dubstep`, `Synthwave`, `Crowd`, `World`, and `Pre-Shifted` categories showcasing `Pre-Clap Shift`, `Pre-Clap Crowd` (up to 16 hands), `Body Formant`, `Granular` noise, and `Snap` transients while keeping slots 0-55 unchanged.

## v3.13.9

- Cut real-time audio CPU demand by more than 2.4x under 24-voice polyphonic load, over 3x in musical backbeat/buildup grooves, and 12x at idle at 64-sample ASIO buffer sizes: refactored `ClapEngine` to voice-outer 64-sample sub-span processing with active-voice bitmasks, vectorized stereo noise, pre-clap, and body biquad cascades with 2-lane SSE2, replaced `DistortionShaper` and `ImpactSaturator` transcendental calls with a 512-knot cubic `LogCoshTable` and unrolled `Li2` Tape ADAA2 evaluation, added silent/settled bypasses across distortion, reverb, EQ, compressor, true-peak limiter FIR/window stages, and finished one-shot voice tails, cached raw parameter atomic pointers and MIDI CC masks, and enabled `ClangCL` `-O3` on Windows builds.
- Added `Pre-Clap Shift` (0 to 85 ms pre-beat flam and aspirated scoop lead-in), `Pre-Clap Crowd` (up to 16 staggered ensemble hands), `Body Formant` (-100% to +100% cupped/flat palm cavity resonance), `Granular` noise texture, and `Snap` transient mode.

## v3.13.8

- C3 (MIDI 60) now plays the designed clap, and key tracking transposes other notes from C3. The base note was A4 (MIDI 69), so C3 played the clap nine semitones low.
- Audition, `Drag WAV`, and the waveform preview play C3. The button reads `Audition C3`.
- Key range note names follow the DAW convention where MIDI 60 is C3.

## v3.13.7

- Moved the version label from the top-left header into the bottom-right of the docked hover info bar, clear of hover text and the resize grip.

## v3.13.6

- Raised polyphony from 8 to 24 voices while preserving choke-group behavior and single-voice gain.
- Excluded `python`, `python3`, and `pythonw` helper hosts from overwriting the last-session state file.
- Verified the Windows VST3 binary exists and is non-empty before `pluginval` validation and packaging in CI.

## v3.13.5

- Connected live MIDI CC overrides into the clap waveform preview, added chromatic note-name parsing on key range controls, and fixed `Cb2`/`B#1` enharmonic octave-crossing note entry.
- Guarded toolbar, tab, preset, audition, and `Drag WAV` buttons against right-click and Alt-click activation, widened `Auto-Audition` in the Patch Browser, and refreshed README screenshots.
- Direct value entry pre-fills and parses formatted dB and unit values (`0` sets `0.0 dB`), and resetting to default clears active MIDI CC overrides.

## v3.13.4

- Mid EQ reaches A6 (1760 Hz) and High EQ reaches A9 (14080 Hz), so all 56 factory presets play their stored EQ frequencies without clamping. Mid EQ stopped at A5 (880 Hz) and High EQ stopped at A8 (7040 Hz).

## v3.13.3

- The drive tone keeps its corner frequency at every sample rate. Its corner moved from 1.35 kHz at 44.1 kHz to 5.9 kHz at 192 kHz.
- The drive mix keeps its 48 kHz tone at 88.2 kHz and above. At 96 and 192 kHz program 0 was 0.6 to 0.7 dB louder, and the band from 6 to 10 kHz was up to 4 dB louder.
- The click keeps its 48 kHz onset peak and energy at 88.2 kHz and above. At 192 kHz the onset peak was up to 12 dB higher.

## v3.13.2

- Notes released while the host bypasses openClapper stop. A Full ADSR clap kept sounding after bypass ended.
- A reversed clap ends on the beat. A clap shorter than the sync window swelled early and quietly.
- pluginval, auval and the VST3 test host no longer write the last-session file.
- Switch parameters restore as fully on or off when a session loads.
- The README screenshots show the current editor.
- Standalone crash recovery reads the settings file the app writes.
- Program 0 keeps its level and tone at 96 and 192 kHz. At 96 kHz the first hit was a loud low tone, and at 192 kHz the clap went silent after 100 ms.
- Choked and stolen claps fade out over 3 ms instead of stopping in one sample.
- EQ note entry keeps the octave when an accidental crosses it: Cb2 is B1 and B#1 is C2.
- The high shelf reaches A6 (1760 Hz).
- A dragged WAV starts on the hit, and with Zero Latency on a locked hit plays on time. The WAV started with 64 silent samples, and the locked hit played 64 samples late.
- The README calls the echo a dotted sixteenth, the time it plays.
- Extended Settings hides the tuning file and Reset to 12-TET buttons, which did nothing in openClapper.
- Output gain and MIDI volume changes ramp over 5 ms instead of stepping, so a CC 7 move does not click.
- The Settings Guide lists the file types that drag and drop imports (.oclpreset, .xml, .fxp, .zip), the WAV toolbar button, and Esc as a close key.
- The reported tail covers the echo at slow tempos, so offline bounces keep the last repeats. At 40 BPM the tail ended while the echo was at -37 dBFS.
- Extended Settings hides the controls that openClapper does not use, and the Post-FX tab.

## v3.13.1

- Adds an app icon to the Windows and macOS builds.
- Fixes the Windows build by defining `NOMINMAX` and `NOGDI` before `windows.h`.

## v3.13.0

- Adds zero-latency mode, CLAP plugin format, extended settings, patch library, and MIDI fixes.
- Preserves locked master section across state/preset recall, guards aux bus bounds, fixes temp WAV overwrite, and fixes Linux standalone config path.

## v3.12.9

- Unifies parameter locking across all parameters under a single Right/Alt-click `Lock Param` menu item (checked when enabled) and removes separate lock icons and section locks.
- Adds a Value submenu alongside MIDI CC in knob/control right-click menus.

## v3.12.8

- Schedules triggered clap repeats on the host grid.
- Adds right-click MIDI CC parameter assignments saved with the session.

## v3.12.7

- Caps `locked_wav` Base64 size, byte size, channel count, sample rate, and frame count before decoding and allocating frozen hit buffers.

## v3.12.6

- Keeps the Noise tone slider on the Layers page so the texture menu and the other sliders stay full size.

## v3.12.5

- Adds a Noise tone slider that gives the noise layer a pitched resonance, stored on every factory preset.
- Right-click an EQ note to pick a note in that band.

## v3.12.4

- Aligns the clap editor scale, echo, hit freeze, EQ naming, and shared drum-synth layout.
- Aligns the JUCE 8 license and hardens CI.

## v3.12.3

- **Note-Snapped EQ:** Snap all three EQ bands to chromatic notes (A-G with sharps) across two-octave ranges (`E1` to `E3`, `B4` to `B6`, `A#7` to `A#9`), matching OpenKicker's EQ design and behavior.

## v3.12.2

- **Parameter Locking:** Add per-parameter locking across every plugin parameter, persisted in session state and preserved across preset loads and randomization.

## v3.12.1

- **UI & Suite Fixes:** UI polish, named keyboard-ready padlocks, unit formatting and typed-value entry, per-slot A/B undo, inline preset confirms, 40x40 preset steppers, and screen-reader titles.

## v3.12.0

- **Micro-Crowd Doubler:** Randomizes 0.8–4.5 ms taps per MIDI hit with dispersive allpasses.
- **Flam Bursts:** Uncorrelated per-hand noise streams with equal-power panning.
- **Stereo Body:** Wide detuned stereo knock bloom and chest thump.
- **Palm-Cavity Resonators:** Coupled 2-pole modal resonators decoupling decay time from bandwidth.
- **True Velvet Noise:** Jittered grid regularity with a flat spectrum across sample rates.
- **Gabor Transients:** Minimum-phase Gabor chirps for Needle and Crack transients without IIR smear.
- **ImpactPunch:** Fast 2 ms log-domain transient compression with oversampled ADAA saturation.
- **GatedStereoReverb:** Eliminates comb pitch warble and tracks exact RT60 with HF damping.
- **SlapbackDelay:** 4-point Hermite interpolation, smooth tempo glide, and 150 Hz–6.5 kHz bandpass ADAA feedback.
- **DistortionShaper & BrickwallLimiter:** 4x oversampled DC-blocked ADAA2 waveshaping and 64-sample true-peak lookahead limiting that preserves pre-clap flams.
