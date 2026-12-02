# QtVideoWidgetDemo

此项目为 Qt RTSP 视频播放器 demo，使用 FFmpeg 库进行解码，使用 QtOpenGL 进行渲染。

此构建适用于以下环境：
- MSVC v143/v145，x64
- Qt 6.8.3 msvc2022_64，最低兼容 Qt 6.5
- C++17
- FFmpeg 8.0 x64

```
  libavutil      60. 8.100
  libavcodec     62.11.100
  libavformat    62. 3.101
  libswscale      9. 1.100
  libswresample   6. 1.100
```

## 播放方式

界面顶部下拉框切换两条播放路径，地址栏同时接受 `rtsp://…` 与本地文件路径：

- **OpenGL（FFmpeg 解码）**：自研 `RtspDecoder` + `GLVideoWidget`，3.3 core 渲染。
- **Qt 内置（QMediaPlayer）**：`QMediaPlayer` + `QVideoWidget`，走 Qt Multimedia 后端
  （本机装的是 FFmpeg 后端插件，可用环境变量 `QT_MEDIA_BACKEND=ffmpeg|windows` 指定）。

## 渲染要求

OpenGL 3.3 core：`main()` 在 `QApplication` 之前把默认 `QSurfaceFormat` 设为 3.3
CoreProfile；shader 为 GLSL 330，顶点属性记录在显式 VAO 上，YUV 三平面用
`GL_R8`/`GL_RED`（core profile 已移除 `GL_LUMINANCE`）。拿不到 3.3 core 时
`initializeGL` 打印错误并停止绘制，不做静默降级。
