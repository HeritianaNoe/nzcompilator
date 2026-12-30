// nzvideo — thin C++ binding of FFmpeg for NZ. Built as a stub (available() == 0)
// when FFmpeg is not present, so programs importing nz.video still link.
#include "nz/nzvideo.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

static thread_local std::string g_error;
const char* nz_video_last_error(void) { return g_error.c_str(); }

#ifndef NZ_HAVE_FFMPEG
// ---- stub --------------------------------------------------------------------
static void noBackend() { g_error = "nzvideo was built without FFmpeg"; }
int64_t nz_video_available(void) { return 0; }
int64_t nz_video_open_handle(const char*) { noBackend(); return 0; }
void    nz_video_close_handle(int64_t) {}
int64_t nz_video_width_handle(int64_t) { return 0; }
int64_t nz_video_height_handle(int64_t) { return 0; }
double  nz_video_fps_handle(int64_t) { return 0; }
double  nz_video_duration_handle(int64_t) { return -1; }
const char* nz_video_codec_handle(int64_t) { return ""; }
int64_t nz_video_read_frame_handle(int64_t) { return 0; }
int64_t nz_video_seek_handle(int64_t, double) { return 0; }
double  nz_video_position_handle(int64_t) { return 0; }
int64_t nz_video_pixel_handle(int64_t, int64_t, int64_t, int64_t) { return 0; }
int64_t nz_video_save_frame_handle(int64_t, const char*) { return 0; }
int64_t nz_video_writer_open_handle(const char*, int64_t, int64_t, int64_t) { noBackend(); return 0; }
void    nz_video_writer_fill_handle(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t) {}
int64_t nz_video_writer_frame_handle(int64_t) { return 0; }
int64_t nz_video_writer_close_handle(int64_t) { return 0; }

