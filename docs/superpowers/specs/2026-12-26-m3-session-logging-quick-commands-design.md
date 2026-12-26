# M3 会话日志与快捷命令

2026-12-26 · 设计评审稿 · 源码核对基线 `ba2e41006`

**首版建议**　用户在窗格 A 手动开始记录，切到 B 后 A 仍继续写自己的文件。用户在 B 选中快捷命令，只在 B 填入一行文字，由用户检查后自行按回车。两个功能互相独立，填入命令不会开始记录。

本阶段的目标是按窗格记录输出、复用已有命令片段，并验证窗格隔离和防误操作。手动启停、只填入及下列具体默认值是本次建议，尚未获得产品确认。验收表描述实现后应观察到的结果。

| 选择 | 首版取舍 | 原因 |
| --- | --- | --- |
| 日志来源 | 订阅该连接的增量输出 | 定时导出滚动缓冲区会重复采集，也会漏掉被清屏或滚出历史的内容。包装整个连接还要转发输入和生命周期事件。 |
| 记录内容 | 默认 UTF-8 纯文本，每次开始可显式选“保留 ANSI” | 纯文本便于查阅。保留 ANSI 便于排查终端输出，但可能含隐藏控制数据，不能自动回放。 |
| 快捷命令 | 读现有片段，单独提供“填入”入口 | 直接复用播放动作会发送原始控制字符，还可能触发广播。另建命令库会使分组与设置分叉。 |

首版不做自动录制、键盘记录、历史回填、日志回放、跨窗格群发、自动回车、登录脚本或凭据填充。原有导出、命令片段播放、快捷键和手动广播保留各自行为。两项实现均放在现有终端应用内，不改 SSH/SFTP 认证、服务器配置或本地化资源文件。

## 1. 核对现有路径

| 源码入口 | 已有行为及设计影响 |
| --- | --- |
| [ITerminalConnection.idl](../../../src/cascadia/TerminalConnection/ITerminalConnection.idl) · [ConptyConnection.cpp](../../../src/cascadia/TerminalConnection/ConptyConnection.cpp) | `TerminalOutput(Char[])` 与 `WriteInput` 分开。ConPTY 在输出线程把流解码成 UTF-16 后触发事件。一次回调可能只有半行或半个转义序列。断开时 `_LastConPtyClientDisconnected` 先改状态，再输出退出提示。 |
| [ControlCore.cpp](../../../src/cascadia/TerminalControl/ControlCore.cpp) · [TabManagement.cpp](../../../src/cascadia/TerminalApp/TabManagement.cpp) | `ControlCore::Connection` 已订阅事件，`_connectionOutputHandler` 写入终端。现有导出调用 `ReadEntireBuffer()` 拍一次快照。日志并行订阅，保留原渲染、响应和导出路径。撤销订阅后仍可能有在途回调。 |
| [TerminalPaneContent.cpp](../../../src/cascadia/TerminalApp/TerminalPaneContent.cpp) · [TerminalPage.cpp](../../../src/cascadia/TerminalApp/TerminalPage.cpp) | `Close` 会先移除控件事件。`_restartPaneConnection` 可在同一控件上替换连接。`_DetachPaneFromWindow` 可分离控件。只用焦点、窗格编号、标题或会话 GUID 区分记录均不可靠。 |
| [defaults.json](../../../src/cascadia/TerminalSettingsModel/defaults.json) · [SnippetsPaneContent.cpp](../../../src/cascadia/TerminalApp/SnippetsPaneContent.cpp) · [ActionMap.cpp](../../../src/cascadia/TerminalSettingsModel/ActionMap.cpp) | `Terminal.OpenSnippetsPane` 已能打开片段窗格。`FilterToSnippets({}, {})` 从动作表递归保留有 `sendInput` 叶子的分组。第一个参数非空会添加 DEL，第二个非空会查找目录及其父目录中的 `.wt.json`。快捷命令维持两个空参数。 |
| [SnippetsPaneContent.h](../../../src/cascadia/TerminalApp/SnippetsPaneContent.h) · [AppActionHandlers.cpp](../../../src/cascadia/TerminalApp/AppActionHandlers.cpp) | `FilteredTask::Input` 把控制字符转成可见符号。实际值来自 `SendInputArgs::Input()`。原播放按钮和叶节点 Enter/Space 经 `_runCommand` 派发给最近的终端，`_HandleSendInput` 按 Raw 写入。`_HandleSaveSnippet` 已有保存能力。 |
| [TermControl.cpp](../../../src/cascadia/TerminalControl/TermControl.cpp) · [Tab.cpp](../../../src/cascadia/TerminalApp/Tab.cpp) · [Pane.cpp](../../../src/cascadia/TerminalApp/Pane.cpp) | `WriteInputString` 在有监听器时异步发出 `StringSent`。开启广播后，标签页通过 `BroadcastString` 转发给其他可写终端。`WriteInputStringWithoutBroadcast` 直接走控件输入路径，不触发这次转发。 |

