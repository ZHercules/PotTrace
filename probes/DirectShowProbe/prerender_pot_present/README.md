# PotPlayer 解码后成片实验

仅在工作区的独立 PotPlayer 副本中运行。测试脚本用独立 INI 加载私有 DirectShow 过滤器和 ReShade 观察插件，无系统注册。实验未接入日用安装或 Studio 设置。缺少实验队列时，原始图模式仍只观察时间戳和像素序号。

## 运行

需准备已有的 x64 Visual Studio、Windows SDK、ReShade SDK、离线模型和独立播放器源。脚本沿用本仓库 prerender_pot.py 的工具路径与 ReShade 文件校验。

```powershell
cmake -S probes/DirectShowProbe/prerender_pot_present -B out/prerender-pp/pp-stage -A x64 -DPOTTRACE_PP_RENDER=ON "-DRESHADE_SDK=$sdk" "-DFXC=$fxc"
cmake --build out/prerender-pp/pp-stage --config Release
out/prerender-pp/pp-stage/Release/DecodedQueueTests.exe
out/prerender-pp/r70/python.exe probes/DirectShowProbe/prerender_pot_tests.py
python probes/DirectShowProbe/prerender_pot_studio_tests.py
python probes/DirectShowProbe/prerender_pot_studio.py --effect face --fps 60 --toggle
python probes/DirectShowProbe/prerender_pot_studio.py --effect body --fps 60 --seek
python probes/DirectShowProbe/prerender_pot_studio.py --effect body --fps 120
python probes/DirectShowProbe/prerender_pot_studio.py --effect body --fps 120 --geometry-only --stress
python probes/DirectShowProbe/prerender_pot_studio.py --effect body --fps 120 --geometry-only --stress --clean
python probes/DirectShowProbe/prerender_pot_studio.py --effect basic --fps 120
```

## 处理顺序

1. 过滤器只复制连续 NV12 样本，不替换 DirectShow 样本，不请求下一帧，不改变播放时间和结束信号。队列满时原样下送，日志记一次溢出。跳转、停播和新片段使旧段立即失效，正常片尾允许渲染器排空缓存。
2. 独立进程复现 640×360 SDR BT.601 有限范围到 BGRA 的 D3D11 VideoProcessor 转换。基本美颜使用 Preview11 基础着色器。精准人脸、美体调用真实 MediaPipe 模型和 Studio 跟踪、形变及着色器。推理可多路并行，运动历史在解码顺序下统一更新。不得通过单个后台计算结果冒充多帧实际渲染。
3. 在每次 Present 前对当前未处理画面与同命令、同片段的已完成原图逐行全字节比较。只在唯一匹配、方向未倒退且开关仍生效时写入对应成片。字幕、叠加、不同缩放、未完成、歧义、换片或停用均保留播放器画面。成片写入后立即独立回读并逐字节核对。进程无影片路径，合成片序号只供事后审核。
4. 样片为 5 秒有声合成片，使用已有 astronaut、pose 公开图片平移或 testsrc2。测试开关直接改变隔离控制状态，观察关闭前、关闭中与再次开启三个阶段。未测真实 Studio UI 发令延迟。

120 fps 精准面部和美体默认只运行原画观察，输出报告的 fallbackOriginal 为 true。仅通过 --stress 显式启用高负载验证。--geometry-only 用单路后台连续定位，保留独立的多人脸否决和双人姿态检测。每帧使用 PoseInterval::verifyFast 复核当前轮廓和关节，最多再等待 5 毫秒重试一次，复核失败的帧不施加形变。poseVerified 和 poseRejected 记录实际核验结果。此配置只能检验腰和腿的几何效果，不能用于皮肤分割、头部或身份判断。

--clean 生成无标记全身平移对照片，以轻微颗粒避免画面静止时多个相同解码样本之间的歧义。普通压力片仍保留两块高反差动态标记，人物也可能出画。两种样片分开报告。无标记片在 graph-clean 模式只检查连续播放，不切换或跳转。先验收所有解码时间戳与末尾信号，再逐帧核验原始画面与候选成片的整帧字节、序号和时间戳。complete 只表示从首次成功核验起到末帧连续覆盖，独立的像素序号证据仅在 graph 模式提供。

## 如何读报告

输出写入 out/prerender-pp/studio-*。每次运行都有独立播放器副本，约 130 MiB。帧交换区固定 34 MiB，另有每路 D3D11 设备和推理模型。默认精准面部在 30 和 60 fps 使用 2 路，美体分别使用 2 路和 3 路。120 fps 压力测试使用 4 路。可用 --lanes 指定 1 到 4。基础效果和 --geometry-only 默认单路。

每路模型和图形设备并行启动，以空白画面预热，随即丢弃预热用的运动状态。4 路的姿态模型默认每路使用 2 个推理线程，其他配置默认 4 个。可用 --pose-threads 指定 1 到 4 个。extraWaitMs 表示启动播放器前脚本主动等待的时间，以 1,000 毫秒为硬上限，准备好就放行，最迟在 940 毫秒结束主动等待，余下时间留给调度。短缺时优先积累成片，连续 12 次达到 4 张后恢复常规的预分析条件。workerInitMs 是脚本首次观测到工作进程就绪的时间，包含与播放器启动重叠的部分。两项均不等同于真实播放器首帧耗时。

--continuity 使用无损平移样片，按独立色块计算效果变化。twoAhead 统计可用两张后续亮度采样的帧，movingJoint 统计移动时利用两张后续采样实际调整过形变的相邻对，symmetric 统计同时参考下一帧独立形变图且发生了调整的帧。仅在已确认的呈现进度允许时，工作线程会短暂等候后继样本和下一路推理。DirectShow 不向播放器索取未来画面。改动过共享布局后必须一起重新编译 DecodedStudio、DecodedProbe 和 PotTraceMarker。

- decoded.json 和 present.json 沿用原图模式的纳秒时间与独立标记。report.json 的 presentation.complete 要求片尾最后一帧、全序列及跳转前后均完整，原图重绘单列。
- receipts.json 依次记录 Present 和完成的 QPC、片段内 PTS、片段代次、命令代次、样本号、已就绪连续后继帧数、RGB 绝对差之和、状态。0 为关闭或未就绪，1 为不支持的呈现条件，2 为无可用匹配，3 为歧义或状态过期，4 为原图无需改变，5 为修改后回读失败，6 为整帧修改已验证。
- studio.matched 仅统计整帧匹配，applied 仅统计回读确认的实际改图。每次命令或片段变化后，播放器原有约 7 张已解码画面可能尚未进入新队列。eligible 排除这 7 次及不可处理的呈现条件，原始计数和每次收据均保留。missed 为此后缺少成片匹配的次数，unmodified 还包含经算法判断无需修改的帧。switches 只反映改图与原图之间的开关，不代表主观画质、抖动幅度或拖影。
- graphClock 是 DirectShow 参考时钟对比 Present 的代理指标。实际屏幕扫描、扬声器输出、用户素材、全屏、硬解纹理、HDR、受保护表面和非等比呈现均在实验验收范围外。CPU 核数与私有内存仅计独立工作进程，不含播放器、GPU 显存和共享交换区。