#else
// ---- FFmpeg backend ------------------------------------------------------------
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}
#define STB_IMAGE_WRITE_STATIC   // nzaudio also embeds stb: keep our copy private
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace {

bool fail(const char* what, int code = 0) {
    g_error = what;
    if (code < 0) {
        char buf[128] = {0};
        av_strerror(code, buf, sizeof buf);
        g_error += std::string(": ") + buf;
    }
    return false;
}

struct Reader {
    std::mutex m;
    AVFormatContext* fmt = nullptr;
    AVCodecContext* dec = nullptr;
    AVFrame* frame = av_frame_alloc();
    AVPacket* pkt = av_packet_alloc();
    SwsContext* sws = nullptr;
    int stream = -1, width = 0, height = 0;
    double position = 0, skipUntil = -1;
    bool draining = false;
    std::vector<uint8_t> rgb;   // last decoded frame, RGB24

    ~Reader() {
        sws_freeContext(sws);
        av_packet_free(&pkt);
        av_frame_free(&frame);
        avcodec_free_context(&dec);
        avformat_close_input(&fmt);
    }

    bool open(const char* path) {
        if (!frame || !pkt) return fail("out of memory");
        int rc = avformat_open_input(&fmt, path, nullptr, nullptr);
        if (rc < 0) return fail("cannot open video", rc);
        if ((rc = avformat_find_stream_info(fmt, nullptr)) < 0) return fail("cannot read stream info", rc);
        const AVCodec* codec = nullptr;
        stream = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (stream < 0 || !codec) return fail("no decodable video stream", stream);
        dec = avcodec_alloc_context3(codec);
        if (!dec) return fail("out of memory");
        if ((rc = avcodec_parameters_to_context(dec, fmt->streams[stream]->codecpar)) < 0) return fail("bad codec parameters", rc);
        if ((rc = avcodec_open2(dec, codec, nullptr)) < 0) return fail("cannot open decoder", rc);
        width = dec->width;
        height = dec->height;
        return true;
    }

    double start() const {
        const AVStream* s = fmt->streams[stream];
        return s->start_time == AV_NOPTS_VALUE ? 0.0 : s->start_time * av_q2d(s->time_base);
    }

    bool convert() {
        width = frame->width;
        height = frame->height;
        if (width <= 0 || height <= 0) return fail("invalid frame size");
        sws = sws_getCachedContext(sws, width, height, static_cast<AVPixelFormat>(frame->format),
                                   width, height, AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws) return fail("unsupported pixel format");
        // swscale may write a few bytes past a row: convert into a padded buffer, then pack.
        uint8_t* dst[4] = {nullptr};
        int stride[4] = {0};
        int rc = av_image_alloc(dst, stride, width, height, AV_PIX_FMT_RGB24, 32);
        if (rc < 0) return fail("out of memory", rc);
        sws_scale(sws, frame->data, frame->linesize, 0, height, dst, stride);
        rgb.resize(static_cast<size_t>(width) * height * 3);
        for (int y = 0; y < height; ++y)
            std::copy_n(dst[0] + static_cast<size_t>(y) * stride[0], width * 3, rgb.data() + static_cast<size_t>(y) * width * 3);
        av_freep(&dst[0]);
        return true;
    }

    bool read() {
        for (;;) {
            int rc = avcodec_receive_frame(dec, frame);
            if (rc == 0) {
                const int64_t ts = frame->best_effort_timestamp;
                if (ts != AV_NOPTS_VALUE) position = ts * av_q2d(fmt->streams[stream]->time_base) - start();
                if (skipUntil >= 0 && position + 1e-6 < skipUntil) continue;   // exact seek
                skipUntil = -1;
                const bool ok = convert();
                av_frame_unref(frame);
                return ok;
            }
            if (rc != AVERROR(EAGAIN)) return false;   // end of stream or decode error
            if (draining) return false;
            rc = av_read_frame(fmt, pkt);
            if (rc < 0) {                              // end of file: flush the decoder
                draining = true;
                avcodec_send_packet(dec, nullptr);
                continue;
            }
            if (pkt->stream_index == stream) avcodec_send_packet(dec, pkt);   // a corrupt packet is skipped
            av_packet_unref(pkt);
        }
    }

    bool seek(double seconds) {
        if (!(seconds >= 0)) seconds = 0;
        const AVStream* s = fmt->streams[stream];
        const int64_t ts = static_cast<int64_t>((seconds + start()) / av_q2d(s->time_base));
        int rc = av_seek_frame(fmt, stream, ts, AVSEEK_FLAG_BACKWARD);
        if (rc < 0) return fail("seek failed", rc);
        avcodec_flush_buffers(dec);
        draining = false;
        skipUntil = seconds;
        return true;
    }
};

struct Writer {
    std::mutex m;
    AVFormatContext* fmt = nullptr;
    AVCodecContext* enc = nullptr;
    AVStream* st = nullptr;
    AVFrame* yuv = av_frame_alloc();
    AVPacket* pkt = av_packet_alloc();
    SwsContext* sws = nullptr;
    std::vector<uint8_t> canvas;   // RGB24
    int width = 0, height = 0;
    int64_t pts = 0;
    bool header = false, finished = false;

    ~Writer() {
        finish();
        sws_freeContext(sws);
        av_packet_free(&pkt);
        av_frame_free(&yuv);
        avcodec_free_context(&enc);
        if (fmt) {
            if (!(fmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&fmt->pb);
            avformat_free_context(fmt);
        }
    }

    bool open(const char* path, int w, int h, int fps) {
        if (!yuv || !pkt) return fail("out of memory");
        width = w;
        height = h;
        int rc = avformat_alloc_output_context2(&fmt, nullptr, nullptr, path);
        if (rc < 0 || !fmt) return fail("unknown video format (use .mp4, .mkv or .avi)", rc);
        const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);   // built into FFmpeg (LGPL)
        if (!codec) return fail("MPEG-4 encoder not available");
        st = avformat_new_stream(fmt, nullptr);
        enc = avcodec_alloc_context3(codec);
        if (!st || !enc) return fail("out of memory");
        enc->width = w;
        enc->height = h;
        enc->pix_fmt = AV_PIX_FMT_YUV420P;
        enc->time_base = AVRational{1, fps};
        enc->framerate = AVRational{fps, 1};
        enc->bit_rate = std::max<int64_t>(400000, static_cast<int64_t>(w) * h * fps / 5);
        enc->gop_size = 12;
        if (fmt->oformat->flags & AVFMT_GLOBALHEADER) enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if ((rc = avcodec_open2(enc, codec, nullptr)) < 0) return fail("cannot open encoder", rc);
        if ((rc = avcodec_parameters_from_context(st->codecpar, enc)) < 0) return fail("codec parameters", rc);
        st->time_base = enc->time_base;
        if (!(fmt->oformat->flags & AVFMT_NOFILE) && (rc = avio_open(&fmt->pb, path, AVIO_FLAG_WRITE)) < 0)
            return fail("cannot create file", rc);
        if ((rc = avformat_write_header(fmt, nullptr)) < 0) return fail("cannot write header", rc);
        header = true;
        yuv->format = enc->pix_fmt;
        yuv->width = w;
        yuv->height = h;
        if ((rc = av_frame_get_buffer(yuv, 0)) < 0) return fail("out of memory", rc);
        sws = sws_getContext(w, h, AV_PIX_FMT_RGB24, w, h, enc->pix_fmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws) return fail("cannot create converter");
        canvas.assign(static_cast<size_t>(w) * h * 3, 0);
        return true;
    }

    bool drain() {
        for (;;) {
            int rc = avcodec_receive_packet(enc, pkt);
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) return true;
            if (rc < 0) return fail("encoding failed", rc);
            if (pkt->duration == 0) pkt->duration = 1;
            av_packet_rescale_ts(pkt, enc->time_base, st->time_base);
            pkt->stream_index = st->index;
            if ((rc = av_interleaved_write_frame(fmt, pkt)) < 0) return fail("write failed", rc);
        }
    }

    bool addFrame() {
        if (finished) return fail("writer already closed");
        int rc = av_frame_make_writable(yuv);
        if (rc < 0) return fail("out of memory", rc);
        const uint8_t* src[4] = {canvas.data(), nullptr, nullptr, nullptr};
        const int stride[4] = {width * 3, 0, 0, 0};
        sws_scale(sws, src, stride, 0, height, yuv->data, yuv->linesize);
        yuv->pts = pts++;
        if ((rc = avcodec_send_frame(enc, yuv)) < 0) return fail("encoding failed", rc);
        return drain();
    }

    bool finish() {
        if (finished || !header) return false;
        finished = true;
        avcodec_send_frame(enc, nullptr);
        bool ok = drain();
        const int rc = av_write_trailer(fmt);
        if (rc < 0) ok = fail("cannot finalise file", rc);
        return ok;
    }
};

