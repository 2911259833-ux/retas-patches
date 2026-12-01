# retas-patches

Stylos 插件管理器支持 RETAS STUDIO Stylos 2.6.0（Windows x86），也能为已验证的 2.5.8 安装兼容的文件和镜像补丁。你可以按需安装插件，查看已安装的版本，启用或停用组件，也可以备份和恢复插件及其启用状态。

## 安装插件

1. 在 GitHub 最新发行页的 **Assets** 中下载 `Stylos-Plugin-Manager-x86.zip` 和需要的插件 ZIP。只解压管理器，插件保留 ZIP 格式。[下载最新发行版](https://github.com/kevin-zf1123/retas-patches/releases/latest)
2. 首次安装前，先启动一次 Stylos，保存画稿并退出。运行解压后的 `StylosPluginManager.exe`，选择平时使用的 `Stylos.exe`。
3. 点击 **从安装包安装…**，可一次选择多个插件 ZIP。点击 **应用更改**，完成后再启动 Stylos。

2.6.0 可以从 Stylos 的 **编辑 → 设置 → 插件管理器…** 查看组件。导入同一插件的新版本即可更新。停用会保留安装包，方便以后重新启用。[插件安装手册](docs/manuals/README.md#安装和停用) · [管理器备份与恢复说明](plugin-manager/README.md)

## 开放插件系统与构建

管理器和插件分别构建。每个 DevKit 插件 ZIP 都带有自己的清单，声明插件 ID、版本和模块。管理器按清单安装组件，Stylos 启动时加载已启用的模块。

| 目录 | 职责 |
|---|---|
| [plugin-manager](plugin-manager/) | 包管理界面、事务、备份、地址分配和宿主加载器 |
| [retas-devkit](retas-devkit/) | 公开 C ABI、打包工具、宿主适配和独立插件示例 |
| [better-canvas](better-canvas/) 与 [stylos](stylos/) | 各插件的源码、清单和构建配置 |
| [tools/build_plugins.py](tools/build_plugins.py) | 构建本仓库维护的插件；第三方作者可直接使用 DevKit |

Windows 构建需要 Python 3、pefile、LIEF、Zig 0.13、x86 TCC 和 .NET Framework 4.x。管理器只需要两个原始基线 `chs/base.exe`、`chs-laa/base.exe`，独立于插件构建。生成动检、高 DPI 和中割组件还需要按 `<变体>/<阶段>.exe` 放置的参考镜像。动检的 64 位渲染器另需 x64 C++23 工具链和 CMake 3.25 以上。默认按组件归档。插件 ZIP 写入 `packages/<插件 ID>/<plugin.json 中的版本>/`，管理器和 SDK 分别写入 `packages/plugin-manager/<版本>/` 和 `packages/retas-devkit/<版本>/`。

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

直接运行 Python 脚本也遵循相同布局。例如 `python tools/build_plugins.py --only hover-plane-picker` 生成版本归档，加 `--latest` 写入公共目录。插件、管理器和 DevKit 的构建脚本都接受 `--out <目录>` 指定精确输出位置。

## Stylos 2.6.0 · Windows x86

[插件中文使用手册](docs/manuals/README.md)

| 插件 | 源码 | 组件包 |
|---|---|---|
| 备份、导入或恢复快捷键 | [shortcut-backup](stylos/shortcut-backup/) | `Stylos-Shortcut-Backup-x86.zip` |
| 分配单键标点 | [extended-shortcuts](stylos/extended-shortcuts/) | `Stylos-Extended-Shortcuts-x86.zip` |
| 同时启动多个窗口 | [multiple-instances](stylos/multiple-instances/) | `Stylos-Multiple-Instances-x86.zip` |
| 快速导航 | [fast-navigation](better-canvas/fast-navigation/) | `Stylos-Fast-Navigation-x86.zip` |
| 按屏幕轴水平或垂直翻转画布 | [canvas-flip](better-canvas/canvas-flip/) | `Stylos-Canvas-Flip-x86.zip` |
| 旋转快捷键与预览器登记 | [rotation-shortcuts](better-canvas/rotation-shortcuts/) | `Stylos-Rotation-Shortcuts-x86.zip` |
| 按住旋转画布与 Wacom 临时橡皮 | [hold-rotate-eraser](better-canvas/hold-rotate-eraser/) | `Stylos-Hold-Rotate-Eraser-x86.zip` |
| 鼠标指针中心滚轮缩放 | [mousewheel-zoom](better-canvas/zoom/mousewheel-zoom/) | `Stylos-Mousewheel-Zoom-x86.zip` |
| 双线性与双立方画布显示 | [anti-alias](better-canvas/zoom/anti-alias/) | `Stylos-Better-Canvas-Display-x86.zip` |
| 悬停选色平面 | [hover-plane-picker](stylos/hover-plane-picker/) | `Stylos-Hover-Plane-Picker-x86.zip` |
| 中割对位 | [rotation-scale-inbetween](stylos/rotation-scale-inbetween/) | `Stylos-Inbetween-x86.zip` |
| 摄影表运动检查、后台预渲染与缓存 | [motion-check](stylos/motion-check/) | `Stylos-Motion-Check-x86.zip` |
| 原生绘王/Wacom 坐标修正 | [tablet-native](stylos/tablet-native/) | `Stylos-Native-Tablet-x86.zip` |
| Windows Ink 笔输入 | [windows-ink](stylos/windows-ink/) | `Stylos-Windows-Ink-x86.zip` |
| 高 DPI 界面 | [high-dpi](stylos/high-dpi/) | `Stylos-High-DPI-x86.zip` |
| Ridiculous Inbetweener（神经病中割） | [ridiculous-inbetweener](stylos/ridiculous-inbetweener/) | `Ridiculous-Inbetweener-x86.zip` |

**环境设置 → 插件** 保留原有插件分类。启用相应组件后，可在相应子项调整画布显示、快速导航、中割对位和动检预渲染。

## 许可证 / License / ライセンス

[贡献指南 / Contributing / 開発に参加する](CONTRIBUTING.md) · [贡献者 / Contributors / 貢献者](CONTRIBUTORS.md)

[BSD 3-Clause](LICENSE) · 补丁源码与安装器 / Patch source and installer / パッチのソースコードとインストーラ
