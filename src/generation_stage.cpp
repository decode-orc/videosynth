/*
 * File:        generation_stage.cpp
 * Module:      generation_stage
 * Purpose:     Generates CVBS-domain Y and C sample buffers from frame-based
 * source data.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Simon Inns
 */

#include "videosynth/generation_stage.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "videosynth/active_sample_mapping.h"
#include "videosynth/biphase_injection_manager.h"
#include "videosynth/chroma_encoder.h"
#include "videosynth/clv_code_generator.h"
#include "videosynth/colour_sequence.h"
#include "videosynth/field_offset_filter.h"
#include "videosynth/film_cadence.h"
#include "videosynth/fixed_point.h"
#include "videosynth/frame_enrichment.h"
#include "videosynth/frame_line_layout.h"
#include "videosynth/horizontal_resampler.h"
#include "videosynth/lattice_line_shifter.h"
#include "videosynth/luma_bandwidth_filter.h"
#include "videosynth/osd_renderer.h"
#include "videosynth/osd_token_resolver.h"
#include "videosynth/picture_response_filter.h"
#include "videosynth/picture_truth.h"
#include "videosynth/progressive_frame_source.h"
#include "videosynth/secam_chroma_encoder.h"
#include "videosynth/signal_shaping.h"
#include "videosynth/signal_timing_model.h"
#include "videosynth/source_frame_range.h"
#include "videosynth/source_pixel_grid.h"
#include "videosynth/timing_constants.h"
#include "videosynth/video_band_limit.h"

namespace videosynth {

// Sampled-domain synthesis detail types. They live in a named namespace rather
// than the file's anonymous namespace so that GenerationStage::
// SynthesisResources — a member of an externally-linked class — can hold them.
namespace generation_detail {

// A sync pulse that starts at the line's 0H, or at its half-line point.
struct LinePulseSegment {
  bool mid_line = false;
  SyncPulseKind kind = SyncPulseKind::kHorizontal;
};

// No line of any supported standard carries more than two sync pulses: one at
// the line start and, on half-line lines, one at the half-line point.
constexpr int kMaxLinePulseSegments = 2;

// The sync pulses of one frame line. The schedule is a pure function of
// (standard, line), so a run resolves all of them once instead of building a
// fresh vector for every line of every frame.
struct LinePulsePlan {
  int segment_count = 0;
  std::array<LinePulseSegment, kMaxLinePulseSegments> segments{};
};

// One shaped sync pulse, rendered once per (standard, pulse kind, placement,
// levels) in the line's 0H-relative render. Its falling and rising edges cross
// half amplitude at fall_half_time and rise_half_time, in samples from the
// line's first sample; levels[i] is render sample first_sample + i. A
// line-start pulse holds only the samples from 0 on: the part of its edge
// before 0H is the shared sync lead-in (SynthesisResources::sync_lead_in),
// which the lattice line shifter adds into the previous line.
struct SyncPulseWaveform {
  double fall_half_time = 0.0;
  double rise_half_time = 0.0;
  int first_sample = 0;
  std::vector<SampleFixed> levels;
};

// Sync pulse tables indexed [placement][kind]; placement 0 is the line start
// and 1 the half-line point.
constexpr std::size_t kSyncPulsePlacements = 2;

// One rendered LaserDisc pilot burst, as fixed-point additions to the sync tip.
//
// 17,734,475 = 25 × 709,379, so the pilot advances a whole number of cycles per
// PAL frame and its waveform repeats on every frame; each burst is therefore
// rendered once per run from its offset within the frame.
struct PilotBurstSegment {
  int offset_in_line = 0;
  std::vector<SampleFixed> samples;
};

struct PilotBurstLine {
  int segment_count = 0;
  std::array<PilotBurstSegment, kMaxLinePulseSegments> segments;
};

// Count of SyncPulseKind enumerators, used to size the pulse waveform table.
constexpr int kSyncPulseKindCount = 3;

using SyncPulseTables =
    std::array<std::array<SyncPulseWaveform, kSyncPulseKindCount>,
               kSyncPulsePlacements>;

struct SampledSynthesisContext {
  Standard standard = Standard::kUnknown;
  double sample_rate_hz = 0.0;
  int frame_samples = 0;
  std::vector<int> line_sample_counts;
  std::vector<int> line_sample_offsets;
  int max_line_samples = 0;
  std::vector<LineTimingPrimitive> frame_lines;
  std::vector<LinePulsePlan> line_pulse_plans;
  // Nominal line period (frame samples / lines), which places the half-line
  // sync pulses, and each line's lattice delay (LatticeLineDelay).
  double line_period_samples = 0.0;
  std::vector<double> line_lattice_delays;
  int burst_start_samples = 0;
  int burst_end_samples = 0;
  int sync_rise_samples = 0;
  int burst_rise_samples = 0;
  ActiveRasterGeometry active;
};

// Maps each active-window sample position to its source pixel column.
//
// The mapping only depends on the active window width, the source's active
// raster and the section's horizontal mapping, so the whole line's worth of
// positions is resolved once per source geometry rather than once per sample
// of every active line. The active-window stretch keeps the exact integer
// arithmetic of MapActiveSampleToSourcePixel; the BT.601 grid holds the pixel
// whose span contains the sample (floor of its SourcePixelGrid coordinate).
//
// The mapping is monotonically non-decreasing, so samples whose pixel column
// falls outside the source raster, or (on the BT.601 grid) beyond the source's
// active width, form a suffix; in_range_sample_count records where that suffix
// starts and lets the sample loop drop its bounds check. The suffix stays at
// blanking.
//
// The BT.601 digital active line starts before the active window on every
// supported standard (9.78 us after 0H against 9.98 us for 625-line, 9.04 us
// against 10.5 us for 525-line), so no prefix of the window lies before the
// first source pixel; the clamp below only guards that invariant.
struct ActiveSampleColumnMap {
  int active_width = -1;
  int active_x = -1;
  int source_width = -1;
  HorizontalMapping mapping = HorizontalMapping::kActiveWindow;
  SourcePixelGrid grid;
  int in_range_sample_count = 0;
  std::vector<int> pixel_x;

  bool MatchesSource(const FrameSourceImage& source,
                     HorizontalMapping source_mapping,
                     const SourcePixelGrid& source_grid) const {
    return active_width == source.active_width && active_x == source.active_x &&
           source_width == source.width && mapping == source_mapping &&
           grid == source_grid;
  }