// Handle tables: a stale or forged handle gives null instead of a use-after-free.
template <class T> struct Table {
    std::mutex m;
    std::map<int64_t, std::shared_ptr<T>> items;
    int64_t next = 1;
    int64_t put(std::shared_ptr<T> p) {
        std::lock_guard<std::mutex> l(m);
        items[next] = std::move(p);
        return next++;
    }
    std::shared_ptr<T> get(int64_t h) {
        std::lock_guard<std::mutex> l(m);
        auto it = items.find(h);
        return it == items.end() ? nullptr : it->second;
    }
    std::shared_ptr<T> take(int64_t h) {
        std::lock_guard<std::mutex> l(m);
        auto it = items.find(h);
        if (it == items.end()) return nullptr;
        auto p = it->second;
        items.erase(it);
        return p;
    }
};
Table<Reader> readers;
Table<Writer> writers;   // destroyed at exit: an unclosed writer is still finalised

}  // namespace

int64_t nz_video_available(void) { return 1; }

int64_t nz_video_open_handle(const char* path) {
    g_error.clear();
    if (!path) return fail("no path");
    auto r = std::make_shared<Reader>();
    if (!r->open(path)) return 0;
    return readers.put(std::move(r));
}
void nz_video_close_handle(int64_t h) { readers.take(h); }

