#include "dcp/input/video_source.hpp"

extern "C" {
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <cstring>

#include "dcp/core/error.hpp"
#include "ffmpeg_util.hpp"
#include "pixel_convert.hpp"

namespace dcp::input {

namespace {

using namespace detail;

std::string name_or_unknown(const char* s) { return s ? s : "unknown"; }

class FfmpegVideoSource final : public VideoSource {
 public:
  FfmpegVideoSource(const std::string& url, const AVInputFormat* fmt, AVDictionary** dict,
                    const VideoOptions& options)
      : options_(options),
        stream_(open_stream(url, AVMEDIA_TYPE_VIDEO, -1, fmt, dict, options.decoder_threads)),
        decoder_(stream_),
        frame_(make_frame()),
        rgb_(make_frame()) {
    AVStream* st = stream_.stream();
    const AVCodecParameters* par = st->codecpar;
    info_.width = par->width;
    info_.height = par->height;

    const AVRational fr = av_guess_frame_rate(stream_.format.get(), st, nullptr);
    if (fr.num <= 0 || fr.den <= 0) throw Error("'" + url + "': cannot determine frame rate");
    info_.frame_rate = Rational(fr.num, fr.den);
    if (par->sample_aspect_ratio.num > 0 && par->sample_aspect_ratio.den > 0) {
      info_.sample_aspect_ratio = Rational(par->sample_aspect_ratio.num, par->sample_aspect_ratio.den);
    }
    if (st->nb_frames > 0) {
      info_.frame_count = st->nb_frames;
    } else if (st->duration != AV_NOPTS_VALUE) {
      info_.frame_count = av_rescale_q(st->duration, st->time_base, av_inv_q(fr));
    } else if (stream_.format->duration != AV_NOPTS_VALUE) {
      info_.frame_count = av_rescale_q(stream_.format->duration, AV_TIME_BASE_Q, av_inv_q(fr));
    }
    info_.codec = avcodec_get_name(par->codec_id);
    const auto pix = static_cast<AVPixelFormat>(par->format);
    info_.pixel_format = name_or_unknown(av_get_pix_fmt_name(pix));
    if (const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(pix)) info_.bits_per_component = d->comp[0].depth;
    info_.color.primaries = name_or_unknown(av_color_primaries_name(par->color_primaries));
    info_.color.transfer = name_or_unknown(av_color_transfer_name(par->color_trc));
    info_.color.matrix = name_or_unknown(av_color_space_name(par->color_space));
    info_.color.range = name_or_unknown(av_color_range_name(par->color_range));
  }

  const VideoInfo& info() const override { return info_; }
  std::int64_t position() const override { return position_; }

  void seek(std::int64_t frame) override {
    if (frame < 0) throw Error("seek: negative frame number");
    const AVStream* st = stream_.stream();
    seek_target_ = stream_start() + av_rescale_q(frame, frame_time(), st->time_base);
    // Start a little before the frame: demuxers find key frames by decode
    // time, which runs ahead of presentation time when frames are reordered.
    seek_back_ = st->codecpar->video_delay + 1;
    start_seek();
    position_ = frame;
  }

  bool read(ImageF32& out) override {
    for (;;) {
      if (!decoder_.next(frame_.get())) {
        if (await_key_) throw Error("cannot seek: no key frame was found");
        return false;
      }
      if (!seeking_) break;
      const std::int64_t pts = frame_->best_effort_timestamp;
      // Half a frame of slack covers time stamps rounded to the time base.
      const std::int64_t slack = av_rescale_q(1, frame_time(), stream_.stream()->time_base) / 2;
      if (await_key_) {
        // Frames before the first key frame lean on pictures from before the
        // seek point and cannot be trusted.
        if (!is_key_frame(frame_.get())) {
          av_frame_unref(frame_.get());
          continue;
        }
        await_key_ = false;
        if (pts != AV_NOPTS_VALUE && pts > seek_target_ + slack && !seek_from_start_) {
          // Landed after the frame asked for: go back further.
          av_frame_unref(frame_.get());
          seek_back_ *= 2;
          start_seek();
          continue;
        }
      }
      if (pts == AV_NOPTS_VALUE || pts >= seek_target_ - slack) {
        seeking_ = false;
        break;
      }
      av_frame_unref(frame_.get());
    }
    AVFrame* src = frame_.get();
    apply_colour_defaults(src);

    const auto fmt = static_cast<AVPixelFormat>(src->format);
    if (exact_supported(fmt)) {
      YuvParams p;
      p.matrix = src->colorspace;
      p.full_range = src->color_range == AVCOL_RANGE_JPEG;
      p.chroma_location = src->chroma_location == AVCHROMA_LOC_UNSPECIFIED ? AVCHROMA_LOC_LEFT : src->chroma_location;
      convert_exact(src, p, out);
    } else if (float_planar_supported(fmt)) {
      // Already the layout of ImageF32. Not through swscale: with FFmpeg 6.1
      // (Ubuntu 24.04) its gbrpf32 -> gbrpf32 conversion left part of an EXR
      // picture black.
      convert_float_planar(src, out);
    } else {
      convert_with_swscale(src, out);
    }
    av_frame_unref(frame_.get());
    ++position_;
    return true;
  }

 private:
  AVRational frame_time() const {
    return {static_cast<int>(info_.frame_rate.den), static_cast<int>(info_.frame_rate.num)};
  }

  std::int64_t stream_start() const {
    const AVStream* st = stream_.stream();
    return st->start_time == AV_NOPTS_VALUE ? 0 : st->start_time;
  }

  static bool is_key_frame(const AVFrame* f) {
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(58, 7, 100)
    return (f->flags & AV_FRAME_FLAG_KEY) != 0;
#else
    return f->key_frame != 0;
#endif
  }

  // Jumps to the key frame at or before (seek_target_ - seek_back_ frames).
  void start_seek() {
    const AVStream* st = stream_.stream();
    const std::int64_t start = stream_start();
    const std::int64_t ts = std::max(start, seek_target_ - av_rescale_q(seek_back_, frame_time(), st->time_base));
    seek_from_start_ = ts <= start;
    if (av_seek_frame(stream_.format.get(), stream_.stream_index, ts, AVSEEK_FLAG_BACKWARD) < 0) {
      // Some demuxers (image2) refuse a time past the end: start from the
      // beginning, read() then runs off the end and returns false.
      check(av_seek_frame(stream_.format.get(), stream_.stream_index, start, AVSEEK_FLAG_BACKWARD), "seek");
      seek_from_start_ = true;
    }
    avcodec_flush_buffers(stream_.codec.get());
    decoder_.reset();
    seeking_ = true;
    await_key_ = true;
  }

  // Fallback for formats neither convert_exact() nor convert_float_planar()
  // handles (greyscale, palette, Bayer, 4:1:1, other float layouts ...).
  // Uses the stateful swscale API, available in every FFmpeg >= 5 (Ubuntu
  // 24.04 ships 6.1), so it never colour-manages: only the YUV matrix and
  // range are applied.
  void convert_with_swscale(const AVFrame* src, ImageF32& out) {
    const auto src_fmt = static_cast<AVPixelFormat>(src->format);
    sws_.reset(sws_getCachedContext(sws_.release(), src->width, src->height, src_fmt, src->width, src->height,
                                    AV_PIX_FMT_GBRPF32,
                                    SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP,
                                    nullptr, nullptr, nullptr));
    if (!sws_) throw Error("swscale cannot convert from " + name_or_unknown(av_get_pix_fmt_name(src_fmt)));
    sws_setColorspaceDetails(sws_.get(), sws_getCoefficients(src->colorspace), src->color_range == AVCOL_RANGE_JPEG,
                             sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);

    av_frame_unref(rgb_.get());
    rgb_->format = AV_PIX_FMT_GBRPF32;
    rgb_->width = src->width;
    rgb_->height = src->height;
    check(av_frame_get_buffer(rgb_.get(), 0), "allocate RGB frame");
    check(sws_scale(sws_.get(), src->data, src->linesize, 0, src->height, rgb_->data, rgb_->linesize),
          "convert to planar float RGB");

    if (out.width != src->width || out.height != src->height) out = ImageF32(src->width, src->height);
    const auto w = static_cast<std::size_t>(src->width);
    float* const dst[3] = {out.g.data(), out.b.data(), out.r.data()};  // GBRP order
    for (int y = 0; y < src->height; ++y) {
      const std::size_t off = static_cast<std::size_t>(y) * w;
      for (int p = 0; p < 3; ++p) {
        std::memcpy(dst[p] + off, rgb_->data[p] + static_cast<std::ptrdiff_t>(y) * rgb_->linesize[p], w * sizeof(float));
      }
    }
  }

  void apply_colour_defaults(AVFrame* f) const {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(f->format));
    if (!d) throw Error("unknown decoded pixel format");
    const bool is_rgb = (d->flags & AV_PIX_FMT_FLAG_RGB) != 0 || d->nb_components < 3;

    if (is_rgb) {
      if (options_.range == YuvRange::Limited) f->color_range = AVCOL_RANGE_MPEG;
      else if (options_.range == YuvRange::Full || f->color_range == AVCOL_RANGE_UNSPECIFIED)
        f->color_range = AVCOL_RANGE_JPEG;
      return;
    }
    switch (options_.matrix) {
      case YuvMatrix::BT601: f->colorspace = AVCOL_SPC_BT470BG; break;
      case YuvMatrix::BT709: f->colorspace = AVCOL_SPC_BT709; break;
      case YuvMatrix::BT2020: f->colorspace = AVCOL_SPC_BT2020_NCL; break;
      case YuvMatrix::Auto:
        if (f->colorspace == AVCOL_SPC_UNSPECIFIED) {
          f->colorspace = f->height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_BT470BG;
        }
        break;
    }
    switch (options_.range) {
      case YuvRange::Limited: f->color_range = AVCOL_RANGE_MPEG; break;
      case YuvRange::Full: f->color_range = AVCOL_RANGE_JPEG; break;
      case YuvRange::Auto:
        if (f->color_range == AVCOL_RANGE_UNSPECIFIED) {
          // yuvj* formats are full range by definition.
          f->color_range = std::strncmp(d->name, "yuvj", 4) == 0 ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
        }
        break;
    }
  }

  VideoOptions options_;
  OpenedStream stream_;
  Decoder decoder_;
  FramePtr frame_;
  FramePtr rgb_;
  SwsPtr sws_;
  VideoInfo info_;
  std::int64_t position_ = 0;
  // After seek(): frames are dropped until the one at seek_target_.
  bool seeking_ = false;
  bool await_key_ = false;          // nothing is kept before the first key frame
  bool seek_from_start_ = false;    // the seek went to the first frame of the stream
  std::int64_t seek_target_ = 0;    // presentation time, stream time base
  std::int64_t seek_back_ = 1;      // frames to start ahead of the target
};

}  // namespace

std::unique_ptr<VideoSource> VideoSource::open(const std::filesystem::path& path, const VideoOptions& options) {
  return std::make_unique<FfmpegVideoSource>(path.string(), nullptr, nullptr, options);
}

std::unique_ptr<VideoSource> VideoSource::open_sequence(const std::string& pattern, Rational frame_rate,
                                                        std::int64_t start_number, const VideoOptions& options) {
  if (frame_rate.num <= 0) throw Error("open_sequence: frame rate must be positive");
  const AVInputFormat* image2 = av_find_input_format("image2");
  if (!image2) throw Error("this FFmpeg build has no image2 demuxer");
  AVDictionary* dict = nullptr;
  av_dict_set(&dict, "framerate", (std::to_string(frame_rate.num) + "/" + std::to_string(frame_rate.den)).c_str(), 0);
  av_dict_set(&dict, "start_number", std::to_string(start_number).c_str(), 0);
  av_dict_set(&dict, "pattern_type", "sequence", 0);
  try {
    auto src = std::make_unique<FfmpegVideoSource>(pattern, image2, &dict, options);
    av_dict_free(&dict);
    return src;
  } catch (...) {
    av_dict_free(&dict);
    throw;
  }
}

}  // namespace dcp::input
