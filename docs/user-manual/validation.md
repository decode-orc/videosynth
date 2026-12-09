# Validation

Validation is what makes videosynth's strictness useful rather than annoying. A project either describes a signal the standards permit, or it is rejected with a message naming the rule it broke — no silently coerced values, no "close enough" behaviour.

## When it runs

| Where | When |
|-------|------|
| CLI | On every run, before generation; on demand with `--validate` |
| GUI | Continuously in the background, debounced; on demand via **Project → Validate** |

`--validate` parses, checks and probes the sources, then exits without writing anything. It is fast, and it is the right first move whenever you change a project.

## Errors and warnings

**Errors** block generation. They mean the project describes something the standards do not permit, or something the generator cannot do.

**Warnings** do not block generation. They mean the project is legal but probably not what you intended — a scratch longer than the section it lives in, an EFM pair no section declares, a `duration_repeat` on a fixed-length section.

In the GUI both appear in the **Issues** dock; double-clicking an issue selects the section it relates to, or opens **Edit Project…** for a project-level issue. The status bar summarises as *Project valid* or *n error(s), m warning(s)*.

## What gets checked

### Structure and schema

A value of the wrong type (a non-integer `start_frame`, OSD `x`/`y`/`scale` or dropout `scale`, a non-boolean flag) is a parse error rather than being replaced by the default, and an empty curve list (`[]`) is a parse error too.

Unknown keys are rejected outright, at every level, naming the offending key and the block it is in. A misspelled `duration_frame` fails the project rather than being silently ignored.

### Presets

- One video standard, one sample encoding, one signal state per project. An unrecognised `video_standard_preset` is an error.
- A project must contain at least one section.
- `sample_encoding_preset` must be one of the four 4fsc presets or `RAW_S16_28M` / `RAW_S16_40M`.
- `signal_state_preset` must be `STANDARD_STABLE_LOCKED`, or `STANDARD_STABLE_UNLOCKED` for `SECAM`.
- `SECAM` projects cannot have a project or section `laserdisc:` block or use laserdisc VITS placement; with VITS a warning notes that VITS chroma stays PAL-modulated. `secam_field_identification: false` on another standard is a warning.
- `ntsc_black_setup_ire` is NTSC/PAL-M only and must be exactly `7.5` or `0.0`.
- `output.video_path` is required; with `signal_type: yc` it must end in `.cvbsy`. A malformed root token (no closing `}`) or an unknown root name in it is an error. A `video_path` ending in `.meta` is an error, as it would be its own metadata sidecar.
- `output.signal_type` other than `composite` or `yc` is a validation error.
- Output resolution is fixed by the standard and must not appear in the project.

### Sources

