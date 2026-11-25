/*
 * File:        signal_timing_model.h
 * Module:      signal_timing_model
 * Purpose:     Computes per-line sync and active-picture timing primitives.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Simon Inns
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

#include "videosynth/model.h"
#include "videosynth/signal_shaping.h"
#include "videosynth/timing_constants.h"

namespace videosynth {

// Thread-safety: All functions and types in this module are thread-safe.
// They are stateless and only operate on their parameters or return new
// values. May be called concurrently from multiple threads.
enum class SyncPulseKind {
  kHorizontal,
  kEqualizing,
  kVerticalSync,
};

enum class LineContentKind {
  kVbiBlanking,
  kActivePicture,
};

struct LineTimingPrimitive {
  int line_number_1based = 0;
  int field_index_1based = 0;
  SyncPulseKind sync_pulse_kind = SyncPulseKind::kHorizontal;
  LineContentKind content_kind = LineContentKind::kActivePicture;
  bool has_two_half_line_pulses = false;
  bool burst_enabled = true;
  double burst_phase_rad = 0.0;
};

inline bool IsLineInRange(int line, int start, int end) {
  return line >= start && line <= end;
}

inline int Field1LineCount(Standard standard) {
  if (Is625LineStandard(standard)) {
    // ITU-R BT.1700 Annex 1 Part B Table 1 item 1: defines 625 lines/frame.
    // With 2:1 interlace this model treats lines 1-312 as field 1.
    return 312;
  }
  if (standard == Standard::kNtsc || standard == Standard::kPalM) {
    // SMPTE 170M-2004 Section 11.3: defines 525 lines/frame.
    // PAL-M uses the same System M line structure as M/NTSC.
    // With 2:1 interlace this model treats lines 1-262 as field 1.
    return 262;
  }
  throw std::invalid_argument(
      "Field line count requested for unknown standard");
}

inline int GetFieldIndex(Standard standard, int line_1based) {
  return (line_1based <= Field1LineCount(standard)) ? 1 : 2;
}

inline SyncPulseKind GetSyncPulseKind(Standard standard, int line_1based) {
  if (Is625LineStandard(standard)) {
    // ITU-R BT.1700 Annex 1 Part B Figures 3-5 and Table 2 items l/m/n: the
    // pre-equalizing, field-sync, and post-equalizing sequences are 2.5H each,
    // so field 1's post-equalizing sequence ends before line 6 and line 6 is a
    // normal burst-carrying line (required for the Figure 8 burst-blanking
    // identification). Line-granular framing yields the regions below; mixed
    // half-line combinations are applied by the generation pulse schedule.
    // Line 623 starts with a normal line-sync pulse: its picture-carrying
    // first half ends before the mid-line start of the pre-equalizing
    // sequence, which the pulse schedule adds.
    if (IsLineInRange(line_1based, 4, 5) ||
        IsLineInRange(line_1based, 311, 313) ||
        IsLineInRange(line_1based, 316, 318) ||
        IsLineInRange(line_1based, 624, 625)) {
      return SyncPulseKind::kEqualizing;
    }
    if (IsLineInRange(line_1based, 1, 3) ||
        IsLineInRange(line_1based, 314, 315)) {
      return SyncPulseKind::kVerticalSync;
    }
    return SyncPulseKind::kHorizontal;
  }

  if (standard == Standard::kNtsc || standard == Standard::kPalM) {
    // SMPTE 170M-2004 Section 13.3/Table 3: defines a 9-line vertical sync
    // block per field. PAL-M uses System M sync structure identical to M/NTSC.
    if (IsLineInRange(line_1based, 1, 3) || IsLineInRange(line_1based, 7, 9) ||
        IsLineInRange(line_1based, 264, 266) ||
        IsLineInRange(line_1based, 270, 272)) {
      return SyncPulseKind::kEqualizing;
    }
    if (IsLineInRange(line_1based, 4, 6) ||
        IsLineInRange(line_1based, 267, 269)) {
      return SyncPulseKind::kVerticalSync;
    }
    return SyncPulseKind::kHorizontal;
  }

  throw std::invalid_argument("Sync pulse kind requested for unknown standard");
}

inline LineContentKind GetLineContentKind(Standard standard, int line_1based) {
  if (Is625LineStandard(standard)) {
    // ITU-R BT.1700 Annex 1 Part B Table 1 item 1a and Table 2 item j: 576
    // active lines with a 25H + a field-blanking interval place active
    // picture on lines 23-310 and 336-623 (line 623 on its first half only;
    // see GetActiveRasterGeometry).
    if (IsLineInRange(line_1based, 16, 22) ||
        IsLineInRange(line_1based, 319, 335)) {
      return LineContentKind::kVbiBlanking;
    }
    return LineContentKind::kActivePicture;
  }

  if (standard == Standard::kNtsc || standard == Standard::kPalM) {
    // SMPTE 170M-2004 Section 13.3/Table 3: defines a 20-line + 1.5 us
    // vertical blanking interval. PAL-M uses System M blanking structure.
    if (IsLineInRange(line_1based, 10, 21) ||
        IsLineInRange(line_1based, 263, 283)) {
      return LineContentKind::kVbiBlanking;
    }
    return LineContentKind::kActivePicture;
  }

  throw std::invalid_argument(
      "Line content kind requested for unknown standard");
}

inline bool HasTwoHalfLinePulses(SyncPulseKind kind) {
  return kind == SyncPulseKind::kEqualizing ||
         kind == SyncPulseKind::kVerticalSync;
}

// Position of 0H (the half-amplitude point of the falling line-sync edge), in
// samples, relative to the first sample of the line it starts, before any PAL
// lattice delay. The first stored sample of a line is the first sampling
// instant after its 0H (CVBS File Format Specification, Stored Frame and Line
// Origin); where 0H falls inside that sample period is set by the standard's
// 0 degree Sc/H sampling phase:
// - PAL and SECAM: EBU Tech. 3280-E Section 1.2 puts 0H midway between two
//   samples, so -0.5. PAL-M has no 4fsc interface standard of its own and
//   follows the PAL convention.
// - NTSC: SMPTE 244M-2003 Section 3 samples along the I and Q axes with 0H on
//   a zero crossing of the burst-locked sine wave (0 degree SC/H). The first
//   sample after 0H is the -Q sample, 57 degrees of subcarrier later (Table 5
//   burst codes are 112 sin 33 and 112 cos 33 about blanking), so 0H is 57/90
//   sample before it.
constexpr double ZeroHOffsetSamples(Standard standard) {
  return standard == Standard::kNtsc ? -57.0 / 90.0 : -0.5;
}

inline double BurstPhaseRad(Standard standard, int line_1based) {
  constexpr double kPi = 3.14159265358979323846;

  if (standard == Standard::kNtsc) {
    // With absolute-time subcarrier synthesis in generation_stage, the
    // line-to-line π-radian progression arises naturally from 910 samples/line
    // at 4fsc. Keep a constant burst reference phase here so no artificial
    // per-line phase discontinuity is injected at line boundaries.
    constexpr double kNtscReferencePhase = kPi / 4.0;
    (void)line_1based;
    return kNtscReferencePhase;
  }

  if (standard == Standard::kPalM) {
    // ITU-R BT.470-6 Table 2 item 2.16: M/PAL burst phase alternates
    // ±135° relative to EU axis, line-to-line, same pattern as 625-line PAL.
    // The PAL-M colour sequence (Sequences I-IV) is managed in generation_stage
    // via PalBurstSequenceIndex; this baseline alternates ±135° per line.
    return ((line_1based % 2) == 1) ? (3.0 * kPi / 4.0) : (-3.0 * kPi / 4.0);
  }

  // ITU-R BT.1700 Annex 1 Part B Table 1 item 10f and Figure 8: PAL burst phase
  // alternates +135/-135 degrees line-to-line.
  return ((line_1based % 2) == 1) ? (3.0 * kPi / 4.0) : (-3.0 * kPi / 4.0);
}

inline bool BurstEnabledForLine(Standard standard, SyncPulseKind kind) {
  // ITU-R BT.1700 Annex 1 Part C Table 4 item 13: SECAM has no colour burst;
  // the SECAM chroma encoder emits the back-porch line identification instead.
  if (standard == Standard::kSecam) {
    return false;
  }
  // Baseline model: burst on normal horizontal lines only.
  return kind == SyncPulseKind::kHorizontal;
}

// Burst envelope rise time, 10%-90%.
inline double BurstEnvelopeRiseTimeSeconds(Standard standard) {
  if (standard == Standard::kNtsc || standard == Standard::kPalM) {
    // SMPTE 170M-2004 Table 2: burst envelope rise 300 ns (+200/-100) 10%-90%
    // for System M. PAL-M uses the same M-system burst envelope shape.
    return 300.0e-9;
  }
  // ITU-R BT.1700 Annex 1 Part B Table 2 items g/h: define PAL burst placement
  // and duration, and item e defines line-blanking edge rise of 300 ns ±
  // 100 ns. This model uses the same time constant to apply a finite PAL burst
  // gate envelope.
  return 300.0e-9;
}

// Interval from 0H to the half-amplitude point of the burst's leading edge.
inline double BurstHalfAmplitudeStartSeconds(Standard standard) {
  // ITU-R BT.470-6 Table 2 item 2.14g: start of sub-carrier burst after O_H.
  // M/NTSC: 5.3 µs nominal (4.71 to 5.71); M/PAL: 5.8 ± 0.1 µs;
  // B,G,H,I/PAL: 5.6 ± 0.1 µs.
  if (standard == Standard::kNtsc) {
    return 5.3e-6;
  }
  if (standard == Standard::kPalM) {
    return 5.8e-6;
  }
  return 5.6e-6;
}

// Burst duration between the half-amplitude points of its envelope, in
// sub-carrier cycles.
inline int BurstDurationCycles(Standard standard) {
  // ITU-R BT.470-6 Table 2 item 2.14h: M/NTSC and M/PAL 9 ± 1 cycles,
  // B,G,H,I/PAL 10 ± 1 cycles. IEC 60857 §9.1.2 likewise requires 9 ± 1
  // cycles for NTSC (EIA Television Systems Bulletin No. 4).
  if (standard == Standard::kNtsc || standard == Standard::kPalM) {
    return 9;
  }
  return 10;
}

// Number of samples the burst gate envelope takes to rise from zero to full
// amplitude (and to fall back).
inline int BurstRampSamples(Standard standard, double sample_rate_hz) {
  return RiseTimeToRampSamples(BurstEnvelopeRiseTimeSeconds(standard),
                               sample_rate_hz);
}

// Burst gate start and end, in samples after the first sample of the line.
// ShapedGateEnvelope places both envelope ramps inside the gate, reaching half
// amplitude (ramp - 1) / 2 samples after the gate opens and (ramp + 1) / 2
// samples before it closes, so the gate is widened by half a ramp on each side
// of the half-amplitude points that ITU-R BT.470-6 Table 2 items 2.14g/h
// specify. Like every other feature timed from 0H, the half-amplitude start
// is drawn at a whole sample and so lies -ZeroHOffsetSamples after its
// nominal time.
inline int BurstStartSamples(Standard standard, double sample_rate_hz) {
  const double half_amplitude_start =
      sample_rate_hz * BurstHalfAmplitudeStartSeconds(standard);
  const double half_ramp =
      0.5 * static_cast<double>(BurstRampSamples(standard, sample_rate_hz) - 1);
  return std::max(
      0, static_cast<int>(std::lround(half_amplitude_start - half_ramp)));
}

inline int BurstEndSamples(Standard standard, double sample_rate_hz) {
  // The 4fsc storage rate is four samples per sub-carrier cycle (CVBS File
  // Format Specification, Sampling rate), so fsc = sample_rate_4fsc_hz / 4.
  constexpr double kSamplesPerSubcarrierCycle4fsc = 4.0;
  const double subcarrier_hz =
      GetTimingConstants(standard).sample_rate_4fsc_hz /
      kSamplesPerSubcarrierCycle4fsc;
  const double duration_samples =
      static_cast<double>(BurstDurationCycles(standard)) * sample_rate_hz /
      subcarrier_hz;
  return BurstStartSamples(standard, sample_rate_hz) +
         static_cast<int>(std::lround(duration_samples)) +
         BurstRampSamples(standard, sample_rate_hz);
}

inline LineTimingPrimitive BuildLineTimingPrimitive(Standard standard,
                                                    int line_1based) {
  const SyncPulseKind sync_kind = GetSyncPulseKind(standard, line_1based);
  return LineTimingPrimitive{
      .line_number_1based = line_1based,
      .field_index_1based = GetFieldIndex(standard, line_1based),
      .sync_pulse_kind = sync_kind,
      .content_kind = GetLineContentKind(standard, line_1based),
      .has_two_half_line_pulses = HasTwoHalfLinePulses(sync_kind),
      .burst_enabled = BurstEnabledForLine(standard, sync_kind),
      .burst_phase_rad = BurstPhaseRad(standard, line_1based),
  };
}

inline std::vector<LineTimingPrimitive> BuildFrameTimingPrimitives(
    Standard standard) {
  const TimingConstants timing = GetTimingConstants(standard);

  std::vector<LineTimingPrimitive> lines;
  lines.reserve(static_cast<std::size_t>(timing.lines_per_frame));
  for (int line = 1; line <= timing.lines_per_frame; ++line) {
    lines.push_back(BuildLineTimingPrimitive(standard, line));
  }
  return lines;
}

}  // namespace videosynth
