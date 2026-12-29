# 播放美颜离线验证

离线测试使用合成 SDR 纹理检查单帧处理，再用带帧号的测试片检查亮度探针。测试不需要打开日用播放器或读取用户影片。离线结果只覆盖处理库和探针，播放器能否在暂停时刷新同一帧需要单独实测。

[设计与准入条件](playback-beauty-design.md) · [实播环境与复验步骤](../probes/BeautyProbe/README.md)

## 运行测试

在 Windows x64 的仓库根目录运行。图形测试需要项目使用的 C++、CMake、Windows SDK 和 .NET 构建工具。测试片的生成和回读使用 Python 3、Pillow 和 FFmpeg。

```powershell
.\scripts\test-beauty.ps1
python -m unittest discover -s tests/probes -p test_beauty_pattern.py
python -m unittest discover -s tests/probes -p test_beauty_probe.py
```

如需在硬件 D3D11 设备复验，可运行 `.\scripts\test-beauty.ps1 -Hardware`。构建完成后，单独运行原生回归可用 `ctest --test-dir out/beauty -C Release --output-on-failure`。

## 检查单帧处理

- [渲染测试](../tests/native/BeautyTests.cpp)使用单平面 SDR RGBA8 输入。强度归零时应逐字节还原，平滑应保护强边缘与非肤色区域，冷暖变化方向应正确。
- [面板测试](../tests/PotTrace.BeautyPreview.Tests/PreviewTests.cs)检查预设、连续调节和原画对比。初始预设为 Natural (20, 8, 0)、Clear (12, 18, 3) 和 Soft (35, 10, 5)。
- [单帧处理器](../native/PotTrace.Beauty/BeautyFrame.cpp)在同一帧连续调节 100 次时应始终从原始像素重新计算。该测试最多保留一帧原画。切换影片、跳转、格式不支持和停用时应丢弃过期命令并释放资源。

## 检查探针能否识别误判

[测试片](../probes/BeautyProbe/pattern.py)包含带校验位的帧号、参考区和受控亮度区。对 1080p H.264 编码后回读边界帧，检查缩放、遮挡、帧号校验失败和参考区异常。同步比较两区的灰阶差，避免把解码噪声当作效果。

[实播探针](../probes/BeautyProbe/probe.py)需要同时核对窗口状态、时钟和画面帧号。状态异常、调节无效、停滞、超时或未恢复原画均应报告失败。暂停期间禁止播放、步进、跳转、重开影片或用覆盖层替代播放器输出。

首轮实播方案限定在独立 Windows 11 账户或虚拟机内，使用 1.7.23172.0 测试副本、原硬解和内置 D3D11 渲染器。账户、版本、文件指纹或渲染器不符合预检条件时停止。播放与暂停分别验证至少 100 次调节，只记录数值，并另行核对硬解、音频与统计。

## 2026-12-15 首轮离线结果

当时 2 项 CTest 和 27 项 Python 探针测试通过。30 和 60 fps 测试片完成 H.264 编解码，四档着色器完成编译。硬件 D3D11 对 1080p 合成肤色采样 120 次，显存复制与着色耗时中位数为 0.119 毫秒，P95 为 0.121 毫秒，不含播放器与界面开销。

当次实播预检因测试账户与来源账户相同而停止，未启动 PotPlayer。后续测试的版本和范围见[美颜验证记录](../probes/BeautyProbe/README.md)。