  void Rebuild(const FrameSourceImage& source, int active_window_samples,
               HorizontalMapping source_mapping,
               const SourcePixelGrid& source_grid) {
    active_width = source.active_width;
    active_x = source.active_x;
    source_width = source.width;
    mapping = source_mapping;
    grid = source_grid;
    pixel_x.assign(static_cast<std::size_t>(active_window_samples), 0);
    in_range_sample_count = active_window_samples;
    if (mapping == HorizontalMapping::kBt601) {
      in_range_sample_count = SourcePixelGridInRangeSamples(
          grid, active_window_samples, source.active_width);
    }
    const int last_pixel = std::max(0, source.active_width - 1);
    for (int x_sample = 0; x_sample < active_window_samples; ++x_sample) {
      int mapped = 0;
      if (mapping == HorizontalMapping::kBt601) {
        const auto offset =
            static_cast<int>(std::floor(SourcePixelCoordinate(grid, x_sample)));
        mapped = source.active_x + std::clamp(offset, 0, last_pixel);
      } else {
        mapped =
            MapActiveSampleToSourcePixel(x_sample, active_window_samples,
                                         source.active_width, source.active_x);
      }
      pixel_x[static_cast<std::size_t>(x_sample)] = mapped;
      if (mapped >= source.width && x_sample < in_range_sample_count) {
        in_range_sample_count = x_sample;
      }
    }
  }
};

}  // namespace generation_detail

namespace {

using generation_detail::ActiveSampleColumnMap;
using generation_detail::LinePulsePlan;
using generation_detail::LinePulseSegment;
using generation_detail::SampledSynthesisContext;
using generation_detail::SyncPulseWaveform;

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kQuarterWaveRad = kPi / 2.0;

// Reduces a phase argument into [0, 2π).
//
// Every phase in the synthesiser is periodic, so this is mathematically a
// no-op; it exists so the arguments handed to sin/cos stay bounded no matter
// how long the render is, instead of growing with the absolute sample index and
// losing low-order precision.
double WrapPhaseRad(double phase_rad) {
  double wrapped = std::fmod(phase_rad, kTwoPi);
  if (wrapped < 0.0) {
    wrapped += kTwoPi;
  }
  return wrapped;
}

// IEC 60856 §9.1.2: pilot burst frequency is 240 × fH = 3.75 MHz and
// amplitude is 6/7 of (white - blanking) = 6/7 × 700 mV = 600 mV p-p,
// centred on sync tip (−300 mV), giving ±300 mV swing.
constexpr double kPilotBurstFreqHz = 3.75e6;
constexpr double kPilotBurstAmplitudeMv = 300.0;
// IEC 60856 §9.1.2 fig 6: p = 0.5 ± 0.1 µs from the sync falling-edge
// mid-point to the start of the pilot burst. With q = 13.5 periods this puts
// the end of a line-sync burst at t_1 = 4.1 µs, and with r = 6 periods the end
// of an equalizing-pulse burst at t_e = 2.1 µs (fig 6a).
constexpr double kPilotBurstStartDelaySeconds = 0.5e-6;

double SyncEdgeRiseTimeSeconds(Standard standard);
std::vector<generation_detail::LinePulsePlan> BuildLinePulsePlans(
    Standard standard, const std::vector<LineTimingPrimitive>& frame_lines);

std::string Lowercase(std::string value) {
  std::transform(
      value.begin(), value.end(), value.begin(),
      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

// A .exr source decodes to one image that is returned for every requested
// frame index (progressive_frame_source.cpp), so all schedule positions of a
// still section share a single source-frame identity for template caching.
bool SourceIgnoresFrameIndex(const std::string& source) {
  const std::string lowered = Lowercase(source);
  constexpr std::size_t kSuffixLength = 4;
  return lowered.size() >= kSuffixLength &&
         lowered.compare(lowered.size() - kSuffixLength, kSuffixLength,
                         ".exr") == 0;
}

SampledSynthesisContext BuildSampledSynthesisContext(Standard standard) {
  const TimingConstants timing = GetTimingConstants(standard);
  SampledSynthesisContext context;
  context.standard = standard;
  context.sample_rate_hz = timing.sample_rate_4fsc_hz;
  context.frame_samples = SamplesPerFrame4fsc(standard);
  context.line_sample_counts = BuildLineSampleCounts(
      standard, timing.lines_per_frame, timing.samples_per_line_4fsc);
  context.line_sample_offsets =
      BuildLineSampleOffsets(context.line_sample_counts);
  context.max_line_samples = MaxLineSamples(context.line_sample_counts);
  context.frame_lines = BuildFrameTimingPrimitives(standard);
  context.line_pulse_plans = BuildLinePulsePlans(standard, context.frame_lines);
  context.line_period_samples = static_cast<double>(context.frame_samples) /
                                static_cast<double>(timing.lines_per_frame);
  context.line_lattice_delays.resize(context.line_sample_counts.size());
  for (std::size_t index = 0; index < context.line_lattice_delays.size();
       ++index) {
    context.line_lattice_delays[index] =
        LatticeLineDelay(standard, static_cast<int>(index) + 1).Samples();
  }
  context.burst_start_samples =
      BurstStartSamples(standard, context.sample_rate_hz);
  context.burst_end_samples = BurstEndSamples(standard, context.sample_rate_hz);
  context.sync_rise_samples = RiseTimeToRampSamples(
      SyncEdgeRiseTimeSeconds(standard), context.sample_rate_hz);
  context.burst_rise_samples =
      BurstRampSamples(standard, context.sample_rate_hz);
  context.active = GetActiveRasterGeometry(standard, context.sample_rate_hz);
  return context;
}

// The disc frame a 2:3 section's first field falls on, taking the disc as a
// continuous 2:3 cadence from picture 1 at phase A (AABBBCCDDD: four pictures
// in ten fields). picture_number is the picture that field shows and
// field_in_letter its 1-based field within that picture. A capture that starts
// part-way through a film disc then gives each picture the frame it has on the
// whole disc.
std::size_t FilmDiscStartFrame(int picture_number, int field_in_letter) {
  constexpr std::array<std::size_t, 4> kPictureStartField = {0, 2, 5, 7};
  const auto picture = static_cast<std::size_t>(picture_number - 1);
  const std::size_t field =
      (10 * (picture / 4)) + kPictureStartField[picture % 4] +
      static_cast<std::size_t>(std::max(field_in_letter - 1, 0));
  return field / 2;
}

// Returns the picture_number start_value from a section's laserdisc injection,
// or 0 if the section has no picture_number code.
int FindSectionPictureNumberStart(const Section& section) {
  for (const Section::LineInjection& inj : section.line_injections) {
    if (Lowercase(inj.type) != "laserdisc") {
      continue;
    }
    for (const Section::LineInjectionCode& code : inj.codes) {
      if (code.code_type == "picture_number" && code.start_value_specified) {
        return code.start_value;
      }
    }
  }
  return 0;
}

// Resolves each output frame's disc frame index from what fixes it:
// fixed[i] is the index frame i must carry (PN - 1 on a video-cadence CAV
// frame, the frame counter on a 2:3 pulldown frame), or empty when nothing
// fixes it. A frame without a fixed index follows the frame before it, and
// frames before the first fixed one count back from it, so the colour
// sequence runs on through sections without picture numbers and changes only
// where the picture numbers themselves jump. With no fixed frame the index is
// the schedule position plus fallback_offset.
//
// Counting back from a low picture number can pass below disc frame 0; the
// index then wraps modulo 2^64, which keeps its residue modulo every colour
// sequence period (all powers of two), and consumers that need a signed disc
// position read it as two's complement.
std::vector<std::size_t> ResolveDiscFrameIndices(
    const std::vector<std::optional<std::size_t>>& fixed,
    std::size_t fallback_offset) {
  std::vector<std::size_t> indices(fixed.size());
  std::size_t first_fixed = fixed.size();
  for (std::size_t frame = 0; frame < fixed.size(); ++frame) {
    if (const std::optional<std::size_t>& value = fixed[frame];
        value.has_value()) {
      indices[frame] = *value;
      if (first_fixed == fixed.size()) {
        first_fixed = frame;
      }
    } else if (first_fixed < frame) {
      indices[frame] = indices[frame - 1] + 1;
    }
  }
  if (first_fixed == fixed.size()) {
    for (std::size_t frame = 0; frame < fixed.size(); ++frame) {
      indices[frame] = frame + fallback_offset;
    }
    return indices;
  }
  // Unsigned arithmetic: a value before disc frame 0 wraps (see above).
  for (std::size_t frame = 0; frame < first_fixed; ++frame) {
    indices[frame] = indices[first_fixed] - (first_fixed - frame);
  }
  return indices;
}

// The pictures of one output frame of a section: a video cadence shows the
// frame's source frame in both fields; a 2:3 pulldown section maps each field
// onto its film frame through the cadence cycle (film_cadence.h).
std::array<IGenerationStage::FieldPicture, 2> SectionFramePictures(
    const Section& section, const SourceFrameRange& range,
    std::int64_t section_position, int cadence_start_slot,
    std::int64_t film_frame_count) {
  std::array<IGenerationStage::FieldPicture, 2> fields{};
  if (section.cadence.pattern != CadencePattern::kPulldown23) {
    const int source_frame =
        SourceFrameAtSectionPosition(range, section_position);
    fields[0] = {.source_frame_index = source_frame, .starts_picture = true};
    fields[1] = {.source_frame_index = source_frame};
    return fields;
  }

  for (std::size_t field = 0; field < fields.size(); ++field) {
    const std::int64_t section_field =
        section_position * 2 + static_cast<std::int64_t>(field);
    const CadenceField cadence =
        CadenceFieldAt(cadence_start_slot, section_field);
    IGenerationStage::FieldPicture& picture = fields[field];
    if (film_frame_count > 0 && cadence.film_frame_offset >= film_frame_count) {
      // The padding field that completes an odd field count repeats the last
      // film frame: one more field of the previous letter.
      const CadenceField last =
          CadenceFieldAt(cadence_start_slot, section_field - 1);
      picture.source_frame_index =
          SourceFrameAtSectionPosition(range, last.film_frame_offset);
      picture.starts_picture = false;
      picture.cadence_letter = last.letter;
      picture.cadence_field_in_letter = last.field_in_slot + 1;
      continue;
    }
    picture.source_frame_index =
        SourceFrameAtSectionPosition(range, cadence.film_frame_offset);
    picture.starts_picture = cadence.starts_picture;
    picture.cadence_letter = cadence.letter;
    picture.cadence_field_in_letter = cadence.field_in_slot;
  }
  return fields;
}

// Where a 2:3 pulldown frame's sound starts. Four film frames last exactly
// as long as five output frames, so film sound plays in real time across the
// cadence: it runs from the range's first frame in output fields, restarting
// with each pass of a looped or replayed range. The pass is field 1's (field 1
// is never the padding field).
IGenerationStage::SourceTime PulldownSourceTime(const SourceFrameRange& range,
                                                std::int64_t section_position,
                                                int cadence_start_slot) {
  const std::int64_t field = section_position * 2;
  const std::int64_t film_frame =
      CadenceFieldAt(cadence_start_slot, field).film_frame_offset;
  const std::int64_t pass_first_film_frame =
      film_frame - (film_frame % range.count);
  return {
      .frame_index = range.first,
      .fields_after = field - CadenceFieldsForFilmFrames(
                                  cadence_start_slot, pass_first_film_frame)};
}

// Lays out every section's output frames. Each item carries its section, the
// section-relative position and the source frame of each field;
// BuildFrameSchedule adds the disc picture number and enrichment.
bool BuildFramePatternSchedule(
    const Project& project, const ProgressiveFrameSource& progressive_source,
    Standard standard,
    std::vector<IGenerationStage::FrameScheduleItem>* out_items,
    std::string* error) {
  if (out_items == nullptr) {
    return false;
  }

  out_items->clear();

  // Pass 1: each section's selected source range. A 2:3 section's start in
  // the cadence cycle can depend on the lengths of the sections before it,
  // so every length is known before any frame is laid out.
  std::vector<int> source_frame_counts(project.sections.size(),
                                       kUnknownSourceFrameCount);
  std::vector<SourceFrameRange> ranges(project.sections.size());
  for (std::size_t index = 0; index < project.sections.size(); ++index) {
    const Section& section = project.sections[index];
    if (section.type != "progressive") {
      if (error != nullptr) {
        *error = "Unsupported section type in generation schedule.";
      }
      return false;
    }
    if (!progressive_source.SupportsSection(section)) {
      if (error != nullptr) {
        *error = "Unsupported progressive source family in section schedule.";
      }
      return false;
    }

    // Only a video has a length to probe; a still is one frame.
    if (IsProgressiveVideoSource(section.source)) {
      std::string count_error;
      if (!progressive_source.ResolveFrameCount(
              section, standard, &source_frame_counts[index], &count_error)) {
        if (error != nullptr) {
          *error = count_error.empty()
                       ? "Failed to resolve progressive section frame count."
                       : count_error;
        }
        return false;
      }
    }

    if (!ResolveSourceFrameRange(section, source_frame_counts[index],
                                 &ranges[index], error)) {
      return false;
    }
    if (ranges[index].count <= 0) {
      if (error != nullptr) {
        *error = "Progressive section '" + section.name +
                 "' selects no source frames.";
      }
      return false;
    }
  }

  // Pass 2: lay out the frames.
  const std::vector<int> cadence_start_slots =
      ResolveCadenceStartSlots(project.sections, source_frame_counts);
  for (std::size_t index = 0; index < project.sections.size(); ++index) {
    const Section& section = project.sections[index];
    const SourceFrameRange& range = ranges[index];
    const int cadence_start_slot = cadence_start_slots[index];

    const std::int64_t output_frames =
        SectionOutputFrameCount(section, range, cadence_start_slot);
    if (output_frames <= 0) {
      if (error != nullptr) {
        *error =
            "Progressive sections must define duration_frames > 0 or 'all'.";
      }
      return false;
    }

    // An "all" duration plays a fixed number of film frames and pads an odd
    // field count with the last one; a fixed duration loops the range.
    const std::int64_t film_frame_count =
        section.duration_frames_all
            ? static_cast<std::int64_t>(range.count) *
                  std::max(1, section.duration_frames_repeat)
            : 0;

    // An "all" duration replays the range duration_frames_repeat times and
    // a fixed duration longer than the range loops it; either way every
    // pass restarts at the range's first frame, so the source index never
    // leaves the selected range.
    for (std::int64_t position = 0; position < output_frames; ++position) {
      IGenerationStage::FrameScheduleItem item;
      item.section = &section;
      item.section_frame_index = static_cast<int>(position);
      item.fields = SectionFramePictures(section, range, position,
                                         cadence_start_slot, film_frame_count);
      item.source_frame_index = item.fields[0].source_frame_index;
      if (section.cadence.pattern == CadencePattern::kPulldown23) {
        item.source_time =
            PulldownSourceTime(range, position, cadence_start_slot);
      }
      out_items->push_back(std::move(item));
    }
  }

  return !out_items->empty();
}

int InvertCenteredChromaCode(int code) { return 1024 - code; }

double LumaMillivoltsFromCode(int y_code, const SignalLevels& levels) {
  const double y_norm = static_cast<double>(y_code - 64) / 876.0;
  return levels.black_mv + (y_norm * (levels.white_mv - levels.black_mv));
}

// Number of entries in the luma code lookup table: the whole 10-bit code space
// the frame sources clamp their samples into (progressive_frame_source.cpp).
constexpr int kLumaCodeTableSize = 1024;

// Builds the luma code -> fixed-point millivolt table. The mapping is a pure
// function of the signal levels, so a run resolves it once instead of doing a
// divide, a multiply-add and an llround on every active sample.
std::vector<SampleFixed> BuildLumaCodeTable(const SignalLevels& levels) {
  std::vector<SampleFixed> table(static_cast<std::size_t>(kLumaCodeTableSize));
  for (int code = 0; code < kLumaCodeTableSize; ++code) {
    table[static_cast<std::size_t>(code)] =
        MillivoltsToSampleFixed(LumaMillivoltsFromCode(code, levels));
  }
  return table;
}

double PulseWidthSeconds(SyncPulseKind kind, Standard standard) {
  if (kind == SyncPulseKind::kHorizontal) {
    return 4.7e-6;
  }
  if (kind == SyncPulseKind::kEqualizing) {
    return 2.3e-6;
  }
  if (standard == Standard::kNtsc || standard == Standard::kPalM) {
    // SMPTE 170M-2004 Table 1-2 item q: broad pulses 27.1 µs for System M.
    // PAL-M uses the same System M sync structure as M/NTSC.
    return 27.1e-6;
  }
  return 27.3e-6;
}

LinePulsePlan OnePulse(SyncPulseKind kind) {
  return LinePulsePlan{
      .segment_count = 1,
      .segments = {LinePulseSegment{.mid_line = false, .kind = kind},
                   LinePulseSegment{}},
  };
}

LinePulsePlan TwoPulses(SyncPulseKind first_kind, SyncPulseKind second_kind) {
  return LinePulsePlan{
      .segment_count = 2,
      .segments = {LinePulseSegment{.mid_line = false, .kind = first_kind},
                   LinePulseSegment{.mid_line = true, .kind = second_kind}},
  };
}

LinePulsePlan BuildLinePulseSchedule(const LineTimingPrimitive& line,
                                     Standard standard) {
  if (Is625LineStandard(standard)) {
    const int line_1based = line.line_number_1based;
    if (line_1based == 1 || line_1based == 2 || line_1based == 314 ||
        line_1based == 315) {
      return TwoPulses(SyncPulseKind::kVerticalSync,
                       SyncPulseKind::kVerticalSync);
    }
    if (line_1based == 3) {
      return TwoPulses(SyncPulseKind::kVerticalSync,
                       SyncPulseKind::kEqualizing);
    }
    if (line_1based == 313) {
      return TwoPulses(SyncPulseKind::kEqualizing,
                       SyncPulseKind::kVerticalSync);
    }
    if (line_1based == 318) {
      // ITU-R BT.1700 Annex 1 Part B Figure 3: field 2's fifth post-equalizing
      // pulse is at 318.0 and the line's second half carries no pulse. Field
      // 1's fifth pulse is at 5.5 (line 5's second half), so line 6 is a
      // normal line-sync line and falls through to the horizontal schedule.
      return OnePulse(SyncPulseKind::kEqualizing);
    }
    if (line_1based == 4 || line_1based == 5 || line_1based == 311 ||
        line_1based == 312 || line_1based == 316 || line_1based == 317 ||
        line_1based == 624 || line_1based == 625) {
      return TwoPulses(SyncPulseKind::kEqualizing, SyncPulseKind::kEqualizing);
    }
    if (line_1based == 623) {
      // ITU-R BT.1700 Annex 1 Part B Figure 3: field 1's pre-equalizing
      // sequence starts at mid-line 623, after the line's half of picture.
      return TwoPulses(SyncPulseKind::kHorizontal, SyncPulseKind::kEqualizing);
    }
  }

  if ((standard == Standard::kNtsc || standard == Standard::kPalM) &&
      line.line_number_1based == 263) {
    // SMPTE 170M-2004 / ITU-R BT.470-6 System M: line 263 is the field-2
    // transition half-line in System M (NTSC and PAL-M share this structure).
    return TwoPulses(SyncPulseKind::kHorizontal, SyncPulseKind::kEqualizing);
  }

  if (!line.has_two_half_line_pulses) {
    return OnePulse(line.sync_pulse_kind);
  }

  if (standard == Standard::kNtsc || standard == Standard::kPalM) {
    // Align the line-granular model with the SMPTE 170M field-2 transition
    // shape seen in 4fsc reference material, where mixed half-line pulse kinds
    // occur around frame lines 263/266/269/272. PAL-M uses the same System M
    // sync structure as M/NTSC.
    if (line.line_number_1based == 266) {
      return TwoPulses(SyncPulseKind::kEqualizing,
                       SyncPulseKind::kVerticalSync);
    }
    if (line.line_number_1based == 269) {
      return TwoPulses(SyncPulseKind::kVerticalSync,
                       SyncPulseKind::kEqualizing);
    }
    if (line.line_number_1based == 272) {
      return OnePulse(SyncPulseKind::kEqualizing);
    }
  }

  return TwoPulses(line.sync_pulse_kind, line.sync_pulse_kind);
}

// The table of one scheduled sync pulse.
const SyncPulseWaveform& PulseWaveformFor(
    const generation_detail::SyncPulseTables& tables,
    const LinePulseSegment& segment) {
  return tables[segment.mid_line ? 1U : 0U]
               [static_cast<std::size_t>(segment.kind)];
}

// Resolves the sync pulse schedule of every frame line once per run.
std::vector<LinePulsePlan> BuildLinePulsePlans(
    Standard standard, const std::vector<LineTimingPrimitive>& frame_lines) {
  std::vector<LinePulsePlan> plans;
  plans.reserve(frame_lines.size());
  for (const LineTimingPrimitive& line : frame_lines) {
    plans.push_back(BuildLinePulseSchedule(line, standard));
  }
  return plans;
}

// Renders every LaserDisc pilot burst of a frame once per run.
//
// IEC 60856 §9.1.2 fig 6: a triangle burst rides on each sync pulse, capped at
// q = 13.5 periods for line and field sync and r = 6 periods for equalizing
// pulses; the remainder of a broad field-sync pulse stays at sync tip.
//
// The pilot is period-1 in frames (17,734,475 = 25 × 709,379), so each burst
// depends only on its offset within the frame. Deriving the phase from that
// offset rather than from the absolute sample index makes every frame's pilot
// identical by construction and keeps the phase bounded, where the absolute
// index both drifted and — held in an int — overflowed past ~3,000 frames.
//
// The pilot is tied to absolute time, like the colour subcarrier, so each
// burst is rendered with its phase advanced by the line's lattice delay: once
// the lattice line shifter delays the line by that amount, the burst lands on
// the lattice.
std::vector<generation_detail::PilotBurstLine> BuildPilotBurstLines(
    const SampledSynthesisContext& synth,
    const generation_detail::SyncPulseTables& pulse_waveforms,
    double pilot_omega, double pilot_p_samples, int pilot_q_samples,
    int pilot_r_samples) {
  std::vector<generation_detail::PilotBurstLine> pilot_lines(
      synth.line_sample_counts.size());

  for (const LineTimingPrimitive& line : synth.frame_lines) {
    const auto line_index =
        static_cast<std::size_t>(line.line_number_1based - 1);
    if (line_index >= pilot_lines.size()) {
      continue;
    }

    const int line_samples = synth.line_sample_counts[line_index];
    const int line_offset = synth.line_sample_offsets[line_index];
    const LinePulsePlan& plan = synth.line_pulse_plans[line_index];
    generation_detail::PilotBurstLine& pilot_line = pilot_lines[line_index];

    for (int segment_index = 0; segment_index < plan.segment_count;
         ++segment_index) {
      const LinePulseSegment& segment =
          plan.segments[static_cast<std::size_t>(segment_index)];
      const SyncPulseWaveform& waveform =
          PulseWaveformFor(pulse_waveforms, segment);

      const int max_burst_samples = (segment.kind == SyncPulseKind::kEqualizing)
                                        ? pilot_r_samples
                                        : pilot_q_samples;
      // The burst starts p after the falling edge's mid-point and rides the
      // pulse's flat sync tip, never starting before one sample past the end
      // of the falling edge nor running into the rising edge.
      const double half_edge =
          0.5 * static_cast<double>(synth.sync_rise_samples - 1);
      const auto flat_start = static_cast<int>(
          std::ceil(std::max(waveform.fall_half_time + pilot_p_samples,
                             waveform.fall_half_time + half_edge + 1.0)));
      const int flat_end = std::min(
          {static_cast<int>(std::floor(waveform.rise_half_time - half_edge)),
           line_samples, flat_start + max_burst_samples});
      if (flat_start >= flat_end) {
        continue;
      }

      generation_detail::PilotBurstSegment& pilot_segment =
          pilot_line
              .segments[static_cast<std::size_t>(pilot_line.segment_count)];
      pilot_segment.offset_in_line = flat_start;
      pilot_segment.samples.clear();
      pilot_segment.samples.reserve(
          static_cast<std::size_t>(flat_end - flat_start));

      double phase = WrapPhaseRad(
          pilot_omega * (static_cast<double>(line_offset + flat_start) +
                         synth.line_lattice_delays[line_index]));
      for (int i = flat_start; i < flat_end; ++i) {
        const double phase_frac = phase / kTwoPi;
        const double triangle = (phase_frac < 0.5) ? (4.0 * phase_frac - 1.0)
                                                   : (3.0 - 4.0 * phase_frac);
        pilot_segment.samples.push_back(
            MillivoltsToSampleFixed(kPilotBurstAmplitudeMv * triangle));

        // One subtraction suffices: the pilot advances well under a full cycle
        // per sample (3.75 MHz against a 17.734475 MHz sample rate).
        phase += pilot_omega;
        if (phase >= kTwoPi) {
          phase -= kTwoPi;
        }
      }

      ++pilot_line.segment_count;
    }
  }

  return pilot_lines;
}

double SyncEdgeRiseTimeSeconds(Standard standard) {
  if (standard == Standard::kNtsc || standard == Standard::kPalM) {
    // SMPTE 170M-2004 Table 2 plus Note 1: sync pulse rise/fall 140 ns ± 20 ns
    // for System M. PAL-M uses System M sync structure.
    return 140.0e-9;
  }
  // ITU-R BT.1700 Annex 1 Part B Table 2 item f and Table 3 item s: 625 PAL
  // sync/equalizing edge rise/fall 200 ns ± 100 ns measured 10%-90%.
  return 200.0e-9;
}

bool IsPalBurstBlankedLine(int line_1based, int colour_frame_parity) {
  // ITU-R BT.1700 Annex 1 Part B Figure 8: the four 9-line burst-blanking
  // windows are defined in frame-line numbers and span frame boundaries:
  //   I:   lines 623-006    III: lines 622-005
  //   II:  lines 310-318    IV:  lines 311-319
  // An even-parity colour frame carries fields I/II, so it takes window I's
  // head (lines 1-6), window II (310-318), and window III's start (622-625,
  // preceding the next frame's field III). An odd-parity frame carries fields
  // III/IV and takes lines 1-5, 311-319, and window I's start (623-625).
  if (colour_frame_parity == 0) {
    return line_1based <= 6 || (line_1based >= 310 && line_1based <= 318) ||
           line_1based >= 622;
  }
  return line_1based <= 5 || (line_1based >= 311 && line_1based <= 319) ||
         line_1based >= 623;
}

bool IsPalMBurstBlankedLine(int line_1based, int colour_frame_parity) {
  // ITU-R BT.1700 Annex 1 Part B Figure 9: the four 11-line burst-blanking
  // windows for 525-line M/PAL, defined in frame-line numbers and spanning
  // frame boundaries:
  //   I:   lines 523-008    III: lines 522-007
  //   II:  lines 260-270    IV:  lines 259-269
  // An even-parity colour frame carries fields I/II, so it takes window I's
  // head (lines 1-8), window II (260-270), and window III's start (522-525,
  // preceding the next frame's field III). An odd-parity frame carries fields
  // III/IV and takes lines 1-7, 259-269, and window I's start (523-525).
  if (colour_frame_parity == 0) {
    return line_1based <= 8 || (line_1based >= 260 && line_1based <= 270) ||
           line_1based >= 522;
  }
  return line_1based <= 7 || (line_1based >= 259 && line_1based <= 269) ||
         line_1based >= 523;
}

bool PalBurstEnabledForLine(std::size_t frame_index,
                            const LineTimingPrimitive& line) {
  if (line.sync_pulse_kind != SyncPulseKind::kHorizontal) {
    return false;
  }
  const int colour_frame_parity = static_cast<int>(frame_index % 2U);
  return !IsPalBurstBlankedLine(line.line_number_1based, colour_frame_parity);
}

bool PalMBurstEnabledForLine(std::size_t frame_index,
                             const LineTimingPrimitive& line) {
  if (line.sync_pulse_kind != SyncPulseKind::kHorizontal) {
    return false;
  }
  const int colour_frame_parity = static_cast<int>(frame_index % 2U);
  return !IsPalMBurstBlankedLine(line.line_number_1based, colour_frame_parity);
}

using RenderedVitsLineMap =
    std::unordered_map<int, std::shared_ptr<const VitsRenderedLine>>;

// Phase of a line's +(B-Y)/+U subcarrier axis at its 0H-relative first sample,
// for the frame at the given colour sequence phase. It is the reference
// picture chroma is modulated against (PictureChromaPhaseOffsetRad), so the
// NTSC burst sits at 180° from it on every line (SMPTE 170M-2004 Section 10).
double VitsSubcarrierReferencePhaseRad(
    const generation_detail::SampledSynthesisContext& synth,
    std::size_t sequence_phase, const LineTimingPrimitive& line) {
  const auto line_index = static_cast<std::size_t>(line.line_number_1based - 1);
  const std::size_t absolute_line_base =
      (sequence_phase * static_cast<std::size_t>(synth.frame_samples)) +
      static_cast<std::size_t>(synth.line_sample_offsets[line_index]);
  return WrapPhaseRad(
      SubcarrierPhaseRad(absolute_line_base) +
      (kQuarterWaveRad * synth.line_lattice_delays[line_index]) +
      PictureChromaPhaseOffsetRad(synth.standard, line));
}

// Builds the project-wide VITS render state: for each colour sequence phase,
// every targeted frame line is mapped to its rendered sample buffer. VITS are
// a project-level setting, so the same set is applied to every frame
// regardless of section. Subcarrier-locked VITS chroma follows the line's
// absolute subcarrier phase, like the burst, so a rendered line is a pure
// function of (vits_type, line_samples, subcarrier reference phase); lines
// sharing all three share a single rendering, and the whole state repeats
// with the colour sequence.
bool BuildRenderedVitsLines(
    const std::vector<VitsInjection>& vits_set,
    const generation_detail::SampledSynthesisContext& synth,
    const IVitsDefinitionProvider& vits_definition_provider,
    const IVitsGenerator& vits_generator,
    std::vector<RenderedVitsLineMap>* out_lines, std::string* error) {
  if (out_lines == nullptr) {
    if (error != nullptr) {
      *error = "Internal generation error: null VITS state output.";
    }
    return false;
  }

  const Standard standard = synth.standard;
  const std::size_t sequence_period = ColourSequencePeriodFrames(standard);
  out_lines->assign(sequence_period, RenderedVitsLineMap{});

  std::unordered_map<std::string, VitsSynthesisPlan> plans;
  // Keyed by "<vits_type>@<line_samples>@<reference phase>" so a rendering is
  // reused by every targeted line and sequence phase that matches all three.
  std::unordered_map<std::string, std::shared_ptr<const VitsRenderedLine>>
      renderings;
  // Reference phases are quantised to this many steps per radian for the
  // rendering key; far finer than any phase a 10-bit sample can resolve.
  constexpr double kReferencePhaseKeyStepsPerRad = 1.0e9;

  for (const VitsInjection& injection : vits_set) {
    VitsSynthesisPlan* cached_plan = nullptr;
    const auto existing_plan = plans.find(injection.vits_type);
    if (existing_plan == plans.end()) {
      VitsDefinition definition;
      std::string definition_error;
      if (!vits_definition_provider.TryGetDefinition(
              standard, injection.vits_type, &definition, &definition_error)) {
        if (error != nullptr) {
          *error = definition_error.empty()
                       ? "Failed to resolve VITS definition for line injection."
                       : definition_error;
        }
        return false;
      }

      VitsSynthesisPlan plan;
      std::string plan_error;
      if (!vits_generator.BuildSynthesisPlan(definition, &plan, &plan_error)) {
        if (error != nullptr) {
          *error = plan_error.empty() ? "Failed to build VITS synthesis plan."
                                      : plan_error;
        }
        return false;
      }

      if (plan.primitives.empty() && plan.render_order.empty()) {
        if (error != nullptr) {
          *error = "VITS type '" + injection.vits_type +
                   "' has no renderable primitives in the current runtime.";
        }
        return false;
      }

      cached_plan =
          &plans.emplace(injection.vits_type, std::move(plan)).first->second;
    } else {
      cached_plan = &existing_plan->second;
    }

    for (int target_line : injection.target_lines) {
      const auto line_index = static_cast<std::size_t>(target_line - 1);
      if (target_line < 1 || line_index >= synth.line_sample_counts.size() ||
          line_index >= synth.frame_lines.size()) {
        continue;
      }

      const int line_samples = synth.line_sample_counts[line_index];
      for (std::size_t sequence_phase = 0; sequence_phase < sequence_period;
           ++sequence_phase) {
        const double reference_phase_rad = VitsSubcarrierReferencePhaseRad(
            synth, sequence_phase, synth.frame_lines[line_index]);
        const std::string rendering_key =
            injection.vits_type + "@" + std::to_string(line_samples) + "@" +
            std::to_string(std::llround(reference_phase_rad *
                                        kReferencePhaseKeyStepsPerRad));
        auto rendering = renderings.find(rendering_key);
        if (rendering == renderings.end()) {
          auto rendered_line = std::make_shared<VitsRenderedLine>();
          std::string render_error;
          if (!vits_generator.RenderLine(*cached_plan, synth.sample_rate_hz,
                                         line_samples, reference_phase_rad,
                                         rendered_line.get(), &render_error)) {
            if (error != nullptr) {
              *error = render_error.empty()
                           ? "Failed to render VITS line injection."
                           : render_error;
            }
            return false;
          }
          rendering =
              renderings.emplace(rendering_key, std::move(rendered_line)).first;
        }

        (*out_lines)[sequence_phase][target_line] = rendering->second;
      }
    }
  }

  return true;
}

}  // namespace

// Frame-invariant synthesis resources for a single worker thread.
//
// Everything here is a pure function of the project's CVBS presets and VITS
// set: the sampled timing context, the chroma encoder (which owns mutable
// per-line workspaces and therefore cannot be shared between threads), the
// rendered VITS lines, and the VBI waveform renderer. A worker builds the set
// once and reuses it for every frame it synthesises.
struct GenerationStage::SynthesisResources {
  // Configuration the resources were built from; used to detect a project
  // change and rebuild.
  CvbsPresets presets;
  std::vector<VitsInjection> vits;

  TimingConstants timing;
  SignalLevels levels;
  generation_detail::SampledSynthesisContext synth;

  int active_window_start = 0;
  int active_window_end = 0;
  int active_window_samples = 0;
  SampleFixed blanking_fixed = 0;
  double burst_amplitude_mv = 0.0;

  // Luma code -> fixed-point millivolts, indexed by 10-bit source code.
  std::vector<SampleFixed> luma_code_table;

  // Active-sample to source-column mapping for the source most recently
  // synthesised by this worker. Held here rather than per call because the pool
  // invokes GenerateFrameBatch once per frame, so a per-call table would be
  // rebuilt every frame instead of only when a section change brings in a
  // source with a different active raster.
  generation_detail::ActiveSampleColumnMap column_map;

  // Shaped sync pulses, indexed [placement][SyncPulseKind], the part of every
  // line-start sync edge that falls before the line's first sample, and the
  // burst gate envelope pre-scaled by the burst amplitude. All are pure
  // functions of the standard and the signal levels.
  generation_detail::SyncPulseTables pulse_waveforms;
  std::vector<SampleFixed> sync_lead_in;
  int burst_width_samples = 0;
  std::vector<double> burst_envelope_mv;

  bool pal_pilot_burst = false;
  // NTSC LaserDisc: colour burst on the equalizing and broad sync lines too.
  bool ntsc_vbi_burst = false;
  double pilot_omega = 0.0;
  int pilot_q_samples = 0;
  int pilot_r_samples = 0;
  // Pre-rendered pilot bursts per frame line; empty unless the pilot is on.
  std::vector<generation_detail::PilotBurstLine> pilot_burst_lines;

  // Moves each finished frame from the 0H-relative render onto the 4fsc
  // lattice, and this worker's workspace for it.
  std::unique_ptr<LatticeLineShifter> lattice_shifter;
  LatticeLineShifter::Workspace lattice_workspace;
  // A patched frame's render, held while its lattice planes are updated.
  std::vector<SampleFixed> patched_render;

  // Exactly one chroma encoder is set: the quadrature encoder for PAL, NTSC
  // and PAL-M, or the SECAM encoder for SECAM.
  std::unique_ptr<IChromaEncoder> chroma_encoder;
  std::unique_ptr<ISecamChromaEncoder> secam_encoder;
  bool secam_field_identification = false;
  // SECAM only: colourless (undeviated) chroma of a nominal-length line for
  // each D'R/D'B component and 0H phase, indexed [component][phase is π], and
  // per frame parity a per-frame-line pointer into them. The OSD renderer
  // writes these under its text, where a SECAM signal still carries the
  // undeviated subcarrier.
  std::array<std::array<std::vector<SampleFixed>, 2>, 2> secam_neutral_chroma;
  std::array<std::vector<const SampleFixed*>, 2> secam_neutral_chroma_lines;
  // Rendered VITS lines, indexed by colour sequence phase.
  std::vector<RenderedVitsLineMap> vits_lines;
  std::unique_ptr<VbiWaveformRenderer> vbi_renderer;

  // Per-line workspaces for clean-frame synthesis, sized to the active window
  // at build time and reused for every line of every frame. Worker-private,
  // like the chroma encoder's internal buffers.
  std::vector<YCbCr444Pixel> line_source_samples;
  std::vector<int> active_sample_indices;
  std::vector<SampleFixed> encoded_line_chroma;
  std::vector<SampleFixed> secam_line_chroma;
  // SECAM truth only: the low-passed D'R and D'B of the line being drawn.
  std::array<std::vector<double>, 2> secam_truth_colour_difference;

  // Luma bandwidth limit of the section most recently synthesised by this
  // worker, redesigned only when a section brings in different settings, and
  // the line workspaces it filters through.
  std::unique_ptr<LumaBandwidthFilter> luma_filter;
  std::vector<SampleFixed> line_luma;
  std::vector<SampleFixed> filtered_line_luma;

  // The standard's video band limit, applied to every painted line and to
  // OSD text, and its line workspaces.
  std::unique_ptr<VideoBandLimiter> band_limiter;
  VideoBandLimiter::Workspace band_limit_workspace;
  std::vector<SampleFixed> band_limited_line;

  // Picture response of the section most recently synthesised by this
  // worker, redesigned only when a section brings in different settings; the
  // horizontally shaped line, and the per-field-source luma planes (rows x
  // painted width) the vertical part filters through.
  std::unique_ptr<PictureResponseFilter> picture_response;
  std::vector<SampleFixed> response_line_luma;
  std::vector<SampleFixed> response_plane_input;
  std::array<std::vector<SampleFixed>, 2> response_planes;

  // The line's colour-difference axes handed to a quadrature encoder (Q20,
  // one entry per active-window sample), or, on a band-limited SECAM line,
  // its resampled Cb/Cr codes.
  std::vector<std::int32_t> line_u_axis;
  std::vector<std::int32_t> line_v_axis;

  // Band-limited horizontal mapping for the source most recently synthesised
  // by this worker, rebuilt only when the source raster changes, and the
  // per-source-column rows it resamples from.
  std::unique_ptr<BandlimitedHorizontalResampler> resampler;
  std::vector<SampleFixed> row_luma;
  std::vector<std::int32_t> row_u_axis;
  std::vector<std::int32_t> row_v_axis;

  // Where the picture truth sits; rows == 0 when the standard has none.
  PictureTruthLayout truth_layout;

  // The blanking waveform (sync pulses, chroma at zero) past the end of a
  // half-picture line's picture, saved before the picture is painted over it
  // and restored afterwards.
  std::vector<SampleFixed> half_picture_luma_tail;
  std::vector<SampleFixed> half_picture_chroma_tail;
};

// Per-worker cache of the frame-invariant synthesis resources.
//
// Thread-safety: Acquire() may be called concurrently. Each calling thread
// receives its own SynthesisResources instance, so only the lookup table is
// mutex-guarded; the returned resources are never touched by another thread
// and entries are never erased, so the returned pointer stays valid for the
// lifetime of the cache.
class GenerationStage::SynthesisResourceCache {
 public:
  // Returns the calling thread's resources, building them on first use and
  // rebuilding them if the project's synthesis configuration has changed.
  // Returns nullptr and appends to errors when the VITS set cannot be built.
  SynthesisResources* Acquire(
      const Project& project,
      const IVitsDefinitionProvider& vits_definition_provider,
      const IVitsGenerator& vits_generator, std::vector<std::string>* errors);

 private:
  static bool Build(const Project& project,
                    const IVitsDefinitionProvider& vits_definition_provider,
                    const IVitsGenerator& vits_generator,
                    SynthesisResources* out, std::vector<std::string>* errors);

  std::mutex mutex_;
  std::unordered_map<std::thread::id, std::unique_ptr<SynthesisResources>>
      per_thread_;
};

GenerationStage::SynthesisResources*
GenerationStage::SynthesisResourceCache::Acquire(
    const Project& project,
    const IVitsDefinitionProvider& vits_definition_provider,
    const IVitsGenerator& vits_generator, std::vector<std::string>* errors) {
  SynthesisResources* resources = nullptr;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    std::unique_ptr<SynthesisResources>& slot =
        per_thread_[std::this_thread::get_id()];
    if (slot == nullptr) {
      slot = std::make_unique<SynthesisResources>();
    }
    resources = slot.get();
  }

  if ((resources->chroma_encoder != nullptr ||
       resources->secam_encoder != nullptr) &&
      resources->presets == project.cvbs_presets &&
      resources->vits == project.line_injections.vits) {
    return resources;
  }

  if (!Build(project, vits_definition_provider, vits_generator, resources,
             errors)) {
    return nullptr;
  }
  return resources;
}

bool GenerationStage::SynthesisResourceCache::Build(
    const Project& project,
    const IVitsDefinitionProvider& vits_definition_provider,
    const IVitsGenerator& vits_generator, SynthesisResources* out,
    std::vector<std::string>* errors) {
  const Standard standard = project.cvbs_presets.video_standard_preset;

  // Leave the cache invalid until the build completes, so a failed build is
  // never mistaken for a usable set on the next call.
  out->chroma_encoder.reset();
  out->secam_encoder.reset();
  out->timing = GetTimingConstants(standard);
  out->levels = GetSignalLevels(project.cvbs_presets);
  out->synth = BuildSampledSynthesisContext(standard);
  out->lattice_shifter = std::make_unique<LatticeLineShifter>(
      standard, out->synth.line_sample_counts);
  out->band_limiter =
      std::make_unique<VideoBandLimiter>(standard, out->synth.sample_rate_hz);

  out->active_window_start =
      std::max(0, std::min(out->synth.active.active_window_start_samples,
                           out->synth.max_line_samples - 1));
  out->active_window_end =
      std::max(out->active_window_start + 1,
               std::min(out->synth.active.active_window_end_samples,
                        out->synth.max_line_samples));
  out->active_window_samples =
      out->active_window_end - out->active_window_start;
  out->blanking_fixed = MillivoltsToSampleFixed(out->levels.blanking_mv);
  out->luma_code_table = BuildLumaCodeTable(out->levels);

  // SMPTE 170M-2004 Table 1: NTSC burst amplitude = 40 IRE p-p = 20 IRE peak.
  // ITU-R BT.1700 Part B Table 2 item 5: PAL burst amplitude = 300 mV p-p.
  // ITU-R BT.470-6 Table 2 item 2.15: M/PAL burst = 3/7 × (white−blanking).
  //   PAL: 3/7 × 700 mV = 300 mV p-p → 150.0 mV peak.
  //   M/PAL: 3/7 × 714.3 mV = 306.1 mV p-p → 153.05 mV peak.
  out->burst_amplitude_mv = 150.0;
  if (standard == Standard::kNtsc) {
    out->burst_amplitude_mv = 20.0 * 1000.0 / 140.0;
  } else if (standard == Standard::kPalM) {
    out->burst_amplitude_mv = (3.0 / 7.0) * 714.3 / 2.0;
  }

  // Sync pulses are pure functions of (standard, pulse kind, placement,
  // signal levels), so each shape is rendered once here and copied into place
  // per line instead of being evaluated sample by sample.
  //
  // CVBS File Format Specification, Stored Frame and Line Origin: 0H (the
  // half-amplitude point of the falling sync edge) lies just before the
  // line's first sample, at ZeroHOffsetSamples (midway on 625 lines and PAL-M,
  // 57/90 sample before it on NTSC). A half-line pulse falls half a nominal
  // line period after 0H. Widths are measured between the half-amplitude
  // points (ITU-R BT.1700 Part B Table 1, SMPTE 170M Table 2).
  const double half_edge =
      0.5 * static_cast<double>(out->synth.sync_rise_samples - 1);
  out->sync_lead_in.clear();
  for (std::size_t placement = 0;
       placement < generation_detail::kSyncPulsePlacements; ++placement) {
    const double fall_half_time =
        ZeroHOffsetSamples(standard) +
        ((placement == 0U) ? 0.0 : 0.5 * out->synth.line_period_samples);
    for (int kind_index = 0;
         kind_index < generation_detail::kSyncPulseKindCount; ++kind_index) {
      const auto kind = static_cast<SyncPulseKind>(kind_index);
      generation_detail::SyncPulseWaveform& waveform =
          out->pulse_waveforms[placement][static_cast<std::size_t>(kind_index)];
      waveform.fall_half_time = fall_half_time;
      waveform.rise_half_time =
          fall_half_time +
          (PulseWidthSeconds(kind, standard) * out->timing.sample_rate_4fsc_hz);
      // Samples strictly inside the two edges' outer ends differ from
      // blanking.
      const int first =
          static_cast<int>(std::floor(fall_half_time - half_edge)) + 1;
      const int last =
          static_cast<int>(std::ceil(waveform.rise_half_time + half_edge)) - 1;
      std::vector<SampleFixed> lead_in;
      waveform.first_sample = (placement == 0U) ? 0 : first;
      waveform.levels.clear();
      for (int n = first; n <= last; ++n) {
        const SampleFixed level = MillivoltsToSampleFixed(ShapedPulseLevelAt(
            static_cast<double>(n), waveform.fall_half_time,
            waveform.rise_half_time, out->synth.sync_rise_samples,
            out->levels.blanking_mv, out->levels.sync_tip_mv));
        if (n < waveform.first_sample) {
          lead_in.push_back(level);
        } else {
          waveform.levels.push_back(level);
        }
      }
      // Every line-start pulse shares the same falling edge, so the lead-in
      // is the same whatever pulse opens the line.
      if (placement == 0U) {
        out->sync_lead_in = lead_in;
      }
    }
  }

  // The burst gate envelope is likewise frame-invariant; folding the burst
  // amplitude into the table keeps the multiply order — and so the rounding —
  // identical to evaluating the envelope inline.
  out->burst_width_samples = std::max(
      0, out->synth.burst_end_samples - out->synth.burst_start_samples);
  out->burst_envelope_mv.assign(
      static_cast<std::size_t>(out->burst_width_samples), 0.0);
  for (int index = 0; index < out->burst_width_samples; ++index) {
    out->burst_envelope_mv[static_cast<std::size_t>(index)] =
        out->burst_amplitude_mv *
        ShapedGateEnvelope(index, out->burst_width_samples,
                           out->synth.burst_rise_samples);
  }

  out->ntsc_vbi_burst =
      project.laserdisc.vbi_burst && standard == Standard::kNtsc;
  out->pal_pilot_burst =
      project.laserdisc.pilot_burst && standard == Standard::kPal;
  out->pilot_omega =
      out->pal_pilot_burst
          ? (2.0 * kPi * kPilotBurstFreqHz / out->timing.sample_rate_4fsc_hz)
          : 0.0;
  // IEC 60856 §9.1.2 fig 6: q = 13.5 periods for line/field sync pulses,
  // r = 6 periods for equalizing pulses. Broad field-sync pulses use q here
  // (not the optional 100-period extension); the rest stays at sync tip.
  out->pilot_q_samples =
      out->pal_pilot_burst
          ? static_cast<int>(std::lround(
                13.5 * out->timing.sample_rate_4fsc_hz / kPilotBurstFreqHz))
          : 0;
  out->pilot_r_samples =
      out->pal_pilot_burst
          ? static_cast<int>(std::lround(6.0 * out->timing.sample_rate_4fsc_hz /
                                         kPilotBurstFreqHz))
          : 0;
  const double pilot_p_samples =
      kPilotBurstStartDelaySeconds * out->timing.sample_rate_4fsc_hz;
  out->pilot_burst_lines =
      out->pal_pilot_burst
          ? BuildPilotBurstLines(out->synth, out->pulse_waveforms,
                                 out->pilot_omega, pilot_p_samples,
                                 out->pilot_q_samples, out->pilot_r_samples)
          : std::vector<generation_detail::PilotBurstLine>{};

  std::string vits_error;
  if (!BuildRenderedVitsLines(project.line_injections.vits, out->synth,
                              vits_definition_provider, vits_generator,
                              &out->vits_lines, &vits_error)) {
    errors->push_back(vits_error.empty()
                          ? "Unable to prepare section VITS state."
                          : vits_error);
    return false;
  }

  out->vbi_renderer = std::make_unique<VbiWaveformRenderer>(
      standard, out->timing.sample_rate_4fsc_hz);

  // ITU-R BT.1700 Annex 1 Part C: SECAM replaces the quadrature encoder and
  // the colour burst with line-sequential FM chroma. The encoder itself is
  // only published below, once the remaining build steps have succeeded.
  std::unique_ptr<ISecamChromaEncoder> secam_encoder;
  out->secam_field_identification = false;
  out->secam_line_chroma.clear();
  std::unique_ptr<IChromaEncoder> chroma_encoder;
  if (standard == Standard::kSecam) {
    secam_encoder =
        std::make_unique<SecamChromaEncoder>(out->timing.sample_rate_4fsc_hz);
    out->secam_field_identification =
        project.cvbs_presets.secam_field_identification;
    out->secam_line_chroma.reserve(
        static_cast<std::size_t>(out->synth.max_line_samples));
    // OSD text lies inside the active window, which ends well before the
    // front porch, so a nominal-length line serves the two longer lines too.
    const int nominal_line_samples = out->timing.samples_per_line_4fsc;
    for (int component = 0; component < 2; ++component) {
      for (int inverted = 0; inverted < 2; ++inverted) {
        secam_encoder->EncodeLine(
            component == 0 ? SecamLineComponent::kDr : SecamLineComponent::kDb,
            inverted == 0 ? 0.0 : kPi, {}, 0, nominal_line_samples,
            &out->secam_neutral_chroma[static_cast<std::size_t>(component)]
                                      [static_cast<std::size_t>(inverted)]);
      }
    }
    for (int parity = 0; parity < 2; ++parity) {
      std::vector<const SampleFixed*>& lines =
          out->secam_neutral_chroma_lines[static_cast<std::size_t>(parity)];
      lines.assign(static_cast<std::size_t>(out->timing.lines_per_frame),
                   nullptr);
      for (int line = 1; line <= out->timing.lines_per_frame; ++line) {
        const int component =
            SecamComponentForLine(line, parity) == SecamLineComponent::kDr ? 0
                                                                           : 1;
        const int inverted =
            SecamInitialPhaseRadForLine(line, parity) > 0.0 ? 1 : 0;
        lines[static_cast<std::size_t>(line - 1)] =
            out->secam_neutral_chroma[static_cast<std::size_t>(component)]
                                     [static_cast<std::size_t>(inverted)]
                                         .data();
      }
    }
  } else {
    chroma_encoder =
        CreateChromaEncoder(standard, out->timing.sample_rate_4fsc_hz);
    if (chroma_encoder == nullptr) {
      errors->push_back("Unsupported video standard for chroma encoding.");
      return false;
    }
  }

  out->line_source_samples.assign(
      static_cast<std::size_t>(out->active_window_samples), YCbCr444Pixel{});
  out->active_sample_indices.assign(
      static_cast<std::size_t>(out->active_window_samples), 0);
  out->encoded_line_chroma.assign(
      static_cast<std::size_t>(out->active_window_samples),
      MillivoltsToSampleFixed(0.0));
  out->line_luma.assign(static_cast<std::size_t>(out->active_window_samples),
                        0);
  out->filtered_line_luma.assign(
      static_cast<std::size_t>(out->active_window_samples), 0);
  out->response_line_luma.assign(
      static_cast<std::size_t>(out->active_window_samples), 0);
  out->line_u_axis.assign(static_cast<std::size_t>(out->active_window_samples),
                          0);
  out->line_v_axis.assign(static_cast<std::size_t>(out->active_window_samples),
                          0);
  out->truth_layout = BuildPictureTruthLayout(project.cvbs_presets);
  out->half_picture_luma_tail.assign(
      static_cast<std::size_t>(out->synth.max_line_samples), 0);
  out->half_picture_chroma_tail.assign(
      static_cast<std::size_t>(out->synth.max_line_samples), 0);

  out->presets = project.cvbs_presets;
  out->vits = project.line_injections.vits;
  out->chroma_encoder = std::move(chroma_encoder);
  out->secam_encoder = std::move(secam_encoder);
  return true;
}

// One cached clean frame: everything except the per-frame VBI and OSD
// patches. Immutable once published by the template cache.
struct GenerationStage::FrameTemplate {
  // The clean frame in its 0H-relative render, which the VBI and OSD patches
  // are drawn onto, and the same frame delayed onto the 4fsc lattice.
  std::vector<SampleFixed> y_mv;
  std::vector<SampleFixed> c_mv;
  std::vector<SampleFixed> y_lattice_mv;
  std::vector<SampleFixed> c_lattice_mv;
  // Filled only when the cache was populated for truth-producing requests.
  PictureTruthFrame truth;
};

// Bounded cache of clean frame templates, shared by all worker threads.
//
// Key: (source path, source frame identity, colour sequence phase, section
// type, luma bandwidth limit, horizontal mapping, chroma line sign regions).
// The clean frame depends on the section only through its decoded source, its
// progressive/interlaced row pairing and its picture settings, so sections
// sharing those share templates. Everything else the clean frame depends on —
// the CVBS presets (standard, levels, pilot burst), the project VITS set and
// whether templates carry a picture truth — is held as the cache
// configuration: a lookup against a different configuration clears the cache
// first.
//
// Admission: a template is built and stored only on a key's second request
// (misses record the key in a ghost set and synthesise directly), so sources
// whose keys never repeat — a clip played once — bypass the cache instead of
// filling it with templates nothing will ever read.
//
// Sizing: entries are never evicted. When admitting a new template would
// exceed the byte capacity the lookup returns nullptr and the caller
// synthesises directly, so sources with more distinct frames than the cache
// can hold degrade to the uncached path instead of thrashing.
//
// Thread-safety: Acquire may be called concurrently. The lookup table is
// mutex-guarded; each entry is built exactly once under a per-key
// std::once_flag (single-flight), so concurrent requests for the same key
// serialise on that one build while requests for other keys proceed. A
// published template is immutable and handed out as shared_ptr-to-const.
class GenerationStage::TemplateCache {
 public:
  explicit TemplateCache(std::size_t capacity_bytes)
      : capacity_bytes_(capacity_bytes) {}

