<div align="center">

# 🎵 0rhxPlayer Desktop

### 轻量、现代、Material 3 设计的桌面本地音乐播放器(原生 Qt 6)

[English](README.md) | **简体中文**

</div>

---

## 功能

- **🎧 本地音频播放**:Un4seen BASS 引擎直通 WASAPI,支持 FLAC / WAV / APE / MP3 / AAC / OGG / Opus 解码。
- **🎛️ 10 段均衡器**:±12 dB Biquad EQ,内置预设与前级增益。
- **📜 歌词与元数据**:支持内嵌标签与外部 `.lrc`,逐行双语歌词同步。
- **🎨 Material 3 界面**:纯色 Flat M3 设计,种子色动态取色,系统 / 深色 / 浅色主题。
- **🌐 多语言**:English、简体中文、日本語。
- **🧩 插件系统**:可扩展插件,支持自定义音频源与服务。
- **📂 媒体库管理**:按标签页排序,媒体库内显示排序徽标。
- **📋 播放列表与收藏**:创建播放列表并标记收藏曲目。
- **📦 多平台产物**:Windows x64/arm64 安装包与便携版,Linux x64/arm64 AppImage 与便携版。

## 下载

发布版本二进制文件见 [发布页](https://github.com/RinCynar/0rhxPlayer-Desktop/releases)。

## 构建(Windows)

环境要求:Qt 6.8.2(MinGW 13.1.0,64 位)、CMake ≥ 3.20、Ninja、C++20。

```bash
cmake -B build -G Ninja
cmake --build build
```

BASS 运行库已随仓库置于 `libs/bass/`,构建时自动部署。

## 许可证

基于 [MIT License](LICENSE) 发布。

## 反馈

产品讨论与反馈:[1138431986](https://qm.qq.com/q/1138431986)
