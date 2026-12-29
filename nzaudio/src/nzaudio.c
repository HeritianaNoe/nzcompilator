/**
 * nzaudio implementation — stb_image + miniaudio for NZ.
 *
 * Build: compile this file together with the two single-header libraries
 * (define the implementation macros once). Link into a shared library
 * (libnzaudio.so / nzaudio.dll / libnzaudio.dylib) or statically into the
 * NZ runtime when desired.
 */
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_NO_THREAD_LOCALS
#include "../../third_party/stb/stb_image.h"
#include "../../third_party/stb/stb_image_write.h"

#define MINIAUDIO_IMPLEMENTATION
#include "../../third_party/miniaudio/miniaudio.h"

#include "nz/nzaudio.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

/* ---- Minimal NzIntArray layout (must match runtime/nz_runtime.h) -------- */
typedef struct NzObject {
    int32_t refcount;
    void (*destroy)(struct NzObject*);
} NzObject;

typedef struct {
    NzObject  header;
    int64_t*  data;
    int64_t   length;
    int64_t   capacity;
} NzIntArray;

/* We allocate simple arrays ourselves; the NZ GC will reclaim them when
 * the program uses the GC runtime. For non-GC builds the caller must free. */
static NzIntArray* make_int_array(int64_t n) {
    NzIntArray* a = (NzIntArray*)calloc(1, sizeof(NzIntArray));
    if (!a) return NULL;
    a->header.refcount = 1;
    a->length = n;
    a->capacity = n;
    if (n > 0) {
        a->data = (int64_t*)calloc((size_t)n, sizeof(int64_t));
        if (!a->data) { free(a); return NULL; }
    }
    return a;
}

/* ---- Image handles ------------------------------------------------------ */
typedef struct {
    int width, height, channels;
    unsigned char* data;   /* owned, free with stbi_image_free / free */
} NzImageRec;

static NzImageRec* img_from(int64_t h) {
    return (NzImageRec*)(intptr_t)h;
}

int nz_image_available(void) { return 1; }

int64_t nz_image_load_handle(const char* path) {
    if (!path) return 0;
    int w = 0, h = 0, c = 0;
    unsigned char* pixels = stbi_load(path, &w, &h, &c, 0);
    if (!pixels) return 0;
    NzImageRec* rec = (NzImageRec*)calloc(1, sizeof(NzImageRec));
    if (!rec) { stbi_image_free(pixels); return 0; }
    rec->width = w;
    rec->height = h;
    rec->channels = c;
    rec->data = pixels;
    return (int64_t)(intptr_t)rec;
}

void nz_image_free_handle(int64_t handle) {
    NzImageRec* rec = img_from(handle);
    if (!rec) return;
    if (rec->data) stbi_image_free(rec->data);
    free(rec);
}

int64_t nz_image_width_handle(int64_t handle) {
    NzImageRec* rec = img_from(handle);
    return rec ? (int64_t)rec->width : 0;
}

int64_t nz_image_height_handle(int64_t handle) {
    NzImageRec* rec = img_from(handle);
    return rec ? (int64_t)rec->height : 0;
}

int64_t nz_image_channels_handle(int64_t handle) {
    NzImageRec* rec = img_from(handle);
    return rec ? (int64_t)rec->channels : 0;
}

void* nz_image_pixels_handle(int64_t handle) {
    NzImageRec* rec = img_from(handle);
    if (!rec || !rec->data) return NULL;
    int64_t n = (int64_t)rec->width * rec->height * rec->channels;
    NzIntArray* a = make_int_array(n);
    if (!a) return NULL;
    for (int64_t i = 0; i < n; i++) a->data[i] = (int64_t)rec->data[i];
    return a;
}

int nz_image_save_png_handle(int64_t handle, const char* path) {
    NzImageRec* rec = img_from(handle);
    if (!rec || !rec->data || !path) return 0;
    return stbi_write_png(path, rec->width, rec->height, rec->channels, rec->data, rec->width * rec->channels) != 0;
}

int64_t nz_image_create_handle(int64_t width, int64_t height, int64_t channels, void* pixels_array) {
    if (width <= 0 || height <= 0 || channels < 1 || channels > 4) return 0;
    int64_t n = width * height * channels;
    NzImageRec* rec = (NzImageRec*)calloc(1, sizeof(NzImageRec));
    if (!rec) return 0;
    rec->width = (int)width;
    rec->height = (int)height;
    rec->channels = (int)channels;
    rec->data = (unsigned char*)malloc((size_t)n);
    if (!rec->data) { free(rec); return 0; }
    memset(rec->data, 0, (size_t)n);
    if (pixels_array) {
        NzIntArray* a = (NzIntArray*)pixels_array;
        int64_t copy = a->length < n ? a->length : n;
        for (int64_t i = 0; i < copy; i++) {
            int64_t v = a->data[i];
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            rec->data[i] = (unsigned char)v;
        }
    }
    return (int64_t)(intptr_t)rec;
}

