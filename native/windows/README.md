# Windows CEF 宿主

应用的启动入口采用 [CEF 的 Windows 沙箱方案](https://chromiumembedded.github.io/cef/sandbox_setup)。每个进程先运行同一份 `bootstrapc.exe`。例如 `cef-browser.exe` 会加载同目录的 `cef-browser.dll`，调用 [RunConsoleMain](helper.cc)，再由 [sc_windows_dispatch](platform.cpp) 把启动器传入的沙箱信息交给 `CefExecuteProcess`。只有浏览器主进程才加载 `scoop_app.dll` 并进入 Scoop。初始化 CEF 时必须使用同一线程和同一份沙箱信息。

## 构建和使用

在仓库根目录使用 Python 3、Visual Studio 的 x64 C++ 工具、Windows SDK、CMake 以及支持 `x86_64-pc-windows-msvc-ucrt` 的 Scoop。脚本优先使用 Visual Studio 自带的 CMake，找不到时再从 PATH 查找。构建需要支持 `-A x64` 的 Visual Studio 生成器。脚本从 `SCOOP_SYSROOT` 或 `scoopup show` 查找 `share/scoop/include/scoop_app.h`。

```powershell
python scripts/build.py all
.\.build\cef-headless\cef-headless.exe 'data:text/html,<title>Hello</title>' 'document.title' .build\page.png
.\.build\cef-browser\cef-browser.exe
.\.build\cef-browser\cef-browser.exe --cpu
```

项目接入时，将应用构建为 Scoop `native-app`，参考 [entry.scoop](entry.scoop) 在 `appInit` 中读取 UTF-8 参数并把退出码写回宿主。Windows 的原始参数由 `GetCommandLineW` 解析，保留包含空格和非 ASCII 字符的参数。链接时以 `--library-path` 指向 `python scripts/build.py native` 产生的 `.build/native`，补丁版指向 `.build/native-deferred`。按[打包脚本](../../scripts/build_windows.py)部署以下文件。

| 应用目录内容 | 来源 |
| --- | --- |
| `<name>.exe` | CEF 的 `Release/bootstrapc.exe` |
| `<name>.dll` | `cef_host.dll`，文件名与启动器对应 |
| `scoop_app.dll` | 只在主进程加载的 Scoop 应用 |
| `scoop_cef.dll` | Scoop 与 CEF 之间的 C++ 桥 |
| CEF 运行文件 | 同一 SDK 的 Release 下 DLL、BIN、JSON 及 Resources 目录内容，保留 locales 和许可文件 |

打包脚本只对新生成的应用目录授予 Chromium 的 `lpacChromeInstallFiles` 能力读取和执行权限，并让其中的文件和子目录继承。安装到其他位置时也需要保留这条权限，否则在用户私有目录运行时可能出现 `Sandbox cannot access executable`。详见 [Chromium 的 LPAC 文件访问说明](https://chromium.googlesource.com/chromium/src/+/refs/tags/158.0.8127.108/docs/design/sandbox.md#lpac-file-system-permissions)。

## 验证共享纹理

Windows 窗口需要 D3D12 和可获得焦点的用户桌面。`--cpu` 只切换网页帧的传输方式，Scoop UI 仍用 D3D12 绘制窗口。默认的共享纹理路径要求 Chromium 和 Scoop 使用同一适配器。正式部署前可在目标机器上执行以下命令，`CEF_ROOT` 指向完整的 Windows 补丁 SDK。

```powershell
$env:CEF_ROOT = (Resolve-Path ..\scoop-cef-support\.build\windows64\cef-deferred_minimal).Path
python scripts/test.py --require-deferred
python scripts/test_deferred_windows.py
```

- `SharedD3D12` 使用共享 NT 句柄在 D3D12 打开 CEF 的 D3D11 纹理。直接导入要求可供着色器采样且带有 `D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS`。此类纹理在命令列表完成后[自动回到 COMMON 状态](https://learn.microsoft.com/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12#state-decay-to-common)。`scoop.graphics` 在 GPU 读完后释放所有者，C++ 层才放弃对 CEF 帧的引用。
- 标准 SDK 的帧只在回调期间有效，`D3D12Copy` 在回调内完成一次私有纹理复制。无法直接导入的共享纹理也可走这条路径。`--require-deferred` 测试会拒绝主帧或弹层回退为复制或 CPU 像素。
- [独立测试](../../tests/deferred/platform/windows/producer.cpp)使用合成的 CEF 帧与真实 D3D11 纹理、D3D12 队列和 Skia。测试先阻塞消费队列，确认前三帧仍被保留且跳过的帧已归还。放行后验证 64 帧的回收、裁剪和最后一帧的像素。完整窗口测试另行检查真实 Chromium 的交付路径。
