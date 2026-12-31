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

/* ---- NzIntArray layout (must match runtime/nz_runtime.h) ---------------- *
 * The library never allocates NZ arrays: the runtime does, so the GC owns them. */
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

/* ---- Handle registry ----------------------------------------------------- *
 * NZ code only sees opaque ids, never pointers: a forged, stale or already
 * freed id resolves to NULL instead of being dereferenced.
 * id = generation << 32 | (slot + 1). */
enum { NZ_H_IMAGE = 1, NZ_H_SOUND = 2 };
typedef struct { void* ptr; int kind; uint32_t gen; } NzSlot;
static NzSlot*     g_slots = NULL;
static size_t      g_nslots = 0;
static ma_spinlock g_slot_lock = 0;

static int64_t handle_new(void* ptr, int kind) {
    int64_t id = 0;
    ma_spinlock_lock(&g_slot_lock);
    size_t i = 0;
    while (i < g_nslots && g_slots[i].ptr) i++;
    if (i == g_nslots) {
        size_t n = g_nslots ? g_nslots * 2 : 16;
        NzSlot* grown = (NzSlot*)realloc(g_slots, n * sizeof(NzSlot));
        if (grown) {
            memset(grown + g_nslots, 0, (n - g_nslots) * sizeof(NzSlot));
            g_slots = grown;
            g_nslots = n;
        }
    }
    if (i < g_nslots) {
        g_slots[i].ptr = ptr;
        g_slots[i].kind = kind;
        g_slots[i].gen = (g_slots[i].gen + 1) & 0x7fffffffu;
        id = (int64_t)(((uint64_t)g_slots[i].gen << 32) | (uint64_t)(i + 1));
    }
    ma_spinlock_unlock(&g_slot_lock);
    return id;
}

static void* handle_lookup(int64_t id, int kind, int remove) {
    void* ptr = NULL;
    size_t slot = (size_t)((uint64_t)id & 0xffffffffu);
    ma_spinlock_lock(&g_slot_lock);
    if (slot >= 1 && slot <= g_nslots) {
        NzSlot* e = &g_slots[slot - 1];
        if (e->ptr && e->kind == kind && e->gen == (uint32_t)((uint64_t)id >> 32)) {
            ptr = e->ptr;
            if (remove) e->ptr = NULL;
        }
    }
    ma_spinlock_unlock(&g_slot_lock);
    return ptr;
}

/* ---- Image handles ------------------------------------------------------ */
typedef struct {
    int width, height, channels;
    unsigned char* data;   /* owned, free with stbi_image_free / free */
} NzImageRec;

static NzImageRec* img_from(int64_t h) {
    return (NzImageRec*)handle_lookup(h, NZ_H_IMAGE, 0);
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
    int64_t id = handle_new(rec, NZ_H_IMAGE);
    if (!id) { stbi_image_free(pixels); free(rec); }
    return id;
}

void nz_image_free_handle(int64_t handle) {
    NzImageRec* rec = (NzImageRec*)handle_lookup(handle, NZ_H_IMAGE, 1);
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

void nz_image_copy_pixels_handle(int64_t handle, void* out_array) {
    NzImageRec* rec = img_from(handle);
    NzIntArray* a = (NzIntArray*)out_array;
    if (!rec || !rec->data || !a || !a->data) return;
    int64_t n = (int64_t)rec->width * rec->height * rec->channels;
    if (a->length < n) n = a->length;
    for (int64_t i = 0; i < n; i++) a->data[i] = (int64_t)rec->data[i];
}

int nz_image_save_png_handle(int64_t handle, const char* path) {
    NzImageRec* rec = img_from(handle);
    if (!rec || !rec->data || !path) return 0;
    return stbi_write_png(path, rec->width, rec->height, rec->channels, rec->data, rec->width * rec->channels) != 0;
}

int64_t nz_image_create_handle(int64_t width, int64_t height, int64_t channels, void* pixels_array) {
    if (width <= 0 || height <= 0 || channels < 1 || channels > 4) return 0;
    /* bounded before multiplying, so the size cannot overflow */
    if (width > 32768 || height > 32768 || width * height * channels > (1 << 28)) return 0;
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
    int64_t id = handle_new(rec, NZ_H_IMAGE);
    if (!id) { free(rec->data); free(rec); }
    return id;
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
    return (NzSoundRec*)handle_lookup(h, NZ_H_SOUND, 0);
}

int nz_audio_available(void) { return 1; }

int nz_audio_init(void) {
    if (g_engine_ready) return 1;
    ma_engine_config config = ma_engine_config_init();
    if (getenv("NZ_HEADLESS")) {          /* CI: decode without a sound card */
        config.noDevice = MA_TRUE;
        config.channels = 2;
        config.sampleRate = 48000;
    }
    ma_result r = ma_engine_init(&config, &g_engine);
    if (r != MA_SUCCESS) return 0;
    g_engine_ready = 1;
    return 1;
}

void nz_audio_shutdown(void) {
    if (!g_engine_ready) return;
    /* sounds belong to the engine: release them first; their ids stay safe to use */
    for (size_t i = 0; i < g_nslots; i++) {
        if (g_slots[i].ptr && g_slots[i].kind == NZ_H_SOUND) {
            NzSoundRec* rec = (NzSoundRec*)g_slots[i].ptr;
            if (rec->loaded) ma_sound_uninit(&rec->sound);
            g_slots[i].ptr = NULL;
            free(rec);
        }
    }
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
    int64_t id = handle_new(rec, NZ_H_SOUND);
    if (!id) { ma_sound_uninit(&rec->sound); free(rec); }
    return id;
}

void nz_sound_free_handle(int64_t handle) {
    NzSoundRec* rec = (NzSoundRec*)handle_lookup(handle, NZ_H_SOUND, 1);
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
