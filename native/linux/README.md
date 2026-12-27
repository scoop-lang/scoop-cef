# Linux x86-64

从仓库根目录执行下列命令。需要 Scoop、Python 3、CMake、Ninja、C++20、patchelf 与 glibc。Ubuntu 26.04 的构建和窗口运行依赖可用以下包准备。

```sh
sudo apt-get install build-essential cmake ninja-build pkg-config patchelf curl bzip2 \
  libgtk-4-dev libadwaita-1-dev libdbusmenu-glib-dev libfontconfig-dev \
  libfreetype-dev libx11-dev libxkbcommon-dev libegl-dev libgles-dev libdrm-dev \
  libvulkan-dev libnss3 libasound2t64 libgbm1 libcups2t64
python3 scripts/build.py all
```

单独构建命令行应用可用 `headless`。它以 Ozone headless 运行，不需要显示服务器。部署时复制整个 `.build/cef-headless` 或 `.build/cef-browser` 目录。C 入口通过 `dlopen` 从同目录加载 C++ 桥和 CEF，由 glibc 解析 Chromium 的动态库依赖。窗口应用保留系统 Vulkan loader，避免被 CEF 的可选副本覆盖。

## 沙箱和本地测试

以普通用户运行。默认启用 Chromium 沙箱。宿主需要允许应用创建非特权用户命名空间，或由管理员按 Chromium 的要求部署可用的沙箱助手。Ubuntu 的 AppArmor 策略可能限制前者。构建脚本不会提权、修改系统策略或设置 setuid 权限。

```sh
python3 scripts/test.py --headless
python3 scripts/test.py --cpu-only
```

若隔离的测试机缺少可用沙箱，仅对可信的本地自测命令设置 `SCOOP_CEF_NO_SANDBOX=1`。它仅与 `SCOOP_CEF_TEST=1` 同时生效，后者由测试脚本在启动用例时设置。不要带这两个变量访问外部页面。

没有桌面时可安装 `xvfb xauth openbox dbus-daemon` 后测试软件帧。Openbox 为测试窗口提供焦点。

```sh
env -u WAYLAND_DISPLAY SCOOP_WINDOW_BACKEND=x11 GTK_A11Y=none \
  xvfb-run -a -s '-screen 0 1366x900x24 -nolisten tcp' dbus-run-session -- \
  sh -ec 'openbox >/dev/null 2>&1 & sleep 1; python3 scripts/test.py --cpu-only'
```

## GPU 和帧归还

官方 SDK、`--cpu` 和 Linux 的自动或 Vulkan 渲染选择走 `Pixels`。补丁 SDK 配合 `SCOOP_RENDERER=gles` 请求共享帧。CEF 桥保留帧和文件描述符，复制平面描述，在当前 GLES 上下文中将 dma-buf 导入为 EGLImage 和 GL 纹理。Skia 只采样可见矩形。GPU 完成后 `NativeGpuImageOwner.release` 放掉导入引用。异线程回收的 GL 名称会在下一次导入或视图关闭时删除。只有视图关闭时才显式等待 GPU 完成。

部分 Intel GPU 在 Wayland 下会通过 CCS 压缩为 BGRA 的 dma-buf 增加一个辅助平面。Chromium 158 的 VideoFrame 要求 BGRA 只有一个平面，导致首帧创建失败。补丁版的 CEF 子进程在 Wayland 和 GLES 同时启用时默认设置 `INTEL_DEBUG=noccs`，让 Mesa Intel 驱动分配未压缩的 GPU 缓冲区。它保留用户已有的 `INTEL_DEBUG` 设置，不改动 Scoop 主进程。

严格测试需要可获焦的真实桌面、可访问的 DRM render node、CEF 和 GTK 可共享的 GPU，以及支持相应格式和 modifier 的 EGL 驱动。请在桌面终端中运行，保留会话的 `XDG_RUNTIME_DIR` 和 D-Bus 环境。Wayland 使用该会话的 `WAYLAND_DISPLAY`，X11 使用 `DISPLAY` 和必要的 `XAUTHORITY`。默认随 `WAYLAND_DISPLAY` 选择后端，也可以显式设置 `SCOOP_WINDOW_BACKEND=wayland` 或 `x11`。

```sh
export CEF_ROOT=../scoop-cef-support/.build/linux64/cef-deferred_minimal
SCOOP_RENDERER=gles python3 scripts/test.py --require-deferred
```

`scripts/test_linux_deferred.sh` 也可单独运行。它使用 Mesa 的 `EGL_MESA_image_dma_buf_export` 生成测试帧，经真实的桥、Scoop 和 Skia 绘制，检查 64 帧的回收计数、生产者 fence、裁剪和最终像素。此时无需启动 Chromium。若使用官方 SDK，脚本从 `SCOOP_CEF_SUPPORT_DIR`（默认 `../scoop-cef-support`）取补丁，只在临时目录加入测试用 C++ 声明。真实 CEF 的共享帧仍需上面的严格测试。
