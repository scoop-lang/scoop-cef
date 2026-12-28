# scoop.cef

通过 CEF 离屏浏览器访问网页，执行 JavaScript，发送浏览器输入或获取 PNG 截图。自动化直接连接当前页面的 DevTools 接口。无需打开调试端口，也无需引入 Scoop UI、窗口或图形库。

支持 macOS ARM64、Linux x86-64 和 Windows x64。使用[打包脚本](https://github.com/scoop-lang/scoop-cef/blob/main/scripts/build.py)将原生桥、CEF 和辅助程序放入应用目录。命令行程序不显示窗口。Linux 使用 headless 后端，macOS 仍需要图形会话。各平台的启动路径见[构建说明](https://github.com/scoop-lang/scoop-cef/blob/main/README.md)。

## 从 Registry 源码包构建原生桥

`scoop.cef` 的源码包内含 `native/` 和构建原生桥的 Python 脚本。CEF SDK 由 [scoop-cef-support](https://github.com/scoop-lang/scoop-cef-support) 单独提供。在可写目录解压源码包后执行以下命令。

```sh
python3 scripts/build.py native --require-deferred
```

没有本地 SDK 时，脚本会下载并校验 [Scoop CEF v158.0.7-scoop.1](https://github.com/scoop-lang/scoop-cef-support/releases/tag/v158.0.7-scoop.1)。可通过 `--sdk /path/to/cef-deferred_minimal` 指定已解压的 SDK。

编译应用时用 `--library-path` 指向 `.build/native-deferred`，使用原版 SDK 时改为 `.build/native` 并去掉 `--require-deferred`。程序运行还需要同一 SDK 的运行文件、资源和平台辅助程序。请参考[应用仓库](https://github.com/scoop-lang/scoop-cef)中的示例和相应平台打包脚本。

## 第一个页面

下面的例子只使用内嵌 HTML。将它保存为 [示例](https://github.com/scoop-lang/scoop-cef/tree/main/examples/headless) 中的独立入口时，请保留示例的直接依赖，并确保该应用只有一个 `main`。

```scoop
package scoop.cef.examples

import scoop.asyncio.eventLoop
import scoop.cef.*
import scoop.json.Json

fun main() {
    CefRuntime.start().use { runtime ->
        eventLoop().run {
            val page = runtime.newContext().newPage()
            page.setContent("""
                <!doctype html><meta charset="utf-8">
                <input id="name">
                <button onclick="document.title = document.querySelector('#name').value">Save</button>
            """)
            page.fill("#name", "你好，Scoop!")
            page.click("button")
            println(Json.stringify(page.evaluate("document.title")))
        }
    }
}
```

运行后输出 `"你好，Scoop!"`。访问已有站点时，用 `page.goto(url)` 加载绝对 URL。如果页面依赖同源存储或相对资源，使用 HTTP 地址。`setContent` 创建的 data URL 使用独立的不透明来源。

## 命令行

在仓库根目录运行以下命令。首次构建会下载匹配的 CEF SDK。

```sh
python3 scripts/build.py headless
app=.build/cef-headless.app/Contents/MacOS/cef-headless
"$app" --help
SCOOP_CEF_TEST=1 "$app" --self-test /tmp/scoop-cef.png
```

| 参数 | 行为 |
| --- | --- |
| `URL` | 输出标题的 JSON 字符串 |
| `URL JAVASCRIPT [OUTPUT.png]` | 等待表达式或 Promise 完成，输出 JSON，可选保存当前视口的 PNG |
| `--self-test [OUTPUT.png]` | 用动态表单检查中文和特殊字符、浏览器可信输入、超时、取消、并发请求和关页 |
| `--self-test-url URL [OUTPUT.png]` | 在本地 HTTP 空白页上额外检查重载、片段导航、同一会话的共享存储和不同会话的隔离 |

自测使用临时浏览器配置。`SCOOP_CEF_TEST=1` 仅用于实验和测试环境。命令成功返回 0，操作失败返回 1 并向标准错误写入原因，参数错误返回 2。

运行 `python3 scripts/test.py --headless` 可自动启动本地 HTTP 服务，额外验证请求超时后重试、重定向、主动取消、HTTP 204 和浏览器自行关闭。

## 生命周期与异步操作

- 每个进程只启动一次 `CefRuntime`。初始化、页面操作、消息驱动和关闭都在创建运行环境的主线程上执行。窗口应用在创建 Application 之前调用 `CefRuntime.start(ui = true)`。
- `newContext()` 创建独立的内存会话。相同上下文中的页面共享浏览器存储。需要持久保存时，传入绝对目录 `CefRuntime.start(root = ...)` 并使用 `newContext(name = "profile")`。未指定根目录时，临时目录随运行环境关闭而清理。
- macOS 的临时目录使用 Chromium 的 `use-mock-keychain`，避免短时自动化在退出时等待系统钥匙串授权。需要用系统钥匙串保存数据的应用应显式传入持久根目录。
- `newPage(width, height, scale, accelerated)` 使用逻辑像素。返回后浏览器可能还在初始化，挂起操作会自动等待就绪，也可显式调用 `waitUntilReady()`。视图与自动化可以使用同一页面。
- `goto` 跟随重定向并等待主文档加载。浏览器中止导航或收到 HTTP 204 时，旧文档可能仍然可见，`goto` 会抛出 `CefException`。
- `waitForSelector` 等待主文档出现匹配的 CSS 元素。`click` 等待可命中的位置并发送鼠标输入。`fill` 替换文本控件或可编辑区域中的内容。页面脚本异步更新时，应继续等待目标元素或检查业务状态。
- `evaluate` 等待 Promise，返回 `scoop.json.JsonValue`。JavaScript 的 `undefined` 映射为 JSON null。需要 DevTools 原始返回信息时调用 `page.cdp(method, params)`，其中 `params` 必须是 JSON 对象。`screenshot()` 返回 PNG 字节数组。
- 默认超时为 30 秒，可传 `timeout = Duration.seconds(5L)`。一次操作的就绪等待、元素重试和输入共享同一期限。超时抛出 `CefTimeoutException`，CEF、DevTools 或脚本错误抛出 `CefException`。取消和超时会清理本地待处理请求，已经提交到页面的操作可能继续执行。
- 挂起调用在等待期间推进 CEF。如果页面需要在两次自动化调用之间继续处理事件，宿主应在主线程定期调用 `runtime.pump()`，按返回的毫秒数安排下一次调用。
- `Page.close()` 立即令句柄失效，并发起浏览器异步关闭。浏览器自行关闭后，`page.isClosed` 也会返回 true。仍应调用 `page.close()` 或关闭其上下文以释放句柄。
- 关闭上下文会关闭其中所有页面。窗口应用应先卸载视图以释放导入的帧，再关闭运行环境。关闭运行环境会关闭所有上下文并等待原生浏览器退出。示例最外层的 `use` 在异常路径也会收尾。
