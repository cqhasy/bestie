# Bestie

Bestie 是一个面向 macOS 和 Windows、可组装的 AI 桌面助手。语音对话是默认插件组合的基础能力；外观、运行层（包括 Harness 本身）和持久层的所有产品实现都由插件提供，线上平台用于分享插件。要求低开销常驻，并保留两端的原生桌面交互能力。已验证的原型「阿角语音」跑通了本机语音、Codex 回复、本地回退和跨重启记忆。

当前已实现 C++20 插件管理原型：本地 `.bestie-plugin` ZIP 导入、事务切换装配、依赖检查和卸载。不会自动启用、不解包到磁盘，也不运行归档代码。另有仅供宿主可信适配使用的运行期作用域原型，验证关闭调用入口、拒绝过期回传、以及释放已登记的资源。可信工作进程监督已用合成程序验证超时终止、异常退出与撤销；未开放第三方执行。使用 `-DBESTIE_BUILD_DESKTOP=ON` 可构建[第一批内置插件与桌面试用版](docs/starter-plugins.md)。

```sh
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

需要 CMake 3.24+、C++20 编译器、带 JSON 支持的 SQLite 3.38+ 和带 ZIP/Deflate 支持的 libarchive 3.8+。依赖不在默认搜索目录时，用 `-DCMAKE_PREFIX_PATH=<依赖安装路径>` 指定。macOS 上使用 `build/bestie-pluginctl <宿主管理数据库路径> list` 查看原型；Windows 等待构建验证。包库应位于宿主私有的本机目录。同一包库一次只允许一个 Bestie 会话打开；CLI 遇到占用返回退出码 `3`，不用手动删 `.bestie-lock` 文件。若有 Python 3，CTest 也会运行进程强制终止与恢复测试。CLI 的 `configure` 接收**完整**装配，不是增量添加。可以用 Python 标准库打包一个合成描述符试用安装和卸载：

```sh
work="$(mktemp -d)"
python3 - "$work/example.bestie-plugin" <<'PYZIP'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as package:
    package.write("examples/descriptors/local-store.json", "manifest.json")
PYZIP
build/bestie-pluginctl "$work/host.db" install "$work/example.bestie-plugin"
build/bestie-pluginctl "$work/host.db" list
build/bestie-pluginctl "$work/host.db" uninstall bestie.example-local-store 1.0.0
build/bestie-pluginctl "$work/host.db" compact
```

开发文档：

- [设计思路与总则](docs/design-principles.md)：产品定位、「一切皆插件」和首个验证里程碑。
- [实现架构与插件契约](docs/implementation-architecture.md)：代码布局、接口、dsh 借鉴、无副作用保证与实现进度。
- [插件架构与生命周期](docs/plugin-architecture.md)：持久层、运行层、分享平台、权限及磁盘配额。
- [插件安装、换装与卸载](docs/plugin-management.md)：统一包规范、跨层组合、依赖、更新回滚和空间回收。
- [外观包与动作接口草案](docs/appearance-package.md)：外观标准、导入校验、部件替换及 AI 动作。
- [桌宠交互：竞品调研与首版产品规范](docs/desktop-pet-interaction.md)：就近对话、手势、角色专属动作和双端验收。
- [跨平台桌面技术选型](docs/desktop-stack.md)：推荐技术栈、两端原生适配和真机验证计划。
- [本机听写插件](docs/local-asr.md)：SenseVoiceSmall 与旧方案的对照、安装、停用与空间回收。
- [原型交接与踩坑记录](docs/prototype-handoff.md)：已跑通的源码路径、各模块入口和回归用例。涉及对话、语音、离线回退或记忆的改动，开发前先读这一份。
