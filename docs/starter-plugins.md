# Bestie 第一批内置插件

这是桌宠形态的试用版，不是第三方 SDK。宿主把仓库内经过编译的实现匹配到固定的插件 ID、版本和贡献项；导入同接口的陌生资源包不会自动加载其代码。首次启动装配下表插件；随后保留已有装配，主动停用后不会在重启时偷偷恢复。

| 槽位 | 内置插件 | 当前实现 |
| --- | --- | --- |
| `store` | `bestie.builtin-json-store` | `records.json`，最近 40 轮、最多 256 KiB；复制数据后原子提交。文件格式错误时保留原件。截图回合不写入。 |
| `codex` | `bestie.builtin-codex-bridge` | 单一 Codex App Server 接入，不另做模型、记忆、上下文或工具插件。读取用户选定的本机 CLI 配置；勾选才附最近三轮的截断片段。已确认的正文增量按整句交给语音，不等整轮完成；阶段未知的正文到回合成功后才使用。本轮绑定看屏插件时，按白名单注册一个 `bestie_observe_screen` 动态工具；不自动暴露所有安装项。Computer Use、shell、hooks、继承的插件和 MCP 仍禁用；不改本机 Codex 配置。 |
| `offline` | `bestie.builtin-local-llama` | 可选的真正本机回复；引用已安装的 `llama-server` 和 GGUF，在回环地址启动、按需加载。普通 Codex 回合在正文送给 TTS 之前失败时才回退。截图回合不回退。不复制阿角数据或模型。 |
| `voice` | `bestie.builtin-voicestudio` | 通过 `127.0.0.1:3900` 连接本机 VoiceStudio，不经 MCP。启动时读取本机音色，可刷新、试听并保存选择。点击「语音对话」后开麦，检测到讲话就通过本机 16 kHz PCM WebSocket 流式识别；停顿后送转写给已授权的回复方。Codex 和本地模型边生成边按整句送到 VoiceStudio，PCM 分块播放。不在逗号切句，保留跨增量的句尾引号。停止会取消合成并丢弃待播 PCM。 |
| `sensevoice` | `bestie.builtin-sensevoice-asr` | 独立 ASR，按句本机解码，不依赖 VoiceStudio。可单独停用；权重另装，不随 App 下载。参见[本机听写插件](local-asr.md)。 |
| `screen` | `bestie.builtin-screen-preview` | 明确选择显示器后截图一次，先本机预览。默认不发送；单独确认后只提交一张缩放过的 JPEG。手动发起的截图问答不附历史；在聊天中由模型发起时，用户已勾选的文本历史可能已提交给提供商。两种截图回合都不写入 Bestie 的持久层，不自动切换回复模型。系统不给权限时不尝试绕过。 |
| `computer` | `bestie.builtin-computer-handoff` | macOS 尝试打开官方 ChatGPT/Codex 桌面应用，否则打开官方说明；由用户在官方客户端另行发起及授权。**不是 Bestie 内的 Computer Use 执行器**，不传聊天、截图或指令。 |
| `avatar` / `motion` | `bestie.builtin-avatar-lan` / `bestie.builtin-avatar-motion` | 女性半身形象「岚」：墨绿色短发、薄荷色外套、金色叶形发饰。矢量层按头部及肩肘关节变换，带眨眼、视线和开口参数；不是逐帧贴图。按钮或 `/挥手` 走本机动作；Codex 可建议白名单内动作，不能控制真实桌面。语音动作按播放状态驱动，不是精确音素口型。 |

## 构建并启动

在包管理原型已有依赖上安装 Qt 6.8+ 的 Core、Gui、Widgets、Network、Multimedia、WebSockets 模块。独立安装各 Qt 模块时，可用 `QT_ADDITIONAL_PACKAGES_PREFIX_PATH` 指定额外模块前缀。

```sh
cmake -S . -B build-desktop -DBESTIE_BUILD_DESKTOP=ON -DBESTIE_BUILD_SENSEVOICE=ON
cmake --build build-desktop --config Debug
ctest --test-dir build-desktop -C Debug --output-on-failure
```

`BESTIE_BUILD_SENSEVOICE` 启用本机人声检测和 SenseVoice 解码器；不启用时保留文字和朗读，但不使用旧音量门槛开启自动听写。macOS 只从仓库的 `build-desktop` 生成 `bestie-desktop.app`，更新原位覆盖；打开这一个 App。`build-desktop-noasr` 等其他构建目录只输出测试用可执行文件，不注册到系统应用列表。不要用 `.app` 文件保存中间版本。Windows 必须另行构建和验证。

