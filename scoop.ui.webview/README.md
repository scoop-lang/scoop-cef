# scoop.ui.webview

`browserView(page)` 把已有的 `scoop.cef.Page` 嵌入 Scoop UI，由 Skia 合成网页和下拉列表。组件与页面可以独立关闭。支持 macOS ARM64、Linux x86-64 和 Windows x64，平台依赖和启动方式见[构建说明](https://github.com/scoop-lang/scoop-cef/blob/main/README.md)。

以 macOS 为例，从仓库根目录运行本地示例页。首次构建需要下载 CEF SDK 和 Scoop 依赖。

```sh
python3 scripts/build.py browser
open .build/cef-browser.app
```

用 `open -n .build/cef-browser.app --args URL` 打开指定网页。用 `--self-test` 检查窗口输入、中文组合、右键菜单、下拉列表、尺寸变化和重新挂载，用 `--cpu --self-test` 验证软件帧。自测需要可显示且能获得焦点的窗口。

## 右键菜单

网页先收到 `contextmenu` 事件。如果网页调用了 `preventDefault()`，它可以自行显示菜单。其余情况下，WebView 在点击位置用 `scoop.window` 的原生菜单显示 CEF 提供的命令，保留禁用状态和子菜单。输入框中的撤销、剪切、复制、粘贴和全选等操作由 CEF 对当前网页执行。

升级到 0.2.0 时请用 `scoop.cef` 0.2.0 配套源码重新构建应用的 `scoop_cef` 原生桥。CEF SDK 可以继续使用 158.0.7。

## 嵌入现有应用

依赖和完整入口见 [示例 Cone](https://github.com/scoop-lang/scoop-cef/blob/main/examples/browser/Cone.toml) 和 [main.scoop](https://github.com/scoop-lang/scoop-cef/blob/main/examples/browser/src/main.scoop)。应用还需要 CEF 运行库、辅助进程及本平台的 `scoop_cef` 原生桥，打包方式见 [构建脚本](https://github.com/scoop-lang/scoop-cef/blob/main/scripts/build.py)。下面的最小入口可替换示例的 `src` 源码。

```scoop
package scoop.examples.browser

import scoop.asyncio.*
import scoop.cef.*
import scoop.time.Duration
import scoop.ui.*
import scoop.ui.webview.browserView
import scoop.window.*
import scoop.window.asyncio.*

private class Screen(scope: ComponentScope, private val page: Page) : Component(scope) {
    public override fun render(): View = browserView(page, autoFocus = true)
}

private class App(private val runtime: CefRuntime) {
    private var started = false

    fun event(host: UiHost, active: ActiveApplication, event: ApplicationEvent) {
        when (event) {
            case Resumed -> {
                if (started) return
                started = true
                val cef = runtime
                val page = cef.newContext().newPage(accelerated = true)
                val window = active.createWindow(windowAttributes {
                    title = "Scoop Browser"
                    size = LogicalSize(900.0, 600.0)
                })
                host.attach(window, { scope -> Screen(scope, page) })
                window.requestFocus()
                val loop = askOrNone<Context<EventLoop>>() ?:
                    throw MissingContextException(Some("browser needs runWithAsyncio"))
                handle(Context(loop)) {
                    currentApplicationScope().launch {
                        while (!cef.isClosed) {
                            val delay = cef.pump()
                            loop.sleep(Duration.milliseconds(if (delay < 1) 1L else delay.toLong()))
                        }
                    }
                    currentApplicationScope().launch {
                        page.setContent("<meta charset=utf-8><input placeholder='你好，Scoop'>")
                    }
                }
            }
            case Window(_, WindowEvent.CloseRequested) -> active.requestExit()
            case ExitRequested(_) -> active.requestExit()
            else -> Unit
        }
    }
}

fun main() {
    CefRuntime.start(ui = true).use { runtime ->
        val application = Application(applicationOptions { lastWindowPolicy = LastWindowPolicy.Exit })
        val app = App(runtime)
        UiHost { host, active, event -> app.event(host, active, event) }.use { host ->
            application.runWithAsyncio(host)
        }
    }
}
```

在主线程上先启动 `CefRuntime`，再创建 `Application`。整个应用共用一个消息泵，挂起等待让窗口继续处理事件。退出时让应用作用域取消协程，关闭 `UiHost` 释放视图，最后关闭 `CefRuntime`。后者会回收仍打开的页面和上下文。

同一页面同时只能挂载一次。关闭 `UiWindow` 会卸载视图，页面仍可 `evaluate` 或再次挂载。窗口不再需要页面时，调用方可单独 `page.close()`。组件按布局设置逻辑尺寸并传递屏幕倍率，鼠标和滚轮使用本地逻辑坐标。文本输入单独转发预编辑和提交，普通可打印键不会重复插入。

## 帧与资源所有权

可选回调 `browserView(page, onFrame = { info -> ... })` 在窗口接受新绘制版本后报告主图的物理尺寸、来源和可见弹层的逻辑矩形。窗口接受绘制时 GPU 仍可能在执行。

| `info.source` | 当前帧的路径 |
| --- | --- |
| `SharedMetal` | 支持延迟归还的 CEF 帧直接作为 Metal 纹理导入，直到 GPU 使用结束。 |
| `MetalCopy` | 原版 CEF 的纹理只在回调内有效。桥接层复制到独立 Metal 纹理，并在返回前等待该次复制完成。 |
| `SharedGLES` | Linux 用 EGLImage 导入 dma-buf，需要补丁 SDK、GLES 上下文及相应格式支持。 |
| `SharedD3D12` | Windows 直接导入兼容的 DXGI 共享句柄，等 GPU 完成后归还。 |
| `D3D12Copy` | Windows 在 CEF 回调期间复制到独立的 D3D12 资源。 |
| `Pixels` | 软件帧或设备不兼容时，使用预乘透明度的 BGRA 像素。 |

在共享路径中，当 CEF 的可见像素矩形小于底层纹理时，组件按完整尺寸导入，用 `Image.region` 限定 Skia 的采样范围。主图与弹层均无需为裁切而复制，回调中的物理尺寸只包含可见部分。

组件替换图像时关闭旧的 Skia 引用，`scoop.graphics` 在 GPU 读完后调用 `NativeGpuImageOwner.release`。界面每帧无需调用 `device.drain()`。要确认零拷贝，应检查实际帧来源是 `SharedMetal`、`SharedGLES` 或 `SharedD3D12`，单独配置 `accelerated = true` 只表示请求 GPU 渲染。弹层帧的来源可从 `info.popupSource` 读取。

用带延迟归还补丁的 SDK 构建时，可要求自测期间窗口接受的每一帧都直接共享 GPU 纹理，包括弹层。即使只有一帧走了拷贝或软件路径，自测也会以非零状态退出。`--require-shared` 仅用于 `--self-test`，不能和 `--cpu` 同用。

```sh
python3 scripts/build.py browser --sdk "$CEF_ROOT" --require-deferred
open -n .build/cef-browser.app --args --self-test --require-shared
```
