# M4 界面质感改造 · 迭代开发方案

日期：2026-12-28
状态：待确认（仅方案，未动代码）
基线：`main` @ `5bdcacf74`

目标：把「朴素」的原生界面，改到接近 Tabby 的层次感和精致度，同时保留 Windows Terminal 的原生内核、性能与既有功能。

非目标：
- 不改终端渲染内核、不引入 WebView / 新 UI 框架。
- 不改 M0–M3 的功能行为（会话日志、快捷命令、SFTP、端口转发），只改呈现。
- 不改快捷键语义、不删既有 `AutomationProperties.Name`（自动化测试和屏幕阅读器依赖）。

---

## 0. 现状盘点（基于代码，不是感觉）

| 项 | 现状 | 问题 |
|---|---|---|
| `ConnectionSidebar.xaml` | 164 行，固定 `Width="280"` | 宽度写死；布局为「搜索 + 三段方按钮 + 裸 ListView + 四段方按钮」 |
| 连接列表 | `ListView` 无 `ItemTemplate`，`ConnectionSidebar.cpp::_filterConnections()` 用 `box_value(row.favorite ? L"★ " + row.label : row.label)` 压成纯字符串 | 没有图标、副标题、分组、悬停操作；想加必须先改数据模型 |
| 行数据 | `Row{ id, label, group, favorite, last }`（`ConnectionSidebar.h`） | 结构够用，但没暴露成可绑定对象 |
| 选中逻辑 | `SelectedIndex` ↔ `_connectionIds` 下标映射（cpp:46 / 67 / 186），双击靠 `IndexFromContainer` 反查（cpp:890） | 改分组或加头部行会使下标错位，必须改成按 id 查找 |
| 底部操作 | 「打开 / ☆ / 编辑 / 删除」四个等宽方按钮 | 文字按钮太密，缺少主次 |
| 工具面板 | `ToolPanel` 一个 `StackPanel` 平铺 20+ 个控件（凭证、端口转发、SFTP 混在一起） | 信息密度过载 |
| 标签栏 | `TabRowControl.xaml` 直接落 `mux:TabView`，走系统默认样式 | 标签无圆角高亮、无连接状态 |
| 主题底 | `App.xaml` 里 `TabViewBackground` 深 `#2e2e2e` / 浅 `#e8e8e8` / 高对比系统色 | 只有 1 个主题令牌可用，没有卡片/悬停/强调色令牌 |
| Mica | `WindowTheme.useMica` 已在 Settings.Model 定义，`AppHost.cpp:1008` 已消费 | 配置即可生效，无需改代码 |

补充（2026-12-28 复核，小G 提出）：列表项里的文字没有 `TextTrimming`，`Developer Command Prompt for VS 18` 这类长名在 280 宽下直接被裁掉而不是省略号 —— 这是「看着朴素」里最显眼的三个点之一（另两个：裸文本无图标、底部堆 6 个方按钮）。

关键结论：**光改 XAML 不够**，连接列表从纯字符串变成带图标的卡片，要先改数据填充方式；这一步是 M4 里唯一有真实代码风险的地方。

### 0.1 开工前的基线确认（必须先做）

- 确认体验版跑的是 `5bdcacf74` 及之后的构建：侧栏根 `Grid` 已挂 `TabViewBackground` + `BackgroundSizing="OuterBorderEdge"`（`ConnectionSidebar.xaml:8`），**用亮色壁纸截一张图**确认不透底。
- 之前那张透出热气球的截图是修复合入（14:29 / 14:39）之前的旧进程，**不能当作 M4 的基线**。
- 确认后再记录一张「M4 之前」的对照图，后面每轮都用同一张壁纸、同一主题截图对比。

---

## 1. 迭代拆分

### M4.0 · 主题配置基线（不重编，0.5 天）

目标：不加一行代码，先把观感抬一个台阶，并确定后续 XAML 用的颜色基准。

**范围纠正**：`useMica` 是**窗口背板**（`AppHost.cpp:1008` → `IslandWindow::UseMica` / `NonClientIslandWindow::UseMica`），只在内容透明的地方透出来。侧栏根 `Grid` 现在是实心 `TabViewBackground`，开 Mica **不会让侧栏变云母**，只会影响标题栏和标签行这一条区域。所以拆成两件事：

