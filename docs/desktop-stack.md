# Bestie 跨平台桌面技术选型

**状态：推荐方案，待双端真机验证。** macOS 和 Windows 都是正式目标。第一批验证机建议用 Apple Silicon Mac 和 Windows 11 x64 PC，Windows 至少覆盖一台没有独显的机器。这是验证起点，不是对最低系统版本、Intel Mac 或 Windows ARM64 的支持承诺。

## 推荐：C++20 + Qt 6 Quick/QML + 两端原生适配

| 部分 | 选型与职责 |
| --- | --- |
| 共享宿主 | C++20 + CMake。共用插件注册、生命周期、权限、硬停止及回收机制；对话编排、回复来源与回退、记忆和产品存储由默认插件装配，不写进宿主或 QML。 |
| 界面和动画 | Qt Quick/QML 做角色渲染宿主、气泡和设置；骨骼或参数化角色格式由[外观适配](appearance-package.md)选择，不绑定桌面窗口实现。Qt Quick 默认在 macOS 使用 Metal、Windows 使用 Direct3D 11；这是可用的硬件渲染路径，不是低占用或高帧率的证明。 |
| 桌宠窗口 | macOS 用 Objective-C++ 接 AppKit，优先验证 `NSPanel` 的非激活行为；Windows 用 C++ 接 Win32，优先验证 `WS_EX_NOACTIVATE`、置顶及点击命中。平台层处理坐标、焦点、穿透和窗口生命周期。设置或输入窗口可以是独立的普通 Qt 窗口。 |
| 跨应用交互 | 作为独立、默认关闭的能力插件，macOS 用 Accessibility（`AXUIElement`），Windows 用 UI Automation。只共享具体的产品动作与错误语义，不做一套通用控件树抽象。先验用户指定的单一应用；拒绝权限、目标不暴露控件或被系统保护时返回明确状态，不尝试绕过。 |
| 回复与语音 | Codex App Server 用子进程标准输入输出接入，只负责正文；本地正文推理先评估 `llama.cpp`，不依赖 Mac 专用运行时。语音继续对接本机 VoiceStudio，不经 MCP；先用 Qt Multimedia 验证 PCM 播放与打断，不达标再在同一播放接口后替换为平台音频实现。 |

共享层只描述「显示桌宠」「设置交互区域」「打开输入」等产品行为，不接收 `HWND` 或 AppKit 对象。首个原型可以从 Qt 窗口加平台适配做起；**透明渲染和点击命中是两回事**，Qt 的命中遮罩也只是提供给窗口系统的提示，不能当作双端行为保证。如果某一端的 Qt 顶层窗口无法稳定实现透明区穿透与不抢焦点，就只把那一端的**桌宠浮窗宿主**换成原生窗口，不重写共享宿主、产品插件和设置页。

## 为什么不先选其他路线

- **Tauri / Electron**：如果做的主要是聊天页和设置页，可以考虑 Web 技术。Tauri 两端分别使用 WebView2 和 WKWebView；Bestie 主要风险却在长期存在的透明浮窗和原生窗口行为，采用 WebView 也仍要处理两端窗口细节，因此不把它放在桌宠主窗口的渲染路径上。这不是对框架内存或帧率的实测排名。
- **两套完全原生 UI**：如果 Qt 浮窗和原生宿主方案都无法满足验收，或 Qt 的许可与发行方式不合适，再选 macOS AppKit + Windows Win32，仍共用 C++ 插件宿主。代价是分别维护界面与动画。对外发行前核查所用 Qt 模块的 LGPL/GPL 或商业许可及分发义务。

## 先做两台真机上的小原型

1. **先验证最可能推翻选型的问题。** 只做一个带简单动画的透明角色、一个主动打开才聚焦的输入窗口。实测前台应用正在输入时出现或拖动桌宠不抢焦点、透明区域不挡点击、角色本体可交互，并检查全屏、混合 DPI 和跨屏拖动。若失败，先试原生浮窗宿主，不靠不断加平台条件分支掩盖问题。
2. **把壳的开销和推理的开销分开测。** 分别跑隐藏、静置、动画、同时本地推理和播放四种场景。记录 Bestie 与语音／模型进程各自及整体的 CPU、内存，另记动画帧时间 P95、冷／热首声和打断至静音 P95。若 VoiceStudio 必须连同自身界面进程常驻，也纳入整机开销；单测 Bestie 壳不能作为发布依据。先以 60 Hz 下交互动画接近 60 fps、内置或有线音频输出的打断至静音 P95 不超过 100 ms 作原型目标；空闲开销、首声等发布门槛在基准机测过后确定，不能把目标写成实测结果。
3. **验证真正的双端离线。** VoiceStudio 有 Windows 安装路径，但安装成功不代表指定引擎可边合成边出 PCM，也不代表能复用 Mac 端音色档案。分别验证本机听写、授权测试音色、首批 PCM 是否在合成结束前到达、打断和设备切换。Apple Silicon 上的 MLX 路径不是 Windows 依赖；优先实测 Windows CPU 可用的语音组合，再评估 GPU 加速。同一档音色或引擎在不同平台不可用时不要静默替换。两端都要验证预装资源后的断网对话及原有回退、去重与记忆规则。

## 本文选型范围

C++/Qt 是桌面宿主的推荐方案，不规定外置 Harness、可执行扩展或线上分享平台的技术栈。扩展运行方式要等双端权限隔离验证；产品分层与发布顺序见[插件架构与生命周期](plugin-architecture.md)。

### 参考资料

- Qt：[场景图默认渲染器](https://doc.qt.io/qt-6/qtquick-visualcanvas-scenegraph-renderer.html)、[QWindow](https://doc.qt.io/qt-6/qwindow.html#setMask)、[QAudioSink](https://doc.qt.io/qt-6/qaudiosink.html)、[开源发行义务](https://www.qt.io/development/open-source-lgpl-obligations)。
- Apple：[非激活面板](https://developer.apple.com/documentation/appkit/nswindow/stylemask-swift.struct/nonactivatingpanel)、[AXUIElement](https://developer.apple.com/documentation/applicationservices/axuielement_h)、[辅助功能授权检查](https://developer.apple.com/documentation/applicationservices/1460720-axisprocesstrusted)；Microsoft：[Win32 窗口样式](https://learn.microsoft.com/en-us/windows/win32/winmsg/extended-window-styles)、[UI Automation](https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-uiautomationoverview)。
- [Tauri 进程模型](https://v2.tauri.app/concept/process-model/)、[Codex App Server 协议](https://developers.openai.com/codex/app-server/)、[llama.cpp](https://github.com/ggml-org/llama.cpp)、VoiceStudio：[Windows 安装](https://github.com/debpalash/VoiceStudio/blob/main/docs/install/windows.md)、[语音流接口](https://github.com/debpalash/VoiceStudio/blob/main/docs/agentic-voice.md)。