  void SetCapacityBytes(std::size_t capacity_bytes) {
    const std::lock_guard<std::mutex> lock(mutex_);
    capacity_bytes_ = capacity_bytes;
    slots_.clear();
    requested_once_.clear();
    reserved_bytes_ = 0;
  }

  void Clear() {
    const std::lock_guard<std::mutex> lock(mutex_);
    slots_.clear();
    requested_once_.clear();
    reserved_bytes_ = 0;
  }

  // Returns the template for the key, building it via synthesise (which must
  // fill the template completely and cannot fail) when absent. Returns
  // nullptr when the cache is disabled, when the key has not been requested
  // before (admission on second request), or when admitting the template
  // would exceed the capacity; the caller then synthesises directly into its
  // own buffers.
  std::shared_ptr<const FrameTemplate> Acquire(
      const Project& project, const Section& section,
      const std::array<int, 2>& field_source_frames, std::size_t sequence_phase,
      bool with_truth, std::size_t template_bytes,
      const std::function<void(FrameTemplate*)>& synthesise) {
    std::shared_ptr<Slot> slot;
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      if (capacity_bytes_ == 0U) {
        return nullptr;
      }

      if (!configuration_valid_ || !(presets_ == project.cvbs_presets) ||
          !(vits_ == project.line_injections.vits) ||
          with_truth_ != with_truth) {
        slots_.clear();
        requested_once_.clear();
        reserved_bytes_ = 0;
        presets_ = project.cvbs_presets;
        vits_ = project.line_injections.vits;
        with_truth_ = with_truth;
        configuration_valid_ = true;
      }

      SlotKey key{section.source,
                  section.type,
                  section.luma_bandwidth,
                  section.picture_response,
                  section.horizontal_resample,
                  section.horizontal_mapping,
                  section.active_extent,
                  section.chroma_line_sign,
                  field_source_frames,
                  sequence_phase};
      auto it = slots_.find(key);
      if (it == slots_.end()) {
        // Admission on second request: a template is only worth building and
        // storing when its key recurs. A clip source played once produces
        // every key exactly once, so it bypasses the cache entirely instead
        // of filling it with templates nothing will ever read; still frames
        // and duration_repeat passes revisit their keys and are admitted from
        // the second request on.
        if (requested_once_.insert(key).second) {
          return nullptr;
        }
        if (reserved_bytes_ + template_bytes > capacity_bytes_) {
          return nullptr;
        }
        // The ghost set only needs keys that have not been admitted yet; a
        // defensive bound keeps it from growing without limit on very long
        // single-pass sources (clearing it merely delays later admissions).
        if (requested_once_.size() > kMaxGhostKeys) {
          requested_once_.clear();
        } else {
          requested_once_.erase(key);
        }
        it = slots_.emplace(std::move(key), std::make_shared<Slot>()).first;
        reserved_bytes_ += template_bytes;
      }
      slot = it->second;
    }

