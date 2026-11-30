# Ridiculous Inbetweener（神经病中割）

适用于 Stylos 2.6.0 x86 和 0.2.x 插件管理器。退出 Stylos，在插件管理器中导入 `Ridiculous-Inbetweener-x86.zip` 并点击「应用更改」。可直接更新旧版 Stylos 火花特效。

重开 Stylos，在「编辑 → 环境设置 → 插件 → 神经病中割」勾选需要的效果，点击「确定」保存。

| 效果 | 触发方式 |
| --- | --- |
| 打字与功能键文字 | 输入文字或功能键时显示像素字和动画。中文字符在输入法上屏后显示。 |
| 作画笔尖火花 | 在画布落笔或拖动画笔。 |
| 菜单栏和工具调板点击特效 | 点击菜单栏或工具调板。 |
| 滑条拖动火花 | 拖动滑块，包括文件预览器调板。 |
| 作画撤销／重做文字 | 在画布上按 Ctrl+Z 或 Ctrl+Shift+Z，笔尖位置显示键名。 |

全新安装默认开启打字和作画撤销／重做文字。升级时会保留已有开关并开启新增的撤销／重做文字。动画通过可点击穿透的叠层显示，画稿文件不包含这些效果。

## 构建

在仓库根目录使用 Zig 0.13 构建。

```sh
python3 tools/build_plugins.py --only stylos-sparks --out packages/0.2.2/plugins
```

像素动画和 GravityBold8 字体由 John Watson 创作。仓库与构建包均附带 [MIT 许可证](assets/LICENSE-ridiculous-coding.txt)。[Ridiculous Coding 源码](https://github.com/jotson/ridiculous_coding/tree/6ead7f02e64e607cf91a770f46d5130b093f78ca/addons/ridiculous_coding)
