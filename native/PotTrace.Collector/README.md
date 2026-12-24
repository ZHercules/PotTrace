# 正式采集器开发增量

`PotTrace.Collector.ax` 是独立于诊断探针的 x64 DirectShow 视频透传滤镜，使用私有 CLSID `{A5092F25-09C8-46EB-9138-638E3C0B4287}`。开发预览包自 0.1.0-preview.4 起包含此 AX。稳定版验收仍在进行。不要运行 `regsvr32`；全局注册入口主动拒绝注册。

## 构建

在仓库根目录先运行 `python probes/DirectShowProbe/fetch_baseclasses.py`，再运行 `scripts/build.ps1`。下载器固定到 Windows classic samples 的提交 `434f6002bdf9cf9829406c3ff2b33387982d6168`；构建前 `scripts/verify-directshow.ps1` 校验源文件、许可证和 SHA-256 清单。现有 C++20 构建对旧版 DirectShow 头文件显式使用兼容选项，未修改上游代码。

输出为 `out/collector/Release/PotTrace.Collector.ax`。生产与诊断包装器共用当前来源、连接渲染器和复合观测逻辑；诊断包装器仍可独立构建。

## Studio 解码帧接入

同一 AX 还提供私有 CLSID `{D2B62792-14F3-408C-82D0-B4F47D400346}`。此滤镜单独连接软件解码器输出，仅接受逐行、有限范围 SDR NV12，最大 1920×1080，15 至 120 帧/秒。缺少色彩标记时按常规有限范围处理，576 行及以下使用 BT.601，其余使用 BT.709。该类不启动统计服务，不读取采集授权或媒体文件。仅在进程内已加载的 `PotTraceFace.addon64` 通过 `PotTrace_StudioSampleV1` 允许后才向其传递样本数据。

在播放器建立连接时，滤镜从邻接 INI 的 `PolicyPath` 取得数据目录，仅读取其中的 `studio-prerender-v1.txt`。只有内容为单个 ASCII 字符 `1` 才会在原分配器提交前尝试增加缓冲区数量。申请量按帧率、尺寸和可用内存计算，给解码与显示保留三个槽。分配器或下游拒绝时恢复原参数。播放过程中开关效果不重新分配播放器缓冲区，新的池容量在下次建图时生效。

DirectShow 新段已建立且参考时钟正常、仍在等待 `Run` 时，插件可以暂存尚未定时的解码副本。滤镜在 `Run` 确认后发送一次时钟偏移。正常暂停、时钟丢失、刷新和停止不能借用上一次起点。刷新时仅允许同一滤镜和同一绑定在相同显卡上交接空闲设备，不复用任何画面。

队列保留原始 DirectShow 样本，原样传递时间戳。下游可以立即收帧时不等待补满。60 fps 及以下异步交付最多 30 个样本，分配器扩容按 96 MiB 限制。更高帧率最多 40 个样本，扩容按 120 MiB 限制。实际深度还受插件请求、可用内存和分配器容量约束。非 1 倍速播放段仅透传原画。关闭效果时先按序交付已有原画，正常片尾交付完毕才发出 EOS，跳转清空和停止时释放旧段。实测见[成片储备与音画同步](../../docs/studio-installed-prerender.md)。

无界面测试使用临时图和独立测试插件，可在开发者 PowerShell 中执行。测试插件仅供该测试使用。

```powershell
cmake -S native/PotTrace.Collector -B out/regular-feed -G "Visual Studio 18 2026" -A x64
cmake --build out/regular-feed --config Release --target StudioFeedTests
ctest --test-dir out/regular-feed -C Release --output-on-failure
```

## 隔离配置

AX 邻接的 UTF-16 `pottrace-collector.ini`：

```ini
[PotTrace]
BridgePath=D:\isolated\player\Extension\Playback\Statistics\PotTrace.Bridge.dll
PolicyPath=D:\isolated\data\capture-policy.json
PlayerIni=D:\isolated\player\PotPlayerMini64.ini
Diagnostics=0
```

三个路径必须是本地绝对路径；PlayerIni 必须对应当前进程可执行文件。Bridge 邻接的 `pottrace-bridge.ini` 须含 `SourceMode=DirectShow`、`CaptureBackend=Collector`，并配置隔离宿主、数据目录与 channel。测试工具负责生成私有滤镜覆盖配置，退出后恢复副本原文件；快速安装器登记滤镜，卸载时检查其内容并保留其他滤镜。

