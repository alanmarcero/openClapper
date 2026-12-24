# Changelog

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
