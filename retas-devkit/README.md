# RETAS DevKit 0.6

使用本 SDK 可以独立开发 Stylos 2.6.0 x86 插件。交付物是一个 ZIP，最终用户在 **Stylos 插件管理器 → 从安装包安装…** 选择它并应用。管理器启动时列出本机实际安装的包，安装新 ID 和替换同 ID 的包都使用这个入口。

## 从示例构建一个包

在 Windows 上解压 SDK，将 Zig 0.13 或兼容的 x86 C 编译器加入 PATH。以下 PowerShell 命令在 SDK 根目录运行。可以更改示例清单的 `id`、`name` 和 `version`，然后单独分发输出的 ZIP。

```powershell
New-Item -ItemType Directory payload
Copy-Item examples/view-info/plugin.json payload/plugin.json
Copy-Item examples/view-info/contributor payload/contributor
Copy-Item LICENSE payload/LICENSE
zig cc -target x86-windows-gnu -O2 -shared -s -I. examples/view-info/view-info.c module.def -o ViewInfo.dll -luser32
Copy-Item ViewInfo.dll payload/ViewInfo.dll
python pack.py payload ViewInfo.zip
```

打包自己的插件时，把适用的许可证放入输入目录的 `LICENSE`，或使用 `--license-file <路径>`、`--license-text <正文>`。相对许可文件路径以输入目录为基准；ZIP 根目录总有一份 `LICENSE`。仓库里的维护插件在 `build.json` 中显式声明 `licenseFile` 或 `licenseText`，第三方素材许可证继续通过 `notices` 随包附带。

打包器会把清单版本附在文件名末尾，例如示例生成 `ViewInfo-1.0.0.zip`。打开管理器，导入该 ZIP 并点击“应用更改”。启动 Stylos，在“环境设置 → 插件 → 当前视图”可看到示例 DLL 从宿主查询的倍率和角度。管理器里的“打开设置”会直接定位该页。停用或卸载也通过管理器执行；应用文件更改前需要退出 Stylos。[示例源码](examples/view-info/view-info.c)

## 包清单

```json
{
  "schema": 3,
  "host": "stylos-2.6.0-x86",
  "id": "sample-view-info",
  "name": "视图信息示例",
  "version": "1.0.0",
  "module": "ViewInfo.dll",
  "settings": "当前视图"
}
```

- `id` 以小写字母开头，后续可用小写字母、数字和连字符，最多 64 字符。版本格式为 `major.minor.patch`。同 ID 包更新实现和清单，备份保持原包字节。
- `module` 是包根目录的 x86 DLL。模块安装到该 ID 的私有目录，通过进程内 ABI 提供功能。模块、原生文件或地址布局均可作为包的实现。
- `tags` 是可选的标签数组。在插件文件夹放置 UTF-8 文本文件 `contributor`，每行写一位作者。仓库构建工具和独立的 `pack.py` 都会将署名写入清单的 `authors` 数组。也可在打包命令中多次传入 `--tag`、`--author` 追加值。旧包缺少这些字段时仍可安装。
- `settings` 是环境设置页名称。宿主在 UI 线程上调用 `create_page`，插件返回初始隐藏的子窗口。点击外层“确定”时调用 `accept_page`；取消时直接销毁页，插件可把未提交值保存在控件里。
- `order` 决定应用布局及分发回调的顺序，默认 0；相同顺序按 ID 排列。`conflicts` 是互斥 ID 数组，`exclusive` 是互斥组名。启用组内某一插件时，管理器停用同组的其他插件。
- 特定宿主需要从安装根目录加载的文件可以用 `"files":["Example.dll"]` 声明，源文件放在 ZIP 的 `files/Example.dll`。文件名冲突或已有外部文件会在应用前报告。
- 私有资源和依赖 DLL 使用 `assets` 列出相对路径，例如 `["图标/工具.png","MyDependency.dll"]`。将它们放在 ZIP 的 `payload/` 下，管理器会按目录结构部署到模块旁边，并在停用或卸载时撤下。
- 可选 `shortcuts` 数组声明原生命令及默认绑定，例如 `{"command":"EXAMPLE_ACTION","modifiers":3,"candidates":"PJM"}`。位 1、2、4 分别表示 Ctrl、Shift、Alt。插件负责注册及处理命令。