    // Single-flight: the first requester synthesises, concurrent requesters
    // for the same key block here until the template is published, and
    // call_once's synchronisation makes the write to slot->ready visible.
    std::call_once(slot->once, [&]() {
      auto built = std::make_shared<FrameTemplate>();
      synthesise(built.get());
      slot->ready = std::move(built);
    });
    return slot->ready;
  }

 private:
  struct SlotKey {
    std::string source;
    std::string section_type;
    LumaBandwidthParameters luma_bandwidth;
    PictureResponseParameters picture_response;
    HorizontalResample horizontal_resample = HorizontalResample::kNearest;
    HorizontalMapping horizontal_mapping = HorizontalMapping::kActiveWindow;
    ActiveExtent active_extent = ActiveExtent::kWindow;
    std::vector<ChromaLineSignRegion> chroma_line_sign;
    // Source frame of field 1 and field 2.
    std::array<int, 2> field_source_frames{};
    std::size_t sequence_phase = 0;

    bool operator==(const SlotKey& other) const {
      return field_source_frames == other.field_source_frames &&
             sequence_phase == other.sequence_phase && source == other.source &&
             section_type == other.section_type &&
             luma_bandwidth == other.luma_bandwidth &&
             picture_response == other.picture_response &&
             horizontal_resample == other.horizontal_resample &&
             horizontal_mapping == other.horizontal_mapping &&
             active_extent == other.active_extent &&
             chroma_line_sign == other.chroma_line_sign;
    }
  };

