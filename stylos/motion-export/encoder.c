#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  AVFormatContext* file;
  AVCodecContext* codec;
  AVFrame* frame;
  AVPacket* packet;
  struct SwsContext* scale;
  AVStream* stream;
  int64_t pts;
} Encoder;

__declspec(dllexport) void video_close(Encoder* e) {
  if (!e)
    return;
  if (e->file)
    avio_closep(&e->file->pb);
  sws_freeContext(e->scale);
  av_frame_free(&e->frame);
  av_packet_free(&e->packet);
  avcodec_free_context(&e->codec);
  avformat_free_context(e->file);
  free(e);
}

__declspec(dllexport) Encoder* video_open(const char* utf8_path, int w, int h,
                                          int fps) {
  Encoder* e = calloc(1, sizeof(*e));
  if (!e)
    return NULL;
  const char* ext = strrchr(utf8_path, '.');
  const char* muxer = "mp4";  // Older clients reserve a .tmp filename for MP4.
  if (ext && !strcmp(ext, ".avi"))
    muxer = "avi";
  if (ext && !strcmp(ext, ".mkv"))
    muxer = "matroska";
  const AVCodec* mpeg4 = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
  if (!mpeg4 ||
      avformat_alloc_output_context2(&e->file, NULL, muxer, utf8_path) < 0)
    goto failed;
  e->stream = avformat_new_stream(e->file, NULL);
  e->codec = avcodec_alloc_context3(mpeg4);
  e->packet = av_packet_alloc();
  e->frame = av_frame_alloc();
  if (!e->stream || !e->codec || !e->frame || !e->packet)
    goto failed;
  e->codec->width = w;
  e->codec->height = h;
  e->codec->time_base = (AVRational){1, fps};
  e->codec->framerate = (AVRational){fps, 1};
  e->codec->pix_fmt = AV_PIX_FMT_YUV420P;
  e->codec->flags |= AV_CODEC_FLAG_QSCALE;
  if (e->file->oformat->flags & AVFMT_GLOBALHEADER)
    e->codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
  e->codec->global_quality = FF_QP2LAMBDA * 3;
  if (avcodec_open2(e->codec, mpeg4, NULL) < 0 ||
      avcodec_parameters_from_context(e->stream->codecpar, e->codec) < 0)
    goto failed;
  e->stream->time_base = e->codec->time_base;
  e->stream->avg_frame_rate = e->codec->framerate;
  e->frame->format = e->codec->pix_fmt;
  e->frame->width = w;
  e->frame->height = h;
  e->frame->quality = e->codec->global_quality;
  e->scale = sws_getContext(w, h, AV_PIX_FMT_BGR0, w, h, AV_PIX_FMT_YUV420P,
                            SWS_BILINEAR, NULL, NULL, NULL);
  if (!e->scale || av_frame_get_buffer(e->frame, 32) < 0 ||
      avio_open(&e->file->pb, utf8_path, AVIO_FLAG_WRITE) < 0 ||
      avformat_write_header(e->file, NULL) < 0)
    goto failed;
  return e;
failed:
  video_close(e);
  return NULL;
}

static int packets(Encoder* e, AVFrame* frame) {
  if (avcodec_send_frame(e->codec, frame) < 0)
    return 0;
  int status;
  while ((status = avcodec_receive_packet(e->codec, e->packet)) >= 0) {
    e->packet->duration = 1;
    av_packet_rescale_ts(e->packet, e->codec->time_base, e->stream->time_base);
    e->packet->stream_index = e->stream->index;
    if (av_interleaved_write_frame(e->file, e->packet) < 0)
      return 0;
  }
  return status == (frame ? AVERROR(EAGAIN) : AVERROR_EOF);
}

// FFmpeg retains references to the converted planes. A held exposure only
// needs a new presentation timestamp; a subsequent new image calls
// make_writable.
__declspec(dllexport) int video_repeat(Encoder* e) {
  e->frame->pts = e->pts++;
  return packets(e, e->frame);
}

__declspec(dllexport) int video_write(Encoder* e, const unsigned char* bgr) {
  const uint8_t* planes[4] = {bgr, NULL, NULL, NULL};
  const int strides[4] = {e->codec->width * 4, 0, 0, 0};
  if (av_frame_make_writable(e->frame) < 0 ||
      sws_scale(e->scale, planes, strides, 0, e->codec->height, e->frame->data,
                e->frame->linesize) != e->codec->height)
    return 0;
  return video_repeat(e);
}

__declspec(dllexport) int video_finish(Encoder* e) {
  return packets(e, NULL) && av_write_trailer(e->file) >= 0 &&
         avio_closep(&e->file->pb) >= 0;
}
