# nzaudio — native media backend for NZ

Provides the C ABI used by the standard packages:

- `nz.images` (stb_image + stb_image_write)
- `nz.audio`  (miniaudio)

## Build

```bash
cmake -S nzaudio -B build-nzaudio -DCMAKE_BUILD_TYPE=Release
cmake --build build-nzaudio -j
```

Produces `libnzaudio.so` (Linux), `nzaudio.dll` (Windows) or `libnzaudio.dylib` (macOS).

## Link from NZ

```bash
nzc run main.nz --link path/to/libnzaudio.so
```

When `nzaudio` is built beside the NZ compiler, `nzc` can be extended to auto-link it (same pattern as NZNative).

## Licence

- stb_image / stb_image_write — public domain
- miniaudio — public domain or MIT-0
- nzaudio wrapper — same licence as the NZ project
