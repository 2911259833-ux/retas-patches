# 后台位图线条识别

安装「后台任务」「多胶片画布」和「后台加载胶片」1.1.0 或更新版本，再启用本插件。可在「环境设置 → 位图线条识别」选择算法。

默认的 **Keypoint-Driven Line Drawing Vectorization via PolyVector Flow** 完全在本地 x64 C++ 进程内运行。包内附带训练好的 PyramidalNet 权重、ncnn 和原生几何求解器。关键点预测使用相同的 FP32 模型。图层达到四个输入图块时，默认在首块实测 CPU 和 Vulkan 耗时，后续图块使用较快的一方。曲线拓扑和 PolyVector Flow 在 CPU 上按原图分辨率计算。支持只有 Intel 核显的 Windows x64 电脑。设置环境变量 `STYLOS_RASTER_DEVICE=cpu` 可固定使用 CPU，设置为 `vulkan` 可跳过测速并优先使用 Vulkan，重启 Stylos 后生效。系统需有 Microsoft Visual C++ 2015–2022 x64 运行库。默认方法无需 Python、CUDA 或联网下载模型。

在「环境设置 → 位图线条识别」选择 **快速中心线（分块细化）** 并确定，可在当前已打开的胶片上立即换用 x64 C++ 快速识别。它在原始分辨率上估计纸张底色，用 64 × 64 块的最暗像素排除空白，再细化笔迹并追踪交叉点和闭环。跨块沿相邻原像素接续。淡色并行线、扫描纸纹和宽色块有时会得到与 PolyVector Flow 不同的线段。该方法按 CPU 能力自动选择通用、AVX2 或 AVX-512BW 内核，使用后台任务授予的线程数，最多四个。安装后仍默认使用 PolyVector Flow。两种方法的整页时间、几何差异和 Intel 核显精度实测见[性能测试](BENCHMARKS.md)。

后台胶片加载成功后，插件读取当前版本的胶片，遇到光栅图层就向后台任务队列提交识别任务。加载优先级为 0，识别为 −1。默认后端按后台任务授予的线程数并行平滑曲线，最多使用四个线程。有新的加载批次时，识别会让出预算，随后继续使用已生成的缓存。矢量胶片跳过。已打开的当前胶片和后台补载的相邻胶片都会触发检查。支持 CEL、DGA 和直接作为胶片打开的 JPG、JPEG、PNG、BMP、TIF、TIFF、TGA。重新启用光栅识别时会补查当前画布已加载的胶片。光栅识别开关在「环境设置 → 线条选中」。

选线和预加载按同一规则合成独立图层，使用图像内容、尺寸和算法生成缓存键。后续选择相同图层时直接读取识别结果。改笔、切换方法、移动笔迹都会生成相应的新结果。选线使用独立的 .lsh 索引缓存按像素排列的线段编号和原图弧长，随几何缓存共同清理。快速方法从原图抽样估计纸张亮度，以处理蓝纸等有色扫描件。当前进程的缓存位于 `%TEMP%\StylosRasterLines`。可选推理插件各自安装在方法列表中。

算法依据见[论文及作者代码](https://github.com/ivanpuhachov/line-drawing-vectorization-polyvector-flow)。本包使用 [polyvec 0.1.0](https://pypi.org/project/polyvec/0.1.0/) 维护的 C++ 无界面适配和 HiGHS 求解器。第三方授权位于安装包的 `payload/native/licenses`。

## 从源码构建

使用 Windows x64 UCRT MinGW-w64 的 g++、objdump、Ninja、CMake 和项目标准的 Zig 0.13 工具链。把 MinGW-w64 的 bin 加入 PATH。在仓库根目录通过 `tools/build_plugins.py --only raster-lines --build-dir <缓存目录>` 构建；使用 MinGW 时将 CMAKE_GENERATOR 设为 Ninja。构建程序校验依赖 SHA-256，缓存数值库和中间产物。安装包只携带运行所需的原生程序、库、权重及授权文件。
