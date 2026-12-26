# M3 快捷命令实现计划

目标是在连接侧栏选取已有片段，核对目标和完整内容后，向一个终端填入单行文本。此项独立于会话日志。

## 交互与边界

沿用 C++/WinRT、WinUI 和 `ActionMap.FilterToSnippets`。保留原有片段窗格、命令面板和快捷键语义。快捷命令只读全局设置中已有的 `sendInput`，支持嵌套分组。使用空命令行和空工作目录，避免添加退格或加载当前目录及父目录中的项目片段。无需另建命令库。

先选中可写的本地或 SSH 终端，在“连接 → 快捷命令”中按分组或名称查找片段。核对窗格编号、标题、分组路径和原文后点“填入”，需要执行时自行按回车。已有输入会保留。请先确认光标位于 shell 提示符处，交互式程序可能收到普通字符就立即响应。

可在开发版 settings.json 的 `actions` 中加入以下示例。

```json
{ "name": "诊断", "commands": [
    { "name": "当前目录", "command": { "action": "sendInput", "input": "pwd" } }
] }
```

## 实施和验收

- [x] 在 [QuickCommandTests.cpp](../../../src/cascadia/ut_app/QuickCommandTests.cpp) 覆盖单行、控制字符、Unicode 预览和按键释放。在 [TabTests.cpp](../../../src/cascadia/LocalTests_TerminalApp/TabTests.cpp) 用两个可观察输入的回显连接验证窗格隔离。
- [x] 在 [QuickCommands.h](../../../src/cascadia/TerminalApp/QuickCommands.h) 按显式长度检查 1 至 4096 个 UTF-16 码元。拒绝纯空白、控制序列、换行、双向控制字符及孤立代理项。保留合法前后空格和 Unicode 原文。
- [x] 从连接侧栏延迟打开对话框。[QuickCommands.cpp](../../../src/cascadia/TerminalApp/QuickCommands.cpp) 按原分组构建树，绑定叶节点，搜索或收起后清除旧选择。
- [x] 加载前监听广播、只读和目标变化。只接受直连 ConPTY 的活动终端叶节点。确认时固定片段，写入前复核原标签、窗格、控件、连接和设置。失效后在侧栏提示重新选择。
- [x] 等待激活键释放和排队的字符消息处理完毕，再关闭弹窗。取消优先。只调用一次 `WriteInputStringWithoutBroadcast(confirmedInput, WriteInputStringType::Raw)`。

## 回归方法

用 MSBuild 构建 `OpenConsole.slnx /p:Configuration=Debug /p:Platform=x64 /p:LinkIncremental=false`。定向测试在仓库根目录运行。

```powershell
bin/x64/Debug/te.exe bin/x64/Debug/UnitTests_TerminalApp/Terminal.App.Unit.Tests.dll '/name:*QuickCommand*'
bin/x64/Debug/te.exe bin/x64/Debug/TestHostApp/TerminalApp.LocalTests.dll '/name:*QuickCommand*'
```

按[设计稿的 Q1 至 Q5 和 X1](../specs/2026-12-26-m3-session-logging-quick-commands-design.md) 在隔离便携版创建两个同名窗格 A、B 和另一标签的 C。三个本地进程逐字符读取输入。选中 B，分别快速按下和松开 Enter、空格或 Esc，再长按并切换焦点。每次成功只允许 B 收到一次原文。对取消、广播、只读、重连、关闭、热重载和失效预览检查三个进程都无新增输入。

联动测试使用两个本地 `cmd.exe /d /q`。只录 A，向 B 填入 `echo QA_MARK_^RESULT`。检查回车前只有带脱字符的输入，另按回车后才有 `QA_MARK_RESULT`。停录并确认 A 文件不含此标记。交换 A、B 再测。

## 2026-12-26 本地验收

在开发分支基线 `7ffa7eb3c` 上完整构建 Debug x64 解决方案，包输出使用独立目录。另在本地 `main` 基线 `516a3b4cb` 上应用同一改动，复用未改动的依赖并重新编译 5 个相关项目。两次构建均成功。

| 验收范围 | 通过 | 失败 |
| --- | ---: | ---: |
| 开发分支 SettingsModel、TerminalCore、TerminalApp、Control 单元测试 | 317 | 0 |
| 独立 main 工作树 TerminalApp 单元测试复跑 | 55 | 0 |
| 独立 main 工作树 TerminalApp 原生界面测试 | 86 | 0 |
| 隔离便携版 ConPTY 端到端场景 | 19 | 0 |

- 同名片段按分组查找后，只有 B 收到含首尾空格的 14 个字符。12 轮快速交替确认和取消共填入 6 次，B 收到 84 个字符，没有多余的回车或 Esc。A、C 未收到输入。
- 开启广播、只读、切换窗格、切换标签、窗口失活、设置重载、重连和关闭窗格均使预览失效。父节点、非终端窗格和调试代理不能作为填入目标。
- 两个本地 shell 互换角色均通过 X1。另按回车前无执行结果，另一窗格的日志未出现命令标记，停录后两个文件的句柄均已释放。

便携版使用隔离的测试驱动、UI 自动化和合成按键。未连接远程 SSH 主机，未用实体鼠标手测，也未单独复测原有快捷键和缓冲区导出。构建与测试日志保留在本机 `obj/m3-quick-qa/`，未纳入版本控制。