## 进程内扩展

DLL 通过未修饰导出名 `RetasPluginInit` 提供 x86 stdcall 入口。宿主在第一次进入主消息循环时加载启用模块，传入带大小、版本的接口表。返回 FALSE 会放弃本次初始化。模块的窗口回调和服务指针在本次 Stylos 进程中有效，启停在下次启动时生效。[ABI 头文件](plugin.h)

- `before_message`、`message` 分别在读取消息前和取到消息后调用；处理了输入的插件可把消息设为 `WM_NULL`。
- `canvas_tile` 在经验证的缩放或旋转绘制入口完成原生绘制后调用一次。参数是 Stylos 2.6 的视图、目标位图、源、缓冲区和更新矩形，仅在回调期间有效。
- `provide` 和 `service` 允许模块发布、查询带版本的服务名，具体接口由提供方定义。可在消息或绘制回调中查询服务，此时其他模块已完成初始化。
- 外部工具仍可使用注册窗口消息 `RETAS.Stylos.DevKit.v1` 查询视图。管理器按插件 ID 定位设置页，参数为 `RegisterWindowMessageW(L"RETAS.Stylos.Settings.<id>")`；旧版数值别名保留给相应页面。[消息入口](entries.json)

多胶片画布在 UI 线程提供 `retas.cel-canvas.v1`。会话 ID 与装入票号共同标识目标；移除再加入的胶片收到新票号。工作线程在 UI 线程提交结果，由所属画布接管资源。画布数量、选择、源胶片和内存告警分别按画布维护。[画布服务](cel_canvas.h)

后台保存胶片 0.3.2 起提供 `retas.reference-render.v1`。在 UI 线程用 `begin` 请求已保存胶片的透光台图像，以 `poll` 查询结果，用 `release` 释放请求。若无法启动任务，或任务完成时没有返回图像，调用方可继续使用原生加载流程。[透光台图像接口](reference_render.h)

后台曝光缓存 1.1.0 起提供 `retas.exposure-sheet.v1`。插件在 Stylos UI 线程调用它，取得当前已保存摄影表的路径副本。尚未打开摄影表或律表有未保存修改时，函数返回 `FALSE`。[摄影表接口](exposure_sheet.h)

## 声明地址与所有权

需要修改宿主镜像的包可包含 `layout.json`。单纯使用模块回调的插件可以省略它。管理器从校验过的基线重建启用组合，并在写盘前核对位置和所有权。下面是格式示意；地址和预期字节应由插件作者在支持的宿主版本中验证。

```json
{
  "edits": [{"rva": 123456, "expected": "data/original.bin", "data": "data/replacement.bin"}],
  "sections": [{"name": ".sample", "virtualSize": 4096, "flags": 1073741888, "data": "data/section.bin"}],
  "relocations": [{"region": ".sample", "address": 0, "target": ".sample", "addend": 16}]
}
```

固定修改需要等长的预期字节和替换数据。新节由管理器分配，重定位把本插件目标区域的 RVA 写入本插件拥有的四字节位置。`host` 使用宿主 RVA，其他区域使用节内偏移。重复区域、未声明位置、前置字节不匹配都会终止本次应用。[地址分配器](PatchMap.cs)

管理器 0.2.2 支持 x86 的四字节相对位移。把重定位中的 `target` 换成 `relativeTarget`，管理器将写入从该字段末端到目标地址的有符号位移。源字段和目标字节都须属于同一插件。

