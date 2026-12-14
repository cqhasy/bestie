# 连续语音：低延迟与快速恢复

## 当前方案

用户点击一次「通话」才打开麦克风。通话中点击角色旁状态点，可静音、手动打断并继续听，或挂断；平时不显示字幕。收音、生成、播报分别受会话取消和插件生命周期约束；不会因为窗体打开、角色显示或上一轮被停止而隐式监听。

1. **起说和句尾**：用 Silero VAD 在本机按 32 ms 帧判断**是否有人声**，不再用音量决定是否开启一轮。起说要求超过人声概率门槛并持续约 128 ms，保留 320 ms 的预卷防止吞掉开头。确认起说前不启动听写、不连接 VoiceStudio；持续约 600 ms 未检测到人声后提交。SenseVoice 解码前去掉多余尾段，保留约 160 ms 的尾音余量。单段最多约 15 秒，空闲两分钟关麦。没有 VAD 的构建不开启自动听写，不静默退回音量门限。
2. **识别**：默认优先使用[独立 SenseVoiceSmall 插件](local-asr.md)，缓存本轮有上限的 PCM，到句尾才在本机子进程解码。使用兼容 VoiceStudio 听写时，起说即连接本机 VoiceStudio 转录 WebSocket；就绪后把 PCM 分块发送，不等录音完全结束。以本机句尾的 `input_audio.end` 和服务最终转录为准；partial 和中间片段不自动发给模型。设置里可查到实际选择的模型：未装或停用 SenseVoice 时，自动模式在 VoiceStudio 目录中优先选择已安装的 Paraformer Bilingual、Zipformer Bilingual 或 Zipformer 中文模型；都没有时使用 Whisper Tiny，不自动下载。语音回合额外标明输入是转写，不把听写错字硬改成某条命令；含义不明时请用户确认。只有用户同意提供商之后才会自动提交转写文字，原始录音不交给 Codex、不落盘。
3. **生成与朗读重叠**：沿用已确认正文增量 → 完整句子 → VoiceStudio PCM 的链路。播报期间不打开麦克风；模型回合已结束且播放排空后，约 80 ms 后重新开麦。电话入口需要启用 VoiceStudio 并选好音色，未配好时可改用打字。播放故障不会丢掉已收到的正文。
4. **恢复与取消**：没听清、连接异常或超时不提交空消息；最多自动重开监听两次（200 ms、500 ms），不重发旧录音。权限/许可错误直接停并提示。挂断、隐藏角色、切换模式或停用相关插件会清理录音、连接及待播放数据，旧回调无权恢复监听。

## 调研取舍

| 方案 | 选择与原因 |
| --- | --- |
| [Silero VAD](https://github.com/snakers4/silero-vad) + sherpa-onnx | 本版起说／句尾；本地 CPU 推理，约 644 KB 的固定 ONNX 模型，构建时按 SHA-256 校验，没说话不给识别器送音频。VAD 不是降噪，也不能区分用户、电视人声和身边正在说话的人。 |
| [VoiceStudio WebSocket](https://github.com/debpalash/VoiceStudio/blob/main/docs/agentic-voice.md) | 可继续用作兼容听写，但同样由 Bestie 先判断人声；不再由音量去触发。 |
| [WebRTC Audio Processing](https://webrtc.googlesource.com/src/+/refs/heads/main/api/audio/audio_processing.h)、[VoiceStudio 的 AEC 实现](https://github.com/debpalash/VoiceStudio/blob/main/backend/services/aec.py) | 后续做真正双工：给消回声模块提供实际播放的远端参考、匹配延迟，再在处理后的麦克风上做插话判断。没有回声消除时不开放外放抢话。可先暂停输出保留播放位置；确认为用户讲话才撤销旧轮，若是误打断则从暂停点恢复，不重复念已播内容。 |

发布前要在 macOS 与 Windows 上分别实测，说话停止 → ASR final、final → 首正文、首句 → 首个实际可听样本、播完 → 麦克风首个有效输入；用安静环境、说话声背景、不同扬声器音量和蓝牙设备对照。本地门限与重开间隔只是配置值，不等于实测性能。当前 CTest 验证合成杯碰声、键盘型脉冲、风噪和静音都不触发识别；macOS 带系统中文音色时，还会验证杯碰声后的短句和取消后不提交。另用新链路对同一句合成普通话连续完成两轮 SenseVoice 转写。真实房间、电视人声和 Windows 尚未验收。

### 本机识别检查

使用同一条普通话合成语音「你能看看我当前屏幕上显示了什么吗？」走 WebSocket，Whisper Tiny 返回「你能看看我當前幕上顯示了什麼嗎。」。这说明即使没有麦克风断句，也可能发生声学识别漏字。独立插件与原引擎的同源语音对照见[本机听写插件](local-asr.md)。不要把合成样本当成真实环境的识别率。