#define READER(dflt) auto r = readers.get(h); if (!r) return dflt; std::lock_guard<std::mutex> lock(r->m)

int64_t nz_video_width_handle(int64_t h) { READER(0); return r->width; }
int64_t nz_video_height_handle(int64_t h) { READER(0); return r->height; }
double nz_video_fps_handle(int64_t h) {
    READER(0);
    const AVRational q = r->fmt->streams[r->stream]->avg_frame_rate;
    return q.den ? av_q2d(q) : 0.0;
}
double nz_video_duration_handle(int64_t h) {
    READER(-1);
    return r->fmt->duration == AV_NOPTS_VALUE ? -1.0 : r->fmt->duration / static_cast<double>(AV_TIME_BASE);
}
const char* nz_video_codec_handle(int64_t h) { READER(""); return avcodec_get_name(r->dec->codec_id); }
int64_t nz_video_read_frame_handle(int64_t h) { READER(0); return r->read(); }
int64_t nz_video_seek_handle(int64_t h, double seconds) { READER(0); return r->seek(seconds); }
double nz_video_position_handle(int64_t h) { READER(0); return r->position; }
int64_t nz_video_pixel_handle(int64_t h, int64_t x, int64_t y, int64_t c) {
    READER(0);
    if (r->rgb.empty() || x < 0 || y < 0 || c < 0 || x >= r->width || y >= r->height || c > 2) return 0;
    return r->rgb[(static_cast<size_t>(y) * r->width + x) * 3 + c];
}
int64_t nz_video_save_frame_handle(int64_t h, const char* path) {
    READER(0);
    if (r->rgb.empty() || !path) return fail("no frame decoded yet");
    return stbi_write_png(path, r->width, r->height, 3, r->rgb.data(), r->width * 3) != 0;
}

int64_t nz_video_writer_open_handle(const char* path, int64_t width, int64_t height, int64_t fps) {
    g_error.clear();
    if (!path) return fail("no path");
    if (width < 2 || height < 2 || width > 8192 || height > 8192 || width % 2 || height % 2)
        return fail("width and height must be even, between 2 and 8192");
    if (fps < 1 || fps > 240) return fail("fps must be between 1 and 240");
    auto w = std::make_shared<Writer>();
    if (!w->open(path, static_cast<int>(width), static_cast<int>(height), static_cast<int>(fps))) return 0;
    return writers.put(std::move(w));
}
void nz_video_writer_fill_handle(int64_t h, int64_t x, int64_t y, int64_t rw, int64_t rh,
                                 int64_t r, int64_t g, int64_t b) {
    auto w = writers.get(h);
    if (!w) return;
    std::lock_guard<std::mutex> lock(w->m);
    auto clamp = [](int64_t v, int64_t hi) { return std::max<int64_t>(0, std::min(v, hi)); };
    // clamp the origin and the size separately so that x + rw cannot overflow
    const int64_t big = 1 << 20;
    x = std::max(-big, std::min(x, big));
    y = std::max(-big, std::min(y, big));
    const int64_t x1 = clamp(x + clamp(rw, 2 * big), w->width), y1 = clamp(y + clamp(rh, 2 * big), w->height);
    const uint8_t px[3] = {static_cast<uint8_t>(clamp(r, 255)), static_cast<uint8_t>(clamp(g, 255)),
                           static_cast<uint8_t>(clamp(b, 255))};
    for (int64_t j = clamp(y, w->height); j < y1; ++j)
        for (int64_t i = clamp(x, w->width); i < x1; ++i)
            std::copy_n(px, 3, w->canvas.data() + (j * w->width + i) * 3);
}
int64_t nz_video_writer_frame_handle(int64_t h) {
    auto w = writers.get(h);
    if (!w) return 0;
    std::lock_guard<std::mutex> lock(w->m);
    return w->addFrame();
}
int64_t nz_video_writer_close_handle(int64_t h) {
    auto w = writers.take(h);
    if (!w) return 0;
    std::lock_guard<std::mutex> lock(w->m);
    return w->finish();
}
#endif