需要维护旧版链接镜像的包还可提供 `variants`。它按当前主镜像的 SHA-256 选择差分，`images` 中的 `Stylos.exe` 基于当前主镜像，工作进程基于原始主程序。插件用 `claims`、`workerClaims`、`ownedSections` 标出其占用。管理器校验差分输入和输出摘要。安装记录与实际分配写入安装目录的 `.stylos-plugins`，卸载一个插件时从基线重建剩余组合。

## 0.3 的宿主识别与兼容范围

使用随 SDK 分发的工具为任意安装目录生成清单，再用另一套安装对照。清单记录所有 EXE、DLL 的整文件 SHA-256、64 KiB 分块摘要和 PE 节内容摘要。比较结果列出新增和移除的文件、变化的文件偏移以及移动后内容仍相同的节。

~~~~sh
python image_catalog.py index "D:/参考/Stylos" reference.json
python image_catalog.py compare reference.json "D:/待比较/Stylos"
~~~~

对于新插件的固定修改，`layout.json` 的 `edits` 可以指定节、特征文件和相对偏移。`signature` 和 `expected` 都引用包内二进制成员。可选的 `mask` 引用等长的掩码成员，零位忽略、置一位参与匹配，至少四个字节需完全匹配。特征至少四字节，必须在指定节中恰好出现一次，最终位置仍须通过原字节、尺寸和所有权检查。提供 `name` 后，重定位可以使用该名称及区域内偏移。

~~~~json
{"edits":[{"name":"button","section":".text","signature":"button-context.bin","offset":12,"expected":"old.bin","data":"new.bin"}]}
~~~~

2.5.8 x86 的已验证基线以 `73906da16050ced7` 开头。该宿主可通过独立管理器部署文件型或声明式镜像插件，并支持启停、恢复、卸载。插件清单用 `host: "stylos-2.5.8-x86"` 指定目标，跨版本包可在 schema 4 的 `compatibleHosts` 中列出已验证的其他目标。2.6.0 的桥接 DLL 和回调地址仅在 2.6.0 启用。

## 前置插件

使用 schema 4。每个 `requires` 条目都是必需项，同一条目的多个区间取并集。省略 `ranges` 接受任意版本。默认包含下界、不包含上界，省略端点表示无界。下面的插件接受大于 0.3.0 且小于 0.4.0 的版本、所有 0.6.x，以及 1.0.2 及以后版本。

~~~~json
{"requires":[{"id":"palette-tools","ranges":[
  {"minimum":"0.3.0","includeMinimum":false,"maximum":"0.4.0"},
  {"minimum":"0.6","maximum":"0.7"},
  {"minimum":"1.0.2"}
]}]}
~~~~

管理器检查整批操作的最终启用集合。前置缺失、未启用、版本不匹配或循环都会在写入前报错。要停用前置，可以在同一批次停用依赖方。更新插件包即可修改区间。桥接器先初始化前置模块，前置模块加载失败时跳过依赖方。

### 可选依赖（管理器 0.6.0）

`optionalRequires` 与 `requires` 使用相同的 ID、版本区间语法。每个目标在同一清单中只声明一次。缺失、停用、版本不匹配或可选模块初始化失败时，依赖方仍可正常启用。可选关系允许双向声明，不改变宿主补丁组合或必要依赖的顺序。

例如，后台保存 0.3.1 声明 `"optionalRequires":[{"id":"cel-cache","ranges":[{"minimum":"1.0.0"}]}]`。在 `RetasPluginInit` 内查询 `RETAS_OPTIONAL_DEPENDENCY`，将返回值转为 `RetasWhenOptionalReady`，调用 `when(L"cel-cache", ready)`。桥接器在所有模块初始化结束后，于 UI 线程调用匹配项的 `ready(host)`。在回调中查询目标提供的版本化服务。旧桥接器返回 NULL，插件继续独立工作。纯文件插件按启用状态和其必要模块判断。

## 注册快捷键

