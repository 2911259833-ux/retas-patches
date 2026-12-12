# 正式应用图标

- `AdvancedTimeSheet.png` 是设计者交付的 1254 × 1254 RGBA 母版，按 ZIP 中原始字节归档。SHA-256 为 `7524fa1e36a36b4236de683576858b648a3b4d010b20981af579b163da8b389d`。
- `AdvancedTimeSheet.ico` 包含 16、20、24、32、40、48、64、128 和 256 px。较小尺寸采用带 Alpha 的 32 位 DIB，256 px 采用 RGBA PNG。
- `AdvancedTimeSheet.icns` 提供 macOS 应用图标的 1×/2× 尺寸。生成时只对母版做等比缩放。
- 在 macOS 上运行 `python3 assets/app-icon/prepare.py` 可用系统 `sips`、`iconutil` 重建 ICO 和 ICNS。其他电脑构建 Windows 版本时直接使用已经归档的 ICO 和 PNG。
- Windows 的独立 EXE 与 STYLOS 呼出共用一个程序。构建将 ICO 嵌入 Windows 可执行文件图标组和 WinForms 窗口资源，将 PNG 嵌入为程序内部可用的透明图像。Windows 快捷方式指向该 EXE 时可直接使用 EXE 图标。现有 JSON 文件关联保持原有设置。
- macOS 通过 CrossOver 运行 Windows 程序。CrossOver 支持将对应 EXE 保存为启动器，再将启动器拖入 Dock；如需在 macOS 启动器中直接配置应用图标，可使用本目录的 ICNS。[CodeWeavers 启动器说明](https://support.codeweavers.com/common-actions/creating-a-launcher-for-a-windows-application)
