# DirectShow 隔离取证原型

这不是安装包。默认只记录诊断；`--ingest` 会在本次 `out/graph-probe-*/data` 中启动真实宿主并写入实验历史，退出后恢复副本配置和桥接文件。**通用兼容性及部署验收尚未完成，禁止部署到正式播放器**。来源原型见 [验证报告](../../docs/directshow-validation.md)，在线链路见 [接入进展](../../docs/graph-ingestion-validation.md)。

## 范围与隔离

- 仅允许 `out/` 下的播放器；运行前拒绝已有其他 PotPlayer 主窗口，防止 `/current` 发错实例。
- 使用合成的静音 AVI 或 H.264/AAC MP4/MKV。MP4/MKV 当前集红色、下一集蓝色；同名影片位于不同目录。
- 临时修改副本 INI 的私有滤镜 Override 和桥接配置，退出后按原始字节恢复。无系统 COM 注册；DLL 注册入口直接返回拒绝。
- 文件依赖位于忽略的 `out/deps/`；Python 工具依赖位于工作区 `.tools/python`。不修改用户 WebView2 目录权限。
- 当前图内模块固定到进程退出，后台日志线程随进程结束；这是取证原型的生命周期，不能直接作为产品实现。

## 复现

### 隐私播放实测

使用与当前源码匹配的已解压 PotPlayer 测试包和干净的 x64 播放器目录。先关闭其他 PotPlayer 实例。运行前需具备 .NET 10 桌面运行时及 SDK、Python、psutil 和 imageio-ffmpeg。Studio 画面测试使用 Studio Full、Pillow、pywin32 和 pywinauto。

```powershell
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $standardDir
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $standardDir -MatchRegisteredPlayer -DelayConfirmationMs 1200 -Scenario folder,locked,deny,outside
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $standardDir -MatchRegisteredPlayer -DelayConfirmationMs 1200 -ConfirmationDelivery SkipFirst -Scenario folder
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $standardDir -MatchRegisteredPlayer -DelayConfirmationMs 1200 -ConfirmationDelivery BatchSecond -Scenario folder
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $standardDir -MatchRegisteredPlayer -Scenario mixed
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $standardDir -DelayConfirmationMs 5000 -Scenario folder,locked
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $standardDir -MatchRegisteredPlayer -Scenario delayed,timeout,cycles,approve
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $standardDir -Scenario resume,soak
./probes/DirectShowProbe/Verify-PrivatePlayback.ps1 -PlayerDirectory $playerDir -Package $studioFullDir -Scenario beauty,beautyStopped,beautyDenied
```