通过 `host->service(RETAS_SHORTCUT_SERVICE)` 获取 `RetasShortcuts`。原生菜单命令使用 `link(command, profileName)` 连接原生序列化名称和命令 ID，在原有 HMENU 中插入该命令后，Stylos 的「菜单」页会显示它。已有原生命令沿用自身的命令 ID，默认候选仍可由清单的 `shortcuts` 提供。

长按工具使用 `tool(&definition)` 向「工具」页注册行，提供读取、验证及保存绑定的回调，按下和松开仍由工具处理。普通按钮可以用 `control(&definition, invoke)` 一次注册设置行和画布按键回调。控件不可用时 `invoke` 返回 FALSE，消息继续传递。命令 ID 必须唯一，标签与回调在模块加载期间有效。Ctrl、Shift、Alt 分别占第 8、9、10 位，低字节为 Windows 虚拟键。参考 `plugin.h` 和悬停选色的实现。

### 检查分配冲突（管理器 0.3.1 起）

从 UI 线程用 `host->service(RETAS_SHORTCUT_SERVICE_V2)` 获取 `const RetasShortcutsV2 *`。旧宿主会返回 NULL。原有 v1 表保持兼容。v2 的 `registration.link/tool/control` 提供相同的注册入口，注册控件与修改它的绑定可以分开进行。

- `query(scope, editingCommand, chord, &owner)` 检查原生命令、原生工具、其他插件工具和控件。传入正在编辑的命令或工具 ID 可排除自身，传 0 检查全部占用。返回 `RETAS_KEY_OCCUPIED` 时，`owner.kind`、`owner.id` 和 `owner.label` 给出占用方。空键表示清除。仅修饰键的长按工具也参与检查。
- `RETAS_KEYS_LIVE` 读取已生效的绑定，适合插件偏好页。`RETAS_KEYS_DRAFT` 读取原生快捷键窗口当前的未提交更改。没有打开该窗口时查询草稿会返回 `RETAS_KEY_UNAVAILABLE`。
- 对已通过 `tool` 或 `control` 注册的命令，用 `assign(scope, command, chord, &owner)` 执行带冲突检测的分配。草稿模式随原生窗口确定或取消，实时模式调用注册时提供的保存回调。分配失败可区分冲突、无效键、服务不可用和保存失败。原生快捷键窗口打开期间，实时写入返回不可用，避免覆盖正在编辑的草稿。

~~~~c
const RetasShortcutsV2 *keys = host->service(RETAS_SHORTCUT_SERVICE_V2);
if (keys) {
    RetasKeyOwner owner;
    if (keys->query(RETAS_KEYS_LIVE, command, chord, &owner) == RETAS_KEY_OCCUPIED)
        SetWindowTextW(conflictLabel, owner.label);
}
~~~~

## 后台任务与配置备份

后台提供方依赖 `background-tasks`，获取 `RETAS_BACKGROUND_TASKS` 服务。初始化时可查询 `RETAS_BACKGROUND_PROVIDER`，用同一个提供方 ID 登记插件显示名，管理器即可显示该插件的空闲行。提交任务后在工作线程查询资源配额。在 Stylos 内可调用同步的 `parallel`，跨进程任务将配额交给子进程。一个票号同时拥有一组工作；索引回调应短小并避免嵌套等待。结束工作并释放实际资源后调用 `finish` 和 `release`。状态栏和窗口共用任务的进度及取消状态。[后台任务接口](background_tasks.h)

配置备份提供方在 schema 4 清单中声明 `"backupTitle": "配置名称"`、模块和 `config-backup` 前置。x86 模块通过 `RETAS_CONFIG_BACKUP_ENTRY` 导出 cdecl 入口。管理器在自身进程中载入活动模块，直接调用 Capture、Inspect 或 Restore。提供方通过 Inspect 返回追踪项，格式为每行一个 `名称=值`。当文件参数为空时返回当前配置。管理器记录启用插件的版本，在恢复前展示差异。提供方读取自己的载荷、执行恢复，并返回成功或失败。[配置备份接口](config_backup.h)
