# PotTrace 第一阶段美颜验证

[设计与准入条件](../../docs/superpowers/specs/2026-12-15-playback-beauty-design.md) · [离线执行计划](../../docs/superpowers/plans/2026-12-15-beauty-offline.md)

当前分支提供离线 D3D11 处理库和独立的 PotPlayer 主画面验证工具。没有注册滤镜、改动统计采集器或加入发布包。**尚未验证暂停时原渲染器能否重新呈现同一帧。**

## 离线复验

Windows x64、Visual Studio 2026 C++、CMake、Windows SDK、Python 3.12。Python 可直接使用仓库既有 `.tools/python` 下的 Pillow 和 imageio-ffmpeg。仅实播还需要 pywin32 和 psutil。命令均从仓库根目录运行。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\test-beauty.ps1 -Hardware
```

缺少兼容显卡时去掉 `-Hardware` 仅运行 WARP 和离线探针。脚本生成带帧号、校验位、互补条码和灰阶对照区的无声 H.264 视频，每种帧率各一秒。逐帧回读 1080p30 和 1080p60，另编译四档局部增亮的校准着色器。输出仅在 `out/`，全程无需启动播放器。

### 图像与控制

- [BeautyFrame](../../native/PotTrace.Beauty/BeautyFrame.h) 使用专用 D3D11 设备和单渲染线程。调用方提供已确认呈现帧的单平面、无多重采样 RGBA8 全范围 SDR Rec.709 纹理。HDR、未知色彩、跨设备、格式不符及过期请求会被拒绝。未实现解码器表面导入。
- 播放器实例标识应区分进程重启。每次换片、寻址、重建设备或重新启用要分配新代次。帧序号在每个代次内递增，暂停时保持不变。调用方必须从实际呈现端获得该序号。只有解码序号或时间戳时不可接入。
- 同一个目标仅保留一帧原画和一张计算输出纹理。每轮从原画重新计算，归零直接返回原画。返回的只读纹理只在下一次操作前有效。停用、断开或切换目标时先撤销效果，再释放原画和输出。离线测试会主动复用上游纹理，逐字节验证归零和百轮重复调整。
- [BeautyControls](../../native/PotTrace.Beauty/BeautyControls.h) 提供自然、清透、柔和预设，合并连续参数，松手立即提交。按住对比时回原画，松开或失焦需调用 `compare(false)`。默认换片关闭，沿用只对当前实例有效。尚未接入 WPF 面板或跨进程通道。
- [Beauty.hlsl](../../native/PotTrace.Beauty/Beauty.hlsl) 对肤色近似区做保边平滑、中间调提亮和冷暖调节。只在合成图案上做了数值检查，真实人像、肤色覆盖和相近背景误判仍需评估。

硬件计时使用 [D3D11 时间戳查询](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_query)，在 1920×1080 合成肤色纹理上预热 20 帧，再取 120 次显存复制和自然预设计算。剔除无效时间戳，少于 100 个有效值时失败。只测 GPU 工作区间，不含硬解、跨设备同步、UI、显示或播放器掉帧。

## 独立账户实播

实播工具仅尝试验证 PotPlayer 原生像素着色器列表重载能否让主画面中的一小块测试图案按指令更新。该命令是否重新编译当前着色器、是否支持暂停时刷新仍待验证。试验仅修改自有的校准文件。此办法不作为正式美颜的控制通道，也不能证明 DirectShow 能接入。

1. 在来源账户使用已有的只读 [registry_profile.py](../DirectShowProbe/registry_profile.py) 导出描述。文件含来源账户 SID、播放器文件哈希与渲染器编号，保留在本地测试目录，禁止提交。
2. 在独立 Windows 11 测试账户或虚拟机内准备同版本干净副本 `out/beauty-player` 和描述文件 `out/beauty-source.json`。不得复用日用账户。副本需使用注册表、内置 D3D11、原硬解方式，无相邻 INI 和 PotTrace。确保该测试账户的渲染器配置已保存。不要复制个人播放历史、收藏或配置库。
3. 仅在测试账户把 F8 设为“重新加载像素着色器列表”，确认快捷键没有其他绑定。若该版本不支持绑定，停止本实验。关闭其他播放器和统计窗口。
4. 先执行 `check`，再分别执行暂停与播放用例。只有 `paused` 和 `playing` 会启动播放器。实播只向自己启动的窗口发 F8 和退出消息，不发播放、暂停、步进或跳转指令。

```powershell
# 来源账户，输出文件应为新文件
python probes/DirectShowProbe/registry_profile.py "<PotPlayer安装目录>" --fixture-description out/beauty-source.json

# 独立测试账户
$fixture = @('--player','out/beauty-player','--descriptor','out/beauty-source.json')
python probes/BeautyProbe/run.py check @fixture
python probes/BeautyProbe/run.py paused @fixture --fps 30 --hold 10
python probes/BeautyProbe/run.py paused @fixture --fps 60 --hold 60 --fullscreen
python probes/BeautyProbe/run.py playing @fixture --fps 30
python probes/BeautyProbe/run.py playing @fixture --fps 60 --fullscreen
```

在实播弹出的测试播放器里选择唯一的缩放前着色器 `PotTraceCalibration`。用播放信息确认当前确实使用内置 D3D11 和预期硬解。将 45 秒测试片保持在要求的状态，播放用例应留足至少 30 秒。按提示输入 `READY`，在五秒内切回播放器并保持窗口可见。窗口模式需能看到完整标尺，建议视频宽度至少 640 像素。全屏需要传 `--fullscreen`。若使用实际 D3D11 输出时无法可靠读取测试图案，应保留失败结论，不能改用别的渲染器复验后宣称通过。

### 如何判读

每次运行会产生独立的 `out/beauty-probe-*/result.json`。进入采样后另有 `observations.json`，只记录数值，画面观测不写截图。正常退出会移除自有校准文件。若出现 `cleanup_pending`，先检查测试进程，待其退出后核对副本中的校准文件，不能在进程存活时强行覆盖。

- 离线或预检结果中 `signal_passed` 为空。没有实播证据。
- 实播检查 100 次独立变化、连续两秒每秒 20 次输入、每秒至少 10 次可见更新、最后恢复原画。第 95 百分位不超过 100 毫秒，松手归零不超过 150 毫秒。延迟包括测试文件更新、重载和画面读取。采样过慢、遮挡、失焦、帧号校验不符都不能通过。
- 暂停用例要求每次采样的帧号、进度、暂停状态不变。播放用例同时要求帧号和时钟推进。采样只能证明观测点的状态，不能排除采样间隙内的瞬时切换。
- 即使 `signal_passed=true` 也只证明该次局部画面探针，`player_integration_verified` 和 `deployment_eligible` 始终为假。音频、统计回归、真实滑块、硬解与图连接、预加载身份、长时稳定性和回退必须另行验收。原渲染器无法安全刷新暂停同帧时，停止该路线。