脚本只复制白名单内的播放器组件，在 `out/pp-private-*` 创建独立 INI、宿主数据、WebView2 目录和随机通信通道。它使用真实播放器、安装包中的采集器和宿主，默认播放 15 秒的合成静音片段。本人设置、验证和结果读取使用同一源码构建的数据进程，凭据随机生成且不写进命令行。只向本次启动进程的窗口发送暂停、恢复和关闭命令。另有[需要前台按键的遮蔽场景](#隔离实播验证快捷遮蔽)，默认不执行。测试退出时清理该临时安装自己的本机绑定，测试目录仅供排查。

默认场景依次覆盖上锁期间暂停和恢复、正常结束后只公开别名和次数、全局停记、中文目录内仅本人记录、目录内禁记及目录外恢复。每次解锁前先检查访客结果和统计目录中是否含有本次合成片名的明文，再核对本人的会话、片段和中断。可在 `-Scenario` 中重复 `locked` 进行多次启动验证。测试不检查播放器自己的播放列表、Windows 最近文件、真实影片或鼠标验证入口。

`mixed` 需要 pywinauto。它在同一个临时安装内同时打开两个窗口，播放文件名相同、所在目录不同的合成影片，第二个目录禁止记录。脚本短暂打开该测试宿主的访客窗口，读取底栏，核对「部分窗口记录中」、未显示合成片名且只保存第一条。它会关闭自己打开的窗口。

`-MatchRegisteredPlayer` 只读取当前用户的播放器登记路径和渲染器配置，核对启动器和核心库的 SHA-256、无相邻 INI 和 DWORD 类型的 `VideoRen2=15`。实播使用新建的独立 INI，不会把日用用户配置复制给测试播放器。

`-DelayConfirmationMs` 默认为 0，使用原有回调。正值只改动一次性播放器副本中的统计脚本，等首次达到指定媒体位置的真实进度回调到达后再发送打开、开始及进度。在此之前，脚本不转发暂停和恢复。播放器、DirectShow 实际采样及数据库写入均按正常时钟运行。参数表示最早允许报告的媒体位置，实际送达时间可能更晚。

`-ConfirmationDelivery` 默认值为 `Together`。`SkipFirst` 在发送打开和开始后跳过第一次进度。`BatchSecond` 缓存第二次进度，等第三次到达时按顺序一起发送。两项仅影响测试副本的回调，不修改采集时钟或原始媒体位置。

对正常完整播放的每条记录，检查实播毫秒数与 PotPlayer 报告片长的绝对差不超过 500 毫秒。对 `folder`、`outside`、`approve` 和 `soak` 还检查首个详细片段起点不晚于 500 毫秒。暂停时间单独核对。刻意制造中断的 `resume` 和 `timeout` 保留各自的缺口检查，停记场景检查没有新增记录。

| 场景 | 操作与预期 |
| --- | --- |
| `delayed` | 暂停再继续，播放器保持前进，单独挂起测试统计进程 2.6 秒。检查恢复后没有中断。 |
| `timeout` | 同样挂起统计进程 6.3 秒。检查超时重连产生一次缺口，已配置自动公开的记录仍仅本人可见。 |
| `cycles` | 交替暂停和继续 12 次。检查每次状态变化以及所有短段的合计播放时长。 |
| `resume` | 暂停视频，挂起本次播放器进程 4 秒后恢复。检查缺口未计时且没有自动公开。电脑保持运行。 |
| `soak` | 实播 180 秒合成动态图，每 30 秒核对实际位置，最后核对总时长和中断。 |
| `beauty` | 显示合成色块和 Studio 面板，在同一暂停帧上开启提亮再关闭，检查绑定、色值及恢复。 |
| `beautyStopped`、`beautyDenied` | 分别测试全局停记和目录禁记。确认开启美颜能改变色值，关闭后恢复，统计库不新增观看记录。 |

Studio 场景需保持测试视频窗口无遮挡。仅从测试视频区域读取单点色值，不保存截图。故障注入前按路径和进程身份核对测试对象。不要在挂起测试进程期间强制终止脚本。

#### 实播检查播放记录管理与整理

`-CheckRecords` 只操作本次新建的隔离库。请至少安排两次可入库播放，将唯一一次 `approve` 放在最后。该项会在本人验证后检查按次查询、详情与总时长、收藏、标签、清单排序、撤销、待核对及恢复、选择性 CSV 和 JSON 导出、授权调整、上锁与精确删除。导出的临时文件只位于副本目录，核对后立即删除。导出内容和私密文件还会接受明文标记检查。

```powershell
$probe = './probes/DirectShowProbe/Verify-PrivatePlayback.ps1'
& $probe -PlayerDirectory $playerDir -Package $standardDir -MatchRegisteredPlayer -Scenario resume,folder,approve -DelayConfirmationMs 1200 -ConfirmationDelivery SkipFirst -CheckRecords
& $probe -PlayerDirectory $mpvDir -Package $mpvStandardDir -Mpv -Scenario idle,locked,folder,approve -CheckRecords
& $probe -PlayerDirectory $mpvDir -Package $mpvStandardDir -Mpv -Scenario conceal,concealFour,concealCustom,concealPaused,approve -CheckRecords
```

mpv 使用安装副本和本地合成影片，通过独立 IPC 读取片长和进度。`idle` 在打开前设为暂停，检查停留超过十秒且实播为零。普通实播使用包内原始插件。仅 mpv 遮蔽用例会用本地源码临时构建带 `POTTRACE_MPV_STOP_PROBE` 的插件，替换隔离副本内的插件。请使用与测试包对应的工作树。这个探针只在测试进程预建的共享内存中写入首次停记的性能计数器值。计时从调用 Windows SendInput 前开始，到采集关闭且当前影片采样状态已清空为止。

遮蔽测试会短暂置前统计窗口。先关闭其他播放器和统计窗口，测试时避免操作键盘。四窗口和改键用例将测试进程限制到两个逻辑处理器，增加短时负载并挂起测试窗口的界面线程 450 毫秒。脚本在发送前检查前台窗口与按键状态。播放器继续推进至少两秒后，核对密文哈希、待处理采样、入库时间线、片段截止时间、重启后停记状态和访客可见范围。

#### 实播检查统计和 Studio 快捷键

仅在明确允许前台输入的交互桌面上运行。先退出两款播放器、统计窗口、后台与 Studio。逐个运行下面的命令，期间不要使用键盘和鼠标。使用解压后的 Studio Full 测试包和本机已校验的公开测试图片 `.tools/beauty-runtime/astronaut.png`。精准面部依赖本机 MediaPipe，可能向 Google 发送使用和性能指标。确认接受后再使用 `-AcceptMetrics`。

```powershell
.\probes\DirectShowProbe\Verify-PrivatePlayback.ps1 -PlayerDirectory out/beauty-player -Package artifacts/v0.3.4-privacy.12-win11-x64-potplayer-dev-studio-full -MatchRegisteredPlayer -ShortcutTest -AcceptMetrics
.\probes\DirectShowProbe\Verify-PrivatePlayback.ps1 -PlayerDirectory out/source-mpv -Package artifacts/v0.3.4-mpv.12-win11-x64-mpv-dev-studio-full -Mpv -ShortcutTest -AcceptMetrics
```

mpv 的源目录应只含播放器原始文件。每次运行创建全新的播放器、凭据和历史目录。探针在三个独立进程周期内依次验证默认快捷键、通过实际设置界面改键、重启后的新旧快捷键。使用 Ctrl + Shift + F1 至 F9 依次测试面板、美颜、原画、撤销、重做、打开统计、本人入口、上锁和遮蔽。未占用的组合才可参与测试。若默认面板或原画组合已被占用，测试 Studio 的加 Shift 备用组合，跳过已被占用的原组合。

发键前核对进程路径、窗口归属、前台和按键状态。按住原画时检查渲染器回执，精修通过已校验的测试窗口产生一笔，再核对撤销和重做后的笔画数。检查临时占用解除后的重新注册、切出统计窗口时释放、管理记录不进入本人验证、重复遮蔽不恢复、加密样本与归档时间。不会在开始菜单注册热键。另用 `tests/packaging/Verify-StartMenuMigration.ps1` 的 `-Previous`、`-Package` 和 `-PlayerDirectory` 在工作区验证 PotPlayer 的旧入口迁移。

#### 隔离实播验证快捷遮蔽

**仅在允许短暂切换前台窗口的交互桌面上执行。** 先退出其他 PotPlayer，执行期间避免操作键盘或切换焦点。只有显式指定本节的遮蔽场景才会用 Windows `SendInput` 发送 Ctrl + Shift + P。`concealCustom` 还会发送 Ctrl + Shift + F9。脚本在发键前核对测试宿主、窗口归属、焦点和相关按键状态，不满足条件就中止。请勿把这组场景加入无人值守测试。

```powershell
$package = 'artifacts/v0.3.4-privacy.11-win11-x64-potplayer-dev-standard-lite'
.\probes\DirectShowProbe\Verify-PrivatePlayback.ps1 -PlayerDirectory out/beauty-player -Package $package -MatchRegisteredPlayer -Scenario conceal,concealEarly,concealPaused,concealDual,approve
```

- `conceal` 在已超过有效时长门槛后遮蔽，核对保留的历史、片段和时间线。
- `concealEarly` 在约 4.5 秒时遮蔽，继续播放至片尾，不能因此新增有效历史。
- `concealPaused` 暂停后遮蔽，再让影片播放，统计应保持暂停。
- `concealDual` 同一安装启动两个播放器，一次按键分别计时。退出后保持遮蔽，重新启动播放器播放另一部完整影片，检查是否产生新样本或改写加密文件。
- `approve` 可放在最后，使用测试凭据恢复并正常播完影片，验证自动公开只展示许可的别名及一次观看。

高负载场景至少需要 4 个可用逻辑处理器。只将本轮测试播放器、统计宿主及两个临时负载进程限制在相同的两个逻辑处理器上。每次负载进程最长运行 6 秒。脚本打印这两个处理器在发键前后测量区间内的占用率。模拟卡顿时只挂起已核对身份的测试窗口界面线程 450 毫秒，并在 `finally` 恢复。不要在此期间强制退出探针。

```powershell
.\probes\DirectShowProbe\Verify-PrivatePlayback.ps1 -PlayerDirectory out/beauty-player -Package $package -MatchRegisteredPlayer -Scenario concealLate,concealBusy,concealCustom,concealFour,concealLoad,concealBusy,concealFour,approve
```

| 场景 | 按键与检查 |
| --- | --- |
| `concealLoad` | 双窗口高负载，界面正常响应 |
| `concealBusy`、`concealFour` | 分别启动两个和四个播放器，叠加高负载与界面卡顿 |
| `concealCustom` | 保存自定义遮蔽组合，重启后先按旧键确认两路仍在记录，再在高负载和界面卡顿时按新键 |
| `concealLate` | 片长约 15 秒，在约 14.6 秒处按键，检查片尾是否产生额外记录或自动公开 |

退出播放器后先核对访客结果，再用本轮凭据只读核对加密待归档文件中的所有采集时间。`latest-minus-key` 是最晚采集时间相对按键的毫秒差，正数判为失败。检查不会移动归档位置，随后仍按正常流程解锁，逐条核对最终历史与授权。

探针只给测试副本启用采集诊断。用同一台电脑的性能计数器计算 `key-to-stop`，从调用 `SendInput` 前到桥接拒绝采集、滤镜关闭并完成挂起。计时不含实体键盘硬件和显示器刷新。`last-accepted-minus-key` 是桥接最近一次接受样本与发键的时间差。正数表示消息传递期间内存中仍可能接收样本，是否写入历史需另查。探针比对停记后的密文摘要，解锁核对会话结束时间、片段、时间线和公开授权。停记时允许封存最后一条已确认的旧样本。

### 原始采集探针

本机使用 MSVC 19.51 / CMake Visual Studio 18 2026 / Windows SDK / Python 3.12。Python 依赖：`imageio-ffmpeg`（本次 0.8.1）、`psutil`（7.2.2）、Pillow；UI 配置辅助脚本另需 pywinauto / pywin32。工具路径沿用本仓库已有本机探针约定。

```powershell
python probes/DirectShowProbe/fetch_baseclasses.py
cmake -S probes/DirectShowProbe -B out/directshow-probe -G "Visual Studio 18 2026" -A x64
cmake --build out/directshow-probe --config Release

python probes/DirectShowProbe/run_graph_probe.py --format avi
python probes/DirectShowProbe/run_graph_probe.py --format mp4 --baseline --error-reopen
python probes/DirectShowProbe/run_graph_probe.py --format mp4 --preload --held-preload resume
python probes/DirectShowProbe/run_graph_probe.py --format mp4 --preload --held-preload cancel
python probes/DirectShowProbe/run_graph_probe.py --format mkv --error-reopen

# 先构建 Debug bridge 和真实 WPF host。详细采集写入独立 SQLite；
# 覆盖暂停停留、重复片段、排队排除、2倍速、同名切换及自然下一集。
python probes/DirectShowProbe/run_graph_probe.py --format mp4 --ingest --detailed-flow --preload --held-preload resume --presentation

# 可选：另一个已准备好的隔离版本，仍须在 out 内。
$env:POTTRACE_TEST_PLAYER = (Resolve-Path out/player-current/PotPlayerMini64.exe).Path
python probes/DirectShowProbe/run_graph_probe.py --format mkv --preload --error-reopen
```

运行前须准备本仓库既有隔离播放器副本及诊断桥接。程序不会从正式安装目录自动复制或安装插件。每次运行输出 `out/graph-probe-<id>`，内含原始图事件、脚本事件、外部状态查询、测试配置及结果。带颜色验证的用例仅截图所属播放器客户区。

```powershell
python probes/DirectShowProbe/summarize_probe.py out/graph-probe-<id>
```

## 如何读证据

- `upstreamSource/upstreamResult`：从本滤镜实际输入连接的对端获取 `IFileSourceFilter`。只有已连接、调用成功且非空的路径可作为这条输入流的来源。若对端不提供该接口，就保留未知，不猜测。
- `sources/uncertain/enumEnd`：遍历整个图所得的诊断结果。实测 PotPlayer 的枚举在末尾返回 `E_FAIL`，必须保持 `uncertain=true`，不能拿遍历到的唯一文件冒充完整来源列表。
- `videoWindows/windowCapabilities`：渲染器的窗口及标准接口支持情况。原版副本 EVR 可返回归属；新版副本内置 Direct3D11 渲染器返回 `E_NOINTERFACE`。不能用进程 ID 或窗口标题补猜当前图。
- `at`：滤镜边界入口处的 `GetTickCount64`；`inspectionStartedMs/inspectionEndedMs` 包围实际同步查询。它不是播放器公开确认的“影片载入时刻”，也不能把区间内取得的来源回填到更早时间。
- `FirstSample/NewSegment`：只记录流时间，不访问图、不读写样本数据、不落盘。首样本可能属于预滚，不等于实际播放开始。
- `lost`、进程退出码、强杀标志、已使用实例缺失 Destroy 都参与基础验收。日志有界，尾部在析构中限时排空，禁止在 DllMain 等待。
- `basic_probe_passed` 只表示本次指定动作和来源检查通过；`deployment_eligible` 始终为 false。之前运行的原始证据可能早于这两个字段，不能仅看播放器退出码判断整个用例通过。
- 红/蓝画面与已打开文件句柄是测试的独立旁证。文件句柄只证明提前打开，不能证明下一集已经解码就绪；Windows 句柄枚举缺失也不能证明未打开。截图不是产品的身份来源。

暂停用例会等待超过 11 秒。原生 Pause→Run 边界包含截图和采样耗时，因此实际暂停可能长于 11 秒；不能把固定 sleep 时长当作统计真值。外部位置查询有缓存，刚暂停后仍可能更新一次；检查稳定后的区间，不能把缓存更新算成暂停时播放。

## Additional online checks (experimental)

`run_graph_probe.py --format mp4 --ingest --startup-only --suspend-probe` suspends only its owned isolated player for eight seconds and checks that unknown time does not qualify a short opening. It does not suspend Windows.

`run_graph_probe.py --format mp4 --ingest --startup-only --rate-transition-probe` exercises live 1x/2x/1x transitions. This currently **fails** the detailed rate-boundary assertion; it must not be presented as a deployment pass.

`review_recorded_history.py out/graph-probe-<id>` opens a SQLite backup of a completed detailed online fixture in the real WPF UI and validates same-name summaries, chronological repeated segments, source-specific heat and source selection. It does not edit the original evidence database.
## 注册表配置迁移评估

在日用账户离线运行下列命令。它只读取当前用户的 PotPlayer 注册表项，向用户临时目录写入一次试验 INI 并在结束时移除。返回非零表示有差异或原生映射待验证的字段。传入现有 INI 路径还可比较已有副本。输出只包含计数，测试描述只包含源账户 SID、播放器文件摘要和渲染器编号。

```powershell
$playerDir = Split-Path (Read-Host '请输入 PotPlayerMini64.exe 的完整路径')
python probes/DirectShowProbe/registry_profile.py $playerDir --trial --fixture-description out/registry-fixture.json
```

在**独立 Windows 测试账户的桌面**运行同版本安装实播。为避免复用日用设置，脚本在源账户执行时会提前退出。提供已明示勾选测试扩展的便携夹具和实际发行包。探针只为临时副本调整解压后安装器的版本检查，输出 `out/installed-collector-*/acceptance.json`。测试描述只重现渲染器选择，完整偏好迁移还需单独验证。

```powershell
python probes/DirectShowProbe/verify_installed_package.py --package artifacts/PotTrace-0.1.0-preview.4-win-x64.zip --fixture .worktrees/implementation/out/player-current --registry-fixture out/registry-fixture.json
```

### 日用注册表配置下的预加载实播核对

`verify_confirmed_playback.py` 用已安装的正式滤镜和详细统计数据库核对真实播放。它在两个目录生成同名的红、蓝影片。第一轮在 A 暂停期间确认 B 文件已打开，随后直接关闭播放器。第二轮从 A 自然切到 B，将 B 的开头播放两次。报告把屏幕颜色、文件句柄、播放器位置、单调时钟和 SQLite 片段分开保存。加上 `--equal-duration` 可以让两集连时长也相同。

```powershell
$playerDir = Split-Path (Read-Host '请输入 PotPlayerMini64.exe 的完整路径')
python probes/DirectShowProbe/verify_confirmed_playback.py --player (Join-Path $playerDir 'PotPlayerMini64.exe') --equal-duration
```

执行前退出播放器并启用详细统计。该命令会在当前 Windows 账户临时开启连续播放，结束时恢复原值并核对渲染器。生成的验收会话留在日用数据库中，文件名以 `confirmed-preload-` 开头。每轮结果单独写入 `out/confirmed-preload-*/result.json`。