- The file must exist after [asset root resolution](../reference/asset-roots.md) and be an EXR still (`.exr`) or a video (`.mkv`, `.mp4`).
- An EXR must match the still profile — single-frame scanline, `R/G/B` `FLOAT`, uncompressed, with standard-matching metadata.
- A video or audio file is probed with FFmpeg's `ffprobe`, so FFmpeg must be reachable; a missing `ffprobe` is reported as not found on `PATH`.
- A video must have a video stream, and its container must match its extension (Matroska for `.mkv`, MP4 for `.mp4`).
- Its raster must be exactly 720×576 (PAL/SECAM) or 720×486 (NTSC/PAL-M). No scaling path exists.
- Its frame rate must match the output standard — or be 24000/1001 in a section with a `"2:3"` [cadence](../reference/sections.md#cadence) — and be constant; an average rate more than 0.2 % from the base rate is rejected as variable.
- A video must not carry stream crop metadata.
- **Warning:** a video field-order tag opposite to the output's dominance (PAL/SECAM top field first, NTSC/PAL-M bottom field first).
- **Warning:** a video sample aspect ratio other than the standard's BT.601 ratio (128:117 or 108:119); the picture is used unscaled.
- **Info (log only):** the colour conversions a video will receive, such as `full range -> studio swing` or `BT.709 matrix -> BT.601`. See [Picture sources](sources.md#video-clip-mkv-or-mp4).

### Sections and disc structure

- Every section needs a valid `type` (`progressive`) and a `source`.
- `duration_frames` must be a positive integer or `"all"` (an omitted `duration_frames` means `"all"`).
- `start_frame` must be ≥ 0 and `end_frame` ≥ `start_frame`; both must lie inside the video source.
- `end_frame` must not be combined with an integer `duration_frames`.
- An EXR still takes neither `start_frame` nor `end_frame`, and needs an integer `duration_frames`.
- A `"2:3"` [cadence](../reference/sections.md#cadence) needs NTSC or PAL-M and a video source; `continuity: continue` needs the previous section to be `"2:3"` too. See [Film and pulldown](sources.md#film-and-pulldown).
- *Warning*: a cadence `phase` with `continuity: continue`, or a `phase` or `continuity` under `pattern: video` — both are ignored.
- The disc-structure rules (`laserdisc.area` ordering and minimum lengths) are listed under [LaserDisc](#laserdisc).

### Line injections

- `target_lines` must be within the standard's range (1–625 PAL, 1–525 NTSC/PAL-M).
- Injected lines must not overlap within a section, and VITS lines must not overlap within the project VITS set.
- When `laserdisc.disc_type` is set, no VITS may target a line in the reserved address ranges (PAL 6–18 and 319–331; NTSC/PAL-M 10–18 and 273–281).
- A section's `line_injections` list carries only `vitc`, which is not implemented and so is an error; it must not share a section with laserdisc `codes`. An entry with `type: laserdisc` is a parse error naming `laserdisc.codes`.
- VITS `target_lines` are constrained by the `placement` policy — see [VITS](vits.md).

### LaserDisc

These apply only to a project with a [`laserdisc:`](../reference/laserdisc.md) block.

- Each LaserDisc key outside the `laserdisc:` blocks (`cvbs_presets.pal_laserdisc_pilot_burst`, `output.efm_audio`, `line_injections.disc_type`, `channel.fm_beat`, `sections[].section_type` and the rest) is a parse error naming its place in them; see [LaserDisc keys in other blocks](../reference/laserdisc.md#laserdisc-keys-in-other-blocks).
- An empty `laserdisc:` block, or an unknown key in it, is a parse error; so is an empty section `laserdisc:` block.
- A section `laserdisc:` block needs the project-level block.
- `disc_type` must be `CAV` or `CLV`.
- `pilot_burst` is PAL only; `vbi_burst` is NTSC only. Either with an unsigned sample encoding (`CVBS_U10_4FSC`, `CVBS_U16_4FSC`, `CVBS_TPG21_4FSC`) is a warning, because the burst trough falls below the legal-code floor and is clipped.
- Once any section's `area` is `lead_in` or `lead_out`, the sequence must be `[lead_in] programme_area… [lead_out]` — at most one of each, in that order, with nothing outside them.
- *Warning*: on a CAV disc, a section carrying laserdisc codes that is a lead-in shorter than 938 frames or a lead-out shorter than 1250 frames.
- The EFM rules (`efm_audio.pair`, track count and lengths) are listed under [Audio and EFM](#audio-and-efm).

### Laserdisc codes

- The code type must be valid for the disc format, and for the section's disc area.
- A section declaring laserdisc codes needs `laserdisc.disc_type` and its own `laserdisc.area`. There is no `target_lines` key on codes.
- `picture_number` `start_value` must be 0–99,999 (PAL) or 0–79,999 (NTSC/PAL-M); `fm_picture_number` `start_value` 0–79,999.
- `fm_picture_number` `start_value` is allowed only in `programme_area` sections. The lead-in number is always 0 and the lead-out number is the last programme number (IEC 60857 §10.2.3).
- *Warning*: a CAV section whose picture numbers would pass that maximum, where the number holds at the maximum. The count follows the numbering from section to section and counts pictures, so a `"2:3"` section counts its film frames. It stops at the first section whose length depends on an unknown source length.
- Chapter numbers are 0–79.
- `users_code` must be exactly six hex digits (optional `0x`), with key nibble `8`, X₁ 0–7 and the D digit (bits 15–12) equal to `D`.
- `programme_status` must be exactly six hex digits (optional `0x`), with key nibble `8` and CX nibbles `DC` or `BA`. X₃–X₅ are written as given.
- NTSC and PAL-M discs (any project with `laserdisc.disc_type` set) must carry a `virs` VITS entry.
- *Warning*: a CAV chapter shorter than 30 frames. Chapters that include a `duration_frames: all` section, and CLV chapters, are not checked.

### LaserVision channel

- `fm_beat:` on any standard but 625-line PAL is an error, as is `group_delay.preset: iec60856_nominal`. `fm_beat.carrier_black_hz` in 6.9–7.3 MHz; `fm_beat.level_db` in −60.0 to 0.0.
- `group_delay.scale` in −2.0 to 2.0; `points_ns` delays in −1000 to 1000 ns.
- `response_db` frequencies from 0 MHz to Nyquist, strictly ascending; levels −60 to +20 dB. `response_db` and `response_by_picture` cannot both be set; `response_by_picture` needs at least two entries with ascending pictures.
- `field2_offset.x_samples` in −8.0 to 8.0; `field2_offset.y_lines` in −4.0 to 4.0.
- An empty `laserdisc.channel:` block, an unknown key, a `group_delay` with both or neither of `preset` and `points_ns`, or an `fm_beat:` block without `level_db` is a parse error. See [LaserVision channel](../reference/laserdisc-channel.md#rules).

### Channel

- `timing_offset_samples` in −8.0 to 8.0.
- `edge_smear.fraction` in 0.0–0.5; `edge_smear.tau_samples` above 0 and at most 100.
- Values that are not finite are errors.
- A non-numeric value, an unknown key, an empty `channel:` block or an `edge_smear:` block without both `fraction` and `tau_samples` is a parse error. `fm_beat` here is a parse error naming `laserdisc.channel.fm_beat`.

### Chroma error

- `gain` in 0.5–1.5; `phase_deg` in −180.0 to 180.0; `line_jitter.phase_deg` in 0.0–10.0; `line_jitter.gain` in 0.0–0.1. Values that are not finite are errors.
- `differential` curves: IRE −50 to 150, strictly ascending; gain 0.5–1.5; phase −30 to 30 degrees. `crosstalk.v_to_u` and `crosstalk.u_to_v` in −0.5 to 0.5.
- `chroma_error:` on a SECAM project is an error, as is `crosstalk.alternate_with_switch: true` on NTSC.
- A non-numeric value, a non-boolean `include_burst`, an unknown key, an empty `chroma_error:` block (one with only `include_burst` counts as empty), or an empty `line_jitter:`, `differential:` or `crosstalk:` block is a parse error.

### Line timing

- `line_ns`, `field_ns` and `slope_ns` in 0.0–50.0 ns; `line_correlation` in 0.0–0.99; the same for `shared`. Values that are not finite are errors.
- `shared:` without a `seed` is an error: the pressing layer must be identical in every capture.
- `include_burst: true` on a SECAM project is an error.
- A non-numeric value, a non-integer seed, a non-boolean `include_burst`, an unknown key, an empty `line_timing:` block (one with only `line_correlation`, `seed` or `include_burst` counts as empty), an empty `shared:` block, `line_correlation` without `line_ns`, `field_ns` or `slope_ns`, or a top-level `seed` with no capture figure is a parse error.

### Luma bandwidth

- `luma_bandwidth.transition_mhz` in 0.1–2.0; `luma_bandwidth.cutoff_mhz` from 0.5 MHz up to 2 f_sc less half the transition.
- `luma_bandwidth` without `cutoff_mhz`, a non-numeric value or an unknown key is a parse error.

### Picture response

- `picture_response.horizontal_db`: frequencies from 0 MHz to 2 f_sc, strictly ascending; levels −60 to +20 dB.
- `picture_response.vertical_db`: frequencies from 0 to 0.5 cycles per frame row, strictly ascending; levels −60 to +20 dB.
- A `picture_response` map with neither curve is an error.
- A preset name other than `domesday`, a curve that is not a list of `[x, dB]` numeric pairs, or an unknown key is a parse error.

### Picture mapping

- `horizontal_resample` other than `nearest` or `bandlimited` is a parse error.
- `horizontal_mapping` other than `active_window` or `bt601` is a parse error.
- `active_extent` other than `window` or `source` is a parse error. `active_extent: source` without `horizontal_mapping: bt601` is an error.
- `chroma_line_sign` on an NTSC or SECAM project is an error.
- Each `chroma_line_sign` region needs a positive `width` and `height` and must lie inside the 720×576 (PAL) or 720×486 (PAL-M) source raster, and must set `u` or `v` (or both) to `follow_switch`.
- A `chroma_line_sign` that is not a list, an entry without `region` or one of its four coordinates, a non-integer coordinate, a `u`/`v` value other than `normal` or `follow_switch`, or an unknown key is a parse error.

### Noise and dropouts

- `noise_db` in 20.0–61.0; `noise_spread_db` ≥ 0; `noise_db − noise_spread_db` ≥ 20.0.
- `noise_spread_db`, `spectrum` or `spread_spectrum` without `noise_db` is an error.
- `spectrum` and `spread_spectrum` tables (capture and `shared`): at least one point, frequencies strictly ascending in 0 to the 4fsc Nyquist frequency (for every encoding preset), `relative_db` in −60.0 to +40.0.
- `shared`: `noise_db` is required and in 20.0–61.0; `noise_seed` is required; `noise_spread_db` is an error.
- `shared.level_term`: `noise_db` and `level_db` are required; `noise_db` in 20.0–61.0; `level_db` has at least one point, levels strictly ascending in 0.0–800.0 mV, `relative_db` in −60.0 to +20.0; its `spectrum` follows the spectrum rules above.
- Dropout `scale` values in 0–20, with at least one of them 1–20; a `dropouts:` block that disables everything is an error — omit the block instead.
- A dropout type with `anchor: disc` needs a `seed`. An `anchor` other than `section` or `disc`, or a non-boolean `flagged`, is a parse error.
- *Warning*: spread noise with no VITS on the White SNR measurement line.
- *Warning*: `spread_spectrum` with `noise_spread_db` 0 (no level-dependent term to shape).
- *Warning*: `noise.shared` on a CAV section without a `picture_number` code (its disc position is inferred from the neighbouring numbered frames).
- *Warning*: scratch lifespan longer than the section.

### Audio and EFM

- Channel pair numbers 0–7, unique within a section; each pair carries one kind of content — tones, `file` or `video_audio` (mixing them is a parse error).
- Tone pairs: at least one of `left`/`right` present; a known `waveform`; frequencies within 0–22 000 Hz; amplitude 0.0–1.0; `ramp` and `frequency` not both given; a ramp needs `start`, `end` and a known `mode`, and its `period` must not exceed the section. These rules are skipped for file and soundtrack pairs.
- `file`: `path` set, ending in `.wav` or `.flac`; the file exists, can be read, and has one or two channels.
- `video_audio`: `stream` ≥ 0; the section source is a video, not an EXR still, and has an audio stream at that index.
- EFM requires PAL, NTSC or PAL-M (not SECAM), at most 79 programme-area sections.
- EFM data (`laserdisc.efm_data`): not together with `efm_audio`; `image` set; `first_address` and `picture_offset_sectors` in 0–449 999; `q_mode` 4 or 1; a section's `laserdisc.efm_data` needs the project-level block; a PAL section cannot declare both `efm_data` and an audio channel pair. The image must be a whole, non-zero number of 2 048-byte sectors, and sector address 0 (where the EFM programme area starts) must fall at least 12 subcode sections after the start of a `lead_in` section, both checked when generation starts.
- `output.truth` with OSD overlays in any section is a warning, as the truth does not carry the text. A non-boolean value is a parse error.
- `output.audio_container: rf64` on a project with no audio channel pair is a warning, as no audio file is written. A value other than `auto` or `rf64` is a parse error. At generation, `rf64` on audio that RIFF could describe logs a warning, as the files are for testing RF64 readers only.
- *Warnings*: a non-repeating audio file shorter than its section (the rest is silent); EFM pair not declared by any section; a programme track under 4 s (6 s for the first); no lead-in, so no table of contents; `laserdisc.efm_data` with no section declaring it; on PAL with `efm_audio` or `efm_data`, a `programme_status` code whose audio/video mode is not 2 (IEC 60856 Amd 2 §13.4). At generation, EFM data also warns about image sectors left out (on frames without EFM, or beyond the stream), left-out sectors that are not blank, sectors cut by a frame without EFM, and picture numbers that break the count from the anchor.
- *Log notes* (information, not warnings): an audio file or soundtrack that is resampled to 48 kHz, and a soundtrack with more than two channels that is downmixed to stereo.

Checks that read audio files or soundtrack streams run with the CLI, `--validate`, and generation in the GUI. The GUI's background validation, and **Project → Validate**, check only the structure, as they do for picture sources.

### On-screen display

- `scale` 1–4; `fg_luma` and `bg_luma` from their permitted sets.
- Every token in `text` must be one of the eight known tokens.

## Not yet implemented

Some of the intended design is described by the schema but has no runtime behaviour. Rather than generating a file that quietly lacks the content you asked for, videosynth rejects these outright:

| Feature | Status |
|---------|--------|
| `type: vitc` — vertical interval timecode | Error: *line injection type 'vitc' is not implemented in the current runtime* (without `target_lines` it fails earlier, on the missing lines) |
| `type: line_content` — custom per-line content | Error: *unsupported injection type 'line_content'* |

No section-level line injection type is therefore usable: laserdisc codes go in the section's [`laserdisc.codes`](../reference/section-laserdisc.md#codes) list, and VITS are project-level.

## Reading an error

Validation messages name the rule and the value that broke it:

```text
Laserdisc injection validation error: code_type 'picture_number' is not allowed in 'lead_in' sections.
Line injection validation error: VITS target line 17 conflicts with laserdisc reserved VBI ranges for NTSC.
laserdisc.codes[] contains unsupported field: 'target_lines'.
Laserdisc injection warning: CAV lead_out section has 500 frames; IEC 2 mm minimum at 1.6 um track pitch requires 1250.
```

The [troubleshooting page](../misc/troubleshooting.md) works through the common ones and what to do about each.
