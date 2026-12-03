#include "dcp/input/audio_source.hpp"

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <climits>
#include <cstdint>

#include "dcp/core/error.hpp"
#include "ffmpeg_util.hpp"

namespace dcp::input {

namespace {

using namespace detail;

class FfmpegAudioSource final : public AudioSource {
 public:
  FfmpegAudioSource(const std::string& url, const AudioOptions& options)
      : stream_(open_stream(url, AVMEDIA_TYPE_AUDIO, options.stream_index, nullptr, nullptr, 0)),
        decoder_(stream_),
        frame_(make_frame()) {
    const AVCodecContext* c = stream_.codec.get();
    AVStream* st = stream_.stream();
    info_.sample_rate = c->sample_rate;
    info_.channels = c->ch_layout.nb_channels;
    if (info_.sample_rate <= 0 || info_.channels <= 0) throw Error("'" + url + "': invalid audio parameters");

    char desc[256] = {};
    av_channel_layout_describe(&c->ch_layout, desc, sizeof desc);
    info_.channel_layout = desc;
    for (int i = 0; i < info_.channels; ++i) {
      char name[64] = {};
      av_channel_name(name, sizeof name, av_channel_layout_channel_from_index(&c->ch_layout, static_cast<unsigned>(i)));
      info_.channel_names.emplace_back(name);
    }
    info_.codec = avcodec_get_name(c->codec_id);
    info_.bits_per_sample = st->codecpar->bits_per_raw_sample > 0 ? st->codecpar->bits_per_raw_sample
                                                                  : st->codecpar->bits_per_coded_sample;
    if (st->duration != AV_NOPTS_VALUE) {
      info_.duration_samples = av_rescale_q(st->duration, st->time_base, AVRational{1, info_.sample_rate});
    }

    // Resample to 48 kHz planar float; channel layout unchanged. A speed
    // change is a resampling ratio: treat the input as if it were recorded
    // at sample_rate * speed. Both rates are scaled by the ratio's terms so
    // they stay integers (48000 * 1001/1000 -> 48048000 : 48000000).
    if (options.speed.num <= 0) throw Error("AudioSource: speed must be positive");
    const std::int64_t in_rate = std::int64_t{c->sample_rate} * options.speed.num;
    const std::int64_t out_rate = std::int64_t{kOutputRate} * options.speed.den;
    if (in_rate > INT32_MAX || out_rate > INT32_MAX) throw Error("AudioSource: speed ratio too fine");
    SwrContext* raw = nullptr;
    check(swr_alloc_set_opts2(&raw, &c->ch_layout, AV_SAMPLE_FMT_FLTP, static_cast<int>(out_rate),
                              &c->ch_layout, c->sample_fmt, static_cast<int>(in_rate), 0, nullptr),
          "swr_alloc_set_opts2");
    swr_.reset(raw);
    // Longer filter than the default (32) for a cleaner 44.1 -> 48 kHz path.
    av_opt_set_int(swr_.get(), "filter_size", 64, 0);
    check(swr_init(swr_.get()), "swr_init");

    fifo_.reset(av_audio_fifo_alloc(AV_SAMPLE_FMT_FLTP, info_.channels, 4096));
    if (!fifo_) throw Error("av_audio_fifo_alloc failed");
  }

  const AudioInfo& info() const override { return info_; }
  std::int64_t position() const override { return position_; }

  std::int64_t read(std::int64_t frames, std::vector<std::vector<float>>& planes) override {
    if (frames < 0) throw Error("AudioSource::read: negative frame count");
    while (av_audio_fifo_size(fifo_.get()) < frames && !finished_) pump();

    const auto n = static_cast<int>(std::min<std::int64_t>(frames, av_audio_fifo_size(fifo_.get())));
    planes.resize(static_cast<std::size_t>(info_.channels));
    std::vector<void*> ptrs(planes.size());
    for (std::size_t ch = 0; ch < planes.size(); ++ch) {
      planes[ch].resize(static_cast<std::size_t>(n));
      ptrs[ch] = planes[ch].data();
    }
    if (n > 0 && av_audio_fifo_read(fifo_.get(), ptrs.data(), n) != n) throw Error("audio FIFO read failed");
    position_ += n;
    return n;
  }

 private:
  // Decode one frame (or flush the resampler at EOF) into the FIFO.
  void pump() {
    const bool got = decoder_.next(frame_.get());
    const int in_samples = got ? frame_->nb_samples : 0;
    const int cap = swr_get_out_samples(swr_.get(), in_samples) + 32;
    scratch_.resize(static_cast<std::size_t>(info_.channels));
    std::vector<std::uint8_t*> ptrs(scratch_.size());
    for (std::size_t ch = 0; ch < scratch_.size(); ++ch) {
      scratch_[ch].resize(static_cast<std::size_t>(cap));
      ptrs[ch] = reinterpret_cast<std::uint8_t*>(scratch_[ch].data());
    }
    const int out = check(swr_convert(swr_.get(), ptrs.data(), cap,
                                      got ? const_cast<const std::uint8_t**>(frame_->extended_data) : nullptr,
                                      in_samples),
                          "resample");
    if (out > 0) {
      std::vector<void*> vp(ptrs.begin(), ptrs.end());
      if (av_audio_fifo_write(fifo_.get(), vp.data(), out) != out) throw Error("audio FIFO write failed");
    }
    if (got) {
      av_frame_unref(frame_.get());
    } else if (out == 0) {
      finished_ = true;  // decoder drained and resampler flushed
    }
  }

  OpenedStream stream_;
  Decoder decoder_;
  FramePtr frame_;
  SwrPtr swr_;
  FifoPtr fifo_;
  AudioInfo info_;
  std::vector<std::vector<float>> scratch_;
  bool finished_ = false;
  std::int64_t position_ = 0;
};

}  // namespace

std::unique_ptr<AudioSource> AudioSource::open(const std::filesystem::path& path, const AudioOptions& options) {
  return std::make_unique<FfmpegAudioSource>(path.string(), options);
}

}  // namespace dcp::input
