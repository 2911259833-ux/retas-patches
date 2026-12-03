# 导出动检预览视频

保存摄影表和胶片，选择 **摄影表 → 运动检查 → 导出**。插件按已保存律表的帧率、动检所选的原画或动画曝光层、画幅及背景设置导出无声 MP4、AVI 或 MKV（MPEG-4 Part 2）。停格和空曝都占用原有的帧数。已缓存的曝光直接复用，缺少的合成帧由动检渲染器准备。时间轴调板中的临时勾选和播放区间只用于预览。

**环境设置 → 插件 → 导出动检预览视频** 可选择默认导出格式（MP4、AVI 或 MKV）、默认位置、是否每次询问、默认文件名，以及文件夹名、曝光层名和 LO 标记。目录和文件名留空时使用摄影表的位置和名称。关闭询问后遇到同名文件会顺延编号。后台任务窗口可查看导出进度或取消，完成时才发布目标文件。

需要后台任务 1.2.0、后台胶片缓存 1.1.2 和后台曝光缓存 1.1.0 或兼容的新版本。两个动检插件可分别安装。

## FFmpeg 许可与构建

此插件使用 FFmpeg 的共享库，按 LGPL 2.1 或更高版本分发。安装包根目录的 `ffmpeg-7.1.3.tar.xz` 是与 DLL 对应的完整上游源码，`FFmpeg-LGPL-2.1.txt` 是许可证，`build-ffmpeg.sh` 是实际构建脚本，`encoder.c` 是本项目的 BSD 编码适配器。FFmpeg 源码未经修改。允许用户替换兼容 DLL，并为调试修改后的库进行逆向工程。插件管理器将编码器和 FFmpeg DLL 放在本插件的私有目录。

Windows 下准备 Zig 0.13、MSYS2 bash、make、diffutils、NASM、curl、tar 和 x64 MinGW-w64 GCC。让 bash 可在 PATH 找到目标编译器和 binutils。默认使用 `C:\msys64\usr\bin\bash.exe` 和 `x86_64-w64-mingw32-gcc`，可分别用 `RETAS_MSYS_BASH` 与 `RETAS_FFMPEG_CC` 指定。运行 `python tools/build_plugins.py --only motion-export` 即可构建安装包。离线构建可用 `RETAS_FFMPEG_SOURCE` 指向对应源码压缩包。脚本会验证 SHA-256，并检查配置的许可证和 DLL 导入表。单独重建编码器时，在含脚本和 `encoder.c` 的目录运行 `bash build-ffmpeg.sh 输出目录 源码压缩包所在目录`。

分发此插件时保留随包源码、许可证与构建脚本，在下载页注明 FFmpeg 及其许可证，并指向含对应源码的同一下载包。[FFmpeg 许可说明](https://ffmpeg.org/legal.html)

作者　珠峰