- **A. 标题栏 / 标签行**：`window.applicationTheme` + `tabRow.background` / `unfocusedBackground`，这一层可以吃 `useMica`（透出壁纸的地方才有云母）；`window.useMica` 单独作为一个开关验证降级（Win10、高对比下应回退纯色）。
- **B. 侧栏底色层次**：保持**不透明**，质感靠 M4.1 的分层色（底 + 卡片 + 悬停 + 选中 + 强调条）来出，不靠透明。不为了云母把侧栏改回透明 —— 那会重新踩 Win10/高对比降级和透底的坑。
- 另外试：`tab.background / unfocusedBackground`、`tab.showCloseButton`、`tab.iconStyle`、配色方案（Campbell / One Half Dark / 自定义）、`font.face: Cascadia Code`。
- 三套配置（深空蓝 / 现代黑 / 极简白）与对照截图输出到 `docs/superpowers/specs/assets/m4/` 下。
- 选中的一套写进便携版默认 `settings/settings.preferred.json` 作为 M4 默认外观。

交付：3 组配置 + 截图，确定默认主题。
验收：重启体验版即生效；浅色/深色/高对比三态截图；用**亮色壁纸**做透明对照截图（上一轮的教训）；确认开 Mica 后侧栏仍是实色、只有标签行/标题栏透出。

### M4.1 · 视觉令牌 + 侧栏壳层（0.5–1 天）

目标：把"颜色"从散落的字面量收敛成主题资源，并给侧栏换掉最外层骨架。

- **令牌直接并入 `App.xaml` 现有的 `ThemeDictionaries`**（`App.xaml:167-242`，三份的键名是 `Dark` / `Light` / `HighContrast`，不是 `Default`）。**不要新建 `M4ThemeResources.xaml`**：新建 XAML 必须在 `TerminalAppLib.vcxproj` 里加 `<Page Include>` 并走 `ms-resource:///Files/TerminalApp/...`，漏注册会让便携版运行期缺资源。并入 `App.xaml` 不用改工程文件，也复用现有的主题切换链路。
- 令牌建议（都放进上面三个 `ResourceDictionary` 里）：
  - `M4SidebarCardBackground` / `M4SidebarCardHover` / `M4SidebarCardSelected`
  - `M4SidebarAccentBar`（取 `SystemAccentColor`）
  - `M4SidebarGroupForeground`（分组标题，小号全大写）
  - `M4SidebarMutedForeground`（副标题 / 计数）
  - `M4SidebarDivider`
- 能派生的就派生（`StaticResource` 指向现有令牌），不新造颜色字面量。
- `HighContrast` 必须给系统色 —— `App.xaml` 里已有注释说明缺失 HC 会回退到 Light 值。
- **宽度与截断**：侧栏 280 → 300；长名称用 `TextTrimming="CharacterEllipsis"` + `ToolTipService.ToolTip` 显示全名，不再被硬裁。
- 侧栏宽度 280 → 300，`x:Name` 全部保持不变。
- 顶部标题行：标题 + 「12 个连接」计数 + 折叠按钮。

改动文件：`App.xaml`、`ConnectionSidebar.xaml`（不动 cpp）。
验收：三主题截图；无 `AutomationProperties.Name` 丢失；侧栏内所有现有按钮仍可 Tab 到达。

### M4.2 · 连接列表卡片化（核心，1.5–2 天）

目标：从"一列纯文本"变成"带图标、分层、有悬停操作"的列表。

数据侧（`ConnectionSidebar.h/.cpp`）：
- 新增可绑定条目类型（例如 `ConnectionItem`，仿 `CommandPaletteItems.h` 里 `ActionPaletteItem` 的 `implements<..., INotifyPropertyChanged>` 写法；新增类型要补进 `ConnectionSidebar.idl` 并重跑投影），字段：`Id / Label / Detail(group · ssh alias) / IsFavorite / IsSsh / Glyph`。
- `_filterConnections()` 改成填充 `IObservableVector<ConnectionItem>`（或 `IVector<ConnectionItem>` 后 `ItemsSource`）。
- **不再用 `IndexFromContainer` 反查 `_connectionIds`**（现在 cpp:890 就是这么干的）：模板化后 `ListViewItem.Content()` 就是 `ConnectionItem`，双击直接读 `item.Id`；`_selectedConnection()` 也从「读 `SelectedIndex` 再查 `_connectionIds`」改成「从 `SelectedItem` 取 `ConnectionItem.Id`」。`_connectionIds` 只保留作数据源与稳定排序用。
- 分组折叠：**首版不做**（放二期）。如果二期要做，标题行必须是不可选中的类型（`SelectionMode` 配合 `IsHitTestVisible=false` 的头部模板），避免方向键选中标题行、双击误触发打开。
- 同步检查：`_selectedGroup()` / `_filterConnections()` 的 `list.SelectedIndex(...)` 恢复选中要改成 `list.SelectedItem(...)` / 按 id 匹配后设。

