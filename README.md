# retas-patches

Stylos 插件管理器支持 RETAS STUDIO Stylos 2.6.0（Windows x86），也能为已验证的 2.5.8 安装兼容的文件和镜像补丁。你可以按需安装插件，查看已安装的版本，启用或停用组件，也可以备份和恢复插件及其启用状态。

## 安装插件

1. 在 GitHub 最新发行页的 **Assets** 中下载 插件管理器 ZIP 和需要的插件 ZIP。只解压管理器，插件保留 ZIP 格式。[下载最新发行版](https://github.com/kevin-zf1123/retas-patches/releases/latest)
2. 首次安装前，先启动一次 Stylos，保存画稿并退出。运行解压后的 `StylosPluginManager.exe`，选择平时使用的 `Stylos.exe`。
3. 点击 **从安装包安装…**，可一次选择多个插件 ZIP。管理器 0.6.2 起也可直接拖入插件 ZIP 或分发合集。点击 **应用更改**，完成后再启动 Stylos。

管理器 0.4.1 起可直接导入整个分发包或完整包，例如 `Stylos-Distribution-0.4.2.zip` 和 `Stylos-All-0.4.2.zip`。其中的功能插件统一加入待应用列表，随附的管理器、DevKit、许可证和使用手册会自动跳过。

2.6.0 可以从 Stylos 的 **编辑 → 设置 → 插件管理器…** 查看组件。导入同一插件的新版本即可更新。停用会保留安装包，方便以后重新启用。[插件安装手册](docs/manuals/README.md#安装和停用) · [管理器备份与恢复说明](plugin-manager/README.md)

## 开放插件系统与构建

管理器和插件分别构建。每个 DevKit 插件 ZIP 都带有自己的清单，声明插件 ID、版本和模块。管理器按清单安装组件，Stylos 启动时加载已启用的模块。

| 目录 | 职责 |
|---|---|
| [plugin-manager](plugin-manager/) | 包管理界面、事务、备份、地址分配和宿主加载器 |
| [retas-devkit](retas-devkit/) | 公开 C ABI、打包工具、宿主适配和独立插件示例 |
| [better-canvas](better-canvas/) 与 [stylos](stylos/) | 各插件的源码、清单和构建配置 |
| [tools/build_plugins.py](tools/build_plugins.py) | 构建本仓库维护的插件；第三方作者可直接使用 DevKit |

Windows 构建需要 Python 3、pefile、LIEF、Zig 0.13、x86 TCC 和 .NET Framework 4.x。管理器只需要两个原始基线 `chs/base.exe`、`chs-laa/base.exe`，独立于插件构建。生成动检、高 DPI 和中割组件还需要按 `<变体>/<阶段>.exe` 放置的参考镜像。动检的 64 位渲染器另需 x64 C++23 工具链和 CMake 3.25 以上。构建视频导出组件时，还需 MSYS2 和 x64 MinGW-w64 来生成 FFmpeg 共享库。[视频导出构建说明](stylos/motion-export/README.md)

默认按组件归档。插件 ZIP 写入 `packages/<插件 ID>/<plugin.json 中的版本>/`，管理器和 SDK 分别写入 `packages/plugin-manager/<版本>/` 和 `packages/retas-devkit/<版本>/`。

```powershell
cmake -S . -B build -DSTYLOS_HOST_DIR=D:/refs
cmake --build build --target plugin-manager
cmake --build build --target fast-navigation
cmake --build build --target packages
```

生成完整的 `latest` 发行目录时，使用独立的构建目录并打开 `RETAS_BUILD_LATEST`。管理器、SDK、全部 Windows 插件和两个 CrossOver 插件直接写入 `packages/latest/`。同名 ZIP 在新包写完后替换。默认的版本构建仍可按目标单独构建 CrossOver 插件。

```powershell
cmake -S . -B build-latest -DSTYLOS_HOST_DIR=D:/refs -DRETAS_BUILD_LATEST=ON
cmake --build build-latest --target packages
```

Python 构建入口按清单 ID 选包。`--PACKAGE` 可列出一个或多个 ID，支持 `plugin-manager`、`retas-devkit` 及两个 CrossOver 包。省略时构建全部。指定包时只构建所列包；安装时仍按插件清单检查依赖。`--OUTDIR` 将 ZIP 直接写入指定目录；省略时使用按组件、版本归档的默认位置。仍可使用 `--only`、`--out` 或 `--latest`。

```powershell
python tools/build_plugins.py --PACKAGE config-backup modifier-manager brush-resize hold-rotate-eraser --OUTDIR D:/release/stylos
python tools/build_plugins.py --PACKAGE retas-devkit
python tools/build_plugins.py --PACKAGE ALL --refs D:/refs
python tools/build_plugins.py --PACKAGELIST distribute.txt --OUTDIR D:/release/distribution --refs D:/refs
python tools/build_plugins.py --refs D:/refs
```

组件 ZIP 的命名为 `名称-组件版本.zip`，默认归档、`--OUTDIR` 和 `--latest` 均采用此规则。合集使用独立指定的发行版本。下面的命令将已构建目录中的分发组件组合为 `Stylos-Distribution-0.4.2.zip`，并保留手册。

```powershell
python tools/package_bundle.py D:/release/distribution Stylos-Distribution 0.4.2 --PACKAGELIST distribute.txt --MANUAL --OUTDIR D:/release
```

`--OUTDIR` 会为输出目录生成分发 README，并附上项目许可证、贡献指南和贡献者名单。README 链接到目录中实际存在的组件 ZIP。加 `--MANUAL` 可将本次构建的组件手册及索引直接写入 `manuals/`；归档整个输出目录即可保留这个结构。已随包提供的文档优先使用相对链接，源码参考链接指向项目仓库。CMake 对应开关为 `-DMANUAL=ON`。不指定输出目录时，`--MANUAL` 会在各组件原有的版本输出目录内生成手册。

插件构建配方必须声明自身许可证。例如在 `stylos/brush-resize/build.json` 中写 `"licenseFile": "../../LICENSE"`，或用 `licenseText` 直接提供正文。打包器将其写入组件 ZIP 根目录的 `LICENSE`，`notices` 列出的第三方声明单独保留。

CMake 的聚合目标 `packages` 同样接受配置选项，例如 `cmake -S . -B build -D"PACKAGE=config-backup;modifier-manager;brush-resize" -DOUTDIR=D:/release/stylos`，然后运行 `cmake --build build --target packages`。

`--PACKAGELIST` 接受一个或多个 UTF-8 列表文件，也可以重复传入。每行写 `包ID : on` 或 `包ID : off`，支持空行和 `#` 注释。使用列表时从空集合开始，后读的条目覆盖前面的同名条目；同时传入的 `--PACKAGE` 会在最后追加，`--PACKAGE ALL` 总是选中全部。CMake 对应参数为 `-D"PACKAGELIST=distribute.txt;local.txt"`。示例 [distribute.txt](distribute.txt) 仅在显式指定时采用，默认分发清单排除两个 CrossOver 包、高 DPI、Windows Ink 和原生数位板坐标修正。

## Stylos 2.6.0 · Windows x86

[插件中文使用手册](docs/manuals/README.md)

| 插件 | 源码 | 组件包 |
|---|---|---|
| 后台任务、资源配置与动检状态栏 | [background-tasks](stylos/background-tasks/) | `Stylos-BackgroundTasks-x86-1.2.0.zip` |
| 胶片切张与后台保存 | [async-save](stylos/async-save/) | `Stylos-Async-Save-x86-0.3.3.zip` |
| 配置备份管理器 | [config-backup](stylos/config-backup/) | `Stylos-ConfigBackup-x86-1.0.1.zip` |
| 备份插件启用状态 | [environment-backup](stylos/environment-backup/) | `Stylos-EnvironmentBackup-x86-1.0.1.zip` |
| 修饰键、临时工具和透光台前缀 | [modifier-manager](stylos/modifier-manager/) | `Stylos-Modifier-Manager-x86-1.5.1.zip` |
| 拖动缩放画布 | [drag-zoom](better-canvas/zoom/drag-zoom/) | `Stylos-Drag-Zoom-x86-1.1.0.zip` |
| 拖拽调整笔刷大小 | [brush-resize](stylos/brush-resize/) | `Stylos-Brush-Resize-x86-1.1.0.zip` |
| 备份、导入或恢复快捷键 | [shortcut-backup](stylos/shortcut-backup/) | `Stylos-Shortcut-Backup-x86-1.1.1.zip` |
| 分配单键标点 | [extended-shortcuts](stylos/extended-shortcuts/) | `Stylos-Extended-Shortcuts-x86-1.0.0.zip` |
| 同时启动多个窗口 | [multiple-instances](stylos/multiple-instances/) | `Stylos-Multiple-Instances-x86-1.0.0.zip` |
| F12 文件管理器打开与目录树展开加速 | [文件管理器加载加速](stylos/file-browser-acceleration/) | `Stylos-File-Browser-Acceleration-x86-1.0.1.zip` |
| 快速导航 | [fast-navigation](better-canvas/fast-navigation/) | `Stylos-Fast-Navigation-x86-0.2.0.zip` |
| 按屏幕轴水平或垂直翻转画布 | [canvas-flip](better-canvas/canvas-flip/) | `Stylos-Canvas-Flip-x86-0.1.0.zip` |
| 旋转快捷键与预览器登记 | [rotation-shortcuts](better-canvas/rotation-shortcuts/) | `Stylos-Rotation-Shortcuts-x86-0.3.3.zip` |
| 按住旋转画布与 Wacom 临时橡皮 | [hold-rotate-eraser](better-canvas/hold-rotate-eraser/) | `Stylos-Hold-Rotate-Eraser-x86-0.6.2.zip` |
| 鼠标指针中心滚轮缩放 | [mousewheel-zoom](better-canvas/zoom/mousewheel-zoom/) | `Stylos-Mousewheel-Zoom-x86-0.2.0.zip` |
| 双线性与双立方画布显示 | [anti-alias](better-canvas/zoom/anti-alias/) | `Stylos-Better-Canvas-Display-x86-0.2.0.zip` |
| 悬停选色平面 | [hover-plane-picker](stylos/hover-plane-picker/) | `Stylos-Hover-Plane-Picker-x86-1.1.3.zip` |
| 划动填充 | [slide-fill](stylos/slide-fill/) | `Stylos-Slide-Fill-x86-1.1.0.zip` |
| 中割对位 | [rotation-scale-inbetween](stylos/rotation-scale-inbetween/) | `Stylos-Inbetween-x86-0.2.1.zip` |
| 多胶片画布与增量预载 | [多胶片画布](stylos/multi-cel/)、[后台加载胶片](stylos/cel-preload/) | `Stylos-Multi-Cel-x86-1.4.2.zip`、`Stylos-Cel-Preload-x86-1.1.1.zip` |
| 在画布上选中线条、生成原生矢量图层 | [线条选中](stylos/line-selection/) | `Stylos-Line-Selection-0.4.0.zip` |
| Deep Sketch 可选识别后端 | [Deep Sketch · Implicit Surface Extraction](stylos/raster-deep-sketch/) | `StylosDeepSketch64-0.1.0.zip` |
| Involution Prediction 可选识别后端 | [Stroke Vectorization · Involution Prediction](stylos/raster-involution/) | `StylosInvolution64-0.1.0.zip` |
| 后台识别扫描稿与导入位图的线条 | [位图线条识别](stylos/raster-lines/) | `Stylos-Raster-Lines-0.3.1.zip` |
| 胶片时间轴、曝光与洋葱皮 | [时间轴](stylos/timeline/) | `Stylos-Timeline-0.4.1.zip` |
| 独立按键翻页与普通胶片数字键 | [更好的透光台翻页](stylos/better-light-paging/) | `Stylos-Better-Light-Paging-x86-1.0.2.zip` |
| 胶片及曝光缓存 | [胶片缓存](stylos/cel-cache/)、[曝光缓存](stylos/exposure-cache/) | `Stylos-Cel-Cache-x86-1.2.3.zip`、`Stylos-Exposure-Cache-x86-1.1.0.zip` |
| 透光台导航、同步与检视编辑 | [前后张](stylos/cel-navigation/)、[组同步](stylos/canvas-light-table/)、[翻页编辑](stylos/light-table-edit/) | `Stylos-Cel-Navigation-x86-1.0.1.zip`、`Stylos-Canvas-Light-Table-x86-1.1.2.zip`、`Stylos-Light-Table-Edit-x86-1.1.3.zip` |
| 摄影表动画检查 | [motion-check](stylos/motion-check/) | `Stylos-Motion-Check-x86-0.5.0.zip` |
| 动检时间轴、轨道勾选和画布播放 | [更好的动检播放](stylos/motion-timeline/) | `Stylos-Motion-Timeline-x86-1.2.3.zip` |
| 在后台按律表导出 MP4、AVI、MKV | [导出动检预览视频及 FFmpeg 许可](stylos/motion-export/) | `Stylos-Motion-Export-x86-1.1.2.zip`（含 FFmpeg 对应源码） |
| 原生绘王/Wacom 坐标修正 | [tablet-native](stylos/tablet-native/) | `Stylos-Native-Tablet-x86-0.2.0.zip` |
| Windows Ink 笔输入 | [windows-ink](stylos/windows-ink/) | `Stylos-Windows-Ink-x86-0.2.0.zip` |
| 高 DPI 界面 | [high-dpi](stylos/high-dpi/) | `Stylos-High-DPI-x86-0.2.0.zip` |
| Ridiculous Inbetweener（神经病中割） | [ridiculous-inbetweener](stylos/ridiculous-inbetweener/) | `Ridiculous-Inbetweener-x86-1.0.0.zip` |

管理器 0.7.0 支持点击表头排序，并能在恢复备份失败后选择停用或跳过个别插件。在 Stylos 2.6.0 的 **环境设置 → 插件** 选项卡中滚动选择需要配置的组件。原版插件目录可在 **环境 → 原版插件** 中设置。

## 许可证 / License / ライセンス

[贡献指南 / Contributing / 開発に参加する](CONTRIBUTING.md) · [贡献者 / Contributors / 貢献者](CONTRIBUTORS.md)

[BSD 3-Clause](LICENSE) · 补丁源码与安装器 / Patch source and installer / パッチのソースコードとインストーラ
