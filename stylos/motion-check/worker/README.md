# StylosRender64

Windows 和 macOS CrossOver 共用一个 Windows x64 控制台程序。管理器把它与 x86 缓存 DLL 安装在 Stylos 同目录，调度器以 `CREATE_NO_WINDOW` 启动。需要独立执行时运行：

```powershell
StylosRender64.exe C:\Cut\Cut.sxf C:\Cache C:\Path\To\Stylos\Preference
```

输入工程按只读方式打开。渲染器冻结曝光表，每张用到的胶片在后台单独解码和渲染一次，仅保留非透明像素及源文件摘要。一个曝光的胶片全部就绪后，线程池优先按原层序合成该曝光。内存不足时，释放本轮的共享胶片并降低并发数，只重试受影响的曝光。单线程仍无法保留共享胶片时，逐个曝光直接合成。胶片和 100% 合成帧在同目录写完临时文件后原子发布。前台校验依赖、尺寸、解压长度和 SHA-256 摘要（LZ4 帧校验压缩块，旧版帧校验像素），再将 BGRX 写入 Stylos 的显示位图。

`rebuild/` 包含从 RETAS_Studio_rebuild 选取的摄影表、CutFolder、画稿解码、渲染及其编译依赖。后台使用 Stylos 2.6 的合成规则，PaintMan 的运算规则由独立的渲染配置保留。

使用 CMake 3.25+ 和 Python 运行 `build.py --build BUILD --out OUTPUT/StylosRender64.exe`。默认使用 Visual Studio 2022 x64。也可将 x64 MinGW-w64 GCC（支持 C++23）和 Ninja 加入 PATH，并设置 `$env:CMAKE_GENERATOR='Ninja'`。脚本在构建目录下载并校验依赖源码。已安装静态 zlib、libpng 和 libjpeg-turbo 时，也可直接用本目录的 CMake 项目构建。[第三方软件声明](THIRD-PARTY.txt)

比较工具读取 LZ4 帧需要 Python 的 lz4 模块，可用 `python -m pip install lz4` 安装。比较两个渲染器时，可运行 `python compare_renderers.py 基线.exe 新版.exe 摄影表.sxf Preference目录`。两个进程分别使用空缓存。脚本报告耗时，并校验曝光编号、画面尺寸和每个曝光的像素摘要。

Stylos 通过 `--serve` 启动与宿主同生命周期的服务。32 位宿主向服务发送当前曝光的有序胶片清单。前台请求通过命名事件同步，通过文件映射传回原尺寸 BGRX 像素，显示缩放使用宿主的 GDI 位图。未保存的修正使用仅在此次请求中有效的只读像素映射。命令行直接传入摄影表时仍会在完成后退出。
