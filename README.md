# Scoop CEF

两个可独立引用的 Cone 共用一个离屏浏览器。页面属于浏览器上下文，视图只负责显示页面和转发输入。卸载视图后仍然可以用同一个页面执行脚本、检查 DOM 或再次挂载。

| 入口 | 依赖和用途 |
| --- | --- |
| [scoop.cef](scoop.cef/README.md) | 无窗口浏览器、独立会话、导航、等待元素、输入、执行 JS、截图、CDP。无需 Scoop UI 和 Skia。 |
| [scoop.ui.webview](scoop.ui.webview/README.md) | `browserView(page)` 通过 Scoop UI 与 Skia 显示主帧和弹层，处理缩放、窗口可见性、焦点、鼠标、滚轮、键盘、编辑命令和输入法。 |
| [native](native/cef_bridge.h) | CEF 原生桥和沙箱 Helper。C++ 接收 CEF 回调，Scoop 在主线程获取结果。 |
| [CEF 延迟归还补丁](patches/README.md) | 把共享帧留到 GPU 完成读取后再归还给 Chromium。 |

## 快速运行

当前支持 Apple silicon Mac。需要 Xcode、Python 3.9 或更新版本、CMake、Ninja、Git 和 Scoop 工具链。验证使用 Scoop 0.1.14。应用在 macOS 图形会话中运行，命令行模式不创建用户窗口。示例包在本地签名，仅供开发测试。

只构建和启动 [命令行示例](examples/headless/src/main.scoop)。本地页面可直接用 data URL，结果按 JSON 打印。

```sh
python3 scripts/build.py headless
HEADLESS=.build/cef-headless.app/Contents/MacOS/cef-headless
"$HEADLESS" 'data:text/html,<title>Hello</title>' 'document.title' .build/hello.png
"$HEADLESS" --self-test .build/form.png
```

启动 [窗口示例](examples/browser/src/main.scoop)。不传参数时打开随包提供的互动明信片，也可以传入绝对 URL。

```sh
python3 scripts/build.py browser
open .build/cef-browser.app
open -n .build/cef-browser.app --args --cpu
```

默认优先选择本地构建的 `.build/cef-deferred_minimal`。未找到时自动下载并校验 [CEF 158.0.7](https://cef-builds.spotifycdn.com/index.html) 的 macOS ARM64 minimal SDK，解包到 `.build/cef`。指定 `--sdk` 或 `CEF_ROOT` 可以使用自己的匹配 SDK。指定 `--sdk .build/cef` 可重测已下载的原版 SDK。`all` 构建两个应用，`native` 仅构建原生桥和 Helper，`--offline` 复用本地 SDK 和已缓存的 Scoop 依赖。请保留整个应用包，主程序通过相对路径加载 Framework、Helper 和原生桥。

## 显示路径

主程序通过命令行启动时也能运行，窗口被遮挡后会暂停展示。桌面上建议用 `open` 启动窗口应用，让 macOS 为它分配焦点。需要排查 Chromium 内部日志时，给启动进程设置 `SCOOP_CEF_LOG=1`，诊断写到 stderr。本地编译的 Chromium 158 在默认配置下也可能向 stderr 输出 `actor::ToolRequest` 和 `GetTopLevelNativeWindow` 的上游诊断。CLI 的 JSON 写到 stdout，失败时返回非零退出码。

| 实际帧来源 | 从 CEF 到 Skia |
| --- | --- |
| `SharedMetal` | 使用补丁版 CEF，在同一设备上把 IOSurface 直接映射为 Metal 纹理。Skia 按可见区域采样，不需要复制或逐帧等待 GPU。 |
| `MetalCopy` | 原版 CEF 回调返回后可以回收纹理。桥接层在独立 Metal 队列中执行一次 blit，等这次复制完成再返回。 |
| `Pixels` | CEF 软件帧、软件画布或不同设备使用预乘 BGRA 像素。 |

`accelerated = true` 请求硬件加速。用 `browserView` 的 `onFrame` 回调检查实际的 `source` 和 `popupSource`。关闭视图时先放开图像，再关闭页面和运行环境。`scoop.graphics 0.1.12` 在 GPU 完成后执行 `NativeGpuImageOwner.release`，业务层无需逐帧调用 `device.drain()`。

## 验证

```sh
python3 scripts/test.py --headless
python3 scripts/test.py
```

测试脚本先构建应用和运行 Cone 单测，再启动临时本地 HTTP 服务验证导航、会话共享与隔离、表单、可信输入、脚本异常、超时、取消和 PNG 尺寸。窗口测试需要可获得焦点的桌面。它在真实窗口上通过 `UiHost` 注入事件，检查网页的响应、菜单弹层、尺寸变化和重新挂载。硬件路径会继续等待窗口接受 64 个不同版本的动画帧，检查帧池是否停滞。测试进程使用临时配置和测试钥匙串，退出时清理临时浏览器配置。

最后的 [帧归还测试](tests/deferred/producer.mm) 只模拟 CEF 生产者，实际使用 IOSurface、Metal、原生桥、Skia 与 Scoop 的图像所有权回调。它阻塞前三帧的 GPU 读取，检查已提交帧不会提前归还、被替换的未用帧及时释放，并验证裁切和最终像素。也可单独运行 `scripts/test_deferred.sh`。

真实零拷贝验证需要匹配的补丁 SDK，见[构建和严格验证](patches/README.md)。默认下载的原版 SDK 无法通过严格验证。
