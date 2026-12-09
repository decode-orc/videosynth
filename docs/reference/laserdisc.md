# `laserdisc`

Everything about a project that is specific to LaserDisc (LaserVision): the disc format, the LaserVision signal options, the EFM channel (digital audio or data) and the LaserVision replay channel. Optional — a project that is not a disc has no `laserdisc:` block, and none of these settings appear anywhere else in the file.

```yaml
laserdisc:
  disc_type: CAV
  pilot_burst: true
  efm_audio:
    pair: 0
  channel:
    fm_beat:
      level_db: -24.0
    group_delay:
      preset: iec60856_nominal
```

Each section that belongs to the disc says where it sits on it, and which biphase codes it carries, in its own [section `laserdisc` block](section-laserdisc.md).

## Keys

| Key | Type | Required | Values | Default |
|-----|------|----------|--------|---------|
| `disc_type` | string | No | `CAV`, `CLV` | absent (no disc addressing) |
| `pilot_burst` | bool | No | `true`, `false` | `false` |
| `vbi_burst` | bool | No | `true`, `false` | `false` |
| `efm_audio` | map | No | See [`efm_audio`](#efm_audio) | absent |
| `efm_data` | map | No | See [`efm_data`](#efm_data) | absent |
| `channel` | map | No | See [LaserVision channel](laserdisc-channel.md) | absent |

The block must set at least one key. An empty `laserdisc:` block, or any other key, is a parse error.

**SECAM** projects cannot have the block: there is no SECAM LaserVision format (IEC 60856 defines PAL discs only).

## `disc_type`

The disc format for the whole project. A disc is entirely one or the other, which is why it is project-wide and is not repeated on each section.

| Value | Addressing |
|-------|------------|
| `CAV` | Picture number — one frame per track |
| `CLV` | Programme time code plus CLV picture number |

It determines which `code_type` values the validator accepts, and setting it turns on the disc VITS rules (reserved address-code lines, and VIRS on NTSC/PAL-M — see [`line_injections`](line-injections.md)) whether or not any section carries codes. It is required as soon as any section carries biphase [codes](section-laserdisc.md#codes). A project with no biphase codes — an EFM-only disc, or a pilot-burst test — can leave it out.

## `pilot_burst`

Superimposes a 3.75 MHz (240 × f_H) burst at ±300 mV on every sync pulse in the luma channel — IEC 60856 §9.1.2. Each burst starts p = 0.5 µs after the sync falling-edge mid-point and lasts q = 13.5 periods on line and field-sync pulses or r = 6 periods on equalizing pulses (Figure 6), so it ends 4.1 µs (t₁) or 2.1 µs (t_e) after the leading edge (Figure 6a). The rest of a broad field-sync pulse stays at sync tip.

**PAL only.** Enabling it on an NTSC or PAL-M project is a validation error.

**Warning**: with `CVBS_U10_4FSC`, `CVBS_U16_4FSC` or `CVBS_TPG21_4FSC` the burst trough is clipped at −300 mV, where the waveform reaches −600 mV. Use `CVBS_S16_4FSC` or a raw preset.

## `vbi_burst`

Keeps the colour burst on every line of the vertical interval, including the equalising and broad field-sync lines (lines 1–9 and 264–272) where standard NTSC suppresses it — IEC 60857 §9.1.2 and Figure 6a. Each burst is the normal NTSC burst: same gate position after 0H, amplitude and continuous subcarrier phase. On the broad field-sync lines the gate falls inside the broad pulse, so the burst is centred on sync tip.

**NTSC only.** Enabling it on a PAL or PAL-M project is a validation error.

**Warning**: with `CVBS_U10_4FSC`, `CVBS_U16_4FSC` or `CVBS_TPG21_4FSC` the colour burst on the broad field-sync pulses is clipped at sync tip (−40 IRE), where the waveform reaches −60 IRE. Use `CVBS_S16_4FSC` or a raw preset.

## `efm_audio`

Its presence enables LaserDisc EFM digital audio output for one channel pair. Omit the key to disable.

PAL uses the 625-line definition of IEC 60856 Amd 2 clause 13. NTSC and PAL-M use the 525-line definition of IEC 60857 Amd 2 clause 13: no LaserVision standard names PAL-M, and a PAL-M disc is a 525-line disc at the NTSC frame rate, so it takes the NTSC sample sequence and identifies as a 525-line disc in its table of contents.

| Key | Type | Required | Range | Default |
|-----|------|----------|-------|---------|
| `pair` | int | Yes | 0–7 | — |
| `sound` | string | No | `stereo`, `bilingual` | `stereo` |

`sound` sets the video system identification code that the lead-in table of contents carries in the P FRAME field of its A0 entry: 22 (stereo) or 23 (bilingual) on PAL — IEC 60856 Amd 2 §13.5.2 — and 12 or 13 on NTSC and PAL-M — IEC 60857 Amd 2 §13.6.2. It changes only that code; the encoded audio is the same channel pair either way.

```yaml
laserdisc:
  efm_audio:
    pair: 0
    sound: bilingual
```

Constraints:

| Rule | Severity |
|------|----------|
| `pair` in 0–7 | Error |
| At most 79 `programme_area` sections (one EFM track each) | Error |
| No section declares `pair` — nothing to encode, no `.efm` written | Warning |
| A `programme_area` section under 4 s (6 s for the first) | Warning |
| No `lead_in` section, so no table of contents | Warning |
| PAL: a section's `programme_status` code is not audio/video mode 2 (also with `efm_data`) | Warning |

With EFM on a PAL disc the analogue audio subcarriers are not recorded, and the programme status code says so with audio/video mode 2 (X4 = `0010`) — IEC 60856 Amd 2 §13.4 and Appendix C. The code is a value the project supplies, so videosynth warns rather than changing it:

```text
laserdisc: section 'Programme' programme_status '8DC000' has audio/video mode 0;
a PAL disc with EFM does not record the analogue audio subcarriers, so its status
code is mode 2 (IEC 60856 Amendment 2 §13.4, Appendix C).
```

The disc areas come from each section's [`laserdisc.area`](section-laserdisc.md#area): a lead-in carries the table of contents, each programme-area section is one EFM track and the lead-out carries lead-out subcode. The pair's tone parameters are declared only in the per-section [`audio:`](section-audio.md) blocks; its 48 kHz WAV track is written as normal and is unaffected. The `.efm` and `.efm.meta` files are written beside the video output — see [output](output.md#video_path) and [Audio](../user-manual/audio.md#laserdisc-efm-digital-audio).

## `efm_data`

Its presence encodes a sector image into the EFM channel, as an Acorn Interactive Video (AIV) or LV-ROM disc carries computer data in place of digital audio. The image is the user data of consecutive sectors, 2 048 bytes each: the same `.dat` that decode-orc's EFM sink writes in `data` mode. Each sector becomes an ECMA-130 Mode 1 sector (sync, BCD header, EDC, RSPC P and Q parity, Annex B scrambling), one per subcode section, 75 a second. Only the sections that declare [`laserdisc.efm_data`](section-laserdisc.md#efm_data) carry the EFM signal.

```yaml
laserdisc:
  disc_type: CAV
  efm_data:
    image: "{project}/community_north.dat"
```

| Key | Type | Required | Range | Default |
|-----|------|----------|-------|---------|
| `image` | path | Yes | A file of whole 2 048-byte sectors | — |
| `first_address` | int | No | 0–449 999 | `0` |
| `picture_offset_sectors` | int | No | 0–449 999 | `150` |
| `q_control` | string | No | `data`, `data_copy_permitted`, `audio` | `data` |
| `q_mode` | int | No | `4`, `1` | `4` |

- **`image`** — the sector image. Asset roots such as `{project}` apply.
- **`first_address`** — the Sector Address (ECMA-130 §14.2) of the image's first sector. Sector *n* of the image carries address `first_address + n`, and decode-orc's sink writes each sector at the offset its address gives.
- **`picture_offset_sectors`** — header time minus picture time, in sectors. AIV players find data by picture number and EFM time together, so a sector's position against the pictures is part of the format. The default 150 (2 s) is the AIV rule: picture *p* carries addresses 3*p* + 150 to 3*p* + 152 on PAL (NTSC and PAL-M: from ⌊*p* × 75 / 29.97⌋ + 150).
- **`q_control`** — the Q-channel CONTROL nibble: `data` is 0100 (data track, copy prohibited), `data_copy_permitted` is 0110, and `audio` is 0000 (two audio channels without pre-emphasis, copy prohibited; IEC 60908 §17.5). Some pressings of the BBC Domesday National A side record 0000 on their data track, others 0100.
- **`q_mode`** — the Q-channel ADR. `4` is the LaserDisc mode of IEC 60856/60857 Amd 2 §13.5.1.1 / §13.6.1.1. Set `1` (the compact-disc mode of IEC 60908 §17.5) to match AIV discs such as the BBC Domesday discs, which were mastered before that amendment and record ADR 1. Only the ADR nibble changes.

**Placement.** The rule is anchored on the first output frame that carries a CAV picture number (a section's `picture_number` code), or, when no frame does, on the first `programme_area` frame, taken as picture 1. From there header addresses follow the subcode timeline continuously, so address minus Q time stays constant, which a decoder's sector placement relies on. A picture number that breaks the continuous count from the anchor is reported, and its sectors keep following the timeline. A sector's 98 F1 frames enter the CIRC encoder at the start of its subcode section, with the CIRC delay (108 F1 frames, about ⅓ of a PAL frame) not pre-compensated, as for audio.

**What each subcode section carries**, in a section that carries EFM:

| Header address | Content |
|----------------|---------|
| Inside the image | The image sector |
| Below 0 (the EFM lead-in) | A Mode 1 lead-in sector: zero user data, header MIN + A0, time since the start of the stream (ECMA-130 §14.2) |
| From 0 on, before or after the image (also in a `lead_in` section) | A Mode 0 sector (ECMA-130 §14.1) with its address |

Frames of sections that do not declare `efm_data` carry **no EFM signal**, and the channel stream restarts after them. Q time keeps counting across the gap. On the channel-bit clock (588 channel bits per F1 frame, each output frame spanning the F1 frames of its 44.1 kHz samples):

- **Before the gap**, the signal stops at the first channel bit of the first gap frame's span, a channel-frame boundary. The run in progress is closed there, as the next frame sync would have closed it, so it is an ordinary T3–T11 run.
- **That run's t-value** is the only t-value in the `efm_frame` row of the first gap frame. The gap's other rows have no t-values.
- **After the gap**, the stream restarts at the first channel bit of the next carrying frame's span with a new frame sync. That sync's first one bit opens the first run, so the first two t-values are the sync's two T11 runs.

A consumer places each stretch of the stream from its first frame's span start rather than by summing t-values across a gap. The [design document](https://github.com/decode-orc/videosynth/blob/main/docs-tech/design/high-level-design.md){target="_blank"} (`.efm` timing contract) gives the exact span formula, and the `pal_efm_data` example project has a gap.

The stream ends in the same way at the end of the last output frame's span: the run in progress is closed there, and the CIRC pipeline is not drained past it.

A sector whose CIRC decode window runs into a frame without EFM, or into the end of the stream (the last sector or so of each run), cannot be decoded, and the run reports it.

The subcode is one data track over the whole programme area, with the 2 s pause before track 1. The lead-in carries the table of contents, and the lead-out carries lead-out subcode, as for audio.

**Programme area start.** The EFM programme area starts at header address 0, not at the first `programme_area` frame, so the Q absolute time equals the header address throughout, as on the AIV discs. The track 1 pause (index 00) covers addresses 0 to 149, and index 01 starts at 00:02:00. With the default offset on PAL, address 0 falls 153 sectors (51 frames) before picture 1, inside the video lead-in. The `lead_in` frames before address 0 carry the table of contents; those from address 0 on carry programme-area Q and their image sectors. The EFM lead-in must hold at least one table-of-contents cycle (12 subcode sections, 4 PAL frames), so on PAL with the default offset the `lead_in` section needs at least 55 frames. Without a `lead_in` section the programme area starts with the first frame, as for audio.

Constraints:

| Rule | Severity |
|------|----------|
| Together with `efm_audio` (a disc has one EFM channel) | Error |
| Video standard not PAL, NTSC or PAL-M | Error |
| `image` empty, `first_address` or `picture_offset_sectors` out of range, `q_mode` not 1 or 4 | Error |
| A PAL section declares both `efm_data` and an audio channel pair | Error |
| The image is not a whole, non-zero number of 2 048-byte sectors | Error (at generation) |
| Address 0 falls less than 12 subcode sections after the start of the `lead_in` section | Error (at generation), with the frames it needs |
| No section declares `efm_data` | Warning |
| Image sectors fall on frames without EFM, or beyond the stream | Warning (at generation), with the count and first address |
| A left-out image sector is not blank (every byte the same value) | Warning (at generation) |
| Placed sectors cut by a frame without EFM | Warning (at generation) |
| A picture number breaks the count from the anchor | Warning (at generation) |

The `.efm` and `.efm.meta` files are written beside the video output, as for `efm_audio`. See [EFM data](../user-manual/laserdisc.md#efm-data).

## `channel`

The LaserVision pressing and replay channel: the FM-beat herringbone recorded on the master, the group-delay pre-distortion of IEC 60856, the replay amplitude response (fixed, or varying with disc position) and the misregistration of field 2 against field 1. See [LaserVision channel](laserdisc-channel.md).

## Rules

- An empty block, an unknown key, a non-scalar `disc_type`, a non-boolean `pilot_burst` or `vbi_burst`, an `efm_audio` block without `pair` or with an unknown key, a non-integer `efm_audio.pair`, an `efm_audio.sound` other than `stereo` or `bilingual`, an `efm_data` block without `image`, an unknown `efm_data` key, a non-integer `efm_data` number or a `q_control` other than `data`, `data_copy_permitted` or `audio` is a parse error.
- `disc_type` other than `CAV` or `CLV` is a validation error, as is a section with biphase codes in a project without `disc_type`.
- A section with a `laserdisc` block in a project without one is a validation error.
- The whole block on a SECAM project is a validation error.

## LaserDisc keys in other blocks

The LaserDisc settings are accepted only in the `laserdisc` blocks. Each of these keys is a parse error in the other blocks, and the error names the key to use instead:

| Rejected key | Use instead |
|--------------|-------------|
| `cvbs_presets.pal_laserdisc_pilot_burst` | `laserdisc.pilot_burst` |
| `cvbs_presets.ntsc_laserdisc_vbi_burst` | `laserdisc.vbi_burst` |
| `output.efm_audio` | `laserdisc.efm_audio` |
| `line_injections.disc_type` | `laserdisc.disc_type` |
| `channel.fm_beat` | `laserdisc.channel.fm_beat` |
| `sections[].section_type` | `sections[].laserdisc.area` |
| `sections[].line_injections` entry with `type: laserdisc` | `sections[].laserdisc.codes` |

```text
cvbs_presets.pal_laserdisc_pilot_burst has moved to laserdisc.pilot_burst.
```

`scripts/migrate_laserdisc_keys.py` rewrites project files that use these keys in place, keeping their comments and layout:

```bash
python3 scripts/migrate_laserdisc_keys.py --check projects/*.yaml   # list what would change
python3 scripts/migrate_laserdisc_keys.py projects/*.yaml           # rewrite
```

It expects block-style YAML as the emitter writes it, and leaves alone (with a message) any file whose layout it does not recognise. Comments that mention the rejected keys are not rewritten.