## 2. 会话日志

### 用户操作与范围

在终端窗格菜单提供“开始记录”和“停止记录”，以打开菜单的终端为目标。开始前展示目标窗格、保存目录、格式和明文风险，默认取消。用户明确选择“开始”且成功建文件并绑定事件后才显示“记录中”。手动停止后显示文件位置并提供“打开日志文件夹”。记录标记跟随对应窗格，侧栏收起时仍可见。重复点击不创建第二个记录器。

两项功能的首版目标均限定为直接使用 `ConptyConnection` 的终端窗格，覆盖本地 shell 和通过 `ssh.exe` 运行的终端。只读终端允许记录，禁止填入。设置页、片段页、图形 SFTP 和调试镜像均不可选。终端内的交互式程序按连接处理，不按进程名或标题猜测当前程序。

调试时，[DebugTapConnection](../../../src/cascadia/TerminalApp/DebugTapConnection.cpp) 会把输入转成输出显示，还会将镜像上的输入转发给配对终端。镜像和被包装的一端都可能是已连接的终端叶节点。两项功能均检查实际连接类型并排除这两个代理，不能只看窗格类型、连接状态或广播开关。

日志只接收开始到停止之间的 `TerminalOutput`。不订阅按键、粘贴或输入写入，不查询历史、凭据库、私钥或剪贴板。**程序回显的命令、主机信息和敏感输出仍可能写入明文文件。** 开始前明确提示这一点。日志不自动上传，错误提示和诊断只含操作、路径及错误类别，不复制正文。

### 文件和流

- 默认在 `CascadiaSettings::SettingsDirectory()` 的 `SessionLogs` 子目录新建文件。沿用[当前实例的目录解析](../../../src/cascadia/TerminalSettingsModel/FileUtils.cpp)，便携版也显示真实位置。文件名使用本地时间和每次新生成的 GUID，纯文本以 `.log` 结尾，保留 ANSI 以 `.ansi.log` 结尾。以 `CREATE_NEW` 打开，允许并发读取，冲突时报错，不截断、不追加已有文件，不使用远端标题、主机名或命令拼路径。
- 两种模式均按事件顺序写 UTF-8 无 BOM，保留正文中的 CR、LF、TAB。每份日志独立维护解析和编码状态，可参考[有状态的 UTF-16 转码](../../../src/inc/til/u8u16convert.h)保留跨块代理对，孤立代理项用 U+FFFD。保留 ANSI 时其余字符也原样转码，包括控制序列及其载荷。数据源已经解码，无法恢复原始网络字节。
- 纯文本保留可打印文字，过滤 ESC、CSI、OSC、DCS、SOS、PM、APC 及其控制载荷，识别 C1 形式和跨块终止符。OSC 支持 BEL 或 ST 终止，其他控制串以 ST 结束。除上述三个保留字符外的 C0、DEL、C1 丢弃。控制串逐字符跳过，不累计载荷，停录时丢弃未完成的控制序列。以首个接收块为解析起点，开始前已发出的序列头无法追溯。进度条、退格和全屏重绘可能留下多段文字，日志不重演屏幕，也不保证脱敏。

### 所有权与停止边界