视觉侧（`ConnectionSidebar.xaml`）：
- `ItemTemplate`：36px 高、`CornerRadius=6`、左 2px 强调条（选中/收藏时显示）、14px 图标（本地项目 `&#xE756;`，SSH `&#xE968;`，收藏 `&#xE735;`）、主标题 14px + `TextTrimming="CharacterEllipsis"`、副标题 12px 灰、右侧悬停才出现的图标按钮（打开 / 编辑 / 删除），带 `ToolTipService.ToolTip`。
- **WinUI 的 `DataTemplate` 没有 CSS 式 `:hover`**：行内按钮的显隐要自己在根元素挂 `PointerEntered` / `PointerExited`（用 `VisualStateManager` 的 `PointerOver` 态更稳），并在键盘焦点进入时同样显示（`GotFocus`/`LostFocus`），不要只靠鼠标。悬停按钮不抢键盘 Tab 顺序（默认 Tab 不可达，靠行选中后用底部/快捷键操作），保证不破坏现有键盘可达性。
- 悬停/选中/焦点三态都有；焦点态必须用系统焦点视觉（键盘用户）。
- 底部四按钮改为：主按钮「打开」保留 + 其余三个收成图标按钮（悬停展开）。
- 保留：搜索框过滤、分组筛选 Combo、最近过滤、双击/Enter 打开、拖入文件（现存 drop 处理）。

验收：
- 三主题截图（含高对比）。
- 键盘：Tab 顺序合理、Enter 打开、方向键移动选中。
- 100 条连接时滚动流畅（虚拟化仍生效）。
- 现有 TerminalApp 单测全过（51 项）；SettingsModel / Control 不受影响，抽跑一次确认。

### M4.3 · 工具面板与 SFTP 层次（1.5 天，可与 M4.2 串行避免同文件冲突）

目标：解决"平铺 20 个控件"的密度问题。

- `ToolPanel` 拆成三段：**凭证 → 端口转发 → SFTP**，用 `mux:Expander`（或顶部分段控件）切换；默认只展开当前上下文相关的一段。
- 路径：`RemotePath` 从 TextBox 改为**面包屑**（`/` `etc` `nginx` 可点回上层），保留手输入口（点击路径条切回编辑）。
- 文件列表：文件夹/文件图标 + 大小/时间副列。
- 传输：`ProgressBar` + 传输记录带状态图标（进行中/成功/失败）。
- 消息类 `TextBlock`（`ForwardMessage` / `ToolMessage` / `TransferState`）统一成带图标的内联反馈条。

验收：SFTP 列表、上传、下载、失败提示流程手测一遍；端口转发规则保存/启动/状态显示正常；`ToolStatus` 等 `x:Name` 不变（cpp 直接引用，改名会编译失败）。

### M4.4 · 标签栏与窗口质感（1–2 天，可选）

- 标签：圆角 6、选中标签底色抬高、非选中透明、悬停显示关闭按钮、`iconStyle` 生效；连接状态小圆点（需绑定 Tab 的 ConnectionState，评估后决定）。
- 标签行与内容区的分隔：1px 低对比线或 8px 内间距。
- 侧栏与终端之间的分隔线改为 `M4SidebarDivider`，不再用 `CardStrokeColorDefaultBrush` 硬线。
- `useMica` 已接线，只做配置默认值与降级验证（Win10 / 高对比下回退纯色）。

验收：多标签、拆分窗格、高对比、最大化/还原下不出黑边；亮色桌面下无透底。

---

## 2. 顺序与依赖

**一期（先把主界面换掉，约 3 天）**：M4.0 → M4.1 → M4.2（不含分组折叠）。这一期就解决最显眼的三个点：侧栏太窄名字被截、列表裸文本无图标、底部堆 6 个方按钮。做完就能看到明显换代。

**二期（按需排，约 2–4 天）**：分组折叠 + M4.3 工具面板 / SFTP 层次 + M4.4 标签栏与窗口质感。

```
一期： M4.0 配置基线 ──► M4.1 令牌 + 壳层 ──► M4.2 列表卡片化（无分组折叠）
二期： 分组折叠 / M4.3 工具面板 / M4.4 标签栏
```

- 开工前先做 §0.1 的基线确认。
- M4.1 必须先于 M4.2（后者要用令牌）。
- M4.2 与 M4.3 都在 `ConnectionSidebar.xaml` + `.cpp`，**不要并行**，顺序做，每次一个提交。
- M4.3 工作量大头在 `ToolPanel` 与 `ConnectionSidebar.cpp` 的强绑定（`RemotePath` 改面包屑、`RemoteFiles` 改对象模板、20+ 个 `x:Name` 的搬迁），放二期，避免拖慢一期。
- M4.4 独立，可以放最后，也可以先只做标签圆角小步。

每轮一个提交，提交信息用 `M4.x: <一句话>`，合并到本地 `main`；不推送远端。

