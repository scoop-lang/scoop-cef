# Scoop CEF

页面和视图有各自的生命周期。应用可在没有 Scoop UI 和 Skia 的进程里运行自动化，也能把同一个页面挂载到窗口，卸载后再继续操作 DOM。

| 入口 | 用途 |
| --- | --- |
| [scoop.cef](scoop.cef/README.md) | 创建浏览器、会话和页面，导航、等待元素、输入、执行 JS、截图和调用 CDP |
| [scoop.ui.webview](scoop.ui.webview/README.md) | `browserView(page)` 通过 Skia 合成网页和下拉列表，用窗口原生菜单显示右键命令，转发缩放、可见性、焦点、鼠标、滚轮、键盘、编辑命令和输入法 |
| [原生桥](native/cef_bridge.h) | 在 C++ 侧接收 CEF 回调，Scoop 在主线程取得结果 |
| [ArkWeb 调研](docs/arkweb.md) | HarmonyOS 自动化、纹理导出、帧归还和输入的可行性与真机验证计划 |

Chromium 源码准备、延迟还帧补丁和 CEF SDK 构建由独立的 [scoop-cef-support](https://github.com/scoop-lang/scoop-cef-support) 仓库维护。可从源码构建 SDK，或从该仓库的 [Releases](https://github.com/scoop-lang/scoop-cef-support/releases) 取对应平台的 SDK。解压后将 `--sdk` 指向 `cef-deferred_minimal` 目录，保留 SDK 内的动态库、头文件和 C++ wrapper 配套使用。

## 构建应用

使用 Python 3.9 及以上、CMake、Scoop 0.2.0-alpha.1 和目标平台的 C++ 工具链。各平台在本机构建。脚本以 `--sdk`、`CEF_ROOT`、同级 `scoop-cef-support/.build/<平台>/cef-deferred_minimal`、本地 `.build/cef-deferred-<标签>` 的顺序查找 SDK。

需要异步共享 GPU 帧时使用下面的命令。没有本地 SDK 时，脚本会下载 [Scoop CEF v158.0.7-scoop.2](https://github.com/scoop-lang/scoop-cef-support/releases/tag/v158.0.7-scoop.2) 对应平台的 SDK，核对 SHA-256 并解压至 `.build/cef-deferred-v158.0.7-scoop.2`。自动下载的缓存按标签区分。旧的 `.build/cef-deferred_minimal` 仍可通过 `--sdk` 指定。

```sh
python3 scripts/build.py all --require-deferred
```

省略 `--require-deferred` 且本地没有补丁版时，脚本下载并校验 [CEF 158.0.7](https://cef-builds.spotifycdn.com/index.html) 的官方 minimal SDK 到 `.build/cef`。

`headless` 只打包命令行应用，`browser` 只打包窗口应用，`native` 仅编译原生桥和辅助程序。`--offline` 复用本地 SDK 和缓存的 Scoop 依赖。`--require-deferred` 拒绝未提供延迟还帧接口的 SDK。请保留输出应用的完整目录，包括辅助程序、资源、库、许可与第三方声明。

### macOS ARM64 · macosarm64

需要 Xcode 和 Ninja。两个本地签名的应用包均使用 macOS 图形会话。命令行应用不显示窗口。窗口示例用 `open` 启动以获得焦点。

```sh
HEADLESS=.build/cef-headless.app/Contents/MacOS/cef-headless
"$HEADLESS" 'data:text/html,<title>Hello</title>' 'document.title' .build/hello.png
open .build/cef-browser.app
open -n .build/cef-browser.app --args --cpu
```

### Linux x86-64 · linux64

[Linux 桥接](native/linux/README.md)需要 glibc、C++20、Ninja、patchelf、EGL、GLES 和 libdrm 开发头文件。窗口应用使用 GTK4。无窗口应用使用 Chromium 的 headless 后端，无需 X11 或 Wayland 显示。运行浏览器需系统支持 Chromium 沙箱。

```sh
.build/cef-headless/cef-headless --self-test .build/form.png
.build/cef-browser/cef-browser --cpu
SCOOP_RENDERER=gles .build/cef-browser/cef-browser
```

### Windows x64 · windows64

[Windows 宿主](native/windows/README.md)需要带 x64 C++ 工具的 Visual Studio、Windows SDK、CMake 和 `x86_64-pc-windows-msvc-ucrt` 的 Scoop 工具链。脚本通过 `sco.exe` 构建 native-app。启动时运行 CEF 的 `bootstrapc.exe`，由同名 DLL 分派浏览器主进程和沙箱子进程。

```powershell
python scripts/build.py all
.\.build\cef-headless\cef-headless.exe --self-test .build\form.png
.\.build\cef-browser\cef-browser.exe
```

[窗口示例](examples/browser/src/main.scoop) 默认加载随包提供的互动页面，也可传入绝对 URL。[命令行示例](examples/headless/src/main.scoop) 按 JSON 输出结果，失败时返回非零退出码。设置 `SCOOP_CEF_LOG=1` 可查看 Chromium 诊断。自编 Chromium 可能在 stderr 输出上游的 `actor::ToolRequest` 或 `GetTopLevelNativeWindow` 日志。

## 确认显示路径

`accelerated = true` 表示请求 GPU 渲染。检查 `browserView` 的 `onFrame` 中实际的 `source` 和 `popupSource`。支持延迟归还的 SDK 允许 Skia 直接采样 CEF 交付的共享资源。这里的零拷贝范围从 CEF 回调到 Skia 采样，Chromium 内部的离屏合成仍可能写入捕获表面。

| 实际帧来源 | 处理方式 |
| --- | --- |
| `SharedMetal` | 同一设备上的 IOSurface 直接映射为 Metal 纹理 |
| `SharedGLES` | Linux 显式选择 `SCOOP_RENDERER=gles`，通过 EGLImage 导入 dma-buf。需支持相应的像素格式和 modifier |
| `SharedD3D12` | Windows 在同一适配器上以 D3D12 打开兼容的 DXGI 共享资源 |
| `MetalCopy`、`D3D12Copy` | 在原版 CEF 回调返回前完成一次 GPU 复制 |
| `Pixels` | 传递预乘 BGRA 像素，包括 `--cpu`、Linux 官方 SDK 及 Linux 默认 Vulkan 画布 |

先卸载视图或关闭 UiHost，再关闭页面和运行环境。`scoop.graphics 0.2.0` 等待 GPU 使用结束后调用 `NativeGpuImageOwner.release`，业务层无需逐帧调用 `device.drain()`。

## 验证

```sh
python3 scripts/test.py --headless
python3 scripts/test.py --no-window
python3 scripts/test.py --no-window --require-deferred
python3 scripts/test.py --cpu-only
python3 scripts/test.py
python3 scripts/test.py --require-deferred
```

只验证自动化可用 `--headless`。没有可聚焦窗口的构建机可用 `--no-window`，它会构建两个应用并运行两套 Cone 单测和 headless 自测。加上 `--require-deferred` 可指定使用支持延迟还帧的 SDK。单独使用 `--require-deferred` 还会验证真实 GPU 帧共享。

脚本先构建应用和运行 Cone 单测，再用本地 HTTP 服务验证导航、会话共享与隔离、表单、可信输入、脚本异常、超时、取消和 PNG 尺寸。窗口测试需要能获得焦点的桌面。测试通过 `UiHost` 转发输入并检查网页响应、右键事件、下拉列表、尺寸变化和重新挂载。macOS 还会在真实的系统菜单中取消页面菜单，再在输入框里执行撤销和重做。GPU 路径还要接收 64 个不同版本的动画帧。严格模式在整个测试期间检查主帧和下拉列表帧，任何复制或软件回退都会失败，软件渲染另测。

在支持延迟归还的 SDK 上，测试还会运行独立的原生帧生产者，检查纹理导入、可见区域、像素和帧归还。参见 [Metal 与 D3D12 的绘制测试](tests/deferred/src/main.scoop) 和 [Linux 的 dma-buf 测试](tests/linux/producer.cpp)。

## CI 和发布

[CI](.github/workflows/ci.yml) 在主分支推送和 PR 上分别使用上游官方 SDK 和已发布的补丁 SDK，在三个平台编译两个应用、运行两套 Cone 单测和 headless 自测。Linux 还会在虚拟桌面运行 CPU 窗口测试。两个库各自生成 Registry 候选包，在本地模拟 S3 中验证发布、重试和版本冲突。真实 GPU 的严格检查在有相应设备的桌面上运行。

[Release](.github/workflows/release.yml) 的手动入口只演练打包。输入 `scoop/scoop.cef/v0.2.0` 或 `scoop/scoop.ui.webview/v0.2.0`，版本须与清单匹配。正式发布由推送对应标签触发。工作流优先复用相同提交已通过的主分支 CI。先发布 `scoop.cef`，确认 Registry 可以解析后再发布 `scoop.ui.webview`。

正式上传使用仓库变量 `R2_ENDPOINT_URL`、`R2_BUCKET_NAME` 和仓库密钥 `R2_ACCESS_KEY_ID`、`R2_SECRET_ACCESS_KEY`。缺少配置或仍为 `REPLACE_ME` 时会停止上传。构建和手动演练无需这些凭据。

## 许可

本项目的代码可按 [MIT](LICENSE-MIT) 或 [Apache-2.0](LICENSE-APACHE) 许可使用。随应用分发 CEF 时保留 SDK 自带的许可和第三方声明。
