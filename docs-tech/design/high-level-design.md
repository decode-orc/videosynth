# **VideoSynth**

**Technical Design Specification**

---

## **Table of Contents**

1. [Overview](#overview)
2. [Core Requirements](#core-requirements)
3. [Architecture Overview](#architecture-overview)
4. [Generation Stage](#generation-stage)
5. [Output Stage](#output-stage)
6. [PAL and NTSC Analogue Specifications](#pal-and-ntsc-analogue-specifications)
  - [6.1. Signal Levels](#61-signal-levels)
  - [6.2. Half-Line Element Definitions](#62-half-line-element-definitions)
  - [6.3. PAL Non-Visible Line Structures](#63-pal-non-visible-line-structures)
  - [6.4. NTSC Non-Visible Line Structures](#64-ntsc-non-visible-line-structures)
7. [YAML Project File Specification](#yaml-project-file-specification)
8. [Section Types](#section-types)
  - [8.1. Frame-Based Sections](#81-frame-based-sections)
  - [8.2. Line Injections](#82-line-injections)
9. [Field and Line Handling](#field-and-line-handling)
10. [4fsc Sampling and Subcarrier Locking](#4fsc-sampling-and-subcarrier-locking)
11. [VBI Line Allocation](#vbi-line-allocation)
12. [Implementation Pipeline](#implementation-pipeline)
13. [Error Handling and Validation](#error-handling-and-validation)
14. [CLI Interface](#cli-interface)
15. [Build and Packaging](#build-and-packaging)
16. [Directory Structure](#directory-structure)
17. [Future Requirements](#future-requirements)
18. [Appendix: References](#appendix-references)

---

---

## **1. Overview**

### **Specification Cross-Check (Section 1)**

- This section is a product-summary section; normative technical detail is expanded and clause-traced in Sections 2-13.
- PAL/NTSC studio-signal scope aligns with [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md) (Scope and Part A/Part B) and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §1.1.
- Laserdisc feature scope aligns with [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1/§10 and [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1/§10.
- VITC scope aligns with [IEC 60461:2010](../analogue-video-specifications/docs/video_metadata/IEC-60461-2010-Time-and-control-code/IEC-60461-2010-Time-and-control-code.md) Clause 9 (vertical interval application).

### **Purpose**

**VideoSynth** is a **C++17 application** designed to generate **PAL or NTSC video signals** in the **CVBS file format**. It adheres closely to the **analogue video standards** and is built for **video engineers and media preservation professionals**.

### **Key Features**

- **Time-based signal generation** for PAL and NTSC, closely following analogue standards.
- Support for multiple sample rates: **4fsc**, **20MSPS**, **40MSPS**, or custom.
- **Frame-based content** from:
  - Progressive sources: EXR stills and MKV/MP4 video, validated for raster and frame rate and colour-normalised to BT.601 studio swing.
- **Line-based injections** for VBI content:
  - **VITS** (Vertical Interval Test Signals).
  - **Laserdisc biphase encoding** (IEC 60856/60857).
  - **VITC** (Vertical Interval Timecode, SMPTE 12M) is a planned injection type: the YAML schema accepts `type: vitc`, but the validator rejects it as not implemented.
- **Per-section noise injection**: two-component Gaussian noise model (floor + proportional) targeting orc-gui Black PSNR and White SNR metrics, with an optional spectrum shape and an optional shared (pressing) layer keyed by disc position.
- **Pressing channel impairments**: a project-level `channel:` block applied to whole frames between generation and noise: the PAL FM-beat herringbone, a readout edge smear and a band-limited sub-sample timing offset.
- **Capture chroma error**: a project-level `chroma_error:` block applying a chroma gain and phase error, with optional per-line Gaussian jitter, to picture chroma only, after the channel and before noise.
- **Line timing error**: a project-level `line_timing:` block shifting each picture line's active window by the residual timing error a time-base corrector leaves (per-line AR(1) shift, field offset and velocity slope), with a capture layer and an optional disc-keyed pressing layer, after the chroma error and before noise.
- **Per-section dropout injection**: physical-tape and optical-disc dropout simulation (random surface dropouts and persistent scratch dropouts) with automatic sidecar generation conformant to the [Dropout Extension Format](../cvbs-file-format-specification/docs/extensions/dropout-extension-format.md) (schema version 5). Each type can be unflagged (applied, but absent from the sidecar) and disc-anchored (keyed by disc position, a pressing defect).
- **Video band limit**: every painted picture line and every OSD overlay is low-passed to the standard's nominal video bandwidth (`VideoBandLimiter`), so no picture transition is faster than the system carries.
- **Per-section luma bandwidth limit**: an optional Kaiser-windowed-sinc low-pass on the active picture luma, applied as it is painted.
- **Per-section picture mapping**: an optional band-limited (polyphase Kaiser-windowed-sinc) source-to-4fsc horizontal mapping, and PAL/PAL-M `chroma_line_sign` regions whose U or V follows the V-switch (PAL decoder-stress elements).
- **Picture truth output**: an optional planar float32 Y/U/V (SECAM Y/D′R/D′B) file of the component picture that went into the modulator, taken before any impairment.

### **Target Users**

- Video engineers.
- Video media preservation developers and engineers.

### **Implementation Details**

- **Language**: C++17.
- **Build System**: Nix.
- **Logging**: [spdlog](https://github.com/gabime/spdlog).
- **Sample Rate Conversion**: in-house linear resampling in the output stage (raw presets only); no external resampler library.
- **Testing**: [Google Test](https://github.com/google/googletest).

---

---

## **2. Core Requirements**

### **Specification Cross-Check (Section 2)**

- `525`/`625` lines per frame and nominal field rates are sourced from [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Annex 1, Table 1 (items 1-2), and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §1.1 and §11.3.
- NTSC subcarrier `3.579545 MHz` is sourced from [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §11.1 and [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Table 2 item 2.11(a).
- PAL subcarrier `4.43361875 MHz` is sourced from [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Table 2 item 2.11(a).
- `4fsc` sample-rate values are sourced from [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §3.1/§3.4 (NTSC, 14.31818 MHz) and [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) §1.1.1 (PAL, 17.734475 MHz).

### **Supported Standards**

All timing, signal levels, and encoding parameters for **PAL** and **NTSC** are defined in the following specifications:

- [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md): Conventional Television Systems.
- [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md): Composite Video Signal Characteristics.
- [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md): Composite Analog Video Signal for NTSC.
- [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md): Bit-Parallel Digital Interface for NTSC.
- [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md): 625-Line Digital PAL Interfaces.

### **PAL/NTSC Variant Scope (Normative for this Specification)**

To avoid ambiguity, this specification uses **PAL** and **NTSC** with the following fixed meanings:

- **PAL** means the **625/50 PAL family with 4.43361875 MHz subcarrier** (PAL-B/G/H/I timing family in baseband composite terms).
- **NTSC** means **NTSC-M 525/59.94 with 3.579545 MHz subcarrier** as defined by SMPTE 170M.
- **SECAM** means **625/50 SECAM** with frequency-modulated chrominance on $f_{OR}$ = 4.40625 MHz / $f_{OB}$ = 4.25 MHz as defined by ITU-R BT.1700 Annex 1 Part C.

The following are **out of scope** for this specification unless explicitly added in a future revision:

- PAL-N, PAL-60, NTSC 4.43, and other variants outside 625/50 PAL, 625/50 SECAM and NTSC-M (PAL-M — 525/59.94 with the System M line structure and 3.575611 MHz subcarrier — **is** supported; see also [SECAM Chroma Encoding Model](#secam-chroma-encoding-model)). MESECAM is a videotape recording method whose decoded baseband output is SECAM, so it needs no preset of its own.
- RF transmission/channel-plan differences (for example PAL-I RF sound spacing), because this document defines **baseband CVBS generation** rather than broadcast RF modulation.

Practical interpretation:

- If a user asks for "PAL-I", VideoSynth uses the same baseband 625/50 PAL composite timing and levels defined here; PAL-I-specific RF-layer differences are not modeled.


| **Standard** | **Accepted Frame-Based Source Dimensions** | **Frame Rate** | **Field Rate** | **Colour Subcarrier** | **Lines/Frame** | **Reference**   |
| ------------ | ------------------------------------------- | -------------- | -------------- | --------------------- | --------------- | --------------- |
| PAL (625/50 family) | 720x576 | 25 fps         | 50 Hz          | 4.43361875 MHz        | 625             | ITU-R BT.470-6  |
| NTSC-M (525/59.94)  | 720x486 | ~29.97 fps     | ~59.94 Hz      | 3.579545 MHz          | 525             | SMPTE 170M-2004 |
| SECAM (625/50)      | 720x576 | 25 fps         | 50 Hz          | 4.40625 / 4.25 MHz (FM) | 625           | ITU-R BT.1700 Annex 1 Part C |

For file-based frame sources, ingestion is strict and fail-closed: only the exact supported raster for the selected standard is accepted.


### **Output Modes**

Current implementation status:

- **Locked**: Implemented. The runtime requires `signal_state_preset: STANDARD_STABLE_LOCKED` for PAL, NTSC and PAL-M.
- **Unlocked**: Implemented for SECAM only. SECAM chroma is frequency modulated and the CVBS File Format Specification v1.7.0 defines no Sc/H convention for it, so generated SECAM output (time-base stable at the standard rate) is declared `STANDARD_STABLE_UNLOCKED`, and that is the only state accepted for SECAM. Unlocked output for the quadrature standards is target design only.

### **Sample Rates**


Current implementation status:

- **4fsc**: Implemented for all standards. Generation always runs on the 4fsc lattice.
- **Raw 28 / 40 MSPS output**: Implemented as output encodings only (`RAW_S16_28M`, `RAW_S16_40M`): the output stage linearly resamples each whole 4fsc frame to the raw preset's frame span before encoding.
- **20MSPS / Custom**: Design targets only; not implemented in the current runtime.
- The current validator and output path accept `CVBS_U10_4FSC`, `CVBS_U16_4FSC`, `CVBS_TPG21_4FSC`, `CVBS_S16_4FSC`, `RAW_S16_28M`, and `RAW_S16_40M`. The 4fsc encodings remain locked to the 4fsc lattice, while raw encodings are resampled by the output stage. `CVBS_S16_4FSC` and the raw presets carry sub-sync excursions (needed for the full PAL pilot-burst trough); the other presets clip at the legal-code floor, and the validator warns when the pilot burst is enabled with one of them.


| **Sample Rate** | **PAL (Hz)** | **NTSC (Hz)** | **Notes**                        |
| --------------- | ------------ | ------------- | -------------------------------- |
| 4fsc            | 17,734,475   | 14,318,180    | Locked to subcarrier (optional). |
| 20MSPS          | 20,000,000   | 20,000,000    | Oversampling.                    |
| 40MSPS          | 40,000,000   | 40,000,000    | Oversampling.                    |
| Custom          | User-defined | User-defined  | Must be > 4fsc.                  |

At `4fsc`, NTSC frame cadence is orthogonal (`910 x 525 = 477,750` samples/frame) and PAL-M is orthogonal at `909 x 525 = 477,225`. PAL (and SECAM, which shares its storage lattice) is non-orthogonal at `4fsc`: EBU Tech. 3280-E §1.2 gives `1135.0064` samples/line and `709,379` samples/frame. Where 0H falls in those samples is set out in [4fsc Horizontal Timing](#4fsc-horizontal-timing).

#### **4fsc Horizontal Timing**

The CVBS File Format Specification v1.8.0 (Stored Frame and Line Origin; presets `PAL` and `SECAM`) fixes where 0H lies in the stored samples. The implementation follows it on every standard. decode-orc's model of the same lattice (issue #369) is used as a check, not as the definition.

- **0H origin.** The frame's first stored sample is the first sampling instant after 0H of frame line 1. Where 0H falls inside that sample period, *z* = `ZeroHOffsetSamples`, is fixed by each standard's 0° Sc/H sampling phase. On PAL and SECAM, EBU Tech. 3280-E §1.2 puts 0H midway between two samples, *z* = −0.5; PAL-M has no 4fsc interface standard and follows PAL. On NTSC, SMPTE 244M-2003 requires 0° SC/H (0H on a zero crossing of the burst-locked sine, §3.2) and sampling along the I and Q axes (§3.1): the first sample after 0H is the −Q sample, 57° of subcarrier on, so *z* = −57/90 ≈ −0.633 (Table 5's sync and burst codes agree). The CVBS spec's informational note that 0H always falls midway holds for PAL only; its normative text leaves *z* to the preset's sampling phase. Sync edges are drawn at their nominal time after 0H. Every other feature placed as a time *T* after 0H (burst gate, active window, BT.601 *t*₀, biphase/FM/VITS start times, OSD) is drawn at its whole-sample position counted from the 0H-relative render's first sample, so it lies −*z* sample after its nominal time. That offset is the sampling phase, not an error.
- **Sync edges.** Every falling and rising sync edge (horizontal, equalising, broad and the mid-line pulses) is drawn with `ShapedPulseLevel` evaluated at a fractional position, so its half-amplitude point is at the pulse's nominal time + *z*. Pulse widths are nominal between half-amplitude points (BT.1700, SMPTE 170M). The pilot-burst gate moves with the sync. The part of a line-start edge that falls before 0H is a fixed lead-in, added into the previous storage line's front porch; for line 1 that is the same frame's last line, because the edge is identical in every frame.
- **Colour burst.** The burst start and duration are measured between the half-amplitude points of its envelope (BT.470-6 Table 2 items 2.14g/h; SMPTE 170M-2004 Table 2; IEC 60857 §9.1.2): start 5.3 µs (M/NTSC), 5.6 µs (B,G,H,I/PAL) or 5.8 µs (M/PAL) after 0H, and duration 9 cycles (M/NTSC, M/PAL) or 10 cycles (PAL). `ShapedGateEnvelope` puts both 300 ns envelope ramps inside the gate, so `BurstStartSamples` opens the gate (ramp − 1)/2 samples before the half-amplitude start, and `BurstEndSamples` closes it a full ramp later than the nominal duration, so the half-amplitude points are exactly that many cycles apart. The half-amplitude start is at a whole sample, like the other features timed from 0H.
- **Storage layout.** Storage lines are `1135` samples on PAL and SECAM, except lines 313 and 625, which carry two extra samples each (`1137`), so `625 x 1135 + 4 = 709,379` (`BuildLineSampleCounts`). This matches decode-orc's `kPalExtraSampleLines`; the spec does not constrain which samples a stored line holds. NTSC lines are `910` and PAL-M lines `909` samples.
- **Lattice delay *d*ₖ.** On the PAL lattice 0H of frame line *k* (0-based) falls `k x 709379 / 625` samples after 0H of line 0. `LatticeLineDelay` gives the part of that beyond the storage line's first sample: *d*ₖ = `4k/625` for *k* ≤ 312 and `(4k − 1250)/625` for *k* ≥ 313, so `0 ≤ dₖ < 2`; storage offset + *d*ₖ is exact. 0H of storage line *k* is therefore `z + dₖ` samples after its first sample. *d*ₖ is 0 on NTSC and PAL-M, whose lines are a whole number of samples. No line has 0H at a fixed sample position on PAL: it moves by 4/625 sample per line, reaching 1.997 samples on line 313.
- **Line delay.** The generator renders each line relative to its own 0H, then `LatticeLineShifter` delays the whole finished line (Y and C) by *d*ₖ with `TimingOffsetFilter`'s 32-tap Kaiser-windowed sinc, and adds the lead-in, and anything else that reaches past the line's ends, into the neighbouring storage lines. Each line reads only its own render, padded with blanking guard samples, so no line leaks into its neighbour. Picture content is band-limited first ([Video band limit](#responsibilities)), so the delay reproduces it without aliasing. Each cached frame template holds its render and its lattice planes; a frame with VBI or OSD patches re-delays only the lines they change, with the same result as delaying the whole frame.
- **Lattice-locked carriers.** The PAL and PAL-M colour subcarrier (burst and picture chroma) and the PAL LaserDisc pilot are tied to absolute time, not to 0H. They are rendered with their phase advanced by ω·*d*ₖ (π/2 per sample of *d*ₖ for the subcarrier), so after the delay they land on the lattice and the carrier phase at any stored sample is still set by that sample's absolute index.
- **SECAM exception.** SECAM chroma is an FM carrier with a defined phase at every 0H, so it is 0H-locked: it is delayed with its line and gets no phase advance.
- **Sc/H.** `SubcarrierAnchorRad` puts disc frame 0 at 0° Sc/H against the corrected 0H: π/4 on PAL and PAL-M (EBU Tech. 3280-E §1.1.1), and 3π/4 − (π/2)·*z* = 192° on NTSC, so 0H of line 10 in colour frame A is a positive-going zero crossing of the burst-locked sine (SMPTE 170M-2004 §13.2) and the samples fall on the I and Q axes, with stored sample 125 of stored line 9 a +I sample (SMPTE 244M-2003 §3.1, §4.1.2). The anchors come from the standards, not from a decoder. See [PAL Chroma Encoding Model](#pal-chroma-encoding-model).
- **Picture truth.** The truth stays 0H-relative: it is read from the render before the delay, and row sample *j* is the render's sample `first_sample` + *j*, which lies `first_sample` + *j* − *z* samples after 0H. Decoders return 0H-relative pictures, so this is the useful frame of reference. The truth bytes and schema are unchanged.
- **Stages after generation.** Stages that work on stored picture positions add *d*ₖ. The picture and burst line windows (`BuildPictureLineWindows`, `BuildBurstLineWindows`, used by the chroma error, the line timing error and the FM beat) move by *d*ₖ rounded to a whole sample. The line timing slope pivots about the active-line centre after the line's exact lattice 0H. The GUI preview starts each raster row and scope trace round(*d*ₖ) into its storage line, so sync lines up vertically. Biphase/FM codes, VITS and OSD are drawn on the 0H-relative render and are delayed with their lines. The dropout stage's picture range is whole lines and needs no correction.
- **Output format.** No `.cvbs`/`.meta` schema or `user_version` change.


---

---

## **3. Architecture Overview**

### **Specification Cross-Check (Section 3)**

- The current implementation uses a sampled-domain split: frame-scoped CVBS-domain Y/C synthesis directly on the `4fsc` lattice, followed by composite quantisation and file output. This remains consistent with composite-signal decomposition in [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §3, §7-§10 and [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md) Part A/Part B, but it is not a continuous-time then sampled split.
- Independent luma/chroma generation with later composition maps to luminance/chrominance model definitions in [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §6-§10 and [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Table 2 item 2.5.

VideoSynth currently follows a **seven-stage sampled-domain architecture**:

1. **[Generation Stage](#generation-stage)**: Synthesizes **4fsc-discrete fixed-point mV representations** of **luma (Y)** and **chroma (C)** for complete frame batches.
2. **Channel Stage** (`ChannelStage`): Applies the optional project-level `channel:` impairments of the pressing to whole frames, in order: the PAL FM-beat herringbone (`FmBeatModel`), added to picture luma; the readout edge smear (`ApplyEdgeSmear`), a one-pole low-pass of a fraction of Y and C; and the sub-sample timing offset (`TimingOffsetFilter`), a band-limited circular delay of Y and C. A no-op, leaving the buffers bit-identical, when the block is absent or every configured impairment is the identity.
3. **Chroma Error Stage** (`ChromaErrorStage`): Applies the optional project-level `chroma_error:` gain and phase error of one capture to picture chroma (the active window of active picture lines; burst, VITS and VBI lines untouched), using a Hilbert-transformer quadrature: `C ← g·(C·cos θ − Ĉ·sin θ)`, with optional per-line Gaussian jitter of θ and g. A no-op, leaving the buffer bit-identical, when the block is absent or is the identity.
4. **Line Timing Stage** (`LineTimingStage`): Applies the optional project-level `line_timing:` per-line timing error left after time-base correction to the active window of picture lines (sync, burst, VBI and VITS lines untouched; with `include_burst`, each picture line's burst window in C as well). Each layer draws per field a Gaussian field offset plus two stationary AR(1) processes along the field's lines (shift and slope, correlation `line_correlation`); sample `n` is read at `n − d(n)`, `d(n) = shift + slope·(n − c)/(W/2)`, through a band-limited `VariableDelayInterpolator` (32-tap Kaiser-windowed sinc, 512 tabulated phases) on Y and C alike. The capture layer is keyed by (seed, output frame), the shared layer by (seed, disc frame) in its own seed domain; the two add. A no-op, leaving the buffers bit-identical, when the block is absent or every figure is zero. The picture truth stays the unjittered picture.
5. **Noise Injection Stage** (`NoiseInjectionStage`): Applies optional per-section Gaussian noise to the fixed-point mV Y/C buffers before quantisation: a two-component capture layer targeting orc-gui Black PSNR and White SNR metrics, and a shared (pressing) layer keyed by disc position, constant-level with an optional level term that follows the pressing picture's luma. Either layer may be spectrally shaped.
6. **Dropout Injection Stage** (`DropoutInjectionStage`): Applies optional per-section random and scratch dropout events to the fixed-point mV Y/C buffers after noise, and writes a conformant SQLite dropout sidecar (`<basename>.dropouts.meta`).
7. **[Output Stage](#output-stage)**: Validates frame-span alignment, combines Y and C, quantises to the active digital interface code space, and formats the final CVBS output files.

Alongside these seven stages, an optional **Audio Track Generator** (`AudioTrackGenerator`) runs when at least one section declares an `audio:` channel pair. Per pair and section it either synthesises test-tone waveforms (`AudioSynthesizer`) or reads an audio file or the section video's soundtrack (`AudioMediaReader` over an `IAudioSampleSource`, implemented by `FfmpegAudioSampleSource`), frame-locked to the video, and streams one stereo 24-bit PCM RIFF/WAVE track per declared channel pair (0–7) to `<basename>_audio_<pair>.wav` (each via an `AudioWavWriter`). The generator is driven with the output-order frame sequence (each frame's section and source time from the schedule, via `AudioOutputFramesForSchedule`), so per-frame sample counts follow output position and every track stays sample-accurately aligned to the stored video frames. See [Section 7 `audio:`](#audio-sub-key-optional-per-section).

When `laserdisc.efm_audio` selects one of those channel pairs, the same generator additionally produces that pair at 44 100 Hz (tones synthesised directly, file and video audio read a second time at that rate) and streams it through the `videosynth_efm` module (`AudioEfmWriter`) as a LaserDisc digital audio EFM channel stream written to `<basename>.efm` with its own `<basename>.efm.meta` sidecar. The pair's 48 kHz WAV track is unaffected. See [LaserDisc Digital Audio (EFM) Output](#laserdisc-digital-audio-efm-output).

### **Key Principles**

- **Independent Y and C Generation**: Luma and chroma are generated separately and combined only at the output stage.
- **Sampled-Domain Generation**: Signals are synthesized directly on the locked `4fsc` sample lattice using analogue-derived timing and level parameters.
- **Analogue Parameterization in the Digital Domain**: Pulse widths, burst placement, signal levels, and active-picture apertures are derived from PAL/NTSC analogue specifications but realized directly as digital sample sequences.
- **Analogue Compliance**: Strict adherence to PAL/NTSC standards for timing, sync pulses, and colour encoding.
- **Noise After Generation**: Noise is injected after the generation stage and before quantisation, so all synthesised regions (VBI lines, active picture, blanking) receive noise and it is preserved in the final 10-bit output codes.

---

---

## **4. Generation Stage**

### **Specification Cross-Check (Section 4)**

- BT.601 source-domain assumptions (YCbCr construction/quantization and studio swing conventions) are grounded in [BT.601-5](../analogue-video-specifications/docs/video_formats/BT-601-5-1995/BT-601-5-1995.md) §3.5.1-§3.5.4 and Part A tables for 4:4:4 coding.
- NTSC colour encoding/filtering references are grounded in [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §6 (matrices), §7 (filtering), §8 (subcarrier modulation).
- PAL chroma sideband limits used for encoder bandwidth targets are grounded in [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Table 2 item 2.12.
- Sync/burst insertion basis is grounded in [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md), Table 2/Table 3 and Figures 1-9, plus [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §13.
- PAL pilot burst and NTSC VBI-burst behavior are grounded in [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.2 and [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.2.

### **Key Principle: Frame-Based Generation**

**All generation is frame-scoped.** A frame (two sequential fields) is the **smallest synthesis unit** in the generation stage, and frames are emitted downstream in bounded frame batches for streaming output.

However, **line timing and source-row addressing inside that frame are field-aware by definition**. This is required to keep interlaced field sequence and active-picture placement compliant with the NTSC/PAL timing models.

For avoidance of doubt, the generator shall apply the following rules:

- **NTSC active-picture line starts (1-indexed frame lines):** field 1 starts at line **22**; field 2 starts at line **284**. Line 21 (field-1 transition) and line 283 (field-2 transition) are not treated as full active-picture lines.
- **PAL active-picture lines (1-indexed frame lines):** field 1 occupies lines **23–310**; field 2 occupies lines **336–623** (BT.1700 Annex 1 Part B Table 2 item j: a 25H + a field-blanking interval from line 311 and from mid-line 623). Line 623 carries picture on its first half only: it opens with a normal line-sync pulse, its picture ends 29 µs after 0H (item K: 3 µs ahead of the mid-line equalising pulse), and its second half holds the first pre-equalising pulse. Line 23 is modelled as a full picture line.
- **Progressive-to-interlaced row mapping:** for a field-local active line index $n$ (starting at 0), the upper field samples source row $2n$ and the lower field samples source row $2n+1$. The upper field is field 1 on 625-line standards (PAL, SECAM) and field 2 on 525-line standards (NTSC, PAL-M).

Frame-source raster preservation contract (normative):

- Progressive file sources must be `720x576` for PAL or `720x486` for NTSC.
- The internal frame-source working raster remains fixed at `720x576` for PAL and `720x486` for NTSC.
- Asset compliance for progressive sources is defined by [EXR BT.601 Compliance Requirements](../../videosynth-assets/docs/exr-bt601-compliance-requirements.md) and [MKV BT.601 Compliance Requirements](../../videosynth-assets/docs/mkv-bt601-compliance-requirements.md). Section 8.1 is required to stay aligned with those documents.
- Progressive ingestion is strict passthrough in raster geometry: no decode-time scaling, no resampling, no implicit aspect-ratio remapping, no horizontal crop, no vertical crop, and no implicit active-window extraction.
- The full source raster is preserved sample-for-sample at ingestion, including BT.601-related horizontal placement and padding semantics.
- For avoidance of doubt, this includes preserving all progressive source lines (`576` for PAL, `486` for NTSC) and preserving line width at `720` samples.
- Normative progressive-source profile expectations for the preserved `720`-sample line are:
  - **PAL (`720x576`)**: expected sample-aspect ratio is **`128:117`**; expected horizontal digital padding model is **`8-704-8`**.
  - **NTSC (`720x486`)**: expected sample-aspect ratio is **`108:119`**; expected horizontal digital padding model is **`8-704-8`**.
  - These are source-profile expectations, not runtime crop/remap instructions. Runtime ingestion preserves the input raster and padding layout exactly as delivered when the source passes profile validation.
- PAL analogue reference derivation (timing interpretation only; not an ingestion crop rule):
  - ITU-R BT.1700 Table 1 item `1a`: `576` active lines.
  - ITU-R BT.1700 Table 2: `64.0 us` line period and `12.0 us` line blanking, giving `52.0 us` analogue active line duration.
  - Under the shared ITU-R BT.601 `13.5 MHz` digital sampling model, `52.0 us * 13.5 MHz = 702` visible pixels.
  - The `720`-sample frame-source raster therefore has `18` non-visible horizontal samples, which split evenly into `9` samples of left margin and `9` samples of right margin.
  - The PAL frame-source visible aperture is therefore a centered `702x576` region at `x=9..710`, `y=0..575`.
- NTSC analogue reference derivation (timing interpretation only; not an ingestion crop rule):
  - SMPTE 170M-2004 analogue timing yields an active picture interval of approximately `52.666 us`.
  - Under the shared ITU-R BT.601 `13.5 MHz` digital sampling model, `52.666 us * 13.5 MHz = 711` visible pixels.
  - The `720`-sample frame-source raster therefore has `9` non-visible horizontal samples. Because that remainder is odd, the nearest centered integer placement is `4` samples of left margin and `5` samples of right margin.
  - The NTSC frame-source timing model yields a near-centered `711`-sample horizontal active interpretation at `x=4..714` within the `720`-sample source raster.
  - Progressive ingestion still preserves the full `720x486` source raster and does not crop any source lines.

### **Progressive Horizontal Mapping to 4fsc Active Samples (Normative)**

To preserve deterministic `4fsc` behavior from progressive inputs, horizontal mapping from frame-source pixels to active-line `4fsc` samples is defined as an exact integer-domain rule.

Definitions:

- Let $N_a$ be the number of active-line samples in the selected standard's `4fsc` active window.
- Let $W$ be the active source width used for mapping (`720` in the current runtime).
- Let $s \in [0, N_a-1]$ be the active-line sample index.
- Let $p(s)$ be the mapped source pixel index.

Normative mapping equation:

$$
p(s) = \left\lfloor \frac{s \cdot W}{N_a} \right\rfloor
$$

This mapping is mandatory for progressive-source ingestion in the generation stage.

Per-standard active-sample counts used by this mapping in current `4fsc` runtime:

- PAL: $N_a = \operatorname{round}(17{,}734{,}475 \times 52.0\,\mu s) = 922$
- NTSC: $N_a = \operatorname{round}(14{,}318{,}180 \times 52.0\,\mu s) = 745$
- PAL-M: $N_a = \operatorname{round}(14{,}302{,}447.55 \times 52.0\,\mu s) = 744$, with the 4fsc rate line-locked to $909 \times 525 \times 30000/1001$ Hz (CVBS File Format Specification, PAL-M preset)

Properties required by this mapping:

- Every active sample maps to exactly one source pixel.
- The first and last active samples map exactly to the first and last pixels of the active source window.
- Every source active pixel maps to one or more active samples (no dropped source pixels).
- Mapping is deterministic and purely integer-domain (no floating-point coordinate interpolation in the mapping rule).

Equivalent per-pixel sample-span form (for reasoning and tests):

$$
s_{start}(i) = \left\lceil \frac{i \cdot N_a}{W} \right\rceil, \quad
s_{end}(i) = \left\lceil \frac{(i+1) \cdot N_a}{W} \right\rceil - 1
$$

for $i \in [0, W-1]$.

Practical width handling:

- Progressive sources use fixed-width mapping with $W=720$.

This rule applies identically to PAL and NTSC; only $N_a$ differs by standard.

The progressive source ingestion stage remains responsible for decoding and colour-space normalisation, but the generation stage is responsible for preserving the correct field sequence geometry when mapping normalised frame data into line-timed CVBS-domain Y/C waveforms.

---

### **Source Colour Space Requirement**

**All frame-based sources must provide pixel data to the chroma encoder in the following representation:**

> **10-bit 4:4:4 YCbCr, BT.601 studio swing**
> - Y: 64–940 (black–white)
> - Cb, Cr: 64–960 (midpoint 512)

This is a hard interface contract. The chroma encoder assumes this representation unconditionally and does not perform any colour space conversion internally. The rationale for 4:4:4 (rather than 4:2:2) is that the encoder must apply its own standard-compliant bandlimiting filters to the chroma channels before quadrature modulation. In the current implementation, PAL applies a symmetric low-pass filter of approximately 1.3 MHz on U and V before modulation, and NTSC applies a symmetric low-pass filter of approximately 1.2 MHz on Cb and Cr before modulation. Receiving pre-subsampled chroma would prevent deterministic filtering at the encoder boundary and would introduce chroma siting ambiguity that is incompatible with subcarrier-locked sampling at 4fsc.

### **PAL Chroma Encoding Model**

The PAL chroma path in this specification is normative for the implementation and follows [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md), Annex 1 Part B, Table 1 items 10d/10f/10h and Figure 8, plus [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) §1.1.1/§1.2.

- PAL active chroma is synthesized as:

$$
E_M' = E_Y' + E_U'\sin(\omega t) + E_V'\cos(\omega t)
$$

- The PAL V-switch is applied by inverting the V axis on lines where the burst polarity sequence requires negative burst phase. This is sequence-aware and is not modeled as a simple global odd/even toggle.
- PAL burst phase uses the BT.1700 sequence map (I/II/III/IV across colour fields) with nominal burst phases of $+135^\circ$ and $-135^\circ$ per Table 1 item 10f.
- PAL burst suppression in the vertical interval follows BT.1700 Figure 8. The four 9-line blanking windows (I: 623–006, II: 310–318, III: 622–005, IV: 311–319) are defined in frame-line numbers and span frame boundaries, so they are applied per colour-frame parity: even-parity disc frames (fields I/II) blank lines 1–6, 310–318, and 622–625; odd-parity frames (fields III/IV) blank lines 1–5, 311–319, and 623–625. The alternation of the meander edge lines (6, 310, 319, 622) is what allows decoders (e.g. ld-decode/decode-orc) to identify the 4-field position of the 8-field sequence. PAL-M applies the corresponding 11-line windows of Figure 9 (I: 523–008, II: 260–270, III: 522–007, IV: 259–269) in the same parity-keyed manner.
- PAL subcarrier phase progression is continuous across the full frame sample timeline (non-orthogonal 4fsc lattice per EBU Tech. 3280-E, 709 379 samples/frame), and active-picture chroma uses the same sequence model as burst. Because 709 379 ≡ 3 (mod 4), the subcarrier-to-frame phase rotates by 270° per frame, producing the 4-frame (8-field) colour sequence. Each line is rendered from its own 0H and then delayed by its lattice delay *d*ₖ, so burst and picture chroma are rendered with their phase advanced by ω·*d*ₖ and land on the absolute-time lattice after the delay ([4fsc Horizontal Timing](#4fsc-horizontal-timing)). 0H itself therefore moves against the stored samples from line to line, by 4/625 sample per line.
- The subcarrier lattice is rotated by a fixed anchor (`SubcarrierAnchorRad`) so that disc frame 0 is the first frame of the colour sequence at 0° Sc/H, with 0H at `ZeroHOffsetSamples` before the frame's first sample. On PAL and PAL-M the anchor is 45°: the +U axis is at 0° at 0H of line 1 (EBU Tech. 3280-E §1.1.1), and the samples fall at 45°, 135°, 225° and 315° of the U axis. Disc frame 0 has meander parity 0 and carries fields I/II. On NTSC 0H lies 57/90 sample before the first sample and the anchor is 192°, so that 0H of line 10 in colour frame A is a positive-going zero crossing of the burst-locked sine wave (SMPTE 170M-2004 §13.2) and the samples fall on the I and Q axes (SMPTE 244M-2003 §3.1). The anchors come from the standards, not from a decoder.

### **NTSC Chroma Encoding Model**

The NTSC chroma path in this specification is normative for the implementation and follows [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §8/§10/§13 together with [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §3.1/§4.1.1/§4.1.2.

- NTSC active chroma is synthesized as:

$$
E_M' = E_Y' + E_{Cb}'\sin(\theta) + E_{Cr}'\cos(\theta)
$$

- In the implementation, the active-picture NTSC phase reference uses burst plus $180^\circ$ (SMPTE 170M §10 convention), i.e.:

$$
	heta = \omega t + \varphi_{\text{burst,line}} + \varphi_{\text{frame}} + \pi
$$

- Line-to-line NTSC burst phase alternates at 4fsc because 910 samples/line corresponds to a $\pi$ radian subcarrier phase advance per line (SMPTE 244M §4.1.1 interpretation in this model).
- The NTSC colour sequence is modeled as a 2-frame SC-H progression using a frame phase offset of $0$ then $\pi$, repeating (SMPTE 170M field/frame color-sequence behavior).
- Burst is present on horizontal lines and suppressed on equalizing/broad-sync lines, except with `laserdisc.vbi_burst: true`, which keeps it on every line as [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.2 requires (see Section 9, NTSC Laserdisc VBI Burst).

### **SECAM Chroma Encoding Model**

SECAM is selected with `cvbs_presets.video_standard_preset: SECAM` and follows [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md) Annex 1 Part C Table 4 together with [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md) Table 2 items 2.17/2.18. The [CVBS File Format Specification](../cvbs-file-format-specification/docs/video-standard-presets.md) v1.7.0 `SECAM` preset stores SECAM on the PAL 4fsc lattice (17,734,475 Hz, 709,379 samples/frame) with the PAL 10-bit level table, following the vhs-decode convention. `Standard::kSecam` therefore shares the 625-line timing, sync structure, levels, active raster and audio framing with `Standard::kPal` (`Is625LineStandard` in `model.h`); only the C channel differs, and the metadata declares `SECAM` with `STANDARD_STABLE_UNLOCKED`.

- `SecamChromaEncoder` (`src/secam_chroma_encoder.cpp`, behind `ISecamChromaEncoder`) replaces both the quadrature encoder and the colour burst; the line timing model disables the burst on every SECAM line. It renders each line from 0H: colour difference (item 9: $D_R' = -1.902(E_R'-E_Y')$, $D_B' = 1.505(E_B'-E_Y')$) → 33-tap 1.7 MHz low-pass (item 10c) → video precorrection $(1 + jf/f_1)/(1 + jf/3f_1)$, $f_1$ = 85 kHz, bilinear (item 10f) → FM of $f_{OR}$ = 4.40625 MHz (280 kHz per unit) or $f_{OB}$ = 4.25 MHz (230 kHz per unit), clipped to the item 10e maximum deviations → bell filter $(1+j16F)/(1+j1.26F)$, $f_0$ = 4.286 MHz, discretised by matched-z and normalised to unity at $f_0$ (item 10d) → amplitude $M_0$ = 0.115 × 700 mV → subcarrier gate open from 5.6 µs after 0H to the start of the front porch (BT.470-6 item 2.17a).
- Outside the active window the colour difference is zero, so the back porch carries the undeviated subcarrier as the line identification reference (item 13); no burst is generated.
- The D'R/D'B line sequence follows Figure 16 (line 7 of the first frame is D'R) and runs continuously through the odd-length frame, so it has a 2-frame period. The subcarrier phase at 0H follows the Note 1 pattern 0°, 0°, 180° by frame line, inverted every frame. Because the encoder renders every line from 0H independently of the 4fsc lattice position (the finished line is then delayed onto the lattice by *d*ₖ with no phase advance, as the carrier is 0H-locked), the SECAM colour sequence period used by the frame template cache is 2 frames, matching the specification's 2-frame SECAM sequence.
- Field-blanking lines carry no subcarrier, except the field identification lines 7–15 and 320–328 (enabled by default, `secam_field_identification`), which carry the Figure 17 trapezoids (D'R* to +1.25 over 15 µs, D'B* to −1.52 over 18 µs, starting at the end of line blanking) without low-pass or precorrection.
- OSD overlays write the colourless (undeviated) subcarrier under their text: the synthesis resources precompute one neutral line per D'R/D'B component and 0H phase, and `OsdRenderer` copies it in place of the zero chroma used for the quadrature standards. The carrier phase restarts at the text edges.
- No SECAM LaserVision format exists, so the top-level `laserdisc:` block (disc type, pilot burst, EFM audio, LaserVision channel), section `laserdisc:` blocks and laserdisc VITS placement are validation errors for SECAM.
- Known gaps: VITS use the 625-line PAL catalogue and keep their PAL-modulated chroma packets (validator warning), and the optional SECAM luminance intermodulation correction (BT.470-6 Table 2 note 6) is not modelled.

**Progressive sources** are converted during ingestion by `ProgressiveFrameSource`, but only when they match one of the supported source profiles defined in [Section 8.1](#81-frame-based-sections). Inputs that do not match a supported profile are invalid.

All accepted progressive inputs are normalized to **10-bit 4:4:4 YCbCr BT.601 studio swing** before frame data is passed to the generator. EXR stills are converted from RGB float with the BT.601 matrix in-process. Video sources are normalised inside the `ffmpeg` decode by a filter chain planned from the probed metadata (`PlanSourceColourConversion`, `src/source_colour_conversion.cpp`):

- `color_range` `pc`/`jpeg` (or a `yuvj*` pixel format) → studio swing; `tv` or untagged is taken as studio swing. The range change runs at the source's own bit depth and is widened to 10 bits in a second `scale` stage, because swscale's combined path maps 8-bit 255 to 937 rather than 940.
- A known non-BT.601 matrix (`bt709`, `fcc`, `smpte240m`, `bt2020*`) → BT.601; `smpte170m`, `bt470bg` or untagged is taken as BT.601 (the SD convention).
- RGB pixel formats → BT.601 studio-swing YCbCr.
- Any other pixel format or bit depth → `yuv422p10le`, then unpacked to 4:4:4 by repeating each colour-difference sample for its co-sited luma pair (ITU-R BT.601-5 Annex 1 Table 2 item 3).
- Primaries and transfer characteristics are not converted; mismatches are logged at `debug`.
- A source already at `yuv422p10le`, studio range, BT.601 matrix takes no filter and passes through bit-exact.

Every `scale` stage uses `accurate_rnd+full_chroma_int+bitexact`, so the decoded codes do not depend on the host CPU's SIMD path.

Source-range capability note:

- **Video and EXR supported profiles** are required to preserve 10-bit studio-domain detail, including below-black and above-white code excursions when present in the source.

---

### **Responsibilities**


| **Responsibility**              | **Description**                                                                          | **Reference**                   |
| ------------------------------- | ---------------------------------------------------------------------------------------- | ------------------------------- |
| **Luma (Y) Generation**         | Generate luma component per frame, including sync pulses and blanking.                   | ITU-R BT.470-6, ITU-R BT.1700   |
| **Chroma (C) Generation**       | Generate chroma component per frame, including colour burst.                             | ITU-R BT.470-6, ITU-R BT.1700   |
| **Progressive Source Ingestion**| Decode progressive frames, convert to 10-bit 4:4:4 YCbCr BT.601 studio swing, split into interlaced fields. | ITU-R BT.470-6, ITU-R BT.601   |
| **Sync and Burst Insertion**    | Insert HSync, VSync, equalizing pulses, and colour burst.                                | ITU-R BT.470-6, ITU-R BT.1700   |
| **PAL Laserdisc Pilot Burst**   | Superimpose a 3.75 MHz pilot burst on all sync pulses when enabled (PAL only).           | IEC 60856 §9.1.2                |
| **NTSC Laserdisc VBI Burst**    | Keep the colour burst on the equalizing and broad sync lines when enabled (NTSC only).   | IEC 60857 §9.1.2                |
| **Line Injections**             | Inject VITS and Laserdisc biphase/FM codes into the VBI (VITC and custom line content are planned, rejected by the validator). | IEC 60856, IEC 60857, SMPTE 12M |
| **Ramping and Smoothing**       | Apply ramping to transitions to simulate analogue behavior.                              | ITU-R BT.470-6, ITU-R BT.1700   |
| **OSD Overlay**                 | Key monochrome bitmap-font text into the active picture after biphase injection: luma takes the text level, chroma under the text is cleared (or carries the undeviated SECAM subcarrier), and the change is band-limited by `VideoBandLimiter`. | — |
| **Picture Response**            | Shape the picture luma with linear-phase horizontal and vertical FIRs from the section's `picture_response:` curves or preset, vertically on each source picture's rows before the field split and horizontally on each mapped line (`PictureResponseFilter`). | — |
| **Luma Bandwidth Limit**        | Low-pass each active line's 4fsc-mapped luma before it is painted, when the section sets `luma_bandwidth:` (`LumaBandwidthFilter`). | — |
| **Video Band Limit**            | Low-pass every painted picture line, as a run on a blanking-level line, to the standard's nominal video bandwidth, last before it is painted (`VideoBandLimiter`). | ITU-R BT.470-6 |
| **Horizontal Mapping**          | Map each source row onto the 4fsc active window on the section's `horizontal_mapping` grid (`SourcePixelGrid`: active-window stretch or BT.601 sampling instants): nearest pixel (`ActiveSampleColumnMap`) or band-limited (`BandlimitedHorizontalResampler`) when the section sets `horizontal_resample: bandlimited`. | ITU-R BT.601 |
| **Chroma Line Sign**            | Multiply U or V inside the section's `chroma_line_sign` regions by the line's PAL V-switch sign before the chroma low-pass (PAL and PAL-M). | ITU-R BT.1700 Annex 1 Part B Table 1 item 10f |
| **Picture Truth**               | Record the active-window Y and the encoder's filtered U/V axes (SECAM: the low-passed D′R and D′B, both on every line) of every active line when `output.truth` is set (`PictureTruthFrame`, written by `PictureTruthWriter`). | ITU-R BT.1700 Annex 1 Part C Table 4 items 9, 10c (SECAM) |

**Luma bandwidth limit.** `LumaBandwidthFilter` (`src/luma_bandwidth_filter.cpp`) is a symmetric Kaiser-windowed-sinc low-pass with unit DC gain, −6 dB at `cutoff_mhz`, and a transition band of `transition_mhz` centred on it. It is designed for 70 dB of stopband attenuation (Kaiser β = 0.1102·(70 − 8.7); length from Kaiser's formula for the transition width), so the 60 dB the limit promises holds after fixed-point rounding, and the passband ripple is below 0.003 dB. Each worker's synthesis resources hold the filter of the last section it synthesised and redesign it only when a section brings in different settings. During template synthesis, an active line of a band-limited section is first mapped to 4fsc fixed-point luma across the painted part of the active window, then filtered with edge-replicated padding, and then painted under the usual blanking-level guard. Sync, VBI, VITS and chroma are untouched. OSD is a per-frame patch drawn afterwards, so it is not filtered. The filter is part of the template, so the template cache key includes the section's `luma_bandwidth`.

**Video band limit.** `VideoBandLimiter` (`src/video_band_limit.cpp`) low-passes every painted picture line, whatever the section's settings, so that nothing in the picture changes faster than the standard's video channel carries. A nearest-pixel mapping holds each source pixel for its samples, so every pixel boundary would otherwise be a one-sample step, and OSD text would be keyed in the same way. `NominalVideoBandwidth` takes the passband edge from the widest nominal video bandwidth among the broadcast systems that carry the standard (ITU-R BT.470-6 Table 1 item 6): 6.0 MHz on PAL and SECAM (systems D, K, L) and 4.2 MHz on NTSC and PAL-M (system M). The stopband edge (8.0 MHz on 625 lines, 6.5 MHz on 525 lines) sits below half the 4fsc rate, so a band-limited line holds nothing the lattice delay cannot reproduce. The filter is `LumaBandwidthFilter`'s Kaiser-windowed-sinc design between those edges: 41 taps on 625 lines and 29 on 525 lines, passband ripple below 0.003 dB, stopband within 0.5 dB of the 70 dB design. A filter this flat rings by about 9 % of a hard step either side of it (Gibbs overshoot). That is what a real band-limited source carries, so a bright hard edge can still reach the reserved codes and set `has_nonstandard_values`; a no-overshoot T-step shaping was measured and rejected because it costs about 5 dB at the PAL subcarrier. The band limit comes last in the line's luma chain (after the picture response and any `luma_bandwidth` limit). It sees the painted line as a run on a blanking-level line, so the picture's edges against the porches are shaped as well, and its output reaches `reach()` samples into each porch, under the usual blanking-level guard. A half-picture line's picture stops at the end of its picture, where its saved blanking tail is restored. `OsdRenderer` takes the same limiter: per overlay and line, the difference between the hard-keyed text (luma and neutral chroma) and the samples beneath is band-limited and added back. Each worker's synthesis resources hold one limiter, built with the other per-standard resources. It is the same for every section, so the template cache key does not change. The picture truth's Y is read back from the painted line, so it carries the band limit.

**Picture response.** `PictureResponseFilter` (`src/picture_response_filter.cpp`) holds up to two symmetric FIRs designed by frequency sampling: the dB curve (straight lines between breakpoints, end values held) is sampled as amplitude on the kernel-length DFT grid, inverse-transformed as a zero-phase response centred on the middle tap, Hann-windowed (non-zero end taps) and normalised to unit DC gain, so only the curve's shape matters. The horizontal kernel has 127 taps at 4fsc (a ~140 kHz grid on PAL); the vertical kernel has 31 taps over frame rows (a 1/31 cycle-per-row grid). The `domesday` preset (`DomesdayHorizontalResponseDb`, `DomesdayVerticalResponseDb`) carries breakpoints fitted so the designed filters reproduce the Domesday disc's measured Test Card F band ratios (videosynth issue #18); its vertical curve is a monotonic fit that leaves out the measured 5/16–3/8 cycle-per-row figure, which rises above its neighbours. During template synthesis, when the section has a vertical curve, each field's source picture (one when both fields share it, two across a 2:3 pulldown picture) is first mapped row by row onto the active window exactly as the line loop maps it (nearest or band-limited), into a rows × painted-width fixed-point plane, which is filtered down its columns with the top and bottom rows replicated. The line loop then takes each line's luma from its plane row rather than from the source. The horizontal kernel then filters the line with edge-replicated padding, ahead of any `luma_bandwidth` limit, and the line is painted under the usual blanking-level guard. Sync, VBI, VITS and chroma are untouched; OSD is drawn afterwards. The picture truth's Y is read back from the painted line, so it carries the response. Each worker's resources hold the filter of the last section it synthesised (redesigned when the settings or sample rate change) and the plane workspaces. The template cache key includes `picture_response`. A section without the block takes none of these paths and is bit-identical to one synthesised before the feature existed; a flat (0 dB) curve gives unit-delta kernels and is bit-identical too.

**Active line colour difference path.** For the quadrature standards each active line builds its two colour-difference axes in Q20 fixed point (`ChromaAxisFromCode`: the Cb or Cr code clamped to [64, 960], offset from 512 and scaled so ±448 codes span ±2^20) and hands them to `IChromaEncoder::EncodeAxesFromPhaseStart`, which low-pass filters and modulates them. The PAL/PAL-M V-switch negates the V axis of the line, which is bit-identical to the former inversion of the Cr code about 512 because the clamp range is symmetric and the integer division truncates toward zero. SECAM keeps its pixel path (`ISecamChromaEncoder::EncodeLine`), which is `ColourDifferenceLine` (item 9 scaling and the item 10c low-pass, from 0H) followed by `EncodeColourDifferenceLine` (item 10f precorrection, item 5/10e FM with the deviation limits, the item 10d bell filter and the subcarrier gate).

**Horizontal mapping.** `SourcePixelGrid` (`include/videosynth/source_pixel_grid.h`) gives the source pixel coordinate *u*(*x*) = origin + *x* · step of active-window sample *x*, with pixel *k* covering [*k*, *k* + 1). The section's `horizontal_mapping` selects it: `active_window` (default) is *u* = *x* · W / N (W = source active width, N = active-window samples); `bt601` centres pixel *n* on *t*₀ + *n* / 13.5 MHz after 0H, *t*₀ = 132 (625-line) or 122 (525-line) BT.601 periods (ITU-R BT.601-5 Part A Table 2 item 7, Appendix 1), with active-window sample positions counted from the line's 0H (the storage line's lattice delay is applied after rendering; see [4fsc Horizontal Timing](#4fsc-horizontal-timing)), so step = 13.5 MHz / 4fsc and origin = start · step − *t*₀ + 0.5. The BT.601 line starts before the active window on every standard (9.78 µs against 9.98 µs, 9.04 µs against 10.5 µs), so the window has no leading samples before pixel 0; on 525-line systems it ends 0.13 µs after pixel 719 and those trailing samples (`SourcePixelGridInRangeSamples`) stay at blanking, while on 625-line systems the whole window carries pixels 3–704. With `active_extent: source` the section paints `ResolveActiveSampleSpan`'s span instead of the window: the union of the window and the samples inside pixels 0–719 (`ceil((t₀ − 0.5) · step⁻¹)` to `ceil((t₀ + 719.5) · step⁻¹)`), so 173–1118 on 625-line and 129 to the window's end on 525-line. The sample index *x* then counts from the span's start, the grid's origin follows it, and the per-line workspaces, column map, resampler and vertical-response planes are sized to it; full lines' picture runs to the span's end, the half-picture line keeps its own end, and the picture truth still records the window (its U/V read at the window's offset into the span). The default `nearest` mapping takes, for active-window sample *x*, source column `active_x + x · W / N` on the active-window grid (exact integer arithmetic, so existing output is bit-identical) or `active_x + ⌊u(x)⌋` on the BT.601 grid, resolved once per source geometry and mapping into `ActiveSampleColumnMap`. With `horizontal_resample: bandlimited` the line is built per source column instead — luma as fixed-point mV from the code table, the two Q20 axes (or, for SECAM, the raw Cb/Cr codes) — and `BandlimitedHorizontalResampler` (`src/horizontal_resampler.cpp`) resamples each row onto the window. Output sample *x* reads source position *u*(*x*) − 0.5 pixels on the section's grid, so a pixel's value is centred on the span the nearest mapping holds it for and edges land on the same samples. Each sample has its own phase of a Kaiser-windowed sinc with its −6 dB point at 0.5 cycles/pixel, a 0.1 cycle/pixel transition and a 70 dB stopband (Kaiser β and length from the same design formulas as the luma bandwidth limit), normalised to unit DC gain; taps beyond the active raster replicate the edge pixel. The image of every passband frequency *f* lands at 1 − *f* cycles/pixel, inside the stopband, which removes the zero-order hold's images (folded by the 4fsc sampling to around the PAL subcarrier for low-frequency content) and its in-band droop. The weights and clamped columns are precomputed per output sample, O(N × taps) per row; each worker's resources hold the resampler of the last source geometry. Resampled chroma may overshoot ±2^20; `EncodeAxesFromPhaseStart` accepts axes up to ±2^21, inside the proven FIR accumulator envelope.

**Chroma line sign.** A `chroma_line_sign` region (source pixels and rows) multiplies U or V by the line's V-switch sign *s* (+1 where the V axis is transmitted as is, −1 where it is inverted). With *s* = +1 that is a no-op, so only inverted lines change: inside the region, `v: follow_switch` negates the already switched V axis back (transmitted V is unswitched) and `u: follow_switch` negates U. The sign is applied per source column before the horizontal mapping (band-limited path) or per sample by its mapped column (nearest path). The section's `horizontal_resample`, `horizontal_mapping`, `active_extent` and `chroma_line_sign` are part of the template, so the template cache key includes all four.

**Picture truth.** When the pipeline asks for a truth (`IGenerationStage::GenerateFrameBatchWithTruth`), `SynthesiseTemplate` fills a `PictureTruthFrame` (`include/videosynth/picture_truth.h`) after each active line is painted and encoded: Y is the painted window read back from the luma buffer, less blanking (after the picture response, any luma bandwidth limit and the video band limit), and U/V are the encoder's filtered axes (`filtered_sin_axis`/`filtered_cos_axis`) scaled to mV, with V multiplied by *s* to remove the switch. On SECAM, U/V are replaced by D′R and D′B: `ISecamChromaEncoder::ColourDifferenceLine` is run for both components over the line's source pixels, so every row carries both whichever the line transmits, read at the window's offset from 0H, before the precorrection and FM and hence unclipped; the frame records the line parity that transmits D′R (`PictureTruthFrame::dr_line_parity`, from the frame's sequence phase). Rows follow the progressive source rows; samples past the PAL and SECAM half-picture end are zero. Templates then carry their truth, and the cache configuration includes whether they do. The OSD and every downstream stage act afterwards, so the truth excludes them.


### **Frame Template Cache and Per-Frame Patches**

Per-frame synthesis is split into a **clean frame template** and a set of **per-frame patches** (`GenerationStage::SynthesiseTemplate`, `src/generation_stage.cpp`):

- The **template** carries everything that is invariant for a given source frame within one colour sequence period: the sync/blanking skeleton, colour burst (including PAL burst blanking and V-switch), the PAL LaserDisc pilot burst, the active picture, and the project-wide VITS lines.
- The **patches** are the things that genuinely vary per output frame — Laserdisc VBI waveforms (biphase/FM/white flag) and OSD text — applied to a copy of the template and touching only their own lines and samples. Noise and dropout injection run downstream in their own stages, also per frame.

**Periodicity.** For identical source content and section settings (row pairing, luma bandwidth) the clean frame is an exact function of `(source, field 1's source frame, field 2's source frame, disc_frame_index mod P)`. The two source frames are the same except in a 2:3 pulldown frame that straddles two film frames:

- The subcarrier advances exactly π/2 per 4fsc sample, so its phase depends only on `absolute_sample_index mod 4`. Samples per frame mod 4 is 3 for PAL (709,379), 1 for PAL-M (477,225) and 2 for NTSC (477,750), giving a lattice period of 4, 4, and 2 frames respectively.
- The PAL/PAL-M burst-blanking meander and V-switch have period 2 frames, which divides 4.
- The PAL LaserDisc pilot burst is period 1 (17,734,475 pilot cycles = 25 × 709,379 samples).

Hence **P = 4 frames for PAL and PAL-M, and P = 2 frames for NTSC**; a still section contains only P distinct clean frames, and a video section that replays or loops its range contains at most P × range length. Synthesis reduces `disc_frame_index` to this residue (`sequence_phase`) before deriving any phase, which is exact — every use of the index inside clean synthesis depends only on the residue — so the split does not change output bits.

**Cache.** `GenerationStage` shares clean templates between worker threads through a bounded `TemplateCache`:

- **Key**: `(source path, section type, luma bandwidth, horizontal mapping, chroma line sign regions, field 1 and field 2 source frame identities, sequence_phase)`. Sections sharing a source share templates, and a still (`.exr`) source collapses every schedule position onto one identity because its decoder returns the same image for every frame index. Everything else the template depends on — the CVBS presets, the project VITS set and whether templates carry a picture truth — is held as the cache configuration, and a lookup against a different configuration clears the cache. `BuildFrameSchedule` also clears it, alongside the decoded-source cache.
- **Admission on second request**: a key's first request returns "synthesise directly" and only a repeated request builds and stores the template. A clip source played once produces every key exactly once and therefore bypasses the cache entirely, instead of filling it with templates nothing will ever read; still frames and `duration_repeat` passes revisit their keys and are admitted from the second request on.
- **Concurrency**: the lookup table is mutex-guarded and each entry is built exactly once under a per-key `std::once_flag` (single-flight); concurrent requests for the same key wait for that one build while other keys proceed. Published templates are immutable `shared_ptr`-to-const data.
- **Sizing**: entries are admitted until a configurable byte capacity (default 512 MiB, ~45 PAL templates; CLI `--template-cache-mb`, 0 disables) and never evicted; once the cache is full, further misses synthesise directly into the output buffer. Sources with more distinct frames than the cache can hold therefore degrade to the uncached path instead of thrashing.
- **Determinism**: output is byte-identical with the cache enabled, disabled, or capped at any size, and across thread counts — a cache hit is a copy of data produced by the same `SynthesiseTemplate` function the direct path runs.

### **Decoded Source Cache and Prefetch**

Decoded source images are held by `ProgressiveFrameSource` in a small
most-recently-used table (at most three sources: the section being rendered,
the previous section a straddling worker may still be finishing, and a section
decoded ahead of time). Images are immutable and delivered as
`shared_ptr<const FrameSourceImage>`, so delivery costs a reference count and a
frame stays valid after its entry is evicted.

The table lock is held only for the lookup; each entry carries its own lock,
held across that entry's decode. Two requests for the same source therefore
share one decoder, while decoding one source never blocks requests for another.

**Streaming video decode.** An EXR entry holds its single image. A video entry
never holds the whole clip — a 30-minute 625-line clip would need ~100 GiB —
but a bounded **window** of recently decoded frames fed by sequential
decoders (`IVideoFrameDecoder`, `src/video_frame_decoder.cpp`):

- `FfmpegVideoFrameDecoder` holds one `ffmpeg … -map 0:v:0 [-vf <plan>]
  -pix_fmt yuv422p10le -f rawvideo -` pipe open and reads one frame per call.
  Opening at frame *N* > 0 places an input-side `-ss` half a frame before
  *N* (offset by the video stream's start relative to the container start);
  ffmpeg decodes from the preceding keyframe and drops earlier frames, so the
  seek is frame-exact for intra and long-GOP codecs and robust to the 1 ms
  Matroska timestamp rounding.
- Each entry keeps up to two decode cursors. A request inside the window is a
  hit; one less than a window ahead of a cursor reads forward; anything else
  (a loop back to the range start, a far jump) reopens the least recently
  used cursor half a window before the request, never before the section's
  `start_frame`, so workers that reach a section start or a jump out of order
  are served by the same decoder. Two cursors keep a loop boundary — workers
  straddling the end of one pass and the start of the next — from reopening on
  every request.
- The window evicts the least recently used frame beyond its capacity of
  `max(32, 2 × hardware threads + 16)` frames: the frame-synthesis pool's
  in-flight bound (2 × threads) plus margin for the batch path and prefetch.
  Peak decoded-frame memory is therefore 3 sources × capacity × raster size,
  independent of clip length (a 3 000-frame clip measured 184 MiB peak RSS
  with `--threads 1`).
- `ResolveFrameCount` returns the probed count (`nb_frames`, or container
  duration × rate) without decoding. A stream that ends before that count is
  reported as an error naming the frame.

That separation is what makes **prefetching** useful. `BuildFrameSchedule`
records, for each section, the source the next section will read; when
synthesis reaches the first frame of a section run, it asks the frame source to
decode the start of the next section's source on a background thread
(`ProgressiveFrameSource::PrefetchSection`): an EXR convert, or half a window of
video frames (never past the section's `end_frame`), one frame per entry-lock
acquisition so a worker that arrives
early is served as soon as its frame exists. A section-start decode otherwise
stalls every worker at the boundary. Prefetch failures are ignored: the frame
request that follows repeats the decode and reports the error, so the prefetch
changes only when work happens, never what is produced. Hand-built schedules
carry no such mapping and simply do not prefetch.

### **OSD (On-Screen Display) Sub-system**

The `OsdRenderer` class writes monochrome bitmap-font text overlays into the active picture of a video frame.  It is invoked as the final step of per-frame generation, after active video content and the VBI (biphase/FM) waveforms have been written; its token strings are resolved earlier, from the frame's biphase context, during the schedule-enrichment pass.

**Data model** (defined in `model.h`):

- `OsdOverlay` — one text string (literal or token template), active-area pixel position (`x`, `y`), glyph scale factor (`scale` in [1, 4]), foreground level (`fg_level`, one of four discrete luma steps: `white` = 1.0, `light_grey` = 0.75, `dark_grey` = 0.25, `black` = 0.0), and background level (`bg_level`, the same four steps plus `transparent` = no background write; default `transparent`).
- `OsdConfig` — a list of zero or more `OsdOverlay` objects per section.  Stored as `Section::osd`.

**Rendering** (`OsdRenderer`, `src/osd_renderer.cpp`):

- Uses a static 96-glyph 8×8 pixel bitmap font (`src/osd_font.h`) covering printable ASCII 0x20–0x7F, derived from the IBM PC BIOS 8×8 VGA font.
- Each glyph pixel is rendered as a `scale` × `scale` output block.
- Each covered sample's luma is set to the text level and its chroma is replaced: with zero for the quadrature standards, or with the precomputed undeviated SECAM subcarrier (see [SECAM Chroma Encoding Model](#secam-chroma-encoding-model)), so the overlay is colourless.
- Pixels outside `[active_sample_start, active_sample_end)` or `[active_line_start, active_line_end)` are silently clipped.
- Token resolution is done by `OsdTokenResolver` (`include/videosynth/osd_token_resolver.h`) before passing `resolved_texts` to `Render()`.

**Token resolution** (`OsdTokenResolver`, `src/osd_token_resolver.cpp`):

- `{picture_number}` — zero-padded 5-digit CAV picture number from `PerFrameContext` (IEC 60856/60857 max 99999); `"00000"` when 0.
- `{biphase_hex}` — space-separated 6-digit uppercase hex biphase code words; `"000000"` when empty.
- `{phase_id}` — colour-frame sequence index (0–3 PAL, 0–1 NTSC).
- `{section_name}` — the section `name:` field verbatim.
- `{timecode}` — CLV programme timecode `HH:MM:SS:FF`, computed from the 0-based sequential output frame position at the standard's CLV frame rate (`ClvTimecodeForFrame`, 25 fps PAL / 30 fps NTSC); runs continuously from the start of the output on any CLV disc, independent of which VBI codes a section injects. `"00:00:00:00"` on non-CLV discs.
- `{frame_number}` — 1-based sequential position of the frame in the whole generated output, zero-padded to 5 digits; set from the schedule index in `GenerationStage`, never re-anchored by a section.
- Unavailable values render as all-zero fields with the same width as a real value, so overlay layout never shifts.
- Unknown token names are rejected at project-validation time by `HasOnlyKnownTokens()`; static text with no tokens passes through unchanged.

**Per-frame VBI context** (`PerFrameContext`, `include/videosynth/frame_enrichment.h`):

- Filled by `BiphaseInjectionManager::ResolveFrame()` into the frame's `FrameEnrichment` (together with the frame's VBI code words) before the generators advance.
- `GenerationStage` adds the schedule-derived `frame_number` and, on CLV discs, the CLV timecode fields.
- The manager's generator state is reset by `Reset()` at the start of each `BuildFrameSchedule`.

**Pipeline wiring** (`GenerationStage`, `src/generation_stage.cpp`):

- `BuildFrameSchedule` runs a sequential enrichment pass: for each scheduled frame it calls `biphase_manager_.ResolveFrame()` and resolves every overlay's text with `OsdTokenResolver` into `FrameEnrichment::osd_texts`.
- Between the two, it fixes each frame's `FrameEnrichment::disc_frame_index` (`ResolveDiscFrameIndices`): picture number − 1 on a video-cadence frame that carries a CAV picture number (with or without its section's `start_value`), the schedule position plus the first picture number's offset on a 2:3 frame, and one more than the frame before on any other frame; frames ahead of the first fixed frame count back from it (wrapping below 0 modulo 2⁶⁴, which keeps every colour-sequence residue; the per-picture channel response reads it as signed). With no fixed frame it is the schedule position plus the offset. The colour sequence therefore runs on unbroken through sections without picture numbers and jumps only where the picture numbers jump (a skip or replay). `{phase_id}` is `disc_frame_index` modulo the colour sequence period.
- Per-frame synthesis (on any worker thread) renders the VBI waveforms from the enrichment, then calls `Render()` with the pre-resolved texts.
- `Render()` is called twice per frame — once for field 1 and once for field 2 — so overlays appear in both fields at the same y-offset within each field's active picture area.

**YAML** (`src/yaml_project_parser.cpp`): sections may include an `osd:` block with an `overlays:` list; each overlay supports `text`, `x`, `y`, `scale`, `fg_luma` (string enum: `white`, `light_grey`, `dark_grey`, or `black`), and `bg_luma` (string enum: `transparent`, `white`, `light_grey`, `dark_grey`, or `black`).

**Validation** (`src/project_validator.cpp`): `scale` ∈ [1, 4]; `fg_luma` must be one of `white`, `light_grey`, `dark_grey`, `black`; `bg_luma` must be one of `transparent`, `white`, `light_grey`, `dark_grey`, `black`; token names must be one of the six above (the error message lists all six).


### **Inputs**

- Frame-based content in **10-bit 4:4:4 YCbCr BT.601 studio swing** from normalised progressive sources.
- Line-based injections (VITS, Laserdisc biphase and 40-bit FM).
- CVBS presets (video_standard_preset, sample_encoding_preset, signal_state_preset).

### **Outputs**

- `4fsc`-discrete **luma (Y)** and **chroma (C)** sample buffers as **high-resolution fixed-point mV values**, emitted as whole-frame batches (typically small bounded groups of frames) for handoff to the Noise Injection Stage and then to the Output Stage. Values are relative to blanking and are stored internally as signed integers scaled by $2^{20}$ before final quantisation.
- Metadata (field order, dominance, timing).

---

---

## **5. Output Stage**

### **Specification Cross-Check (Section 5)**

- 10-bit quantization and legal/protected code-space behavior are grounded in [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) §1.1.1/§1.1.2 and [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §3.3, §4.2.4, Table 1.
- NTSC 4fsc sample-phase alignment and clock/subcarrier relationship are grounded in [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §3.1 and §4.1.2.
- PAL 4fsc sampling rate and interface assumptions are grounded in [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) §1.1.1 and §2.4.

### **Responsibilities**


| **Responsibility**      | **Description**                                                         | **Reference**                     |
| ----------------------- | ----------------------------------------------------------------------- | --------------------------------- |
| **Batch Validation**    | Validate that incoming Y and C buffers match whole-frame `4fsc` timing for the selected standard. | CVBS File Format Specification    |
| **mV to Integer Conversion** | Quantise fixed-point mV values to 10-bit integers per EBU 3280 (PAL) or SMPTE 244M (NTSC). | EBU Tech. 3280-E, SMPTE 244M-2003 |
| **Combining Y and C**   | Combine quantised luma and chroma into composite signal (CVBS), or write them to separate `.cvbsy`/`.cvbsc` files in Y/C mode. | CVBS File Format Specification    |
| **Output Formatting**   | Format the quantised composite signal into the output files (video and metadata).   | CVBS File Format Specification    |
| **Raw Resampling**      | For the `RAW_S16_28M`/`RAW_S16_40M` presets, linearly resample each 4fsc frame to the preset's frame span before encoding; 4fsc presets are written on the generation lattice unchanged. | CVBS File Format Specification    |
| **Metadata Generation** | Generate CVBS file metadata (magic number, version, sample rate, etc.). | CVBS File Format Specification    |


### **CVBS File Output**

The output stage generates files as per the [CVBS File Format Specification](../cvbs-file-format-specification/docs/index.md). The output mode is controlled by `output.signal_type` in the project YAML:

**Composite output** (`signal_type: composite`, default):
1. **Video File** (`.cvbs`): Raw samples of the composite signal (Y + C + sync).
2. **Metadata File** (`.meta`): SQLite metadata database (`user_version = 12`, CVBS File Format Specification v1.7.0) — video standard preset, sample encoding preset, signal state preset, `sequence_continuous` (always `TRUE`: synthesised output is one unbroken sequence), frame count, etc.

**Dual-file Y/C output** (`signal_type: yc`):
1. **Luma File** (`.cvbsy`): Raw luma samples (Y + sync) encoded identically to composite luma.
2. **Chroma File** (`.cvbsc`): Raw chroma samples, centred at code 512 in the 10-bit domain as defined by the [CVBS File Format Specification — Sample Encoding Presets](../cvbs-file-format-specification/docs/sample-encoding-presets.md).
3. **Metadata File** (`.meta`): SQLite metadata database, identical structure to composite output with `signal_type` set to `'yc'`.

For Y/C output, `output.video_path` must end in `.cvbsy`; the chroma path is derived by replacing the `.cvbsy` suffix with `.cvbsc`.

### **Picture Truth Output**

With `output.truth: true` (every standard), the pipeline also writes the component picture that went into the modulator, for scoring decoders against the source rather than against their own Y/C decode:

1. **Truth File** (`<basename>.truth`): per frame, a Y, a U and a V plane (SECAM: Y, D′R, D′B), each `rows × samples_per_line` little-endian float32 values in row-major order (PAL and SECAM 576 × 922 from sample 177; NTSC 480 × 745 and PAL-M 480 × 744, both from sample 150). Y is in mV above blanking; U and V in peak mV of subcarrier with the V-switch removed; SECAM D′R and D′B are dimensionless on the nominal-deviation scale (1.0 = 280 kHz on D′R, 230 kHz on D′B, ITU-R BT.1700 Annex 1 Part C Table 4 item 10e), before precorrection and therefore unclipped.
2. **Sidecar** (`<basename>.truth.meta`): a SQLite database (`user_version = 2`), named and written like the EFM sidecar, with one `truth_file` row holding the layout (`BuildPictureTruthLayout`), frame count, levels and value conventions (`PictureTruthWriter::WriteSidecar`); columns of the other family of standards are NULL. SECAM adds the D′R/D′B scale columns and one `secam_frame` row per frame giving the line parity that transmits D′R.

`PictureTruthWriter` (`src/picture_truth_writer.cpp`) is owned by the pipeline and driven from the thread that writes the video: the batched path appends each batch's truth frames after the samples, and the worker pool carries each frame's truth in `SynthesizedFrame::truth` to the ordered consumer. The truth is generated alongside the clean frame (see *Picture truth* under the generation stage), before the channel, chroma error, noise and dropout stages, so every capture of one picture shares its truth. Cancellation and failure remove both files.

### **LaserDisc Digital Audio (EFM) Output**

A project may additionally emit the LaserDisc digital audio channel of one audio channel pair, on PAL, NTSC or PAL-M. IEC 60856:1986 Amd 2 clause 13 (625-line) and IEC 60857:1986 Amd 2 clause 13 (525-line) define it; no LaserVision standard names PAL-M, and PAL-M discs take the 525-line definition, as their VBI codes do (`StandardHasLaserdiscDigitalAudio`, `model.h`). SECAM is rejected. The stage-by-stage design and its specification mapping are given below.

**Module boundary** — all EFM signal processing lives in a standalone static library `videosynth_efm` (`src/efm/`, `include/videosynth/efm/`, namespace `videosynth::efm`) that has **no dependency on `videosynth_core`**: its API takes 16-bit stereo PCM plus a track table and emits an EFM channel stream. `videosynth_core` links the module, not the reverse, so a decoder, data modes, or RF modulation can be added later without touching the audio subsystem. Its stages are:

| Stage | Responsibility | Reference |
|---|---|---|
| `AudioFrameAssembler` | Six 16-bit stereo samples → one 24-byte F1 frame (WmA = high byte, WmB = low byte) | IEC 60908-1999, 16.2 |
| `CircEncoder` | GF(2⁸) C2 (28,24) and C1 (32,28) Reed–Solomon parity with the CIRC delay/interleave structure and parity inversion | IEC 60908-1999, 16.3; ECMA-130 Annex C |
| `SubcodeGenerator` | 98-frame subcode sections at 75 Hz with S0/S1 sync, channel P, and DATA-Q: lead-in TOC, per-track running/absolute time, lead-out. CONTROL and ADR come from the track table (defaults: audio `0000`, Q-mode 4) | IEC 60908-1999, 17.3–17.5.1; IEC 60856:1986 Amd 2, 13.5; IEC 60857:1986 Amd 2, 13.6 |
| `EfmModulator` | Eight-to-fourteen coding, merging-bit selection (runs 3–11 channel bits, DSV minimised), 24-bit frame sync, 588-channel-bit frames | IEC 60908-1999, clauses 13–15; ECMA-130 Annex D/E |
| `data_sector.h` | ECMA-130 sectors: Mode 1 (sync, BCD header, EDC, RSPC P/Q parity), lead-in Mode 1 (MIN + A0), Mode 0; Annex B scrambling; sector → 98 F1 frames as little-endian words | ECMA-130 clauses 14–16, Annexes A–B |
| `EfmStreamEncoder` | The module's public facade: `Begin` / `PushSamples` or `PushF1Frames` / `SkipFrames` / `Finish` or `Flush`, chaining the stages and exposing T-values. `SkipFrames` interrupts the channel (no T-values) while the subcode timeline advances, then restarts CIRC, modulator and T-value state. `Finish` ends the stream at the last channel frame (the writers' ending, rule 3); `Flush` pads, drains the CIRC pipeline with silence and closes the last run, for a complete decoder round trip | — |

**Output files** — the EFM extension is the two-file pair defined by the [EFM Extension Format](../cvbs-file-format-specification/docs/extensions/efm-extension-format.md): `<basename>.efm` holds the channel stream as one unsigned byte per pit/land run length (T3–T11), starting at the first frame sync, and `<basename>.efm.meta` is its own SQLite sidecar (schema version 1) carrying one `efm_frame` row per stored video frame — `cvbs_file_id`, `frame_id`, `t_value_offset` and `t_value_count`. Both share the CVBS basename, so the channel pair is not part of either name. `AudioEfmWriter` mirrors the `AudioWavWriter` streaming contract (`BeginWrite` / `AppendFrameAudio` / `FinalizeWrite` / `AbortWrite`), writing the sidecar on finalize, so an aborted run leaves neither file behind. No EFM metadata is written into the core `<basename>.meta` database: the core CVBS schema has no EFM concept, and the extension is self-describing.

**Sample timing** — the EFM path synthesises the selected pair independently at exactly 44 100 Hz (PAL 1764/625 × F_H, IEC 60856:1986 Amd 2, 13.2; NTSC 7007/2500 × F_H, IEC 60857:1986 Amd 2, 13.2) from the same `AudioParameters` as the 48 kHz WAV path — there is no resampling. Per video frame that is 1764 samples for PAL (exact) and the SMPTE 272M-1994 Table 1 sequence for NTSC and PAL-M, which share the 30000/1001 frame rate (147147 samples per 100 frames). Samples are converted from 24-bit to the CD's 16-bit domain by rounding to nearest with saturation.

**Track layout** — every contiguous run of output frames sharing one section whose `laserdisc.area` is `programme_area` is one track, numbered 01, 02, … in output order (maximum 79 tracks). `lead_in` sections carry the repetitive mode-4 TOC (one POINT per track plus A0/A1/A2, with the video-system identification 22 = PAL / 12 = NTSC (also used for PAL-M, a 525-line disc) in the A0 P FRAME field, or 23 / 13 when `efm_audio.sound` is `bilingual`), and `lead_out` sections carry lead-out subcode (TNO = AA). Track boundaries are placed on the nearest subcode section, so a boundary sits within 1/150 s of the video frame carrying the section change. The first 2 s of track 1 are the mandatory pause required by IEC 60908-1999, 17.5.1: digital silence in the EFM stream while the WAV track carries the section's tone.

**Timing alignment** — t = 0 is common to video frame 0, WAV sample 0, EFM source sample 0, and Q absolute time 00:00:00. The only structural delay is the CIRC interleave, exported as `kCircPipelineLatencyFrames = 108` (ECMA-130, C.9): a complementary decoder emits 108 F1 frames (648 stereo samples, ≈14.69 ms) of warm-up silence before source sample 0, after which decoded PCM is sample-exact against the 44.1 kHz source. The stream is **not** pre-compensated for that delay, so the shared datum with the video and WAV timelines holds.

**`.efm` timing contract** — a consumer that places the stream on the disc's channel-bit clock (4.3218 MHz, 588 channel bits per F1 frame) relies on four rules:

1. **Datum.** Channel bit 0 is the first bit of the first frame sync, which begins channel frame 0, the frame carrying F1 frame 0 (source samples 0–5). It coincides with the **first stored sample of video frame 0**, the instant the CVBS specification (Audio–Video Synchronisation) gives for WAV sample 0, and not with 0H of frame line 1. 0H falls `ZeroHOffsetSamples` before that sample (`signal_timing_model.h`; CVBS specification, Stored Frame and Line Origin): ½ of a 4fsc period for PAL and PAL-M (≈35 ns PAL, ≈44 ns PAL-M) and 57/90 for NTSC (≈44 ns). A measurement of EFM-to-video timing referred to 0H, such as the IEC 60857:1986 Amd 2 §13.3 time delay, adds this offset. The synthesis itself does not model it: the EFM, WAV and video timelines are all indexed from the first stored sample.
2. **Per-frame span.** With S<sub>k</sub> the number of 44.1 kHz samples carried by output frames 0 … k − 1 (`EfmAudioSamplesForFrame`, `timing_constants.h`), output frame *k* spans F1 frames ⌊S<sub>k</sub> / 6⌋ up to (but not including) ⌊S<sub>k+1</sub> / 6⌋, that is channel bits 588 × ⌊S<sub>k</sub> / 6⌋ up to 588 × ⌊S<sub>k+1</sub> / 6⌋. PAL carries 1764 samples (294 F1 frames) in every frame. NTSC and PAL-M follow the SMPTE 272M-1994 §14.3 Table 1 100-frame sequence: frame number *n* = (*k* mod 100) + 1 carries 1472 samples when *n* is odd and 1471 when it is even, except *n* = 23, 47 and 71, which carry 1471 (147 147 samples per 100 frames). Frame 0 therefore spans F1 frames 0–244 (channel bits 0 … 144 059). The same span table drives the audio mode (`AudioEfmWriter`, where an F1 frame is emitted once its sixth sample arrives) and the data mode (`EfmDataLayout::frame_f1_start`).
3. **Row membership.** A t-value belongs to the `efm_frame` row of the output frame in which its run **completes**, that is the frame holding the channel bit of the transition that ends the run (`EfmStreamEncoder`: each push appends the t-values that its new channel bits complete). A run that crosses a frame boundary is therefore counted in the later frame. Each row ends within the last 11 channel bits (T11) of its frame's span. In a stream without gaps, the running sum of t-values through a row, counted from channel bit 0, is the position of that row's last transition. The stream ends with the last frame's span, as a capture does (`EfmStreamEncoder::Finish`): the stereo samples of a trailing partial F1 frame are discarded, the CIRC pipeline is not drained, and the run in progress is closed at the span end as at the start of a gap (rule 4), appended to the final row (`AppendToLastFrame`). The final row therefore ends exactly at its span end, and no channel bit lies after the last frame. The F1 frames pushed in the last `kCircPipelineLatencyFrames` are not fully carried, so a decoder recovers the source only up to that point. The exception is a gap in data mode (rule 4).
4. **Gaps (data mode).** A gap is a run of output frames *g* … *r* − 1 that carry no EFM, between carrying frames (`EfmDataLayout::frame_carries_efm`, `EfmStreamEncoder::SkipFrames`). Its edges are defined in channel bits on the span grid of rule 2:
    - **The run cut by the gap.** The signal stops at channel bit 588 × ⌊S<sub>g</sub> / 6⌋, the start of the first gap frame's span, which is a channel-frame boundary. The run in progress there is closed at that bit, as if by the transition that the next frame sync would have begun with. Because the merging bits before every frame sync are chosen so that the run into the sync is legal (ECMA-130 Annex E), the cut run is an ordinary T3–T11 run, never a fragment shorter than T3; no consumer needs to accept out-of-range values. The same holds at the end of the stream.
    - **Its row.** By rule 3 that t-value belongs to the row of the frame holding its closing bit, so it is the only t-value of row *g*, the first frame of the gap. Rows *g* + 1 … *r* − 1 have `t_value_count` 0. A gap at the start of the stream has no run to close, so all of its rows are empty.
    - **The restart.** The next stretch starts exactly at channel bit 588 × ⌊S<sub>r</sub> / 6⌋, the span start of the first carrying frame *r*, with a new frame sync; the modulator and T-value state restart there. The first one bit of that sync is the stretch's first transition: it opens the first run and ends no run, so it is not represented by a t-value, and the stretch's first two t-values are the sync header's two T11 runs. Summing t-values from that bit places every later row as in a stream without gaps. Channel frame *r*'s control symbol follows the subcode timeline, which keeps counting across the gap (an S0/S1 sync pair only where *r*'s span starts a subcode section).

    A consumer therefore places each stretch by span: the first stretch from channel bit 0, and each later one from its first frame's span start; summing t-values across a gap does not give the restart position. The `pal_efm_data` project in `projects/general/` is a reference case with one gap.

**EFM data mode** (`laserdisc.efm_data`, mutually exclusive with `efm_audio`) encodes a sector image (2 048 user bytes per sector) into the same `.efm` / `.efm.meta` pair, for AIV / LV-ROM discs. It is driven by the pipeline (`DataEfmWriter`), not the audio generator, from the schedule's section and `disc_picture_number` of each stored frame:

- `BuildEfmDataLayout` (`efm_data_layout.h`, a pure function) gives each frame its F1-frame span on the 44.1 kHz grid, and marks it as carrying EFM when its section declares `laserdisc.efm_data`. A subcode section is carried when all its 98 F1 frames are. Header address = section index + offset. The offset is fixed by the anchor frame (the first CAV picture number, else the first programme-area frame as picture 1), so that picture *p* starts at ⌊*p* × 75 / frame rate⌋ + `picture_offset_sectors` (default 150: PAL picture *p* carries image sectors 3*p* + 150 … 3*p* + 152). Addresses follow the subcode timeline continuously, so address − Q time is constant. A carried section holds its image sector; below address 0 it holds a lead-in Mode 1 sector, and otherwise a Mode 0 sector with its address. The layout also reports sectors left out, sectors cut by a frame without EFM or by the end of the stream (a decode window of 98 + `kCircDrainFrames` F1 frames), and picture numbers that break the anchor's count.
- `EfmDataEncoder` builds each carried section's sector, scrambles it, maps it onto F1 frames and pushes them with `PushF1Frames`. Partly carried sections hold digital silence. Frames without EFM carry no channel signal (`SkipFrames`): the first frame of a gap holds only the t-value that closes the run in progress, and the rest of the gap's `efm_frame` rows are empty (see the `.efm` timing contract above). A restarted CIRC encoder equals one flushed with silence, so the interleave across a gap is seamless. As for audio, the CIRC delay is not pre-compensated, so a sector's F1 frames enter the encoder at the start of its subcode section.
- The subcode is one data track over the programme area (`EfmTrackLayoutOptions::single_programme_track`), with Q CONTROL `0100` / `0110` / `0000` (`q_control`) and ADR 4 (or 1 for pre-standard AIV discs, `q_mode`). When the stream opens with a `lead_in` section, `BuildEfmDataTrackTable` starts the programme area at the subcode section of address 0 (`EfmDataLayout::zero_address_section`, passed as `EfmTrackLayoutOptions::programme_start_section`), so Q absolute time equals the header address and the track 1 pause covers addresses 0–149, as on AIV discs. The lead-in keeps the sections before it and must hold one TOC cycle (12 sections), or generation fails.
- Image access is behind `IEfmSectorImage`: `FileEfmSectorImage` reads sector by sector, and `MemoryEfmSectorImage` serves tests. The `.efm` / `.efm.meta` writing shared with `AudioEfmWriter` is `EfmStreamFile`.

### **Inputs**

- `4fsc`-discrete fixed-point Y and C signal buffers from the generation stage.
- CVBS presets (sample rate, subcarrier lock, endianness).

### **Outputs**

- **Video File**: Raw samples of the composite signal.
- **Metadata File**: Header metadata. EFM output adds no rows here; it carries its own `<basename>.efm.meta` sidecar.

---

---

## **6. PAL and NTSC Analogue Specifications**

### **Specification Cross-Check (Section 6)**

- PAL/NTSC signal level tables are grounded in [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md), Table 2 (blanking/white/sync), and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §15.4 / Annex B.
- NTSC IRE relationships are grounded in [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md), Annex B (IRE units) and §15.4.
- PAL pilot-burst headroom requirement is grounded in [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.2.
- 10-bit code anchors and excluded/reserved code ranges are grounded in [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) §1.1.1/§1.1.2 and [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §4.2.4, Table 1.
- Equalizing and broad sync pulse durations are grounded in [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md), Table 3 and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §13.3.
- PAL/NTSC non-visible line structures are grounded in [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Annex 1 Tables 1-1/1-2, [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md), and laserdisc overlays in [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.3-§9.1.4 and [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.3-§9.1.5.

All specifications for **PAL** and **NTSC** are explicitly referenced from the [Analogue Video Specifications](../analogue-video-specifications/docs/index.md) repository.

---

### **6.1. Signal Levels**

All signal levels within VideoSynth are expressed in **millivolts (mV)**, measured relative to **blanking level (0 mV)**. IRE units are used in NTSC engineering documentation but are **not used internally by the generator**; they are defined here solely for reference when reading NTSC standards.

#### **PAL Signal Levels**

PAL uses mV natively. All PAL standard documents and the VITS definitions in this repository use mV.

| **Level**       | **mV (relative to blanking)** | **Description**                     |
| --------------- | ----------------------------- | ----------------------------------- |
| Sync tip        | −300 mV                       | Bottom of sync pulse.               |
| Blanking        | 0 mV                          | Reference level for active video.   |
| Black           | 0 mV                          | Black level (same as blanking, PAL).|
| White           | 700 mV                        | 100% white (luminance peak).        |
| Composite peak  | 933 mV                        | Approximate peak including chroma.  |

The full PAL composite signal swings from −300 mV (sync tip) to approximately +933 mV (peak chroma), for a total composite amplitude of ~1233 mV. The **luminance range is 0–700 mV**.

#### **NTSC Signal Levels and IRE Conversion**

NTSC documentation traditionally uses **IRE units** (Institute of Radio Engineers). The generator does not use IRE internally; all NTSC levels are converted to mV for processing.

The IRE scale is defined relative to blanking:

| **Level**       | **IRE** | **mV (relative to blanking)** | **Description**                      |
| --------------- | ------- | ----------------------------- | ------------------------------------ |
| Sync tip        | −40 IRE | −285.7 mV                     | Bottom of sync pulse.                |
| Blanking        | 0 IRE   | 0 mV                          | Reference level for active video.    |
| Black           | 7.5 IRE | 53.6 mV                       | Set-up (pedestal), used in NTSC USA. |
| White           | 100 IRE | 714.3 mV                      | 100% white (luminance peak).         |

VideoSynth supports an NTSC-specific black-level parameter under the NTSC-M timing model:

- **Standard NTSC setup**: black at **7.5 IRE** (`53.6 mV` above blanking).
- **Optional 0 IRE setup**: black at **0 IRE** (`0 mV`, equal to blanking). This matches the black-level convention often associated with NTSC-J usage, but in VideoSynth it is exposed only as a black-level parameter and does not define a separate video format.

This option affects **black reference and luma mapping only**. It does **not** change NTSC line timing, field cadence, sync amplitudes, burst behavior, subcarrier frequency, or 4fsc sample-rate rules.

**Conversion formula** (IRE ↔ mV, both relative to blanking):

$$\text{mV} = \text{IRE} \times 7.143$$
$$\text{IRE} = \frac{\text{mV}}{7.143}$$

This derives from the NTSC definition that 100 IRE = 714.3 mV (the luminance range from blanking to white).

> **Important**: PAL white (700 mV) and NTSC white (100 IRE = 714.3 mV) are **not the same level**. They must not be used interchangeably. The generator applies the correct levels for each standard independently.

#### **Summary Comparison**

| **Level**   | **PAL (mV)** | **NTSC standard (mV / IRE)** | **NTSC 0 IRE option (mV / IRE)** |
| ----------- | ------------ | ----------------------------- | --------------------------------- |
| Sync tip    | −300 mV      | −285.7 mV / −40 IRE          | −285.7 mV / −40 IRE              |
| Blanking    | 0 mV         | 0 mV / 0 IRE                 | 0 mV / 0 IRE                     |
| Black       | 0 mV         | 53.6 mV / 7.5 IRE            | 0 mV / 0 IRE                     |
| White       | 700 mV       | 714.3 mV / 100 IRE           | 714.3 mV / 100 IRE               |

---

#### **Internal Fixed-Point Representation**

The generator uses **signed fixed-point millivolt buffers** to represent all signal levels internally. The runtime path stores Y and C samples in a high-resolution integer domain (signed 64-bit integers with 20 fractional bits, i.e. millivolts scaled by $2^{20}$; `include/videosynth/fixed_point.h`) so the generation stage and output stage can stay deterministic without carrying a floating-point representation.

**Why fixed-point is sufficient:**  
Certain signal additions push levels well outside the nominal PAL or NTSC signal range. The most significant case is the **PAL Laserdisc pilot burst** ([IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.2), which is superimposed on the sync pulse at 3.75 MHz with a peak-to-peak amplitude of $\frac{6}{7} \times 700\ \text{mV} = 600\ \text{mV p-p}$. Centred on sync tip level (−300 mV), this burst swings between **−600 mV and 0 mV** — 300 mV below the standard sync tip. The fixed-point domain retains this headroom while still avoiding floating-point state in the runtime pipeline.

**Required internal headroom:**

| **Boundary**       | **Minimum range required** | **Driven by**                                          |
| ------------------ | -------------------------- | ------------------------------------------------------ |
| Negative (below blanking) | ≤ −600 mV           | PAL Laserdisc pilot burst (IEC 60856 §9.1.2)           |
| Positive (above blanking) | ≥ +1000 mV          | Peak chroma excursions on 100% colour bars (~933 mV) plus margin |

The fixed-point domain is wide enough to carry all supported excursions without clipping during generation. All signal components — sync, burst, active video, line injections — are additively composed in fixed-point mV before final quantisation occurs.

**Output stage quantisation (fixed-point mV → 10-bit integer):**

The output stage performs a single linear mapping from the internal fixed-point mV value to a 10-bit integer code, using the normative level tables from the relevant digital interface standard. Values outside the legal code range are clamped to the standard's legal range before writing.

*PAL — EBU Tech. 3280-E (10-bit):*

$$\text{code} = \operatorname{round}\!\left(\frac{\text{mV}}{1.1905} + 256\right)$$

Normative anchors: sync tip −300 mV → code 4; blanking 0 mV → code 256; white 700 mV → code 844. Legal range: codes 4–1019.

*NTSC — SMPTE 244M-2003 (10-bit):*

$$\text{code} = \operatorname{round}\!\left(\frac{\text{mV}}{1.2755} + 240\right)$$

Normative anchors: sync tip −285.7 mV → code 16; blanking 0 mV → code 240; white 714.3 mV → code 800. Legal range: codes 16–1019.

Codes 0–3 and 1020–1023 are reserved (excluded values) per both standards and must never appear in output.

The fixed-point path (`MapCompositeFixedToCode`, `RoundShiftRightSigned` in `fixed_point.h`) rounds half away from zero on the magnitude, matching `round` above on both sides of blanking, so every negative level (sync, sub-black, negative chroma) maps to the same code as its positive mirror.

---

### **6.2. Half-Line Element Definitions**

Each **line** in the vertical blanking interval (VBI) is composed of **two half-line elements**. The following symbols represent the **sync and blanking pulses**:


| **Symbol** | **Description**     | **PAL Duration**  | **NTSC Duration** | **Reference**                   |
| ---------- | ------------------- | ----------------- | ----------------- | ------------------------------- |
| **BL**     | Blanking Level      | 0.3V              | 0.3V              | ITU-R BT.1700                   |
| **SY**     | Sync Level          | 0.0V              | 0.0V              | ITU-R BT.1700                   |
| **EQ**     | Equalizing Pulse    | 2.3 µs (1/4 line) | 2.3 µs (1/4 line) | ITU-R BT.470-6, SMPTE 170M-2004 |
| **VS**     | Vertical Sync Pulse | 27.3 µs (2.5H)    | 31.778 µs (3H)    | ITU-R BT.470-6, SMPTE 170M-2004 |


**Notes**:

- **EQ**: Equalizing pulses are **2.3 µs** wide (1/4 line).
- **VS**: Vertical sync pulses are **2.5H (PAL)** or **3H (NTSC)** wide.

---

### **6.3. PAL Non-Visible Line Structures**

For **PAL (625-line system)**, the vertical blanking interval (VBI) is defined as follows, with **each line consisting of two half-line elements**:

#### **Field 1 (Odd Field)**


| **Line** | **Half-Line Elements** | **Notes**                                          |
| -------- | ---------------------- | -------------------------------------------------- |
| 1        | VS, VS                 | Vertical (broad) sync pulses (2.5H nominal, modeled line-granular on lines 1–3). Pre-equalizing pulses for field 1 run from mid-line 623 to line 625 of the preceding frame. |
| 2        | VS, VS                 | Vertical sync pulse.                               |
| 3        | VS, VS                 | Vertical sync pulse (end).                         |
| 4        | EQ, EQ                 | Post-equalizing pulses (2.5H nominal, modeled line-granular on lines 4–5). |
| 5        | EQ, EQ                 | Post-equalizing pulses (end).                      |
| 6        | H                      | Normal line sync; carries colour burst subject to the BT.1700 Figure 8 burst-blanking sequence (present on fields III/IV frames, blanked on fields I/II frames). |
| 7-15     | H                      | Blanked horizontal lines (line sync and burst, no content). |
| 16-18    | BL, BL                 | VBI (Laserdisc biphase: programme status on 16, picture stop/chapter on 17, chapter/time code on 18). |
| 19-21    | BL, BL                 | VBI (VITS on 19/20; VITC on 19–21; subtitle on 20–21).    |
| 22       | BL, BL                 | VBI (CEA-608; blanked when Laserdisc active).              |
| 23-310   | Active Video           | Field 1 visible content (burst on line 310 is subject to the Figure 8 window II). |


#### **Field 2 (Even Field)**


| **Line** | **Half-Line Elements** | **Notes**                                      |
| -------- | ---------------------- | ---------------------------------------------- |
| 311      | EQ, EQ                 | Pre-equalizing pulses.                         |
| 312      | EQ, EQ                 | Pre-equalizing pulses.                         |
| 313      | EQ, VS                 | Transition into broad-sync block (mixed half-line). |
| 314      | VS, VS                 | Vertical sync pulse.                           |
| 315      | VS, VS                 | Vertical sync pulse (end).                     |
| 316      | EQ, EQ                 | Post-equalizing pulses.                        |
| 317      | EQ, EQ                 | Post-equalizing pulses.                        |
| 318      | EQ, BL                 | Transition out of sync block (mixed half-line).|
| 319-335  | BL, BL                 | VBI lines (burst on line 319 is subject to the Figure 8 window IV). |
| 336-622  | Active Video           | Visible content (burst on line 622 is subject to the Figure 8 window III). |
| 623      | H, EQ                  | Half picture line: line sync and picture to 29 µs, then the first pre-equalizing pulse at mid-line. No burst (Figure 8 windows I and III). |
| 624-625  | EQ, EQ                 | Pre-equalizing pulses for next frame boundary. |


---

### **6.4. NTSC Non-Visible Line Structures**

For **NTSC (525-line system)**, the vertical blanking interval (VBI) is defined as follows, with **each line consisting of two half-line elements**:

#### **Field 1 (Odd Field)**


| **Line** | **Half-Line Elements** | **Notes**                                          |
| -------- | ---------------------- | -------------------------------------------------- |
| 1        | EQ, EQ                 | Pre-equalizing pulses (6 pulses total, 3H).        |
| 2        | EQ, EQ                 | Pre-equalizing pulses.                             |
| 3        | EQ, EQ                 | Pre-equalizing pulses.                             |
| 4        | VS, VS                 | Vertical sync pulse (start).                       |
| 5        | VS, VS                 | Vertical sync pulse.                               |
| 6        | VS, VS                 | Vertical sync pulse (end).                         |
| 7        | EQ, EQ                 | Post-equalizing pulses (6 pulses total, 3H).       |
| 8        | EQ, EQ                 | Post-equalizing pulses.                            |
| 9        | EQ, EQ                 | Post-equalizing pulses.                            |
| 10-11    | BL, BL                 | VBI (Laserdisc 40-bit FM coded signal reserved: FM data on 10, white flag on 11). |
| 12-15    | BL, BL                 | VBI (Laserdisc biphase reserved; reserved for future applications).               |
| 16       | BL, BL                 | VBI (Laserdisc biphase: programme status / CLV picture number / users code).      |
| 17-18    | BL, BL                 | VBI (Laserdisc biphase: picture number / chapter / programme time code on 17–18). |
| 19       | BL, BL                 | VBI (VIR signal; mandatory on NTSC laserdisc per IEC 60857 §9.1.3).              |
| 20       | BL, BL                 | VBI (VITS composite test signal; recommended per IEC 60857 §9.1.4).              |
| 21       | BL, BL                 | VBI (CEA-608 / closed caption).                                                   |
| 22-262   | Active Video           | Visible content in field 1 through the field boundary lead-in. |
| 263      | SY, EQ                 | Field-transition lead-in (mixed half-line; horizontal-sync then equalizing). |
| 264-265  | EQ, EQ                 | Pre-equalizing pulses.                             |
| 266      | EQ, VS                 | Transition into broad-sync block (mixed half-line). |
| 267-268  | VS, VS                 | Vertical sync pulses.                              |
| 269      | VS, EQ                 | Transition out of broad-sync block (mixed half-line). |
| 270-271  | EQ, EQ                 | Post-equalizing pulses.                            |
| 272      | EQ, BL                 | Final transition to blanking (mixed half-line).    |


#### **Field 2 (Even Field)**


| **Line** | **Half-Line Elements** | **Notes**                                    |
| -------- | ---------------------- | -------------------------------------------- |
| 263      | SY, EQ                 | Field-transition lead-in (mixed half-line; horizontal-sync then equalizing).  |
| 264-265  | EQ, EQ                 | Pre-equalizing pulses.                       |
| 266      | EQ, VS                 | Transition into broad-sync block (mixed half-line). |
| 267-268  | VS, VS                 | Vertical sync pulses.                        |
| 269      | VS, EQ                 | Transition out of broad-sync block (mixed half-line). |
| 270-271  | EQ, EQ                 | Post-equalizing pulses.                      |
| 272      | EQ, BL                 | Final transition to blanking (mixed half-line). |
| 273-282  | BL, BL                 | VBI lines.                                   |
| 283      | BL, BL                 | Field-2 transition line; not treated as full active picture. |
| 284-520  | Active Video           | Visible content in field 2.                         |
| 521-525  | EQ/VS                  | Frame-end sync block; no active picture.            |


---

---

## **7. YAML Project File Specification**

### **Specification Cross-Check (Section 7)**

- Standard-dependent fixed line counts and timing families are grounded in [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Annex 1, Table 1 and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §1.1/§11.
- `signal_state_preset` locked-state constraints for 4fsc encoding are grounded in [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §3.1 and [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) §1.1.1.
- Laserdisc-specific YAML constraints are grounded in [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.4/§10.1 and [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.5/§10.1/§10.2.
- VITC structure, flags, CRC, and line-placement constraints are grounded in [IEC 60461:2010](../analogue-video-specifications/docs/video_metadata/IEC-60461-2010-Time-and-control-code/IEC-60461-2010-Time-and-control-code.md) §9.2.3, §9.2.5, §9.2.7, §9.6.2, §9.6.3.
- VITS type families are grounded in [PAL VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/PAL-VITS.md) and [NTSC VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/NTSC-VITS.md).

---

### **Current Implementation Status**

The parser (`src/yaml_project_parser.cpp`), validator (`src/project_validator.cpp`), emitter (`src/yaml_project_emitter.cpp`) and runtime implement the project-file surface below. The project file has exactly nine top-level blocks — `project`, `cvbs_presets`, `output`, `line_injections`, `laserdisc`, `channel`, `chroma_error`, `line_timing` and `sections` — and any other top-level key is a parse error. Every block validates its key set, so an unrecognised key anywhere is a parse error naming the key and its block.

- Implemented `cvbs_presets` keys: `video_standard_preset`, `sample_encoding_preset`, `signal_state_preset`, `ntsc_black_setup_ire` (both System M standards, NTSC and PAL-M) and `secam_field_identification`. `video_standard_preset: SECAM` and `secam_field_identification` (default `true`) are parsed, emitted, validated, and implemented; SECAM requires `signal_state_preset: STANDARD_STABLE_UNLOCKED` (the default when the key is omitted). See [SECAM Chroma Encoding Model](#secam-chroma-encoding-model).
- Implemented `output` keys: `video_path`, `signal_type` (`"composite"` or `"yc"`; defaults to `"composite"`), `truth` and `audio_container` (`"auto"` default, or `"rf64"`; emitted only when `"rf64"`). The metadata sidecar is not configured in YAML: it is always colocated with the video output and its path is derived from `output.video_path` (`.cvbs`/`.cvbsy` → `.meta`). `output.truth` is parsed, emitted (only when `true`), validated (warning with OSD overlays) and implemented. See [Picture Truth Output](#picture-truth-output).
- The project-level `line_injections:` block is parsed into a `ProjectLineInjections` value on `Project` holding the optional `placement` policy (`standard` default / `laserdisc` / `custom`, governing how VITS `target_lines` are constrained — see [VITS](#vits-vertical-interval-test-signals)) and the `vits` set (each entry a `vits_type` plus `target_lines`) applied to every frame of every section.
- The project-level `laserdisc:` block is parsed into `LaserdiscParameters` on `Project`: the project-wide `disc_type` (`CAV`/`CLV`), `pilot_burst` (PAL: a 3.75 MHz (240 × f_H) burst at ±300 mV superimposed on every sync pulse in the Y channel, starting p = 0.5 µs after the falling-edge mid-point and lasting q = 13.5 or, on equalizing pulses, r = 6 periods — IEC 60856 §9.1.2 Figures 6 and 6a), `vbi_burst` (NTSC: the colour burst kept on the equalizing and broad sync lines of the vertical interval), `efm_audio` (LaserDisc digital audio for one channel pair) and `channel` (the LaserVision pressing and replay channel: `fm_beat`, `group_delay`, `response_db`, `response_by_picture`, `field2_offset`). All of it is parsed, emitted, validated and implemented. See [`laserdisc:`](#laserdisc-block-optional-project-level).
- The project-level `channel:` block (`timing_offset_samples`, `edge_smear`) is parsed, emitted, validated and applied by the Channel Stage. See [`channel:`](#channel-block-optional-project-level).
- The project-level `chroma_error:` block (`gain`, `phase_deg`, `line_jitter`, `differential`, `crosstalk`, `include_burst`) is parsed, emitted, validated and applied by the Chroma Error Stage. See [`chroma_error:`](#chroma_error-block-optional-project-level).
- The project-level `line_timing:` block (`line_ns`, `line_correlation`, `field_ns`, `slope_ns`, `seed`, `include_burst`, `shared`) is parsed, emitted, validated and applied by the Line Timing Stage. See [`line_timing:`](#line_timing-block-optional-project-level).
- The `project:` block fields `name`, `version`, and `description` are parsed and retained on the in-memory `Project` model, so they survive load/save round-trips.
- Implemented section fields: `name`, `type`, `source`, `duration_frames`, `duration_repeat`, `start_frame`, `end_frame`, `cadence` (2:3 pulldown; see [2:3 Pulldown Sections](#progressive-source-to-two-field-frame-conversion)), `laserdisc` (`area` and biphase `codes`; see [Laserdisc Biphase Encoding](#laserdisc-biphase-encoding)), `horizontal_resample` (`nearest` default, `bandlimited`), `horizontal_mapping` (`active_window` default, `bt601`), `active_extent` (`window` default, `source`), `chroma_line_sign` (PAL/PAL-M), `luma_bandwidth`, `picture_response` (preset `domesday` or `horizontal_db`/`vertical_db` curves), `osd`, `noise`, `dropouts`, and `audio` (channel pairs carrying tones, `file:` audio or `video_audio:`).
- A section's `laserdisc.area` is held as `Section::section_type`, and its `laserdisc.codes` list as a `Section::LineInjection` of type `laserdisc` whose `codes` are the per-section biphase codes (picture_number, chapter_number, lead_in/out, etc.) that legitimately differ between lead-in, programme, and lead-out. A section's own `line_injections:` list accepts `type` and `target_lines` only; its one recognised type, `vitc`, is parsed and then rejected by the validator as not implemented (see [VITC](#vitc-vertical-interval-timecode)).
- VITS line injections have a generation-stage orchestration path and are applied only on their targeted frame lines.
- Built-in VITS catalog entries carry full waveform-definition primitive/composite trees for every supported `vits_type`, so the default runtime path can render all supported PAL and NTSC VITS patterns.
- Subcarrier-locked VITS chroma (`burst`/`composite_pulse` primitives with `subcarrier_lock_multiple`) follows the line's absolute subcarrier phase, the same reference picture chroma is modulated against (`PictureChromaPhaseOffsetRad`), so its phase relative to the colour burst is identical on every line and frame. `phase_deg` is measured from the +(B−Y)/+U axis (vectorscope convention): NTSC burst is at 180°, so the VIRS chroma reference (`phase_deg: 180`) is at burst phase as FCC 73-699 requires. PAL VITS chroma keeps a fixed angle from +U and is not V-switched. `GenerationStage` renders each VITS line once per colour sequence phase (`IVitsGenerator::RenderLine` takes the line's reference phase). Primitives with an explicit `frequency_mhz` (multiburst packets) are free-running and start at their own first sample.
- LaserDisc keys are accepted only in the `laserdisc` blocks. `cvbs_presets.pal_laserdisc_pilot_burst`, `cvbs_presets.ntsc_laserdisc_vbi_burst`, `output.efm_audio`, `line_injections.disc_type`, `channel.fm_beat`, `sections[].section_type` and a section `line_injections` entry with `type: laserdisc` are parse errors whose message names the replacement key (`ReportMovedKeys` in the parser), e.g. "cvbs_presets.pal_laserdisc_pilot_burst has moved to laserdisc.pilot_burst." `scripts/migrate_laserdisc_keys.py` rewrites such files in place.
- A YAML project **emitter** (`YamlProjectEmitter` in `videosynth_core`) serialises an in-memory `Project` back to this schema. It writes fields in the canonical order shown below and emits only explicitly-set optional blocks — at project level `line_injections:`, `laserdisc:`, `channel:`, `chroma_error:` and `line_timing:`; per section `cadence:`, `laserdisc:`, `line_injections:`, `horizontal_resample:` (only `bandlimited`), `horizontal_mapping:` (only `bt601`), `active_extent:` (only `source`), `chroma_line_sign:`, `luma_bandwidth:`, `picture_response:`, `osd:`, `noise:`, `dropouts:` and `audio:` — so emitted files stay minimal and diffable. Emit → parse is lossless: a saved file parses back to an equal `Project` (the one exception is a `duration_repeat` alongside an integer `duration_frames`, which has no effect and is not written), which is the contract that keeps GUI-saved projects loadable by the CLI and vice versa.

The rest of Section 7 describes implemented behaviour. The only designed-but-unimplemented project-file content is the section-level `vitc` line injection, whose intended fields are given in [Section 8.2](#vitc-vertical-interval-timecode).

---

### **Top-Level Structure**

```yaml
project:
  name: "Example PAL CVBS Output"  # User-friendly name
  version: "1.0"                  # Project file version
  description: "A test output with colour bars and line injections"  # Optional

cvbs_presets:
  video_standard_preset: PAL     # PAL, NTSC, PAL_M, or SECAM (only one allowed per project)
  sample_encoding_preset: CVBS_U10_4FSC  # CVBS_U10_4FSC, CVBS_U16_4FSC, CVBS_TPG21_4FSC, CVBS_S16_4FSC, RAW_S16_28M, RAW_S16_40M
  signal_state_preset: STANDARD_STABLE_LOCKED  # STANDARD_STABLE_LOCKED; STANDARD_STABLE_UNLOCKED for SECAM (default: per standard)
  ntsc_black_setup_ire: 7.5     # NTSC and PAL-M only; allowed values: 7.5 (standard setup) or 0.0 (black = blanking); default: 7.5
  secam_field_identification: true  # SECAM only; field identification signals on lines 7-15 / 320-328; default: true
  # No other key is accepted. Field order/dominance follow the standard,
  # sample data is little-endian, and the locked/unlocked distinction is
  # carried by signal_state_preset itself — there is no separate mode key.

output:
  video_path: "out/pal_test_video.cvbs"
  signal_type: composite      # "composite" (default) or "yc"; for "yc", video_path must end in ".cvbsy"
  truth: false                # Optional; write <basename>.truth/.truth.meta picture truth
  audio_container: auto       # Optional; auto (RIFF, RF64 past the RIFF limit) or rf64 (always RF64; for testing RF64 readers)

line_injections:               # Project-wide VITS settings (sibling of output/sections)
  placement: laserdisc         # VITS placement policy: standard (default) | laserdisc | custom (omit for standard)
  vits:                        # Project-wide VITS set applied to every frame of every section
    - vits_type: "uk-national"
      target_lines: [19, 332]

laserdisc:                     # Optional; LaserDisc only (not SECAM); must set at least one key
  disc_type: CAV               # CAV or CLV; applies to every section; required when any section carries codes
  pilot_burst: false           # PAL only; 3.75 MHz pilot burst on all sync pulses (IEC 60856 §9.1.2); default: false
  vbi_burst: false             # NTSC only; colour burst also on the equalizing and broad sync lines (IEC 60857 §9.1.2); default: false
  efm_audio:                   # Optional; LaserDisc digital audio (EFM) for one channel pair (PAL/NTSC/PAL-M only)
    pair: 0                    # Channel-pair number 0–7; should be declared by at least one section
    sound: stereo              # Optional; stereo (default) or bilingual: the TOC's A0 P FRAME identification
  channel:                     # Optional; LaserVision pressing and replay channel
    fm_beat: { carrier_black_hz: 7088000, level_db: -24.0 }  # 625-line PAL only; carrier [6.9e6, 7.3e6]; level [-60, 0] dB
    group_delay: { preset: iec60856_nominal, scale: 1.0 }    # Or points_ns: [[MHz, ns], ...]; scale [-2, 2]
    response_db: [[0.0, 0.0], [4.4, -2.0], [5.0, -6.0]]      # Replay response [MHz, dB]; or response_by_picture
    field2_offset: { x_samples: 0.25, y_lines: 0.0 }         # Field-2 misregistration; x [-8, 8] samples, y [-4, 4] lines

channel:                       # Optional; pressing impairments (project-level)
  timing_offset_samples: 0.25  # Sub-sample timing offset in 4fsc samples [-8.0, 8.0]
  edge_smear: { fraction: 0.12, tau_samples: 3.0 }  # Smeared fraction [0, 0.5]; time constant (0, 100] samples

chroma_error:                  # Optional; one capture's chroma gain/phase error (not SECAM)
  gain: 1.05                   # Saturation multiplier [0.5, 1.5]
  phase_deg: 2.0               # Hue advance vs burst [-180, 180]
  line_jitter: { phase_deg: 0.5, gain: 0.01, seed: 5 }  # Per-line Gaussian σ: phase [0, 10], gain [0, 0.1]
  differential:                # Gain/phase against the luma level under the chroma, [IRE, value] curves
    gain: [[0, 1.00], [100, 0.95]]       # Gain [0.5, 1.5]
    phase_deg: [[0, 0.0], [100, 2.5]]    # Phase [-30, 30] degrees
  crosstalk: { v_to_u: 0.3, alternate_with_switch: true }  # U/V mixing [-0.5, 0.5]; alternation PAL/PAL-M only
  include_burst: false         # Apply the error to the burst as well; default: false

line_timing:                   # Optional; per-line timing error left after time-base correction
  line_ns: 4.9                 # Within-field r.m.s. shift per line, ns [0, 50]
  line_correlation: 0.6        # AR(1) correlation line to line within a field [0, 0.99]
  field_ns: 3.1                # R.m.s. offset common to a field, ns [0, 50]
  slope_ns: 3.4                # R.m.s. difference between the line's halves, ns [0, 50]
  seed: 7                      # Capture seed; absent = run-specific
  include_burst: false         # Move each picture line's burst too (not SECAM); default: false
  shared: { line_ns: 3.0, field_ns: 1.5, slope_ns: 2.0, seed: 7001 }  # Pressing layer; seed required

sections:
  - name: "Progressive Source with Laserdisc Codes"
    type: progressive
    source: "assets/test.mkv"
    duration_frames: 10
    # cadence: { pattern: "2:3", phase: A, continuity: restart }  # Optional; 2:3 pulldown of 24000/1001 film; NTSC/PAL-M only
    laserdisc:                 # Optional; disc area and biphase codes for this section
      area: programme_area     # lead_in, programme_area or lead_out
      codes:                   # No target_lines or disc_type — line placement is fixed by IEC 60856 §10
        - code_type: picture_number
          start_value: 1
        - code_type: picture_stop
        - code_type: chapter_number
          chapter: 5
        - code_type: programme_status
          programme_status: "0x8F0000"
    horizontal_resample: nearest  # Optional; nearest (default, zero-order hold) or bandlimited
    horizontal_mapping: active_window  # Optional; active_window (default, 52 us stretch) or bt601 (13.5 MHz grid from 0H)
    active_extent: window              # Optional; window (default) or source (bt601 only: paint the whole 53.33 us BT.601 span)
    chroma_line_sign:          # Optional; PAL/PAL-M only; regions in source pixels
      - region: { x: 48, y: 96, width: 96, height: 144 }
        v: follow_switch       # normal (default) or follow_switch; also u:
    luma_bandwidth:            # Optional luma low-pass for this section
      cutoff_mhz: 4.0          # -6 dB point [0.5, 2 fsc - transition/2]
      transition_mhz: 0.4      # Transition width, default 0.4 [0.1, 2.0]
    picture_response: domesday # Optional camera-chain softening; or a map of
                               # horizontal_db: [[MHz, dB], ...] and
                               # vertical_db: [[cycles/row, dB], ...]
    noise:                     # Optional noise injection for this section
      noise_db: 48.0           # Floor noise level; sets Black PSNR target [20.0–61.0 dB]
      noise_spread_db: 4.0     # White is 4 dB noisier than black; White SNR = noise_db - noise_spread_db
    audio:                     # Optional frame-locked audio channel pairs for this section
      channel_pairs:
        - pair: 0              # Channel pair 0-7
          left:                # Test tone; or file: {...} / video_audio: {...}
            waveform: sine     # sine, square, sawtooth, or triangle
            frequency: 1000.0  # Fixed-tone frequency in Hz [0, 22000]
            amplitude: 0.5     # Peak amplitude as a fraction of full scale [0.0, 1.0]
```

The `cadence` line is commented out because 2:3 pulldown applies to 525-line standards only. Keys appear in the emitter's canonical order — top level `project`, `cvbs_presets`, `output`, `line_injections`, `laserdisc`, `channel`, `chroma_error`, `line_timing`, `sections`; within a section `name`, `type`, `source`, `duration_frames`, `duration_repeat`, `start_frame`, `end_frame`, `cadence`, `laserdisc`, `line_injections`, `horizontal_resample`, `horizontal_mapping`, `active_extent`, `chroma_line_sign`, `luma_bandwidth`, `picture_response`, `osd`, `noise`, `dropouts`, `audio`. The parser does not depend on order.

#### **Asset Roots & Path Resolution**

Section `source` and `output` paths may reference a **logical asset root** with a leading `{name}` brace token, resolved to a real directory at runtime. This keeps a project portable: it references *what* an asset is, not *where* it physically lives, so projects survive reinstalls, repackaging, and moving between machines.

Built-in roots:

| Root | Meaning | Resolved location |
|------|---------|-------------------|
| `{bundled}` | Read-only assets shipped with the application | `$VIDEOSYNTH_ASSET_DIR`, else the installed `share/videosynth/assets` (found via XDG data dirs / QStandardPaths — includes Flatpak `/app/share`), else the dev `videosynth-assets/assets` directory. |
| `{user}` | The user's own writable asset library | `$XDG_DATA_HOME/videosynth/assets`, else `~/.local/share/videosynth/assets`. |
| `{project}` | The project file's own directory | Directory containing the `.yaml`. |
| `{output}` | Where this run's generated media is written | `$VIDEOSYNTH_OUTPUT_DIR` or `--output-root <path>`, else the project file's own directory. |

Resolution rules (shared by CLI and GUI via `ResolveProjectPaths` /
`ResolveAssetPath` in `path_resolution.h`), for each source/output path:

- **`{name}/rest`** → `rootDir(name) / rest` (a bare `{name}` resolves to the root directory itself). A root directory that is itself relative is anchored to the project file's directory. An **unknown** root name is a validation error.
- **Absolute or empty** → unchanged.
- **Plain relative (no token)** → the **CLI** leaves it working-directory-relative (preserving the run-from-a-base-dir convention used by the fixtures and `videosynth-assets/`); the **GUI** anchors it to the saved project file's directory so the source probe, preview, and generation resolve identically. Use `{project}/rest` for a plain relative path that must resolve the same under both.

`{output}` separates *what a project is called* from *where a particular run puts it*: a project names its artefacts relative to `{output}`, and the caller decides the directory. It defaults to the project's own directory, so a project stays self-contained when run by hand, while a batch run redirects every project at once (`scripts/run-projects.sh` sends each suite to `build/project-output/<suite>/`) and the functional test suites redirect it to a scratch directory so a test run never writes into the checked-in project tree.

The CLI seeds `{bundled}`/`{user}` from the environment and install prefix and accepts repeatable `--asset-root <name>=<path>` overrides (also usable to register additional named roots); `--output-root <path>` is shorthand for `--asset-root output=<path>`. The GUI resolves them via `QStandardPaths`. New GUI projects are saved to disk as part of the create flow so the `{project}` anchor always exists, and their default source uses `{bundled}` so a fresh project previews immediately. Newly added sections (plain and laserdisc templates alike) default to the same bundled 75% colour-bar source for the project standard's active raster rather than a placeholder file path. The exception is the film (2:3 pulldown) template, offered for 525-line projects only, which needs a 24000/1001 video: it defaults to the bundled `{bundled}/mkv/720x486/FILM_COUNTER_24P.mkv` clip.

Rather than expose these roots directly, the GUI section editor presents a section `source` as a two-way choice — **Built-in asset** or **Local file** — mapped onto the tokens above:

- **Built-in asset** composes `{bundled}/<type>/<raster>/<file>`, where `<type>` is the asset kind (`exr` still / `mkv` video), `<raster>` is derived from the project's video standard (720x576 PAL / 720x486 System-M, never a user field), and only `<file>` is chosen from a dropdown of the shipped assets. The path is always recomposed from the *current* project raster, so changing the video standard self-heals the source to the matching raster's asset.
- **Local file** is a browsed path stored as `{project}/…` when "Relative to project" is ticked or as an absolute path otherwise; a source already carrying another logical token (e.g. `{user}/…`) is preserved verbatim.

The compose/classify logic is a pure, Qt-free helper (`source_path_model.h`), independent of the resolution rules above.

#### **`laserdisc:` Block (Optional, Project-Level)**

The `laserdisc:` block holds everything about a project that is specific to LaserDisc (LaserVision): the disc format, the LaserVision signal options, EFM digital audio and the LaserVision pressing and replay channel. It is parsed into `LaserdiscParameters` (`Project::laserdisc`). A project that is not a disc has no `laserdisc:` block. Each section that belongs to the disc carries its own section `laserdisc:` block (`area` and `codes`; see [Laserdisc Biphase Encoding](#laserdisc-biphase-encoding)); a section `laserdisc:` block in a project without the top-level block is a validation error.

| Key | Type | Required | Range / Values | Description |
|-----|------|----------|----------------|-------------|
| `disc_type` | string | No | `CAV`, `CLV` | Disc format for the whole project. Required as soon as any section carries biphase `codes`; setting it also turns on the disc VITS rules (reserved address-code lines; VIRS on NTSC/PAL-M). An EFM-only or pilot-burst-only project may omit it. |
| `pilot_burst` | bool | No | default `false` | PAL only: 3.75 MHz pilot burst on every sync pulse (IEC 60856 §9.1.2; see Section 9). |
| `vbi_burst` | bool | No | default `false` | NTSC only: colour burst kept on the equalizing and broad sync lines (IEC 60857 §9.1.2; see Section 9). |
| `efm_audio` | map | No | — | LaserDisc digital audio for one channel pair; see below. |
| `channel` | map | No | — | LaserVision pressing and replay channel; see below. |

Rules:
- The block must set at least one key. An empty block, an unknown key, a non-string `disc_type`, or a non-boolean `pilot_burst`/`vbi_burst` is a parse error.
- `disc_type` other than `CAV`/`CLV` is a validation error, as is a section with biphase codes in a project without `disc_type`.
- The whole block on a SECAM project is a validation error (there is no SECAM LaserVision format).
- LaserDisc keys are accepted only in the `laserdisc` blocks. Each of these keys is a parse error whose message names the replacement (`ReportMovedKeys` in the parser): `cvbs_presets.pal_laserdisc_pilot_burst` → `laserdisc.pilot_burst`, `cvbs_presets.ntsc_laserdisc_vbi_burst` → `laserdisc.vbi_burst`, `output.efm_audio` → `laserdisc.efm_audio`, `line_injections.disc_type` → `laserdisc.disc_type`, `channel.fm_beat` → `laserdisc.channel.fm_beat`, `sections[].section_type` → `sections[].laserdisc.area`, and a section `line_injections` entry with `type: laserdisc` → `sections[].laserdisc.codes`. `scripts/migrate_laserdisc_keys.py` rewrites project files that use them.

##### **`efm_audio`**

The `laserdisc.efm_audio:` block selects **one** audio channel pair to be additionally encoded as a LaserDisc digital audio (EFM) channel stream, written as `<basename>.efm` with a `<basename>.efm.meta` frame-index sidecar beside that pair's WAV track. The pair's WAV output and every other pair are unaffected; the pair's content (tones, file or video soundtrack) is shared between the two paths and declared only in the per-section [`audio:`](#audio-sub-key-optional-per-section) blocks. Tones are synthesised directly at 44 100 Hz; file and video audio are read a second time, resampled to 44 100 Hz. The encoding is described in [LaserDisc Digital Audio (EFM) Output](#laserdisc-digital-audio-efm-output).

| Key | Type | Required | Range / Values | Description |
|-----|------|----------|----------------|-------------|
| `pair` | int | Yes | 0–7 | Channel pair to encode. Presence of the `efm_audio:` block is what enables the output; omit the block to disable it. |
| `sound` | string | No | `stereo` (default), `bilingual` | Digital sound the lead-in TOC declares in the A0 P FRAME: PAL 22/23 (IEC 60856:1986 Amd 2, 13.5.2), NTSC and PAL-M 12/13 (IEC 60857:1986 Amd 2, 13.6.2). Only the identification code changes. |

Constraints:

- **PAL, NTSC and PAL-M only** — LaserDisc digital audio is defined by IEC 60856:1986 Amd 2 clause 13 (625-line PAL) and IEC 60857:1986 Amd 2 clause 13 (525-line); PAL-M discs take the 525-line definition (NTSC frame rate and sample sequence, 525-line TOC identification). SECAM is a validation error.
- **The pair must be declared** — if no section declares `pair`, a warning is emitted and no `.efm` file is written.
- **Track rules** — the disc areas come from each section's `laserdisc.area`: one track per `programme_area` section, maximum 79 (IEC 60856 Amd 2, 13.5.3.3 / IEC 60857 Amd 2, 13.6.3.3); tracks shorter than 4 s (6 s for track 1, whose first 2 s are the mandatory pause) and a project with no `lead_in` section (no TOC is emitted) produce warnings.

Example YAML:

```yaml
laserdisc:
  efm_audio:
    pair: 0
```

##### **`channel`**

`laserdisc.channel:` is the LaserVision pressing and replay channel (`LaserdiscChannelParameters`): what the glass master, the disc and a player's replay path do to the video signal. Like the general [`channel:`](#channel-block-optional-project-level) block it belongs to the pressing, so every project that models one pressing uses the same settings. The block must set at least one key.

| Key | Type | Required | Range | Description |
|-----|------|----------|-------|-------------|
| `fm_beat.carrier_black_hz` | float | No (default 7.088e6) | [6.9e6, 7.3e6] | FM video carrier at black. |
| `fm_beat.level_db` | float | Yes, with `fm_beat` | [−60, 0] | Beat level relative to the local chroma amplitude on a 50 IRE colour. |
| `group_delay.preset` | string | One of `preset`/`points_ns` | `iec60856_nominal` | The nominal IEC 60856 §9.1.6 pre-distortion, relative to 0.5 MHz (0, −10, −35, −85, −135, −200 ns at 0.5, 2.0, 3.0, 4.0, 4.43, 4.8 MHz). |
| `group_delay.points_ns` | list of `[MHz, ns]` | One of `preset`/`points_ns` | MHz strictly ascending in [0, 4fsc Nyquist]; ns in [−1000, 1000] | A custom group-delay curve. |
| `group_delay.scale` | float | No (default 1.0) | [−2.0, 2.0] | Fraction of the curve left in the signal; −1 models a replay filter applied to a signal that never carried the pre-distortion. |
| `response_db` | list of `[MHz, dB]` | No | MHz strictly ascending in [0, 4fsc Nyquist]; dB in [−60, +20] | Linear-phase replay amplitude response. |
| `response_by_picture` | list of `{picture, response_db}` | No | ≥ 2 entries; `picture` ≥ 1, strictly ascending | Replay response at disc positions, interpolated in picture number. |
| `field2_offset.x_samples` | float | One of the two | [−8.0, 8.0] | Field-2 horizontal misregistration in 4fsc samples. |
| `field2_offset.y_lines` | float | One of the two | [−4.0, 4.0] | Field-2 vertical misregistration in frame lines. |

Rules:
- An empty block, an unknown key, a non-numeric value, a `group_delay` with both or neither of `preset` and `points_ns`, an unknown `preset`, a `[frequency, value]` entry that is not a numeric pair, a `response_by_picture` entry without both keys, or `fm_beat` without `level_db` is a parse error. Out-of-range or non-finite values are validation errors.
- `fm_beat` and `group_delay.preset: iec60856_nominal` on any standard but 625-line PAL are validation errors. `response_db` together with `response_by_picture`, fewer than two `response_by_picture` entries, or pictures that do not ascend are validation errors.
- **FM beat.** A port of the reference model `_beat_basis` (domesday-aiv-restore `newdecode/deherring.py`, model-2026-10-27b), with videosynth's separate C buffer in place of the reference's FFT chroma mask: composite → IRE; 400/100 ns bilinear pre-emphasis started at the first sample's level; analytic chroma `C + jH{C}` from the picture line windows only (the chroma-error Hilbert FIR, `picture_chroma.h`); carrier `f_c = f0 + 8 kHz/IRE·(ip − (1 − γ)·Re(ca·H_pre(f_sc)))`, γ = 0.4; phase `Φ = Σ 2π f_c / f_s` from 0 at the frame start; amplitude `am = (lf − f_sc)/3e9 · exp(α(lf − 7.5 MHz)/1 MHz)`, α = −1, `lf` the box(4)·box(17)-filtered carrier; `Re(e^{jΦ}·am·conj(ca))`; de-emphasis; then a 255-tap Kaiser-windowed band-pass (2.2–3.9 MHz with the reference's 0.3 MHz ramps). The result is scaled by `10^(level_db/20)` over the basis gain of a flat colour at the 50 IRE carrier and added to Y inside the picture line windows (VITS target lines excluded). It is a function of the frame's error-free Y and C, so every capture of one pressing carries the same beat; the chroma error and both noise layers come after it. The constants are named after the reference in `fm_beat_model.h`; `scripts/generate_fm_beat_reference.py` writes the golden vectors the unit test compares against (within 1e-3 of the beat's peak).
- **Replay filter.** `group_delay` (scaled curve, breakpoints joined by straight lines and held beyond the ends) and `response_db`/`response_by_picture` (dB against MHz, joined by straight lines and held beyond the ends) form one 255-tap FIR (`ReplayChannelFilter`) designed by frequency sampling with a Hann window: the all-pass group delay and the linear-phase amplitude response, with delays relative so low frequencies keep their timing. It filters Y and C of the whole frame (sync, burst, VBI and VITS included) circularly within the frame, after the beat; Y is clamped to the legal composite range and C is not. With `response_by_picture` the filter is designed per frame from the frame's picture number, `FrameEnrichment::disc_frame_index` + 1 (the key the shared noise layer uses), interpolating each frequency's dB linearly between the bracketing entries. `scale: 0`, an all-zero curve and an all-0 dB response are the identity and are not processed.
- **Field-2 offset.** Applied by the Generation Stage, not the Channel Stage: field 2 reads its rows from an offset copy of its source picture (`OffsetSourceImage`) before encoding, so its chroma stays correctly modulated. `x_samples` is converted to source pixels across the active window; whole-number offsets are exact shifts and fractional ones a separable 16-tap Kaiser-windowed-sinc interpolation (β = 8) normalised to unit DC gain, with edge-clamped positions. Field 1 is untouched, zero offsets are the identity, and the picture truth carries the offset.

#### **`channel:` Block (Optional, Project-Level)**

The `channel:` block describes the pressing and the channel it is read through, as opposed to one capture. Every project that models one pressing must use the same block; capture noise and dropouts may differ between them.

The block must set at least one key.

| Key | Type | Required | Range | Description |
|-----|------|----------|-------|-------------|
| `timing_offset_samples` | float | No | [−8.0, 8.0] | Sub-sample timing offset in 4fsc samples; positive values make the signal arrive later. |
| `edge_smear.fraction` | float | Yes, with `edge_smear` | [0, 0.5] | Smeared fraction c of the signal. |
| `edge_smear.tau_samples` | float | Yes, with `edge_smear` | (0, 100] | Smear time constant in 4fsc samples. |

Rules:
- Block absent → no channel processing. An empty block, an unknown key, a missing required key or a non-numeric value is a parse error; an out-of-range value is a validation error. `fm_beat` here is a parse error naming `laserdisc.channel.fm_beat`.
- An offset of exactly 0 and a smear fraction of exactly 0 are not processed, so each leaves the output bit-identical to the key being absent.
- The Channel Stage runs the steps in disc order: the LaserVision channel's FM beat and replay filter ([`laserdisc.channel`](#laserdisc-block-optional-project-level)), then edge smear, then timing offset. The beat and the replay filter belong to the disc, so the readout smear and the sampling offset apply to them. Each step rounds to the fixed-point step and clamps Y to the legal composite range used by noise injection (`SampleClampBoundsFor`); C is zero-centred and saturated chroma legitimately exceeds that range, so it is never clamped and is left to the output stage.
- **Timing offset.** Applies to Y and C over the whole frame (sync, VBI and VITS included) with circular wrap within the frame; the frame boundary lies in vertical blanking, so only sync and equalising pulses wrap. The integer part is an exact index shift. The fractional part is a 32-tap Kaiser-windowed-sinc fractional-delay FIR (`kTimingOffsetHalfTaps = 16`, β = `kTimingOffsetKaiserBeta = 8`), normalised to unit DC gain: within 0.001 dB and 0.0002 sample of ideal, complex error below −76 dB, up to 6 MHz at both 4fsc rates.
- **Edge smear.** `H(z) = (1 − c) + c(1 − a)/(1 − a z⁻¹)`, `a = exp(−1/τ)`, over Y and C of the whole frame, VITS included. The step response is `1 − c·aⁿ⁺¹` and the DC gain 1. The IIR state is primed circularly over the frame's last ⌈20τ⌉ samples (`kEdgeSmearWarmupTaus`), so each frame's result depends on that frame alone.
- The stage runs before noise, so both noise layers keep their configured spectrum. The noise stage delays the shared (pressing) layer by the same `timing_offset_samples` with the same `TimingOffsetFilter`, since a real capture reads the pressing noise off the disc with the picture; the capture layer stays on the output grid. The smear and the LaserVision channel (beat and replay filter) are not applied to the shared layer.

`timing_offset_samples` lives in `channel:` rather than `output:` because it is a property of the pressing, not of the output file.

#### **`chroma_error:` Block (Optional, Project-Level)**

The `chroma_error:` block describes the chroma path of the player that made one capture, so captures of one pressing may differ in it.

| Key | Type | Required | Range | Description |
|-----|------|----------|-------|-------------|
| `gain` | float | No | [0.5, 1.5] | Chroma amplitude multiplier. Default 1.0. |
| `phase_deg` | float | No | [−180.0, 180.0] | Chroma phase advance relative to burst, in degrees. Default 0.0. |
| `line_jitter.phase_deg` | float | No | [0.0, 10.0] | Per-line phase standard deviation, in degrees. |
| `line_jitter.gain` | float | No | [0.0, 0.1] | Per-line gain standard deviation. |
| `line_jitter.seed` | int | No | any int64 | Fixed jitter seed. If absent, a seed drawn when the pipeline is constructed is used, so the jitter differs between runs. |
| `differential.gain` | list of `[IRE, gain]` | One of `gain`/`phase_deg`, with `differential` | IRE [−50, 150] strictly ascending; gain [0.5, 1.5] | Chroma gain against the luma level under the chroma. |
| `differential.phase_deg` | list of `[IRE, degrees]` | One of `gain`/`phase_deg`, with `differential` | IRE [−50, 150] strictly ascending; phase [−30, 30] | Chroma phase advance against the luma level under the chroma. |
| `crosstalk.v_to_u` | float | One of `v_to_u`/`u_to_v`, with `crosstalk` | [−0.5, 0.5] | Fraction of decoded V added to U. |
| `crosstalk.u_to_v` | float | One of `v_to_u`/`u_to_v`, with `crosstalk` | [−0.5, 0.5] | Fraction of decoded U added to V. |
| `crosstalk.alternate_with_switch` | bool | No | `true`/`false` | Multiply the crosstalk by the line's PAL V-switch sign (PAL/PAL-M only). Default `false`. |
| `include_burst` | bool | No | `true`/`false` | Apply the error to the burst as well (a whole chroma path, or an FM/MTF loss). Default `false`. |

Rules:
- Block absent → no processing. An empty `chroma_error:`, `line_jitter:`, `differential:` or `crosstalk:` block (one setting only `include_burst` counts as empty), an unknown key, a non-numeric value or a non-boolean `include_burst` is a parse error; out-of-range or non-finite values are validation errors. SECAM is a validation error (no quadrature chroma), as is `crosstalk.alternate_with_switch: true` on NTSC (no V-switch).
- Gain 1, phase 0, no jitter (or zero deviations), an identity `differential` and zero `crosstalk` terms are not processed, so the output is bit-identical to the block being absent.
- Picture chroma by default: the picture window (`GetActiveRasterGeometry`, `ActivePictureEndSamples`) of horizontal-sync active picture lines, less every project VITS target line. Burst, VBI, VITS and blanking samples are untouched, so a burst-locked decoder sees a real hue/saturation error.
- With `include_burst`, the burst window of every line (`BuildBurstLineWindows`: the burst gate widened by `kBurstWindowGuardSamples = 8` each side, covering the largest channel timing offset) is rotated as well. A picture line's burst takes that line's own θ and g, jitter included; every other line's burst (VBI and VITS lines) takes the constants. The jitter draws are unchanged, so turning the flag on changes the bursts and nothing else. A burst-referenced decoder then sees a gain it can measure and correct and no hue error against burst. The burst is short against the Hilbert transformer and its quadrature is the true transform of the gated burst, so a burst rotation is accurate to about 1° and 3 % (a pure gain is exact).
- On each picture line `C ← g·(C·cos θ − Ĉ·sin θ)`, where Ĉ is the Hilbert transform of the line's active-window samples alone (zero outside, so burst cannot leak in). The transformer (`DesignChromaHilbertKernel`) is a 47-tap Kaiser-windowed ideal Hilbert FIR (`kChromaHilbertHalfTaps = 23`, β = `kChromaHilbertKaiserBeta = 8`; odd taps only), within 10⁻⁴ of −j from 2 MHz to Nyquist − 2 MHz at both 4fsc rates (2–6.87 MHz at 625-line, 2–5.16 MHz at 525-line), covering every chroma band. The 525-line Nyquist (7.16 MHz) rules out a 2–7 MHz band there.
- With `differential`, g is also multiplied and θ advanced sample by sample by the curves' values at the luma level under each chroma sample, `100·(Y − blanking)/(white − blanking)` IRE (breakpoints joined by straight lines and held beyond the ends); a burst under `include_burst` takes the values at 0 IRE.
- With `crosstalk`, applied first, each line is demodulated against the subcarrier reference it was modulated with (U on the sin axis, V on the cos axis, with the line's V-switch sign), mixed as `U' = U + a·v_to_u·V`, `V' = V + a·u_to_v·U` (a = the line's V-switch sign with `alternate_with_switch`, otherwise 1), and remodulated before the gain and phase are applied.
- θ and g are the constants plus, with jitter, per-line Gaussian deviations. The jitter RNG is `std::mt19937_64` seeded with `DeriveImpairmentSeed(seed, kChromaJitterSeedDomain, output_frame_index)`; each picture line draws two unit normals in frame order (phase, then gain) whether or not each deviation is set. Chroma error is a capture property, so it is keyed by output position, not disc position.
- C is not clamped; the output stage quantises it.
- The stage runs after the channel stage (pressing impairments see error-free chroma) and before noise.

#### **`line_timing:` Block (Optional, Project-Level)**

The `line_timing:` block models the per-line timing error of the active picture that a time-base corrector leaves (decode-orc/videosynth#19). Its own keys are the capture layer, drawn afresh by every capture; `shared:` is the pressing layer, recorded on the disc and identical in every capture of the pressing.

| Key | Type | Required | Range | Description |
|-----|------|----------|-------|-------------|
| `line_ns` | float | One of `line_ns`/`field_ns`/`slope_ns`/`shared` | [0, 50] | Within-field r.m.s. shift of each line, in ns. Default 0. |
| `line_correlation` | float | No | [0, 0.99] | AR(1) correlation of the shift and slope processes, line to line within a field. Default 0. |
| `field_ns` | float | As `line_ns` | [0, 50] | R.m.s. offset common to a field, in ns. Default 0. |
| `slope_ns` | float | As `line_ns` | [0, 50] | R.m.s. difference between the shifts of the line's two halves (velocity error), in ns. Default 0. |
| `seed` | int | No | any int64 | Capture seed. If absent, a seed drawn when the pipeline is constructed is used. Needs a capture figure. |
| `include_burst` | bool | No | `true`/`false` | Move each picture line's burst window (C) with the line. Not SECAM. Default `false`. |
| `shared` | map | No | — | Pressing layer: `line_ns`, `line_correlation`, `field_ns`, `slope_ns` (one figure required) and a required `seed`. |

Rules:
- Block absent, or every figure zero → no processing; output bit-identical. An empty block (only `line_correlation`, `seed` or `include_burst` counts as empty), an empty `shared:`, a top-level `seed` without a capture figure, an unknown key, a non-numeric figure, a non-integer seed or a non-boolean `include_burst` is a parse error; out-of-range or non-finite figures, `shared:` without `seed`, and `include_burst` on SECAM are validation errors.
- Model (`DrawLineTimingErrors`): per frame, per field (field 1 first), one unit normal for the field offset `F = field_ns·e`, then two per frame line of the field in line order. Shift and slope are stationary AR(1) processes over every line of the field, `x[0] = σe[0]`, `x[k] = r·x[k−1] + √(1−r²)·σ·e[k]`; the line's shift is `F + x[k]`. Every draw is made whether or not its figure is set.
- Application: inside each picture line window (`BuildPictureLineWindows`), Y and C are replaced by `VariableDelayInterpolator::At(source, n − d(n))`, `d(n) = shift + slope·(n − c)/(W/2)` in samples, with `c` the centre and `W` the width of a full active line (`active_window_start/end_samples`). The interpolator is a 32-tap Kaiser-windowed sinc (β = 8, as `TimingOffsetFilter`), tabulated at 512 fractional phases and interpolated linearly between them, normalised to unit DC; integer positions are exact. Reads beyond the frame clamp to its ends. Y is clamped to the composite bounds; C is not.
- Keying: capture layer `DeriveImpairmentSeed(seed or run base seed, kLineTimingSeedDomain, output frame)`; pressing layer `DeriveImpairmentSeed(shared.seed, kSharedLineTimingSeedDomain, disc_frame_index)`. The two layers' errors add.
- The picture truth is taken in generation, so it is the unjittered picture.

#### **`noise:` Sub-Key (Optional, Per-Section)**

The `noise:` block enables per-section additive Gaussian noise injection targeting orc-gui Black PSNR and White SNR metrics.

| Key | Type | Required | Range | Description |
|-----|------|----------|-------|-------------|
| `noise_db` | float | Conditional | [20.0, 61.0] | Noise floor in dB; sets Black PSNR target. Required if `noise_spread_db` is present. |
| `noise_spread_db` | float | No | [0.0, `noise_db`−20.0] | White is this many dB noisier than black; White SNR target = `noise_db` − `noise_spread_db`. Defaults to 0.0. |
| `noise_seed` | int | No | any int64 | Fixed RNG base seed for reproducible output. If absent, a seed drawn once per run is used, so the noise differs between runs. |
| `spectrum` | list of `[MHz, dB]` | No | see below | Capture-layer spectrum shape. Requires `noise_db`. With `spread_spectrum` set, it shapes the floor only. |
| `spread_spectrum` | list of `[MHz, dB]` | No | see below | Shape of the level-dependent (k·Y) term alone, drawn independently of the floor. Requires `noise_db`. Absent → the level term follows `spectrum`. |
| `shared` | map | No | — | Shared (pressing) layer: `noise_db` (required, [20.0, 61.0]), `noise_seed` (required), `spectrum` (optional), `level_term` (optional). No `noise_spread_db`. |
| `shared.level_term` | map | No | — | Level-dependent pressing component: `noise_db` (required, [20.0, 61.0]), `level_db` (required, `[mV, dB]` curve, ≥ 1 point, mV strictly ascending in [0, 800], dB in [−60, +20]), `spectrum` (optional). |

Rules:
- Neither key present → no noise injection (pass-through).
- Only `noise_db` present → floor-only noise; White SNR = Black PSNR = `noise_db`.
- Both present → two-component model; `noise_db − noise_spread_db ≥ 20.0` is enforced.
- `noise_spread_db`, `spectrum` or `spread_spectrum` without `noise_db` → parse error.
- `spread_spectrum` with `noise_spread_db` 0 → warning (no level term to shape).
- Only `shared` present → pressing noise only, no capture layer.
- `spectrum` (either layer) and `spread_spectrum`: ≥ 1 point, frequencies strictly ascending in [0, 4fsc Nyquist] (2·f_sc; noise is shaped at 4fsc before RAW encodings are resampled, so the bound is the same for every preset), `relative_db` in [−60, +40]. Levels are interpolated linearly in dB against MHz with the end values held; the table sets the shape only, since the shaping filter is normalised to unit power gain.

**Capture vs shared layer.** The capture layer models one playback and keeps the (seed, section index, output frame) keying. The shared layer models the pressing: it is keyed by `FrameEnrichment::disc_frame_index` only (picture number − 1 on a video-cadence CAV frame carrying a picture number; output position + first-picture offset on a 2:3 frame; otherwise running on from the frame before, or counting back from the first numbered frame), so captures of one pressing carry identical pressing noise on the same picture whatever their section layout, start point, skips or replays. Its constant component has no level dependence; the optional `level_term` follows a piecewise-linear dB curve against the pressing picture's luma (mV above blanking, the same scale on every standard), read from Y as generated, before the channel stage, so it too is identical across captures whatever the capture-side signal. The curve may fall with level, which the capture layer's σ² = σ_f² + (k·Y)² cannot express. It is delayed by `channel.timing_offset_samples` with the picture, so a capture whose own offset differs from its pressing's still carries the pressing noise on the same picture samples. A warning is raised for `shared` on a CAV section without a `picture_number` code.

**Lower bound (20.0 dB)**: at 20 dB, σ_noise ≈ 10 IRE ≈ 70 mV (PAL). Approaching the sync pulse amplitude; sync separator reliability degrades below this threshold.

**Upper bound (61.0 dB)**: above 61 dB, injected noise would be smaller than the 10-bit quantisation noise floor (~0.085 IRE) and would have no measurable effect in orc-gui.

#### **`dropouts:` Sub-Key (Optional, Per-Section)**

The `dropouts:` block enables per-section dropout simulation. Two independent dropout types are supported: `random` (surface/media degradation modelled as a Poisson process) and `scratch` (radial physical defect with a triangular amplitude envelope that spans multiple frames).

**`random:` block** — Poisson random dropouts:

| Key | Type | Required | Range | Description |
|-----|------|----------|-------|-------------|
| `scale` | int | Yes | [1, 20] | Severity scale. `0` disables random dropouts (equivalent to omitting the block). |
| `seed` | int | No | any int64 | Fixed RNG seed for reproducible output. If absent, a run-specific seed is used. Required with `anchor: disc`. |
| `flagged` | bool | No | `true`, `false` | Default `true`. `false` applies the events but writes no sidecar rows for them. |
| `anchor` | string | No | `section`, `disc` | Default `section`. `disc` keys the events by disc position instead of section and output position. |

**`scratch:` block** — persistent radial scratch defects:

| Key | Type | Required | Range | Description |
|-----|------|----------|-------|-------------|
| `scale` | int | Yes | [1, 20] | Severity scale. `0` disables scratch dropouts (equivalent to omitting the block). |
| `seed` | int | No | any int64 | Fixed RNG seed for reproducible output. If absent, a run-specific seed is used. Required with `anchor: disc`. |
| `flagged` | bool | No | `true`, `false` | As for `random`. |
| `anchor` | string | No | `section`, `disc` | As for `random`. |

**Scale mapping (exponential)** — `DeriveRandomDropoutParams` / `DeriveScratchDropoutParams` in `include/videosynth/dropout_scale.h`, with $t = (\text{scale} - 1)/19$:

| Parameter | Formula | Scale 1 | Scale 10 | Scale 20 |
|-----------|---------|---------|----------|---------|
| Random frequency (events/frame, Poisson mean) | $0.5 \times 400^t$ | 0.5 | ~8.5 | 200 |
| Random min duration (samples) | $\max(1, \operatorname{round}(5 \times 10^t))$ | 5 | 15 | 50 |
| Random max duration (samples) | $\max(\text{min}+1, \operatorname{round}(50 \times 8^t))$ | 50 | ~134 | 400 |
| Scratch count | $\max(2, \operatorname{round}(2 \times 20^t))$ | 2 | 8 | 40 |
| Scratch max lifespan (frames) | $\max(1, \operatorname{round}(2 \times 250^t))$ | 2 | ~27 | 500 |
| Scratch max peak width (samples) | $\max(1, \operatorname{round}(5 \times 400^t))$ | 5 | ~85 | 2000 |

Rules:
- A `dropouts:` block with both `random.scale = 0` and `scratch.scale = 0` (or neither sub-block present) is a validation error — omit the `dropouts:` block entirely to disable.
- `scale` outside `[1, 20]` is a validation error.
- If `scratch.scale > 0` and the derived maximum scratch lifespan exceeds an integer `section.duration_frames`, a **warning** is emitted (scratch events may never reach their peak amplitude within the section). Sections with `duration_frames: "all"` are not checked.

**Flagging and anchoring:**
- `flagged: false` changes no random draw: the same project with `flagged: true` reproduces the same events. Unflagged events are applied but contribute no `dropout_run` rows; the sidecar is still created whenever any section has dropouts. The two types are flagged independently.
- `anchor: section` (default) seeds random dropouts from (seed, section index, output frame) and scratch events from (seed, section index, event index).
- `anchor: disc` seeds random dropouts from `DeriveImpairmentSeed(seed, kRandomDropoutSeedDomain, disc_frame_index)`, with no section index, so captures of one pressing carry them on the same picture. Scratch events are seeded from (seed, the disc frame index of the section's first frame, event index) using `kScratchDropoutSeedDomain`, and their lifespans run from that frame. A replay section with the same `picture_number` `start_value` therefore repeats them. Disc frames run on one per frame within a section, so the section's first disc frame is the frame's `disc_frame_index` less its `section_frame_index`.

**Sidecar output**: when any section has dropout injection enabled, the pipeline creates a companion SQLite file at `<metadata_stem>.dropouts.meta` (where `<metadata_stem>` is the derived, video-colocated metadata path; schema version 5) with a single table `dropout_run(cvbs_file_id, frame_id, sample_start, sample_count, severity)`. Severity is `25` for non-visible VBI runs and `75` for runs intersecting the active picture.

Example YAML:

```yaml
sections:
  - name: "GoodLaserdisc"
    type: progressive
    source: "assets/clip.mkv"
    duration_frames: 50
    noise:
      noise_db: 50.0
    dropouts:
      random:
        scale: 5
        seed: 42
      scratch:
        scale: 3
```

---

#### **`audio:` Sub-Key (Optional, Per-Section)**

The `audio:` block declares a list of **audio channel pairs** for a section, each carrying one kind of stereo content for the exact duration (in frames) of that section: synthetic test tones, an audio file, or the soundtrack of the section's video. Following the CVBS File Format Specification (Audio Data / SMPTE 272M-1994), a project may carry up to **8 channel pairs** (0–7, i.e. up to 16 SMPTE 272M channels). Each declared channel pair is written as its own frame-locked stereo WAV track alongside the CVBS/Y-C output as `<basename>_audio_<pair>.wav` (the basename is derived from `output.video_path` by stripping a trailing `.cvbs` or `.cvbsy` suffix).

Design decisions:
- **One WAV file per channel pair** — the set of emitted pairs is the union of the pair numbers declared across all sections. Every pair file spans the whole output; a section that omits a pair emits silence for its frames, and an omitted `left`/`right` channel is stored as all-zero silence (SMPTE 272M §6.4).
- **One content kind per pair** — tones (`left:`/`right:`), `file:` or `video_audio:`; combining kinds is a parse error, and the tone rules (waveform, ramp, amplitude) apply only to tone pairs.
- **Independent left/right channels** — each tone pair has separate `left:` and `right:` tone descriptors, so the two interleaved channels (odd = left, even = right) can differ or one can be silent.
- **RIFF or RF64 by size** — CVBS File Format Specification v1.8.0 (Audio Data, RF64 for Long Recordings): `AudioTrackGenerator` sums the per-frame sample counts before opening the writers and passes the total to `AudioWavWriter::BeginWrite`, which picks the container up front. A file whose RIFF chunk size would exceed `0xFFFFFFFE` is written as RF64 (EBU Tech 3306: `RF64` id, `ds64` chunk with the 64-bit RIFF size, data size and sample count, 32-bit sizes `0xFFFFFFFF`, 80-byte header); every other file keeps the canonical 44-byte RIFF header. All pairs share the total, so they always share the container. `FinalizeWrite` rejects a sample count that differs from the declared total. `output.audio_container: rf64` (`AudioContainerMode::kRf64`, chosen through `AudioWavWriter::SelectContainer`) writes the same RF64 layout whatever the length, so RF64 readers can be tested on short projects; as the specification requires RIFF for audio that fits, `AudioTrackGenerator::Begin` logs one warning per output when it forces RF64 on such audio, and the validator warns when the key is set on a project without audio.
- **Fresh start per section run** — each contiguous run of output frames sharing one section restarts tone oscillators at phase 0 and plays an audio file from its start. A video soundtrack is placed by source frame instead (below).

**Frame lock** — every track is stereo, 24-bit signed little-endian PCM (RIFF/WAVE, format tag `0x0001`) at 48000 Hz, synchronous with video (SMPTE 272M §1.2). The per-frame sample count follows output position:

| Preset | `fmt` `nSamplesPerSec` | Samples/frame |
|--------|------------------------|---------------|
| `PAL` | 48000 | 1920 (constant) |
| `NTSC` | 48000 | 1602/1601 (SMPTE 272M §14.3 five-frame sequence: 1602, 1601, 1602, 1601, 1602 → 8008 per 5 frames) |
| `PAL_M` | 48000 | 1602/1601 (as NTSC) |
| `SECAM` | 48000 | 1920 (constant, as PAL) |

**`audio:` fields**:

| Key | Type | Required | Description |
|-----|------|----------|-------------|
| `channel_pairs` | list | Yes | One entry per channel pair (below). |

**`channel_pairs[]` entry**:

| Key | Type | Required | Range / Values | Description |
|-----|------|----------|----------------|-------------|
| `pair` | int | Yes | 0–7 | Channel-pair number; names the `_audio_<pair>.wav` file and the `audio_channel_pair` metadata row. Unique within a section. |
| `description` | string | No | — | Human-readable label recorded in the `audio_channel_pair` metadata (e.g. `Analogue stereo`, `Commentary`). |
| `left` | map | No\* | tone descriptor (below) | The odd (first) interleaved channel. Omitted → silent. |
| `right` | map | No\* | tone descriptor (below) | The even (second) interleaved channel. Omitted → silent. |
| `file` | map | No\* | `path` (string, required), `repeat` (bool, default `false`) | WAV or FLAC file; `path` resolves through the asset roots like `source`. |
| `video_audio` | map | No\* | `stream` (int ≥ 0, default `0`) | Audio stream of the section's video source, counted among its audio streams. |

\* A pair names exactly one kind: tones (at least one of `left`/`right`; a tone pair with no active channel is rejected), `file`, or `video_audio`.

**Channel tone descriptor** (`left:` / `right:`):

| Key | Type | Required | Range / Values | Description |
|-----|------|----------|----------------|-------------|
| `waveform` | string | No | `sine`, `square`, `sawtooth`, `triangle` | Oscillator shape. Default `sine`. Waveforms are naive (non-band-limited) — acceptable for test signals. |
| `frequency` | float | No | [0, 22000] Hz | Fixed-tone frequency, used when no `ramp:` block is present. Default `1000.0`. |
| `amplitude` | float | No | [0.0, 1.0] | Peak amplitude as a fraction of full scale. Default `0.5`. |
| `ramp:` | map | No | — | Optional frequency-sweep block (below); mutually exclusive with the fixed `frequency` mode — a tone that sets both `ramp:` and `frequency` is a validation error. The emitter writes no `frequency` on ramp tones. |

**`ramp:` block** — frequency sweep:

| Key | Type | Required | Range / Values | Description |
|-----|------|----------|----------------|-------------|
| `start` | float | Yes | [0, 22000] Hz | Sweep start frequency. |
| `end` | float | Yes | [0, 22000] Hz | Sweep end frequency. |
| `mode` | string | No | `up`, `down`, `bounce` | `up` = start→end, `down` = end→start, `bounce` = start→end→start over the ramp span. Default `up`. |
| `period` | float | No | [0, section duration s] | `0` (default) sweeps once over the whole section run; `> 0` makes one sweep last this many seconds and repeat until the section ends. |

Frequency semantics: instantaneous frequency drives a phase accumulator (`phase += 2π·f(t)/fs`) so swept tones stay continuous within a section run. All frequencies (fixed and ramp `start`/`end`) must lie in `[0, 22000]` Hz — safely below the 24 kHz Nyquist limit of the 48 kHz sampling rate.

**File and video content**: samples are decoded by an external `ffmpeg` process (`ffmpeg [-ss t] -i <src> -map 0:a:<n> -ac 2 -ar <rate> -f s32le -`), so mono is duplicated to both channels, more than two channels are downmixed, any input rate is resampled, and the 32-bit samples are rounded to 24 bits (`ConvertSample32To24`). A file plays from its first sample at each section-run start; at its end the rest of the run is silent, or the file reopens from the start when `repeat` is true. A video soundtrack follows the picture: output frame *k* takes the samples at its source time, `index / source frame rate + fields / field rate` after the first video frame (an input seek from the container start, offset by the probed video start time). A video-cadence frame is at its own source frame with no fields; a 2:3 pulldown frame is `FrameScheduleItem::source_time`, the range's first film frame plus the output fields since the current pass through the range began, so film sound plays in real time (four 24000/1001 film frames last exactly five output frames). While each frame's time is one output frame after the previous one (within half a sample) the stream is read continuously; any other step (a looping fixed duration, a `duration_repeat` pass) reopens it at the new time. Frames before the soundtrack's first sample, or after its last, are silent. Validation (with the CLI/generation probes) checks that a file exists, has a `.wav`/`.flac` extension and one or two channels, that a `video_audio` section source is a video with that audio stream, and warns when a non-repeating file is shorter than its section; resampling and downmixing are logged at info level.

**Output-stream alignment**: per-frame sample counts follow the **output** frame stream whatever a pair carries. The generator is driven with the output-order frame sequence, preserving each track's sample-count alignment. Sections with no `audio:` block emit silence for their frame span across every pair. When at least one pair is declared, one `audio_channel_pair` row per pair (with its optional `description`) is written to the `.meta` database.

Example YAML:

```yaml
sections:
  - name: "StereoAndCommentary"
    type: progressive
    source: "assets/bars.exr"
    duration_frames: 8
    audio:
      channel_pairs:
        - pair: 0
          description: Analogue stereo
          left:  { waveform: sine, frequency: 1000.0, amplitude: 0.5 }
          right: { waveform: sine, frequency: 1000.0, amplitude: 0.5 }
        - pair: 1
          description: Commentary (left only)
          left:  { waveform: square, frequency: 440.0 }
          # right omitted -> silent
  - name: "SilenceGap"       # No audio: block — silent, but still frame-locked
    type: progressive
    source: "assets/bars.exr"
    duration_frames: 8
  - name: "SweepUp"
    type: progressive
    source: "assets/bars.exr"
    duration_frames: 8
    audio:
      channel_pairs:
        - pair: 0
          left:
            waveform: sawtooth
            amplitude: 0.5
            ramp: { start: 200.0, end: 4000.0, mode: up }
  - name: "Programme"
    type: progressive
    source: "{project}/capture.mp4"
    start_frame: 250         # Picture and soundtrack both start at frame 250
    audio:
      channel_pairs:
        - pair: 0
          description: Programme audio
          video_audio: { stream: 0 }
        - pair: 1
          description: Narration
          file: { path: "{project}/narration.flac", repeat: true }
```

---

### **File Path Resolution**

Every field in a project YAML that accepts a file path (section `source`, audio `file.path`, `output.video_path`) is resolved by the rules in [Asset Roots & Path Resolution](#asset-roots-path-resolution): a leading `{name}` logical-root token, an absolute path, or a plain relative path (working-directory-relative in the CLI, project-directory-relative in the GUI). There is no other prefix scheme. The validator reports an error when a referenced source cannot be found after resolution, or when a path names an unknown root.

#### **Examples**

```yaml
source: "{bundled}/exr/720x576/BLACK.exr"  # asset shipped with the application
source: "{project}/clips/clip.mkv"         # relative to the project YAML directory (CLI and GUI)
source: "/media/archive/clip.mkv"          # absolute path
source: "assets/clip.mkv"                  # CLI: working-directory-relative; GUI: project-relative
video_path: "{output}/pal_test_video.cvbs" # run output directory (defaults to the project directory)
```

---

### **Validation Rules**

1. **Single CVBS Preset**:
  - Only one `video_standard_preset` (PAL, NTSC, PAL_M or SECAM) per project.
  - Only one `sample_encoding_preset` per project.
  - Only one `signal_state_preset` per project.
  - `output.video_path` is required in the project YAML. The metadata sidecar path is derived from it (video-colocated) and is not specified in YAML.
  - `output.signal_type` must be `"composite"` or `"yc"` (default: `"composite"`).
  - When `output.signal_type` is `"yc"`, `output.video_path` must end in `".cvbsy"`; the chroma path is derived automatically by replacing the suffix with `".cvbsc"`.
  - `output.audio_container` must be `"auto"` or `"rf64"` (parse error otherwise); `"rf64"` on a project with no audio channel pair is a warning.
  - Output resolution is fixed by the standard (720x576 for PAL and SECAM, 720x486 for NTSC and PAL-M) and must not be specified in the project file.
  - `sample_encoding_preset` must be one of the supported 4fsc or raw presets, and `signal_state_preset` must be `STANDARD_STABLE_LOCKED` (`STANDARD_STABLE_UNLOCKED` for SECAM).
  - `laserdisc.pilot_burst` can **only be enabled for PAL projects**; any other standard is **invalid**. With a preset that cannot carry sub-sync excursions (U10/U16/TPG21) a warning is emitted.
  - `laserdisc.vbi_burst` can **only be enabled for NTSC projects**; any other standard is **invalid**. With a preset that cannot carry sub-sync excursions (U10/U16/TPG21) a warning is emitted.
  - `ntsc_black_setup_ire` can **only be specified for NTSC or PAL-M projects**. If specified for PAL or SECAM, the YAML is considered **invalid**.
  - `ntsc_black_setup_ire` allowed values are `7.5` and `0.0`. `7.5` selects standards-based NTSC setup; `0.0` moves NTSC black level to blanking (`0 IRE`).
2. **Sections**:
    - Each section must have a valid `type` (`progressive`).
  - Each section must have at least one of:
      - Frame-based content (`progressive`).
    - Line injections (section `laserdisc.codes` or `line_injections`).
  - For `progressive` sections, `source` must point to a valid file.
3. **Line Injection Constraints**:
  - `target_lines` must be within the valid range for the standard (1-625 for PAL, 1-525 for NTSC).
  - A section's `laserdisc.codes` take no `target_lines` (the key is not accepted, so it is a parse error): line placement is fixed by the standard.
  - **If injected lines overlap within a section, the YAML must fail validation.**
  - **When the project declares `laserdisc.disc_type` (a laserdisc project), no project VITS entry may target lines within the laserdisc reserved ranges** (PAL: Field 1 lines 6–18, Field 2 lines 319–331; NTSC/PAL-M: Field 1 lines 10–18, Field 2 lines 273–281).
  - **A `vitc` injection and laserdisc `codes` must not appear in the same section.** Laserdisc does not use VITC.
4. **Progressive Sources**:
  - `source` must resolve to an accessible file after applying [File Path Resolution](#file-path-resolution) rules. If the resolved path does not exist, the YAML is considered **invalid**.
  - `source` must match one of the supported progressive source profiles defined in [Section 8.1](#81-frame-based-sections); container extension alone is not sufficient.
  - For EXR sources, metadata attributes listed in [Progressive Sources](#progressive-sources) are required and validated.
  - Progressive source dimensions must be standard-consistent and exactly:
    - PAL: `720x576`
    - NTSC: `720x486`
  - Scaling/resizing is not supported. Any source outside the accepted dimensions is invalid.
  - Ingestion must not apply scaling, implicit aspect-ratio remap, or ad-hoc crop normalization.
  - `duration_frames` must be either:
    - A positive integer (fixed number of frames).
    - `"all"` (play the selected source range); an omitted `duration_frames` means `"all"`.
  - `duration_repeat` is an optional positive integer (default `1`) that replays the selected range `duration_repeat` times when `duration_frames: "all"`. Total output frames = range length × `duration_repeat`; each replay restarts at `start_frame`. It is ignored — and a validation warning is emitted — when `duration_frames` is a fixed integer.
  - The selected range is [`start_frame`, `end_frame`] (or [`start_frame`, last frame] without `end_frame`), resolved by `ResolveSourceFrameRange` (`source_frame_range.h`) for the schedule, the validator and the GUI alike. `start_frame` must be ≥ 0, `end_frame` ≥ `start_frame`, and both must lie inside the probed video; `end_frame` must not be combined with an integer `duration_frames` (the range already sets the duration).
  - An EXR still takes neither `start_frame` nor `end_frame`, and needs an integer `duration_frames`: it has no length of its own, so `"all"` does not apply.

---

---

## **8. Section Types**

### **Specification Cross-Check (Section 8)**

- Progressive-source frame-rate matching to output standards is grounded in [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Annex 1, Table 1 and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §11.3.
- Laserdisc code-type definitions and per-line placement are grounded in [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §10.1 and [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §10.1/§10.2, plus Amendment 2 updates for CLV picture-number behavior.
- VITC fields (`timecode`, flags, CRC) are grounded in [IEC 60461:2010](../analogue-video-specifications/docs/video_metadata/IEC-60461-2010-Time-and-control-code/IEC-60461-2010-Time-and-control-code.md) §9.2 and §9.5-§9.6.

---

### **Current Implementation Status**

- **Implemented**: `progressive` frame-based sections in Section 8.1.
- **Implemented**: Section 8.2 parser/validator constraints for VITS line-injection schema, VITS/line-allocation compatibility checks, and generation-stage VITS line application for all supported built-in PAL and NTSC VITS patterns.
- **Implemented**: Full laserdisc biphase injection for PAL, NTSC and PAL-M (CAV and CLV; PAL-M follows the System M/NTSC rules — 1800 frames/min and 30 fps CLV picture numbers, colour time error correction, 79 999 maximum CAV picture number, and the NTSC line placement), including 24-bit biphase signal generation, 40-bit FM signal generation (NTSC/PAL-M), all code types (lead_in, lead_out, picture_number, picture_stop, chapter_number, programme_status, users_code, programme_time_code, clv_code, clv_picture_number, fm_picture_number, fm_programme_time, fm_white_flag), field-aware line placement, timecode continuity, BCD chapter numbers with the chapter stop-bit rules (including the first-chapter-after-lead-in and short-chapter exceptions, CAV only for the latter), NTSC frozen values, System M CLV colour time error correction, and biphase/VITS line-conflict validation.
- **Not yet implemented**: runtime synthesis/application for VITC and custom per-line content. Every section-level `line_injections` entry is therefore rejected, so a project cannot silently generate a file that lacks the content it declares: `type: laserdisc` is a parse error naming the section's `laserdisc.codes`; `vitc` is a validation error ("line injection type 'vitc' is not implemented in the current runtime"); `vits` is a validation error (VITS are declared project-wide); anything else is a validation error ("unsupported injection type").

For VITC and custom per-line content paths, Section 8.2 remains the intended design contract for later implementation work.

---

### **8.1. Frame-Based Sections**

These define the **primary content** for a set of frames. The current runtime supports only progressive frame sources in this section.

---

#### **Progressive Sources**

Ingests progressive sources and converts them to interlaced signals, subject to strict profile validation.

##### **Supported Source Profiles (Normative)**

The extension selects the family (`.exr` still, `.mkv`/`.mp4` video, case-insensitive); the probe then checks the file itself:

- **Video (MKV or MP4)**: a Matroska (`.mkv`) or MP4 (`.mp4`) container — the probed demuxer must match the extension — with at least one video stream (the first is used) in any codec `ffmpeg` decodes. **Hard requirements:** raster `720x576` (PAL/SECAM) or `720x486` (NTSC/PAL-M), `r_frame_rate` 25 or 30000/1001 matching the standard, constant rate (`avg_frame_rate` within 0.2 % of `r_frame_rate`), and no stream crop side data. **Normalised** (see *Source Colour Space Requirement*): colour range, matrix, RGB coding, chroma format and bit depth. **Warnings:** a field-order tag opposite to the output's dominance (625-line `tb`, 525-line `bt` expected; `bt`/`bb` or `tb`/`tt` respectively warn) and a sample aspect ratio outside ±0.002 of 128:117 or 108:119. **Info:** the planned colour conversion is logged during validation. The probe also records the average frame rate, the container and video start times, and each audio stream's index, codec, channel count, sample rate, start time and duration.
- **EXR still image**: Single-frame OpenEXR scanline input with `R/G/B` channels in `FLOAT` (32-bit), no compression, full-raster data/display windows, standard-matching frame-rate metadata (`25/1` PAL or `30000/1001` NTSC), and matching pixel-aspect metadata.
- **BT.601 source-content compliance (bundled assets)**: the bundled MKV and EXR assets satisfy the source-content constraints documented in [MKV BT.601 Compliance Requirements](../../videosynth-assets/docs/mkv-bt601-compliance-requirements.md) and [EXR BT.601 Compliance Requirements](../../videosynth-assets/docs/exr-bt601-compliance-requirements.md), including sampling model interpretation, active-window placement, and padding expectations, enforced by the asset verification scripts rather than at runtime. User material is accepted on the hard requirements above.

The same rules apply to every source regardless of the asset root it resolves through.

##### **Fields**


| **Field**         | **Type**       | **Required** | **Description**                                                                | **Example**          |
| ----------------- | -------------- | ------------ | ------------------------------------------------------------------------------ | -------------------- |
| `name`            | string         | Yes          | User-friendly name.                                                            | `"Video Source"`     |
| `type`            | string         | Yes          | Must be `"progressive"`.                                                       | `"progressive"`      |
| `source`          | string         | Yes          | Path to the source file: a `{root}/…` logical-root path, an absolute path, or a plain relative path. See [File Path Resolution](#file-path-resolution). | `"{project}/test.mkv"` |
| `start_frame`     | integer        | No           | First source frame of the selected range, 0-based (default: `0`). Video only. | `1500`               |
| `end_frame`       | integer        | No           | Last source frame of the selected range, inclusive (default: the source's last frame). Video only; not combined with an integer `duration_frames`. Emitted only when set. | `2999`               |
| `duration_frames` | integer/string | No           | Output frames. `"all"` (the default when omitted) plays the selected range once; a positive integer plays that many frames from `start_frame`, looping the range when it is shorter (source index = `start_frame` + (i mod range length)). The emitter always writes it. | `100` or `"all"`     |
| `duration_repeat` | integer        | No           | Replay count when `duration_frames: "all"` (default `1`). Total frames = range length × repeat. Ignored for fixed integer durations. | `2`                  |


##### **Colour Space and Frame Rate**

- **Colour Space**: Source data is converted into 10-bit 4:4:4 YCbCr BT.601 studio swing at ingestion (see *Source Colour Space Requirement*).
- **Frame Rate**: **Fixed by the output standard** (25 fps for PAL, ~29.97 fps for NTSC). Input sources **must match** this frame rate.
- **BT.601 content requirement**: for the bundled assets, BT.601 compliance is a source-content requirement, not only a container/metadata requirement. User sources are shown pixel-for-pixel; content that is not BT.601-consistent (for example square-pixel material) is not rescaled.
- **10-bit studio-range preservation**:
  - Video and EXR supported profiles must preserve studio-domain sub-black and over-white excursions when present.

##### **Accepted Dimensions and Ingestion Behavior**

- PAL progressive sources: `720x576`.
- NTSC progressive sources: `720x486`.
- Scaling or resampling is **not supported** for progressive-source ingestion. Sources must already be in one of the accepted dimensions.
- Ingestion is fail-closed on unsupported or ambiguous rasters; there is no 704-width normalization path.
- Ingestion must not crop active-picture samples, must not crop source lines, and must not rewrite horizontal padding layout. The full source raster (`720x576` or `720x486`) is preserved through ingestion.
- Expected source-profile SAR and horizontal padding semantics for accepted progressive rasters are:
  - PAL `720x576`: SAR `128:117`, padding `8-704-8`.
  - NTSC `720x486`: SAR `108:119`, padding `8-704-8`.

##### **Example**

```yaml
sections:
  - name: "Video excerpt"
    type: progressive
    source: "{project}/test.mkv"
    start_frame: 100        # Optional: first source frame (video only)
    end_frame: 199          # Optional: last source frame, inclusive
    duration_frames: "all"  # Play the selected range (the default when omitted)
    duration_repeat: 2      # Optional: play the range twice
```

---

---

### **8.2. Line Injections**

Line-based content to inject into the **VBI of frames**.

Line injections live at two levels:

- **Project level** — the top-level `line_injections:` block (a sibling of `output:` and `sections:`) carries the VITS `placement` policy and the `vits` set. The VITS set is applied to every frame of every section, so a disc's reference/test signals are declared once for the whole disc. See [VITS](#vits-vertical-interval-test-signals) below.
- **Section level** — each section's `laserdisc:` block carries the disc `area` and the biphase `codes`, i.e. content that legitimately differs between sections (lead-in vs programme vs lead-out); the disc format is project-wide (`laserdisc.disc_type`). See [Laserdisc Biphase Encoding](#laserdisc-biphase-encoding) below. A section's own `line_injections:` list carries only `vitc`, which is not implemented (see [VITC](#vitc-vertical-interval-timecode)).

---

#### **Common Fields for All Line Injections**


| **Field**      | **Type** | **Required**              | **Description**                                                                                                                                                  | **Example**    |
| -------------- | -------- | ------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------- |
| `type`         | string   | Section-level only        | Type of a section-level line injection: `vitc` (parsed, rejected as not implemented). `laserdisc` is a parse error naming the section's `laserdisc.codes`; any other value, including `vits` (VITS is declared project-wide), is a validation error. | `"vitc"`  |
| `target_lines` | list     | Yes                       | Lines to inject into (1-based, sequential across the entire frame). Laserdisc biphase codes have no `target_lines` — line placement is fixed by the standard.     | `[10, 11, 12]` |


---

#### **VITS (Vertical Interval Test Signals)**

VITS are a **project-level** signal set. Each VITS entry lives in the top-level `line_injections.vits` list and is applied to every frame of every section — you do not repeat it per section. For laserdisc discs this is where the mandatory NTSC `virs` reference is declared.

**Placement modes.** The optional `line_injections.placement` field selects how the validator constrains each VITS entry's `target_lines`:

- `standard` (default; also assumed when the field is absent) — each VITS type must sit on its broadcast recommended line (`vits17` → 17, `ntc7-composite` → 17, etc.). Any other line is rejected.
- `laserdisc` — VITS must sit on the laserdisc VBI lines, which are clear of the address-code ranges: **PAL** 19, 20, 332, 333 (IEC 60856 §9.1.3); **NTSC/PAL-M** 19, 20, 282, 283 (IEC 60857 §9.1.3 VIRS on 19/282, §9.1.4 composite/combination ITS on 20/283). The editor's one-click laserdisc preset seeds the spec-required set (PAL: `vits17` on 19, `laserdisc-multiburst` on 20, `itu-composite` on 332, `itu-combination` on 333 — the CCIR Rec. 473-3 Annex I signals of IEC 60856 §9.1.3 Figures 7–10; NTSC: `virs` on 19/282, `ntc7-composite` on 20, `ntc7-combination` on 283).
- `custom` — VITS may sit on any valid VBI line; the validator still rejects overlapping lines and, on a disc carrying biphase codes, the reserved address-code ranges (see §8.2 reserved-range rule).

For **VITS waveform definitions**, refer to:

- [NTSC VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/NTSC-VITS.md)
- [PAL VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/PAL-VITS.md)

Valid `vits_type` values depend on the active video standard. PAL types must only be used in PAL projects; NTSC types must only be used in NTSC projects.

##### **Fields**


| **Field**   | **Type** | **Required** | **Description**                                             | **Example**         |
| ----------- | -------- | ------------ | ----------------------------------------------------------- | ------------------- |
| `vits_type` | string   | Yes          | Type of VITS waveform. Valid values depend on the standard. | `"ntc7-composite"`  |


##### **`vits_type` Options — PAL**


| **VITS Type**     | **Description**                                                         | **Reference**                                                                                               |
| ----------------- | ----------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| `vits17`          | EBU/CCIR primary insertion test signal (VBI line 17, field 1).          | [PAL VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/PAL-VITS.md)               |
| `itu-multiburst`  | ITU multiburst signal for PAL systems B, D, G, H, I (VBI line 18, field 1). | [PAL VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/PAL-VITS.md)          |
| `laserdisc-multiburst` | LaserVision PAL line-20 multiburst: 80 %/20 % bars, packets at 0.5, 1.3, 2.3, 4.2, 4.8 and 5.8 MHz (VBI line 20, field 1). | [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.3 Figure 8 |
| `uk-national`     | IBA/EBU UK national insertion test signal for PAL-I (VBI line 19, field 1). | [PAL VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/PAL-VITS.md)           |
| `vits20`          | IBA/EBU UK ITS-2 chrominance amplitude reference signal (VBI line 20, field 1). | [PAL VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/PAL-VITS.md)      |
| `itu-composite`   | ITU PAL composite insertion test signal, BT.628/BT.473 (VBI line 330, field 2). | [PAL VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/PAL-VITS.md)      |
| `itu-combination` | ITU combination insertion test signal for PAL, BT.473 (VBI line 331, field 2). | [PAL VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/PAL-VITS.md)       |


##### **`vits_type` Options — NTSC**


| **VITS Type**      | **Description**                                                                        | **Reference**                                                                                                |
| ------------------ | -------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------ |
| `ntc7-composite`   | NTC-7 composite insertion test signal, EIA RS-498 / SMPTE RP 168 (VBI line 17, field 1).   | [NTSC VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/NTSC-VITS.md)         |
| `ntc7-combination` | NTC-7 combination insertion test signal, EIA RS-498 / SMPTE RP 168 (VBI line 280, field 2). | [NTSC VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/NTSC-VITS.md)        |
| `fcc-multiburst`   | FCC multi-burst insertion test signal, FCC Part 73 / EIA RS-498 (VBI line 18, field 1).    | [NTSC VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/NTSC-VITS.md)         |
| `fcc-composite`    | FCC composite insertion test signal, FCC Part 73 / EIA RS-498 (VBI line 281, field 2).     | [NTSC VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/NTSC-VITS.md)         |
| `virs`             | Vertical Interval Reference signal, FCC 73-699 / CCIR Rec. 314-4 as drawn in IEC 60857 Figure 6b: 70 IRE pedestal with 40 IRE p-p chroma at burst phase (12–36 µs), 50 IRE luminance reference (36–48 µs), 7.5 IRE black reference (48–60 µs), then blanking. Mandatory on NTSC laserdisc lines 19/282 (IEC 60857 §9.1.3). | [NTSC VITS Definitions](../analogue-video-specifications/docs/video_metadata/VITS/NTSC-VITS.md) |


##### **Example**

```yaml
# Top-level block (sibling of output/sections)
line_injections:
  vits:
    - vits_type: "ntc7-composite"
      target_lines: [17]
```

---

#### **Laserdisc Biphase Encoding**

For **Laserdisc biphase encoding**, refer to:

- [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) (and Amendments 1–2): Laservision PAL
- [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) (and Amendments 1–2): Laservision NTSC

Biphase codes are declared per section in the section's `laserdisc:` block, which sets the section's disc `area` and its `codes` list. The disc format is project-wide (`laserdisc.disc_type` in the top-level [`laserdisc:`](#laserdisc-block-optional-project-level) block), since a disc is entirely CAV or entirely CLV.

> **Important**: Biphase codes take **no `target_lines`**. VBI line placement is entirely determined by the standard: each code type is assigned to specific lines based on `laserdisc.disc_type`, the section's `laserdisc.area`, and the field's role in the picture sequence. `target_lines` is not an accepted key in a `codes[]` entry, so supplying it is a parse error.

Laserdisc VBI encoding is a **frame-level operation**: both fields of each frame carry codes on specific lines, with many codes split between the first field of the picture (field 1) and the remaining field (field 2). This field-conditional placement is intrinsic to the standard and is handled automatically by the encoder.

##### **Reserved VBI Address Ranges**

The following VBI lines are reserved exclusively for laserdisc address/data signals. When the project declares `laserdisc.disc_type` (a laserdisc project), no project VITS entry may target lines within these ranges:

| **Standard** | **Field** | **Reserved Line Range** | **Reference**    |
| ------------ | --------- | ----------------------- | ---------------- |
| PAL          | Field 1   | 6–18                    | IEC 60856 §9.1.4 |
| PAL          | Field 2   | 319–331                 | IEC 60856 §9.1.4 |
| NTSC / PAL-M | Field 1   | 10–18                   | IEC 60857 §9.1.5 |
| NTSC / PAL-M | Field 2   | 273–281                 | IEC 60857 §9.1.5 |

> **PAL note**: Lines 6–15 within the Field 1 reserved range are occupied by equalizing and vertical sync pulses and carry no biphase content. The active biphase insertion lines within the reserved range are **16–18** (Field 1) and **329–331** (Field 2).
>
> **NTSC note**: Lines 10–15 are within the reserved range; lines 10–11 and 273–274 additionally carry the 40-bit FM coded signal (see below). The active 24-bit biphase insertion lines are **16–18** (Field 1) and **279–281** (Field 2). Because the reserved range spans 10–18, **NTSC NTC-7 VITS types that target lines 17 and 280 cannot be used in a laserdisc project** and will fail validation.

##### **Code Systems**

Two coding systems are defined:

1. **24-bit biphase coded signal** (PAL and NTSC, §10.1): The primary address/control code system. Each bit cell is 2 µs; the digital level ranges from 30% to 100% white (PAL) or 0 to 100 IRE (NTSC). The 24-bit payload is subdivided into 6 hex nibbles; the first nibble is always the key and begins with a logic-one bit. A code that ends at the high level (last bit 1), or starts there (first bit 0), returns to or leaves blanking with the same shaped edge as its data transitions (IEC 60856 Figure 14), kept inside the 24-bit span: the falling edge ends on the code's last sample.

2. **40-bit FM coded signal** (NTSC only, §10.2): An additional signal on lines 10/273 (data) and 11/274 (white flag). It provides picture number information (CAV) or programme time code (CLV) independently of the 24-bit biphase system and is always present alongside it on compliant NTSC discs.

##### **24-bit Biphase Code Types and Line Placement**

Lines are assigned per code type and the field's role in the picture sequence (`LinePlacementEngine`, `src/line_placement_engine.cpp`; `PictureFieldRole`: whether the field starts a picture, and whether it follows a picture's first field). In a video-cadence section every output frame is one picture whose **first field is field 1**, so the codes IEC 60856/60857 clause 10 place in "the first field of the picture" go in field 1 and the codes for the remaining fields go in field 2; the tables below show that case. 2:3 pulldown sections place them by film picture (see [2:3 Pulldown Sections](#progressive-source-to-two-field-frame-conversion), item 4). Field-1 lines are 16/17/18 for both standards; field-2 lines are 329/330/331 (PAL) and 279/280/281 (NTSC and PAL-M).

**Lead-in / lead-out (CAV and CLV):**

| **Line (F1 / PAL F2 / NTSC F2)** | **Code** | **Notes** |
| -------------------------------- | -------- | --------- |
| 16 / 329 / 279 | `users_code` | Only when the section declares it. Code: `8X₁DX₃X₄X₅` |
| 17, 18 / 330, 331 / 280, 281 | `lead_in` (`88FFFF`) or `lead_out` (`80EEEE`) | Both fields. ≥ 1.5 mm (lead-in) / ≥ 2 mm (lead-out) of tracks. |

**CAV programme area** — the picture field is field 1 when the section carries `picture_number`:

| **Line** | **Field 1 (picture field)** | **Field 2** |
| -------- | --------------------------- | ----------- |
| 16 / 329 / 279 | `programme_status` (0.172H) | `picture_stop` > `programme_status` (0.172H) |
| 17 / 330 / 280 | `picture_number` | `picture_stop` > `chapter_number` |
| 18 / 331 / 281 | `picture_number` | `chapter_number` |

Codes: picture number `FX₁X₂X₃X₄X₅` (max 99 999 PAL, 79 999 NTSC/PAL-M; auto-increments each picture); picture stop `82CFFF`; chapter `8X₁X₂DDD` (two BCD digits, max 79; stop-bit in the MSB of X₁); programme status `8DC/BAX₃X₄X₅` (Appendix C).

**CLV programme area** — the picture field is field 1 when the section carries `programme_time_code` or `clv_picture_number`:

| **Line** | **Field 1 (picture field)** | **Field 2** |
| -------- | --------------------------- | ----------- |
| 16 / 329 / 279 | `clv_picture_number` | `programme_status` (0.172H) |
| 17 / 330 / 280 | `programme_time_code` | `clv_code` (0.172H on NTSC/PAL-M only) |
| 18 / 331 / 281 | `programme_time_code` | `chapter_number` |

Codes: programme time code `FX₁DDX₂X₃` (X₁ = hours, X₂X₃ = minutes); CLV picture number `8X₁EX₃X₄X₅` (Amendment 2; seconds + picture count); CLV code `87FFFF`. A field-1 line whose code is absent from the section stays empty.

If a section carries none of the picture-field codes (for example a CAV section with only `chapter_number` and `programme_status`), no field is a picture field and the field-2 assignments are written in **both** fields. `users_code` is placed only in lead-in and lead-out sections.

##### **40-bit FM Coded Signal (NTSC only — IEC 60857 §10.2)**

This signal co-exists with the 24-bit biphase system and occupies separate lines within the laserdisc reserved range. It is mandatory on compliant NTSC discs and is enabled by including the appropriate `code_type` values in the `codes` list.

| **Code Type**                   | **Field 1 Line** | **Field 2 Line** | **Notes**                                                                                           |
| ------------------------------- | ---------------- | ---------------- | --------------------------------------------------------------------------------------------------- |
| Lead-in white flag              | 11               | —                | Present for ≥ tracks corresponding to 1.5 mm before programme start.                               |
| Lead-out white flag             | 11               | 274              | Present for ≥ 600 tracks after programme end.                                                       |
| Picture numbers (CAV)           | 10               | 273              | Always both lines; picture number updated on second field of each picture; max 79 999 (Amendment 2); auto-increments. |
| Programme-area white flag       | 11               | 274 (2:3 only)   | The field that opens each picture: field 1 of every video frame; under 2:3, either field. Controls player still-picture logic. |
| Programme time code (CLV)       | 10               | 273              | Always both lines; minutes and seconds; auto-updates each frame.                                    |

##### **Fields**

Section `laserdisc:` block (`ParseSectionLaserdisc`; the block must set at least one key, and any other key is a parse error):

| **Field**   | **Type** | **Required** | **Description**                            | **Example** |
| ----------- | -------- | ------------ | ------------------------------------------ | ----------- |
| `area`      | string   | With `codes` | Disc area: `lead_in`, `programme_area` or `lead_out` (held as `Section::section_type`). Drives the section-type/code-type matrix, the CAV minimum-duration warnings, the disc-structure ordering rules and the EFM track layout. | `programme_area` |
| `codes`     | list     | No           | List of biphase codes to encode per frame (held as a `Section::LineInjection` of type `laserdisc`). | (See below) |

> **Note**: `disc_type` is **not** specified per section. It is a project-wide setting (`CAV` or `CLV`) declared once as `laserdisc.disc_type`, and it is required as soon as any section carries `codes`.
>
> **Note**: A section with `codes` must set `area`. A section `laserdisc:` block in a project without the top-level `laserdisc:` block is a validation error.

##### **`codes` Item Fields**

| **Field**           | **Type**   | **Required**           | **Description**                                                                                 | **Example**    |
| ------------------- | ---------- | ---------------------- | ----------------------------------------------------------------------------------------------- | -------------- |
| `code_type`         | string     | Yes                    | Type of biphase code (see tables above for valid values per disc format).                       | `"picture_number"` |
| `start_value`       | integer    | Optional               | Anchors the count for `picture_number`/`fm_picture_number` at this section. Omit to continue the running count from the previous section (see [Timecode Continuity](../user/biphase-design.md#5-timecode-continuity)). | `1`        |
| `chapter`           | integer    | Optional               | Chapter number (0–79) for `chapter_number`. Omit to continue the previous section's chapter.     | `1`            |
| `programme_status`  | hex string | For `programme_status` | 24-bit programme status value per IEC 60856/60857 Appendix C (audio/video channel use).         | `"0x8F0000"`   |
| `users_code`        | hex string | For `users_code`       | 24-bit users code value; first nibble must be 8; `X₁` = 0–7; see IEC 60856/60857 §10.1.9.      | `"0x810123"`   |

These five keys are the complete accepted set; any other key in a `codes[]` entry is a parse error. The CLV clocks (`programme_time_code`, `clv_picture_number`) take **no** parameters — they are anchored at `0:00` at the start of the programme area and advance automatically, as IEC 60856/60857 §10.1.5 requires.

##### **Valid `code_type` Values — CAV**

| **`code_type`**    | **Hex Format**   | **Description**                                                                                        |
| ------------------ | ---------------- | ------------------------------------------------------------------------------------------------------ |
| `lead_in`          | `88FFFF`         | Lead-in marker; inserted for ≥ 1.5 mm of tracks before programme start.                               |
| `lead_out`         | `80EEEE`         | Lead-out marker; inserted for ≥ 2 mm of tracks after programme end.                                   |
| `picture_number`   | `FX₁X₂X₃X₄X₅`   | Frame address; max 99 999 (PAL) / 79 999 (NTSC, PAL-M); auto-increments each frame, anchored by `start_value` where present. |
| `picture_stop`     | `82CFFF`         | Inserted in the field following the picture-number field to trigger player still-frame mode.           |
| `chapter_number`   | `8X₁X₂DDD`       | Chapter identifier (0–79); uses the optional `chapter` field.                                          |
| `programme_status` | `8DC/BAX₃X₄X₅`   | Audio/video channel use identification per Appendix C; requires `programme_status` field.             |
| `users_code`       | `8X₁DX₃X₄X₅`    | Optional user identification; lead-in/lead-out only; requires `users_code` field.                     |
| `fm_picture_number`| (40-bit FM)      | **NTSC/PAL-M only.** 40-bit FM coded picture number on lines 10/273 in all three disc areas (IEC 60857 §10.2.3): 0 in the lead-in, auto-increments alongside `picture_number` in the programme area, frozen on the last programme number in the lead-out. `start_value` only in the programme area. |
| `fm_white_flag`    | (100 IRE white)  | **NTSC/PAL-M only.** White flag on line 11 (lead-in, programme area) and also 274 (lead-out).          |

##### **Valid `code_type` Values — CLV**

| **`code_type`**         | **Hex Format**  | **Description**                                                                                         |
| ----------------------- | --------------- | ------------------------------------------------------------------------------------------------------- |
| `lead_in`               | `88FFFF`        | Lead-in marker; inserted for ≥ 1.5 mm of tracks before programme start.                                |
| `lead_out`              | `80EEEE`        | Lead-out marker; inserted for ≥ 2 mm of tracks after programme end.                                    |
| `programme_time_code`   | `FX₁DDX₂X₃`    | Running time (hours + minutes); starts at `0:00` and auto-updates each frame. Takes no parameters.      |
| `clv_code`              | `87FFFF`        | CLV format indicator; on fields without programme time code or CLV picture number.                      |
| `clv_picture_number`    | `8X₁EX₃X₄X₅`   | Frame identifier within second (seconds + picture count); auto-updates each frame. Takes no parameters. |
| `chapter_number`        | `8X₁X₂DDD`      | Chapter identifier (0–79); uses the optional `chapter` field.                                          |
| `programme_status`      | `8DC/BAX₃X₄X₅`  | Audio/video channel use identification per Appendix C; requires `programme_status` field.              |
| `users_code`            | `8X₁DX₃X₄X₅`   | Optional user identification; lead-in/lead-out only; requires `users_code` field.                      |
| `fm_programme_time`     | (40-bit FM)     | **NTSC/PAL-M only.** 40-bit FM coded programme time (minutes + seconds) on lines 10/273; auto-updates.       |
| `fm_white_flag`         | (100 IRE white) | **NTSC/PAL-M only.** White flag on line 11 (lead-in, programme area) and also 274 (lead-out).          |

##### **Example (PAL CAV)**

`disc_type` (CAV vs CLV) is set once in the project-level `laserdisc:` block; the per-section fragments below carry the `area` and the `codes:`.

```yaml
# Section-level block; the project-level laserdisc: block sets disc_type: CAV
laserdisc:
  area: programme_area
  # No disc_type or target_lines — disc_type is project-wide; line placement
  # is fixed by IEC 60856 §10
  codes:
    - code_type: picture_number
      start_value: 1          # Auto-increments each frame
    - code_type: picture_stop
    - code_type: chapter_number
      chapter: 1
    - code_type: programme_status
      programme_status: "0x8F0000"
```

##### **Example (NTSC CLV)**

```yaml
# Section-level block; the project-level laserdisc: block sets disc_type: CLV, and
# line_injections: { vits: [ { vits_type: virs, target_lines: [19, 282] } ] } supplies the mandatory VIRS
laserdisc:
  area: programme_area
  # No disc_type or target_lines — disc_type is project-wide; line placement
  # is fixed by IEC 60857 §10
  codes:
    - code_type: programme_time_code  # Starts at 0:00; no parameters
    - code_type: clv_code
    - code_type: clv_picture_number   # Auto-updates each frame; no parameters
    - code_type: chapter_number
      chapter: 1
    - code_type: programme_status
      programme_status: "0x8F0000"
    - code_type: fm_programme_time    # 40-bit FM signal (NTSC mandatory)
    - code_type: fm_white_flag
```

---

#### **VITC (Vertical Interval Timecode)**

> **Status**: target design only. The parser accepts `type: vitc` with `target_lines`, but the validator rejects it ("line injection type 'vitc' is not implemented in the current runtime"); the other fields below (`timecode`, `flags`, `crc`, `user_data`) are not accepted yet and are parse errors ("unsupported field").

> **Note**: VITC is **incompatible with laserdisc biphase encoding**. Laserdisc discs use the IEC biphase system as their sole timecode and address mechanism; VITC is not used on laserdisc and must not be combined with laserdisc `codes` in the same section. Doing so will fail validation.

For **VITC timecode**, refer to:

- [SMPTE 12M](../analogue-video-specifications/docs/video_metadata/IEC-60461-2010-Time-and-control-code/IEC-60461-2010-Time-and-control-code.md): Vertical Interval Timecode

##### **Fields**


| **Field**   | **Type** | **Required** | **Description**                           | **Example**             |
| ----------- | -------- | ------------ | ----------------------------------------- | ----------------------- |
| `timecode`  | string   | Yes          | Timecode in `HH:MM:SS:FF` format.         | `"01:23:45:12"`         |
| `flags`     | object   | No           | VITC flags.                               | `{ drop_frame: false }` |
| `crc`       | boolean  | No           | Enable CRC-16 checksum (default: `true`). | `true`                  |
| `user_data` | string   | No           | Optional 16-bit user data (hex).          | `"0x1234"`              |


##### `**flags` Fields**


| **Field**      | **Type** | **Required** | **Description**                             | **Example** |
| -------------- | -------- | ------------ | ------------------------------------------- | ----------- |
| `drop_frame`   | boolean  | No           | Drop-frame flag for NTSC.                   | `false`     |
| `colour_frame` | boolean  | No           | Colour frame flag.                          | `true`      |
| `field_flag`   | integer  | No           | Field flag: `1` (Field 1) or `2` (Field 2). | `1`         |


##### **Example**

```yaml
line_injections:
  - type: vitc
    target_lines: [19, 20, 21]
    timecode: "01:23:45:12"
    flags:
      drop_frame: false
      colour_frame: true
      field_flag: 1
    crc: true
    user_data: "0x1234"
```

---

---

## **9. Field and Line Handling**

### **Specification Cross-Check (Section 9)**

- PAL/NTSC frame/field line totals and scanning relationships are grounded in [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Annex 1, Table 1 and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §1.1/§9/§13.
- Horizontal sync width (`4.7 us`), equalizing pulse width (`2.3 us`), vertical-sync pulse block durations (`2.5H` PAL, `3H` NTSC), and burst phase conventions are grounded in [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md), Table 2/Table 3/Figures 5/8/9, and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §13.1-§13.3.
- PAL laserdisc pilot burst and NTSC VBI burst behavior are grounded in [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.2 and [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.2.

For **field and line handling**, refer to:

- [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md): Conventional Television Systems.

---

### **Line Numbering**

VideoSynth generates frames as **two sequential fields** written one after the other. There is no interlacing — lines are numbered and processed purely sequentially within the frame. The line numbering scheme follows the analogue standard line counts (625 for PAL, 525 for NTSC), where each line number maps directly to a position in the sequential output.

- **Lines are numbered 1 to 625 (PAL) or 1 to 525 (NTSC), sequentially across the frame in field order.**
- **Field 1** occupies the first half of the frame: lines 1–312 (PAL) or lines 1–262 (NTSC).
- **Field 2** occupies the second half of the frame: lines 313–625 (PAL) or lines 263–525 (NTSC).
- **VBI Lines**: Lines 1–22 (PAL) and 1–21 (NTSC) in each field are the VBI region available for metadata injection (e.g., VITS, VITC, Laserdisc biphase).

> **Note**: This numbering is the generator's internal sequential line addressing. It does not imply anything about how the signal is displayed on an analogue monitor — the analogue receiver is responsible for interpreting the two sequential fields as an interlaced image. VideoSynth itself performs no interlacing.

---

### **Progressive Source to Two-Field Frame Conversion**

When ingesting a progressive source, the generator splits each progressive frame into **two fields** and writes them sequentially into the output frame. This is a spatial line-splitting operation — not interlacing. The output is two fields in sequence, each containing half the source lines.

1. **Split Fields**:
  - For a progressive source frame of height `H` (source lines numbered from 1):
    - **Upper field**: odd source lines (1, 3, 5, ..., H-1), written sequentially as lines 1, 2, 3, ... of that field.
    - **Lower field**: even source lines (2, 4, 6, ..., H), written sequentially as lines 1, 2, 3, ... of that field.
    - The upper field is field 1 on 625-line standards and field 2 on 525-line standards.
  - **PAL Example (720×576 progressive source)**:
    - Field 1: source lines 1, 3, 5, ..., 575 → 288 lines.
    - Field 2: source lines 2, 4, 6, ..., 576 → 288 lines.
  - **NTSC Example (720×486 progressive source, 240 active lines per field)**:
    - Field 2: source lines 1, 3, 5, ..., 479.
    - Field 1: source lines 2, 4, 6, ..., 480.
2. **Field Order**:
  - **PAL**: Field 1 is always written first, then Field 2.
  - **NTSC**: Field 1 is written first, then Field 2 (native 29.97 fps sources).
3. **Field Dominance**:
  - Field 1 is **temporally first** for every standard, including NTSC 2:3 pulldown sections.
4. **2:3 Pulldown Sections** (`cadence.pattern: "2:3"`, 525-line standards only):
  - The frame schedule is field-level: each `FrameScheduleItem` carries a `fields` pair giving the source frame, picture-start flag and cycle letter of field 1 and field 2. `source_frame_index` stays field 1's frame.
  - `film_cadence` maps section field `n` onto the 10-field cycle `A A B B B C C D D D` from the section's start slot (its `phase`, or the slot after the previous `"2:3"` section under `continuity: continue`, resolved by `ResolveCadenceStartSlots`). Field 1 of each output frame is cycle field `2k`, field 2 is `2k + 1`.
  - An `"all"` duration that ends on an odd field count pads the last frame's second field with the last film frame.
  - Synthesis draws field 1's active lines from field 1's source frame and field 2's from field 2's (the same image under a video cadence), so a frame straddling two letters weaves two film frames. The frame template cache keys on both field source frames.
  - OSD text is resolved per field (`FrameEnrichment::field_osd_texts`) for the `{film_frame}` and `{cadence}` tokens.
  - Each item's `source_time` places its sound in real time: the range's first film frame plus the output fields since the current pass through the range began. Audio is described under [Section 7 `audio:`](#audio-sub-key-optional-per-section).
  - Laserdisc codes follow film pictures. `BuildFrameSchedule` passes each field's picture-start flag to `BiphaseInjectionManager::ResolveFrame`, which gives each field a `PictureFieldRole`. The placement engine puts the picture-field codes and the white flag on a picture's first field, and `picture_stop` on the field after it, carried across frame and section boundaries. The CAV `picture_number` and `fm_picture_number` advance per picture start. The FM number changes on each picture's second field, as it does in every cadence. `FrameEnrichment::field_picture_numbers` gives each field's picture to the `{picture_number}` OSD token. CLV codes take picture-start placement but keep video-frame values (rationale in [biphase-design.md](../user/biphase-design.md#film-pictures-23-pulldown)).
  - The colour sequence stays on the disc video-frame counter: `disc_frame_index` of a 2:3 frame is the schedule position plus the first picture number's offset, not its picture number. The OSD colour-frame index also counts frames. A `start_value` in a 2:3 section therefore re-anchors picture numbers but not the colour sequence, nor the pressing layers keyed by `disc_frame_index`.

---

### **Sync and Burst Insertion**

For **HSync, VSync, and colour burst insertion**, refer to:

- [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md)
- [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md)

1. **Horizontal Sync (HSync)**:
  - Insert a **4.7 µs pulse at 0V** at the start of each line, its leading edge's half-amplitude point at 0H. 0H lies *z* + *d*ₖ samples after the storage line's first sample, where *z* is −0.5 (−57/90 on NTSC) and *d*ₖ is the PAL lattice delay (0 on NTSC and PAL-M); see [4fsc Horizontal Timing](#4fsc-horizontal-timing).
  - Followed by **back porch (0.3V)** and **colour burst (0.3V p-p; 10 cycles ≈ 2.26 µs on PAL, 9 cycles ≈ 2.51 µs on NTSC and PAL-M, between half-amplitude points)**.
  - **PAL**: Burst phase polarity follows the BT.1700 Table 1 item 10f sequence (I/II/III/IV over colour fields), with nominal **±135°** phase per line and sequence-dependent odd/even polarity assignment.
  - **NTSC**: Burst phase follows continuous-subcarrier line progression (line-to-line $\pi$ alternation at 4fsc in the current implementation).
2. **Vertical Sync (VSync)**:
  - **PAL**:
    - **Lines 623-625**: 5 broad pulses (2.5H each) with equalizing pulses.
    - **Equalizing Pulses**: 5 pulses before/after VSync (2.3 µs each).
  - **NTSC**:
    - **Lines 523-525**: 3 broad pulses (3H each) with equalizing pulses.
    - **Equalizing Pulses**: 6 pulses before/after VSync (2.3 µs each).
  - **PAL burst blanking during vertical interval**: burst suppression windows follow BT.1700 Figure 8 sequence windows:
    - Sequence I: lines 623–625 and 1–6.
    - Sequence II: lines 310–318.
    - Sequence III: lines 622–625 and 1–5.
    - Sequence IV: lines 311–319.
3. **PAL Laserdisc Pilot Burst** (when `laserdisc.pilot_burst: true`):
  - Superimpose a continuous **3.75 MHz** ($240 \times f_H$) sinusoidal burst on the **sync pulse level** of every horizontal and vertical sync pulse in every line (see [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.2).
  - Amplitude: $\frac{6}{7} \times 700\ \text{mV} = 600\ \text{mV p-p}$, centred on sync tip (−300 mV), so the burst swings between **−600 mV and 0 mV**.
  - The pilot burst is applied to the full duration of every sync pulse (line-sync, broad/vertical sync, and equalizing pulses).
  - $17\,734\,475 = 25 \times 709\,379$, so the pilot advances a whole number of cycles per PAL frame and its waveform is identical on every frame. The runtime therefore derives each burst's phase from its offset **within** the frame — not from the absolute sample index — plus the line's lattice delay *d*ₖ, because the pilot is tied to absolute time and the line is delayed by *d*ₖ after rendering. It renders every burst of the frame once per run.
  - This extends the signal range 300 mV below standard sync tip; see §6.1 for the headroom rationale and the required internal floating-point representation.
4. **NTSC Laserdisc VBI Burst** (when `laserdisc.vbi_burst: true`):
  - Insert the standard NTSC **colour burst (3.579545 MHz)** on the **equalizing and broad (field) sync lines** of the vertical interval, where burst is normally suppressed in standard NTSC (see [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.2 and Figure 6a).
  - One burst per line at the normal gate position after 0H — not after the mid-line equalizing or broad pulses. The burst uses the same gate, envelope, amplitude and continuous subcarrier phase as the regular NTSC colour burst; no new frequency or amplitude is introduced.
  - This applies to every line whose 0H pulse is an equalizing or broad pulse: lines 1–9 in Field 1 and 264–272 in Field 2, the lines the timing model marks non-horizontal.
  - The burst is written to the C channel, so it adds to the luma beneath the gate: on equalizing lines it sits at blanking, and on broad sync lines — whose broad pulse covers the gate — it is centred on sync tip and reaches −60 IRE. That trough is below the NTSC 10-bit legal-code floor (code 16 = sync tip), so unsigned presets clip it and the validator warns.
  - The NTSC colour sequence period (2 frames) and the template cache are unaffected; the flag is fixed for the run and is read from `laserdisc.vbi_burst` when the per-thread synthesis resources are built.

---

---

## **10. 4fsc Sampling and Subcarrier Locking**

### **Specification Cross-Check (Section 10)**

- Core 4fsc sampling rule is grounded in [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §3.1 (sample at `4 x fsc`, phase-referenced to subcarrier).
- NTSC `14.31818 MHz` and sample-axis relationship (I/Q axes) are grounded in [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §3.4 and §4.1.2.
- PAL `17.734475 MHz` interface sampling reference is grounded in [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) §1.1.1.
- Subcarrier nominal frequencies and frequency tolerances are grounded in [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Table 2 item 2.11(a), and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §11.1.

For **4fsc sampling**, refer to:

- [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md): Bit-Parallel Digital Interface for NTSC.
- [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md): 625-Line Digital PAL Interfaces.

---

### **4fsc Sampling Modes**


Current implementation status:

- Generation always runs on the **`4fsc`** lattice. PAL, NTSC and PAL-M output is declared `STANDARD_STABLE_LOCKED`; SECAM (FM chroma, no Sc/H convention) is declared `STANDARD_STABLE_UNLOCKED` but is still generated at the standard 4fsc rate.
- The `RAW_S16_28M`/`RAW_S16_40M` output encodings are produced by resampling the 4fsc frames in the output stage, not by a separate sample clock.
- The current runtime does **not** implement a free-running mode.
- The current runtime does **not** expose a separate NCO-driven sample-clock subsystem; instead it synthesizes carrier phase directly from the absolute sample index on the `4fsc` lattice. Because the carrier advances exactly $\pi/2$ per sample, the index is reduced modulo 4 before the phase is formed, which makes the phase exact for any render length instead of losing precision as the absolute index grows.


| **Mode**                 | **Description**                                                                                                                  | **Use Case**                                                                         | **Reference**                     |
| ------------------------ | -------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------ | --------------------------------- |
| **Locked to Subcarrier** | Sample clock is **phase-locked** to the colour subcarrier (e.g., 4 × f_sc) using an **NCO (Numerically Controlled Oscillator)**. | Studio applications, testing, or when phase coherence is critical.                   | SMPTE 244M-2003, EBU Tech. 3280-E |
| **Free-Running**         | Sample clock runs **independently** of the subcarrier (e.g., 17.734475 MHz for PAL, but not locked).                             | General-purpose generation, emulation, or when subcarrier alignment is not required. | SMPTE 244M-2003, EBU Tech. 3280-E |


---

### **Subcarrier Lock Implementation**

For **testing applications**, the subcarrier locking implementation **must meet or exceed** the phase accuracy specified in the PAL/NTSC standards. The current implementation achieves lock implicitly by synthesizing Y/C directly on the `4fsc` sample lattice; a dedicated NCO-based clocking subsystem remains a target design for future extension to alternate sampling modes.

- **Current sampled-domain lock model**:
  - Use the normative `4fsc` sample rate for the selected standard.
  - Derive burst and active-picture carrier phase from the absolute sample index so line-to-line phase progression follows the standard-specific `4fsc` geometry. The index is reduced onto the 4-sample subcarrier lattice and the resulting phase bounded to $[0, 2\pi)$, so the arguments handed to the trigonometric functions never grow with render length. Each PAL line is rendered from its own 0H and then delayed by its lattice delay *d*ₖ, so its carrier is rendered with its phase advanced by $\frac{\pi}{2} d_k$; after the delay every stored sample carries the phase of its absolute index ([4fsc Horizontal Timing](#4fsc-horizontal-timing)).
  - Preserve whole-frame sample counts defined by the active standard (`709,379` PAL, `477,750` NTSC).

- **Future extension target**:
  - Introduce an explicit **NCO** or equivalent phase-accumulator abstraction when unlocked modes or alternate sample-rate outputs are implemented.
  - Demonstrate **≤ ±1° phase error** and suitable frequency accuracy relative to the ideal subcarrier-locked rate.

---

### **YAML Configuration**

```yaml
cvbs_presets:
  sample_encoding_preset: CVBS_U10_4FSC
  signal_state_preset: STANDARD_STABLE_LOCKED
```

---

### **Implementation Notes**

- **Current runtime**:
  - Generate complete frame batches directly at `4 × f_sc`.
  - Use absolute-sample-index carrier synthesis for PAL/NTSC burst and active-picture chroma.
  - Require the generated signal state for the standard (`STANDARD_STABLE_LOCKED`, or `STANDARD_STABLE_UNLOCKED` for SECAM) and a supported sample encoding preset during validation; raw presets are resampled from 4fsc at output.
- **Future runtime extensions**:
  - Add explicit free-running and native non-`4fsc` generation modes behind a dedicated sample-clock abstraction.

---

---

## **11. VBI Line Allocation**

### **Specification Cross-Check (Section 11)**

- PAL laserdisc reserved ranges and address-signal constraints are grounded in [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.4 and Clause 10.
- NTSC laserdisc reserved ranges and 40-bit FM coexistence are grounded in [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.5, §10.1, §10.2.
- VIRS/ITS line assignments for NTSC laserdisc are grounded in [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.3-§9.1.4.
- PAL amendment-specific alternates (e.g., added CLV picture-number behavior and alternate VBI usage) are grounded in [IEC 60856 Amendment 2](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL-Amendment-2/IEC-60856-1986-Laservision-PAL-Amendment-2.md) §9.1.3/§9.1.4/§10.1.10.
- NTSC amendment-specific CLV/FM updates are grounded in [IEC 60857 Amendment 2](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC-Amendment-2/IEC-60857-1986-Laservision-NTSC-Amendment-2.md) §10.1.10 and §10.2.3.
- VITC location constraints used for conflict checks are grounded in [IEC 60461:2010](../analogue-video-specifications/docs/video_metadata/IEC-60461-2010-Time-and-control-code/IEC-60461-2010-Time-and-control-code.md) §9.6.2 and §9.6.3.

VBI line allocations differ between PAL and NTSC and between Laserdisc and non-Laserdisc use. The laserdisc standards define exclusive reserved ranges that must not overlap with any other injection type.

Current implementation status:

- The runtime synthesizes sync, burst, blanking, and active-picture placement.
- VITS line injections are fully implemented for all supported PAL and NTSC types.
- Laserdisc biphase injection is fully implemented for PAL and NTSC (CAV and CLV), including 24-bit biphase and 40-bit FM coded signals, all code types, field-aware line placement, and all associated validation rules.
- VITC and custom per-line content runtime paths remain deferred; the VBI allocation rules for those injection types in this section are target design constraints for future implementation.

---

### **PAL VBI Line Allocation (IEC 60856 as amended, ITU-R BT.470-6)**

| **Signal**                         | **Field 1 Lines** | **Field 2 Lines** | **Notes**                                                                                                  |
| ---------------------------------- | ----------------- | ----------------- | ---------------------------------------------------------------------------------------------------------- |
| Laserdisc biphase — reserved range | 6–18              | 319–331           | Entire range reserved; no other injection allowed here when laserdisc is active. Lines 6–15 carry sync/eq pulses and hold no biphase content. |
| Laserdisc biphase — key code lines | 16–18             | 329–331           | Active biphase payload: picture numbers, chapter codes, status, etc. (within reserved range).             |
| VITS                               | 19, 20 (or 13 per Amend. 2) | 332, 333 (or 326 per Amend. 2) | Lines 22 and 335 shall be blanked when laserdisc is active (disk noise measurement).   |
| VITC                               | 19–21             | 332–334           | **Incompatible with laserdisc biphase.** Lines are outside the laserdisc reserved range but VITC must not be used in any section that also contains a `laserdisc` injection. |
| Subtitle / closed caption          | 20, 21            | 333, 334          | No VITS on lines 20/333 when subtitle is present; lines 14, 15/327, 328 for extra subtitle capacity (Amend. 2). |
| CEA-608                            | 22                | 335               | Line 335 shall be blanked when laserdisc is active.                                                       |

---

### **NTSC VBI Line Allocation (IEC 60857 as amended, SMPTE 170M-2004)**

| **Signal**                              | **Field 1 Lines** | **Field 2 Lines** | **Notes**                                                                                                                    |
| --------------------------------------- | ----------------- | ----------------- | ---------------------------------------------------------------------------------------------------------------------------- |
| Laserdisc biphase — reserved range      | 10–18             | 273–281           | Entire range reserved; no other injection allowed here when laserdisc is active.                                            |
| Laserdisc 40-bit FM coded signal (NTSC) | 10, 11            | 273, 274          | Within reserved range; 40-bit FM data on 10/273, white flag on 11/274.                                                      |
| Laserdisc biphase — key code lines      | 16–18             | 279–281           | Active 24-bit biphase payload (within reserved range).                                                                       |
| VITC                                    | 14–16             | 277–279           | **Incompatible with laserdisc biphase, and lines 14–16/277–279 fall within the NTSC laserdisc reserved range.** Must not appear in any section that contains a `laserdisc` injection. |
| VIR signal                              | 19                | 282               | Mandatory on NTSC laserdisc per IEC 60857 §9.1.3; FCC Recommendation 73-699.                                               |
| VITS (NTC-7 composite/combination)      | 17, 280           | —                 | **Conflicts with laserdisc reserved range.** NTC-7 types cannot be used in a laserdisc project.      |
| VITS (composite/combination test)       | 20                | 283               | Recommended by IEC 60857 §9.1.4; outside reserved range; compatible with laserdisc.                                        |
| CEA-608 / closed caption                | 21                | 284 (first half)  | Per PBS Report E7709 (handicapped caption data).                                                                             |

---

### **Conflict Resolution**

- **If injected lines overlap within a section, the YAML must fail validation.**
- **When the project declares `laserdisc.disc_type`, any project VITS entry targeting lines within the reserved range for that standard must fail validation** (PAL: F1 6–18, F2 319–331; NTSC/PAL-M: F1 10–18, F2 273–281).
- **A `vitc` injection and laserdisc `codes` must not appear in the same section.** Laserdisc does not use VITC; the biphase system is the sole timecode and address mechanism on laserdisc.
---

---

## **12. Implementation Pipeline**

### **Specification Cross-Check (Section 12)**

- Validation-stage checks listed here are a direct implementation of constraints traced in Sections 7, 8, 11, and 13 (and therefore map to BT.470/1700, SMPTE 170M/244M, IEC 60856/60857, IEC 60461).
- Generation-stage sync, burst, and modulation behavior is grounded in [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md) and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md).
- Output-stage quantization and reserved/excluded code handling is grounded in [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) and [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §4.2.
- Rise/fall-time targets (`140 ns ± 20 ns`, `200 ns ± 50 ns`) are grounded in [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §13 notes (default pulse transitions) and [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md), Table 2/Table 3.

---

The runtime uses a **central pipeline module** to process sections and combine them into the final output. The pipeline controls schedule construction, batched generation, streamed output writes, and progress logging, and is divided into the **Generation Stage** and **Output Stage**.

### **Pipeline Overview**

```
[YAML Project File] → [Validation] → [Pipeline Controller (schedule + progress)] → [Generation Stage (batched frames)] → [Channel Stage (project-level)] → [Chroma Error Stage (project-level)] → [Noise Injection Stage (per-section)] → [Dropout Injection Stage (per-section)] → [Output Stage (append + finalize)] → [CVBS File (Video + Metadata) + Dropout Sidecar (.dropouts.meta)]
```

### **Pipeline Entry Points and Concurrency**

- `VideoSynthPipeline::Run(options, observer, cancellation)` parses the YAML project file and delegates to `RunProject`. `VideoSynthPipeline::RunProject(project, options, observer, cancellation)` runs the pipeline for an already-parsed in-memory `Project` (validate → generate → channel → chroma error → line timing → noise → dropout → output); relative paths in the project are used as-is and must be resolved by the caller. The CLI uses `Run`; front-ends that hold an in-memory project (e.g. a GUI) use `RunProject`.
- `observer` (optional, nullable) is an `IPipelineObserver` receiving stage transitions (`validate`, `generate`, `finalize`), per-batch frame progress (`frames_completed / frames_total`), validation warnings, and a terminal `PipelineRunStatus` (`kSucceeded` / `kCancelled` / `kFailed`) reported exactly once. Callbacks run synchronously on the pipeline's executing thread.
- `cancellation` (optional, nullable) is a thread-safe one-shot `CancellationToken` polled between frame batches. On cancellation the pipeline aborts all in-progress artefacts — video/chroma/metadata via `IOutputStage::AbortWrite`, the WAV tracks and any EFM stream via `AudioTrackGenerator::Abort`, and the dropout sidecar via `DropoutInjectionStage::Abort` — so a cancelled run leaves no partially-written output files, reports `kCancelled` (not an error), and returns `false`.
- A pipeline run is driven from one *run thread*, which may be a worker thread; there is no main-thread affinity. A pipeline instance must not run concurrently with itself, because the single-owner session state (the output stage's open files, the dropout sidecar session, the WAV/EFM writers) is not synchronised. `ILogger`, `IProjectParser`, and `IProjectValidator` implementations are thread-safe.
- With `--threads` (`RunOptions::threads`) resolving to more than one worker, the run spawns a `FrameSynthesisPool`: `IGenerationStage::GenerateFrameBatch`, `ChannelStage::ApplyChannel`, `ChromaErrorStage::ApplyChromaError`, `NoiseInjectionStage::InjectNoise`, `DropoutInjectionStage::ComputeFrameDropouts` and `IOutputStage::EncodeFrame` execute concurrently on pool workers, one frame per job, while the encoded-frame writes, dropout sidecar commits, audio emission and observer callbacks stay on the run thread in frame order. With one thread the pipeline uses the sequential batched loop. Output is byte-identical either way. Cancellation is polled between batches (sequential) or by the pool between frames.

---

### **Detailed Pipeline Steps**

#### **1. Validation Stage**

- Parse the YAML file and validate all fields.
- In the current runtime, validate the implemented subset of fields and constraints only.
- Ensure the selected `signal_state_preset` denotes locked operation when using a 4fsc `sample_encoding_preset`.
- For progressive assets, enforce source-profile and BT.601 source-content compliance requirements defined in [Section 8.1](#81-frame-based-sections) and the referenced asset-spec documents.
- **Fail validation if any errors are found.**

#### **2. Generation Stage**

- **Input**: Validated YAML project file.
- **Output**: `4fsc`-discrete fixed-point representations of **luma (Y)** and **chroma (C)** signals.
- **Steps**:
  1. For each section:
    - Generate the **frame-based content** (`progressive`) from source data that already satisfies BT.601 source-content constraints.
    - Preserve source raster geometry during ingestion (no scaling, no resampling, and no crop of samples or lines).
    - For each frame in the section:
      - Insert **sync pulses** and **colour burst** (see [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md)).
      - Apply **ramping and transition smoothing** to simulate analogue behavior (see [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md) for ramping requirements).
      - Map each active line's source row onto the 4fsc window, nearest pixel or band-limited (see *Horizontal mapping* above), applying any `chroma_line_sign` regions. With `laserdisc.channel.field2_offset`, field 2's rows come from an offset copy of its source picture (`OffsetSourceImage`).
      - When the section sets `picture_response:`, filter each source picture's mapped luma rows vertically before the field split and each line horizontally (see *Picture response* above).
      - When the section sets `luma_bandwidth:`, low-pass each active line's 4fsc-mapped luma before painting it (see *Luma bandwidth limit* above).
      - Low-pass every line to the standard's video bandwidth, last, as a run on a blanking-level line, and paint it with its spill into the porches (see *Video band limit* above).
      - When the run writes a picture truth, record each active line's Y and filtered U/V, or SECAM D′R/D′B (see *Picture truth* above).
    - Emit bounded batches of `4fsc` Y and C sample buffers in fixed-point mV units, ready for handoff to the Channel Stage.

Current implementation note:

- VITS line injections are applied in the generation-stage runtime path on validated target lines.
- Laserdisc biphase injection is resolved per frame by `BiphaseInjectionManager::ResolveFrame` during the schedule-enrichment pass of `BuildFrameSchedule` and rendered as a per-frame patch during synthesis (24-bit biphase, plus 40-bit FM and the white flag for NTSC/PAL-M).
- Runtime synthesis/application for VITC and custom per-line content remains deferred.

#### **3. Channel Stage**

- **Input**: `4fsc`-discrete fixed-point Y/C mV batches from the generation stage; the project's `channel:` block and `laserdisc.channel:` block.
- **Output**: In-place modified Y/C mV buffers; untouched when both blocks are absent or every configured impairment is the identity.
- **Steps**:
  1. Once per batch: build the picture line windows and an `FmBeatModel` (when `laserdisc.channel.fm_beat` is set on PAL); design the `ReplayChannelFilter` from `group_delay` and `response_db` (once, or per frame from the frame's picture number with `response_by_picture`); and build one `TimingOffsetFilter` for the project's offset (integer shift plus a 32-tap fractional-delay kernel when the offset is fractional).
  2. For each frame: add the scaled beat basis to Y inside the picture windows; apply the replay filter to Y and C; apply the edge smear to Y and C; write the circularly delayed copy of Y and C. Y is clamped to the legal fixed-point mV range for the standard after each step; C is not.
- `laserdisc.channel.field2_offset` is not part of this stage: the Generation Stage applies it to field 2's source picture before encoding.
- The stage is owned by `VideoSynthPipeline` (it is stateless) and runs on the pool workers like the other per-frame stages, so output is byte-identical for any `--threads`. `PreviewFrameService` applies it unconditionally, since the channel is part of the previewed signal rather than an optional impairment.

#### **4. Chroma Error Stage**

- **Input**: Fixed-point C mV batches from the channel stage; the project's `chroma_error:` block and project VITS lines.
- **Output**: In-place modified C buffer; untouched when the block is absent or is the identity.
- **Steps**:
  1. Build the picture-line windows once per call: the active window of each horizontal-sync active picture line, less project VITS target lines.
  2. For each frame, seed the jitter RNG from (jitter seed or run base seed, `kChromaJitterSeedDomain`, output frame index).
  3. For each picture line in frame order: draw the line's phase and gain deviations; form Ĉ by convolving the window's samples with the Hilbert kernel (zero-extended at the window edges); write `g·(C·cos θ − Ĉ·sin θ)` rounded to the fixed-point step.
- The stage is owned by `VideoSynthPipeline`; it draws its unseeded-jitter base seed from `std::random_device` when the pipeline is constructed and is otherwise immutable, so it runs on the pool workers and output is byte-identical for any `--threads`. `PreviewFrameService` applies it unconditionally with the channel stage.

#### **5. Line Timing Stage**

- **Input**: Fixed-point Y/C mV batches from the chroma error stage; the project's `line_timing:` block, project VITS lines and the schedule's disc frame indices.
- **Output**: In-place modified Y/C buffers; untouched when the block is absent or every figure is zero.
- **Steps**:
  1. Once per call: build the picture-line windows (and, with `include_burst`, the burst windows of the picture lines), the line offsets and the full-line centre and width.
  2. For each frame: draw the capture and pressing errors of every frame line (`LineTimingStage::FrameErrors`) and sum them; copy Y, then C, and rewrite each picture window (C also each burst window with `include_burst`) from the copy at `n − d(n)`.
- The stage is owned by `VideoSynthPipeline`; it draws its unseeded base seed from `std::random_device` when the pipeline is constructed and is otherwise immutable, so it runs on the pool workers and output is byte-identical for any `--threads`. `PreviewFrameService` applies it with the chroma error stage. Cost when active is about 64 multiply-adds per picture sample per channel (two tabulated kernels).

#### **6. Noise Injection Stage**

- **Input**: `4fsc`-discrete fixed-point Y/C mV batches from the generation stage; project noise parameters per section.
- **Output**: In-place modified Y/C mV buffers with additive Gaussian noise applied to sections that have a capture layer (`noise.enabled`) or a shared layer (`noise.shared.enabled`).
- **Steps**:
  1. For each frame in the batch, look up the owning section from the frame schedule.
  2. Skip frames whose section has neither layer configured.
  3. Shared layer, when present: seed `std::mt19937_64` with `DeriveImpairmentSeed(shared.noise_seed, kSharedNoiseSeedDomain, disc_frame_index)` (splitmix64 mix, `impairment_seed.h`; hand-built schedules without enrichment use the schedule position), draw unit normals (shaped when `shared.spectrum` is set) and scale by the constant σ from `shared.noise_db`. With `level_term`, add a second component from its own RNG, seeded with `DeriveImpairmentSeed(shared.noise_seed, kSharedLevelNoiseSeedDomain, disc_frame_index)` (so the constant component is unchanged), shaped by `level_term.spectrum`, with σ from `level_term.noise_db` times the `level_db` gain at each sample's pressing luma. The pressing luma is a copy of Y taken by the caller before `ChannelStage` (`InjectNoise`'s `pressing_y_mv`, needed only when `NoiseInjectionStage::NeedsPressingLuma` — channel active and some section has a level term); otherwise Y as it arrives stands in for it. When the channel block carries a non-zero `timing_offset_samples`, delay the layer by it with `TimingOffsetFilter` (circular within the frame), as the channel stage delayed the picture; the level term is delayed with the constant component.
  4. Capture layer, when present:
     - Derive floor sigma (`σ_f_mV`) and proportional coefficient (`k`) from `noise_db` and `noise_spread_db`.
     - Seed `std::mt19937_64` per frame from a base seed mixed with `section_index` and `global_frame_index`, so output is independent of batch size and thread count. The base seed is the section's `noise_seed` when set (reproducible across runs); otherwise it is drawn once per run from `std::random_device`, so unseeded noise differs between runs.
     - With `spectrum`, draw `samples_per_frame + taps − 1` unit normals and shape them by valid convolution (no edge effects); otherwise draw one unit normal per sample, as before, so unshaped projects keep their exact output.
     - Without `spread_spectrum`, the noise standard deviation at each sample is `sqrt(σ_f² + (k × Y_mV)²)`, applied to the (shaped) unit normal.
     - With `spread_spectrum` and `k ≠ 0`, the floor unit normals (shaped by `spectrum`, or white, drawn into a buffer first) and a second, independent sequence shaped by `spread_spectrum` are drawn from the same RNG; the sample is `σ_f·u_floor + k·Y_mV·u_spread`. The variance is the same `σ_f² + (k·Y)²`, but the level-dependent power follows its own spectrum.
  5. Sum the two layers' fixed-point noise values. On Y/C output (`output.signal_type: yc`) add the sum to both Y and C (correlated noise), so each file carries the configured level; on composite output add it to Y only, since the composite sample is Y + C and adding it to both would double the noise (+6 dB). Y samples are clamped to the legal fixed-point mV composite range for the standard; C samples are not, since zero-centred saturated chroma legitimately exceeds that range — the output stage clamps Y + C and the chroma file.
- **Spectrum shaping** (`NoiseSpectrumFilter`): a 255-tap linear-phase FIR designed by frequency sampling of the interpolated table, a direct inverse real DFT, a Hann window and normalisation to Σh² = 1. Filters are designed once per distinct (sample rate, table) and cached behind a mutex; convolution is direct, so there is no FFT dependency. The cost is paid only by sections that configure a spectrum.

#### **7. Dropout Injection Stage**

- **Input**: In-place fixed-point Y/C mV batches (after noise); project dropout parameters per section.
- **Output**: In-place modified Y/C mV buffers with random and/or scratch dropouts applied; `<basename>.dropouts.meta` SQLite sidecar populated.
- **Steps**:
  1. On first call (`Begin`), open the sidecar SQLite file at the path derived from the (video-colocated) metadata path (`.meta` → `.dropouts.meta`). Create the `dropout_run` table (schema version 5) and begin a single transaction.
  2. For each frame in the batch:
     - Determine owning section; skip if no dropout type is active.
     - **Scratch pass**: for each pre-computed scratch event, apply the triangular amplitude/width envelope at the current frame index; record covered intervals.
     - **Random pass**: draw `N ~ Poisson(frequency)` random events; clip each event against scratch-covered intervals; merge adjacent residuals; apply signal push.
     - Section-anchored types draw from (seed, section index, output frame or event index); disc-anchored types draw from the seed and the frame's `disc_frame_index` (random) or the section's first disc frame (scratch).
     - For each surviving run: split at active-picture boundaries; apply `lerp(original_mV, target_mV, push_fraction)` to both Y and C; for a flagged type, write `dropout_run` row with `severity = 75` (visible) or `25` (non-visible). Unflagged types write no row.
  3. Clamp modified Y samples to the legal fixed-point mV composite range. C samples are not clamped (zero-centred saturated chroma legitimately exceeds that range); the output stage clamps Y + C.
  4. On `Finalize`, commit the transaction and close the database handle.
  5. If no section has dropout injection enabled, the sidecar is not created.

#### **8. Output Stage**

- **Input**: `4fsc`-discrete Y and C signal batches from the generation stage.
- **Output**: CVBS file (video + metadata).
- **Steps**:
  1. **Generate Metadata**:
    - Create the CVBS file header with all required metadata (see [CVBS File Format Specification](../cvbs-file-format-specification/docs/index.md)).
  2. **Composite Formation and Quantisation** (composite mode) / **Y/C Quantisation** (Y/C mode):
    - **Composite** (`signal_type: composite`): Combine the fixed-point luma and chroma sample buffers into a composite sample stream; encode to the active output preset representation.
    - **Y/C** (`signal_type: yc`): Encode luma samples identically to composite luma; encode chroma samples centred at code 512 per the CVBS File Format Specification (§ Sample Encoding Presets); write to separate `.cvbsy` and `.cvbsc` files.
    - In both modes, map fixed-point mV samples to 10-bit integers using the normative linear mapping for the active standard (EBU Tech. 3280-E for PAL, SMPTE 244M-2003 for NTSC). See [§6.1](#61-signal-levels) for the formulae.
    - Clamp to the legal code range; excluded values (codes 0–3 and 1020–1023) must not appear in output.
  3. **mV to Integer Conversion**:
    - Encode the quantised composite code stream into the active output preset representation.
  4. **Output Formatting**:
    - Append each generated batch directly to the **video file** as it completes.
    - Finalize by writing metadata to the **metadata file** once all expected frames have been written.

Current implementation note:

- The output stage always receives 4fsc frames. For the 4fsc presets it encodes them directly; for `RAW_S16_28M`/`RAW_S16_40M` it linearly resamples each frame to the preset's frame span first. There is no NCO-driven sampling step.

---

### **Ramping and Transition Smoothing**

To simulate **analogue output**, the generator must:

- Avoid **sharp transitions** in the signal.
- Apply **ramping** to sync pulses, colour burst, and active video transitions as specified in [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md) and [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md).
- **Rise/Fall Times**:
  - **Luma**: 140 ns ± 20 ns (10% to 90% of white level) (see [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md)).
  - **Chroma**: 200 ns ± 50 ns (10% to 90% of chroma amplitude) (see [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md)).

---

---

## **13. Error Handling and Validation**

### **Specification Cross-Check (Section 13)**

- `video_standard_preset`/line-range consistency checks map to [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Annex 1, Table 1 and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §1.1.
- `signal_state_preset` and 4fsc sample-encoding checks map to [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md) §3.1 and [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md) §1.1.1.
- Laserdisc reserved-range conflicts and laserdisc-only placement logic map to [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md) §9.1.4/§10 and [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md) §9.1.5/§10.
- VITC constraints (including incompatibility decisions when laserdisc is active in the same section) map to [IEC 60461:2010](../analogue-video-specifications/docs/video_metadata/IEC-60461-2010-Time-and-control-code/IEC-60461-2010-Time-and-control-code.md) Clause 9 and laserdisc Clause 10 families.
- Frame-rate checks map to [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md), Annex 1 Table 1 and [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md) §11.3.

---

### **Current Implementation Status**

The current validator enforces a narrower subset than the full design intent in this section:

- Implemented: standard selection, sample-encoding and signal-state preset constraints, output-path requirements (including `signal_type` validation and `.cvbsy`-suffix enforcement for Y/C mode), progressive source profile checks, accepted raster checks, NTSC/PAL-M black-setup constraints, and validator-side VITS/line-injection compatibility checks including overlap detection, laserdisc reserved-range conflicts, and VITC/laserdisc incompatibility (VITC itself is then rejected as not implemented).
- Implemented: top-level `laserdisc:` block validation (`disc_type` value, pilot/VBI burst standard restrictions, EFM audio, LaserVision channel ranges and standard restrictions, SECAM rejection, and a section `laserdisc:` block without the top-level block) and full laserdisc biphase validation including `laserdisc.area`/code_type matrix enforcement (a section with `codes` must set `area`), IEC value range constraints (`picture_number`/`fm_picture_number` `start_value` against the standard's maximum — the start value only, not the incremented count — `chapter` 0–79, and the `users_code` X₁ 0–7 and D = `0xD` nibbles; the CLV clocks take no parameters), CAV minimum duration **warnings** (lead-in ≥ 938 frames, lead-out ≥ 1250 frames; skipped for `duration_frames: "all"`), a CAV-only minimum chapter length **warning** (`ValidateChapterLengths`: a chapter run shorter than 30 frames; runs containing a `duration_frames: "all"` section are skipped, and CLV discs are not checked), the NTSC/PAL-M VIRS mandatory presence check (a `virs` entry in the project-level `line_injections.vits` when `laserdisc.disc_type` is set), and VITS/biphase reserved-range line conflict detection.
- Implemented: project-level `channel:` validation (`timing_offset_samples` in [−8.0, 8.0] and finite).
- Implemented: project-level `chroma_error:` validation (gain, phase and jitter ranges, finiteness, SECAM rejection).
- Implemented: project-level `line_timing:` validation (figure and correlation ranges, finiteness, required pressing seed, `include_burst` rejected on SECAM).
- Implemented: per-section noise parameter validation (range, spread floor, mutual dependency, spectrum tables, shared-layer level and seed), dropout validation (scale range, an error for a `dropouts:` block that enables neither type, and a seed for `anchor: disc`), luma bandwidth validation (cutoff and transition ranges), `chroma_line_sign` validation (PAL/PAL-M only, regions inside the raster and following the switch on at least one component), `output.truth` validation (not SECAM; a warning with OSD overlays), and audio validation (including an error when a tone sets both `ramp:` and `frequency`).
- Implemented: disc-structure section ordering. When any section's `laserdisc.area` is `lead_in` or `lead_out`, the section sequence must be `[lead_in] programme_area... [lead_out]`: at most one `lead_in` (first) and one `lead_out` (last), no section may precede the `lead_in` or follow the `lead_out`, and every section after a `lead_in` or before a `lead_out` must be `programme_area`. Out-of-order sections would break monotonic picture-number and time-code generation (IEC 60856/60857). The GUI surfaces these errors through the shared validator in the validation issues dock.
- Not yet implemented in the validator/runtime pair: VITC and custom per-line content runtime paths.

The rule set below remains the intended validation contract for VITC and custom per-line content, which are not yet implemented.

---

### **Validation Rules**

1. **CVBS Presets**:
  - Only one `video_standard_preset` (PAL, NTSC, PAL_M or SECAM) per project.
  - Only one `sample_encoding_preset` per project.
  - Only one `signal_state_preset` per project.
  - Output resolution is fixed by the standard (720x576 for PAL and SECAM, 720x486 for NTSC and PAL-M) and must not be specified in the project file.
  - `sample_encoding_preset` must be a supported 4fsc or raw preset; `signal_state_preset` must be `STANDARD_STABLE_LOCKED` (`STANDARD_STABLE_UNLOCKED` for SECAM).
  - `laserdisc.pilot_burst` can **only be enabled for PAL projects**; any other standard is **invalid**. A warning is emitted when the preset cannot carry the burst's sub-sync trough.
  - `laserdisc.vbi_burst` can **only be enabled for NTSC projects**; any other standard is **invalid**. A warning is emitted when the preset cannot carry the burst's sub-sync trough on the broad pulses.
  - `ntsc_black_setup_ire` can **only be specified for NTSC or PAL-M projects**. If specified for PAL or SECAM, the YAML is considered **invalid**.
  - `ntsc_black_setup_ire` must be either `7.5` or `0.0`.
2. **Sections**:
  - Each section must have a valid `type` (`progressive`).
  - Each section must have at least one of:
    - Frame-based content (`progressive`).
    - Line injections (section `laserdisc.codes` or `line_injections`).
  - For `progressive` sections, `source` must point to a valid file.
  - **Input source frame rate must match the required output format and be constant (including MKV and MP4 sources)**. A section with `cadence.pattern: "2:3"` instead requires 24000/1001 film on a 525-line standard (validated and sized by `film_cadence`, generated field by field as described under *Progressive Source to Two-Field Frame Conversion*).
  - **Progressive source must match a supported source profile (Section 8.1): EXR still rules, or for video a container matching its extension, a video stream and no crop metadata.**
  - **Video field order opposite to the output dominance, or a non-BT.601 sample aspect ratio, is a warning.**
  - **Progressive source dimensions must be PAL: `720x576`; NTSC: `720x486`**.
  - **Scaling/resizing of progressive sources is not supported**.
  - **Ingestion must preserve the full source raster geometry (`720x576` or `720x486`) with no horizontal crop, no vertical crop, and no sample-rate conversion.**
  - **Ingestion must not apply implicit width normalization or ad-hoc crop/remap operations**.
  - **Disc-structure section ordering** (applies when any section's `laserdisc.area` is `lead_in` or `lead_out`):
    - At most one `lead_in` section; if present, it must be the **first** section (no section may precede it).
    - At most one `lead_out` section; if present, it must be the **last** section (no section may follow it).
    - Every section after a `lead_in` or before a `lead_out` must be `programme_area`.
    - Violations are **errors**: out-of-order sections would break monotonic picture-number and time-code generation (IEC 60856/60857).
3. **Line Injection Constraints**:
  - `target_lines` must be within the valid range for the standard (1-625 for PAL, 1-525 for NTSC).
  - A section's `laserdisc.codes` take no `target_lines` (the key is not accepted, so it is a parse error): line placement is fixed by the standard.
  - **If injected lines overlap within a section, the YAML must fail validation.**
  - **When the project declares `laserdisc.disc_type` (a laserdisc project), no project VITS entry may target lines within the laserdisc reserved ranges** (PAL: Field 1 lines 6–18, Field 2 lines 319–331; NTSC/PAL-M: Field 1 lines 10–18, Field 2 lines 273–281).
  - **A `vitc` injection and laserdisc `codes` must not appear in the same section.** Laserdisc does not use VITC.
4. **Noise Parameters** (per-section `noise:` block):
  - `noise_db` must be in **[20.0, 61.0] dB** (error if outside this range).
  - `noise_spread_db` must be **≥ 0.0** (error if negative).
  - `noise_db − noise_spread_db` must be **≥ 20.0** (White SNR floor limit; error if violated).
  - `noise_spread_db`, `spectrum` or `spread_spectrum` present without `noise_db` is a parse error.
  - `spread_spectrum` with `noise_spread_db` 0 raises a **warning**.
  - `spectrum` (capture and `shared`) and `spread_spectrum`: frequencies strictly ascending in [0, 4fsc Nyquist], `relative_db` in [−60, +40].
  - `shared.noise_db` must be in **[20.0, 61.0] dB**; `shared.noise_seed` is required; `shared.noise_spread_db` is a parse error.
  - `shared.level_term`: `noise_db` and `level_db` required (parse error otherwise); `noise_db` in [20.0, 61.0]; `level_db` ≥ 1 point, mV strictly ascending in [0, 800], `relative_db` in [−60, +20]; `spectrum` follows the spectrum rules.
  - `shared` on a CAV section without a `picture_number` code raises a **warning** (pressing noise falls back to output position).
  - If `noise_spread_db > 0` and no VITS injection targets the orc-gui White SNR measurement line (PAL: frame line 19; NTSC: frame line 20), a **warning** is emitted that the White SNR target will not be verifiable in orc-gui without a suitable VITS white-flag injection.
5. **Channel Parameters** (project-level `channel:` block):
  - `timing_offset_samples` must be in **[−8.0, 8.0]** and finite (error otherwise).
  - `edge_smear.fraction` in **[0, 0.5]** and `edge_smear.tau_samples` in **(0, 100]** (error otherwise).
  - An empty `channel:` block, an unknown key (including `fm_beat`, which names `laserdisc.channel.fm_beat`) or a non-numeric value is a parse error.
6. **Chroma Error Parameters** (project-level `chroma_error:` block):
  - `gain` in **[0.5, 1.5]**, `phase_deg` in **[−180.0, 180.0]**, `line_jitter.phase_deg` in **[0.0, 10.0]**, `line_jitter.gain` in **[0.0, 0.1]**, `differential` levels in **[−50, 150]** IRE strictly ascending with gains in **[0.5, 1.5]** and phases in **[−30, 30]**, `crosstalk.v_to_u`/`u_to_v` in **[−0.5, 0.5]**, all finite (error otherwise).
  - `chroma_error:` on a SECAM project is an error, as is `crosstalk.alternate_with_switch: true` on NTSC.
  - An empty `chroma_error:`, `line_jitter:`, `differential:` or `crosstalk:` block, an unknown key, a non-numeric value or a non-boolean `include_burst`/`alternate_with_switch` is a parse error.
7. **Line Timing Parameters** (project-level `line_timing:` block):
  - `line_ns`, `field_ns` and `slope_ns` in **[0, 50]** ns and `line_correlation` in **[0, 0.99]**, for the capture layer and `shared`, all finite (error otherwise).
  - `shared:` without `seed` is an error; `include_burst: true` on SECAM is an error.
  - An empty `line_timing:` or `shared:` block, a top-level `seed` without a capture figure, an unknown key, a non-numeric value, a non-integer seed or a non-boolean `include_burst` is a parse error.
8. **Dropout Parameters** (per-section `dropouts:` block):
  - `random.scale` must be in **[0, 20]** (error if outside this range; `0` means disabled).
  - `scratch.scale` must be in **[0, 20]** (error if outside this range; `0` means disabled).
  - A `dropouts:` block where both `random.scale` and `scratch.scale` are `0` (or both sub-blocks are absent) is a **validation error** — omit the `dropouts:` key entirely to disable.
  - If `scratch.scale > 0` and the derived maximum scratch lifespan (from `DeriveScratchDropoutParams(scale).max_dur_frames`) exceeds an integer `section.duration_frames` (sections with `"all"` are not checked), a **warning** is emitted indicating the scratch event will not complete its full triangle envelope within the section.
  - An active type with `anchor: disc` and no `seed` is an error. An unknown `anchor` value or a non-boolean `flagged` is a parse error.
  - **Picture response** (per-section `picture_response:`): a scalar must be `domesday`; a map takes `horizontal_db` (MHz in **[0, 2 f_sc]**) and/or `vertical_db` (cycles per row in **[0, 0.5]**), each strictly ascending with levels in **[−60, +20] dB**. A map with neither curve is an error; another preset name, a malformed curve or an unknown key is a parse error.
  - **Luma bandwidth** (per-section `luma_bandwidth:` block): `transition_mhz` in **[0.1, 2.0]**; `cutoff_mhz` in **[0.5, 2 f_sc − transition_mhz/2]**, where 2 f_sc is the 4fsc Nyquist frequency (error otherwise). A missing `cutoff_mhz`, an unknown key or a non-numeric value is a parse error.
  - **Chroma line sign** (per-section `chroma_line_sign:` list): PAL and PAL-M only (error otherwise); every region must have a positive width and height, lie inside the 720×576 (PAL) or 720×486 (PAL-M) source raster and set `u` or `v` to `follow_switch` (errors). A non-list value, a missing `region` or coordinate, a non-integer coordinate, an unknown mode or key is a parse error. `horizontal_resample` other than `nearest`/`bandlimited`, or `horizontal_mapping` other than `active_window`/`bt601`, or `active_extent` other than `window`/`source`, is a parse error; `active_extent: source` without `horizontal_mapping: bt601` is an error.
  - **Picture truth** (`output.truth`): a warning when any section has OSD overlays (the truth excludes them).
9. **LaserDisc** (top-level `laserdisc:` block and section `laserdisc:` blocks):
  - An empty block or an unknown key is a parse error; so is any of the LaserDisc keys placed in another block (`cvbs_presets.pal_laserdisc_pilot_burst`, `cvbs_presets.ntsc_laserdisc_vbi_burst`, `output.efm_audio`, `line_injections.disc_type`, `channel.fm_beat`, `sections[].section_type`, a section `line_injections` entry with `type: laserdisc`), with a message naming the replacement.
  - `disc_type` must be `CAV` or `CLV`; it is required when any section carries `codes`. A section with `codes` must set `laserdisc.area`. A section `laserdisc:` block without the top-level block is an error. The whole block, or any section `laserdisc:` block, on SECAM is an error.
  - `laserdisc.channel`: `fm_beat` and `group_delay.preset: iec60856_nominal` are 625-line PAL only; `fm_beat.carrier_black_hz` in **[6.9e6, 7.3e6]**, `fm_beat.level_db` in **[−60, 0]**, `group_delay.scale` in **[−2, 2]**, `group_delay.points_ns` MHz strictly ascending in [0, 4fsc Nyquist] with delays in **[−1000, 1000]** ns, `response_db` (and each `response_by_picture` entry's) MHz strictly ascending in [0, 4fsc Nyquist] with levels in **[−60, +20]** dB, `field2_offset.x_samples` in **[−8, 8]**, `field2_offset.y_lines` in **[−4, 4]** (errors). `response_db` with `response_by_picture`, fewer than two `response_by_picture` entries, or pictures below 1 or not ascending are errors.
10. **EFM Digital Audio** (`laserdisc.efm_audio:` block):
  - `pair` must be in **[0, 7]** (error if outside this range).
  - `video_standard_preset` must be `PAL`, `NTSC` or `PAL_M` — SECAM has no LaserDisc digital audio specification (error otherwise).
  - If no section declares the selected `pair`, a **warning** is emitted: no `.efm` file is written.
  - More than **79** `programme_area` sections is an error (IEC 60856 Amd 2, 13.5.3.3 / IEC 60857 Amd 2, 13.6.3.3 — one track per section).
  - A `programme_area` section shorter than **4 s** (**6 s** for the first, whose leading 2 s are the mandatory pause) emits a **warning** (IEC 60908-1999, 17.5.1).
  - A project with no `lead_in` section emits a **warning**: no table of contents is emitted.
  - `sound` other than `stereo` or `bilingual` is a parse error.
  - On PAL, with `efm_audio` or `efm_data`, a section `programme_status` code whose audio/video mode (X4) is not 2 emits a **warning**: with EFM the analogue audio subcarriers are not recorded, which the status code states as mode 2 (IEC 60856 Amd 2, §13.4 and Appendix C.1).

---

### **Error Messages**

Representative messages as emitted by the parser (`src/yaml_project_parser.cpp`) and validator (`src/project_validator.cpp`). Validator messages are prefixed with their category (`Project configuration error:`, `Line injection validation error:`, `Progressive section validation error:`, …).

| **Error**                                  | **Message**                                                                                                                              |
| ------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------- |
| Unknown key (e.g. a `resolution` field)    | "`<context>` contains unsupported field: '`<key>`' …" (parse error) |
| Invalid standard                           | "Project configuration error: video_standard_preset must be 'PAL', 'NTSC', 'PAL_M', or 'SECAM'." |
| Invalid sample encoding preset             | "Project configuration error: sample_encoding_preset must be one of the supported CVBS or raw presets." |
| Invalid signal state preset                | "Project configuration error: signal_state_preset must be 'STANDARD_STABLE_LOCKED'." (`… 'STANDARD_STABLE_UNLOCKED' for SECAM projects.`) |
| LaserDisc key outside the `laserdisc` blocks | "`<block>`.`<key>` has moved to `<replacement>`." (parse error, e.g. "cvbs_presets.pal_laserdisc_pilot_burst has moved to laserdisc.pilot_burst."); a section entry with `type: laserdisc`: "line_injections[] type 'laserdisc' has moved: laserdisc codes go in the section's laserdisc.codes list." |
| Invalid pilot burst                        | "Project configuration error: laserdisc.pilot_burst can only be enabled for PAL projects." |
| Invalid VBI burst                          | "Project configuration error: laserdisc.vbi_burst can only be enabled for NTSC projects." |
| Codes without disc type                    | "Laserdisc validation error: a section declares laserdisc codes but laserdisc.disc_type is not set. Set laserdisc.disc_type to 'CAV' or 'CLV'." |
| Codes without disc area                    | "Laserdisc validation error: section '`<name>`' carries laserdisc codes, so its laserdisc.area must be set to 'lead_in', 'programme_area' or 'lead_out'." |
| Section block without project block        | "Laserdisc validation error: section '`<name>`' has a laserdisc block, but the project has no top-level laserdisc block. Add one (with disc_type for biphase codes)." |
| LaserDisc on SECAM                         | "Project configuration error: there is no SECAM LaserVision format, so the laserdisc block, section laserdisc blocks and laserdisc VITS placement are not available for SECAM projects." |
| Invalid NTSC black setup scope             | "Project configuration error: ntsc_black_setup_ire can only be specified for NTSC or PAL-M projects." |
| Unknown asset root                         | "…: unknown asset root '`<name>`' in `<field>`. Known roots: bundled, user, project, output." |
| Invalid line injection target lines        | "Line injection validation error: VITS target line `<n>` is outside the valid frame-line range for `<standard>`." |
| Laserdisc reserved range conflict          | "Line injection validation error: VITS target line `<n>` conflicts with laserdisc reserved VBI ranges for `<standard>`." |
| VITC with laserdisc                        | "Line injection validation error: vitc and laserdisc injections cannot appear in the same section." |
| Overlapping target lines                   | "Line injection validation error: overlapping VITS target line `<n>` within the project VITS set." |
| Unimplemented injection type               | "Project configuration error: line injection type '`<type>`' is not implemented in the current runtime." |
| Missing NTSC/PAL-M VIRS                    | "Line injection validation error: NTSC and PAL-M laserdisc projects require a virs VITS injection for colour (IEC 60857 §9.1.3)." |
| Invalid progressive source dimensions      | "Progressive section validation error: source raster must be 720x576 for PAL and 720x486 for NTSC or PAL-M." |
| Invalid frame rate                         | "Progressive section validation error: source frame rate must be <requirement>." (25 fps, 30000/1001 fps, or 24000/1001 fps for a `"2:3"` cadence) |
| Variable frame rate                        | "Progressive section validation error: source has a variable frame rate; convert it to a constant frame rate first." |

---

---

## **14. CLI Interface**

### **Specification Cross-Check (Section 14)**

- This section defines application interface behavior (non-normative to analogue waveform standards).
- `--validate` behavior is intended to enforce constraints traced to Sections 7, 11, and 13 (which are normatively tied to BT.470/1700, SMPTE 170M/244M, IEC 60856/60857, IEC 60461).

---

### **Usage**

```bash
videosynth --project project.yaml [options]
```

---

### **Options**


| **Option**   | **Description**                                   | **Default** |
| ------------ | ------------------------------------------------- | ----------- |
| `--project`  | Path to the YAML project file (required).         | -           |
| `--validate` | Validate the YAML file without generating output. | `false`     |
| `--version`  | Print the build version (short git commit hash, `-dirty` suffix for modified trees, or the release override string) and exit. | -           |
| `--threads <n>` | Frame synthesis worker threads: `auto` (one per hardware thread) or a positive integer. `1` selects the pure sequential path. Output is byte-identical regardless of the thread count. | `auto` |
| `--template-cache-mb <n>` | Frame template cache capacity in MiB; `0` disables the cache (see [Section 4](#4-generation-stage), Frame Template Cache). Output is byte-identical regardless of the capacity. | `512` |
| `--log-level <level>` | Set the log level to `info`, `debug`, or `trace`. | `info` |
| `--log-file <filename>` | Write log output to the specified file in addition to the console. | none |
| `--asset-root <name>=<path>` | Map the `{name}` logical asset root to `<path>` (repeatable); overrides the built-in `bundled`/`user` roots. See [Asset Roots & Path Resolution](#asset-roots-path-resolution). | environment / install prefix |
| `--output-root <path>` | Directory the `{output}` root resolves to (shorthand for `--asset-root output=<path>`). | `$VIDEOSYNTH_OUTPUT_DIR`, else the project file's directory |

The output path is configured in YAML under `output.video_path`; the metadata sidecar and audio track are colocated with it.

Multi-threaded generation splits frame processing into a sequential
schedule-enrichment pass (per-frame VBI code words, colour-sequence indices,
OSD token strings) followed by order-independent per-frame sample synthesis on
a worker pool; frames are reassembled in order (bounded to 2 × thread count
in-flight frames) before output, dropout-sidecar, and audio emission, so all
emitted artefacts match the sequential path byte for byte.

Workers carry as much of the per-frame work as ordering allows. Besides
synthesis, noise and dropout computation, each worker also **encodes** its
frame into output sample codes (`IOutputStage::EncodeFrame`, a const function
of the session state resolved by `BeginWrite`), leaving the single consumer
thread with one `write` per file per frame plus the sidecar and audio
bookkeeping that must happen in order. Frame buffers are recycled through a
free list sized to the reassembly window, so steady-state generation allocates
no whole-frame buffers and peak resident memory stays bounded by that window
rather than by allocator churn.

---

### **Example**

```bash
# Generate CVBS output from a project file
videosynth --project pal_test.yaml

# Validate a project file without generating output
videosynth --project ntsc_test.yaml --validate

# Generate on the pure sequential path (single-threaded)
videosynth --project pal_test.yaml --threads 1

# Generate with debug logging and a log file
videosynth --project pal_test.yaml --log-level debug --log-file out/videosynth.log
```

---

### **GUI logging options**

`videosynth-gui` accepts the same `--log-level <level>` and `--log-file
<filename>` options (both `--option value` and `--option=value` forms). They
configure the application logger — which also receives Qt's own diagnostics
via the message bridge — and, for the lifetime of the session, override the
persisted generation preferences for every pipeline run started from the GUI.
When the options are absent, the application logger stays at `info` on stderr
and generation runs follow the Preferences dialog settings. An invalid level
or missing value exits with code 2, matching the CLI.

```bash
# Run the GUI with trace logging captured to a file
videosynth-gui --log-level trace --log-file out/videosynth-gui.log
```

---

---

## **15. Build and Packaging**

### **Specification Cross-Check (Section 15)**

- This section is implementation/tooling guidance and does not introduce analogue waveform constants.
- No additional normative analogue-spec clauses are required here beyond those already referenced in design requirements sections.

---

### **Build Environment**

- **Language**: C++17 (`CMAKE_CXX_STANDARD 17`, extensions off).
- **Build System**: CMake ≥ 3.20 (Ninja in the Nix shell); single-config builds default to `Release`.
- **Environment**: Nix. `flake.nix` provides the package (`packages.default`), the documentation site (`packages.docs`) and the development shell (`devShells.default`); `default.nix` re-exports the flake's default package.
- **Dependencies**:
  - **YAML parsing**: [yaml-cpp](https://github.com/jbeder/yaml-cpp).
  - **Logging**: [spdlog](https://github.com/gabime/spdlog).
  - **Metadata sidecars**: SQLite3.
  - **EXR stills**: OpenEXR (with zlib).
  - **Video and audio decode**: the external `ffmpeg`/`ffprobe` programs, run as child processes (no FFmpeg libraries are linked). Every one is started through `ChildProcessReader` (`src/child_process.cpp`), not `popen`. Its pipe is close-on-exec and is created and spawned under one process-wide lock, so a decoder opened on one thread never leaks its pipe into a child started on another. Each child runs in its own process group. A decoder abandoned mid-stream sends that group SIGTERM, then SIGKILL after a 1 s grace period, so teardown never depends on ffmpeg hitting EPIPE. The programs are found on `PATH`; when `/bin/sh` cannot find one (exit status 127, `IsCommandNotFoundStatus`), the probe or decoder reports "`<program>` was not found on PATH" instead of a generic failure.
  - **GUI**: Qt 6 (Widgets, Svg), only when `VIDEOSYNTH_BUILD_GUI` is on.
  - **Testing**: [Google Test](https://github.com/google/googletest), only when `VIDEOSYNTH_BUILD_TESTS` is on.

---

### **Nix Configuration**

The flake's package derivation builds with CMake and Ninja (plus `pkg-config` and `qt6.wrapQtAppsHook`) against yaml-cpp, spdlog, gtest, sqlite, openexr, zlib, ffmpeg, qtbase and qtsvg. It passes `-DCMAKE_BUILD_TYPE=Release`, `-DPROJECT_VERSION_OVERRIDE=<version>`, `-DVIDEOSYNTH_ENABLE_CLANG_TIDY=OFF` and `-DVIDEOSYNTH_BUNDLED_ASSET_DIR=$out/share/videosynth/assets`, and its check phase runs only the unit lane (`ctest -L unit`). FFmpeg in `buildInputs` only serves the build, so `qtWrapperArgs` prefixes the FFmpeg `bin/` onto `PATH`; `wrapQtAppsHook` wraps every executable in `bin/`, so the one argument list covers both `videosynth` and `videosynth-gui`. The `checks.runtime-ffmpeg-path` flake check runs the installed CLI under `env -i` (no caller `PATH`) and validates a project whose only section is a bundled MKV, so losing that runtime `PATH` fails `nix flake check`. The development shell adds Python (with numpy), clang-tools, ccache and the MkDocs environment. Run project workflows inside it with `nix develop "path:$PWD" --command <command>`.

---

### **CMake Configuration**

`CMakeLists.txt` defines:

| Target | Kind | Contents / links |
| --- | --- | --- |
| `videosynth_efm` | static library | `src/efm/*.cpp`; no dependency on `videosynth_core` |
| `videosynth_core` | library | All non-GUI sources in `src/`; links `videosynth_efm`, yaml-cpp, `spdlog::spdlog`, `SQLite::SQLite3`, `OpenEXR::OpenEXR` |
| `videosynth` | executable | `src/main.cpp` (the CLI); links `videosynth_core` |
| `videosynth_gui_lib` / `videosynth-gui` | static library / executable | `src/gui/`; links `videosynth_core`, `Qt6::Widgets`, `Qt6::Svg` (when `VIDEOSYNTH_BUILD_GUI` is on and Qt 6 is found) |

The version string comes from `PROJECT_VERSION_OVERRIDE` or, failing that, the short git commit hash with a `-dirty` suffix, and is written to the generated `videosynth_version.h`. `VIDEOSYNTH_BUNDLED_ASSET_DIR` (default: the in-tree `videosynth-assets/assets`) is compiled into `videosynth_core` as the `{bundled}` root; the `VIDEOSYNTH_ASSET_DIR` environment variable overrides it at runtime. `cmake --install` installs the binaries, the desktop metadata (GUI builds) and the bundled asset library to `share/videosynth/assets`. Tests are added from `tests/CMakeLists.txt` when `VIDEOSYNTH_BUILD_TESTS` is on.

---

### **Desktop Integration**

The GUI is a desktop application and installs the Freedesktop metadata that makes it appear in the GNOME (and other XDG) application menus. The reverse-DNS application ID `io.github.decode_orc.VideoSynth` is the single identity used by all of them, and is also passed to `QApplication::setDesktopFileName()` so a desktop shell can associate a running window with its menu entry.

`cmake --install` places, when `VIDEOSYNTH_BUILD_GUI` is on:

| Installed path | Source |
| --- | --- |
| `share/applications/io.github.decode_orc.VideoSynth.desktop` | `packaging/linux/` |
| `share/metainfo/io.github.decode_orc.VideoSynth.metainfo.xml` | `packaging/linux/*.metainfo.xml.in`, configured by CMake |
| `share/icons/hicolor/<size>/apps/io.github.decode_orc.VideoSynth.png` | `assets/videosynth-icon-<size>.png` |
| `share/icons/hicolor/scalable/apps/io.github.decode_orc.VideoSynth.svg` | `assets/videosynth-logo.svg` |

The AppStream release entry is filled from the `VIDEOSYNTH_RELEASE_VERSION` and `VIDEOSYNTH_RELEASE_DATE` cache variables, which default to the build version and the current UTC date; packaged builds pass the release tag and its date.

### **Packaging Build Options**

Three CMake options separate the shipped artefacts from the development gates, so a packaging build never fails on tooling that only the dev shell pins. (`VIDEOSYNTH_BUILD_GUI`, default `ON`, separately selects whether the Qt GUI is built.)

| Option | Default | Packaging value |
| --- | --- | --- |
| `VIDEOSYNTH_BUILD_TESTS` | `ON` | `OFF` — skips the test suites and the Google Test dependency |
| `VIDEOSYNTH_ENABLE_CLANG_FORMAT` | `ON` | `OFF` — the formatter version differs between environments |
| `VIDEOSYNTH_ENABLE_CLANG_TIDY` | `ON` | `OFF` — packaged toolchains ship an unwrapped clang-tidy that cannot resolve the standard library headers |

### **Flatpak**

`packaging/flatpak/io.github.decode_orc.VideoSynth.yml` builds the Linux desktop package on the `org.kde.Platform` runtime (Qt 6). The GUI is the manifest's `command`; the CLI ships in the same bundle and is reached with `flatpak run --command=videosynth`.

- **Filesystem access**: `--filesystem=host`, plus `/media` and `/run/media`. Generation reads source media and writes multi-gigabyte sample files at user-chosen paths, so the sandbox is given unrestricted read/write access to the user's own filesystem rather than a portal-mediated subset.
- **Bundled modules**: yaml-cpp, spdlog, Imath and OpenEXR are built into `/app` (the runtime carries neither), as is FFmpeg — Section 8.1's progressive video sources shell out to the `ffmpeg` and `ffprobe` programs, which no runtime provides. sqlite3 and zlib come from the runtime.
- **Asset root**: the manifest configures the build with `-DVIDEOSYNTH_BUNDLED_ASSET_DIR=/app/share/videosynth/assets`, so `{bundled}` (see [Asset Roots & Path Resolution](#asset-roots-path-resolution)) resolves inside the sandbox.
- **Version metadata**: the build sandbox has no git metadata, so `scripts/prepare-flatpak-manifest.py` substitutes the release version and date into a generated copy of the manifest before the build.

`.github/workflows/flatpak.yml` builds the bundle on every push and pull request and publishes it as a release asset only for `v*` tags. See `packaging/README.md` for the full packaging reference.

---

---

## **16. Directory Structure**

### **Specification Cross-Check (Section 16)**

- This section is repository-layout guidance (non-normative to analogue waveform standards).
- The listed spec submodule locations correspond to the normative sources cited in Sections 2-13.

```
videosynth/
├── CMakeLists.txt
├── flake.nix / flake.lock / default.nix
├── mkdocs.yml
├── AGENTS.md / TESTING.md / README.md
├── include/videosynth/                  # Public headers of videosynth_core
│   └── efm/                             # Public headers of videosynth_efm
├── src/
│   ├── main.cpp                         # CLI entry point
│   ├── pipeline.cpp, generation_stage.cpp, noise_injection_stage.cpp,
│   │   dropout_injection_stage.cpp, output_stage.cpp, …   # Core stages
│   ├── efm/                             # videosynth_efm module (no core dependencies)
│   └── gui/                             # Qt 6 GUI (videosynth_gui_lib, videosynth-gui)
├── assets/                              # Application logo and icons
├── packaging/
│   ├── linux/                           # .desktop and AppStream metainfo
│   └── flatpak/                         # Flatpak manifest
├── docs/                                # MkDocs sources for the published site
│   ├── .nav.yml
│   ├── index.md
│   ├── assets/
│   ├── getting-started/
│   ├── user-manual/
│   ├── reference/
│   └── misc/
├── docs-tech/
│   ├── analogue-video-specifications/   (submodule)
│   ├── cvbs-file-format-specification/  (submodule)
│   ├── design/high-level-design.md
│   └── user/biphase-design.md
├── videosynth-assets/
│   └── assets/                          # Authoritative progressive source corpus
│       ├── exr/{720x576,720x486}/
│       └── mkv/{720x576,720x486}/
├── projects/                            # Hand-authored project fixtures (inputs only)
│   ├── general/                         # Feature fixtures — composite
│   ├── general-yc/                      # Feature fixtures — Y/C
│   ├── stacking/                        # Disc-simulation / stacking fixtures
│   ├── long-form/                       # Long-duration fixtures
│   ├── benchmark/                       # Benchmark projects (scripts/benchmark.sh)
│   └── variants.json                    # Rules for the build-time derived variants
├── scripts/
│   ├── generate_test_projects.py        # Derives the Y/C and clean variants
│   ├── run-projects.sh                  # Runs a fixture suite through the CLI
│   ├── benchmark.sh, output-hashes.sh   # Performance and output-hash baselines
│   ├── generate_fm_beat_reference.py    # One-off: FM-beat golden test vectors
│   └── …
└── tests/                               # Automated tests only — no YAML, no output
    ├── CMakeLists.txt                   # Owns every test target
    ├── support/                         # Shared helpers (fixture_paths.h, …)
    ├── unit/                            # Mocked and fast → ctest label "unit"
    ├── functional/                      # Filesystem/pipeline → label "functional"
    └── gui/
        ├── support/                     # Shared QCoreApplication entry point
        ├── unit/
        └── functional/
```

---

---

## **17. Future Requirements**

### **Specification Cross-Check (Section 17)**

- CEA-608 future feature reference is grounded in [ANSI/CTA-608-E S-2019](../analogue-video-specifications/docs/video_metadata/ANSI-CTA-608-E-S-2019/ANSI-CTA-608-E-S-2019.md).
- No additional current PAL/NTSC waveform constants are introduced in this section.

The following features are **reserved for future implementation**:

1. **CEA-608 Closed Captions**:
  - Support for embedding CEA-608 closed captions in the VBI (Line 21 for NTSC, Line 22 for PAL).
  - References:
    - [ANSI/CTA-608-E S-2019](../analogue-video-specifications/docs/video_metadata/ANSI-CTA-608-E-S-2019/ANSI-CTA-608-E-S-2019.md): Line 21 Data Services.
2. **VITC and custom per-line content**:
  - Runtime synthesis for the `vitc` injection type (parsed today, rejected by the validator) and for custom per-line content.

---

---

## **18. Appendix: References**

### **Specification Cross-Check (Section 18)**

- To support clause-level traceability used above, include amendment documents explicitly with base laserdisc standards.
- Include [IEC 60856 Amendment 2](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL-Amendment-2/IEC-60856-1986-Laservision-PAL-Amendment-2.md) and [IEC 60857 Amendment 2](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC-Amendment-2/IEC-60857-1986-Laservision-NTSC-Amendment-2.md) when citing CLV picture-number and line-allocation updates.

All specifications referenced in this document are available in the following repositories:

- **[CVBS File Format Specification](../cvbs-file-format-specification/docs/index.md)**
- **[Analogue Video Specifications](../analogue-video-specifications/docs/index.md)**
  - [ITU-R BT.470-6](../analogue-video-specifications/docs/video_formats/BT-470-6-1998/BT-470-6-1998.md): Conventional Television Systems.
  - [ITU-R BT.1700](../analogue-video-specifications/docs/video_formats/BT-1700-E/BT-1700-E.md): Composite Video Signal Characteristics.
  - [SMPTE 170M-2004](../analogue-video-specifications/docs/video_formats/SMPTE-170M-2004/SMPTE-170M-2004.md): Composite Analog Video Signal for NTSC.
  - [SMPTE 244M-2003](../analogue-video-specifications/docs/video_formats/SMPTE-244M-2003/SMPTE-244M-2003.md): Bit-Parallel Digital Interface for NTSC.
  - [EBU Tech. 3280-E](../analogue-video-specifications/docs/video_formats/EBU-Tech-3280-E/EBU-Tech-3280-E.md): 625-Line Digital PAL Interfaces.
  - [IEC 60856](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL/IEC-60856-1986-Laservision-PAL.md): Laservision PAL.
  - [IEC 60856 Amendment 1](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL-Amendment-1/IEC-60856-1986-Laservision-PAL-Amendment-1.md): Laservision PAL Amendment 1.
  - [IEC 60856 Amendment 2](../analogue-video-specifications/docs/laserdisc/IEC-60856-1986-Laservision-PAL-Amendment-2/IEC-60856-1986-Laservision-PAL-Amendment-2.md): Laservision PAL Amendment 2.
  - [IEC 60857](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC/IEC-60857-1986-Laservision-NTSC.md): Laservision NTSC.
  - [IEC 60857 Amendment 1](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC-Amendment-1/IEC-60857-1986-Laservision-NTSC-Amendment-1.md): Laservision NTSC Amendment 1.
  - [IEC 60857 Amendment 2](../analogue-video-specifications/docs/laserdisc/IEC-60857-1986-Laservision-NTSC-Amendment-2/IEC-60857-1986-Laservision-NTSC-Amendment-2.md): Laservision NTSC Amendment 2.
  - [IEC 60908-1999](../analogue-video-specifications/docs/efm/IEC-60908-1999/IEC-60908-1999.md): Compact disc digital audio system (CD-DA) — EFM code, CIRC, and subcode used by LaserDisc digital audio.
  - [ECMA-130](../analogue-video-specifications/docs/efm/ECMA-130/ECMA-130.md): Data interchange on read-only 120 mm optical discs — machine-readable cross-check of the CD layer (CIRC Annex C, EFM table Annex D, merging bits Annex E).
  - [SMPTE 272M-1994](../analogue-video-specifications/docs/video_formats/SMPTE-272M-1994/SMPTE-272M-1994.md): Audio frame sequences for embedded audio, including the 44.1 kHz / 29.97 Hz sequence.
  - [SMPTE 12M](../analogue-video-specifications/docs/video_metadata/IEC-60461-2010-Time-and-control-code/IEC-60461-2010-Time-and-control-code.md): Vertical Interval Timecode (VITC).
  - [Vertical Interval Test Signals - NTSC and PAL definitions](../analogue-video-specifications/docs/video_metadata/VITS/index.md): VITS waveforms.
