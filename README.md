<p align="center">
  <img src="docs/assets/pottrace-logo.png" alt="PotTrace logo" width="192" height="192">
</p>

# PotTrace

**简体中文** · [English](README_EN.md)

PotTrace 为 **Windows 11 x64 上的 PotPlayer 和 mpv** 提供本地播放统计。你可以查看每部影片的打开次数、实际观看时长和反复播放的片段。Studio 还支持在播放器主画面实时预览美颜和美体效果。两个播放器的观看记录独立保存在本机。

**[下载 v0.4.2 开发版及校验文件](https://github.com/ZHercules/PotTrace/releases/tag/v0.4.2)** · [PotPlayer 安装](docs/installation.md#快速安装与卸载) · [mpv 安装](#mpv-安装) · [mpv 完整说明](docs/mpv.md) · [❤️ 赞助项目](#赞助项目)

> **v0.3.3、v0.3.4、v0.4.0 和 v0.4.1 均可直接升级到 v0.4.2。升级成功后无法回退。** 请先备份数据库，退出播放器、面板和托盘，再选择同播放器、同系统构建、同组件及同 Lite / Full 规格的 [Update 或完整安装包](#已安装用户如何选包)。

> 升级保留原有历史和设置。隐私保护默认关闭，开启后可分别选择是否记录、哪些历史对访客可见。请将离线恢复码另行妥善保存。[维护说明](docs/maintenance.md) · [v0.4.0 升级实测](docs/v0.4.0-upgrade-validation.md)

### v0.4.2 更新内容

- **分层美妆**　在 Studio 的「美颜 → 精准人像 → 美妆」里，分别设置口红、底妆、腮红、眼影、高光与修容。口红有五种涂抹方式和十种质感。调整一个部位时，其他部位的设置保留。可保存一套本地组合，也可切回经典美妆。[效果与实测](docs/studio-makeup-validation.md)
- **美型与轮廓**　美颜和美体可以叠加。改进转头、短时遮挡和局部人体的跟踪，收紧下颌、肩膀和四肢的形变范围。鼻影在鼻尖前渐隐，细发丝经过嘴唇时保留原色。[单项与混合效果测试](docs/studio-effects-60.md)
- **播放与调节**　人物分析和成片分开缓存。开启提前渲染后，在支持的 PotPlayer D3D11 播放条件下，人物分析和成片储备目标分别为 4 秒和 2 秒。调整滑块后可以复用定位结果。实际储备取决于画面尺寸、负载和可用内存，mpv 使用独立队列。[储备与限制](docs/studio-installed-prerender.md)

**隐私密码与恢复码**　隐私密码需 15 至 128 个字符。向导会分别提示长度问题、漏填和两次输入不一致。保存离线恢复码时可点「一键复制」。首次设置时切换应用仍会显示恢复码，请注意屏幕隐私。重设时，复制后切出会隐藏向导，需在 60 秒内返回并重新输入新密码。[查看设置、重设和剪贴板说明](docs/privacy-playback-development.md#首次设置与重设密码)

**更多功能**　按次查找和批量整理观看记录，支持收藏、标签和清单。Studio 提供[人体网格](docs/studio-body-grid.md)，优化[预渲染与成片储备](docs/studio-installed-prerender.md)，改善[倍速播放和运动中的身体轮廓](docs/potplayer-speed-and-contours.md)。

[语言切换](#语言切换) · [版本选择](#版本选择) · [美颜与美体](#美颜与美体) · [兼容性](#兼容性) · [快速开始](#快速开始) · [统计规则](#统计规则) · [观看汇总](#观看汇总) · [影片管理](#影片管理) · [数据管理](#数据管理) · [常见问题](#常见问题) · [开发与验证](#开发与验证)

## 语言切换

全部安装包均包含简体中文和英文界面。

- 在统计窗口顶部打开 **语言 / Language**，选择 **跟随系统**、**简体中文** 或 **English**。默认跟随 Windows 显示语言，中文系统使用简体中文，其他语言使用英文。
- 统计窗口和托盘立即切换。美颜面板共用同一偏好，已打开的面板会自动更新。选择保存在数据目录的 `settings.json`，影片名称、文件路径和观看记录保持原样。
- **PotPlayer 安装器**　双击 **快速安装.cmd** 或 **Install.cmd** 分别进入中文或英文安装流程。组件管理窗口右上角可独立切换语言，不会覆盖统计窗口的偏好。**Manage.cmd**、**Check.cmd** 和 **Uninstall.cmd** 分别对应组件管理、兼容性检测和快速卸载。

## 版本选择

按播放器下载对应列的 ZIP。只需统计时选 **Standard**，要美颜或美体时选 **Studio**。已有 [.NET 10 Desktop Runtime x64](https://dotnet.microsoft.com/zh-cn/download/dotnet/10.0) 可选 Lite，离线安装或不确定运行环境时建议选 Full。

| 版本 | PotPlayer 下载 | mpv 下载 | 安装条件 |
| --- | --- | --- | --- |
| Standard Lite | [PotPlayer Standard Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-standard-lite.zip) | [mpv Standard Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-standard-lite.zip) | 统计功能，需要 .NET 10 桌面运行时 x64 |
| Standard Full | [PotPlayer Standard Full](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-standard-full.zip) | [mpv Standard Full](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-standard-full.zip) | 统计功能，自带运行时 |
| Studio Lite | [PotPlayer Studio Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-studio-lite.zip) | [mpv Studio Lite](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-studio-lite.zip) | 统计和图像效果，需要桌面运行时、外部图形库和所选模型 |
| Studio Full | [PotPlayer Studio Full](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-studio-full.zip) | [mpv Studio Full](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-studio-full.zip) | 统计和图像效果，自带运行时、图形库和离线模型 |

所有安装包都需要本机已有对应播放器。GitHub 的 **Source code** 压缩包用于源码构建。每个 ZIP 的同名 `.zip.sha256` 文件可在[发布页](https://github.com/ZHercules/PotTrace/releases/tag/v0.4.2)下载。

## 已安装用户如何选包

| 目标 | PotPlayer | mpv |
| --- | --- | --- |
| 从 v0.3.3、v0.3.4、v0.4.0 或 v0.4.1 常规版更新，保持现有组件及 Lite / Full 规格 | [Update](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-update.zip) | [Update](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-update.zip) |
| 将 v0.4.2 Standard 升为同版本 Studio，保持 Lite / Full 规格 | [Upgrade](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-potplayer-dev-upgrade.zip) | [Upgrade](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win11-x64-mpv-dev-upgrade.zip) |
| 旧系统因 CET 支持不完整而无法启动常规版 | [Win10 Studio Full 安装包](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win10-x64-potplayer-dev-studio-full.zip) · [从 v0.3.3、v0.3.4、v0.4.0 或 v0.4.1 兼容版更新](https://github.com/ZHercules/PotTrace/releases/download/v0.4.2/v0.4.2-win10-x64-potplayer-dev-update.zip) | 暂无专用包 |

**Windows 10 兼容包**仅供上述故障使用。统计窗口和美颜面板不启用 CET 硬件堆栈保护。安装器保留系统与播放器的保护设置。常规版正常运行时请沿用常规版。

1. 先备份数据库，再退出播放器、统计托盘和美颜面板。旧版用户从上表手动下载并[校验 ZIP](#快速开始)。首次安装、切换 Lite / Full 或无法核对旧安装时，用上方完整安装包。
2. 解压后运行 **快速更新.cmd** 或 **同版本升级.cmd**。选择已安装的播放器，mpv 请选择含 `Data` 的便携副本。需要同时升版本和增加 Studio 时，先 Update，再 Upgrade。
3. 核对变更预览再应用。安装器复用校验一致的文件，只在确认后下载缺少的资源组。离线时按预览提示准备对应 ZIP。[离线更新与卸载](docs/maintenance.md)

## 兼容性

### 安装条件与可选配置

未实播验证的播放器构建会显示警告。仅渲染器设置不匹配时也可安装 Studio，使用图像功能前请按提示完成配置。

- **PotPlayer x64** 取消了对 1.7.x 的限制。旧版和新版可在通过程序身份、配置来源和采集滤镜登记检查后试用。安装后请用本地影片核对播放记录。
- **mpv x64** 支持带开发后缀或非标准版本号的构建。即使显示「版本未知」，只要播放器身份可核实、C 插件加载成功且统计通道应答，仍可继续安装。

- **一键环境配置** 默认不勾选。勾选后启用播放统计、解除暂停并切到详细模式。选装基础美颜时还会配置渲染器。
- **一键还原配置** 位于安装包的组件管理中。先退出播放器、面板和托盘。还原保留组件与历史，统计和图像功能按恢复后的条件运行。卸载时自动还原仍由一键配置管理的设置。
- 具体范围见 [PotPlayer 安装说明](docs/installation.md#一键环境配置) 和 [mpv 便携版说明](docs/mpv.md#一键环境配置)。

### 检测与修复

两款播放器都提供 **兼容性检测.cmd** 和 **组件管理.cmd**。安装前可做只读检测，安装时会自动自检。遇到故障时可导出脱敏 JSON 报告。修复前请先退出播放器、托盘和美颜面板。

| 播放器 | 安装前与安装后 | 可选修复 |
| --- | --- | --- |
| mpv | 安装前选择可信的原版 `mpv.exe`，安装后选择便携副本。实测 C 插件与独立统计通道，Studio 另查输出、图形库与模型 | 匹配版本和规格的包可补齐组件、修复必要的全局选项、逐次撤销。保留原版、个人预设和 `Data`。[操作说明](docs/mpv.md#检测与修复) |
| PotPlayer | 选择目标播放器。检测运行时、扩展文件、滤镜登记与 INI 或当前用户注册表 | 保持组件选择，使用「一键修复」重装已登记组件。渲染器单独确认和撤销。[操作说明](docs/installation.md#先检测再决定是否修复) |

**mpv** 需要支持 C 插件的 x64 完整版，实播基准为 0.42.0。Studio 使用 gpu-next、D3D11 和 8 位 SDR 输出，建议一次只打开一个 Studio 视频窗口。

**PotPlayer** 已验证的典型组合如下。Studio 图像组件限本地 SDR 视频，D3D11 仅处理已绑定窗口的 8 位 BGRA／RGBA 画面。版本号取自播放器目录中的 `PotPlayer64.dll` 文件版本。

| PotPlayer x64 | 渲染器 | 配置与安装条件 |
| --- | --- | --- |
| 1.7.23172.0 | 内置 Direct3D 11 | 沿用当前用户注册表及原渲染器，无需迁移 INI。安装器核对已登记的播放器路径，以及 EXE 和核心 DLL 的哈希。首次安装要求当前配置没有私有外部滤镜列表。 |
| 1.7.22859.0 | EVR | 使用现有的 UTF-16 LE（带 BOM）`PotPlayerMini64.ini`。安装器在播放器配置中登记采集滤镜，卸载时撤销该项。 |

PotPlayer 1.7.23172.0 可以沿用现有 UTF-16LE INI，Studio 图像功能要求 `[Settings]` 中 `VideoRen2=15`。该组合仍需实播验收。用「兼容性检测.cmd」只读检查，或在「组件管理」中查看具体原因、导出脱敏报告、选择修复或撤销渲染器设置。[检测和修复说明](docs/installation.md#先检测再决定是否修复)

## 快速开始

下载后先校验，再完整解压。安装或升级前请备份现有观看记录。

<details>
<summary>校验安装包的 SHA-256</summary>

在[发布页](https://github.com/ZHercules/PotTrace/releases/tag/v0.4.2)下载 ZIP 和同名的 `.zip.sha256` 文件。将两者保存在同一目录，打开 PowerShell 执行以下命令。将文件名替换为下载的实际包名。输出 `True` 表示校验通过。

```powershell
$zip = '.\v0.4.2-win11-x64-potplayer-dev-standard-lite.zip'
$expected = ((Get-Content -LiteralPath "$zip.sha256" -Raw) -split '\s+')[0]
(Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash -eq $expected
```

</details>

### mpv 安装

1. 解压 mpv 包，运行 **Install.cmd**，选择原版 `mpv.exe`。选择组件后点击「创建便携副本」。安装器新建 `PotTrace-mpv-Standard` 或 `PotTrace-mpv-Studio`，保留原版程序和文件关联。Studio Lite 可使用 PotPlayer Studio Full 中的 `studio/offline` 作为资源目录。
2. 用**新目录中的 mpv.exe** 打开本地视频。按 **Ctrl+Alt+P** 查看统计，默认详细模式。可选择在开始菜单添加普通快捷方式，默认不创建。
3. Studio 播放窗口在前台时，按 **Ctrl+Alt+M** 打开面板，**Ctrl+Alt+B** 开关效果，按住 **Ctrl+Alt+O** 对比原画。暂停统计不会关闭美颜预览。

mpv 仅统计已载入的本地视频，不含 URL、UNC 路径、图片和纯音频。计时采样间隔约 100 毫秒。

### 自定义快捷键

以下是当前源码测试版的默认组合。设置中可输入新组合并保存，也可先恢复默认值再保存。

| 操作 | 默认快捷键 | 修改位置 |
| --- | --- | --- |
| 打开播放统计 | PotPlayer 用 `Ctrl+Alt+H`，mpv 用 `Ctrl+Alt+P` | 统计设置 → 外观与快捷键 |
| 显示面板、开关美颜、按住看原画 | `Ctrl+Alt+M`、`Ctrl+Alt+B`、`Ctrl+Alt+O` | Studio 面板 → 设置 → Studio 快捷键 |
| 撤销、重做 | `Ctrl+Z`、`Ctrl+Y` | Studio 面板 → 设置 → Studio 快捷键，仅在面板内生效 |

应用内支持 Ctrl、Alt、Shift、Win 中的修饰键与字母、数字或 F1–F11 组合。开始菜单入口不绑定全局热键。若系统或其他应用占用了组合，请换一组未使用的按键。

### 已有 mpv 副本怎样升级

先在统计窗口的「文件」菜单备份数据库，再退出播放器、托盘和面板。

| 现有副本 | 操作 |
| --- | --- |
| v0.3.3、v0.3.4、v0.4.0 或 v0.4.1 受管副本，含 `app/mpv-managed.json` | 在目标包中运行 **组件管理.cmd**，选择副本里的 `mpv.exe`，核对版本和组件并应用。保留独立的 `Data` 和通道标识。 |
| 早期副本缺少该文件 | 用原版 mpv 安装到新目录，再恢复备份。保留旧副本直到核对完成。请勿手工补写标记或复制 `mpv.id`。 |

统计窗口和组件管理器都可手动检查更新。v0.4.2 完成更新后只能同版修复或继续升级。**快速卸载.cmd** 默认保留历史，删除数据需再次确认。[查看维护说明](docs/mpv.md#组件管理与版本维护) · [查看实播验收](docs/mpv-parity-validation.md)

## 美颜与美体

mpv 用户请按上面的 [mpv 安装](#mpv-安装)步骤使用 Studio。以下三步适用于 PotPlayer。

1. 退出播放器与 PotTrace 托盘，打开新版解压目录中的 **快速安装.cmd** 或 **组件管理.cmd**，选择目标播放器。首次默认只装统计。使用 Studio 包勾选「基础美颜」，可进一步选「精准面部」「美体」「人物同步」。
2. Studio Lite 需选择含官方 [ReShade 6.9.0 Addon](https://reshade.me/) 安装文件的目录。安装器只校验并提取 x64 库，不运行第三方安装程序。模型支持本地导入，也可明确允许按需下载。详见[依赖与命令行示例](docs/installation.md#组件管理)。
3. 启用播放统计扩展与采集，打开一部本地 SDR 影片。在统计窗口点击「美颜与美体」或切回播放器按 **Ctrl+Alt+M** 显示或隐藏面板。**Ctrl+Alt+B** 开关效果，按住 **Ctrl+Alt+O** 对比原画。如果 Ctrl+Alt+M 被占用，可尝试 **Ctrl+Alt+Shift+M**，以面板提示为准。关闭面板恢复原画。

| 组件 | 可调节内容 |
| --- | --- |
| 基础美颜 | 按肤色磨皮、美白和调节冷暖，无需 AI 模型。 |
| 精准面部 | 开启「精准人像」后，可调皮肤、脸型、五官、美妆和脸部精修。脸型包括小脸、瘦脸、窄脸、下颌、颧骨、短脸、V脸和下巴长度。眼睛、鼻子、嘴巴、眉毛和耳朵可独立调整。D3D11 SDR 支持六层美妆，经典模式保留唇色、腮红和眼影。脸部精修支持网格拖动、撤销与重做。 |
| 美体 | 皮肤可追加身体磨皮和美白。形体包括小头、瘦身、瘦腰、瘦腿、瘦手臂、长腿、长颈、宽肩、丰胸和丰胯。选择「手动精修」并打开人体网格，用范围圈定位后可局部推移、放大或收缩。 |
| 人物同步 | 用 A、B、C 等临时代号区分人物。仅同步手动精修，滑块对全局生效。切镜后可恢复，换片清除。 |

在「美颜」或「美体」中选择分类。切换页面会保留调节值和精修记录。离开「脸部精修」时会停止接收画面上的拖动。底部可按住查看原画，或单独将美颜、美体归零。

**双向调整**　效果滑块范围为 −100 到 +100，0 保持原样。青色表示正值，橙色表示负值。双击滑块归零。负向磨皮增强纹理，负向美白加深肤色。安装美体模型后，美颜「皮肤」覆盖脸部和身体可见皮肤，美体「皮肤」只叠加到身体，合计强度限制在同一范围。缺少人体模型时精准处理限于脸部。

人体调节以单人画面为准，多人、遮挡或关键点缺失时会跳过无法可靠定位的部位。耳朵以脸侧轮廓估算，胸部和胯部根据肩髋位置估算。人物同步仅适用于脸部精修。

**使用边界**　Studio 通过播放器信号确认当前影片和视频窗口。统计上锁、停记、目录规则和快捷遮蔽都不影响美颜。需要停止时在 Studio 关闭效果，或使用效果开关快捷键。暂不支持 HDR，未验证的渲染器不会被自动切换。

**美妆调节**　选择部位、颜色与质感后调节浓度。浓度为 0 时关闭该层，负值反向调节。质感强度为 0 至 100，归零仍保留着色。仅对可靠的面部区域上妆。「保存组合」只在本机保存配方，不保存画面或人脸。EVR 保留经典美妆。

**运动稳定**　人物快速转向、被挡住或定位不可靠时，受影响的部位会减弱或暂时恢复原画。高帧率播放时，常用的自动塑形会在后台定位，在当前画面核对轮廓。常规播放会按局部运动对齐上一帧已确认的形变，减轻细微抖动。每帧只使用自身的画面和遮罩。PotPlayer 内置 D3D11 自动调节会按片源帧率短暂延迟当前画面的显示，目标最多 25 毫秒，音频时钟不变。效果赶不上时优先播放视频。Studio 不额外打开影片。支持的常规 Studio 安装可在面板的「设置」页勾选「提前渲染，稳定画面」，默认关闭。PotPlayer 在下次打开影片时可争取更多缓冲，mpv 随 Studio 提供专用运行库。片源、渲染器或时钟不满足条件时使用当前帧。见[启用方法、成片储备与音画同步实测](docs/studio-installed-prerender.md)。详见[动态储备、换片与遮挡实测](docs/studio-dynamic-reserve-validation.md)、[跨帧实测](docs/studio-continuity-validation.md)、[运动稳定实测](docs/studio-motion-validation.md)及[成片储备和限制](docs/studio-reserve-validation.md)。

**隐私**　PotTrace 不将视频帧、人脸特征或精修笔画写入历史库。人物特征仅在本次影片的处理进程内使用。MediaPipe 随附的 NOTICE 说明其可能向 Google 发送性能和使用指标。安装 AI 组件前请确认接受，基础美颜与 Standard 不需要 MediaPipe。

## 升级与维护

以下说明适用于 PotPlayer。mpv 用户请参阅[便携副本升级步骤](#已有-mpv-副本怎样升级)。

在统计窗口选择 **检查更新**，可以手动联网查询、确认下载并校验匹配的维护包，或导入离线 ZIP 和同名 `.zip.sha256`。启动和播放时不会自动检查。查询不上传本机配置或观看记录。

v0.4.2 安装器会离线比较版本。早于 v0.3.3 的安装请先按旧版说明更新到 v0.3.4。升级时保持原规格和组件，成功后再调整。图形界面和命令行均拒绝降级。

统计窗口的「组件管理」显示当前产品、运行环境和已安装组件，并可打开原解压目录。退出播放器和托盘后，运行 **组件管理.cmd** 重新应用选择以修复缺失文件。取消基础美颜可退回 Standard。卸载默认保留历史与设置。只有在高级选项中再次确认，才会清理能确认归属的本次安装数据。Studio 请使用新版卸载器。

PotPlayer 旧版数据库升级时请按以下步骤操作。

1. **升级前**，先用 **文件 → 备份数据库** 保存一份历史备份，再退出播放器和托盘中的 PotTrace。
2. **升级时**，运行新包的 **快速安装.cmd**，选择原播放器。安装程序保留历史和设置。v0.2.0 和 v0.2.1 使用相同的数据库格式。从 v0.1.0 升级时，首次打开旧库会先保存 `pottrace.db.before-v2-<唯一编号>`，再升级数据库。
3. **升级完成后**，打开统计窗口核对历史、合并关系和采集状态。个人备份请另行保存。

## 统计规则

**一次有效打开**指影片已成为当前影片，且可确认的播放和暂停停留合计**严格超过 10 秒**。达到条件后，该次打开此前已确认的播放时间一并计入。仅加入队列或被播放器预加载的下一集不会增加次数。

| 统计项 | 计算方式 |
| --- | --- |
| 影片次数 | 默认按完整文件名汇总，含扩展名、忽略大小写。不同目录的同名影片共用汇总次数，也可手动合并不同名称的影片。 |
| 累计播放时长 | 按实际经过的播放时间累计。以 2 倍速实播 6 秒，累计增加 6 秒，媒体进度约前进 12 秒。暂停只增加停留时间。 |
| 详细片段 | 连续实际播放**严格超过 5 秒**才显示一条明细。有效会话中恰好 5 秒或更短的片段仍计入累计时长。 |
| 观看会话 | 按观看先后保存片段及影片起止位置。暂停、跳转、循环回绕、缓冲、换片或观测中断会切段。连续播放中改变倍速保留同一片段，观测到的变速事件可通过 JSON 导出。 |
| 片段热度 | 按影片位置统计合格片段的覆盖次数。同一次打开中重复播放也会重复累计。曲线每秒采样，短片段可能计入实播时长但不进入热度。 |

例如，同一次打开中，播放 7 秒、暂停 6 秒、回到片头再播放 7 秒，详细模式会得到 **1 次有效打开、约 14 秒实际播放、2 条独立片段**。两次都看过的片头区间覆盖 2 次。

## 观看汇总

选中影片，打开 **详细 → 观看汇总**。顶部显示当前筛选范围的实际播放时长、有效打开次数和来源数。切到 **观看会话** 可逐次查看片段。

| 想了解什么 | 查看哪张图 | 如何读图 |
| --- | --- | --- |
| 通常几点看这部影片？ | 现实时间轴 | 多天的记录叠加在一条 00:00–24:00 时间轴上。未观看时段的不透明度为 15%，同一钟点观看次数越多，色块越明显。点击重叠处可按日期定位到原会话。 |
| 影片里哪一段看得最多？ | 片段热度 | 横轴是影片内的位置，纵轴是覆盖次数。悬停查看对应秒的次数，展开 **高频区间** 查看反复观看的片段。 |

例如，周一和周二都在晚上 8 点看了 10 分钟。周一看片头，周二看结尾。现实时间轴上 **20:00–20:10** 叠加了两次，片段热度图上片头和结尾各覆盖一次。

两张图默认使用 **紧凑** 模式。空白占比达到 30% 时，图表缩短首尾空白，并按窗口宽度优先折叠长间隔。现实时间轴折叠超过 15 分钟的空白，片段热度折叠超过 60 秒的空白。悬停在 `//` 上可查看间隔，点击可切回 **全天** 或 **完整**。两张图分别记住显示偏好，折叠不会改变统计结果。

## 影片管理

| 操作 | 方法 |
| --- | --- |
| 重命名 | 选中影片按 **F2**。新名称用于展示、搜索和导出，磁盘文件名和路径保持原样。仍可按原文件名搜索，右键可 **恢复原始名称**。 |
| 合并多来源 | 按住 **Ctrl** 多选影片，右键选择 **合并影片**。核对所选来源在全部日期的次数和时长，设置显示名称及主来源，点击 **确认合并**。每次观看记录独立保留。 |
| 管理或拆分 | 右键选择 **管理文件来源**，可以定位文件、设置主来源、校验文件或解除关联。 |

**为什么合并后，片段热度没有全部相加？** 影片合并会汇总打开次数和时长，但不同剪辑的同一时间码可能对应不同画面。默认只有校验过且 SHA-256 相同的来源才会叠加热度。可在 **管理文件来源** 中执行 **校验所选来源 → 仅保存校验**。

如果文件已离线，且确认各来源的影片时间码一致，可在 **文件来源** 选择 **全部来源**，勾选 **手动按影片位置合计全部来源**。折线和高频区间会一起更新。手动合计只影响当前视图，不会改变文件的校验状态。

## 按次观看与整理

当前分支的统计窗口默认按影片汇总。点 **按次观看** 可跨影片查找，双击一部影片或右键选 **查看这些观看** 可限定影片。日期按打开当天计算。比如查找上周误开的片段，可以点 **更多筛选 → 上周**，设置实播时长，再按来源路径缩小范围。

| 想做什么 | 如何操作 |
| --- | --- |
| 留下喜欢的影片 | 点击影片旁的 ☆。合并或拆分时可以核对结果是否收藏。 |
| 给某次观看分类 | 勾选记录后选 **加标签** 或 **加入清单**。以后再看同一部影片，新记录不会自动加入清单。 |
| 查找异常 | 在 **整理 → 待核对** 查看短时观看、仅停留、中断和疑似重复。选择保留只消除对应提醒，之后可从 **已核对** 恢复。 |
| 处理多页结果 | **勾选本页** 只选当前页。**选择全部** 固定当前匹配的已结束记录。点 **仅看已选** 核对后再导出或删除。 |

收藏、标签和清单成员修改后可在当前窗口内撤销，入口保留 15 秒。永久删除需单独确认，已有备份、导出文件和影片文件仍保留。正在播放的记录只能单独停记并删除，本次播放之后的进度不会补记。

启用保护后，整理数据随观看历史保存在私密库中。本人可以勾选已结束的观看，在 **调整可见范围** 中核对访客预览后再保存。自动授权若需要更换公开别名或增加字段，须先转为手动授权。快捷遮蔽期间保存不会恢复展示。

**历史升级**　首次打开旧库时，PotTrace 会从有效观看记录生成各文件来源的汇总。之后统计随记录一起更新。已有观看记录和可见范围保持不变。

上锁期间，每次确认的更新都会单独加密保存。新版会先对可压缩的更新做无损压缩，也能读取旧版留下的待处理记录。暂停影片后仍会记录停留时间。请保留待处理文件，手动删除会破坏记录的完整性。

## 数据管理

PotPlayer 默认数据目录为 `%LocalAppData%\PotTrace`，mpv 使用便携副本内的 `Data`。普通安装的观看历史保存在 `pottrace.db`，用户设置保存在 `settings.json`。统计窗口支持按文件名和打开日期筛选，也可在设置中排除目录。

- **导出**　使用 **文件 → 导出当前筛选** 导出全部筛选结果，或选中一部影片后选择 **导出所选影片**。CSV 适合查看会话汇总，JSON 包含已保存的片段与时间轴事件。分享前请检查文件名和私人媒体路径。
- **备份与恢复**　使用 **文件 → 备份数据库** 或 **恢复备份**。恢复时会暂停采集，并把恢复前的数据库另存为 `pottrace.db.before-restore-<唯一编号>`。
- **删除记录**　按打开日期筛选时会选取完整会话。详细视图中，导出或删除所选影片还受 **文件来源** 筛选影响。确认删除前请核对来源数和会话数。删除正在观看的会话后，本次打开期间不会再次补记。

## 常见问题

**已经连接，为什么没有记录？**

mpv 用户请确认使用新目录中的 `mpv.exe`，且已开启配置和脚本自动加载。PotPlayer 用户请依次核对播放器中是否勾选 PotTrace、统计设置中是否启用播放统计、主窗口是否暂停统计，以及影片所在目录是否被排除。打开一部符合条件的影片，确认统计窗口能识别当前文件，再连续播放约 15 秒。只有确认了当前影片及有效停留，才会生成记录。

**有累计播放时长，为什么详细列表为空？**

主窗口的“精简／详细”切换用于查看已保存的数据。要保存片段，先在 **设置 → 采集模式** 选择 **详细**，再重新打开影片。旧的精简记录只有汇总数据，详细会话还需至少一段连续实播超过 5 秒。

**片头记录有多准？**

在已验证的 1.7.23172.0 内置 D3D11 配置上，采集器会将播放器报告的当前影片完整路径、位置与视频流观测核对，以区分当前影片和预加载的下一集。若首帧前立即暂停，缺少连续推进的位置观测，片头停留仍可能少计，尚不能保证误差小于 0.1 秒。极短的往返跳转也可能落在采样间隔内。真实睡眠唤醒及长时稳定性仍待验收。[实播数据和已知边界](docs/stable-validation.md)

## 赞助项目

如果 PotTrace 帮你找回了喜欢的片段，或让你更方便地管理观看记录，欢迎请作者喝杯咖啡。你的赞助将用于新功能开发、PotPlayer 和 mpv 的兼容性测试以及日常维护。

赞助完全自愿，金额随意。所有功能均可免费使用。你也可以给 [PotTrace](https://github.com/ZHercules/PotTrace) 点一颗 Star，或在 [Issues](https://github.com/ZHercules/PotTrace/issues) 反馈问题、提出建议。

### 赞助者鸣谢

感谢以下赞助者对 PotTrace 的支持，也感谢每一位选择匿名的朋友。

- **Cyclotrimethylenetrinitramine**

## 开发与验证

mpv 通过 C 插件采集事件，详见[便携版构建和验证](docs/mpv.md#构建与验证--build-and-test)。PotPlayer 中的 AngelScript 扩展提供播放回调，正式 DirectShow 滤镜观察已连接的视频流。x64 桥接器通过命名管道将事件交给统计宿主。统计引擎计算会话、实际时长与片段，SQLite 事务提交后再确认事件，WPF 窗口查询已保存的记录。[采集器实现](native/PotTrace.Collector/README.md) · [统计规则设计](docs/playback-statistics-design.md)

从源码构建需要 Windows x64、.NET SDK 10.0.404（允许同版本带内较新补丁）、Visual Studio 2026 C++ 构建工具、Windows SDK、CMake／CTest 和 Python。安装脚本测试使用 Windows PowerShell 和 Pester 3.4.0。在仓库根目录执行以下命令。

```powershell
# 准备固定版本的 DirectShow baseclasses
python probes/DirectShowProbe/fetch_baseclasses.py

# 构建应用、桥接器和采集器，然后运行托管、原生和安装测试
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\test.ps1
python -m unittest discover -s tests/probes

# 仅构建 Standard Lite 和 Standard Full
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\publish.ps1 -Product Standard -Version 0.4.2-local
```

### 构建 Studio

在干净的输出目录构建。先按[图像处理环境说明](probes/BeautyProbe/README.md)准备 Python 依赖和 Windows SDK，再准备[固定版本的 ReShade SDK](https://github.com/crosire/reshade/tree/18deaa52de0c425a78b329e9cb3c497281cd00ec)。下例中的 `$include` 指向该 SDK 的 include 目录。

```powershell
python probes/BeautyProbe/models.py fetch --person
python probes/BeautyProbe/models.py verify --person
.\scripts\publish.ps1 -Version 0.4.2 -ReShadeInclude $include
python tests/packaging/verify_editions.py 0.4.2
python scripts/check-package-paths.py --index
```

此命令生成 Standard Lite、Standard Full 和 Studio Lite，文件名形如 `v0.4.2-win11-x64-potplayer-dev-studio-lite.zip`。用 `-Product` 和 `-Edition` 限定组合。若要同时构建 Studio Full，另传 `-OfflineSetup $setup`，其中 `$setup` 指向固定版本的 ReShade Addon 安装文件。第三方运行库、模型与本地测试素材不提交 Git。打包脚本只写入本地 artifacts，检查文件清单、隐私路径、运行时、采集器一致性和 SHA-256，并为每个 ZIP 生成校验文件。

另建 Windows 10 兼容包时，使用同一版本号和资源参数，并指定 `-Product Studio -Edition Full -Win10Compat`。维护包和资源索引的构建见[维护包说明](docs/maintenance.md#生成与验收)。

[统计包复验](tests/packaging/Verify-Release.ps1)覆盖注册表与 INI、Lite／Full 切换和卸载。[组件管理窗口复验](tests/packaging/Verify-Manager.ps1)检查选项联动。[Studio 复验](tests/packaging/Verify-Studio.ps1)使用临时播放器目录，覆盖第三方冲突、损坏资源、失败恢复和历史保留。使用解压后的包目录。默认测试 1.7.22859.0 的 INI 模式，指定 1.7.23172.0 文件目录时可追加 `-Registry`（仅在测试进程内重定向当前用户注册表）或 `-D3D11Ini`（独立 INI）。[诊断和修复复验](tests/packaging/Verify-Compatibility.ps1) 检查报告脱敏、重复键、冲突及撤销保护。

```powershell
.\tests\packaging\Verify-Manager.ps1 -Package $studio -PlayerDirectory $player
.\tests\packaging\Verify-Studio.ps1 -Standard $standard -Studio $studio -PlayerDirectory $player -Assets $assets
```

### v0.4.2 发布检查

- PotPlayer 打包脚本逐包检查版本、运行时、组件清单、采集器一致性、隐私路径和 SHA-256。使用 [兼容性测试](tests/packaging/Verify-Compatibility.ps1)复验诊断及修复流程。
- mpv 的[四包校验](tests/packaging/verify_mpv_editions.py)检查 ZIP、程序版本和组件哈希。[Lite 安装测试](tests/packaging/Verify-MpvLite.ps1)检查运行时、资源校验和独立数据目录。
- [mpv 诊断测试](tests/packaging/Verify-MpvDiagnostics.ps1)覆盖插件握手、文件占用、连续修复、撤销与隐私保护。[窗口测试](tests/packaging/Verify-MpvManager.ps1)覆盖中英文切换和原版只读保护。
- 两个播放器的 HDR 和长时间连续播放仍待验证。下列旧版记录仅说明对应版本当时的验收范围。

### v0.3.1 开发包验证

- 四种组合均检查 ZIP、SHA-256、应用与扩展版本、运行时类型、组件清单和本地路径。Standard 已在隔离的注册表和 INI 配置验证 Lite 与 Full 双向升级。
- Studio 已验证图形组件冲突拦截、安装失败回滚、按组件安装、回退上一版、退回 Standard、卸载与历史保留。Lite 已验证模型下载和哈希检查，Full 使用包内资源。
- 1.7.22859.0 默认 EVR 隔离副本上使用公开测试素材验证了主画面预览、暂停同帧调整、网格和精修、人物同步及美体。覆盖范围限短时 SDR 样本。
- 1.7.23172.0 内置 D3D11 的验证范围和复测步骤见[Studio 实播验证](probes/BeautyProbe/README.md#studio-内置-d3d11)。长时稳定性、复杂运动和 HDR 仍待验证。

### v0.2.1 发布验证

| 范围 | 结果 |
| --- | --- |
| 自动化回归 | 166 项通过，含 124 项 .NET 测试、9 项原生测试、15 项安装测试和 18 项 Python 测试。 |
| 安装包 | 在 1.7.23172.0 注册表和 1.7.22859.0 INI 隔离副本中复验双向切换、Lite 缺少运行时的拦截、快捷方式、文件哈希、卸载及历史和设置保留。 |
| 统计窗口 | 用模拟历史验证深浅主题、折叠区间展开、重启后保留两张图的显示偏好及片段定位。 |
| 发布文件 | Lite 和 Full 分别提供 SHA-256 校验文件。两个包的采集器、桥接器和播放统计脚本逐文件一致。 |

v0.2.1 发行包验证未重新进行播放器实播。此前的实播数据和待验收场景见[分版本验收记录](docs/stable-validation.md)。另见[安装包复验脚本](tests/packaging/Verify-Release.ps1)。

开发者可用[播放器探针](probes/PotPlayerProbe/README.md)和 [DirectShow 探针](probes/DirectShowProbe/README.md)复现实播场景。报告问题时请附播放器文件版本、渲染器、配置方式（INI 或注册表）、采集模式及复现步骤，并隐去日志中的私人文件路径。

只验证统计规则时，可使用仓库内的模拟器回放示例事件。下面的场景模拟打开后暂停，适合检查有效停留和实际播放时长的区别。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\dotnet.ps1 run --project .\tools\PotTrace.Simulator -- --scenario .\tools\PotTrace.Simulator\scenarios\pause-only.json
```
