<div align="center">

# 🎵 0rhxPlayer Desktop

### A Lightweight & Modern Material 3 Local Music Player for Desktop (Native Qt 6)

**English** | [简体中文](README_zh.md)

</div>

---

## Features

- **🎧 Local Audio Playback**: Un4seen BASS engine with WASAPI exclusive output, FLAC / WAV / APE / MP3 / AAC / OGG / Opus decoding.
- **🎛️ 10-Band Equalizer**: ±12 dB Biquad EQ with presets and pre-amp gain.
- **📜 Lyrics & Metadata**: Embedded tags and external `.lrc` support, line-by-line synchronized bilingual lyrics.
- **🎨 Material 3 UI**: Flat M3 design, dynamic seed-color theming, system / dark / light modes.
- **🌐 i18n**: English, 简体中文, 日本語.
- **🧩 Plugin System**: Extensible plugins for custom audio sources and services.
- **📂 Library Management**: Per-tab sorting with sort badges across the media library.
- **📋 Playlists & Favorites**: Build playlists and mark favorite tracks.
- **📦 Multi-Platform Artifacts**: Windows x64/arm64 setup and portable builds, Linux x64/arm64 AppImage and portable archives.

## Download

Release binaries are available on the [Releases page](https://github.com/RinCynar/0rhxPlayer-Desktop/releases).

## Build (Windows)

Requirements: Qt 6.8.2 (MinGW 13.1.0, 64-bit), CMake ≥ 3.20, Ninja, C++20.

```bash
cmake -B build -G Ninja
cmake --build build
```

The BASS runtime libraries are bundled under `libs/bass/` and deployed automatically by the build.

## License

Distributed under the [MIT License](LICENSE).

## Feedback

Product discussion and feedback: [1138431986](https://qm.qq.com/q/1138431986)