唯一采集授权文件为 UTF-8 `capture-policy.json`：

```json
{"Enabled":true,"RecordingPaused":false,"Revision":1}
```

没有文件、格式错误、未知字段或插件未勾选时停止采集。`--collector` 宿主即使首次缺文件也保留策略存储入口；在设置中勾选“启用播放统计”，或者点击“启用统计”，即可创建策略。修改使用递增版本、串行写入及原子替换；原生读者允许删除共享。旧脚本预览未启用 collector 模式时保持原行为。

## 生命周期与边界

- 滤镜只透传视频。源文件查询、外部 COM 查询、配置读取及 Bridge 加载放在后台；无需等待脚本报告影片身份，也不依赖 `POTTRACE_*` 测试环境变量。
- 每个播放器进程固定四个查询线程和一个控制线程，同时最多观察两个图。查询或最终 COM Release 阻塞时占用原槽，不强杀线程、不无限创建替代线程。模块固定到播放器退出。
- 只在槽位接纳后分配绑定编号，过期 generation 的查询不能发布。退图通过独立终止邮箱及时关闭旧绑定，不等待阻塞查询；终止邮箱耗尽时抑制采集，不能假定关闭成功。
- 控制线程约每 25ms 检查策略及 PotPlayer 的真实扩展勾选状态；操作系统调度和文件访问可能增加延迟，因此这不是用户操作到截止时间的精度承诺。关闭期间不回填；重新启用从新观察开始。主动退出宿主抑制当前播放器实例重启宿主；下次启动播放器重新按授权加载。
- 暂停影片计入已确认停留，不增加实播时长。队列中的文件不作为当前影片。未知载入区间、复合查询超过 50ms 或来源不一致时不补算。
- `Diagnostics=1` 写固定大小的 `collector-health.json` 与临时文件，包含时间、线程/占用槽、异常/拒绝/丢失计数、开关状态，不写影片路径。默认关闭；这不是用户可见的完整质量诊断界面。

在 1.7.23172.0 注册表配置或设置了 `ConfirmPlaybackPath=1` 的采集器配置下，内置 D3D11 终端可以使用脚本提供的当前影片完整路径确认来源。诊断中的 `firstRunningGraph`、`firstCurrentCallback`、`firstConfirmedGraph` 是同一进程单调时钟上的首次时间戳，零表示尚未观察到。播放后暂停才交付的回调也可与此前的图内样本核对。桥接器最多保留一条候选来源的 20 秒、2048 条观测；跨来源、寻址、策略切换或证据不足时放弃补计。累计播放取自可确认的图内采样时刻，回调交付时间仅用于身份判断。

## 验证

`scripts/test.ps1` 包含激活、生命周期、策略并发保存和桥接终止边界回归。真实播放器使用 `probes/DirectShowProbe/run_collector_probe.py`；它只允许 `out/player`，检测其他 PotPlayer 实例以防 `/current` 命令误发。

```powershell
python probes/DirectShowProbe/run_collector_probe.py --controls --ui-controls --switches 100 --restarts 3
python probes/DirectShowProbe/run_collector_probe.py --first-enable --auto-next --controls --ui-controls --restarts 3
```

本机工具需 Python 3.12，以及 `.tools/python` 中的 psutil、pywinauto、imageio-ffmpeg；先准备已配置播放统计扩展的独立播放器副本。每轮生成媒体、数据库、配置及结果，失败不覆盖。`--baseline` 为无 AX 资源对照。通过这些检查不代表 100ms 精度、预加载所有配置、第三方永久阻塞、睡眠或 24 小时稳定门槛通过，结果始终包含 `deployment_eligible=false`。

当前 Bridge/宿主仍为配套构建的预览通信协议和数据库。版本握手、稳定库迁移、正式安装回退、用户界面质量状态与大历史性能尚未实现，详见 [验收报告](../../docs/stable-validation.md)。

启动阶段现在单独保存 `startup-<尝试编号>-<PID>.json`，在清理前记录退出码、窗口与模块快照；启动失败不会自动重试成成功。原始一次退出已按用户决定忽略并归档，不再作为验收阻塞项，参见 [专项调查](../../docs/startup-exit-investigation.md)。
