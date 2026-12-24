# Studio 运动稳定与独立预读实施计划

> 分工执行用 superpowers:subagent-driven-development，单人执行用 superpowers:executing-plans。各项按复现、开发、回归顺序进行。

**目标**　在 PotPlayer 与 mpv 上减轻局部跳变与轮廓滞后，验证实际代价。
**架构**　实时处理按区域调节，提前解码只向已通过当帧核对的区域提供运动证据，渲染不等预读。统计与 Studio 分别授权。
**技术栈**　Windows C++20、D3D11、Media Foundation、C#、Python。
**设计**　[第二版](../specs/2026-12-23-studio-motion-stability-design.md)

## 共同约束

在当前分支保留已有修改。使用隔离副本及公开样片，保留日用设置。不新增统计采集、不保存人像与路径。预读默认关闭，约 100 ms，压力时减到 50 ms 或即时模式。以设计第 10 节的对照指标判断可开放范围。

## 重点复核

同名替换不得读取新文件。上锁、遮蔽不改变预读授权。目标换人不转移笔画。迟到结果不得影响下帧。快速移动且平移可信时不全局减弱。

### 1. 固定 A 组与联调工具

- [x] 通过 probes/BeautyProbe/face_live.py 和项目实播工具核实原版 DLL、模型和样片，隔离两款播放器及其配置。
- [x] 在实播工具中比较原画、原版和改动版，测稳定段跳变、移动滞后、可处理帧、CPU、私有内存、GPU 和额外读取。区分未测项目与零事件。

### 2. 当前画面处理与跟踪

- [x] 在 tests/native/FaceRegionsTests.cpp、BodyTests.cpp、FacePreviewTests.cpp 先验证平移、转头、交叉、单次缺口和换人，运行相关原生测试确认旧版缺项。
- [x] 在 native/PotTrace.Beauty 的 Retouch.cpp、FaceRegions.cpp 和 Body.cpp 以当前关键点相对局部尺度的残差驱动独立降幅与恢复，避免二次平滑和轮廓折叠。输入当前观测和毫秒间隔，输出安全形变。
- [x] 在 FaceHost.cpp、FaceAddon.cpp、FaceChannel.h 核对呈现代次，隔离过期结果与暂停重绘。用上述测试核对即时撤回、超时和精修，B 组无需预读即可用。

### 3. 独立来源与权限

- [x] 在 native/PotTrace.Bridge/src/Bridge.cpp 和 native/PotTrace.Mpv/Plugin.cpp 核对接入点。检验同路径替换、只有路径、跳转和权限变化，无法关联实际源句柄时拒绝预读。
- [x] 在 Studio 及隐私设置隔离权限版本，测试默认关闭、本人修改、遮蔽继续、撤销停止、强制原画优先。核实无授权时无额外打开。
- [x] 在 native/PotTrace.Beauty 独立测试解码与匹配。输入可信只读流、时间及小图，输出同帧核对及未来运动可信度。连续 3 次唯一匹配后使用，丢弃跨镜及过期结果。先测 C 组，满足来源与性能要求再启用 D 组。

### 4. 交付验证

- [x] 分别执行 scripts/test-beauty.ps1、scripts/test.ps1 中的托管、原生、模型、校准着色器及打包测试，核实组件配套。
- [x] 双端用同片、同参数独立复测。对比 CPU、GPU、内存、I/O、呈现与可见轮廓，按实测修复再测。将限制和待验证条件写入 docs 下验证记录。保留当前分支，不推送。

## 实施补充

- 根据实播反馈，增加 PotPlayer D3D11 的短延迟呈现，保留播放源句柄限制，不改变音频时钟。关于观察窗口、闪烁、形变抖动、处理时间和已测范围，见[联调记录](../../studio-motion-validation.md)。
- 测试脚本拆成独立步骤，原生组件使用隔离的 Release 构建目录。保留产品现有的模式和模型选择。
- 本清单记录开发及本轮联调工作。设计第 10 节还包含更广的片源、设备、异常和长时验收。真实独立解码在本机超过内存预算。未确认正式开放预读的条件，默认保持关闭。