1. 每个 `TerminalPaneContent` 持有自己的记录状态，绑定 `TermControl.ContentId`、实际连接对象和本次记录编号。`_PopulateContextMenu` 捕获来源控件，确认和异步建文件返回时重新检查选中标签、所属窗口、窗格内容、控件及连接仍相同。禁止改投当前焦点。订阅 `StateChanged` 和 `TerminalOutput` 后复查连接仍为 `Connected` 才接收。中途失效即撤销订阅，清理本次新建的空文件。不同窗格可同时记录，后台窗格不因失焦停写。
2. 事件处理器只持有本次状态的弱引用。回调按长度复制借用的字符视图到有界队列，在同一短临界区判定记录编号、是否接收和顺序。每个窗格独立串行消费，回调不等磁盘、不访问 XAML、不向连接抛出异常。建议每窗格队列上限为 4 MiB（2,097,152 个 UTF-16 码元），不计正在写入的一批。后台合批，正常本地磁盘上新输出应在 3 秒内可读。
3. 手动停止、收到 `Closing/Closed/Failed`、关闭窗格、换连接或跨窗口分离时，先停止接收，再撤销订阅，按序写完已接收的块、刷新并关闭文件。以停止接收为界，在途回调若尚未入队则忽略，包含可能晚到的连接退出提示。重复停止无副作用。停止完成后才允许再次开始。拆分、复制、重连、恢复布局和移入新窗口都不自动开启记录。
4. 建文件、写入、刷新失败或队列超限时，仅停止该份日志，明确区分“未开始”和“文件不完整”。超限不接收越界块，尽力排空已入队内容。保留已写部分，允许手动重新开始。通知切回 UI 线程并检查记录编号，过期通知不得覆盖新状态。
5. [AppHost](../../../src/cascadia/WindowsTerminal/AppHost.cpp) 的退出全部窗口路径会投递退出消息，[WindowEmperor](../../../src/cascadia/WindowsTerminal/WindowEmperor.cpp) 在消息循环后调用 `TerminateProcess`。普通关窗、关闭最后标签和退出全部窗口都要在终止前协调排空，包括已关闭窗格仍在写的队列。不能仅依赖析构。取消关闭继续原记录。强杀、断电或系统强制结束可能丢失尾部。

## 3. 快捷命令

### 从片段到预览

在连接侧栏提供“快捷命令”入口，与原片段窗格的播放入口区分。读当前设置中的 `ActionMap.FilterToSnippets({}, {})`，沿用已有的嵌套组和显示名。支持按名称和分组路径筛选，同名项显示完整路径，选择绑定到具体叶节点。分组只展开或折叠。没有片段时提示如何在现有设置中添加 `sendInput`。不另存命令、不自动导入项目文件，也不把当前命令行、历史或连接凭据作为输入。

选择叶子只显示目标、完整内容和“填入”按钮。对可填入项用可滚动的纯文本展示全文。无效项提示禁用原因，预览时将控制字符可视化，超长项可只报长度限制。打开、搜索、选择、双击列表、收起、Esc 和设置重载均写入零次。搜索变化或重载时清除旧选择，丢弃迟到的异步结果。保留原设置中的无效片段，不在后台修改或删除。

### 填入条件

1. **只接受一行。** 从 `SendInputArgs::Input()` 取原始字符串，按显式长度检查。长度为 1 至 4096 个 UTF-16 码元，至少一个非空白字符。拒绝孤立代理项、C0（含 NUL、TAB、CR、LF、ESC）、DEL、C1、U+2028/U+2029，以及双向控制字符 U+061C、U+200E–U+200F、U+202A–U+202E、U+2066–U+2069。含尾随回车也整条拒绝，不截短、不静默清洗。保留合法前后空格、中文、表情、引号和管道符。
2. **只写已预览的目标。** 打开时从当前窗口的选中标签取 `GetActivePane()->GetTerminalControl()`，逐层判空。仅当活动叶直接绑定可写、已连接的 `ConptyConnection` 时展示预览，用编号和名称区分同名窗格。侧栏取得键盘焦点不改变该目标。切换标签、活动窗格或窗口，连接替换、目标关闭、变为只读、断开或设置版本变化均使原预览失效。即使切回也须重新选择。禁止回退到最近活动控件、连接列表选中项或另一窗口。
3. **隔离广播。** 标签页已打开输入广播时禁用填入并提示先关闭，避免用户随后按回车时影响其他窗格。广播开关发生变化即作废旧预览。不要替用户切换广播状态。执行写入前在 UI 线程再次核对标签、活动窗格、控件、同一个直连的 `ConptyConnection`、`Connected`、可写状态、广播状态和片段原文。失效时零写入并明确提示。
4. **一次激活只写一次。** 只有明确激活“填入”按钮才调用目标的 `WriteInputStringWithoutBroadcast(text, WriteInputStringType::Raw)`，直接写入校验过的原文。键盘激活时消费 Enter/Space 事件，等对应键释放再提交填入请求，防止长按重复和按键穿透。等待期间若目标变化，取消写入和焦点恢复。成功发出请求后清除选择，仅当目标仍有效才交还焦点。不得附加回车、退格、Ctrl+C 或粘贴包装，不经过通用动作派发，不调用 shell，不改剪贴板。

