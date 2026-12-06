# Stylos 插件使用手册

适用于 Windows 版 Stylos 2.6.0 x86。可按要完成的工作选择组件，每个组件都能在插件管理器里单独启停。

| 要完成的工作 | 使用手册 |
|---|---|
| 按当前工具和图层设置修饰键、备份设置 | [修饰键管理器](../../stylos/modifier-manager/README.md) |
| 按住组合键拖拽调整笔刷或橡皮大小 | [拖拽调整笔刷大小](../../stylos/brush-resize/README.md) |
| 管理带日期的快捷键备份，导入、恢复键位 | [快捷键备份](../../stylos/shortcut-backup/) |
| 为命令单独分配方括号等标点键 | [扩展单键快捷键](../../stylos/extended-shortcuts/) |
| 同时启动多个 Stylos 窗口 | [允许多开](../../stylos/multiple-instances/) |
| 放大高分屏上的菜单、按钮和文字 | [高 DPI 界面](high-dpi.md) |
| 编辑原画和动画摄影表、统计工作量 | [高级摄影表（预览）](../../stylos/advanced-time-sheet/README.md) |
| 为打字、作画和快捷键显示动画特效 | [Ridiculous Inbetweener（神经病中割）](../../stylos/ridiculous-inbetweener/README.md) |
| 在同一画布编辑多张胶片、追加或移除胶片 | [多胶片画布](../../stylos/multi-cel/README.md) |
| 在画布上选中线条、生成原生矢量图层 | [线条选中](../../stylos/line-selection/README.md) |
| Deep Sketch 可选识别后端 | [Deep Sketch · Implicit Surface Extraction](../../stylos/raster-deep-sketch/README.md) |
| Involution Prediction 可选识别后端 | [Stroke Vectorization · Involution Prediction](../../stylos/raster-involution/README.md) |
| 后台识别扫描稿与导入位图的线条 | [位图线条识别](../../stylos/raster-lines/README.md) |
| 胶片时间轴、曝光与洋葱皮 | [时间轴](../../stylos/timeline/README.md) |
| 加快 F12 文件管理器打开与目录树展开 | [文件管理器加载加速](../../stylos/file-browser-acceleration/README.md) |
| 按范围或整轨在后台装入邻张 | [后台加载胶片](../../stylos/cel-preload/README.md) |
| 单张胶片准备与摄影表曝光缓存 | [胶片缓存](../../stylos/cel-cache/README.md)、[曝光缓存](../../stylos/exposure-cache/README.md) |
| 用透光台的前后张命令切换编辑张 | [透光台前后张切换](../../stylos/cel-navigation/README.md) |
| 同步透光台胶片，在检视时直接编辑 | [透光台联动](../../stylos/canvas-light-table/README.md)、[翻页编辑](../../stylos/light-table-edit/README.md)、[更好的透光台翻页](../../stylos/better-light-paging/README.md) |
| 查看后台任务、取消预载或设置缓存额度 | [后台任务](../../stylos/background-tasks/README.md) |
| 为摄影表播放提前准备画面 | [运动检查与后台预渲染](motion-check.md) |
| 拖动动检区间、切换原画与动画轨道、在画布上播放 | [更好的动检播放](../../stylos/motion-timeline/README.md) |
| 按律表在后台导出 MP4、AVI 或 MKV | [导出动检预览视频](../../stylos/motion-export/README.md) |
| 保存后继续画当前胶片或切换赛璐珞 | [后台保存胶片](../../stylos/async-save/README.md) |
| 连续旋转或缩放时使用快速预览 | [快速导航](../../better-canvas/fast-navigation/README.md) |
| 沿屏幕轴翻转已旋转的画布 | [画布翻转](../../better-canvas/canvas-flip/README.md) |
| 调整缩放画布时线条的显示效果 | [画布显示](anti-alias.md) |
| 悬停识别描线或填色，并切换色槽 | [悬停选色平面](../../stylos/hover-plane-picker/README.md) |
| 用油漆桶一笔划过多个封闭区域 | [划动填充](../../stylos/slide-fill/README.md) |
| 按中割比对齐两张旋转或缩放过的参考图 | [中割对位](inbetween.md) |
| 用原生 WinTab 驱动修正笔尖落点 | [原生数位板坐标修正](tablet-native.md) |
| 用 Windows Ink 输入笔迹和笔压 | [Windows Ink 笔输入](windows-ink.md) |
| 旋转视图，把预览器选中的多张图登记到透光台 | [旋转快捷键与预览器登记](rotation-shortcuts.md) |
| 按住快捷键拖拽旋转画布，使用 Wacom 临时橡皮 | [按住旋转画布](../../better-canvas/hold-rotate-eraser/README.md) |
| 按住 Ctrl+空格 横向拖动缩放画布 | [拖动缩放画布](../../better-canvas/zoom/drag-zoom/README.md) |
| 以鼠标指针下的画面为中心缩放 | [滚轮缩放](mousewheel-zoom.md) |

## 安装和停用

1. 首次安装前，打开并退出一次 Stylos，以生成快捷键配置。解压管理器 ZIP 到单独文件夹，运行 `StylosPluginManager.exe`，选择日常使用的 `Stylos.exe`。
2. 在管理器中点 **从安装包安装…**，选择对应手册列出的组件 ZIP，使用管理器 0.6.2 或更高版本时，也可把单包或分发合集直接拖入窗口，再点 **应用更改**。若已打开 Stylos，先保存画稿并正常退出，等管理器完成写入后重新启动。
3. 以后可从 **编辑 → 设置 → 插件管理器…** 查看版本和状态。临时关闭某项功能时，选中该行，点 **停用 → 应用更改**。重新使用时点 **启用**。点 **卸载** 会移除该组件的安装记录。

使用管理器 0.6.3 或更高版本时，在 Stylos 2.6.0 的「环境设置」切到「插件」页，可滚动选择组件。原版插件目录位于「环境 → 原版插件」。

管理器顶部可启动或关闭当前安装的 Stylos。

在管理器中打开「筛选 → 依赖于」，选择一个有子插件的插件，即可同时查看它本身以及直接、间接依赖它的插件。

右键已安装的组件可以单独备份。“备份全部插件”也会收录已停用的组件。全量恢复会替换插件列表，单插件恢复只更新该项及其互斥项。个人快捷键和绘图偏好保存在当前 Windows 用户配置中。[管理器更新、备份与卸载说明](../../plugin-manager/README.md)

管理器 0.7.0 将备份内的 ZIP 按插件名和版本号命名，也能恢复旧格式备份。恢复因插件冲突、依赖或个别包损坏而失败时，可勾选要停用或跳过的条目，再点「继续恢复」。取消会保留原安装状态。
