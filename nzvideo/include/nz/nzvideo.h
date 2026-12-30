/* nzvideo — C ABI of nz.video. Backend: FFmpeg (libavformat/libavcodec/libswscale, LGPL).
 * NZ `int` is int64_t. Handles are opaque ids (0 = failure), never raw pointers. */
#ifndef NZ_NZVIDEO_H
#define NZ_NZVIDEO_H
#include <stdint.h>

#ifdef _WIN32
#  define NZV_API __declspec(dllexport)
#else
#  define NZV_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif
NZV_API int64_t nz_video_available(void);
NZV_API const char* nz_video_last_error(void);

NZV_API int64_t nz_video_open_handle(const char* path);
NZV_API void    nz_video_close_handle(int64_t h);
NZV_API int64_t nz_video_width_handle(int64_t h);
NZV_API int64_t nz_video_height_handle(int64_t h);
NZV_API double  nz_video_fps_handle(int64_t h);
NZV_API double  nz_video_duration_handle(int64_t h);
NZV_API const char* nz_video_codec_handle(int64_t h);
NZV_API int64_t nz_video_read_frame_handle(int64_t h);
NZV_API int64_t nz_video_seek_handle(int64_t h, double seconds);
NZV_API double  nz_video_position_handle(int64_t h);
NZV_API int64_t nz_video_pixel_handle(int64_t h, int64_t x, int64_t y, int64_t channel);
NZV_API int64_t nz_video_save_frame_handle(int64_t h, const char* pngPath);

NZV_API int64_t nz_video_writer_open_handle(const char* path, int64_t width, int64_t height, int64_t fps);
NZV_API void    nz_video_writer_fill_handle(int64_t w, int64_t x, int64_t y, int64_t rw, int64_t rh,
                                            int64_t r, int64_t g, int64_t b);
NZV_API int64_t nz_video_writer_frame_handle(int64_t w);
NZV_API int64_t nz_video_writer_close_handle(int64_t w);
#ifdef __cplusplus
}
#endif
#endif
