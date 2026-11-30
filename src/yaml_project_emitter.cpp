/*
 * File:        yaml_project_emitter.cpp
 * Module:      yaml_project_emitter
 * Purpose:     Serialises project models back to YAML project files.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Simon Inns
 */

#include "videosynth/yaml_project_emitter.h"

#include <yaml-cpp/yaml.h>

#include <fstream>
#include <limits>
#include <utility>
#include <vector>

#include "videosynth/biphase_types.h"

namespace videosynth {

namespace {

// Defaults mirrored from the parser (yaml_project_parser.cpp) and model.h.
// A field equal to its parse-time default is omitted so emitted files stay
// minimal; re-parsing restores the identical value.
constexpr int kDefaultOverlayScale = 1;
constexpr OsdFgLevel kDefaultOverlayFgLevel = OsdFgLevel::kWhite;
constexpr OsdBgLevel kDefaultOverlayBgLevel = OsdBgLevel::kTransparent;
constexpr double kDefaultAudioFrequencyHz = 1000.0;
constexpr double kDefaultAudioAmplitude = 0.5;

void EmitProjectBlock(YAML::Emitter& out, const Project& project) {
  if (project.name.empty() && project.version.empty() &&
      project.description.empty()) {
    return;
  }

  out << YAML::Key << "project" << YAML::Value << YAML::BeginMap;
  if (!project.name.empty()) {
    out << YAML::Key << "name" << YAML::Value << project.name;
  }
  if (!project.version.empty()) {
    out << YAML::Key << "version" << YAML::Value << project.version;
  }
  if (!project.description.empty()) {
    out << YAML::Key << "description" << YAML::Value << project.description;
  }
  out << YAML::EndMap;
}

void EmitCvbsPresets(YAML::Emitter& out, const CvbsPresets& presets) {
  out << YAML::Key << "cvbs_presets" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "video_standard_preset" << YAML::Value
      << StandardToString(presets.video_standard_preset);
  out << YAML::Key << "sample_encoding_preset" << YAML::Value
      << presets.sample_encoding_preset;
  out << YAML::Key << "signal_state_preset" << YAML::Value
      << presets.signal_state_preset;
  if (presets.ntsc_black_setup_ire_specified) {
    out << YAML::Key << "ntsc_black_setup_ire" << YAML::Value
        << presets.ntsc_black_setup_ire;
  }
  if (!presets.secam_field_identification) {
    out << YAML::Key << "secam_field_identification" << YAML::Value << false;
  }
  out << YAML::EndMap;
}

// Emits the project-wide `line_injections:` block (the VITS test-signal set
// and its placement). Omitted entirely when neither is configured.
void EmitProjectLineInjections(YAML::Emitter& out,
                               const ProjectLineInjections& line_injections) {
  if (line_injections.vits.empty() &&
      line_injections.placement == VitsPlacement::kStandard) {
    return;
  }

  out << YAML::Key << "line_injections" << YAML::Value << YAML::BeginMap;
  // Emitted only when non-default so standard-placement projects keep their
  // existing serialisation.
  if (line_injections.placement != VitsPlacement::kStandard) {
    out << YAML::Key << "placement" << YAML::Value
        << VitsPlacementToString(line_injections.placement);
  }
  if (!line_injections.vits.empty()) {
    out << YAML::Key << "vits" << YAML::Value << YAML::BeginSeq;
    for (const VitsInjection& vits : line_injections.vits) {
      out << YAML::BeginMap;
      out << YAML::Key << "vits_type" << YAML::Value << vits.vits_type;
      if (!vits.target_lines.empty()) {
        out << YAML::Key << "target_lines" << YAML::Value << YAML::Flow
            << vits.target_lines;
      }
      out << YAML::EndMap;
    }
    out << YAML::EndSeq;
  }
  out << YAML::EndMap;
}

void EmitOutputTargets(YAML::Emitter& out, const OutputTargets& output) {
  out << YAML::Key << "output" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "video_path" << YAML::Value << output.video_path;
  // metadata_path is not emitted: the metadata sidecar is always colocated with
  // the video output and derived from it on load.
  if (output.signal_type != "composite") {
    out << YAML::Key << "signal_type" << YAML::Value << output.signal_type;
  }
  if (output.truth) {
    out << YAML::Key << "truth" << YAML::Value << true;
  }
  if (output.audio_container == AudioContainerMode::kRf64) {
    out << YAML::Key << "audio_container" << YAML::Value << "rf64";
  }
  out << YAML::EndMap;
}

void EmitChannel(YAML::Emitter& out, const ChannelParameters& channel) {
  if (!channel.enabled) {
    return;
  }
  out << YAML::Key << "channel" << YAML::Value << YAML::BeginMap;
  // The block must set at least one key, so a zero offset is written when
  // nothing else is.
  if (channel.timing_offset_samples != 0.0 || !channel.edge_smear.enabled) {
    out << YAML::Key << "timing_offset_samples" << YAML::Value
        << channel.timing_offset_samples;
  }
  if (channel.edge_smear.enabled) {
    out << YAML::Key << "edge_smear" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "fraction" << YAML::Value
        << channel.edge_smear.fraction;
    out << YAML::Key << "tau_samples" << YAML::Value
        << channel.edge_smear.tau_samples;
    out << YAML::EndMap;
  }
  out << YAML::EndMap;
}

template <typename Point, typename Fields>
void EmitPointPairs(YAML::Emitter& out, const char* key,
                    const std::vector<Point>& points, Fields fields) {
  out << YAML::Key << key << YAML::Value << YAML::BeginSeq;
  for (const Point& point : points) {
    const auto [x, y] = fields(point);
    out << YAML::Flow << YAML::BeginSeq << x << y << YAML::EndSeq;
  }
  out << YAML::EndSeq;
}

std::pair<double, double> ResponseFields(const NoiseSpectrumPoint& point) {
  return {point.frequency_mhz, point.relative_db};
}

void EmitLaserdiscChannel(YAML::Emitter& out,
                          const LaserdiscChannelParameters& channel) {
  if (!channel.enabled) {
    return;
  }
  out << YAML::Key << "channel" << YAML::Value << YAML::BeginMap;
  if (channel.fm_beat.enabled) {
    out << YAML::Key << "fm_beat" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "carrier_black_hz" << YAML::Value
        << channel.fm_beat.carrier_black_hz;
    out << YAML::Key << "level_db" << YAML::Value << channel.fm_beat.level_db;
    out << YAML::EndMap;
  }
  const GroupDelayParameters& group_delay = channel.group_delay;
  if (group_delay.enabled) {
    out << YAML::Key << "group_delay" << YAML::Value << YAML::BeginMap;
    if (group_delay.preset == GroupDelayPreset::kIec60856Nominal) {
      out << YAML::Key << "preset" << YAML::Value << "iec60856_nominal";
    } else {
      EmitPointPairs(out, "points_ns", group_delay.points_ns,
                     [](const GroupDelayPoint& point) {
                       return std::pair{point.frequency_mhz, point.delay_ns};
                     });
    }
    out << YAML::Key << "scale" << YAML::Value << group_delay.scale;
    out << YAML::EndMap;
  }
  if (!channel.response_db.empty()) {
    EmitPointPairs(out, "response_db", channel.response_db, ResponseFields);
  }
  if (!channel.response_by_picture.empty()) {
    out << YAML::Key << "response_by_picture" << YAML::Value << YAML::BeginSeq;
    for (const ResponseByPictureEntry& entry : channel.response_by_picture) {
      out << YAML::BeginMap;
      out << YAML::Key << "picture" << YAML::Value << entry.picture;
      EmitPointPairs(out, "response_db", entry.response_db, ResponseFields);
      out << YAML::EndMap;
    }
    out << YAML::EndSeq;
  }
  if (channel.field2_offset.enabled) {
    out << YAML::Key << "field2_offset" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "x_samples" << YAML::Value
        << channel.field2_offset.x_samples;
    out << YAML::Key << "y_lines" << YAML::Value
        << channel.field2_offset.y_lines;
    out << YAML::EndMap;
  }
  out << YAML::EndMap;
}

// Emits the project-wide `laserdisc:` block. The block must set at least one
// key, so a laserdisc project with nothing else configured is written with
// pilot_burst (PAL) or vbi_burst (other standards) false.
void EmitLaserdisc(YAML::Emitter& out, const LaserdiscParameters& laserdisc,
                   Standard standard) {
  if (!LaserdiscBlockPresent(laserdisc)) {
    return;
  }
  out << YAML::Key << "laserdisc" << YAML::Value << YAML::BeginMap;
  if (!laserdisc.disc_type.empty()) {
    out << YAML::Key << "disc_type" << YAML::Value << laserdisc.disc_type;
  }
  const bool empty = laserdisc.disc_type.empty() && !laserdisc.pilot_burst &&
                     !laserdisc.vbi_burst && !laserdisc.efm_audio.enabled &&
                     !laserdisc.efm_data.enabled && !laserdisc.channel.enabled;
  if (laserdisc.pilot_burst || (empty && standard == Standard::kPal)) {
    out << YAML::Key << "pilot_burst" << YAML::Value << laserdisc.pilot_burst;
  }
  if (laserdisc.vbi_burst || (empty && standard != Standard::kPal)) {
    out << YAML::Key << "vbi_burst" << YAML::Value << laserdisc.vbi_burst;
  }
  if (laserdisc.efm_audio.enabled) {
    out << YAML::Key << "efm_audio" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "pair" << YAML::Value << laserdisc.efm_audio.pair;
    if (laserdisc.efm_audio.sound == EfmAudioSound::kBilingual) {
      out << YAML::Key << "sound" << YAML::Value << "bilingual";
    }
    out << YAML::EndMap;
  }
  if (laserdisc.efm_data.enabled) {
    const EfmDataOutput& efm_data = laserdisc.efm_data;
    out << YAML::Key << "efm_data" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "image" << YAML::Value << efm_data.image;
    if (efm_data.first_address != 0) {
      out << YAML::Key << "first_address" << YAML::Value
          << efm_data.first_address;
    }
    if (efm_data.picture_offset_sectors !=
        kEfmDataDefaultPictureOffsetSectors) {
      out << YAML::Key << "picture_offset_sectors" << YAML::Value
          << efm_data.picture_offset_sectors;
    }
    if (efm_data.q_control != EfmDataQControl::kData) {
      out << YAML::Key << "q_control" << YAML::Value
          << (efm_data.q_control == EfmDataQControl::kAudio
                  ? "audio"
                  : "data_copy_permitted");
    }
    if (efm_data.q_mode != kEfmDataQModeLaserdisc) {
      out << YAML::Key << "q_mode" << YAML::Value << efm_data.q_mode;
    }
    out << YAML::EndMap;
  }
  EmitLaserdiscChannel(out, laserdisc.channel);
  out << YAML::EndMap;
}

void EmitChromaError(YAML::Emitter& out,
                     const ChromaErrorParameters& chroma_error) {
  if (!chroma_error.enabled) {
    return;
  }
  out << YAML::Key << "chroma_error" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "gain" << YAML::Value << chroma_error.gain;
  out << YAML::Key << "phase_deg" << YAML::Value << chroma_error.phase_deg;
  const ChromaJitterParameters& jitter = chroma_error.line_jitter;
  if (jitter.enabled) {
    out << YAML::Key << "line_jitter" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "phase_deg" << YAML::Value << jitter.phase_deg;
    out << YAML::Key << "gain" << YAML::Value << jitter.gain;
    if (jitter.seed_specified) {
      out << YAML::Key << "seed" << YAML::Value << jitter.seed;
    }
    out << YAML::EndMap;
  }
  const DifferentialParameters& differential = chroma_error.differential;
  if (differential.enabled) {
    const auto fields = [](const LevelCurvePoint& point) {
      return std::pair{point.level_ire, point.value};
    };
    out << YAML::Key << "differential" << YAML::Value << YAML::BeginMap;
    if (!differential.gain.empty()) {
      EmitPointPairs(out, "gain", differential.gain, fields);
    }
    if (!differential.phase_deg.empty()) {
      EmitPointPairs(out, "phase_deg", differential.phase_deg, fields);
    }
    out << YAML::EndMap;
  }
  const CrosstalkParameters& crosstalk = chroma_error.crosstalk;
  if (crosstalk.enabled) {
    out << YAML::Key << "crosstalk" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "v_to_u" << YAML::Value << crosstalk.v_to_u;
    out << YAML::Key << "u_to_v" << YAML::Value << crosstalk.u_to_v;
    if (crosstalk.alternate_with_switch) {
      out << YAML::Key << "alternate_with_switch" << YAML::Value << true;
    }
    out << YAML::EndMap;
  }
  if (chroma_error.include_burst) {
    out << YAML::Key << "include_burst" << YAML::Value << true;
  }
  out << YAML::EndMap;
}

void EmitLineTimingLayer(YAML::Emitter& out, const LineTimingLayer& layer) {
  out << YAML::Key << "line_ns" << YAML::Value << layer.line_ns;
  out << YAML::Key << "line_correlation" << YAML::Value
      << layer.line_correlation;
  out << YAML::Key << "field_ns" << YAML::Value << layer.field_ns;
  out << YAML::Key << "slope_ns" << YAML::Value << layer.slope_ns;
  if (layer.seed_specified) {
    out << YAML::Key << "seed" << YAML::Value << layer.seed;
  }
}

void EmitLineTiming(YAML::Emitter& out,
                    const LineTimingParameters& line_timing) {
  if (!line_timing.enabled) {
    return;
  }
  out << YAML::Key << "line_timing" << YAML::Value << YAML::BeginMap;
  // A block declares at least one layer, so a block with neither present
  // writes the (zero) capture figures rather than an empty map.
  if (line_timing.capture.enabled || !line_timing.shared.enabled) {
    EmitLineTimingLayer(out, line_timing.capture);
  }
  if (line_timing.include_burst) {
    out << YAML::Key << "include_burst" << YAML::Value << true;
  }
  if (line_timing.shared.enabled) {
    out << YAML::Key << "shared" << YAML::Value << YAML::BeginMap;
    EmitLineTimingLayer(out, line_timing.shared);
    out << YAML::EndMap;
  }
  out << YAML::EndMap;
}

void EmitLineInjectionCode(YAML::Emitter& out,
                           const Section::LineInjectionCode& code) {
  out << YAML::BeginMap;
  out << YAML::Key << "code_type" << YAML::Value << code.code_type;
  if (code.start_value_specified) {
    out << YAML::Key << "start_value" << YAML::Value << code.start_value;
  }
  if (code.chapter_specified) {
    out << YAML::Key << "chapter" << YAML::Value << code.chapter;
  }
  if (code.programme_status_specified) {
    out << YAML::Key << "programme_status" << YAML::Value
        << code.programme_status;
  }
  if (code.users_code_specified) {
    out << YAML::Key << "users_code" << YAML::Value << code.users_code;
  }
  out << YAML::EndMap;
}

// Emits the section's `laserdisc:` block: its disc area and the codes of its
// laserdisc line injection.
void EmitSectionLaserdisc(YAML::Emitter& out, const Section& section) {
  bool has_codes = false;
  for (const Section::LineInjection& injection : section.line_injections) {
    has_codes = has_codes || injection.type == "laserdisc";
  }
  if (section.section_type == SectionType::kUnknown && !has_codes &&
      !section.carries_efm_data) {
    return;
  }
  out << YAML::Key << "laserdisc" << YAML::Value << YAML::BeginMap;
  if (section.section_type != SectionType::kUnknown) {
    out << YAML::Key << "area" << YAML::Value
        << SectionTypeToString(section.section_type);
  }
  if (has_codes) {
    out << YAML::Key << "codes" << YAML::Value << YAML::BeginSeq;
    for (const Section::LineInjection& injection : section.line_injections) {
      if (injection.type != "laserdisc") {
        continue;
      }
      for (const Section::LineInjectionCode& code : injection.codes) {
        EmitLineInjectionCode(out, code);
      }
    }
    out << YAML::EndSeq;
  }
  if (section.carries_efm_data) {
    out << YAML::Key << "efm_data" << YAML::Value << YAML::Flow
        << YAML::BeginMap << YAML::EndMap;
  }
  out << YAML::EndMap;
}

// Emits the section's remaining (non-laserdisc) line injections.
void EmitLineInjections(YAML::Emitter& out, const Section& section) {
  bool any = false;
  for (const Section::LineInjection& injection : section.line_injections) {
    any = any || injection.type != "laserdisc";
  }
  if (!any) {
    return;
  }

  out << YAML::Key << "line_injections" << YAML::Value << YAML::BeginSeq;
  for (const Section::LineInjection& injection : section.line_injections) {
    if (injection.type == "laserdisc") {
      continue;
    }
    out << YAML::BeginMap;
    out << YAML::Key << "type" << YAML::Value << injection.type;
    if (!injection.target_lines.empty()) {
      out << YAML::Key << "target_lines" << YAML::Value << YAML::Flow
          << injection.target_lines;
    }
    out << YAML::EndMap;
  }
  out << YAML::EndSeq;
}

void EmitNoiseSpectrum(YAML::Emitter& out, const char* key,
                       const std::vector<NoiseSpectrumPoint>& spectrum) {
  if (spectrum.empty()) {
    return;
  }
  out << YAML::Key << key << YAML::Value << YAML::BeginSeq;
  for (const NoiseSpectrumPoint& point : spectrum) {
    out << YAML::Flow << YAML::BeginSeq << point.frequency_mhz
        << point.relative_db << YAML::EndSeq;
  }
  out << YAML::EndSeq;
}

void EmitNoise(YAML::Emitter& out, const NoiseParameters& noise) {
  // The block exists when either layer is present (noise_db was given) or a
  // bare seed was specified; every state must survive the round-trip.
  if (!noise.enabled && !noise.noise_seed_specified && !noise.shared.enabled) {
    return;
  }

  out << YAML::Key << "noise" << YAML::Value << YAML::BeginMap;
  if (noise.enabled) {
    out << YAML::Key << "noise_db" << YAML::Value << noise.noise_db;
    if (noise.noise_spread_db != 0.0) {
      out << YAML::Key << "noise_spread_db" << YAML::Value
          << noise.noise_spread_db;
    }
  }
  if (noise.noise_seed_specified) {
    out << YAML::Key << "noise_seed" << YAML::Value << noise.noise_seed;
  }
  if (noise.enabled) {
    EmitNoiseSpectrum(out, "spectrum", noise.spectrum);
    EmitNoiseSpectrum(out, "spread_spectrum", noise.spread_spectrum);
  }
  if (noise.shared.enabled) {
    out << YAML::Key << "shared" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "noise_db" << YAML::Value << noise.shared.noise_db;
    if (noise.shared.noise_seed_specified) {
      out << YAML::Key << "noise_seed" << YAML::Value
          << noise.shared.noise_seed;
    }
    EmitNoiseSpectrum(out, "spectrum", noise.shared.spectrum);
    const SharedNoiseLevelTerm& term = noise.shared.level_term;
    if (term.enabled) {
      out << YAML::Key << "level_term" << YAML::Value << YAML::BeginMap;
      out << YAML::Key << "noise_db" << YAML::Value << term.noise_db;
      out << YAML::Key << "level_db" << YAML::Value << YAML::BeginSeq;
      for (const NoiseLevelPoint& point : term.level_db) {
        out << YAML::Flow << YAML::BeginSeq << point.level_mv
            << point.relative_db << YAML::EndSeq;
      }
      out << YAML::EndSeq;
      EmitNoiseSpectrum(out, "spectrum", term.spectrum);
      out << YAML::EndMap;
    }
    out << YAML::EndMap;
  }
  out << YAML::EndMap;
}

// Writes `cadence:` unless it is the native video default. `pattern` is
// always double-quoted: "2:3" unquoted is a sexagesimal integer to YAML 1.1
// readers such as PyYAML.
void EmitCadence(YAML::Emitter& out, const CadenceParameters& cadence) {
  const bool emit_phase =
      cadence.phase_specified || cadence.phase != CadencePhase::kA;
  const bool emit_continuity =
      cadence.continuity != CadenceContinuity::kRestart;
  if (cadence.pattern == CadencePattern::kVideo && !emit_phase &&
      !emit_continuity) {
    return;
  }
  out << YAML::Key << "cadence" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "pattern" << YAML::Value << YAML::DoubleQuoted
      << (cadence.pattern == CadencePattern::kPulldown23 ? "2:3" : "video");
  if (emit_phase) {
    const char* phase = "A";
    switch (cadence.phase) {
      case CadencePhase::kA:
        phase = "A";
        break;
      case CadencePhase::kB:
        phase = "B";
        break;
      case CadencePhase::kC:
        phase = "C";
        break;
      case CadencePhase::kD:
        phase = "D";
        break;
    }
    out << YAML::Key << "phase" << YAML::Value << phase;
  }
  if (emit_continuity) {
    out << YAML::Key << "continuity" << YAML::Value << "continue";
  }
  out << YAML::EndMap;
}

void EmitLumaBandwidth(YAML::Emitter& out,
                       const LumaBandwidthParameters& luma_bandwidth) {
  if (!luma_bandwidth.enabled) {
    return;
  }
  out << YAML::Key << "luma_bandwidth" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "cutoff_mhz" << YAML::Value << luma_bandwidth.cutoff_mhz;
  if (luma_bandwidth.transition_mhz != kLumaBandwidthTransitionDefaultMhz) {
    out << YAML::Key << "transition_mhz" << YAML::Value
        << luma_bandwidth.transition_mhz;
  }
  out << YAML::EndMap;
}

std::pair<double, double> VerticalResponseFields(
    const VerticalResponsePoint& point) {
  return {point.cycles_per_row, point.relative_db};
}

// Writes `picture_response:` as the preset name, or as its curves.
void EmitPictureResponse(YAML::Emitter& out,
                         const PictureResponseParameters& response) {
  if (!response.enabled) {
    return;
  }
  out << YAML::Key << "picture_response" << YAML::Value;
  if (response.preset == PictureResponsePreset::kDomesday) {
    out << "domesday";
    return;
  }
  out << YAML::BeginMap;
  if (!response.horizontal_db.empty()) {
    EmitPointPairs(out, "horizontal_db", response.horizontal_db,
                   ResponseFields);
  }
  if (!response.vertical_db.empty()) {
    EmitPointPairs(out, "vertical_db", response.vertical_db,
                   VerticalResponseFields);
  }
  out << YAML::EndMap;
}

// Writes `horizontal_resample:` unless it is the nearest-pixel default.
void EmitHorizontalResample(YAML::Emitter& out, HorizontalResample resample) {
  if (resample == HorizontalResample::kNearest) {
    return;
  }
  out << YAML::Key << "horizontal_resample" << YAML::Value << "bandlimited";
}

// Writes `horizontal_mapping:` unless it is the active-window default.
void EmitHorizontalMapping(YAML::Emitter& out, HorizontalMapping mapping) {
  if (mapping == HorizontalMapping::kActiveWindow) {
    return;
  }
  out << YAML::Key << "horizontal_mapping" << YAML::Value << "bt601";
}

// Writes `active_extent:` unless it is the window default.
void EmitActiveExtent(YAML::Emitter& out, ActiveExtent extent) {
  if (extent == ActiveExtent::kWindow) {
    return;
  }
  out << YAML::Key << "active_extent" << YAML::Value << "source";
}

// Writes `chroma_line_sign:`; a component left normal is omitted.
void EmitChromaLineSign(YAML::Emitter& out,
                        const std::vector<ChromaLineSignRegion>& regions) {
  if (regions.empty()) {
    return;
  }
  out << YAML::Key << "chroma_line_sign" << YAML::Value << YAML::BeginSeq;
  for (const ChromaLineSignRegion& region : regions) {
    out << YAML::BeginMap;
    out << YAML::Key << "region" << YAML::Value << YAML::Flow << YAML::BeginMap;
    out << YAML::Key << "x" << YAML::Value << region.x;
    out << YAML::Key << "y" << YAML::Value << region.y;
    out << YAML::Key << "width" << YAML::Value << region.width;
    out << YAML::Key << "height" << YAML::Value << region.height;
    out << YAML::EndMap;
    if (region.u == ChromaLineSignMode::kFollowSwitch) {
      out << YAML::Key << "u" << YAML::Value << "follow_switch";
    }
    if (region.v == ChromaLineSignMode::kFollowSwitch) {
      out << YAML::Key << "v" << YAML::Value << "follow_switch";
    }
    out << YAML::EndMap;
  }
  out << YAML::EndSeq;
}

template <typename DropoutBlock>
void EmitDropoutBlock(YAML::Emitter& out, const char* key,
                      const DropoutBlock& block) {
  if (block.scale <= 0 && !block.seed_specified) {
    return;
  }

  out << YAML::Key << key << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "scale" << YAML::Value << block.scale;
  if (block.seed_specified) {
    out << YAML::Key << "seed" << YAML::Value << block.seed;
  }
  if (!block.flagged) {
    out << YAML::Key << "flagged" << YAML::Value << false;
  }
  if (block.anchor == DropoutAnchor::kDisc) {
    out << YAML::Key << "anchor" << YAML::Value << "disc";
  }
  out << YAML::EndMap;
}

void EmitDropouts(YAML::Emitter& out, const DropoutParameters& dropouts) {
  const bool has_random =
      dropouts.random.scale > 0 || dropouts.random.seed_specified;
  const bool has_scratch =
      dropouts.scratch.scale > 0 || dropouts.scratch.seed_specified;
  if (!has_random && !has_scratch) {
    return;
  }

  out << YAML::Key << "dropouts" << YAML::Value << YAML::BeginMap;
  EmitDropoutBlock(out, "random", dropouts.random);
  EmitDropoutBlock(out, "scratch", dropouts.scratch);
  out << YAML::EndMap;
}

void EmitOsd(YAML::Emitter& out, const OsdConfig& osd) {
  if (osd.overlays.empty()) {
    return;
  }

  out << YAML::Key << "osd" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "overlays" << YAML::Value << YAML::BeginSeq;
  for (const OsdOverlay& overlay : osd.overlays) {
    out << YAML::BeginMap;
    out << YAML::Key << "text" << YAML::Value << overlay.text;
    if (overlay.x != 0) {
      out << YAML::Key << "x" << YAML::Value << overlay.x;
    }
    if (overlay.y != 0) {
      out << YAML::Key << "y" << YAML::Value << overlay.y;
    }
    if (overlay.scale != kDefaultOverlayScale) {
      out << YAML::Key << "scale" << YAML::Value << overlay.scale;
    }
    if (overlay.fg_level != kDefaultOverlayFgLevel) {
      out << YAML::Key << "fg_luma" << YAML::Value
          << OsdFgLevelToString(overlay.fg_level);
    }
    if (overlay.bg_level != kDefaultOverlayBgLevel) {
      out << YAML::Key << "bg_luma" << YAML::Value
          << OsdBgLevelToString(overlay.bg_level);
    }
    out << YAML::EndMap;
  }
  out << YAML::EndSeq;
  out << YAML::EndMap;
}

// Emits one channel (left or right) tone sub-map when active. A disabled
// channel is omitted entirely, which re-parses back to a silent channel.
void EmitAudioChannel(YAML::Emitter& out, const char* key,
                      const AudioParameters& audio) {
  if (!audio.enabled) {
    return;
  }

  out << YAML::Key << key << YAML::Value << YAML::BeginMap;
  // waveform_text is non-empty exactly when the source file specified the
  // key; emitting it unconditionally would break round-trip equality.
  if (!audio.waveform_text.empty()) {
    out << YAML::Key << "waveform" << YAML::Value << audio.waveform_text;
  }
  if (!audio.ramp_enabled && audio.frequency_hz != kDefaultAudioFrequencyHz) {
    out << YAML::Key << "frequency" << YAML::Value << audio.frequency_hz;
  }
  if (audio.amplitude != kDefaultAudioAmplitude) {
    out << YAML::Key << "amplitude" << YAML::Value << audio.amplitude;
  }
  if (audio.ramp_enabled) {
    out << YAML::Key << "ramp" << YAML::Value << YAML::BeginMap;
    if (audio.ramp_start_specified) {
      out << YAML::Key << "start" << YAML::Value << audio.ramp_start_hz;
    }
    if (audio.ramp_end_specified) {
      out << YAML::Key << "end" << YAML::Value << audio.ramp_end_hz;
    }
    if (!audio.ramp_mode_text.empty()) {
      out << YAML::Key << "mode" << YAML::Value << audio.ramp_mode_text;
    }
    if (audio.ramp_period_seconds != 0.0) {
      out << YAML::Key << "period" << YAML::Value << audio.ramp_period_seconds;
    }
    out << YAML::EndMap;
  }
  out << YAML::EndMap;
}

void EmitAudio(YAML::Emitter& out, const Section& section) {
  if (section.audio_channel_pairs.empty()) {
    return;
  }

  out << YAML::Key << "audio" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "channel_pairs" << YAML::Value << YAML::BeginSeq;
  for (const AudioChannelPair& channel_pair : section.audio_channel_pairs) {
    out << YAML::BeginMap;
    if (channel_pair.pair_specified) {
      out << YAML::Key << "pair" << YAML::Value << channel_pair.pair;
    }
    if (!channel_pair.description.empty()) {
      out << YAML::Key << "description" << YAML::Value
          << channel_pair.description;
    }
    switch (channel_pair.content) {
      case AudioPairContent::kTones:
        EmitAudioChannel(out, "left", channel_pair.left);
        EmitAudioChannel(out, "right", channel_pair.right);
        break;
      case AudioPairContent::kFile:
        out << YAML::Key << "file" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "path" << YAML::Value << channel_pair.file.path;
        if (channel_pair.file.repeat) {
          out << YAML::Key << "repeat" << YAML::Value << true;
        }
        out << YAML::EndMap;
        break;
      case AudioPairContent::kVideo:
        out << YAML::Key << "video_audio" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "stream" << YAML::Value
            << channel_pair.video_audio.stream;
        out << YAML::EndMap;
        break;
    }
    out << YAML::EndMap;
  }
  out << YAML::EndSeq;
  out << YAML::EndMap;
}

void EmitSection(YAML::Emitter& out, const Section& section) {
  out << YAML::BeginMap;
  out << YAML::Key << "name" << YAML::Value << section.name;
  out << YAML::Key << "type" << YAML::Value << section.type;
  if (!section.source.empty()) {
    out << YAML::Key << "source" << YAML::Value << section.source;
  }
  if (section.duration_frames_all) {
    out << YAML::Key << "duration_frames" << YAML::Value << "all";
    // Only meaningful alongside duration_frames: all; omit the default of 1 to
    // keep serialised projects clean and backward-compatible.
    if (section.duration_frames_repeat > 1) {
      out << YAML::Key << "duration_repeat" << YAML::Value
          << section.duration_frames_repeat;
    }
  } else {
    out << YAML::Key << "duration_frames" << YAML::Value
        << section.duration_frames;
  }
  if (section.start_frame != 0) {
    out << YAML::Key << "start_frame" << YAML::Value << section.start_frame;
  }
  if (section.end_frame_specified) {
    out << YAML::Key << "end_frame" << YAML::Value << section.end_frame;
  }
  EmitCadence(out, section.cadence);
  EmitSectionLaserdisc(out, section);
  EmitLineInjections(out, section);
  EmitHorizontalResample(out, section.horizontal_resample);
  EmitHorizontalMapping(out, section.horizontal_mapping);
  EmitActiveExtent(out, section.active_extent);
  EmitChromaLineSign(out, section.chroma_line_sign);
  EmitLumaBandwidth(out, section.luma_bandwidth);
  EmitPictureResponse(out, section.picture_response);
  EmitOsd(out, section.osd);
  EmitNoise(out, section.noise);
  EmitDropouts(out, section.dropouts);
  EmitAudio(out, section);
  out << YAML::EndMap;
}

}  // namespace

YamlProjectEmitter::YamlProjectEmitter(ILogger* logger) : logger_(logger) {}

std::string YamlProjectEmitter::EmitString(const Project& project) const {
  YAML::Emitter out;
  // max_digits10 guarantees doubles survive the emit -> parse round trip.
  out.SetDoublePrecision(std::numeric_limits<double>::max_digits10);
  out.SetFloatPrecision(std::numeric_limits<float>::max_digits10);

  out << YAML::BeginMap;
  EmitProjectBlock(out, project);
  EmitCvbsPresets(out, project.cvbs_presets);
  EmitOutputTargets(out, project.output);
  EmitProjectLineInjections(out, project.line_injections);
  EmitLaserdisc(out, project.laserdisc,
                project.cvbs_presets.video_standard_preset);
  EmitChannel(out, project.channel);
  EmitChromaError(out, project.chroma_error);
  EmitLineTiming(out, project.line_timing);

  out << YAML::Key << "sections" << YAML::Value << YAML::BeginSeq;
  for (const Section& section : project.sections) {
    EmitSection(out, section);
  }
  out << YAML::EndSeq;
  out << YAML::EndMap;

  return std::string(out.c_str()) + "\n";
}

bool YamlProjectEmitter::EmitFile(const Project& project,
                                  const std::string& path,
                                  std::string* error) const {
  if (logger_ != nullptr) {
    logger_->Info("Writing project file: " + path);
  }

  std::ofstream stream(path, std::ios::out | std::ios::trunc);
  if (!stream.is_open()) {
    if (error != nullptr) {
      *error = "Failed to open '" + path + "' for writing.";
    }
    return false;
  }

  stream << EmitString(project);
  stream.close();
  if (stream.fail()) {
    if (error != nullptr) {
      *error = "Failed to write project file '" + path + "'.";
    }
    return false;
  }

  return true;
}

}  // namespace videosynth
