/**
 * nzaudio — C ABI for NZ media libraries (nz.images + nz.audio).
 *
 * Backends:
 *   - Images : stb_image / stb_image_write (public domain)
 *   - Audio  : miniaudio (public domain / MIT-0)
 *
 * Integer handles are used so NZ `int` (i64) can hold opaque pointers
 * without exposing C++ layout. Handles are never 0 on success.
 */
#ifndef NZ_NAUDIO_H
#define NZ_NAUDIO_H

#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#  ifdef NZAUDIO_EXPORTS
#    define NZ_API __declspec(dllexport)
#  else
#    define NZ_API __declspec(dllimport)
#  endif
#else
#  define NZ_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Availability ------------------------------------------------------- */
NZ_API int  nz_image_available(void);
NZ_API int  nz_audio_available(void);

/* ---- Images (stb) ------------------------------------------------------- */
NZ_API int64_t nz_image_load_handle(const char* path);
NZ_API void    nz_image_free_handle(int64_t handle);
NZ_API int64_t nz_image_width_handle(int64_t handle);
NZ_API int64_t nz_image_height_handle(int64_t handle);
NZ_API int64_t nz_image_channels_handle(int64_t handle);
/* Returns a newly allocated NzIntArray* (caller owns via GC / nz_release).
 * The array contains width*height*channels bytes as int64 values 0..255. */
NZ_API void    nz_image_copy_pixels_handle(int64_t handle, void* out_array);
NZ_API int     nz_image_save_png_handle(int64_t handle, const char* path);
NZ_API int64_t nz_image_create_handle(int64_t width, int64_t height, int64_t channels, void* pixels_array);
NZ_API int64_t nz_image_get_pixel_handle(int64_t handle, int64_t x, int64_t y, int64_t channel);
NZ_API void    nz_image_set_pixel_handle(int64_t handle, int64_t x, int64_t y, int64_t channel, int64_t value);

/* ---- Audio (miniaudio) -------------------------------------------------- */
NZ_API int     nz_audio_init(void);
NZ_API void    nz_audio_shutdown(void);
NZ_API int64_t nz_sound_load_handle(const char* path);
NZ_API void    nz_sound_free_handle(int64_t handle);
NZ_API void    nz_sound_play_handle(int64_t handle);
NZ_API void    nz_sound_stop_handle(int64_t handle);
NZ_API int     nz_sound_is_playing_handle(int64_t handle);
NZ_API void    nz_sound_set_volume_handle(int64_t handle, double volume);
NZ_API double  nz_sound_get_volume_handle(int64_t handle);
NZ_API double  nz_sound_duration_handle(int64_t handle);

#ifdef __cplusplus
}
#endif

#endif /* NZ_NAUDIO_H */
