#include "ffmpeg_util.hpp"

extern "C" {
#include <libavutil/avutil.h>
#include <libavutil/error.h>
}

#include "dcp/core/error.hpp"
#include "dcp/input/ffmpeg_info.hpp"

namespace dcp::input {

FFmpegBuildInfo ffmpeg_build_info() {
  FFmpegBuildInfo info;
  info.version = av_version_info();
  info.license = avutil_license();
  info.configuration = avutil_configuration();
  const bool lgpl = info.license.find("LGPL") != std::string::npos;
  info.gpl_or_nonfree = info.configuration.find("--enable-gpl") != std::string::npos ||
                        info.configuration.find("--enable-nonfree") != std::string::npos ||
                        (!lgpl && info.license.find("GPL") != std::string::npos) ||
                        info.license.find("nonfree") != std::string::npos;
  return info;
}

namespace detail {

std::string av_error_string(int err) {
  char buf[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(err, buf, sizeof buf);
  return buf;
}

int check(int err, const std::string& what) {
  if (err < 0) throw Error(what + ": " + av_error_string(err));
  return err;
}

FramePtr make_frame() {
  FramePtr f(av_frame_alloc());
  if (!f) throw Error("av_frame_alloc failed");
  return f;
}

PacketPtr make_packet() {
  PacketPtr p(av_packet_alloc());
  if (!p) throw Error("av_packet_alloc failed");
  return p;
}

OpenedStream open_stream(const std::string& url, AVMediaType type, int requested_index,
                         const AVInputFormat* input_format, AVDictionary** options, int threads) {
  OpenedStream s;
  AVFormatContext* raw = nullptr;
  check(avformat_open_input(&raw, url.c_str(), input_format, options), "cannot open '" + url + "'");
  s.format.reset(raw);
  check(avformat_find_stream_info(s.format.get(), nullptr), "cannot read stream info of '" + url + "'");

  const AVCodec* codec = nullptr;
  if (requested_index >= 0) {
    if (requested_index >= static_cast<int>(s.format->nb_streams) ||
        s.format->streams[requested_index]->codecpar->codec_type != type) {
      throw Error("'" + url + "': stream " + std::to_string(requested_index) + " is not a " +
                  av_get_media_type_string(type) + " stream");
    }
    s.stream_index = requested_index;
    codec = avcodec_find_decoder(s.format->streams[requested_index]->codecpar->codec_id);
  } else {
    s.stream_index = av_find_best_stream(s.format.get(), type, -1, -1, &codec, 0);
    if (s.stream_index < 0) {
      throw Error("'" + url + "' has no " + av_get_media_type_string(type) + " stream");
    }
  }
  if (!codec) throw Error("'" + url + "': no decoder for the selected stream");

  s.codec.reset(avcodec_alloc_context3(codec));
  if (!s.codec) throw Error("avcodec_alloc_context3 failed");
  check(avcodec_parameters_to_context(s.codec.get(), s.stream()->codecpar), "avcodec_parameters_to_context");
  s.codec->thread_count = threads;
  s.codec->pkt_timebase = s.stream()->time_base;
  check(avcodec_open2(s.codec.get(), codec, nullptr), "cannot open decoder for '" + url + "'");
  return s;
}

bool Decoder::next(AVFrame* frame) {
  while (!drained_) {
    const int r = avcodec_receive_frame(s_.codec.get(), frame);
    if (r == 0) return true;
    if (r == AVERROR_EOF) { drained_ = true; break; }
    if (r != AVERROR(EAGAIN)) check(r, "decode");

    if (input_done_) {
      // Already flushed and the decoder still wants input: nothing more will come.
      drained_ = true;
      break;
    }
    // Feed the decoder one packet of our stream (or flush at EOF).
    for (;;) {
      const int rr = av_read_frame(s_.format.get(), packet_.get());
      if (rr == AVERROR_EOF) {
        input_done_ = true;
        check(avcodec_send_packet(s_.codec.get(), nullptr), "flush decoder");
        break;
      }
      check(rr, "read packet");
      if (packet_->stream_index != s_.stream_index) {
        av_packet_unref(packet_.get());
        continue;
      }
      const int sr = avcodec_send_packet(s_.codec.get(), packet_.get());
      av_packet_unref(packet_.get());
      if (sr != AVERROR(EAGAIN)) check(sr, "send packet");
      break;
    }
  }
  return false;
}

}  // namespace detail
}  // namespace dcp::input
