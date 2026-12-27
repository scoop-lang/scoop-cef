# HarmonyOS 上的 ArkWeb 接入调研

**建议先做一个 API 26 的 HAP，分别验证无窗口页面和纹理导出。** 自动化可以独立于 Scoop UI 和 Skia。显示时让 ArkUI 将 Web 组件导出到应用持有的缓冲队列，Skia 在同一个 GLES 设备上采样，GPU 读完再归还。两条路径都使用系统 ArkWeb，无需编译 HMOS 版 Chromium 或套用桌面 CEF 补丁。

| 目标 | 已确认的接口 | 还要实测的边界 |
| --- | --- | --- |
| 无窗口自动化 | Stage 模型能创建无窗口 UIContext，Web 支持离屏创建和后续挂载 | 无窗口上下文中能否绑定 Web、执行命令、截取非空视口。公开接口仍需要 Ability 宿主，不能承诺纯 native CLI |
| 类 Playwright 操作 | API 26 提供 DOM 查询、元素操作、视口 PNG 截图。控制器支持加载和执行脚本 | 可信输入、脚本返回 Promise、隐藏后的动画和超时，均需与桌面行为对照 |
| Scoop UI 合成 | ArkUI 明确将 Web 列为可导出纹理的组件。NativeImage 支持逐帧获取、延迟归还 | 导出帧是否可直接作为 GLES 二维纹理采样，视频和系统菜单是否在画面内 |
| 桌面专有行为 | SDK 提供 DevTools 调试入口，全应用共享 Cookie 和 WebStorage 管理器 | 没查到与进程内 `page.cdp()`、任意多个隔离 `BrowserContext` 对等的应用接口 |

## 页面与宿主

