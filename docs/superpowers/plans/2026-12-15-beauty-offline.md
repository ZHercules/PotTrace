# Playback beauty offline development and renderer probe — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [x]`) syntax for tracking.

**Goal:** 在独立账户就绪前完成第一阶段的离线处理与可复用实播验证工具。

**Architecture:** 使用自有 D3D11 设备处理合成 SDR 纹理，在真实播放器之外校验参数、归零和一帧上限。使用独立的测试视频和低风险亮度探针验证 PotPlayer 自身的着色器重载能否刷新同一帧。探针与日用安装完全分开。

**Tech Stack:** C++20, D3D11, HLSL, CMake, Python 3, Pillow, FFmpeg, Windows x64.

**Spec:** [播放美颜设计](../specs/2026-12-15-playback-beauty-design.md)

## Global Constraints

- 保持注册表、内置 D3D11 和原硬解。实播仅在独立 Windows 11 账户或虚拟机中对 1.7.23172.0 副本执行。
- 最多一帧原画，不落盘、不上传。生成的合成测试片不含用户素材。
- 暂停不播放、不步进、不寻址、不重开、不使用覆盖层。离线结果不证明播放器同帧呈现。
- 按用户更新后的范围先做离线开发。完整面板、正式滤镜接入、安装回退和发布仍取决于实播结论。

## Review Focus

- 旧图的参数可能覆盖当前图，旧命令必须丢弃。
- 暂停反复拖动会放大误差，必须从原始像素重新计算。
- 相似亮度与解码噪声不能冒充参数生效，必须比较测试区和对照区。
- 播放位置缓存可能不变而帧已前进，必须解码画面帧号并同时核对时钟。
- 同账户副本与版本不符的播放器不得进入实播。

---

### Task 1 — Offline processing

**Files:** `native/PotTrace.Beauty/{CMakeLists.txt,Beauty.hlsl,BeautyControls.h,BeautyFrame.h,BeautyFrame.cpp}`, `tests/native/BeautyTests.cpp`, `tests/native/BeautyControlTests.cpp`, `scripts/test-beauty.ps1`.

**Interfaces:** `BeautyFrame::bind(Target)`, `present(Target, uint64_t, ID3D11Texture2D*, Signal)`, `apply(Command)`, `reset()`. 仅处理已确认的当前呈现帧。输入与输出均为单平面 SDR RGBA8。

- [x] 用 CTest 建立失败测试。Natural = (20,8,0), Clear = (12,18,3), Soft = (35,10,5)。断言零强度逐字节还原、肤色轻微平滑、强边缘和非肤色保护、冷暖方向正确。
- [x] 实现有界的 GPU 单帧处理，覆盖同帧 100 次调整、过期命令、换片、跳转、格式不支持和停用释放。验证独立纹理及硬件或 WARP 执行。
- [x] 运行 `ctest --test-dir out/beauty -C Release --output-on-failure`，每项通过后再记录结果。

### Task 2 — Independent visual measurements

**Files:** `probes/BeautyProbe/pattern.py`, `tests/probes/test_beauty_pattern.py`.

**Interfaces:** `pattern.frame(index)`, `pattern.read(image)`, `pattern.make_video(path, fps, seconds)`。仅输出帧号和相对亮度。

- [x] 先以帧号校验失败、遮挡、缩放与对照区异常为反例，再实现带校验位的标尺、帧号、参考区和受控亮度区。
- [x] 用实际 H.264 1080p 编码并回读边界帧，运行 `python -m unittest discover -s tests/probes -p test_beauty_pattern.py`。

### Task 3 — Isolated live probe

**Files:** `probes/BeautyProbe/{probe.py,run.py,README.md}`, `tests/probes/test_beauty_probe.py`.

**Interfaces:** `check_target(...)` 验证 SID、哈希及渲染器，`measure(...)` 消费窗口状态、时间、帧号与灰阶差，产生逐次响应证据。播放器端实验只使用自制局部亮度变化。

- [x] 测试同账户、指纹不符、状态或帧号变化、停滞、超时、未恢复原画和调节无效时的拒绝路径。
- [x] 只在测试副本内创建一次性探针。显式选择测试着色器后，以播放器的重载命令测试连续变化。保持真实画面可见，只记录数值。播放与暂停分别验证至少 100 次变化，明确测试层级及未验证项目。
- [x] 运行 `python -m unittest discover -s tests/probes`、`scripts/test.ps1`，检查实播前置条件。没有独立环境时停止于离线结果。
- [ ] 在独立环境实际核对同帧、硬解、音频和统计，全部通过后才进入产品接入。此项不得以自动化离线结果替代。

## 2026-12-15 离线记录

- CTest 通过 2 项，分别覆盖渲染和参数控制。另在硬件 D3D11 上复验像素及生命周期。1080p 合成肤色的显存复制与着色处理取得 120 个样本，首轮中位数 0.119 毫秒，P95 为 0.121 毫秒。此结果不包含播放器和界面。
- Python 探针共 27 项通过，含 9 项新增测试。30 和 60 fps 实际 H.264 编解码及四档 ps_3_0 编译通过。现有 124 项托管、9 项原生、15 项安装回归通过。
- 当前账户运行预检，被来源账户一致性检查按预期拦截，未启动 PotPlayer。独立账户实播、正式滤镜和主面板接入尚未完成，禁止据此部署。
- [复验命令与证据说明](../../../probes/BeautyProbe/README.md)
