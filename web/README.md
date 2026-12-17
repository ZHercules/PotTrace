# PotTrace 网页美颜

[美颜脚本](dist/pottrace.user.js) 在浏览器本机为普通点播视频中的一张脸做局部磨皮和肤色提亮。原站负责解码、声音、字幕、弹幕和播放控制。无需安装 PotPlayer 或 PotTrace Studio。当前为试用版，兼容范围见[实测记录](COMPATIBILITY.md)。

**当前实测**　B 站普通点播可以启用单脸美颜。YouTube 普通视频的读帧与全屏测试通过，但该站在本次测试中禁止创建检测 Worker，美颜不可用，视频保持原画。

## 安装和使用

1. 在 Windows Chrome 安装 [Tampermonkey](https://www.tampermonkey.net/)。在扩展详情中允许该扩展运行用户脚本。
2. 打开 [pottrace.user.js](dist/pottrace.user.js)，复制文件全文。在 Tampermonkey 中新建脚本，替换编辑器里的模板，保存并等待依赖下载完成。已托管的原始 `.user.js` 链接也可以直接触发安装。
3. 打开或刷新 B 站普通 BV / av 视频页。开始播放，从 Tampermonkey 扩展菜单选择 **PotTrace · 开启 / 关闭网页美颜**。
4. 通过「磨皮」和「肤色提亮」调节强度，暂停时也能调节。长按「按住看原画」可临时对比，两个滑块归零时直接显示原画。点击「关闭」或再次选择菜单命令结束本次处理。

页面加载后不会自动开启。站内换片会重新定位主视频，离开匹配路径会关闭面板。从首页站内跳转后若看不到菜单，在视频页刷新一次。原生 video 全屏、画中画、没有清晰人脸或主视频有歧义时保持原画。请使用播放器提供的容器全屏。首版不支持直播、受保护视频、嵌入页、Shorts、瘦脸或美体。

**排查问题**　若面板提示「当前视频无法处理」，关闭后可重试。请勿关闭浏览器安全保护。可单独安装 [P0 读帧验证脚本](dist/pottrace-p0.user.js)，从扩展菜单打开「读帧验证」。中央应出现一块青绿色区域，勾选「仅复制原帧」可检查方向和对齐。P0 不依赖模型。诊断结束后先关闭它，再开美颜，避免两个覆盖层重叠。

## 资源和隐私

- 两个脚本的 `@match` 由[站点注册表](src/sites/registry.js)生成，运行时再检查域名、路径和视频 ID。脚本不修改媒体地址、代理请求或读取整个标签页。跨域读帧被拒绝、WebGL2 丢失或 Worker 被内容安全策略拒绝时回到原画。
- 美颜版使用 Tampermonkey [资源声明](https://www.tampermonkey.net/documentation.php?locale=en&q=externals)，安装时从 jsDelivr 和 Google 下载约 19 MB 的脚本、WASM 和模型。固定版本和 SHA-256 见 [resources.mjs](resources.mjs)。每次创建 Worker 前再次核验内容。模型与第三方库均不随仓库分发。
- [MediaPipe Tasks Vision 1.4.0](https://www.npmjs.com/package/@mediapipe/tasks-vision/v/1.4.0) 和 [Face Landmarker float16/1 模型](https://github.com/google-ai-edge/mediapipe-samples/issues/407) 采用 Apache-2.0。请阅读 [MediaPipe 隐私说明](https://goo.gle/mediapipe-privacy) 和安装依赖中的 LICENSE、NOTICE。处理在本机进行，MediaPipe 可能向 Google 发送性能和使用指标。
- 脚本不上传或保存帧、关键点、观看记录或滑块值。按当前面板会话持有设置。仅在检测线程空闲时传递长边至多 448 像素的缩小帧，播放时每秒最多提交 12 次。跳转后丢弃旧段结果，媒体时间差超过 180 毫秒的结果不再使用。关闭会撤销帧回调、释放图形资源、终止 Worker 并移除面板。

## 构建与测试

在 `web/` 下运行，测试使用 Node.js 24、npm 和本机安装的 Chrome。运行时不依赖 Node.js。

```powershell
npm ci
npm run build
npm test
npm run test:chrome
```

`test:chrome` 在模拟站点页面中运行构建好的脚本，调用真实的 WebGL2 和模型。优先使用仓库 `.tools/beauty-runtime/` 下已有的模型及测试图片，缺少时从固定来源获取并核对哈希。测试中的人像来自 [scikit-image astronaut](https://scikit-image.org/docs/stable/api/skimage.data.html#skimage.data.astronaut)。测试不读取个人浏览器配置。

以下命令需要网络，会在独立的未登录 Chrome 配置中打开公开样片。B 站测试默认仅验证 P0，设置环境变量后继续验证单脸美颜。站点测试通过脚本模拟菜单和本地资源接口。

```powershell
$env:BEAUTY = "1"
npm run test:bilibili
npm run test:youtube
```

YouTube 测试区分美颜生效和站点策略拒绝 Worker 两种结果。遇到明确的策略拒绝时，测试检查覆盖层已撤销且原画继续播放。若要把美颜生效设为必须通过的条件，运行前设置 `$env:REQUIRE_BEAUTY = "1"`。

性能测试接受本地 1280×720、30 fps、至少 64 秒且持续有人脸的 SDR MP4。在 `web/` 下执行 `npm run benchmark -- "D:\samples\portrait-720p.mp4"`。样片仅由测试路由送入当前浏览器。结果包括关闭和开启时的掉帧、缓存资源首次加载时间、调节后两次绘制回调耗时。需另行人工检查口型同步。

## 扩展站点

在 [adapters](src/adapters/) 实现 `accepts`、`resolve`、`watch` 和 `capabilities`，将明确的站点来源和播放路径前缀加入注册表。适配器返回唯一主视频、挂载点、全屏根和换片标识。有歧义时返回空值。添加允许与拒绝路径测试、播放器夹具和真实站点验证，再重新构建两份脚本。
