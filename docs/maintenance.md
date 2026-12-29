# PotTrace v0.4.2 更新与维护

**v0.3.3、v0.3.4、v0.4.0 和 v0.4.1 均可直接更新到 v0.4.2。** 早于 v0.3.3 的版本请先按[已发布的 v0.3.4 说明](https://github.com/ZHercules/PotTrace/releases/tag/v0.3.4)更新。Windows 10 兼容版仅支持 PotPlayer Studio Full 对应构建。首次安装请用完整包。升级保留现有历史和设置，隐私保护由本人选择开启。

## 如何选包

| 本次目标 | 选择 | 保留范围 |
| --- | --- | --- |
| 首次安装、修复缺失的核心、主动更换运行时规格 | 对应播放器的 Lite 或 Full 完整安装器 | Lite 管理窗口可以选择相同版本的 Full 安装包，重新检测并继续原选择 |
| 从较早版本直达新版本 | 目标版本的 Update | 同播放器、系统构建、架构、通道、产品及 Lite / Full 规格，保留当前组件 |
| 同版本 Standard 增加 Studio | 当前版本的 Upgrade | Lite 仍为 Lite，Full 仍为 Full。默认增加基础美颜，AI 组件另选 |
| 更新版本并增加 Studio | 先 Update，再用目标版本的 Upgrade | 两步分别预览。第二步失败时保留已更新的 Standard |

直达更新取决于目标索引的来源下限、安装登记和历史库兼容性。预发布后缀参与版本比较。无法确认的旧版程序、重复更新、降级和跨播放器操作会被拒绝。Full 缺失或变化的运行时由对应资源组补齐，不借用 Lite 程序。

## 选择目标与应用

从 v0.3.3 更新时，可直接从[发布页](https://github.com/ZHercules/PotTrace/releases/tag/v0.4.2)下载匹配的 Update ZIP 和同名校验文件。核对摘要后解压，从第 2 步开始。PotPlayer 旧版登记缺少系统构建信息时，安装器会核对原程序文件的摘要。无法确认文件归属时保留原文件，升级成功后只启用新版。

1. 在统计窗口打开「检查更新」。选择「在线检查」时访问项目的 GitHub Releases，确认下载后才获取维护包。选择「导入离线更新包」时，选择可信来源的 ZIP，确保同目录下有同名 `.zip.sha256` 文件。离线导入不查询网络。校验文件只用于核对内容完整性，来源需另外确认。
2. 成功后打开一个独立目录。先退出目标播放器、托盘及面板。运行 `Update.cmd` 或 `Upgrade.cmd`，选取已安装的播放器。mpv 应选择含 `app` 和 `Data` 的便携副本。两个包都提供中英文卸载入口。
3. 核对起止版本、产品、组件差异及额外资源。离线使用时将预览列出的资源 ZIP 放在解压目录的上一级，或用命令行指定 `-AssetDirectory`。看到额外下载量时可以取消，备齐文件后重新预览。交互入口确认缺件下载后才会联网。命令行默认不下载。
4. 切换前先校验文件并在副本上检查历史兼容性。切换失败会尝试恢复原安装。**升级成功后无法切回旧程序。** 同版组件调整、撤销修复、配置还原和恢复数据备份仍可使用。卸载默认保留记录和设置。只有数据归属和保护状态可确认，且用户展开高级选项再次确认，才会清理列出的本次安装文件。个人文档、子目录和无法核验归属的备份保留。

### 命令行

在已校验的维护包解压目录中用 Windows PowerShell 执行。下面的路径为示例。

```powershell
$player = 'D:\Players\Example'
.\MaintenanceEntry.ps1 -PlayerDirectory $player -Preview
.\MaintenanceEntry.ps1 -PlayerDirectory $player -Apply -AssetDirectory 'D:\OfflineResources'
.\MaintenanceEntry.ps1 -PlayerDirectory $player -Uninstall -Preview
```

`-Preview` 只输出计划。`-Apply` 执行当前操作。卸载时将对应命令中的 `-Preview` 改为 `-Apply`。仅当允许从项目发布页下载缺少的资源时加 `-Download`。升级才可用 `-Components` 选择新增组件，例如 `-Components Face,Body`。选用 AI 时须了解并接受 MediaPipe 可能向 Google 发送性能和使用指标，非交互升级另加 `-AcceptMetrics`。

完整安装器的只读预览分别为 `.\QuickSetup.ps1 -Action Install -PotPlayerPath $player -Preview` 和 `.\Manage.ps1 -Action Apply -MpvDirectory $player -Preview`。原诊断入口仍可导出本地报告。播放器与运行时检测失败时优先处理阻断项。渲染器待配置时可先安装，使用图像功能前按指引调整。

## 生成与验收

先构建并检查完整 ZIP 及其对应的 SHA-256 文件。将同版本、同播放器、同架构、同系统构建、同通道的最终安装包一次交给[构建脚本](../scripts/build-maintenance.py)。不同播放器分开调用，可以共用一个新输出目录。下面以常规 PotPlayer 包为例。Win10 兼容包单独生成维护包，最低来源版本指定为 `0.3.3`。

```powershell
$packages = (Get-ChildItem -Path 'artifacts\v0.4.2-win11-x64-potplayer-dev-*.zip' |
    Where-Object Name -Match '-(standard|studio)-(lite|full)\.zip$').FullName
python scripts/build-maintenance.py --minimum 0.3.3 --output out\maintenance-example @packages
```

来源下限由每次发布的验证结果决定。相同规格的 Standard 与 Studio 同时存在时生成 Upgrade。生成 Studio Lite 维护包需要对应 Studio Full 中的离线资源。产物包含索引、维护包、依赖资源 ZIP 与各自的校验文件。索引最后写入。构建器检查来源和清单，同名文件按内容区分。相同的依赖归组复用，某个依赖不匹配时可能需要整个资源组。脚本不发布附件。

| 旧版本验证记录 | 结果 |
| --- | --- |
| 两端 Standard Lite 与 Full，v0.3.2 → v0.3.3 | 实际安装、Update、回退、再次 Update、同版 Upgrade 至基础美颜、回退通过 |
| 两端 Standard Lite，v0.3.2 → 本地 v0.3.4 预发布测试构建 | 跳过 v0.3.3，损坏库拒绝切换，旧库迁移预演、回退、默认卸载通过 |
| 基于 v0.3.3 产物的维护包样本 | PotPlayer 的 Update 约 1.26 MiB、Upgrade 约 0.66 MiB。mpv 分别约 1.03 MiB、0.59 MiB。未计额外依赖 |
| 历史和设置 | [数据库测试](../tests/PotTrace.Storage.Tests/MigrationTests.cs)核对旧记录。新宿主在切换前验证已有数据库，对 v1 在副本中预演。实际升级沿用存储层首次启动前的备份与迁移流程 |
| 界面与安全边界 | [确认窗测试](../tests/packaging/Verify-SetupReview.ps1)覆盖取消与重试、保留、清理二次确认。[维护测试](../tests/packaging/Verify-Maintenance.ps1)使用临时播放器和临时数据 |
| PotPlayer 版本检测 | Standard Lite 在隔离目录用 1.7.22859.0 和 1.7.23172.0 原版文件，以及模拟 1.6、1.8、2.0 的核心 DLL，验证安装、自检、卸载及 INI 原样恢复。模拟版本仅验证安装流程，未启动播放器 |
| mpv 版本检测 | Standard Lite 在 0.42.0 副本验证 C 插件通信、修复和撤销。[版本测试](../tests/packaging/Verify-PlayerVersions.ps1)用模拟元数据和应答结果覆盖开发后缀、四段版本、未知版本、通信失败及错误架构。其他 mpv 构建仍待实测 |

v0.4.0 本地升级、实播和 Studio 面部切换的结果见[验收记录](v0.4.0-upgrade-validation.md)。

## 仍需验收

- Win10 兼容版在旧系统上的实播、更多播放器版本和长期稳定性尚需验证。本地模拟发布源覆盖索引、摘要、ZIP 和版本匹配。
- 遇到已有第三方注册表滤镜列表时只识别并报告。隔离实播确认顺序和卸载可逆性后再开放追加。已有可验证 INI 列表按原逻辑处理。
- 普通错误会走撤销路径。维护中断标记记录操作、目标摘要、阶段和临时目录标识。检测到未完成写入会拦截后续操作。请保留 `.pottrace-*-pending.json` 与临时恢复文件，核对现场。尚未验证断电后的自动恢复。不要删除标记后强行重装。
- 若中断发生在提交后的清理阶段，请先核对新版登记，保留原始数据，用同版修复或更新版本处理。v0.4.2 无法控制另行运行的旧安装器或手动替换的文件。