int64_t nz_image_get_pixel_handle(int64_t handle, int64_t x, int64_t y, int64_t channel) {
    NzImageRec* rec = img_from(handle);
    if (!rec || !rec->data) return 0;
    if (x < 0 || y < 0 || x >= rec->width || y >= rec->height) return 0;
    if (channel < 0 || channel >= rec->channels) return 0;
    size_t idx = ((size_t)y * (size_t)rec->width + (size_t)x) * (size_t)rec->channels + (size_t)channel;
    return (int64_t)rec->data[idx];
}

void nz_image_set_pixel_handle(int64_t handle, int64_t x, int64_t y, int64_t channel, int64_t value) {
    NzImageRec* rec = img_from(handle);
    if (!rec || !rec->data) return;
    if (x < 0 || y < 0 || x >= rec->width || y >= rec->height) return;
    if (channel < 0 || channel >= rec->channels) return;
    if (value < 0) value = 0;
    if (value > 255) value = 255;
    size_t idx = ((size_t)y * (size_t)rec->width + (size_t)x) * (size_t)rec->channels + (size_t)channel;
    rec->data[idx] = (unsigned char)value;
}

/* ---- Audio (miniaudio) -------------------------------------------------- */
static ma_engine g_engine;
static int       g_engine_ready = 0;

typedef struct {
    ma_sound sound;
    int      loaded;
    float    volume;
} NzSoundRec;

static NzSoundRec* snd_from(int64_t h) {
    return (NzSoundRec*)(intptr_t)h;
}

int nz_audio_available(void) { return 1; }

int nz_audio_init(void) {
    if (g_engine_ready) return 1;
    ma_result r = ma_engine_init(NULL, &g_engine);
    if (r != MA_SUCCESS) return 0;
    g_engine_ready = 1;
    return 1;
}

void nz_audio_shutdown(void) {
    if (!g_engine_ready) return;
    ma_engine_uninit(&g_engine);
    g_engine_ready = 0;
}

int64_t nz_sound_load_handle(const char* path) {
    if (!path) return 0;
    if (!g_engine_ready) {
        if (!nz_audio_init()) return 0;
    }
    NzSoundRec* rec = (NzSoundRec*)calloc(1, sizeof(NzSoundRec));
    if (!rec) return 0;
    rec->volume = 1.0f;
    ma_result r = ma_sound_init_from_file(&g_engine, path, 0, NULL, NULL, &rec->sound);
    if (r != MA_SUCCESS) {
        free(rec);
        return 0;
    }
    rec->loaded = 1;
    return (int64_t)(intptr_t)rec;
}

void nz_sound_free_handle(int64_t handle) {
    NzSoundRec* rec = snd_from(handle);
    if (!rec) return;
    if (rec->loaded) {
        ma_sound_uninit(&rec->sound);
        rec->loaded = 0;
    }
    free(rec);
}

void nz_sound_play_handle(int64_t handle) {
    NzSoundRec* rec = snd_from(handle);
    if (!rec || !rec->loaded) return;
    ma_sound_start(&rec->sound);
}

void nz_sound_stop_handle(int64_t handle) {
    NzSoundRec* rec = snd_from(handle);
    if (!rec || !rec->loaded) return;
    ma_sound_stop(&rec->sound);
}

int nz_sound_is_playing_handle(int64_t handle) {
    NzSoundRec* rec = snd_from(handle);
    if (!rec || !rec->loaded) return 0;
    return ma_sound_is_playing(&rec->sound) ? 1 : 0;
}

void nz_sound_set_volume_handle(int64_t handle, double volume) {
    NzSoundRec* rec = snd_from(handle);
    if (!rec || !rec->loaded) return;
    if (volume < 0.0) volume = 0.0;
    if (volume > 1.0) volume = 1.0;
    rec->volume = (float)volume;
    ma_sound_set_volume(&rec->sound, rec->volume);
}

double nz_sound_get_volume_handle(int64_t handle) {
    NzSoundRec* rec = snd_from(handle);
    if (!rec) return 0.0;
    return (double)rec->volume;
}

double nz_sound_duration_handle(int64_t handle) {
    NzSoundRec* rec = snd_from(handle);
    if (!rec || !rec->loaded) return -1.0;
    float sec = 0.0f;
    if (ma_sound_get_length_in_seconds(&rec->sound, &sec) != MA_SUCCESS) return -1.0;
    return (double)sec;
}
