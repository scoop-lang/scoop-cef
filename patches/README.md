# CEF 延迟归还帧

补丁基于 [CEF 8900448](https://github.com/chromiumembedded/cef/tree/89004482e7003e635a6178275ac8c294c1512103)，匹配 Chromium 158.0.8127.108。改动集中在 CEF 的四个文件，无需为这个功能改写 Chromium 的代码。

[原版 OnAcceleratedPaint](https://github.com/chromiumembedded/cef/blob/8900448/include/cef_render_handler.h#L149-L171) 的纹理只在回调期间有效。[视频消费端](https://github.com/chromiumembedded/cef/blob/8900448/libcef/browser/osr/video_consumer_osr.cc) 在回调结束后发送 Done，允许 Viz 复用像素。单独持有 IOSurface 或 MTLTexture 的引用无法阻止生产者改写这块内存。

这里的零拷贝指 CEF 已交付的 IOSurface 到 Skia 采样这一段。上游 [Chromium Viz 的离屏捕获](https://github.com/chromium/chromium/blob/158.0.8127.108/components/viz/service/frame_sinks/video_capture/frame_sink_video_capturer_impl.cc#L1177-L1202) 仍可能把合成结果写入捕获表面。

## 生命周期

1. 实验性回调 `OnAcceleratedPaintWithFrame` 同时传递纹理元数据和 `CefAcceleratedPaintFrame`。帧对象持有原始共享缓冲区句柄和归还通知。旧 API 或返回 false 的处理器走原来的回调。
2. [Surface](../native/surface.mm) 把 IOSurface 映射为同一设备上的 Metal 纹理，保留帧对象和可见矩形。主视图与弹层各保留最新帧。跳过的帧在被替换时即可归还。
3. [视图](../scoop.ui.webview/src/images.scoop) 导入图像，按可见矩形采样。视图和页面可以在 GPU 读取完成前关闭。最后一个使用者由 `scoop.graphics` 在 GPU 完成后放开。
4. 帧对象的最后一个引用可以在任意线程释放。CEF 把析构切回 UI 线程，发送一次 Done。退出时先关闭 UiHost 或卸载浏览器视图，再关闭运行环境。后者继续驱动 CEF，等待浏览器关闭和未归还的共享帧释放。

## 编译补丁版 SDK

使用独立的 Chromium 工作区。CEF 的构建工具会修改这个目录中的 CEF 和 Chromium 源码。可参考 [CEF 官方构建说明](https://chromiumembedded.github.io/cef/branches_and_building) 准备依赖和磁盘空间。用 `xcrun metal --version` 检查 Xcode 的 Metal 编译器。如果提示缺少组件，运行 `xcodebuild -downloadComponent MetalToolchain`。

需要从头下载源码时，在新的临时目录内运行上游的准备脚本。下例使用官方源码压缩包，与补丁基线对应。请在 Scoop CEF 根目录执行，保留当前终端的 `WORK` 变量。

```sh
WORK=$(mktemp -d "$HOME/cef-158.XXXXXX")
REV=89004482e7003e635a6178275ac8c294c1512103
curl -fL --retry 3 "https://raw.githubusercontent.com/chromiumembedded/cef/$REV/tools/automate/automate-git.py" -o "$WORK/automate-git.py"
curl -fL --retry 3 -C - "https://storage.googleapis.com/chromium-browser-official/chromium-158.0.8127.108.tar.xz" -o "$WORK/chromium.tar.xz"
python3 "$WORK/automate-git.py" --download-dir="$WORK" --branch=8127 --checkout="$REV" --arm64-build \
  --no-build --no-distrib --chromium-archive="$WORK/chromium.tar.xz" \
  --chromium-archive-sha256=599f17abc63ad485a1aad779ed1f6086273cd0bb3785edd5e3a1a7073c6a71f3
```

已有对应版本的 `chromium/src/cef` 和 `depot_tools` 时，在 Scoop CEF 根目录运行下列命令。脚本在 `src/cef` 上检查并应用补丁，通过 CEF 的项目生成脚本更新 C API、接口版本和 wrapper，再用 `autoninja` 构建 ARM64 Release 的 `cefclient`，打包 minimal SDK，并重新构建两个 Scoop 应用。

```sh
export PATH="$WORK/depot_tools:$WORK/depot_tools/python-bin:$PATH"
scripts/build_deferred.sh "$WORK/chromium/src"
```

补丁版 SDK 位于 `.build/cef-deferred_minimal`。使用已有的完整 SDK 也可以直接设置下列环境变量。实验性 API 要求 Framework、头文件、生成的 C API 和 wrapper 来自同一次构建。不能用原版 Framework 配合改过的头文件。

```sh
export CEF_ROOT="$PWD/.build/cef-deferred_minimal"
python3 scripts/test.py --require-deferred
```

单独重跑真实窗口测试时执行下列命令。

```sh
: >.build/shared.out
: >.build/shared.err
open -n -W --env SCOOP_CEF_TEST=1 --stdout "$PWD/.build/shared.out" --stderr "$PWD/.build/shared.err" \
  .build/cef-browser.app --args --self-test --require-shared
cat .build/shared.out .build/shared.err
grep -Fx 'Scoop UI CEF self-test passed' .build/shared.out
```

构建时 `--require-deferred` 会拒绝原版 SDK。运行时 `--require-shared` 逐帧检查主图和菜单，回退到 `MetalCopy` 或 `Pixels` 就失败。完整测试另外单独运行软件帧路径。