工作量合计：一期约 3 天，二期 2–4 天。

---

## 3. 每轮通用的验收清单

- 三种主题（深 / 浅 / 高对比）截图；侧栏透明度用亮色桌面做对照。
- 键盘可达：Tab 顺序、Enter、方向键、Esc。
- `AutomationProperties.Name` 无丢失；`x:Name` 无改名。
- 回归：TerminalApp 51 项、SettingsModel 172 项、Control 31 项、TerminalCore 59 项（抽改动相关的跑）。
- 性能：连接 100 项滚动、SFTP 100 个文件列表滚动不卡。
- 构建：Debug 增量 → 重出便携版 zip → 解压启动确认。

---

## 4. 风险点

1. **列表选中映射**：`SelectedIndex ↔ _connectionIds` 现在是下标对下标，双击靠 `IndexFromContainer` 反查；模板化后**一律改成读 `ListViewItem.Content()` 里的 `ConnectionItem.Id`**，`_selectedConnection()` 也走 `SelectedItem`，不再用下标。
2. **高对比回退**：新令牌不给 `HighContrast` 会用 `Light` 的值（`App.xaml` 里有备注），必须 `Dark` / `Light` / `HighContrast` 三份齐全。
3. **XAML 编译坑**：本轮已踩过 `UserControl.Background` 不绘制的问题 —— 背景要画在内部 `Grid` 上；同理，模板里的样式要写在内层元素上。
4. **Mica 与侧栏**：`useMica` 只作用于窗口背板，侧栏是实心 `TabViewBackground`，不会变云母；侧栏质感靠分层令牌，不要为了云母把侧栏改透明。
5. **悬停操作**：`DataTemplate` 没有 `:hover`，行内按钮显隐要自己做 `PointerEntered` / `PointerExited`（或 VisualStateManager），并兼顾键盘焦点与 Tab 顺序。
6. **C++ 与 XAML 强耦合**：`ConnectionSidebar.cpp` 里大量 `x:Name` 直接引用（如 `RemoteFiles()`、`ForwardList()`、`ToolTarget()`），重排布局时不能改名，只能挪位置。
7. **IDL / 投影**：新增 `ConnectionItem` 要进 `ConnectionSidebar.idl` 并重跑 MIDL 投影，否则类型不可见；新增 XAML 文件要进 vcxproj（所以令牌并入 `App.xaml`）。
8. **单测与自动化**：`ConnectionList` 的 item 从字符串变成对象后，任何断言 item 文本的测试都可能失效 —— 先 grep 一遍测试再动手。

---

## 5. 已确认（2026-12-28，Owner 拍板）

1. **视觉风格**：直接做「深空蓝」，不再出三套效果稿对比。
2. **范围**：按一期 / 二期切 —— 一期 = M4.0 + M4.1 + M4.2（不含分组折叠），二期 = 分组折叠 + M4.3 工具面板 / SFTP + M4.4 标签栏。
3. **便携版默认主题**：随包带（写入便携版 `settings/settings.json` 的默认主题）。
4. **基线确认**：由小C 在开工前跑一遍新版体验版，用亮色壁纸截图确认侧栏已不透明，并保存「M4 之前」对照图。

### 深空蓝配色基线（M4.0 起用，后续令牌取色以此为准）

采用在小G 复核后同日出现在 `docs/superpowers/plans/2026-12-28-m4-ui-iteration.md` 的深空蓝取值（终端底 `#0D1421` / 侧栏 `#151F30` / 强调 `#78AEFF`）。侧栏令牌在此之上派生：

| 角色 | 深色 | 浅色 |
|---|---|---|
| 窗口底 / 侧栏底 | `#0D1421` / `#151F30` | `#F3F5F8` |
| 卡片 / 列表项底 | `#1B2739` | `#FFFFFF` |
| 卡片悬停 | `#243349` | `#E4E9F2` |
| 卡片选中 | `#2C4159` | `#D8E1F0` |
| 强调条 / 主按钮 | `#78AEFF`（浅色 `#185ABD`） | |
| 主文字 | `#E6EAF2` | `#1B2230` |
| 次要 / 副标题 | `#8B97AB` | `#5A6779` |
| 分隔线 | `#243349` | `#D5DCE8` |

正文对比度目标 ≥ 4.5:1；高对比全部走系统色，不写死上表颜色。M4.0 需在深/浅各两种底色下实测这两个数值（侧栏与 1px 分隔线不透底）。

**注意**：`plans/2026-12-28-m4-ui-iteration.md` 是同日另一份评审稿，M4.x 编号与本方案的 M4.x 不一致（它的 M4.4 是 SSH 工具，本方案的 M4.3 是工具面板）。开工前以本方案编号为准，或由 Alma 合并成一份。