“填入”会立即把字符送给前台程序，已有命令行上的内容不会被清除。终端无法判定当前是空提示符、交互程序还是密码输入框。界面应提醒先核对目标和当前输入位置。这里保证不代按回车，无法保证任意前台程序都只在回车后响应。写入接口没有远端执行回执，失败时不重发。

## 4. 验收

用隔离的临时目录和合成片段测试。在同一标签建两个同名终端 A、B，另一个标签建 C。单元测试在目标检查之后的写入和输出订阅边界注入可控收发端，分别记录输入次数、完整码元和输出块。[现有 MockConnection](../../../src/cascadia/UnitTests_Control/MockConnection.h) 和 [EchoConnection](../../../src/cascadia/TerminalConnection/EchoConnection.cpp) 会回显输入，验证“不采集输入”时须另用不回显的测试收发端。界面验收使用真实 ConPTY，保留连接类型检查。检查写入次数前处理完异步 UI 事件，避免漏掉延迟广播。

| 编号 | 操作 | 通过条件 |
| --- | --- | --- |
| L1 | 启动、取消开始、输出旧标记，再只开 A。交错输出 A1/B1/C1，切换焦点、清屏，再输出 A2 | 取消不留文件。A 纯文本文件仅有 A1、A2，新块在 3 秒内可读，无历史和重复。 |
| L2 | A 与 B 同时开始，A 纯文本、B 保留 ANSI。拆分 CSI、OSC、DCS、ST、代理对和 CRLF，交错写入，停 A 后继续写 B | 文件不同，逐字节比对各自预期。A 只留正文及规定空白，B 保留控制序列。A 的迟到块和 B 的新块不进入 A。 |
| L3 | 同一控件重连，重复停止、重开、拆分、移窗、关窗格、关最后标签、退出全部窗口，再恢复布局 | 正常退出前已入队的尾标记完整，句柄释放。重开产生新文件，旧连接回调不污染新文件。没有自动续录。取消关闭后原记录继续。 |
| L4 | 注入路径冲突、目录不可写、写入或刷新失败、超限块、慢盘与停止竞态 | 不覆盖旧文件。失败仅提示一次、停止对应记录并允许重试。另一窗格继续写，渲染和输入仍响应。 |
| L5 | 不回显连接写入合成输入标记，再主动输出另一个标记。切换只读并检查调试镜像入口 | 只记录输出标记。只读不影响记录，调试镜像不能开始记录。 |
| Q1 | 配置多级分组、同名叶子、混合动作、目录片段和空集合，搜索、切换选择、重载设置 | 仅现有动作表的 `sendInput` 叶子可填入，组路径可区分，目录片段不导入，无片段有提示。浏览和失效选择均零写入。 |
| Q2 | 在 B 预览带空格及中文的单行，分别用鼠标、键盘和辅助功能激活。测试 4096 与 4097 码元边界 | 每次有效激活 B 恰收原文一次，A、C 为零。超长拒绝。没有额外回车或剪贴板变动。 |
| Q3 | 输入空白、末尾 CR/LF、多行、内嵌 NUL、TAB、ESC、DEL、C1、Unicode 分隔符、双向控制符和孤立代理项 | 每项均提示不可填入，所有连接零写入，原片段不变。 |
| Q4 | 预览后切换窗格再切回，切换标签、关闭、替换连接、置只读、开关广播，或按住填入键时切窗 | 旧预览无法写入任何窗格，松键不抢回焦点。关闭广播并重新选择后只写目标。原播放、快捷键、手动广播与缓冲区导出仍可用。 |
| Q5 | 分别选择非终端页、父节点及调试镜像。广播保持关闭，配对终端分别置为可写和只读。另测预览后换成调试代理 | 均不可填入，配对终端的底层连接收到零次写入。两种调试代理均无法开始记录。 |
| X1 | 在开发版开两个本地 shell。只录 A，向 B 填入一条输出唯一标记的无害命令，检查后手动回车 | 回车前命令仍可编辑，没有执行结果。回车后仅 B 输出结果，A 文件无 B 的内容。交换角色复测。 |

日志与命令分别运行针对性测试，再用 [TabTests.cpp](../../../src/cascadia/LocalTests_TerminalApp/TabTests.cpp) 一类的界面测试核对焦点、分屏和广播。最后以 `OpenConsole.slnx` 的 Debug|x64 配置构建（`/p:LinkIncremental=false`），在开发版实测 X1 和正常退出。验收记录保留构建版本、通过与失败数、未覆盖项和合成样例结果，不附真实会话内容。
