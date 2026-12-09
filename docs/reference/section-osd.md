# `sections[].osd`

On-screen display overlays burnt into the picture. Optional.

```yaml
    osd:
      overlays:
        - text: "PN:{picture_number} HEX:{biphase_hex}"
          x: 8
          y: 32
          scale: 1
          fg_luma: white
          bg_luma: black
```

## Keys

| Key | Type | Required | Description |
|-----|------|----------|-------------|
| `overlays` | list | No | One entry per text overlay. An `osd:` block without it draws nothing |

No other key is accepted. A section may carry any number of overlays.

## `overlays[]`

| Key | Type | Required | Range / Values | Default |
|-----|------|----------|----------------|---------|
| `text` | string | No | Literal text, optionally with tokens | empty (draws nothing) |
| `x` | int | No | 4fsc samples from the start of the active window | `0` |
| `y` | int | No | Lines from the first active line of each field | `0` |
| `scale` | int | No | 1–4 | `1` |
| `fg_luma` | string | No | `white`, `light_grey`, `dark_grey`, `black` | `white` |
| `bg_luma` | string | No | `transparent`, `white`, `light_grey`, `dark_grey`, `black` | `transparent` |

No other key is accepted.

## Luma levels

| Value | Level |
|-------|-------|
| `white` | 1.0 |
| `light_grey` | 0.75 |
| `dark_grey` | 0.25 |
| `black` | 0.0 |
| `transparent` | Background only — writes nothing, leaving the picture visible |

Each written pixel takes the luma level, and its chroma is set to neutral (zero; on SECAM, the undeviated subcarrier), so overlays are monochrome and the picture's colour does not show through them. `transparent` background pixels are not written, so the picture there keeps its luma and chroma. `white` on `black` is the most legible combination over arbitrary picture content.

Text edges are band-limited to the video band (6 MHz on 625-line standards, 4.2 MHz on 525-line), so a written edge rings slightly around the luma level rather than switching hard. OSD is drawn into the signal only: it is not part of the [picture truth](output.md#truth), and a project with `output.truth: true` and overlays gets a warning.

## Tokens

| Token | Resolves to | When unavailable |
|-------|-------------|------------------|
| `{picture_number}` | CAV picture number of the picture this field shows, 5 digits zero-padded (the fields of a `"2:3"` frame can differ) | `00000` |
| `{biphase_hex}` | 6-digit uppercase hex biphase code words, space separated | `000000` |
| `{phase_id}` | Colour-frame sequence index (0–3 PAL and PAL-M, 0–1 NTSC and SECAM) | — |
| `{section_name}` | The section's `name:` verbatim | — |
| `{timecode}` | CLV programme timecode `HH:MM:SS:FF` | `00:00:00:00` |
| `{frame_number}` | 1-based position in the whole output, 5 digits zero-padded | — |
| `{film_frame}` | 0-based source frame shown in the field being drawn | — |
| `{cadence}` | 2:3 pulldown letter and field within it for the field being drawn, e.g. `B2` | `-` (video cadence) |

`{picture_number}` and `{timecode}` render unavailable values at the **same width** as a real value, so their layout never shifts between frames. Other tokens can change width: `{biphase_hex}` can hold several words, `{cadence}` is a single `-` under a video cadence, `{frame_number}` grows past five digits after frame 99999, and `{film_frame}` is not padded.

An unknown token name is a validation error rather than being rendered literally:

```text
OSD validation error in section 'Programme': overlay text contains unknown
token '{pn}'. Supported tokens: {picture_number}, {biphase_hex}, {phase_id},
{section_name}, {timecode}, {frame_number}, {film_frame}, {cadence}.
```

### Token sources

`{picture_number}` and `{biphase_hex}` come from the VBI codes actually written into this frame, captured after biphase injection. They follow whatever the disc is doing — restarting or jumping where a section re-anchors `start_value`, and reading zeros on a project with no laserdisc codes.

`{frame_number}` and `{timecode}` are **positional**: they count from the start of the generated output and are never re-anchored by a section. `{timecode}` runs continuously at the standard's CLV frame rate on any CLV disc, regardless of which codes a section injects.

`{film_frame}` and `{cadence}` are **per field**: each field of a frame resolves them separately, because a [`"2:3"` cadence](sections.md#cadence) can show a different film frame in each field. `{film_frame}` counts frames of the source file, so it includes `start_frame`. A field that repeats the previous field's film frame continues its letter, so the padding field after `C C` reads `C3`.

## Rendering

- Static 96-glyph 8×8 bitmap font covering printable ASCII 0x20–0x7F.
- Each glyph pixel becomes a block `scale` samples wide and `scale` field lines high.
- Rendered after active video and after VBI injection, so tokens report what the frame actually carries.
- Rendered once per field, at the same y-offset within each field's active picture, so text is stable rather than interlace-flickering.
- Pixels outside the active picture area are silently clipped.