建议给 `aarch64-unknown-linux-ohos` 单独提供 `scoop.arkweb`，由 HAP 内的 ArkTS 持有每页一个 `WebviewController(webTag)` 和 `BuilderNode`。沿用 [scoop-hmos 的 UI 模板](https://github.com/scoop-lang/scoop-hmos/tree/1268594ab9721da6da37047e1f37fc1dd527cafc/templates/ui) 中的 NAPI 与 C ABI 桥。自动化宿主只保留 Ability、ArkWeb 和异步调用桥，省去 XComponent 与 Scoop UI。访问网络需要声明 `ohos.permission.INTERNET`。[Web 组件](https://developer.huawei.com/consumer/cn/doc/harmonyOS-references/arkts-basic-components-web/)、[ArkWeb C 接口](https://developer.huawei.com/consumer/cn/doc/harmonyOS-references/capi-arkweb-interface-h/)

1. 先在有窗口的宿主里用正常 UIContext 离屏构造 Web，固定视口尺寸，保留节点。官方离屏流程初始为隐藏且不活跃。用 `onControllerAttached` 或 `waitForAttached(timeout)` 的结果确认绑定，再开始导航。挂载和卸载视图不应隐式销毁页面。[离屏加载](https://developer.huawei.com/consumer/cn/doc/harmonyOS-guides/web-offline-mode/)、[WebviewController](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/arkts-apis-webview-webviewcontroller/)
2. 单独验证 `UIContext.createUIContextWithoutWindow(abilityContext)`。API 17 起可在 UIAbility 或 ExtensionAbility 上下文创建这个单例，文档仅允许用它创建自定义节点。先测自定义根组件中的 Web 能否完成绑定和加载，最后一个使用者退出后调用 `destroyUIContextWithoutWindow()`。即使这个组合可用，也要另测跨上下文挂载。失败时保留第一步的应用内离屏模式，明确其宿主要求。[UIContext](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/arkts-apis-uicontext-uicontext/)
3. 保持 [`browserView(page)`](../scoop.ui.webview/README.md) 的使用形式。[当前 Cone](../scoop.ui.webview/Cone.toml) 直接依赖 `scoop.cef`，公共源码也接收 `scoop.cef.Page`。落地时用 `when` 按目标选择依赖和入口源码，桌面继续使用 CEF，HMOS 接收 ArkWeb 页面。只抽取两端实际共用的布局、图像和绘制代码。HMOS 的事件循环由系统驱动。

## 自动化如何对应

| [桌面页面操作](../scoop.cef/src/page.scoop) | HMOS 实现建议 |
| --- | --- |
| `goto`、`setContent` | `loadUrl`、`loadData`。区分文档提交与加载结束，结合 `onNavigationEntryCommitted`、`onPageEnd`、主框架错误和 `onRenderExited`。重定向、同页导航、204 及旧页面迟到的回调要单测。[Web 事件](https://developer.huawei.com/consumer/cn/doc/harmonyos-references/arkts-basic-components-web-events/) |
| `evaluate`、`waitForSelector` | 在 UI 线程调 `runJavaScript`，用 JSON 编码传入选择器并查询 `document.querySelector`。返回的 ArkTS Promise 只描述这次调用。对页面内的异步表达式，包装脚本记录按请求编号区分的成功值或异常，宿主异步取回，超时、导航或关页时丢弃旧请求。避免把脚本异常和正常的 null 混为一类。[WebviewController](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/arkts-apis-webview-webviewcontroller/) |
| `click`、`fill` | API 26.0.0 起用 `executeAIPageCommand`。通过 `getLiteDom` 或 `getFullDom` 取节点 ID，也可用 XPath。用 `focus`、`type` 的清空再输入模式、`click`、`send_keys`、`scroll`、`select`。无结果与失败均可能返回空串，按命令检查返回码或观察页面效果。点击命令只承诺触发 click，另测鼠标序列和 `isTrusted`。[交互命令](https://developer.huawei.com/consumer/cn/doc/doccenter-references/api/arkts-apis-webview-aipageinteraction/)、[结果码](https://developer.huawei.com/consumer/cn/doc/harmonyos-references/arkts-apis-webview-aipageresult/) |
| `screenshot` | 优先发送 `{"method":"screenCapture"}` 取视口，识别错误后将 Base64 解码为 PNG。指定节点可截视口内元素，跨域 iframe 内部和同层 ArkUI 组件有限制。API 12 的 `webPageSnapshot` 面向静态长图，视频可能只有占位图。两种截图接口均不用于持续显示。[查询与截图命令](https://developer.huawei.com/consumer/cn/doc/doccenter-references/api/arkts-apis-webview-aipagecommand/)、[长截图](https://developer.huawei.com/consumer/cn/doc/best-practices-V5/bpta-long-snapshot-practice-V5/) |

默认只提供应用会话，并把 `incognitoMode` 作为单独选项。`sharedRenderProcessToken` 控制渲染进程复用，不能据此判断存储隔离。桌面 CDP 功能留在 CEF。若需调试真机页面，只在开发构建显式启用 DevTools。[WebOptions](https://developer.huawei.com/consumer/cn/doc/doccenter-references/api/arkts-basic-components-web-i/)、[Cookie](https://developer.huawei.com/consumer/cn/doc/harmonyos-references/arkts-apis-webview-webcookiemanager/)、[存储](https://developer.huawei.com/consumer/cn/doc/harmonyOS-references/arkts-apis-webview-webstorage/)、[DevTools](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-Guides/web-debugging-with-devtools/)

## 从 Web 到 Skia

目标是**从 ArkUI 导出的缓冲区到 Skia 不再复制**。ArkUI 是否先把网页合成到另一份缓冲区，需要设备图形跟踪确认。即使 Skia 能直接采样，也不能据此宣称从浏览器内核开始全程零拷贝。

1. **创建接收端。** 原生桥用 `OH_ConsumerSurface_Create`，按物理像素设默认尺寸，申请可作纹理的 usage。通过 `OH_NativeImage_GetSurfaceId` 获取 64 位 ID，以十进制字符串传入 ArkTS，避免经 JS number 丢失精度。用 `BuilderNode` 的 `RENDER_TYPE_TEXTURE` 和 `surfaceId` 导出自定义根组件里的 Web，先挂到 `NodeContainer`。分别测 `ASYNC_RENDER` 的独立 Surface 和 `SYNC_RENDER` 的 Canvas 模式。这里传的是接收端 ID，控制器的 `getSurfaceId()` 只在异步渲染模式下可用于网页截图，未提供借帧归还协议。[BuilderNode](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/js-apis-arkui-buildernode/)、[RenderMode](https://developer.huawei.com/consumer/cn/doc/harmonyOS-references/arkts-basic-components-web-e/)
2. **获取可读帧。** `OH_NativeImage_SetOnFrameAvailableListener` 回调只通知有新帧。合并通知，在串行消费线程调用 API 22 的 `OH_NativeImage_AcquireLatestNativeWindowBuffer`。已丢弃的帧也可能发出通知，无可用帧时继续显示上一帧。此路径禁止混用 `UpdateSurfaceImage`。在 GPU 采样前处理生产者的 acquire fence，可先用工作线程等待并关闭有效 fd，再投递就绪帧，避免阻塞 UI 线程。未等到写入完成的丢弃帧要将同步依赖随归还传回，不能直接忽略。[NativeImage](https://developer.huawei.com/consumer/cn/doc/harmonyos-references/capi-native-image-h/)、[NativeFence](https://developer.huawei.com/consumer/en/doc/harmonyos-references/capi-native-fence-h/)
3. **导入图像。** 在 `GpuDevice.withNative` 借用当前 EGL 环境，用 `eglCreateImageKHR` 和 `EGL_NATIVE_BUFFER_OHOS` 包装 `OHNativeWindowBuffer`，再用 `glEGLImageTargetTexture2DOES` 绑定 `GL_TEXTURE_2D`。离开借用后，按实际格式、裁切、方向及透明度调用 `GpuDevice.importImage(NativeGpuTexture.GLES(...), ...)`。当前 Scoop GLES 只按二维纹理导入。若实际缓冲区只支持 `GL_TEXTURE_EXTERNAL_OES`，优先保留 ArkUI 原生 Web 叠层，或显式标记一次 GPU 转绘的路径。[官方 EGL 示例](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-guides/xengine-kit-ai-spatial-upscaling/)、[Scoop GLES 导入](https://github.com/scoop-lang/scoop-ui/blob/e59ef245e9f154a26d5279723b14d3370751b1defa67b2eca4a6d7e0b6fcd64e/src/scoop.graphics/native/linux/gpu.cpp#L57-L83)
4. **延迟归还。** 每次成功获取的帧持有队列、缓冲区和相关 EGL/GL 对象。导入后释放桥接层的临时引用。`scoop.graphics 0.1.12` 等 Skia 和 GPU 都用完图像才执行 `NativeGpuImageOwner.release`。回调只在原生侧减引用并投递清理，最后一个引用消失后，在所属线程清理纹理和 EGLImage，串行调用 `OH_NativeImage_ReleaseNativeWindowBuffer` 一次。传给归还接口的 fence fd 由系统关闭。释放失败时按文档补做 `OH_NativeWindow_NativeObjectUnreference`。导入失败、跳帧、换尺寸和关页都要走配对释放。关页先停生产、注销通知，等在途帧归还后再销毁队列。无需逐帧 `device.drain()`。[GPU 导入合同](https://github.com/scoop-lang/scoop-ui/blob/e59ef245e9f154a26d5279723b14d3370751b1defa67b2eca4a6d7e0b6fcd64e/docs/specs/SCOOP-GRAPHICS-GPU-SPEC.md#L37-L47)、[归还接口](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/capi-native-image-h/)

## 输入与弹窗

- 纹理模式下，Scoop 先命中测试，再转换为目标窗口的物理像素。API 20 的 `BuilderNode.postInputEvent` 支持触摸、鼠标和轴事件。保留指针 ID 和完整的按下、移动、抬起或取消序列。左键可能被系统转成触摸，避免注入两次。若用原生叠层，直接由 ArkUI 将事件交给 Web。[BuilderNode 事件](https://developer.huawei.com/consumer/cn/doc/harmonyOS-references/js-apis-arkui-buildernode/)
- 让 Web 获得真实焦点并接管输入法，焦点切换时断开 Scoop 自绘编辑器的输入连接。需要转发实体按键时，API 15 的 `UIContext.dispatchKeyEvent` 要求目标位于分发组件子树内，应由共同祖先分发，避免从兄弟 XComponent 转发。验证中文组合、候选窗位置、光标和返回键收起键盘。[UIContext 按键分发](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/arkts-apis-uicontext-uicontext/)
- 区分三种弹窗。网页内 DOM 浮层随网页渲染。下拉菜单、长按菜单、输入法及系统对话框可能在纹理外，公开接口未见独立的 CEF `PET_POPUP` 帧，需实测层级和命中。`window.open` 在启用多窗口时由 `onWindowNew` 处理，接受就关联新页面的控制器，拒绝也要调用 `setWebController(null)`，避免渲染进程一直等待。[ControllerHandler](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/arkts-basic-components-web-controllerhandler/)

## 验证记录与下一步

本次用 HarmonyOS SDK **26.0.1.120 Beta1** 核对了 `ets/api/@ohos.web.webview.d.ts`、`ets/api/arkui/BuilderNode.d.ts`、`ets/api/@ohos.arkui.UIContext.d.ts` 及 Native SDK 公开头。SDK 自带 TypeScript 检查器通过了控制器、命令、无窗口上下文和事件转发的调用签名检查。SDK Clang 以 ARM64 OHOS 为目标，使用 `-Wall -Wextra -Werror` 和 `--no-undefined` 编译、链接了引用 ArkWeb、NativeImage、NativeBuffer、NativeFence、EGL 与 GLES 的最小 C++ 探针。扩展函数仅校验了调用类型。尚未构建或运行 HAP，未验证设备驱动、系统合成与输入行为。

建议在同一台 API 26 真机按以下顺序测，分开记录结果。

1. **自动化。** 复用[命令行自测页面](../examples/headless/src/self_test.scoop)的表单。依次用已挂载、未挂载、无窗口三种方式运行，检查绑定、导航、等待元素、Promise 成功与异常、填写、点击、截图尺寸和像素。记录事件顺序与 `isTrusted`，另测同源存储是否共享。
2. **画面与帧归还。** 先导出带四色角标的动态网页，再接入 Skia。记录实际格式、缓冲区标识、获取和归还时刻。让 GPU 延迟完成，验证未归还的存储没有被生产者重写，恢复后连续接收至少 64 个不同版本，停帧和关闭后获取与归还配对。用设备图形跟踪检查是否存在额外拷贝。
3. **交互与降级。** 对照[窗口自测](../examples/browser/src/self_test.scoop)检查滚动、缩放、中文输入、下拉菜单、视频、旋转、切后台、卸载重挂和关页。若纹理导出或输入法行为不达标，先提供由 ArkUI 布局的 Web 叠层，明确该路径不参与 Skia 的任意裁剪与遮挡。
