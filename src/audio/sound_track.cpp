#include "dcp/audio/sound_track.hpp"

#include <algorithm>
#include <cstdio>

#include "dcp/audio/meter.hpp"
#include "dcp/audio/pcm.hpp"
#include "dcp/core/error.hpp"

namespace dcp::audio {

namespace {
std::string db(double linear) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.2f", PeakMeter::to_db(linear));
  return buf;
}
}  // namespace

SoundReport render_sound_track(std::vector<Stream>& streams, const ChannelMap& map, Rational edit_rate,
                               std::int64_t duration, const EditUnitSink& sink) {
  if (streams.empty()) throw Error("render_sound_track: no audio streams");
  if (duration <= 0) throw Error("render_sound_track: duration must be positive");
  std::vector<int> counts;
  for (const auto& s : streams) counts.push_back(s.channels);
  const auto problems = validate(map, counts);
  if (has_errors(problems)) {
    std::string msg;
    for (const auto& f : problems) msg += f.message + "; ";
    throw Error("invalid channel map: " + msg);
  }

  SoundReport rep;
  rep.findings = problems;  // warnings, if any
  const std::int64_t spu = samples_per_edit_unit(edit_rate);
  rep.samples_per_edit_unit = spu;
  const auto n = static_cast<std::size_t>(spu);

  std::vector<std::vector<std::vector<float>>> planes(streams.size());
  std::vector<bool> ended(streams.size(), false);
  std::vector<std::int64_t> pad(streams.size(), 0);
  std::array<PeakMeter, kContainerChannels> meters;
  std::vector<std::uint8_t> packed(packed_bytes(n));

  for (std::int64_t eu = 0; eu < duration; ++eu) {
    for (std::size_t s = 0; s < streams.size(); ++s) {
      auto& pl = planes[s];
      std::int64_t got = 0;
      if (!ended[s]) {
        got = streams[s].read(spu, pl);
        if (got < spu) ended[s] = true;
      }
      pl.resize(static_cast<std::size_t>(streams[s].channels));
      for (auto& ch : pl) {
        ch.resize(n);
        std::fill(ch.begin() + got, ch.end(), 0.0f);
      }
      pad[s] += spu - got;
    }
    std::array<const float*, kContainerChannels> routed{};
    for (const auto& a : map.channels) {
      routed[static_cast<std::size_t>(static_cast<int>(a.target) - 1)] =
          planes[static_cast<std::size_t>(a.stream)][static_cast<std::size_t>(a.source_index)].data();
    }
    pack_container(routed, n, packed.data());
    for (std::size_t c = 0; c < kContainerChannels; ++c) {
      if (!routed[c]) continue;
      meters[c].process(routed[c], n);
      for (std::size_t i = 0; i < n; ++i) {
        bool clipped = false;
        quantize24(routed[c][i], &clipped);
        if (clipped) ++rep.channels[c].clipped;
      }
    }
    sink(eu, packed);
  }
  rep.edit_units = duration;
  rep.padded_samples = pad[0];

  // How much programme audio was left unused? Count up to 10 s.
  if (!ended[0]) {
    std::vector<std::vector<float>> scratch;
    const std::int64_t limit = 10 * kSampleRate;
    while (rep.truncated_samples < limit) {
      const auto got = streams[0].read(std::min<std::int64_t>(4800, limit - rep.truncated_samples), scratch);
      if (got <= 0) break;
      rep.truncated_samples += got;
    }
  }

  // Findings.
  if (rep.padded_samples > spu) {
    rep.findings.push_back({"AUDIO-PADDED", Level::Warning,
                            "audio is " + std::to_string(rep.padded_samples) + " samples (" +
                                std::to_string(rep.padded_samples / spu) + " frames) shorter than the picture; padded with silence"});
  } else if (rep.padded_samples > 0) {
    rep.findings.push_back({"AUDIO-PADDED", Level::Info, std::to_string(rep.padded_samples) + " samples of silence padded at the end"});
  }
  if (rep.truncated_samples > 0) {
    rep.findings.push_back({"AUDIO-TRUNCATED", Level::Warning,
                            "audio is longer than the picture; " + std::to_string(rep.truncated_samples) +
                                (rep.truncated_samples >= 10 * kSampleRate ? "+ samples" : " samples") + " dropped"});
  }
  double max_tp = 0.0;
  for (std::size_t c = 0; c < kContainerChannels; ++c) {
    meters[c].flush();
    rep.channels[c].sample_peak = meters[c].sample_peak();
    rep.channels[c].true_peak = meters[c].true_peak();
    max_tp = std::max(max_tp, rep.channels[c].true_peak);
    if (rep.channels[c].clipped) {
      rep.findings.push_back({"AUDIO-CLIPPED", Level::Warning,
                              "channel " + std::to_string(c + 1) + ": " + std::to_string(rep.channels[c].clipped) +
                                  " samples clipped at 24-bit quantization"});
    }
  }
  rep.findings.push_back({"AUDIO-TRUE-PEAK", max_tp > 1.0 ? Level::Warning : Level::Info,
                          "maximum true peak " + db(max_tp) + " dBTP (approximate)"});
  return rep;
}

}  // namespace dcp::audio
