# 本机听写插件：SenseVoiceSmall

## 选型与实测

| 方案 | 用在 Bestie 的取舍 |
| --- | --- |
| [FunAudioLLM SenseVoiceSmall](https://huggingface.co/FunAudioLLM/SenseVoiceSmall) + [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx) | **本版引入。** 用官方 sherpa-onnx 发布资产中的 INT8 导出。小语种范围含普通话、粤语、英语、日语与韩语；按句离线解码，不是逐字流式。原版模型约 234M 参数；本版两项模型文件合计约 240 MB。无需 Python 推理环境、GPU 或 VoiceStudio，便于单独停用。 |
| [Qwen3-ASR-0.6B](https://huggingface.co/Qwen/Qwen3-ASR-0.6B) | 官方提供了普通话、多语种及流式方案；[sherpa-onnx INT8 发布包](https://github.com/k2-fsa/sherpa-onnx/releases/tag/asr-models) 约 879 MB（压缩）。暂不作为默认，未实测；后续用真实授权语料评估专名、中英混说、句尾延迟和常驻内存。不要把上游基准与我们的合成样本混算。 |
| VoiceStudio Whisper Tiny / 中文流式 Sherpa 模型 | 保留为可选的兼容听写来源；不改变 VoiceStudio 的音色、朗读或设置。可手动选择已安装的 Paraformer / Zipformer 等。 |

Apple Silicon 本机对照：用系统 `say` 的普通话音色生成相同的 8 条短句，统一转换为 16 kHz 单声道 PCM。VoiceStudio Whisper Tiny 把「当前屏幕」转成「當前幕」，「先别关窗口」转成「先別關口」，「麦克风」转成「客風」；SenseVoice 在同批输入正确转写了这些词。SenseVoice 仍将「GitHub 上的 Bestie」识别为「jitthub上的bas迪」，不建议把这类专名交给语言模型静默猜测。合成抽查不能代表真实用户、口音、噪声或整体字错率。

另外用同一句合成语音经过 Bestie 的完整自动收尾和子进程协议，两轮分别用 **694 ms / 238 ms** 从本地句尾判定到最终转写（冷／热各一次，不含约 600 ms 人声句尾等待、回复或播报）。macOS 本机验证，Windows x64 已提供构建依赖选项但尚未跑 Windows 构建或真机验收。

## 构建、安装、停用和删除

```sh
cmake -S . -B build-desktop -DBESTIE_BUILD_DESKTOP=ON -DBESTIE_BUILD_SENSEVOICE=ON
cmake --build build-desktop --config Release
```

- macOS 构建可用上游 universal2 静态库；Windows x64 用 MSVC、Qt 与上游 C API DLL。构建选项默认关闭；开启后下载固定版本的 SDK、C 头文件和约 644 KB 的 Silero 人声检测模型并核对 SHA-256。较大的 SenseVoice 听写模型单独安装。没有 Silero 的构建不开放自动听写。
- 阅读 [FunASR 模型协议](https://github.com/modelscope/FunASR/blob/58830eca4012644aac0c3218c3ccc7d98f003fda/MODEL_LICENSE) 后，显式执行 `python3 scripts/install_sensevoice_model.py --accept-model-license`（Windows 可用 `py -3`）。约 163 MB 下载，安装后占约 240 MB；已有官方发布压缩包可传 `--archive`。模型与词表采用同一来源并分别校验，不解压示例录音、脚本或其他文件，不纳入仓库。SenseVoiceSmall 归功于 FunAudioLLM / Alibaba，ONNX 导出来自 sherpa-onnx；模型协议和 SDK 的 Apache-2.0 许可是两回事。
- 重新启动 Bestie，在「设置 → 插件」可查看 `SenseVoiceSmall 本机听写`。默认自动档在本机插件启用且模型、解码器可用时优先选择它。如果以前显式选了 Whisper 或其他 VoiceStudio 模型，仍保留该选择；在「设置 → 语音 → 听写模型」选择「自动」或「SenseVoiceSmall」。
- 在插件页停用只撤销正在进行的听写和子进程，不擦除聊天记录、模型文件或 VoiceStudio 设置。需要释放磁盘时先退出 Bestie，再用 `python3 scripts/install_sensevoice_model.py --remove`；只移除本插件的两个模型文件。重新安装可再次执行安装命令。

## 接口与边界

`asr.v1` 独立作用域，与 VoiceStudio 的 `tts.v1` 无强依赖。宿主负责麦克风，并由[本机 Silero VAD](realtime-voice.md) 判断起说和句尾；SenseVoice 只接收本轮有长度上限的 PCM，在私有 stdin/stdout 管道上返回一份最终转写。它不会读取对话历史、不联网、不写录音，也不能发起工具调用。没有通用进程入口：只启动 Bestie 随附的固定解码器，不运行用户导入的压缩包代码。首次启动校验权重；空闲、退出、主动停止或停用时关闭子进程，迟到的结果不可发布。自动模式只在**选择会话来源时**判断可用性，失败不把录音重送到别的引擎。语音没听清仍可重新说或改打字；转写不会被当作工具确认。

合成语音可用 16 kHz、单声道、signed 16-bit 小端原始 PCM 跑 `bestie_starter_tests --live-sensevoice-turns <synthetic.pcm> <model-dir>`，连续两轮，不开麦、不启动 Codex、不连接 VoiceStudio。正常 CTest 不需要模型；覆盖损坏模型拒绝、停用后票据失效以及取消时丢弃迟到结果等。
