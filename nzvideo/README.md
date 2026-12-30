# nzvideo (nz.video)

Liaison C++ → FFmpeg (libavformat, libavcodec, libswscale ; LGPL). `nzc` la lie automatiquement.

| Système | FFmpeg |
|---|---|
| Linux | `apt install pkg-config libavformat-dev libavcodec-dev libswscale-dev libavutil-dev` |
| Windows | build « lgpl-shared » de BtbN/FFmpeg-Builds, puis `-DFFMPEG_ROOT=C:/ffmpeg` |
| macOS | `brew install ffmpeg pkg-config`, puis `-DNZ_VIDEO_SYSTEM_FFMPEG=ON` |

Sans FFmpeg, la bibliothèque est un stub : `Video.available()` renvoie `false`.

Sous Linux, un programme utilisant `nz.video` a besoin de FFmpeg installé sur la machine cible.

Exemple : `nzc run examples/video`.
