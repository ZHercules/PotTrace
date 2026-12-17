# PotTrace for mpv

[English](#english) · [下载 v0.3.2 开发版 / Download v0.3.2](https://github.com/ZHercules/PotTrace/releases/tag/v0.3.2)

适配 Windows 11 x64 上的 mpv 0.42.0。需要带 C 插件支持的完整版。Studio 使用 D3D11、gpu-next 和 8 位 SDR 输出，建议一次只打开一个 Studio 视频窗口。此版本为开发预览，未验证 HDR、其他渲染器和长时间连续播放。

| 版本 | 功能 | 安装条件 |
| --- | --- | --- |
| Standard Lite | 精简和详细统计、影片管理、观看汇总、片段热度、中英文和深色模式 | .NET 10 Desktop Runtime x64 |
| Standard Full | 与 Standard Lite 相同 | 自带运行时，可离线安装 |
| Studio Lite | 包含 Standard 功能，另有基础美颜、精准面部、网格精修、人物同步和美体 | .NET 10 Desktop Runtime x64、外部图形库及模型 |
| Studio Full | 与 Studio Lite 相同 | 自带运行时、图形库和模型，可离线安装 |

Lite 缩小的是安装包下载体积。两个 Lite 包都要求安装 [Windows x64 的 .NET 10 桌面运行时](https://dotnet.microsoft.com/zh-cn/download/dotnet/10.0)。安装前会实际启动运行时检测，缺失时可改用 Full。四个包都需要本机已有的 mpv 程序。

**Studio Lite 资源**　准备一个目录，放入 `ReShade_Setup_6.9.0_Addon.exe` 或匹配的 `ReShade64.dll`。安装器仅提取并校验固定版本的图形库。可将 `payload/app/Assets.json` 列出的九个模型及依赖文件放在同一目录。双击安装时若有缺失，输入 Y 才会下载。离线用户也可使用 PotPlayer Studio Full 解压后的 `studio/offline` 目录。命令行安装时用 `-AssetDirectory` 指定资源目录，只有加上 `-DownloadModels` 才允许联网补齐缺失资源。安装前须确认 MediaPipe 指标说明。

## 使用

1. 解压所选版本，运行 `Install.cmd`，输入本机 mpv 文件夹或 `mpv.exe` 路径。安装器读取原版程序，在其中新建 `PotTrace-mpv-Standard` 或 `PotTrace-mpv-Studio` 子目录。已有同名目录会保留，另选目录可用 `Install.ps1 -MpvDirectory "..." -Destination "..."`。
2. 用**新目录**里的 `mpv.exe` 打开本地视频，或把视频拖到它的图标上。原播放器、文件关联、PotPlayer 设置均保留。此副本使用独立的 `portable_config`，不会继承原版脚本。请勿使用 `--no-config` 或关闭脚本自动加载。
3. 按 `Ctrl+Alt+P` 打开统计。也可直接运行 `app\PotTrace.exe`，或双击托盘里的 mpv 统计图标。可在设置里修改快捷键。默认详细模式，切换采集模式从下次打开影片开始生效。
4. Studio 播放器位于前台时，按 `Ctrl+Alt+M` 打开面板，`Ctrl+Alt+B` 开关效果，按住 `Ctrl+Alt+O` 对比原画。也可从统计窗口进入「美颜与美体」。打开精准面部后可展开美体，或打开网格和同一人物精修同步。

每次打开本地视频停留严格超过 10 秒才计次，暂停只增加停留。连续实际播放严格超过 5 秒才显示片段。变速记在片段内，跳转、暂停会截断片段。计时采用 mpv 事件和约 100 毫秒的采样，低帧率、卡顿和退出边界存在误差。队列中的未载入条目、纯音频、静态图片、URL 和 UNC 路径不在本版统计范围。

应用数据存放在新目录的 `Data` 下，包括 `pottrace.db` 和保存后的 `settings.json`。每次安装使用独立标识和进程通信通道。请勿同时运行直接复制出来的相同标识副本。要备份历史，请使用统计窗口的文件菜单，或在播放器和托盘进程退出后复制整个 `Data`。卸载时退出副本和托盘，备份后移除该副本目录即可。请勿移除上级的原播放器目录。

Studio 仅在当前影片内保留用于人物同步的特征，只同步手动精修。换片会停用当前效果并释放绑定，需要为新影片重新开启。画面和人物特征在本机处理。MediaPipe 可能向 Google 发送使用和性能指标。若无需这些组件可安装 Standard。首次加载渲染组件或 AI 模型可能较慢。模型定位不可靠时对应区域保留原画。

## English

This development preview targets a C-plugin-enabled mpv 0.42.0 x64 on Windows 11. Standard includes local history, session details, library management, heatmaps, bilingual UI and dark mode. Studio adds face and body effects, mesh editing and within-film person matching.

**Lite and Full** are available for both products. Lite requires the [.NET 10 Desktop Runtime for Windows x64](https://dotnet.microsoft.com/en-us/download/dotnet/10.0). Full includes the runtime and, for Studio, all offline graphics and model resources. All four packages require an existing copy of mpv.

**Studio Lite** requires a folder containing the pinned `ReShade_Setup_6.9.0_Addon.exe` or `ReShade64.dll`. Setup extracts the library without running the ReShade installer. Place all nine files listed in `payload/app/Assets.json` in the same folder for offline setup, or confirm the download of missing dependencies. You can reuse the `studio/offline` folder of PotPlayer Studio Full. From PowerShell, specify `-AssetDirectory` and optionally `-DownloadModels`. All imported resources are verified before activation.

Use one Studio window at a time. Studio uses gpu-next with D3D11 and 8-bit SDR. HDR, other renderers and extended playback have not been validated.

1. Extract a package and run `Install.cmd`. Select the folder containing mpv or enter the path to `mpv.exe`. Setup creates a new `PotTrace-mpv-Standard` or `PotTrace-mpv-Studio` folder inside it. Existing folders are never overwritten.
2. Open local movies with the **new** `mpv.exe`. This copy has its own `portable_config`, scripts and settings. Keep configuration and automatic script loading enabled. Original file associations and PotPlayer settings stay intact.
3. Use `Ctrl+Alt+P` for history, double-click the tray icon or run `app\PotTrace.exe`. Detailed capture is on by default. The Settings window lets you change the shortcut or switch modes for future sessions.
4. With Studio in the foreground, use `Ctrl+Alt+M` for the panel, `Ctrl+Alt+B` to toggle effects and hold `Ctrl+Alt+O` to compare. Enable precision mode to access body effects and mesh editing.

Only loaded local videos count. Stay longer than ten seconds for a valid opening. Pauses contribute to dwell time only. Detailed segments require over five seconds of continuous playback. Speed changes remain within a segment. Seeks and pauses end it. Sampling at roughly 100 ms intervals introduces boundary error. Audio, stills, URLs and UNC paths are outside this preview.

Each installation has its own ID and `Data` directory. Use the File menu to back up history. To remove a copy, exit its player and tray process, back up `Data`, and remove only that copy. Person matching keeps features in memory for the current movie and applies only to manual edits. Changing movies clears the binding and turns off the effect. Frames and features are processed locally. MediaPipe may report performance and usage metrics to Google. Choose Standard to omit AI components.

## 构建与验证 / Build and test

```powershell
# Build all four packages and check their contents.
./scripts/publish-mpv.ps1 -Version 0.3.2 -Product All -Edition Both -ReShadeInclude $include -OfflineSetup $setup
python tests/packaging/verify_mpv_editions.py 0.3.2
# Alternatively, build just the two Lite packages without offline assets.
./scripts/publish-mpv.ps1 -Version 0.3.2 -Product All -Edition Lite -ReShadeInclude $include
python probes/Mpv/verify_history.py out/mpv-test <clip-a> <clip-b>
powershell.exe -STA -File probes/Mpv/Verify-Studio.ps1 -Directory out/mpv-test -Video <portrait-clip>
powershell.exe -STA -File probes/Mpv/Verify-Studio.ps1 -Directory out/mpv-test -Video <pose-clip> -BodyFixture
```

Use the same x64 build tools and pinned Studio model assets as the PotPlayer project. The first native build downloads the pinned mpv 0.42.0 client header. For integration tests install into a fresh directory under `out`, use distinct local videos at least 15 seconds long, and keep the Studio test window visible. See [mpv C plugins](https://mpv.io/manual/stable/#c-plugins) and [mpv events](https://mpv.io/manual/stable/#list-of-events).