  struct SlotKeyHash {
    std::size_t operator()(const SlotKey& key) const {
      std::size_t hash = std::hash<std::string>{}(key.source);
      hash ^= std::hash<std::string>{}(key.section_type) +
              0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
      for (const int source_frame : key.field_source_frames) {
        hash ^= std::hash<int>{}(source_frame) + 0x9e3779b97f4a7c15ULL +
                (hash << 6) + (hash >> 2);
      }
      hash ^= std::hash<std::size_t>{}(key.sequence_phase) +
              0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
      return hash;
    }
  };

  struct Slot {
    std::once_flag once;
    std::shared_ptr<const FrameTemplate> ready;
  };

  // Bound on the second-request admission ghost set (~100 bytes per key).
  static constexpr std::size_t kMaxGhostKeys = 65536;

  std::mutex mutex_;
  std::size_t capacity_bytes_;
  std::size_t reserved_bytes_ = 0;
  // Configuration the cached templates were built under; a mismatch clears.
  bool configuration_valid_ = false;
  CvbsPresets presets_;
  std::vector<VitsInjection> vits_;
  bool with_truth_ = false;
  std::unordered_map<SlotKey, std::shared_ptr<Slot>, SlotKeyHash> slots_;
  // Keys requested exactly once and not (yet) admitted.
  std::unordered_set<SlotKey, SlotKeyHash> requested_once_;
};

GenerationStage::GenerationStage(
    ILogger* logger, const IVitsDefinitionProvider* vits_definition_provider,
    const IVitsGenerator* vits_generator,
    std::unique_ptr<ProgressiveFrameSource> progressive_source)
    : logger_(logger),
      resource_cache_(std::make_unique<SynthesisResourceCache>()),
      template_cache_(
          std::make_unique<TemplateCache>(kDefaultTemplateCacheCapacityBytes)),
      progressive_source_(progressive_source != nullptr
                              ? std::move(progressive_source)
                              : std::make_unique<ProgressiveFrameSource>()),
      vits_definition_provider_(vits_definition_provider != nullptr
                                    ? vits_definition_provider
                                    : &default_vits_definition_provider_),
      vits_generator_(vits_generator != nullptr ? vits_generator
                                                : &default_vits_generator_) {}

GenerationStage::~GenerationStage() = default;

void GenerationStage::SetTemplateCacheCapacityBytes(
    std::size_t capacity_bytes) {
  template_cache_->SetCapacityBytes(capacity_bytes);
}

bool GenerationStage::BuildFrameSchedule(
    const Project& project, std::vector<FrameScheduleItem>* out_schedule,
    std::vector<std::string>* errors) {
  if (out_schedule == nullptr || errors == nullptr) {
    return false;
  }

  out_schedule->clear();
  progressive_source_->ClearCache();
  template_cache_->Clear();
  biphase_manager_.Reset();
  biphase_manager_.SetProjectDiscType(
      DiscTypeFromString(project.laserdisc.disc_type));

  // initial_frame_offset = (first_PN - 1) from the first CAV picture_number
  // code, numbering from 1 when it has no start_value. It is the 2:3 pulldown
  // frame counter's offset, and the disc frame index of every frame when no
  // video-cadence frame carries a picture number (ResolveDiscFrameIndices).
  std::size_t initial_frame_offset = 0;
  for (const Section& sec : project.sections) {
    bool found = false;
    for (const Section::LineInjection& inj : sec.line_injections) {
      if (Lowercase(inj.type) != "laserdisc") {
        continue;
      }
      for (const Section::LineInjectionCode& code : inj.codes) {
        if (code.code_type == "picture_number") {
          if (code.start_value_specified && code.start_value > 1) {
            initial_frame_offset =
                static_cast<std::size_t>(code.start_value - 1);
          }
          found = true;
          break;
        }
      }
      if (found) break;
    }
    if (found) break;
  }
  biphase_manager_.SetInitialFrameCount(static_cast<int>(initial_frame_offset));

  std::string schedule_error;
  if (!BuildFramePatternSchedule(project, *progressive_source_,
                                 project.cvbs_presets.video_standard_preset,
                                 out_schedule, &schedule_error)) {
    out_schedule->clear();
    errors->push_back(schedule_error.empty()
                          ? "Unable to build section frame schedule."
                          : schedule_error);
    return false;
  }

  // The picture number of each frame of a video section whose picture_number
  // code has a start_value (the EFM data placement and hand-built schedules
  // read it; the colour sequence follows the picture numbers the enrichment
  // pass resolves). A 2:3 pulldown section's picture numbers count film
  // pictures, not disc frames, so its frames leave it at 0.
  const Section* prev_schedule_section = nullptr;
  int section_pn_start = 0;
  for (FrameScheduleItem& item : *out_schedule) {
    if (item.section != prev_schedule_section) {
      section_pn_start =
          (item.section->cadence.pattern == CadencePattern::kPulldown23)
              ? 0
              : FindSectionPictureNumberStart(*item.section);
      prev_schedule_section = item.section;
    }
    item.disc_picture_number =
        (section_pn_start > 0) ? (section_pn_start + item.section_frame_index)
                               : 0;
  }

  // Record what follows each section so synthesis can start the next
  // section's decode in the background while the current one still renders.
  // Sections occupy contiguous runs of the schedule, so one entry per section
  // describes the whole sequence.
  next_section_start_index_.clear();
  const Section* previous_run_section = nullptr;
  for (std::size_t index = 0; index < out_schedule->size(); ++index) {
    const Section* item_section = (*out_schedule)[index].section;
    if (item_section == previous_run_section) {
      continue;
    }
    if (previous_run_section != nullptr) {
      next_section_start_index_[previous_run_section] = index;
    }
    previous_run_section = item_section;
  }

  // Sequential enrichment pass: resolve the per-frame VBI payload, colour
  // context, and OSD token strings once, in schedule order, by advancing the
  // biphase generators over the whole schedule. With the payload attached,
  // GenerateFrameBatch needs no mutable cross-frame state and frames can be
  // synthesised out of order.
  const Standard standard = project.cvbs_presets.video_standard_preset;
  const SampledSynthesisContext synth = BuildSampledSynthesisContext(standard);
  const int active_window_start =
      std::max(0, std::min(synth.active.active_window_start_samples,
                           synth.max_line_samples - 1));
  // Chapter stop-bit exceptions depend on chapter lengths, which are only
  // known once the whole schedule exists (IEC 60856/60857 §10.1.5).
  std::vector<ScheduledSectionSpan> spans;
  for (const FrameScheduleItem& item : *out_schedule) {
    if (spans.empty() || spans.back().section != item.section) {
      spans.push_back({.section = item.section});
    }
    ++spans.back().frames;
  }
  biphase_manager_.SetChapterStopBitOne(ResolveChapterStopBitOne(
      spans, DiscTypeFromString(project.laserdisc.disc_type)));

  // The {timecode} OSD token is a continuous CLV programme timecode; it is only
  // meaningful on CLV discs, where it runs from the start of the output.
  const bool disc_is_clv =
      DiscTypeFromString(project.laserdisc.disc_type) == DiscType::kCLV;
  // First pass: resolve every frame's VBI payload in schedule order, and note
  // the disc frame index each frame is fixed to.
  std::vector<std::shared_ptr<FrameEnrichment>> enrichments;
  enrichments.reserve(out_schedule->size());
  std::vector<std::optional<std::size_t>> fixed_disc_frames(
      out_schedule->size());
  for (std::size_t frame_index = 0; frame_index < out_schedule->size();
       ++frame_index) {
    const FrameScheduleItem& item = (*out_schedule)[frame_index];
    auto enrichment = std::make_shared<FrameEnrichment>();
    if (!biphase_manager_.ResolveFrame(
            *item.section, standard, synth.sample_rate_hz, active_window_start,
            {item.fields[0].starts_picture, item.fields[1].starts_picture},
            enrichment.get(), errors)) {
      return false;
    }
    // A video-cadence CAV frame is fixed to (PN - 1) of the picture number it
    // carries, whether its section sets a start_value or continues the
    // numbering, so the colour sequence follows the disc. A 2:3 frame keeps
    // the frame counter, as its picture numbers count film pictures.
    if (item.section->cadence.pattern == CadencePattern::kPulldown23) {
      fixed_disc_frames[frame_index] = frame_index + initial_frame_offset;
    } else if (enrichment->field_picture_numbers[0] > 0) {
      fixed_disc_frames[frame_index] =
          static_cast<std::size_t>(enrichment->field_picture_numbers[0] - 1);
    }
    enrichments.push_back(std::move(enrichment));
  }
  // disc_frame_index anchors colour-subcarrier and pilot-burst phase and the
  // pressing layers to the disc frame; see ResolveDiscFrameIndices.
  const std::vector<std::size_t> disc_frame_indices =
      ResolveDiscFrameIndices(fixed_disc_frames, initial_frame_offset);
  const std::size_t colour_sequence_period =
      ColourSequencePeriodFrames(standard);

  const Section* film_position_section = nullptr;
  std::optional<std::size_t> film_disc_start;
  for (std::size_t frame_index = 0; frame_index < out_schedule->size();
       ++frame_index) {
    FrameScheduleItem& item = (*out_schedule)[frame_index];
    std::shared_ptr<FrameEnrichment> enrichment =
        std::move(enrichments[frame_index]);
    enrichment->disc_frame_index = disc_frame_indices[frame_index];
    // The {phase_id} OSD token names the frame's place in the colour
    // sequence the picture is generated with.
    enrichment->context.colour_frame_index =
        static_cast<int>(enrichment->disc_frame_index % colour_sequence_period);

    // A 2:3 section with picture numbers takes its disc position from its
    // first picture number, since its frames outnumber its pictures and
    // disc_frame_index follows the output position there.
    if (item.section != film_position_section) {
      film_position_section = item.section;
      film_disc_start.reset();
      const int first_picture = enrichment->field_picture_numbers[0];
      if (item.section->cadence.pattern == CadencePattern::kPulldown23 &&
          first_picture > 0) {
        film_disc_start = FilmDiscStartFrame(
            first_picture, item.fields[0].cadence_field_in_letter);
      }
    }
    if (film_disc_start.has_value()) {
      enrichment->film_disc_position =
          *film_disc_start + static_cast<std::size_t>(item.section_frame_index);
    }

    // The {frame_number} OSD token is the 1-based position of this frame in the
    // whole generated output; it is independent of biphase codes and cannot be
    // re-anchored by a section, so it is derived from the schedule position
    // here rather than in the biphase manager.
    enrichment->context.frame_number = static_cast<int>(frame_index) + 1;

    // The {timecode} OSD token is a continuous CLV programme timecode driven by
    // the 0-based output frame position, so it advances on every frame of a CLV
    // disc regardless of which VBI codes (if any) a section injects. It renders
    // a placeholder on non-CLV discs where has_clv_timecode stays false.
    if (disc_is_clv) {
      const ClvTimecode tc = ClvTimecodeForFrame(frame_index, standard);
      enrichment->context.has_clv_timecode = true;
      enrichment->context.clv_hours = tc.hours;
      enrichment->context.clv_minutes = tc.minutes;
      enrichment->context.clv_seconds = tc.seconds;
      enrichment->context.clv_frames = tc.frames;
    }

    // OSD is drawn once per field, and the field tokens ({film_frame},
    // {cadence}) can differ between the two fields of a pulldown frame.
    for (std::size_t field = 0; field < item.fields.size(); ++field) {
      PerFrameContext field_context = enrichment->context;
      field_context.picture_number = enrichment->field_picture_numbers[field];
      field_context.film_frame = item.fields[field].source_frame_index;
      if (item.section->cadence.pattern == CadencePattern::kPulldown23) {
        field_context.cadence_letter = item.fields[field].cadence_letter;
        field_context.cadence_field_in_letter =
            item.fields[field].cadence_field_in_letter;
      }
      std::vector<std::string>& texts = enrichment->field_osd_texts[field];
      texts.reserve(item.section->osd.overlays.size());
      for (const OsdOverlay& overlay : item.section->osd.overlays) {
        texts.push_back(osd_token_resolver_.Resolve(overlay.text, field_context,
                                                    item.section->name));
      }
    }

    item.enrichment = std::move(enrichment);
  }

  if (logger_ != nullptr) {
    logger_->Debug("Built frame schedule for " +
                   std::to_string(out_schedule->size()) + " frame(s).");
  }

  return true;
}

// Synthesises one clean frame — sync, pilot burst, colour burst, active
// picture, VITS — into y_out/c_out. Everything that genuinely varies per
// frame beyond the colour sequence phase (VBI code words, OSD text, noise,
// dropouts) is applied afterwards as a localised patch, so for constant
// source content the result is an exact function of
// (source, each field's source frame, sequence_phase).
void GenerationStage::SynthesiseTemplate(
    SynthesisResources& resources, const Section& section,
    const std::array<const FrameSourceImage*, 2>& field_sources,
    std::size_t sequence_phase, SampleFixed* y_out, SampleFixed* c_out,
    PictureTruthFrame* truth) {
  const SignalLevels& levels = resources.levels;
  const generation_detail::SampledSynthesisContext& synth = resources.synth;
  const Standard video_standard = synth.standard;
  const double burst_amplitude_mv = resources.burst_amplitude_mv;
  const IChromaEncoder* chroma_encoder = resources.chroma_encoder.get();
  const ISecamChromaEncoder* secam_encoder = resources.secam_encoder.get();
  std::vector<SampleFixed>& secam_line_chroma = resources.secam_line_chroma;
  // ITU-R BT.1700 Annex 1 Part C Figure 16 / Table 4 Note 1: the SECAM D'R/D'B
  // line sequence and the subcarrier phase inversion both repeat every two
  // frames, which divides the 4-frame colour sequence period.
  const int secam_frame_parity = static_cast<int>(sequence_phase % 2U);
  if (truth != nullptr && secam_encoder != nullptr) {
    // Frame 0 of the cycle carries D'R on its odd lines (line 7 first).
    truth->dr_line_parity =
        SecamComponentForLine(1, secam_frame_parity) == SecamLineComponent::kDr
            ? 1
            : 0;
  }
  const int active_window_start = resources.active_window_start;
  const int active_window_samples = resources.active_window_samples;
  // The run of each line the section paints with picture: the active window,
  // or with active_extent: source the whole BT.601 span around it. The
  // per-line workspaces are sized to it, since the chroma encoder takes its
  // length from the axes it is handed.
  const ActiveSampleSpan painted_span = ResolveActiveSampleSpan(
      section.horizontal_mapping, section.active_extent, video_standard,
      synth.sample_rate_hz, active_window_start, resources.active_window_end,
      synth.max_line_samples);
  const int painted_start = painted_span.start;
  const int painted_samples = painted_span.samples;
  const auto painted_slots = static_cast<std::size_t>(painted_samples);
  resources.line_source_samples.resize(painted_slots);
  resources.active_sample_indices.resize(painted_slots);
  resources.encoded_line_chroma.resize(painted_slots);
  resources.line_luma.resize(painted_slots);
  resources.filtered_line_luma.resize(painted_slots);
  resources.response_line_luma.resize(painted_slots);
  resources.line_u_axis.resize(painted_slots);
  resources.line_v_axis.resize(painted_slots);
  const bool pal_pilot_burst = resources.pal_pilot_burst;
  const SampleFixed blanking_fixed = resources.blanking_fixed;
  const SampleFixed* const luma_code_table = resources.luma_code_table.data();

  std::fill_n(y_out, static_cast<std::size_t>(synth.frame_samples),
              blanking_fixed);
  std::fill_n(c_out, static_cast<std::size_t>(synth.frame_samples),
              SampleFixed{0});

  // Active luma comes from the precomputed code table. Sources clamp their
  // samples into the 10-bit code space, so the guard only covers hand-built
  // images and costs a predictable compare rather than a divide and an
  // llround.
  auto LumaFixedFromCode = [&](int y_code) -> SampleFixed {
    if (y_code >= 0 && y_code < kLumaCodeTableSize) {
      return luma_code_table[y_code];
    }
    return MillivoltsToSampleFixed(LumaMillivoltsFromCode(y_code, levels));
  };

  // Per-line workspaces and the active-sample to source-column mapping are
  // worker-private members of the resources; the mapping is rebuilt only when
  // a section change brings in a source with a different active raster.
  std::vector<YCbCr444Pixel>& line_source_samples =
      resources.line_source_samples;
  std::vector<int>& active_sample_indices = resources.active_sample_indices;
  std::vector<SampleFixed>& encoded_line_chroma = resources.encoded_line_chroma;
  ActiveSampleColumnMap& column_map = resources.column_map;
  // Where the section's horizontal_mapping places a source's pixels.
  auto GridFor = [&](const FrameSourceImage& source) {
    return ResolveSourcePixelGrid(section.horizontal_mapping, video_standard,
                                  synth.sample_rate_hz, painted_start,
                                  painted_samples, source.active_width);
  };
  // Both fields come from the same source, so they share one raster.
  const FrameSourceImage& field1_source = *field_sources[0];
  const SourcePixelGrid field1_grid = GridFor(field1_source);
  if (!column_map.MatchesSource(field1_source, section.horizontal_mapping,
                                field1_grid)) {
    column_map.Rebuild(field1_source, painted_samples,
                       section.horizontal_mapping, field1_grid);
  }

  // The section's luma bandwidth limit, designed once per change of settings.
  const LumaBandwidthFilter* luma_filter = nullptr;
  if (section.luma_bandwidth.enabled) {
    const double cutoff_hz = section.luma_bandwidth.cutoff_mhz * 1.0e6;
    const double transition_hz = section.luma_bandwidth.transition_mhz * 1.0e6;
    if (resources.luma_filter == nullptr ||
        resources.luma_filter->cutoff_hz() != cutoff_hz ||
        resources.luma_filter->transition_hz() != transition_hz) {
      resources.luma_filter = std::make_unique<LumaBandwidthFilter>(
          cutoff_hz, transition_hz, synth.sample_rate_hz);
    }
    luma_filter = resources.luma_filter.get();
  }
  std::vector<SampleFixed>& line_luma = resources.line_luma;
  std::vector<SampleFixed>& filtered_line_luma = resources.filtered_line_luma;

  // The section's picture response, designed once per change of settings.
  const PictureResponseFilter* picture_response = nullptr;
  if (section.picture_response.enabled) {
    if (resources.picture_response == nullptr ||
        !resources.picture_response->Matches(section.picture_response,
                                             synth.sample_rate_hz)) {
      resources.picture_response = std::make_unique<PictureResponseFilter>(
          section.picture_response, synth.sample_rate_hz);
    }
    picture_response = resources.picture_response.get();
  }
  const bool response_horizontal =
      picture_response != nullptr && picture_response->has_horizontal();

  // Builds the band-limited resampler for a source raster on first use or
  // when the raster changes.
  auto EnsureResampler = [&](const FrameSourceImage& source) {
    const SourcePixelGrid grid = GridFor(source);
    if (resources.resampler == nullptr ||
        !resources.resampler->Matches(painted_samples, source.active_width,
                                      source.active_x, source.width, grid)) {
      resources.resampler = std::make_unique<BandlimitedHorizontalResampler>(
          painted_samples, source.active_width, source.active_x, source.width,
          grid);
    }
  };

  // The vertical picture response acts on the rows of each progressive
  // source picture before it is split into fields, as a camera's vertical
  // aperture or a graphics flicker filter would. Each field's source picture
  // is mapped onto the active window row by row exactly as the line loop
  // below maps it, filtered down its columns with the picture's top and
  // bottom rows repeated, and the line loop then takes each line's luma from
  // its row of the plane. The plane covers the samples every line paints
  // (the active window, cut short where the source raster ends) and the rows
  // the source has (a row past its bottom is never painted).
  std::array<const SampleFixed*, 2> response_planes = {nullptr, nullptr};
  int response_plane_width = 0;
  if (picture_response != nullptr && picture_response->has_vertical()) {
    response_plane_width = std::max(
        0, std::min(painted_samples, column_map.in_range_sample_count));
    const auto plane_width = static_cast<std::size_t>(response_plane_width);
    const int frame_rows = 2 * synth.active.active_lines_per_field;
    std::vector<SampleFixed>& plane_input = resources.response_plane_input;
    for (std::size_t slot = 0; slot < field_sources.size(); ++slot) {
      if (slot > 0U && field_sources[slot] == field_sources[0]) {
        response_planes[slot] = response_planes[0];
        continue;
      }
      const FrameSourceImage& source = *field_sources[slot];
      const auto rows = static_cast<std::size_t>(
          std::clamp(source.height - source.active_y, 0, frame_rows));
      plane_input.resize(rows * plane_width);
      std::vector<SampleFixed>& plane = resources.response_planes[slot];
      plane.resize(rows * plane_width);
      for (std::size_t row = 0; row < rows && plane_width > 0U; ++row) {
        const int source_row = source.active_y + static_cast<int>(row);
        const YCbCr444Pixel* const pixels = &source.PixelAt(0, source_row);
        SampleFixed* const destination =
            plane_input.data() + (row * plane_width);
        if (section.horizontal_resample == HorizontalResample::kBandlimited) {
          EnsureResampler(source);
          std::vector<SampleFixed>& row_luma = resources.row_luma;
          row_luma.resize(static_cast<std::size_t>(source.width));
          for (int column = 0; column < source.width; ++column) {
            row_luma[static_cast<std::size_t>(column)] =
                LumaFixedFromCode(pixels[column].y);
          }
          resources.resampler->Apply(row_luma.data(), line_luma.data());
          std::copy_n(line_luma.begin(), plane_width, destination);
        } else {
          for (std::size_t x = 0; x < plane_width; ++x) {
            destination[x] = LumaFixedFromCode(pixels[column_map.pixel_x[x]].y);
          }
        }
      }
      picture_response->ApplyVertical(plane_input.data(), rows, plane_width,
                                      plane.data());
      response_planes[slot] = plane.data();
    }
  }

  // A progressive picture's even rows (0, 2, ...) belong to the upper field:
  // field 1 on 625-line systems (its picture opens on line 23, above field
  // 2's line 336), field 2 on 525-line systems (its picture opens on line
  // 283, above field 1's line 22). Decided once per frame rather than once
  // per active sample.
  const int upper_field_index_1based =
      Is625LineStandard(video_standard) ? 1 : 2;

  // The clean frame repeats exactly every colour sequence period, so the
  // absolute sample base derives from the reduced phase: the subcarrier
  // lattice (mod 4) and the PAL burst meander parity (mod 2) see exactly the
  // residues the full disc frame index would produce.
  const std::size_t absolute_frame_base =
      sequence_phase * static_cast<std::size_t>(synth.frame_samples);

  for (const LineTimingPrimitive& line : synth.frame_lines) {
    const int line_index = line.line_number_1based - 1;
    const int line_base =
        synth.line_sample_offsets[static_cast<std::size_t>(line_index)];
    const std::size_t absolute_line_base =
        absolute_frame_base +
        static_cast<std::size_t>(
            synth.line_sample_offsets[static_cast<std::size_t>(line_index)]);
    const int line_samples =
        synth.line_sample_counts[static_cast<std::size_t>(line_index)];
    const int line_end = line_base + line_samples;

    const generation_detail::LinePulsePlan& pulse_plan =
        synth.line_pulse_plans[static_cast<std::size_t>(line_index)];

    for (int segment_index = 0; segment_index < pulse_plan.segment_count;
         ++segment_index) {
      const LinePulseSegment& segment =
          pulse_plan.segments[static_cast<std::size_t>(segment_index)];
      const generation_detail::SyncPulseWaveform& pulse_waveform =
          PulseWaveformFor(resources.pulse_waveforms, segment);
      // Every pulse ends well inside its line; the clamp only guards that.
      const int pulse_start = line_base + pulse_waveform.first_sample;
      const int pulse_end =
          std::min(pulse_start + static_cast<int>(pulse_waveform.levels.size()),
                   line_end);
      std::copy_n(pulse_waveform.levels.begin(),
                  std::max(0, pulse_end - pulse_start), y_out + pulse_start);
    }

    if (pal_pilot_burst) {
      // The pilot burst repeats on every frame, so each line's bursts are
      // added straight from the table rendered once per run.
      const generation_detail::PilotBurstLine& pilot_line =
          resources.pilot_burst_lines[static_cast<std::size_t>(line_index)];
      for (int segment_index = 0; segment_index < pilot_line.segment_count;
           ++segment_index) {
        const generation_detail::PilotBurstSegment& pilot_segment =
            pilot_line.segments[static_cast<std::size_t>(segment_index)];
        SampleFixed* const destination =
            y_out +
            static_cast<std::size_t>(line_base + pilot_segment.offset_in_line);
        for (std::size_t i = 0; i < pilot_segment.samples.size(); ++i) {
          destination[i] += pilot_segment.samples[i];
        }
      }
    }

    const bool is_pal = video_standard == Standard::kPal;
    const bool is_pal_m = video_standard == Standard::kPalM;
    // The colour subcarrier is tied to absolute time, not to 0H. The line is
    // rendered from its 0H and later delayed onto the lattice by its lattice
    // delay, so its carrier is rendered that much further on in phase.
    const double lattice_phase_rad =
        kQuarterWaveRad *
        synth.line_lattice_delays[static_cast<std::size_t>(line_index)];
    bool burst_enabled = line.burst_enabled;
    double burst_phase_rad = line.burst_phase_rad;
    if (is_pal) {
      burst_enabled = PalBurstEnabledForLine(sequence_phase, line);
      burst_phase_rad = PalBurstPhaseRadForLine(sequence_phase, line);
    } else if (is_pal_m) {
      // ITU-R BT.470-6 Table 2 item 2.17: PAL-M burst blanking uses
      // System M line numbers (IsPalMBurstBlankedLine). Burst phase
      // follows the same ±135° alternating pattern as 625-line PAL.
      burst_enabled = PalMBurstEnabledForLine(sequence_phase, line);
      burst_phase_rad = PalBurstPhaseRadForLine(sequence_phase, line);
    } else if (resources.ntsc_vbi_burst) {
      // IEC 60857 §9.1.2 fig 6a: the colour burst continues through the
      // vertical interval, one per line at the normal gate position. On the
      // broad field-sync pulses it rides on sync tip, as the chroma channel
      // adds to whatever luma lies beneath the gate.
      burst_enabled = true;
    }

    if (burst_enabled) {
      const int burst_sample_start =
          std::min(line_base + synth.burst_start_samples,
                   line_end > 0 ? line_end - 1 : line_base);
      const int burst_sample_end =
          std::min(line_base + synth.burst_end_samples, line_end);
      const int burst_width_samples = burst_sample_end - burst_sample_start;
      const std::size_t burst_sample_start_absolute =
          absolute_line_base +
          static_cast<std::size_t>(burst_sample_start - line_base);

      // ITU-R BT.1700 Annex 1 Part B Table 1 item 10f: PAL/PAL-M burst at
      // ±135° from EU axis, alternating per line per PalBurstPhaseRadForLine.
      // Item 10h: V-switching direction is carried in the EV' component of
      // the burst; this requires burst_phase_rad to remain ±135° so decoders
      // can extract the sign. NTSC burst_phase_rad is kept at π/4 (45°) per
      // the constant-reference convention in signal_timing_model.h.
      const double burst_start_phase_rad = WrapPhaseRad(
          SubcarrierPhaseRad(burst_sample_start_absolute) + lattice_phase_rad +
          SubcarrierAnchorRad(video_standard) + burst_phase_rad);
      double burst_sin = std::sin(burst_start_phase_rad);
      double burst_cos = std::cos(burst_start_phase_rad);

      // The gate envelope is frame-invariant, so the pre-scaled table is read
      // directly whenever the burst has its nominal width; a burst clipped by
      // the end of its line keeps the sample-by-sample shaping.
      const bool burst_is_nominal_width =
          burst_width_samples == resources.burst_width_samples;

      for (int i = burst_sample_start; i < burst_sample_end; ++i) {
        const int relative_index = i - burst_sample_start;
        const double envelope_mv =
            burst_is_nominal_width
                ? resources.burst_envelope_mv[static_cast<std::size_t>(
                      relative_index)]
                : (burst_amplitude_mv *
                   ShapedGateEnvelope(relative_index, burst_width_samples,
                                      synth.burst_rise_samples));
        c_out[i] = MillivoltsToSampleFixed(envelope_mv * burst_sin);

        const double next_sin = burst_cos;
        const double next_cos = -burst_sin;
        burst_sin = next_sin;
        burst_cos = next_cos;
      }
    }

    if (line.sync_pulse_kind == SyncPulseKind::kHorizontal &&
        line.content_kind == LineContentKind::kActivePicture) {
      const int active_y =
          ActiveFrameLineIndex(synth.active, line.line_number_1based);
      if (active_y >= 0) {
        // A half-picture line keeps its blanking waveform, including the
        // mid-line equalizing pulse, from the end of its picture onward. Every
        // other line's picture runs to the end of the painted span.
        const int window_picture_end =
            ActivePictureEndSamples(synth.active, line.line_number_1based);
        const int picture_end = std::clamp(
            (window_picture_end < synth.active.active_window_end_samples)
                ? window_picture_end
                : painted_span.end(),
            0, line_samples);
        const int tail_samples = (picture_end < painted_span.end())
                                     ? (line_samples - picture_end)
                                     : 0;
        if (tail_samples > 0) {
          std::copy_n(y_out + line_base + picture_end, tail_samples,
                      resources.half_picture_luma_tail.begin());
          std::copy_n(c_out + line_base + picture_end, tail_samples,
                      resources.half_picture_chroma_tail.begin());
        }

        const bool invert_pal_v_axis =
            (is_pal || is_pal_m) && PalInvertVAxisForLine(sequence_phase, line);
        const std::size_t active_window_line_start_absolute =
            absolute_line_base + static_cast<std::size_t>(painted_start);
        // SMPTE 170M-2004 Section 10: defines active chroma with burst+180
        // deg reference for NTSC. PAL and PAL-M use 0 phase offset; PAL
        // additionally carries the subcarrier anchor so picture chroma stays
        // phase-coherent with the anchored burst.
        const double phase_offset =
            PictureChromaPhaseOffsetRad(video_standard, line);
        const double phase_start =
            WrapPhaseRad(SubcarrierPhaseRad(active_window_line_start_absolute) +
                         lattice_phase_rad + phase_offset);

        // Map field lines onto progressive source rows by interleaving
        // fields: the upper field consumes even rows and the lower field odd
        // rows. The row is the same for every sample of the line. Each field
        // reads its own source frame (they differ only across a 2:3 pulldown
        // picture).
        const FrameSourceImage& source_frame =
            *field_sources[line.field_index_1based == 1 ? 0U : 1U];
        const int field_line = active_y % synth.active.active_lines_per_field;
        const int source_row =
            source_frame.active_y + (2 * field_line) +
            ((line.field_index_1based == upper_field_index_1based) ? 0 : 1);

        // Samples that used to be skipped one at a time form a suffix of the
        // active window: the sample index leaves the line, or the mapped
        // source column leaves the raster, and neither condition can revert
        // as x_sample grows. Taking the smallest such bound as the loop limit
        // removes both per-sample checks while leaving the skipped tail with
        // exactly the placeholder values it had before.
        const int line_sample_limit = line_samples - painted_start;
        const int painted_sample_count =
            (source_row < source_frame.height)
                ? std::max(0, std::min({painted_samples, line_sample_limit,
                                        column_map.in_range_sample_count}))
                : 0;

        const int active_line_sample_base = line_base + painted_start;
        const YCbCr444Pixel* const source_row_pixels =
            (painted_sample_count > 0) ? &source_frame.PixelAt(0, source_row)
                                       : nullptr;

        // ITU-R BT.1700 Annex 1 Part B Table 1 item 10f: PAL V-axis switching
        // follows the burst-sequence-dependent odd/even polarity map. The
        // transmitted V is the source V times this sign; negating the Q20
        // axis is exactly what inverting the Cr code about 512 gives.
        const std::int32_t v_switch_sign = invert_pal_v_axis ? -1 : 1;
        // A chroma_line_sign component multiplied by a +1 switch sign is left
        // as it is, so the regions only change lines whose V axis is inverted.
        const bool apply_line_sign =
            invert_pal_v_axis && !section.chroma_line_sign.empty();
        const bool bandlimited =
            section.horizontal_resample == HorizontalResample::kBandlimited &&
            painted_sample_count > 0;
        const SampleFixed* const response_plane =
            response_planes[line.field_index_1based == 1 ? 0U : 1U];
        std::vector<std::int32_t>& line_u_axis = resources.line_u_axis;
        std::vector<std::int32_t>& line_v_axis = resources.line_v_axis;

        if (bandlimited) {
          // Every source column of the row is converted once, signed, and
          // resampled onto the active window. SECAM carries Cb/Cr codes
          // through the resampler rather than quadrature axes.
          const int width = source_frame.width;
          EnsureResampler(source_frame);
          std::vector<SampleFixed>& row_luma = resources.row_luma;
          std::vector<std::int32_t>& row_u_axis = resources.row_u_axis;
          std::vector<std::int32_t>& row_v_axis = resources.row_v_axis;
          row_luma.resize(static_cast<std::size_t>(width));
          row_u_axis.resize(static_cast<std::size_t>(width));
          row_v_axis.resize(static_cast<std::size_t>(width));
          for (int column = 0; column < width; ++column) {
            const std::size_t slot = static_cast<std::size_t>(column);
            const YCbCr444Pixel& pixel = source_row_pixels[column];
            row_luma[slot] = LumaFixedFromCode(pixel.y);
            if (secam_encoder != nullptr) {
              row_u_axis[slot] = pixel.cb;
              row_v_axis[slot] = pixel.cr;
            } else {
              row_u_axis[slot] = ChromaAxisFromCode(pixel.cb);
              row_v_axis[slot] = v_switch_sign * ChromaAxisFromCode(pixel.cr);
            }
          }
          if (apply_line_sign) {
            for (const ChromaLineSignRegion& region :
                 section.chroma_line_sign) {
              if (source_row < region.y ||
                  source_row >= region.y + region.height) {
                continue;
              }
              const int column_end = std::min(width, region.x + region.width);
              for (int column = std::max(0, region.x); column < column_end;
                   ++column) {
                const std::size_t slot = static_cast<std::size_t>(column);
                if (region.u == ChromaLineSignMode::kFollowSwitch) {
                  row_u_axis[slot] = -row_u_axis[slot];
                }
                if (region.v == ChromaLineSignMode::kFollowSwitch) {
                  row_v_axis[slot] = -row_v_axis[slot];
                }
              }
            }
          }
          resources.resampler->Apply(row_luma.data(), line_luma.data());
          resources.resampler->Apply(row_u_axis.data(), line_u_axis.data());
          resources.resampler->Apply(row_v_axis.data(), line_v_axis.data());
          for (int x_sample = 0; x_sample < painted_sample_count; ++x_sample) {
            const std::size_t sample_slot = static_cast<std::size_t>(x_sample);
            active_sample_indices[sample_slot] =
                active_line_sample_base + x_sample;
            if (secam_encoder != nullptr) {
              line_source_samples[sample_slot] = YCbCr444Pixel{
                  .y = 64,
                  .cb = static_cast<std::int16_t>(
                      std::clamp(line_u_axis[sample_slot], 0, 1023)),
                  .cr = static_cast<std::int16_t>(
                      std::clamp(line_v_axis[sample_slot], 0, 1023)),
              };
            }
          }
        } else {
          for (int x_sample = 0; x_sample < painted_sample_count; ++x_sample) {
            const int sample_index = active_line_sample_base + x_sample;
            const std::size_t sample_slot = static_cast<std::size_t>(x_sample);
            const YCbCr444Pixel& pixel =
                source_row_pixels[column_map.pixel_x[sample_slot]];

            active_sample_indices[sample_slot] = sample_index;
            if (secam_encoder != nullptr) {
              line_source_samples[sample_slot] = pixel;
            } else {
              line_u_axis[sample_slot] = ChromaAxisFromCode(pixel.cb);
              line_v_axis[sample_slot] =
                  v_switch_sign * ChromaAxisFromCode(pixel.cr);
            }

            line_luma[sample_slot] = LumaFixedFromCode(pixel.y);
          }

          if (apply_line_sign) {
            for (const ChromaLineSignRegion& region :
                 section.chroma_line_sign) {
              if (source_row < region.y ||
                  source_row >= region.y + region.height) {
                continue;
              }
              for (int x_sample = 0; x_sample < painted_sample_count;
                   ++x_sample) {
                const std::size_t sample_slot =
                    static_cast<std::size_t>(x_sample);
                const int column = column_map.pixel_x[sample_slot];
                if (column < region.x || column >= region.x + region.width) {
                  continue;
                }
                if (region.u == ChromaLineSignMode::kFollowSwitch) {
                  line_u_axis[sample_slot] = -line_u_axis[sample_slot];
                }
                if (region.v == ChromaLineSignMode::kFollowSwitch) {
                  line_v_axis[sample_slot] = -line_v_axis[sample_slot];
                }
              }
            }
          }
        }

        // A vertically shaped line takes its luma from its row of the
        // filtered plane (built from the same mapping as above).
        if (response_plane != nullptr && painted_sample_count > 0) {
          const int plane_row = source_row - source_frame.active_y;
          std::copy_n(
              response_plane + (static_cast<std::size_t>(plane_row) *
                                static_cast<std::size_t>(response_plane_width)),
              painted_sample_count, line_luma.begin());
        }

        // The line paints its luma once it is complete. The picture response
        // (the source chain) comes before the section's luma bandwidth limit,
        // and the standard's video band limit comes last.
        if (painted_sample_count > 0) {
          const SampleFixed* painted_luma = line_luma.data();
          if (response_horizontal) {
            picture_response->ApplyHorizontal(
                painted_luma, static_cast<std::size_t>(painted_sample_count),
                resources.response_line_luma.data());
            painted_luma = resources.response_line_luma.data();
          }
          if (luma_filter != nullptr) {
            luma_filter->Apply(painted_luma,
                               static_cast<std::size_t>(painted_sample_count),
                               filtered_line_luma.data());
            painted_luma = filtered_line_luma.data();
          }
          // The band limit sees the picture as a run on a blanking-level
          // line, so the edges of the picture against the porches are shaped
          // too and its output reaches reach() samples into either porch. A
          // half-picture line's picture stops at the end of its picture, where
          // its saved blanking tail is restored below.
          const int band_input_count = std::max(
              0, std::min(painted_sample_count, picture_end - painted_start));
          const int reach = resources.band_limiter->reach();
          resources.band_limited_line.resize(
              static_cast<std::size_t>(band_input_count) +
              (2U * static_cast<std::size_t>(reach)));
          resources.band_limiter->Apply(
              painted_luma, static_cast<std::size_t>(band_input_count),
              blanking_fixed, &resources.band_limit_workspace,
              resources.band_limited_line.data());
          const int band_first = painted_start - reach;
          const int write_end =
              std::min(band_first + band_input_count + (2 * reach),
                       (tail_samples > 0) ? picture_end : line_samples);
          // Preserve any sync-domain sample already placed for this line;
          // only paint where the waveform is at or above blanking level.
          for (int position = std::max(0, band_first); position < write_end;
               ++position) {
            SampleFixed& luma_sample =
                y_out[static_cast<std::size_t>(line_base + position)];
            if (luma_sample >= blanking_fixed) {
              luma_sample =
                  resources.band_limited_line[static_cast<std::size_t>(
                      position - band_first)];
            }
          }
        }

        // Restore the placeholders for the tail the loop above did not paint,
        // so the chroma encoder sees neutral pixels there and the accumulate
        // step folds their output onto the line's first sample, exactly as
        // the per-sample skip used to.
        std::fill(active_sample_indices.begin() + painted_sample_count,
                  active_sample_indices.end(), line_base);

        if (secam_encoder != nullptr) {
          std::fill(line_source_samples.begin() + painted_sample_count,
                    line_source_samples.end(), YCbCr444Pixel{});
          // The SECAM encoder emits the whole line from 0H: subcarrier
          // blanking, the undeviated back-porch reference and the
          // frequency-modulated picture chroma. Neutral placeholder pixels in
          // the unpainted tail encode as the undeviated subcarrier.
          secam_encoder->EncodeLine(
              SecamComponentForLine(line.line_number_1based,
                                    secam_frame_parity),
              SecamInitialPhaseRadForLine(line.line_number_1based,
                                          secam_frame_parity),
              line_source_samples, painted_start, line_samples,
              &secam_line_chroma);
          for (int i = 0; i < line_samples; ++i) {
            c_out[static_cast<std::size_t>(line_base + i)] +=
                secam_line_chroma[static_cast<std::size_t>(i)];
          }
        } else {
          std::fill(line_u_axis.begin() + painted_sample_count,
                    line_u_axis.end(), 0);
          std::fill(line_v_axis.begin() + painted_sample_count,
                    line_v_axis.end(), 0);
          chroma_encoder->EncodeAxesFromPhaseStart(
              line_u_axis, line_v_axis, phase_start, &encoded_line_chroma);
          for (int x_sample = 0; x_sample < painted_samples; ++x_sample) {
            c_out[static_cast<std::size_t>(
                active_sample_indices[static_cast<std::size_t>(x_sample)])] +=
                encoded_line_chroma[static_cast<std::size_t>(x_sample)];
          }
        }

        if (tail_samples > 0) {
          std::copy_n(resources.half_picture_luma_tail.begin(), tail_samples,
                      y_out + line_base + picture_end);
          std::copy_n(resources.half_picture_chroma_tail.begin(), tail_samples,
                      c_out + line_base + picture_end);
        }

        if (truth != nullptr) {
          // The truth row is the progressive row the line was drawn from.
          // Y is read back from the painted line (after the picture response
          // and the luma bandwidth limit). Samples past the end of a
          // half-picture line carry no picture and stay zero.
          const int truth_row =
              (2 * field_line) +
              ((line.field_index_1based == upper_field_index_1based) ? 0 : 1);
          const std::size_t row_offset =
              static_cast<std::size_t>(truth_row) *
              static_cast<std::size_t>(active_window_samples);
          // The truth raster is the active window; the painted span may
          // start before it.
          const int truth_samples =
              std::max(0, std::min({active_window_samples,
                                    picture_end - active_window_start,
                                    line_samples - active_window_start}));
          const int truth_slot_offset = active_window_start - painted_start;
          const int truth_line_sample_base = line_base + active_window_start;
          float* const truth_y = truth->y_mv.data() + row_offset;
          for (int x_sample = 0; x_sample < truth_samples; ++x_sample) {
            truth_y[static_cast<std::size_t>(x_sample)] =
                static_cast<float>(SampleFixedToMillivolts(
                    y_out[static_cast<std::size_t>(truth_line_sample_base +
                                                   x_sample)] -
                    blanking_fixed));
          }
          if (secam_encoder != nullptr) {
            // ITU-R BT.1700 Annex 1 Part C Table 4 items 9 and 10c: both
            // colour differences, low-passed exactly as the encoder does
            // before precorrection, on every row; the line transmits only one.
            std::array<std::vector<double>, 2>& colour_difference =
                resources.secam_truth_colour_difference;
            secam_encoder->ColourDifferenceLine(
                SecamLineComponent::kDr, line_source_samples, painted_start,
                line_samples, &colour_difference[0]);
            secam_encoder->ColourDifferenceLine(
                SecamLineComponent::kDb, line_source_samples, painted_start,
                line_samples, &colour_difference[1]);
            float* const truth_dr = truth->dr.data() + row_offset;
            float* const truth_db = truth->db.data() + row_offset;
            for (int x_sample = 0; x_sample < truth_samples; ++x_sample) {
              const std::size_t slot = static_cast<std::size_t>(x_sample);
              const std::size_t line_slot =
                  static_cast<std::size_t>(active_window_start) + slot;
              truth_dr[slot] =
                  static_cast<float>(colour_difference[0][line_slot]);
              truth_db[slot] =
                  static_cast<float>(colour_difference[1][line_slot]);
            }
          } else {
            // U/V are the encoder's filtered axes, exactly as modulated, with
            // the V-switch removed.
            const std::vector<std::int32_t>& filtered_u =
                chroma_encoder->filtered_sin_axis();
            const std::vector<std::int32_t>& filtered_v =
                chroma_encoder->filtered_cos_axis();
            const double u_mv_per_unit = chroma_encoder->sin_scale_mv() /
                                         static_cast<double>(kChromaAxisScale);
            const double v_mv_per_unit = static_cast<double>(v_switch_sign) *
                                         chroma_encoder->cos_scale_mv() /
                                         static_cast<double>(kChromaAxisScale);
            float* const truth_u = truth->u_mv.data() + row_offset;
            float* const truth_v = truth->v_mv.data() + row_offset;
            for (int x_sample = 0; x_sample < truth_samples; ++x_sample) {
              const std::size_t slot = static_cast<std::size_t>(x_sample);
              const int painted_slot = x_sample + truth_slot_offset;
              truth_u[slot] = static_cast<float>(
                  static_cast<double>(
                      filtered_u[static_cast<std::size_t>(painted_slot)]) *
                  u_mv_per_unit);
              truth_v[slot] = static_cast<float>(
                  static_cast<double>(
                      filtered_v[static_cast<std::size_t>(painted_slot)]) *
                  v_mv_per_unit);
            }
          }
        }
      }
    }

    if (secam_encoder != nullptr && resources.secam_field_identification &&
        IsSecamFieldIdentificationLine(line.line_number_1based)) {
      // ITU-R BT.1700 Annex 1 Part C Table 4 item 13 / Figure 16: field
      // identification trapezoids on lines 7-15 and 320-328.
      secam_encoder->EncodeIdentificationLine(
          SecamComponentForLine(line.line_number_1based, secam_frame_parity),
          SecamInitialPhaseRadForLine(line.line_number_1based,
                                      secam_frame_parity),
          line_samples, &secam_line_chroma);
      for (int i = 0; i < line_samples; ++i) {
        c_out[static_cast<std::size_t>(line_base + i)] +=
            secam_line_chroma[static_cast<std::size_t>(i)];
      }
    }

    const RenderedVitsLineMap& phase_vits_lines =
        resources.vits_lines[sequence_phase];
    const auto vits_line = phase_vits_lines.find(line.line_number_1based);
    if (vits_line != phase_vits_lines.end()) {
      const VitsRenderedLine& rendered_line = *vits_line->second;
      for (int sample_offset = 0; sample_offset < line_samples;
           ++sample_offset) {
        const std::size_t frame_sample_index =
            static_cast<std::size_t>(line_base) +
            static_cast<std::size_t>(sample_offset);
        y_out[frame_sample_index] +=
            rendered_line.y_samples_mv[static_cast<std::size_t>(sample_offset)];
        c_out[frame_sample_index] +=
            rendered_line.c_samples_mv[static_cast<std::size_t>(sample_offset)];
      }
    }
  }
}

// Moves a finished frame from its 0H-relative render onto the 4fsc lattice,
// adding each line's pre-0H sync edge into the line before it. Chroma has no
// lead-in and is zero outside its lines.
void GenerationStage::ShiftOntoLattice(SynthesisResources& resources,
                                       SampleFixed* y_frame,
                                       SampleFixed* c_frame) {
  resources.lattice_shifter->Apply(y_frame, resources.blanking_fixed,
                                   resources.sync_lead_in,
                                   &resources.lattice_workspace);
  resources.lattice_shifter->Apply(c_frame, SampleFixed{0}, {},
                                   &resources.lattice_workspace);
}

bool GenerationStage::GenerateFrameBatch(
    const Project& project, const std::vector<FrameScheduleItem>& schedule,
    std::size_t start_frame, std::size_t frame_count,
    std::vector<SampleFixed>* out_y_mv, std::vector<SampleFixed>* out_c_mv,
    std::vector<std::string>* errors) {
  return GenerateFrames(project, schedule, start_frame, frame_count, out_y_mv,
                        out_c_mv, nullptr, errors);
}

bool GenerationStage::GenerateFrameBatchWithTruth(
    const Project& project, const std::vector<FrameScheduleItem>& schedule,
    std::size_t start_frame, std::size_t frame_count,
    std::vector<SampleFixed>* out_y_mv, std::vector<SampleFixed>* out_c_mv,
    std::vector<PictureTruthFrame>* out_truth,
    std::vector<std::string>* errors) {
  if (out_truth == nullptr) {
    return false;
  }
  return GenerateFrames(project, schedule, start_frame, frame_count, out_y_mv,
                        out_c_mv, out_truth, errors);
}

bool GenerationStage::GenerateFrames(
    const Project& project, const std::vector<FrameScheduleItem>& schedule,
    std::size_t start_frame, std::size_t frame_count,
    std::vector<SampleFixed>* out_y_mv, std::vector<SampleFixed>* out_c_mv,
    std::vector<PictureTruthFrame>* out_truth,
    std::vector<std::string>* errors) {
  if (out_y_mv == nullptr || out_c_mv == nullptr || errors == nullptr) {
    return false;
  }

  if (start_frame > schedule.size() ||
      (start_frame + frame_count) > schedule.size()) {
    errors->push_back("Requested frame batch is out of schedule bounds.");
    return false;
  }

  if (frame_count == 0U) {
    out_y_mv->clear();
    out_c_mv->clear();
    if (out_truth != nullptr) {
      out_truth->clear();
    }
    return true;
  }

  // Frame-invariant setup (sampled timing context, chroma encoder, rendered
  // VITS lines, VBI encoders) is built once per worker thread and reused for
  // every frame that worker synthesises.
  // Non-const: the resources are this worker's alone, and the source-column
  // map is updated in place as sections change.
  SynthesisResources* resources = resource_cache_->Acquire(
      project, *vits_definition_provider_, *vits_generator_, errors);
  if (resources == nullptr) {
    return false;
  }

  const generation_detail::SampledSynthesisContext& synth = resources->synth;
  const int frame_samples = synth.frame_samples;
  const Standard video_standard = project.cvbs_presets.video_standard_preset;

  const std::size_t frame_span = static_cast<std::size_t>(frame_samples);
  const std::size_t sample_count = frame_count * frame_span;

  const int active_window_start = resources->active_window_start;
  const int active_window_end = resources->active_window_end;

  // Every sample of every frame is written below — by a template copy or by
  // direct synthesis, both of which fill the whole frame — so the buffers are
  // sized without a value-fill pass. Single-frame requests (the pool and
  // skip paths) defer sizing to the per-frame step: a template hit there
  // copy-assigns the buffers, which avoids zero-filling freshly allocated
  // memory only to overwrite it.
  const bool single_frame_request = frame_count == 1U;
  if (!single_frame_request) {
    out_y_mv->resize(sample_count);
    out_c_mv->resize(sample_count);
  }

  const std::size_t sequence_period =
      ColourSequencePeriodFrames(video_standard);
  const bool with_truth = out_truth != nullptr;
  const PictureTruthLayout& truth_layout = resources->truth_layout;
  if (with_truth) {
    if (truth_layout.rows <= 0) {
      errors->push_back(
          "Truth output is not available for this video standard.");
      return false;
    }
    // Recycled frames keep their plane storage; Reset re-zeroes it.
    out_truth->resize(frame_count);
  }
  const std::size_t template_bytes =
      (frame_span * sizeof(SampleFixed) * 4U) +
      (with_truth ? truth_layout.PlaneSamples() * sizeof(float) * 3U : 0U);

  for (std::size_t local_frame_index = 0; local_frame_index < frame_count;
       ++local_frame_index) {
    const std::size_t global_frame_index = start_frame + local_frame_index;
    const FrameScheduleItem& frame_item = schedule[global_frame_index];
    const Section* section = frame_item.section;
    const int source_frame_index = frame_item.source_frame_index;
    if (section == nullptr) {
      errors->push_back(
          "Internal generation error: null section in frame schedule.");
      return false;
    }

    // The enrichment payload carries the resolved VBI code words and OSD
    // token strings. Hand-built schedules without a payload are accepted only
    // for sections that need neither.
    const FrameEnrichment* enrichment = frame_item.enrichment.get();
    if (enrichment == nullptr) {
      bool has_laserdisc_injection = false;
      for (const Section::LineInjection& injection : section->line_injections) {
        if (Lowercase(injection.type) == "laserdisc") {
          has_laserdisc_injection = true;
          break;
        }
      }
      if (has_laserdisc_injection || !section->osd.overlays.empty()) {
        errors->push_back(
            "Frame schedule item is missing its enrichment payload; build "
            "the schedule with BuildFrameSchedule for sections using "
            "laserdisc line injections or OSD overlays.");
        return false;
      }
    }

    // At the first frame of a section run, ask the frame source to decode the
    // next section's source in the background. Section-start decodes (EXR
    // convert, ffmpeg start-up and seek for a video) otherwise stall every
    // worker at the boundary; the frame source decodes each source under its
    // own lock, so
    // the prefetch overlaps this section's synthesis instead of blocking it.
    if (global_frame_index == 0U ||
        schedule[global_frame_index - 1U].section != section) {
      const auto next = next_section_start_index_.find(section);
      if (next != next_section_start_index_.end() &&
          next->second < schedule.size()) {
        const FrameScheduleItem& next_item = schedule[next->second];
        if (next_item.section != nullptr &&
            next_item.section->source != section->source) {
          progressive_source_->PrefetchSection(
              *next_item.section, next_item.source_frame_index, video_standard);
        }
      }
    }

    if (logger_ != nullptr && schedule.size() <= 120U) {
      logger_->Trace("Generating frame " +
                     std::to_string(global_frame_index + 1U) + " of " +
                     std::to_string(schedule.size()) + " from section '" +
                     section->name + "' (" + section->type + ").");
    }

    // A video-cadence frame shows one source frame in both fields; a 2:3
    // pulldown frame can show a different film frame in each.
    const bool pulldown =
        section->cadence.pattern == CadencePattern::kPulldown23;
    const std::array<int, 2> field_source_frames = {
        source_frame_index, pulldown ? frame_item.fields[1].source_frame_index
                                     : source_frame_index};

    // Shared, immutable decoded source images: delivery is a reference count,
    // not a per-frame copy of the ~2.4 MiB raster.
    std::array<std::shared_ptr<const FrameSourceImage>, 2> field_images;
    for (std::size_t field = 0; field < field_images.size(); ++field) {
      if (field > 0U && field_source_frames[field] == field_source_frames[0]) {
        field_images[field] = field_images[0];
        continue;
      }
      std::string frame_error;
      const bool generated = progressive_source_->GenerateFrame(
          *section, field_source_frames[field],
          project.cvbs_presets.video_standard_preset, &field_images[field],
          &frame_error);
      if (!generated || field_images[field] == nullptr) {
        errors->push_back(frame_error.empty()
                              ? "Unable to generate frame-based source data."
                              : frame_error);
        return false;
      }
    }
    // laserdisc.channel.field2_offset misregisters field 2 in the picture
    // domain: field 2 reads its rows from an offset copy of its source. The
    // offset is in 4fsc samples across the active window and in frame lines,
    // so it converts to source pixels and rows here.
    const Field2OffsetParameters& field2_offset =
        project.laserdisc.channel.field2_offset;
    if (project.laserdisc.channel.enabled && field2_offset.enabled &&
        (field2_offset.x_samples != 0.0 || field2_offset.y_lines != 0.0)) {
      const FrameSourceImage& field2_source = *field_images[1];
      const double dx_pixels =
          field2_offset.x_samples *
          static_cast<double>(field2_source.active_width) /
          static_cast<double>(resources->active_window_samples);
      field_images[1] = std::make_shared<const FrameSourceImage>(
          OffsetSourceImage(field2_source, dx_pixels, field2_offset.y_lines));
    }
    const std::array<const FrameSourceImage*, 2> field_sources = {
        field_images[0].get(), field_images[1].get()};

    const int local_frame_base =
        static_cast<int>(local_frame_index * frame_span);
    // disc_frame_index represents (PN - 1) for the current frame, anchoring
    // colour-subcarrier phase and pilot-burst phase to the disc picture
    // number. Resolved during the BuildFrameSchedule enrichment pass; for
    // hand-built schedules without a payload, fall back to the schedule
    // position (or the picture number when populated).
    const std::size_t disc_frame_index =
        (enrichment != nullptr) ? enrichment->disc_frame_index
                                : ((frame_item.disc_picture_number > 0)
                                       ? static_cast<std::size_t>(
                                             frame_item.disc_picture_number - 1)
                                       : global_frame_index);
    // The clean frame depends on the disc frame index only through this
    // residue (see ColourSequencePeriodFrames), so the reduction is exact.
    const std::size_t sequence_phase = disc_frame_index % sequence_period;

    // A still source delivers the same image for every schedule position, so
    // its schedule indices collapse onto one cached identity per phase.
    const std::array<int, 2> source_frame_identity =
        SourceIgnoresFrameIndex(section->source) ? std::array<int, 2>{0, 0}
                                                 : field_source_frames;

    const std::shared_ptr<const FrameTemplate> frame_template =
        template_cache_->Acquire(
            project, *section, source_frame_identity, sequence_phase,
            with_truth, template_bytes, [&](FrameTemplate* out) {
              out->y_mv.resize(frame_span);
              out->c_mv.resize(frame_span);
              PictureTruthFrame* truth = nullptr;
              if (with_truth) {
                out->truth.Reset(truth_layout);
                truth = &out->truth;
              }
              SynthesiseTemplate(*resources, *section, field_sources,
                                 sequence_phase, out->y_mv.data(),
                                 out->c_mv.data(), truth);
              out->y_lattice_mv = out->y_mv;
              out->c_lattice_mv = out->c_mv;
              ShiftOntoLattice(*resources, out->y_lattice_mv.data(),
                               out->c_lattice_mv.data());
            });
    PictureTruthFrame* const frame_truth =
        with_truth ? &(*out_truth)[local_frame_index] : nullptr;
    // VBI code words and OSD text are drawn onto the clean frame's
    // 0H-relative render, before the frame is delayed onto the 4fsc lattice.
    const bool patched =
        (enrichment != nullptr && !enrichment->vbi_lines.empty()) ||
        !section->osd.overlays.empty();
    if (frame_template != nullptr) {
      // Cached clean frame: delivery is a copy, no line-loop work. An
      // unpatched frame is the template's lattice planes as they stand.
      const std::vector<SampleFixed>& y_source =
          patched ? frame_template->y_mv : frame_template->y_lattice_mv;
      const std::vector<SampleFixed>& c_source =
          patched ? frame_template->c_mv : frame_template->c_lattice_mv;
      if (single_frame_request) {
        // Copy-assignment writes each destination sample exactly once,
        // avoiding the zero-fill a resize of a fresh buffer would perform
        // before the copy overwrote it.
        *out_y_mv = y_source;
        *out_c_mv = c_source;
      } else {
        std::copy(y_source.begin(), y_source.end(),
                  out_y_mv->data() + local_frame_base);
        std::copy(c_source.begin(), c_source.end(),
                  out_c_mv->data() + local_frame_base);
      }
      if (frame_truth != nullptr) {
        *frame_truth = frame_template->truth;
      }
    } else {
      // Cache disabled or full: synthesise the clean frame in place.
      if (single_frame_request) {
        out_y_mv->resize(sample_count);
        out_c_mv->resize(sample_count);
      }
      if (frame_truth != nullptr) {
        frame_truth->Reset(truth_layout);
      }
      SynthesiseTemplate(*resources, *section, field_sources, sequence_phase,
                         out_y_mv->data() + local_frame_base,
                         out_c_mv->data() + local_frame_base, frame_truth);
    }

    // Biphase/FM codes and OSD text are placed by storage-line offset, which
    // is right here: the frame is still its 0H-relative render, and the
    // lattice shift below delays them with their lines.
    if (enrichment != nullptr) {
      resources->vbi_renderer->Render(
          *enrichment, out_y_mv, local_frame_base, synth.line_sample_offsets,
          synth.line_sample_counts, active_window_end);
    }

    if (!section->osd.overlays.empty()) {
      // Non-null and correctly sized: enforced by the enrichment guard above
      // and the BuildFrameSchedule enrichment pass.
      const std::array<std::vector<std::string>, 2>& field_texts =
          enrichment->field_osd_texts;
      // The project's levels, so NTSC/PAL-M black follows
      // ntsc_black_setup_ire like the picture's black does.
      const SignalLevels osd_levels = GetSignalLevels(project.cvbs_presets);
      // SECAM text keeps the undeviated subcarrier rather than blanking it.
      const std::vector<const SampleFixed*>* neutral_chroma_lines =
          resources->secam_encoder != nullptr
              ? &resources->secam_neutral_chroma_lines[sequence_phase % 2U]
              : nullptr;
      const int field1_start = synth.active.first_active_line_field1 - 1;
      const int field1_end = field1_start + synth.active.active_lines_per_field;
      osd_renderer_.Render(section->osd, field_texts[0], out_y_mv, out_c_mv,
                           local_frame_base, synth.line_sample_offsets,
                           field1_start, field1_end, active_window_start,
                           active_window_end, osd_levels, neutral_chroma_lines,
                           resources->band_limiter.get());
      const int field2_start = synth.active.first_active_line_field2 - 1;
      int field2_end = field2_start + synth.active.active_lines_per_field;
      // Text is not drawn on a closing half-picture line: its second half
      // carries the first equalizing pulse.
      if (synth.active.half_picture_line == field2_end) {
        --field2_end;
      }
      osd_renderer_.Render(section->osd, field_texts[1], out_y_mv, out_c_mv,
                           local_frame_base, synth.line_sample_offsets,
                           field2_start, field2_end, active_window_start,
                           active_window_end, osd_levels, neutral_chroma_lines,
                           resources->band_limiter.get());
    }

    // Every line is complete in its 0H-relative render: move the frame onto
    // the 4fsc lattice. A frame synthesised in place is delayed whole; a
    // patched template frame starts from the template's lattice planes and
    // re-delays only the lines the patches changed, which gives the same
    // samples.
    SampleFixed* const y_frame = out_y_mv->data() + local_frame_base;
    SampleFixed* const c_frame = out_c_mv->data() + local_frame_base;
    if (frame_template == nullptr) {
      ShiftOntoLattice(*resources, y_frame, c_frame);
    } else if (patched) {
      std::vector<SampleFixed>& render = resources->patched_render;
      const LatticeLineShifter& shifter = *resources->lattice_shifter;
      render.assign(y_frame, y_frame + frame_span);
      std::copy(frame_template->y_lattice_mv.begin(),
                frame_template->y_lattice_mv.end(), y_frame);
      shifter.Update(frame_template->y_mv.data(), render.data(), y_frame,
                     resources->blanking_fixed, resources->sync_lead_in,
                     &resources->lattice_workspace);
      render.assign(c_frame, c_frame + frame_span);
      std::copy(frame_template->c_lattice_mv.begin(),
                frame_template->c_lattice_mv.end(), c_frame);
      shifter.Update(frame_template->c_mv.data(), render.data(), c_frame,
                     SampleFixed{0}, {}, &resources->lattice_workspace);
    }
  }

  return true;
}

bool GenerationStage::Generate(const Project& project,
                               std::vector<SampleFixed>* out_y_mv,
                               std::vector<SampleFixed>* out_c_mv,
                               std::vector<std::string>* errors) {
  if (out_y_mv == nullptr || out_c_mv == nullptr || errors == nullptr) {
    return false;
  }

  if (logger_ != nullptr) {
    logger_->Debug("Generating full frame buffer for " +
                   std::to_string(project.sections.size()) + " section(s).");
  }

  std::vector<FrameScheduleItem> schedule;
  if (!BuildFrameSchedule(project, &schedule, errors)) {
    return false;
  }

  if (!GenerateFrameBatch(project, schedule, 0, schedule.size(), out_y_mv,
                          out_c_mv, errors)) {
    return false;
  }

  if (logger_ != nullptr) {
    logger_->Info("Generated " + std::to_string(schedule.size()) +
                  " frame(s) of signal data.");
  }

  return true;
}

}  // namespace videosynth
