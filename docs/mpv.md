# PotTrace for mpv

[English](#english) · PotTrace v0.4.2 · mpv x64

**从 v0.3.3、v0.3.4、v0.4.0 或 v0.4.1 更新**　先备份历史，退出播放器与统计窗口，再使用相同规格的 Update 或完整安装包。早于 v0.3.3 的版本请先更新到 v0.3.4。

升级保留现有普通历史和设置，隐私保护由本人选择启用。v0.3.4 无法读取受保护的历史。

实播基准为 Windows 11 x64 上的 mpv 0.42.0。需要带 C 插件支持的完整版。Studio 使用 D3D11、gpu-next 和 8 位 SDR 输出，建议一次只打开一个 Studio 视频窗口。此版本为开发预览，未验证 HDR、其他渲染器和长时间连续播放。

| 版本 | 功能 | 安装条件 |
| --- | --- | --- |
| Standard Lite | 精简和详细统计、影片管理、观看汇总、片段热度、中英文和深色模式 | .NET 10 Desktop Runtime x64 |
| Standard Full | 与 Standard Lite 相同 | 自带运行时，可离线安装 |
| Studio Lite | 包含 Standard 功能，另有基础美颜、精准面部、网格精修、人物同步和美体 | .NET 10 Desktop Runtime x64、外部图形库及模型 |
| Studio Full | 与 Studio Lite 相同 | 自带运行时、图形库和模型，可离线安装 |

Lite 缩小的是安装包下载体积。两个 Lite 包都要求安装 [Windows x64 的 .NET 10 桌面运行时](https://dotnet.microsoft.com/zh-cn/download/dotnet/10.0)。安装前会实际启动运行时检测，缺失时可改用 Full。四个包都需要本机已有的 mpv 程序。

**Studio Lite 资源**　准备一个目录，放入 `ReShade_Setup_6.9.0_Addon.exe` 或匹配的 `ReShade64.dll`。安装器仅提取并校验固定版本的图形库。可将 `payload/app/Assets.json` 列出的九个模型及依赖文件放在同一目录。双击安装时若有缺失，输入 Y 才会下载。离线用户也可使用 PotPlayer Studio Full 解压后的 `studio/offline` 目录。命令行安装时用 `-AssetDirectory` 指定资源目录，只有加上 `-DownloadModels` 才允许联网补齐缺失资源。安装前须确认 MediaPipe 指标说明。

## 一键环境配置

v0.3.4 可检测其他 mpv x64 版本，包括开发版和自定义构建。版本号带后缀时仅显示可识别的数字部分，无法解析时显示「版本未知」并进一步核对文件身份。未验证构建会显示警告。安装前及便携副本启用前都须通过 C 插件加载和统计通道应答测试。请只选择可信的本地播放器，检测会启动所选程序。

- **安装或更改组件** 时可勾选 **一键环境配置**。默认不勾选。它只操作独立便携副本，启用脚本加载、恢复播放统计并切换到详细模式。选装美颜时会配置可用的 Studio 输出。首次创建 Studio 副本自带输出预设，升级现有副本时默认保留个人渲染器。
- **仅渲染器不匹配** 时也能安装。打开图像功能会提示检查便携目录中的 `portable_config\mpv.conf`。使用下面的全局设置，排查预设或命令行覆盖后重启。如果构建缺少所需输出，需换用支持相应输出的播放器。
- **还原** 时请退出副本、面板和托盘，用 **组件管理.cmd** 选择便携副本的 `mpv.exe`，点击 **一键还原配置**。恢复原有选项，保留无关设置、组件和历史。卸载也会自动还原。备份位于 `Data\pottrace-environment.json`。使用一键配置新建的 Studio 副本还原后使用 mpv 默认输出。恢复后不满足条件的功能暂不可用。

```ini
vo=gpu-next
gpu-api=d3d11
gpu-context=d3d11
d3d11-output-mode=window
d3d11-output-format=rgba8
d3d11-output-csp=srgb
```

## 组件管理与版本维护

v0.4.2 支持管理已有的 v0.3.3、v0.3.4、v0.4.0 或 v0.4.1 受管副本。没有归属标记的副本请先备份，再安装到新目录。

1. 双击 **Install.cmd** 或 **组件管理.cmd**，选择原版 `mpv.exe` 创建独立副本。选择已安装的副本可调整组件。Studio 包可仅安装统计，也可选基础美颜、精准面部、美体和人物同步。后两项各自依赖精准面部。仅选择基础美颜时无需 AI 模型。
2. 手动选择 **检查更新** 才会联网。确认后下载并校验匹配的维护包，或从统计窗口导入离线包。已有受管副本可用 Update 保留原规格，v0.4.2 Standard 可用 Upgrade 增加 Studio。切换 Lite / Full 时请使用完整安装器。
3. 退出副本、面板和托盘，在目标包中选择已安装副本，核对版本和组件。安装器先在临时目录自检，再替换程序，保留独立标识和 Data。切换失败时尝试恢复原安装。成功后无法切回上一个版本。**撤销修复** 只处理当前版本的文件修复。
4. 可选的开始菜单快捷方式默认不创建。移动便携目录前先取消快捷方式，再在新位置启用，以免旧路径失效。
5. **快速卸载.cmd** 可移除本副本的 PotTrace，保留便携播放器、个人配置和原版 mpv。默认保留 Data。高级清理仅在核实数据归属并允许删除时可用，需另行确认。
6. 保留历史卸载后，用新版组件管理器选中同一副本的 `mpv.exe`，选择 **重新接入并保留历史**。v0.3.4 卸载器核实旧版受管副本后会留下重连记录。仅有重连记录时无法清理旧数据。以前已卸载且没有记录的副本，请先备份，再新建独立副本并恢复备份。

暂停或关闭统计时，插件停止读取影片路径和播放进度，统计引擎结束当前会话。恢复后从当前时刻重新计时。Studio 继续接收换片、暂停和重绘信号，仍可预览和精修。

## 检测与修复

v0.3.2 的更新包包含 `Manage.ps1`，版本号不变。如果原安装包没有此文件，旧副本没有维护标记。请先通过「文件」菜单备份统计，再用原版 mpv 安装到新目录，恢复备份。不要手动补写标记或复制其他副本的 `mpv.id`。

1. **安装前**　在解压包运行「兼容性检测.cmd」，选择可信的原版 `mpv.exe`。检查会启动无窗口的 mpv，禁用用户配置，显式加载 C 插件并等待临时统计通道应答。无需打开影片，不写入历史。Studio 另查 gpu-next、D3D11 支持和显卡。Studio Lite 可在「组件管理.cmd」选本地资源目录进行校验。
2. **安装后**　安装器在临时目录自检，通过后才启用新副本。再次检测时请选择新目录中的 `mpv.exe`。检查包括安装标记、版本、组件哈希和 `portable_config/mpv.conf` 全局选项。启动参数、外部引用和单独预设可能覆盖全局选项，需另行核对。要确认实际输出，在 Studio 开启美颜、播放本地 SDR 视频后点「重新检测」，查看 `Live`。未观测到新帧时，仍需实播确认。
3. **故障诊断**　在「组件管理.cmd」查看失败项，或导出新的本地 JSON 文件。报告只含版本、状态、检查项和建议，不含本地路径、影片、配置原文、通道标识和人物特征。`Runtime` 失败请修复桌面运行时或用 Full 另装。`Connection` 失败请核对 C 插件支持和通信权限。
4. **一键修复**　退出副本、托盘和面板，在同版本同规格解压包中确认待改文件。可修复受管组件、脚本自动加载以及 Studio 的 gpu-next、D3D11 与 8 位 SDR 全局选项。Studio Lite 补充外部组件需提供完整本地资源。修复会先备份再复检，失败时尝试自动回退。「撤销修复」每次恢复一组文件，可能恢复原有故障。启用历史保护后，涉及统计核心组件的整组修复无法撤销。单独修复的 `mpv.conf` 仍可撤销。修复后文件已被改动、配置键重复或归属异常时，先人工核对。修复不会修改原版 mpv、`Data`、文件关联、注册表或 PotPlayer。

## 快捷键

统计设置可修改打开窗口的组合键。在 Studio 面板的「设置 → Studio 快捷键」中可分别设置显示面板、开关美颜、按住对比、撤销和重做。输入新组合或恢复默认后保存。组件管理中的「开始菜单快捷方式」只添加普通入口。

## 使用

1. 解压所选版本，运行 `Install.cmd`，选择原版 `mpv.exe` 并确认组件。安装器读取原版程序，在其中新建 `PotTrace-mpv-Standard` 或 `PotTrace-mpv-Studio` 子目录。已有同名目录会保留，另选目录可用 `Install.ps1 -MpvDirectory "..." -Destination "..."`。
2. 用**新目录**里的 `mpv.exe` 打开本地视频，或把视频拖到它的图标上。原播放器、文件关联、PotPlayer 设置均保留。此副本使用独立的 `portable_config`，不会继承原版脚本。请勿使用 `--no-config` 或关闭脚本自动加载。
3. 按 `Ctrl+Alt+P` 打开统计。也可直接运行 `app\PotTrace.exe`，或双击托盘里的 mpv 统计图标。可在设置里修改快捷键。默认详细模式，切换采集模式从下次打开影片开始生效。
4. Studio 播放器位于前台时，按 `Ctrl+Alt+M` 打开面板，`Ctrl+Alt+B` 开关效果，按住 `Ctrl+Alt+O` 对比原画。也可从统计窗口进入「美颜与美体」。打开「精准人像」后可切换到「美体」，或在「美颜 → 脸部精修」中开启同一人物精修同步。

Studio 的美颜开关与统计设置独立。关闭效果请使用面板或效果快捷键，临时对比原画请按住对比键。普通安装和受保护安装操作一致。Studio 不按路径、标准输入或播放历史另开影片。「提前渲染，稳定画面」只保存性能偏好，常规版本使用当前帧。关闭时面板会等同一播放窗口确认原画刷新。若暂时无法确认，效果仍然关闭。隔离滤镜的适用范围和性能数据见[成片储备与稳定性复测](studio-reserve-validation.md)。

每次打开本地视频停留严格超过 10 秒才计次，暂停只增加停留。连续实际播放严格超过 5 秒才显示片段。变速记在片段内，跳转、暂停会截断片段。计时采用 mpv 事件和约 100 毫秒的采样，低帧率、卡顿和退出边界存在误差。队列中的未载入条目、纯音频、静态图片、URL 和 UNC 路径不在本版统计范围。

应用数据存放在新目录的 `Data` 下，包括 `pottrace.db` 和保存后的 `settings.json`。每次安装使用独立标识和进程通信通道。请勿同时运行直接复制出来的相同标识副本。要备份历史，请使用统计窗口的文件菜单，或在播放器和托盘进程退出后复制整个 `Data`。要卸载 PotTrace，请先退出副本、面板和托盘，运行 **快速卸载.cmd**。默认保留播放器和历史记录。

Studio 仅在当前影片内保留用于人物同步的特征，只同步手动精修。换片会停用当前效果并释放绑定，需要为新影片重新开启。画面和人物特征在本机处理。MediaPipe 可能向 Google 发送使用和性能指标。若无需这些组件可安装 Standard。首次加载渲染组件或 AI 模型可能较慢。模型定位不可靠时对应区域保留原画。

## English

**Updating from v0.3.3, v0.3.4, v0.4.0 or v0.4.1**　Back up history and close the player and statistics window. Use Update or a full installer with the same edition and components. Releases older than v0.3.3 need to reach v0.3.4 first.

History protection is optional. Upgrading keeps ordinary history and settings. The public v0.3.4 build cannot read protected history.

The installer provides **Configure environment** and **Restore environment** in **Manage.cmd**. The optional checkbox enables script loading, resumes detailed tracking and configures Studio output when Beauty is selected. The original player is untouched. A renderer mismatch leaves effects unavailable and shows the settings for `portable_config\mpv.conf` listed [above](#一键环境配置). Check launch overrides and restart. Exit the player, panel and tray before restoring the portable copy. Uninstall automatically restores managed settings. Keep `Data\pottrace-environment.json` until then.

The playback reference is mpv 0.42.0 x64 on Windows 11. The installer also accepts development and custom version labels. Setup warns about untested builds and displays “Unknown version” if it cannot extract a version number. Choose a trusted local player. Setup starts mpv to verify the C plugin and tracking connection before installation and again in the staged copy.

Standard includes local history, session details, library management, heatmaps, bilingual UI and dark mode. Studio adds face and body effects, mesh editing and within-film person matching.

**Lite and Full** are available for both products. Lite requires the [.NET 10 Desktop Runtime for Windows x64](https://dotnet.microsoft.com/en-us/download/dotnet/10.0). Full includes the runtime and, for Studio, all offline graphics and model resources. All four packages require an existing copy of mpv.

**Studio Lite** requires a folder containing the pinned `ReShade_Setup_6.9.0_Addon.exe` or `ReShade64.dll`. Setup extracts the library without running the ReShade installer. Place all nine files listed in `payload/app/Assets.json` in the same folder for offline setup, or confirm the download of missing dependencies. You can reuse the `studio/offline` folder of PotPlayer Studio Full. From PowerShell, specify `-AssetDirectory` and optionally `-DownloadModels`. All imported resources are verified before activation.

Use one Studio window at a time. Studio uses gpu-next with D3D11 and 8-bit SDR. HDR, other renderers and extended playback have not been validated.

1. Extract a package and run `Install.cmd`. Select the original `mpv.exe` and confirm the components. Setup creates a new `PotTrace-mpv-Standard` or `PotTrace-mpv-Studio` folder inside it. Existing folders are never overwritten.
2. Open local movies with the **new** `mpv.exe`. This copy has its own `portable_config`, scripts and settings. Keep configuration and automatic script loading enabled. Original file associations and PotPlayer settings stay intact.
3. Use `Ctrl+Alt+P` for history, double-click the tray icon or run `app\PotTrace.exe`. Detailed capture is on by default. The Settings window lets you change the shortcut or switch modes for future sessions.
4. With Studio in the foreground, use `Ctrl+Alt+M` for the panel, `Ctrl+Alt+B` to toggle effects and hold `Ctrl+Alt+O` to compare. Enable precision mode to access body effects and mesh editing.

Only loaded local videos count. Stay longer than ten seconds for a valid opening. Pauses contribute to dwell time only. Detailed segments require over five seconds of continuous playback. Speed changes remain within a segment. Seeks and pauses end it. Sampling at roughly 100 ms intervals introduces boundary error. Audio, stills, URLs and UNC paths are outside this preview.

Each installation has its own ID and `Data` directory. Use the File menu to back up history. To remove PotTrace, close the player, panel and tray app, then run **Uninstall.cmd**. The player and history are kept by default. Person matching keeps features in memory for the current movie and applies only to manual edits. Changing movies clears the binding and turns off the effect. Frames and features are processed locally. MediaPipe may report performance and usage metrics to Google. Choose Standard to omit AI components.

### Shortcuts

Use statistics settings to change the shortcut for opening history. Under Studio shortcuts, set the panel, toggle, hold-to-compare, undo and redo keys and save. The component manager offers an optional Start menu link without a hotkey.

### Components and maintenance

PotTrace v0.4.2 updates managed v0.3.3, v0.3.4, v0.4.0 and v0.4.1 copies. Back up unmarked installations and use a new folder.

- Run **Install.cmd** or **Manage.cmd**. Select the original executable to create a portable copy, or select a managed copy to change components. Studio can install tracking alone, basic beauty without AI, or precision face with optional body and person matching.
- **Check updates** runs on demand. Confirm before downloading the matching package, or import a verified offline ZIP from the history window. Use Update to keep your edition or Upgrade to add Studio at the same version.
- Setup tests a staged copy before activation and attempts to restore the original installation if the switch fails. A successful update is permanent. Undo repair only reverses file repairs in the current version.
- You can launch statistics from the optional Start menu shortcut. Disable the shortcut before moving the copy and enable it again at the new location.
- **Uninstall.cmd** removes PotTrace. The player and personal profile remain. Keeping Data is the default. Only verified, eligible data can be removed after a second confirmation.
- Pausing tracking ends the session and stops the plugin from reading paths and positions. Resume begins a fresh session. Studio continues to receive film changes, pause state and redraw requests. Turn off effects directly in Studio. The experimental pre-render filter uses only decoded player frames and is excluded from regular packages.

### Checks and repairs

The refreshed v0.3.2 packages include `Manage.ps1` and keep the same version number. Copies installed from earlier packages without that script lack the ownership marker. Back up history from the File menu, install from the original mpv into a fresh folder, and restore the backup. Never copy `mpv.id` between installations.

1. **Preflight** — Run **Check.cmd** and select a trusted original `mpv.exe`. A hidden instance ignores personal settings, loads the C plugin explicitly and waits for an acknowledgment on a private channel. No video or history is needed. Studio checks gpu-next, D3D11 and GPU support. In Studio Lite, use **Manage.cmd** to check local resources.
2. **Self-test** — Setup checks the staged copy before activating it. Select the new `mpv.exe` for subsequent checks of ownership, version, files and global `mpv.conf` options. Check includes, profiles and command-line overrides separately. To verify actual Studio output, enable effects, play a local SDR video and refresh. Look for a new frame in `Live`.
3. **Diagnosis** — Use **Manage.cmd** to inspect failures and export a new local JSON report. Reports omit paths, media, raw configuration, channel IDs and face features. For `Runtime`, repair the desktop runtime or install a Full copy. For `Connection`, check C plugin support and local IPC permissions.
4. **Repair** — Close the player, tray and panel. In the matching package review the affected files and confirm **Repair**. Setup can restore managed files, script loading and Studio output options. Studio Lite needs a complete local folder to replace external assets. Files are backed up and rechecked. A failed repair triggers rollback. **Undo repair** restores one change set at a time, including previous faults. With history protection enabled, you cannot undo a repair that changed any core tracking files. You can still undo a separate repair of `mpv.conf`. Review later edits, duplicate keys and ownership issues manually. Repairs leave the original mpv, `Data`, file associations, registry and PotPlayer alone.

命令行示例 / PowerShell examples (run in the extracted package)

```powershell
.\Manage.ps1 -Action Diagnose -MpvDirectory $original
.\Manage.ps1 -Action Diagnose -MpvDirectory $portable -ReportPath "$PWD\check.json"
.\Manage.ps1 -Action Repair -MpvDirectory $portable -AssetDirectory $assets
.\Manage.ps1 -Action Undo -MpvDirectory $portable
.\Manage.ps1 -Action Updates -MpvDirectory $portable
.\Manage.ps1 -Action Apply -MpvDirectory $portable -Components Core,Beauty,Face,Body -AcceptMetrics -AssetDirectory $assets
.\Manage.ps1 -Action Shortcut -MpvDirectory $portable
.\Manage.ps1 -Action RemoveShortcut -MpvDirectory $portable
.\Manage.ps1 -Action Uninstall -MpvDirectory $portable
```

## 构建与验证 / Build and test

```powershell
# Build all four packages and check their contents.
./scripts/publish-mpv.ps1 -Version 0.4.2 -Product All -Edition Both -ReShadeInclude $include -OfflineSetup $setup
python tests/packaging/verify_mpv_editions.py 0.4.2
./tests/packaging/Verify-MpvDiagnostics.ps1 -Package $package -MpvDirectory $original -AssetDirectory $assets
./tests/packaging/Verify-MpvManager.ps1 -Package $package -MpvDirectory $original
# Alternatively, build just the two Lite packages without offline assets.
./scripts/publish-mpv.ps1 -Version 0.4.2 -Product All -Edition Lite -ReShadeInclude $include
python tests/packaging/verify_mpv_editions.py 0.4.2 --edition Lite
python probes/Mpv/verify_history.py out/mpv-test <clip-a> <clip-b> --policy
./tests/packaging/Verify-MpvLifecycle.ps1 -MpvDirectory $original -Standard $standard -Studio $studio -AssetDirectory $assets
./tests/packaging/Verify-MpvUpdates.ps1 -Package $studio
powershell.exe -STA -File probes/Mpv/Verify-Studio.ps1 -Directory out/mpv-test -Video <clip-a> -DiagnosticPackage $package
powershell.exe -STA -File probes/Mpv/Verify-Studio.ps1 -Directory out/mpv-test -Video <portrait-clip>
powershell.exe -STA -File probes/Mpv/Verify-Studio.ps1 -Directory out/mpv-test -Video <pose-clip> -BodyFixture
```

Use the same x64 build tools and pinned Studio model assets as the PotPlayer project. The first native build downloads the pinned mpv 0.42.0 client header. For integration tests install into a fresh directory under `out`, use distinct local videos at least 15 seconds long, and keep the Studio test window visible. See [mpv C plugins](https://mpv.io/manual/stable/#c-plugins) and [mpv events](https://mpv.io/manual/stable/#list-of-events).