启动后只显示透明浮窗里的「岚」。单击角色打开独立对话窗，拖动可移动；右键有「设置」「插件」「隐藏角色」，菜单栏图标可恢复角色和退出。设置项分为「通用」「插件」「语音」。插件页读取真实安装记录，可停用／启用内置插件，或导入／移除未绑定的本地包。当前外部包只登记，不会执行；停用不会删除已有数据，停用外观前会提示同时停用的动作插件。

1. 打开本机 VoiceStudio，点「刷新」，选已保存音色，再点「试听」。不需要手填 ID。选择会保留到下次启动。
2. **Codex**：程序会尝试定位 CLI（包括常见的 macOS ChatGPT 安装位置）。选「Codex · CLI 配置」并确认数据去向后发送文字；历史默认不附带。
3. **真正离线**：点「使用阿角的离线模型…」选已有的「阿角语音.app」，或分别选择可信的 `llama-server` 和 GGUF，再选「仅本机」。不会运行阿角 App，也不复制权重。只有本机模型已配置时，Codex 前置失败才会转「本地备用」。
4. **语音对话**：点一次「语音对话」，在「正在听」时直接讲话。停顿后自动发送，播完自动继续听；点击「结束语音」或「停止」结束会话。当前播报时不开麦，避免外放回授；不支持用说话抢话。开麦前可在「设置 → 语音 → 听写模型」查看、切换本机识别模型；自动模式优先选择已启用、配齐模型的 SenseVoiceSmall；否则回到 VoiceStudio 中已安装的中文或中英模型，再到 Whisper Tiny。模型由用户安装，Bestie 不自动下载。首次使用由系统请求麦克风权限；没有弹窗时可在「设置 → 语音」打开系统设置。详见[连续语音方案](realtime-voice.md)。
5. **看屏幕**：Codex 模式下可直接问「看看我现在的屏幕，上面是什么？」。启用看屏插件时，模型可以发起一次只读请求：先选显示器并在本机预览，再单独同意发送。拒绝、取消、超时或停用插件不会发送。仅本机模式不向模型发送截图。也可用「更多 → 看屏幕 · 本机预览」手动检查。先选定屏幕才请求屏幕录制权限；若缺少权限，可从 Bestie 的提示打开「隐私与安全性 → 屏幕与系统音频录制」，开启 Bestie 后按系统提示重启。普通对话及语音播放不请求这项权限。Computer Use 外部交接的权限由官方客户端另行请求。

## 验收与边界

- 自动化用合成 JSON、模拟 JSONL 和离屏绘制回归：文件重读与保留上限、坏文件保留、禁止非白名单工具、正文去重、取消后的旧回调拒绝、工具调用的选择/预览/确认流程、拒绝及插件停用不传图片、角色动作映射。
- 角色是无边框透明 Qt 浮窗；配置与聊天不常驻。窗口设置为显示时不抢焦点，尚未验收透明像素逐点穿透、多显示器和 Windows 原生表现。可信 Codex 适配使用 Qt 子进程，关闭或停止时主动终止；它不是第三方沙箱。本地模型已用阿角 0.4 的现有权重完成合成文本测试；VoiceStudio 保存的音色列表及 WebSocket 听写已分别用实际服务和合成语音验证。真实麦克风、扬声器设备和 Windows 尚未验收。自动化验证了首句在模型回合完成前进入合成队列、正文增量和结束事件不重播，以及入队前后不同的回退行为。实际首声时延仍取决于提供商事件、分句和 VoiceStudio 引擎，没有整轮性能承诺。
- 本机 CLI `0.169.0-alpha.11.1` 已用动态工具完成合成蓝色图片问答；未采集或传送真实桌面。没有把外观动作或 Computer Use 交接扩展为通用桌面自动化。
- 代码对照：[Codex App Server](https://developers.openai.com/codex/app-server/)、[官方 Computer Use 设置及授权](https://learn.chatgpt.com/docs/computer-use)、[VoiceStudio 本地音频接口](https://github.com/debpalash/VoiceStudio/blob/main/docs/agentic-voice.md)。

macOS 构建默认对组装后的 `.app` 做 ad-hoc 签名并验证整包；可通过 `BESTIE_MACOS_SIGNING_IDENTITY` 选用固定签名身份。开发构建的系统权限可能需要随新构建重新确认。自动化覆盖签名和未授权时的设置入口，不会主动请求或修改真实设备权限。
