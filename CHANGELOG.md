# 更新日志

本文档记录基于 **2Box 2.1.3** 源码的本地定制改动（构建配置、界面调整与新功能）。

## 2026-11-30

### 新增

#### 1. 监控墙功能
- 右侧功能栏新增 **「监控」** 按钮，点击打开独立的监控窗口；再次点击可激活已打开的窗口。
- 监控窗口内为 **5×2 监控墙**，最多显示 10 个环境，每个格子显示该环境内的一个可见顶层窗口画面，并标注环境编号与名称。
- 格子固定 **4:3**（320×240 基准），窗口尺寸按当前显示器工作区与 DPI 自适应计算并居中，超出屏幕时等比缩小，不再固定为 1600×900。
- **每个有内容的格子启动独立抓图线程**（`std::jthread`），约 **25fps**（40ms 间隔）；每条线程复用 GDI 的屏幕 DC／缩放 DC／位图（`CaptureContext`），仅在窗口尺寸变化时重建，避免每帧创建销毁 GDI 对象。
- 抓图与重绘解耦：500ms 低频同步环境与线程映射，30ms 高频检查新帧，仅在新帧到达时请求重绘，避免空转。
- **单击格子暂停／恢复监控**（仅对有内容的格子生效）：暂停时线程停止抓图、冻结最后一帧，格子覆盖半透明黑层并显示居中的白色 **「已暂停」**；再次单击恢复。
- 关闭监控窗口时统一请求停止并回收全部抓图线程，不会退出主程序。
- 截图使用 `PrintWindow(PW_RENDERFULLCONTENT)`，失败时回退到屏幕 `BitBlt`；画面按原始比例居中显示（letterbox，不拉伸变形）。

#### 2. 内置默认背景图
- 将 `background.jpg` 作为 RCDATA 资源（`IDR_DEFAULT_BACKGROUND = 104`）嵌入 exe。
- 新增从资源内存用 WIC 解码 JPEG 的逻辑，`set_default_app_background_image()` 不依赖外部图片文件。
- 首次运行、设置项为内置背景，或原自定义背景文件缺失/损坏时，自动加载内嵌默认图。
- 用户主动点击「清除背景」后保持无背景，不会被默认图覆盖；已有自定义背景不受影响。

### 改进

#### 1. 窗口尺寸固定
- 主窗口与监控窗口改用 `WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX` 样式，禁止拖拽边框缩放与最大化。
- `WindowBase` 新增 `lockCurrentSizeAsFixed()` 与 `WM_GETMINMAXINFO` 处理，把最小／最大跟踪尺寸锁定为各自计算出的尺寸，系统「贴靠」（拖到屏幕边缘）也无法改变窗口大小。
- 保留标题栏、最小化、关闭按钮与拖动移动功能。

#### 2. 界面文字颜色
- 右侧「用户须知」「使用事项」标题与正文：由黑色改为 **深红 `0xd32f2f`**。
- 左侧环境卡片「编号：N」：由灰色改为 **白色 `0xffffff`**。
- 左侧环境卡片「进程数量：」标签与数值：由灰色／蓝色改为 **白色 `0xffffff`**。

#### 3. 弹窗标题
- 「2Box已经运行」弹窗标题由写死的 `L"2Box"` 改为跟随 `MainApp::appName`（当前为 **MHDK**），与其他弹窗统一。

### 修复

#### 1. Release 版启动弹窗「failed to find resource」
- `2Box.vcxproj`：将 `res\embed_dll.rc` 从 `<None>` 改为 `<ResourceCompile>`，使 MemoryDll32/64 真正嵌入 exe。
- `res\embed_dll.rc`：添加 `#include "resource.h"`，让 `IDR_MEM_DLL_32/64` 解析为数值资源 ID **102/103**，与代码中的 `MAKEINTRESOURCEW` 匹配（此前 rc.exe 将其当成字符串资源名）。
- `2Box.vcxproj`：在所有 `ResourceCompile` 的附加包含目录末尾追加 `$(ProjectDir)res\`，解决 rc.exe 找不到 `resource.h` 的 RC2188 错误。

#### 2. 监控窗口编译错误 C2039
- `IDWriteTextFormat` 接口没有 `Clone` 方法；「已暂停」的居中文本格式改为用 `app().dWriteFactory()->CreateTextFormat()` 直接创建（Segoe UI / SemiBold / 16f），避免编译失败。

### 变更文件清单

**新增**
- `2Box/res/background.jpg`
- `2Box/ui/monitor/UI.MonitorWindow.ixx`
- `2Box/ui/monitor/UI.MonitorWindow.cpp`

**修改**
- `2Box/2Box.vcxproj`、`2Box/2Box.vcxproj.filters`
- `2Box/res/resource.h`、`2Box/res/2Box.rc`、`2Box/res/embed_dll.rc`
- `2Box/biz/rpc/RpcServer.cpp`
- `2Box/ui/core/UI.Core.ixx`、`2Box/ui/core/UI.Core-Background.cpp`、`2Box/ui/core/UI.Core-WindowBase.cpp`
- `2Box/ui/UI.MainWindow.cpp`
- `2Box/ui/control/biz_ctrl/UI.FeaturesArea.ixx`、`UI.FeaturesArea.cpp`
- `2Box/ui/control/biz_ctrl/UI.RightContent.cpp`
- `2Box/ui/control/biz_ctrl/UI.EnvBoxCard.cpp`

### 已知事项
- 环境卡片底色本身为白色／浅蓝白，改为白色的「进程数量」「编号」在默认卡片上对比度较低，仅在深色背景或选中态下清晰。
- 监控墙每个环境只显示一个可见顶层窗口；使用特殊渲染方式的窗口（游戏、硬件加速覆盖层、受保护窗口）可能无法被 `PrintWindow` 正确捕获。
- 编译需在 Visual Studio 2022 中手动执行 **Release | x64 → 生成 → 重新生成解决方案**。
