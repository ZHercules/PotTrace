# PotTrace 网页美颜与美体

[0.3.3 脚本](dist/pottrace.user.js) 在浏览器本机处理普通点播画面。原站负责解码、声音、字幕、弹幕和播放控制。无需安装 PotPlayer 或 PotTrace Studio。兼容范围见[实测记录](COMPATIBILITY.md)。

**升级提示**　从 0.2.0 更新后保留已添加的站点。请刷新已经打开的视频页。首次安装的站点列表为空，B 站和 YouTube 也需要先添加。YouTube 的站点策略会阻止检测线程，Edge 实测可取消「精准面部」使用基础美颜。

## 安装和使用

1. 在 Windows 上安装 [Edge 版 Tampermonkey](https://microsoftedge.microsoft.com/addons/detail/iikmkjmpaadaobahmlepeloendndfphd) 或 [Chrome 版 Tampermonkey](https://www.tampermonkey.net/)。在扩展详情中允许该扩展运行用户脚本。Edge 中可从 `edge://extensions/` 打开 Tampermonkey 的「详细信息」，开启「允许用户脚本」。
2. 打开 [pottrace.user.js](dist/pottrace.user.js)，复制文件全文。在 Tampermonkey 中新建脚本，替换编辑器里的模板，保存并等待依赖下载完成。已托管的原始 `.user.js` 链接也可以直接触发安装。
3. 打开或刷新 HTTPS 视频页，从 Tampermonkey 扩展菜单选择 **PotTrace · 添加当前站点**。重新打开菜单，选择 **PotTrace · 开启 / 关闭网页美颜**。之后在本站只需执行开启命令。
4. 播放或暂停时均可调整。长按「按住看原画」临时对比，松开恢复。点击「关闭」或再次选择开启命令结束本次处理，保留站点。
5. 在这个站点打开 Tampermonkey 菜单，选择 **PotTrace · 删除当前站点**。当前页立即结束处理，其他已开启的同站标签页收到变更后也会关闭。可随时重新添加。

## 效果和定位

| 页签 | 操作 |
| --- | --- |
| 美颜 | 默认精准面部，磨皮 65%、肤色提亮 38%，可调冷暖、瘦脸、大眼、小脸。「加强」将磨皮调至 90%、提亮调至 60%，略微偏暖。自然、清透、柔和沿用播放器的前三项参数。预设均保留脸型设置。取消「精准面部」进入基础模式，仅按肤色做前三项处理，可能影响肤色相近的背景。 |
| 美体 | 小头、瘦身、瘦腿、长腿、身体磨皮、身体美白，初始均为零。需要处理身体时在本机运行姿态和人体分割模型。美颜与美体各自归零。 |
| 精修 | 可显示网格，调节颜色、透明度和线宽。勾选「在画面上精修」后，暂停并在脸上拖动推移塑形或校正定位，点按局部放大、收缩、保护或恢复肤质。支持撤销、重做、清空，最多保留 24 步。需要跨镜头保留笔画时，请在编辑前开启人物同步。 |

优先使用单人视频。远景人脸支持局部搜索。人体定位独立于人脸，交叉腿、缺少关节或出画时跳过受影响的调节。小头优先用人脸，远景可借助鼻、耳和肩部。轮廓形变可能牵动附近背景，分割模型也可能将肤色衣服当成皮肤。

### 面部网格和人物同步

1. 打开「精准面部」后勾选「显示面部网格」。浅蓝三角网格跟随脸型与手动塑形，精修时金色圆点和圆环指示最近的关键点和作用范围。只有开启「在画面上精修」时才会接管鼠标。
2. 如需跨镜头保留精修，**先勾选「同一人物精修同步」再开始编辑**。首次加载约 49 MB，面板按已收到的数据量显示进度。脚本分段下载，遇到网络中断时单段最多重试两次。面板在同一视频内分配 A 至 Z，最多同时检测四张脸。画面上方的编号在网格开启时可见。待确认时请暂停在清晰的正脸上。
3. 在「精修」页开启画面交互，第一次点按或拖动绑定一人，目标编号变成金色。精修只跟随该目标。隐藏网格仍保留同步。换人、遮挡、匹配相近或新镜头尚未确认时暂缓精修，同一人返回且连续两次确认后恢复。磨皮、脸型、美体等全局滑块不按人物保存。网页端一次对一张主脸应用面部效果，已确认的精修目标优先。
4. 点击「清空」解除绑定并保留本片编号。关闭同步、切回基础模式、关闭面板、播放器替换或换片会清除编号、绑定和精修。未开启同步时，跳转或跟踪丢失会清空精修。相似面孔、快速运动、极小脸或较大侧脸仍可能误判，发现错配请清空。

### 播放流畅度

从 0.3.2 开始，美颜、美体和背景均取自同一帧，整幅画面一次显示，避免快速运动时两帧叠在一起。脚本不额外缓存视频或延迟声音。跟踪丢失且没有可用效果时会隐藏处理画面，直接显示原视频。快速运动时特征点仍可能有短暂偏移。

0.3.3 的「播放画质」控制整幅美颜画面的处理分辨率。脚本在上传纹理前缩放，原站选择的片源清晰度、解码和声音保持不变。暂停时仍按源分辨率预览。

| 播放画质 | 初始处理尺寸 | 用法 |
| --- | --- | --- |
| 自动（默认） | 长边最多 1920 像素 | 4K 片源优先降低处理负载 |
| 流畅 | 长边最多 1280 像素 | 仍有明显掉帧时选用 |
| 高清 | 按播放区域的实际像素尺寸，长边最多 3840 像素 | 大屏优先保留细节，显卡负载较高 |

三档均不放大低分辨率片源。每约 0.9 秒检查一次掉帧、错过的视频回调和脚本耗时。负载高时降低处理分辨率和检测频率，连续稳定后逐步恢复。面板中的「特效 fps」统计视频帧回调中实际提交的美颜画面数。人脸暂时离开画面时，原视频仍在播放，这个数值可能降低。「掉帧」来自浏览器的视频播放统计，无法涵盖所有肉眼可见的卡顿。参见[兼容性记录](COMPATIBILITY.md)。

支持 B 站普通 BV / av 和 YouTube 普通 watch 页面。其他 HTTPS 站点使用通用适配器，需要顶层页面只有一个可见、可读取的 HTML5 视频。站内换片会重新定位，原生 video 全屏、画中画、多视频歧义时保持原画。请使用播放器容器全屏。直播、受保护视频、iframe 内视频和 Shorts 不在支持范围内。

**排查问题**　若面板提示「当前视频无法处理」，关闭后可重试。请勿关闭浏览器安全保护。可单独安装 [P0 读帧验证脚本](dist/pottrace-p0.user.js)，从扩展菜单打开「读帧验证」。中央应出现一块青绿色区域，勾选「仅复制原帧」可检查方向和对齐。P0 不依赖模型。诊断结束后先关闭它，再开美颜，避免两个覆盖层重叠。

## 资源和隐私

- 便捷版声明 `@match https://*/*` 和 `@noframes`，在 HTTPS 顶层页面注册菜单。站点列表通过篡改猴脚本存储保存，只记录主动添加的来源（协议、主机、端口），不含路径、查询或播放地址。添加不会自动启动。手动开启后才查询播放器、读取画面及加载检测线程。P0 仍只匹配[注册表](src/sites/registry.js)中的指定路径。
- 脚本不修改媒体地址或代理请求。跨域读帧被拒绝、WebGL2 丢失或 Worker 被内容安全策略拒绝时回到原画。美颜版使用 Tampermonkey [资源声明](https://www.tampermonkey.net/documentation.php?locale=en&q=externals)，安装时从 jsDelivr 和 Google 下载约 19 MB 的脚本、WASM 和面部模型。
- 首次需要人体定位时，浏览器从 Google Storage 获取约 5.8 MB 的 Pose Landmarker Lite 模型，优先复用浏览器缓存。请求不携带凭据或页面地址作为 Referer，跨域请求可能包含站点来源。模型不可用时跳过依赖人体定位的效果。所有资源固定版本并校验 SHA-256，见 [resources.mjs](resources.mjs)。模型与第三方库均不随仓库分发。
- 人物同步默认关闭。启用时才从 jsDelivr 和 GitHub 下载 [ONNX Runtime Web 1.17.3](https://github.com/microsoft/onnxruntime/tree/v1.17.3/js/web) 的 SIMD WASM 和 [OpenCV Zoo SFace](https://github.com/opencv/opencv_zoo/tree/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/face_recognition_sface) 模型，运行时脚本随篡改猴资源安装。下载请求遵循上述凭据与来源规则，加载失败可取消同步继续普通精修。人物特征只保存在本片内存，不写入站点列表，不上传，不跨视频检索。
- [MediaPipe Tasks Vision 1.4.0](https://www.npmjs.com/package/@mediapipe/tasks-vision/v/1.4.0) 和 [Face Landmarker float16/1 模型](https://github.com/google-ai-edge/mediapipe-samples/issues/407) 采用 Apache-2.0。请阅读 [MediaPipe 隐私说明](https://goo.gle/mediapipe-privacy) 和安装依赖中的 LICENSE、NOTICE。处理在本机进行，MediaPipe 可能向 Google 发送性能和使用指标。
- 脚本不上传或持久保存画面、关键点、精修、观看记录或滑块值。仅在检测线程空闲时传递长边至多 640 像素的缩小帧。播放时面部、姿态各自每秒最多提交 12 次。跳转后丢弃旧段结果与搜索位置，媒体时间差超过 180 毫秒的关键点不再使用。关闭会撤销帧回调、释放图形资源、终止 Worker 并移除面板。

## 构建与测试

在 `web/` 下运行，测试使用 Node.js 24、npm 和本机安装的 Chrome 或 Edge。运行时不依赖 Node.js。

```powershell
npm ci
npm run build
npm test
npm run test:browser
```

默认使用 Chrome。在 PowerShell 中运行以下命令可切换到 Edge。浏览器测试、站点测试和性能测试都使用同一项设置。设回 `$env:POTTRACE_BROWSER = "chrome"` 即可切回 Chrome。

```powershell
$env:POTTRACE_BROWSER = "msedge"
npm run test:browser
```

`test:browser` 在模拟站点页面中运行构建好的脚本，调用真实的 WebGL2 和模型。优先使用仓库 `.tools/beauty-runtime/` 下已有的模型及测试图片，缺少时从固定来源获取并核对哈希。测试素材为 [scikit-image astronaut](https://scikit-image.org/docs/stable/api/skimage.data.html#skimage.data.astronaut)、[Matplotlib Grace Hopper](https://github.com/matplotlib/matplotlib/blob/v3.9.2/lib/matplotlib/mpl-data/sample_data/grace_hopper.jpg) 和 [MediaPipe pose.jpg](https://storage.googleapis.com/mediapipe-assets/pose.jpg)。测试不读取个人浏览器配置。

以下命令需要网络，会在独立的未登录浏览器配置中打开公开样片。B 站测试默认仅验证 P0，设置环境变量后继续验证单脸美颜。站点测试通过脚本模拟菜单和本地资源接口。

```powershell
$env:BEAUTY = "1"
npm run test:bilibili
npm run test:bilibili:cadence
npm run test:youtube
```

可选设置 `$env:PERSON = "1"` 后运行 `npm run test:bilibili`，在真实站点验证按需下载人物模型、面部网格和人物编号。该测试需要能访问 jsDelivr、GitHub 和 Google Storage，并需要样片中有清晰可辨的正脸。

YouTube 测试区分美颜生效和站点策略拒绝 Worker 两种结果。遇到明确的策略拒绝时，测试检查覆盖层已撤销且原画继续播放。若要把美颜生效设为必须通过的条件，运行前设置 `$env:REQUIRE_BEAUTY = "1"`。

性能测试接受本地 1280×720、30 fps、至少 64 秒且持续有人脸的 SDR MP4。在 `web/` 下执行 `npm run benchmark -- "D:\samples\portrait-720p.mp4"`。样片仅由测试路由送入当前浏览器。结果包括关闭和开启时的掉帧、缓存资源首次加载时间、调节后两次绘制回调耗时。需另行人工检查口型同步。另可用 `npm run test:cadence -- "D:\samples\portrait-4k60.mp4"` 对至少 13 秒的人像视频检查呈现间隔。`npm run test:bilibili:cadence` 访问 B 站公开样片，比较同一段原画与默认美颜。

在 `test:cadence` 的文件名后追加 `--uhd` 可模拟 1920×1080、两倍像素密度的播放器。配合 `--quality=detail` 检查 4K 输出，或用 `--quality=fast` 检查流畅档。`--face-only` 只测美颜。结果包括画布尺寸、上传至 WebGL 的纹理尺寸和面板统计。

## 开发专用站点适配器

在 [adapters](src/adapters/) 实现 `accepts`、`resolve`、`watch` 和 `capabilities`，将明确的站点来源和播放路径前缀加入注册表。适配器返回唯一主视频、挂载点、全屏根和换片标识。有歧义时返回空值。添加允许与拒绝路径测试、播放器夹具和真实站点验证，再重新构建两份脚本。
