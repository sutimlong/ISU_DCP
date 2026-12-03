#pragma once
// Internal FFmpeg helpers: RAII wrappers and error formatting.

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/frame.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <memory>
#include <string>

namespace dcp::input::detail {

std::string av_error_string(int err);

// Throws dcp::Error("<what>: <FFmpeg message>") if err < 0; returns err otherwise.
int check(int err, const std::string& what);

struct FormatCloser { void operator()(AVFormatContext* c) const { avformat_close_input(&c); } };
struct CodecFreer { void operator()(AVCodecContext* c) const { avcodec_free_context(&c); } };
struct FrameFreer { void operator()(AVFrame* f) const { av_frame_free(&f); } };
struct PacketFreer { void operator()(AVPacket* p) const { av_packet_free(&p); } };
struct SwsFreer { void operator()(SwsContext* c) const { sws_freeContext(c); } };
struct SwrFreer { void operator()(SwrContext* c) const { swr_free(&c); } };
struct FifoFreer { void operator()(AVAudioFifo* f) const { av_audio_fifo_free(f); } };

using FormatPtr = std::unique_ptr<AVFormatContext, FormatCloser>;
using CodecPtr = std::unique_ptr<AVCodecContext, CodecFreer>;
using FramePtr = std::unique_ptr<AVFrame, FrameFreer>;
using PacketPtr = std::unique_ptr<AVPacket, PacketFreer>;
using SwsPtr = std::unique_ptr<SwsContext, SwsFreer>;
using SwrPtr = std::unique_ptr<SwrContext, SwrFreer>;
using FifoPtr = std::unique_ptr<AVAudioFifo, FifoFreer>;

FramePtr make_frame();
PacketPtr make_packet();

// Opens the file (optionally with a forced input format and options), reads
// stream info, finds the best stream of `type` (or the given index) and opens
// a decoder for it.
struct OpenedStream {
  FormatPtr format;
  CodecPtr codec;
  int stream_index = -1;
  AVStream* stream() const { return format->streams[stream_index]; }
};
OpenedStream open_stream(const std::string& url, AVMediaType type, int requested_index,
                         const AVInputFormat* input_format, AVDictionary** options, int threads);

// Pulls the next decoded frame for the opened stream into `frame`.
// Handles send/receive and end-of-stream draining. Returns false at EOF.
class Decoder {
 public:
  explicit Decoder(OpenedStream& s) : s_(s), packet_(make_packet()) {}
  bool next(AVFrame* frame);
  // After a seek and avcodec_flush_buffers(): start reading packets again.
  void reset() {
    input_done_ = false;
    drained_ = false;
  }

 private:
  OpenedStream& s_;
  PacketPtr packet_;
  bool input_done_ = false;
  bool drained_ = false;
};

}  // namespace dcp::input::detail
