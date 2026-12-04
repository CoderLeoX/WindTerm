# WindTerm 兼容实现：串口会话规格 v1

状态：Reviewer PASS。本文描述独立实现目标，不复制 WindTerm 的专有代码、字符串、界面资产或资源。

## 范围与证据等级

目标发行版为官方 WindTerm 2.7.0。官方包哈希记录和原始 REA/Kuna 输出保存在 checkout 外的 `targets/2.7.0/`。本轮仅作静态分析，没有启动 WindTerm，也没有用真实串口验证。

- **README 声明**：上游 README 将 SSH、Telnet、Raw TCP、Serial、Shell 列为协议；另声明跨平台 GUI、会话树、终端模拟、日志、会话恢复等能力。此处是功能范围输入，不表示已独立复现或由本轮逆向验证。
- **静态直接证据**：四平台发行包包含 Qt SerialPort 组件。静态元数据路径分别为 Linux `extracted/linux-x86_64/WindTerm_2.7.0/lib/libQt5Core.so.5`、Windows x86/x64 各自包内 `Qt5Core.dll`、macOS `WindTerm.app/Contents/Frameworks/QtCore.framework/Versions/5/QtCore` 及相邻 `Resources/Info.plist`；各平台文件标记为 Qt 5.15.2。Windows x86 standalone Kuna 1.1000 能枚举 PE32 函数并定位串口枚举、端口配置和参数设置的代码引用；读取/写入调用线索与 transport 适配相容，但具体方法、对象类型和虚表映射仍待核验。精确符号名、xref 和反编译记录仅保留在 checkout 外的分析目录。
- **工具边界与 Reviewer 复核限定**：REA 的 Kuna provider 不声明 x86 PE 支持并拒绝该架构；standalone Kuna CLI 可分析同一 PE32。串口打开和数据读写路径没有直接代码引用，但有指针型数据引用，与间接分派相容。对象构造、虚表和端到端控制流尚未完全关联，静态证据不证明运行时行为或串口硬件收发成功。
- **推断**：跨平台串口闭环可由设备目录、会话配置、串口传输适配器、终端视图和日志服务组成。它是本文的原创架构方案，不声称复刻上游内部类或实现。
- **未知**：硬件打开成功率、全部串口参数值域、具体错误恢复行为、读写线程/缓冲策略、字节到终端显示的转换、本地回显、日志格式、配置文件键及各平台的运行时差异。

## 用户流程

1. 用户新建串口会话，选择已枚举的设备，设置波特率、数据位、奇偶校验、停止位和流控。
2. 应用在连接前校验参数并展示连接摘要；用户发起连接后可请求取消尚未完成的打开操作。UI 立即进入 `Cancelling`；取消是合作式的，不承诺中断底层平台驱动中阻塞的同步打开调用。打开调用返回后，应用检查取消请求并关闭已打开的设备。
3. 连接成功后，用户在终端视图发送数据并查看接收数据；可清屏、暂停自动滚动及启动/停止日志。
4. 用户断开连接或拔出设备；应用释放设备句柄、停止会话任务并保留可复用的非敏感配置。
5. 再次启动应用时，可恢复用户选择的会话配置；凭据不得写入普通日志。

## 状态与错误契约

会话状态为 `Disconnected`、`Opening`、`Cancelling`、`Connected`、`Closing`、`Error`。状态变更由会话控制器串行处理；重复连接/断开请求幂等。连接成功前不向终端写入数据。取消为合作式请求：UI 可立即显示 `Cancelling`，但不能保证打断正阻塞在同步 open 调用中的平台驱动；调用返回后必须关闭新打开的设备并完成取消状态转换。应用退出时若打开调用仍被驱动阻塞，进程清理可能等待该调用返回。关闭窗口、取消连接、拔出设备、打开失败和 I/O 错误均须释放资源或进入可诊断状态。

错误至少区分：设备消失、设备占用/权限不足、参数不支持、打开失败、读写失败、日志路径不可写、用户取消。错误携带可展示说明及重试建议，不记录敏感数据。接收缓存应有上限和背压/丢弃策略；UI 卡顿不能阻塞设备读取。日志错误不得静默关闭串口。日志 worker 按序排空有界队列并关闭文件；正常可写路径须确认已接受记录先于 Close 排空且 UI 收到关闭确认。若文件系统 write/flush/close 长期阻塞，worker 与应用退出可能等待该调用返回；不承诺强制终止文件 I/O 或无等待退出。合作式串口取消只保证应用在 open 返回后处理取消，不构成可中断所有平台驱动调用的承诺。

## 高层模块与平台边界

- `SessionModel`：平台无关的连接配置、状态与会话标识。
- `PortCatalog`：枚举设备并提供可稳定展示的标识。首切每约 1 秒轮询 `QSerialPortInfo::availablePorts()`，比较端口名称/展示信息，仅变化时更新列表；这是轮询检测，不是平台原生热插拔通知。保留选择的 `portName`；暂时消失时显示 unavailable 项，不自动选择其他设备；设备返回后按名称重新匹配。配置持久化继续保存目标 `portName`。
- `SerialTransport`：平台边界，只处理配置、打开/关闭、异步读取/写入和错误映射，不创建 UI。
- `SerialSession`：协调 transport 生命周期、发送接收队列、取消和状态转换。
- `TerminalView`：显示字节解码后的文本；视图、解码器和原始字节日志相互分离。
- `SessionLog` / `SessionStore`：日志与非敏感配置持久化；使用版本化格式和平台用户数据目录。

首选 Qt 5.15 系列与 Qt SerialPort：以 `QSerialPortInfo` 提供枚举，以 `QSerialPort` 提供传输；应用通过 `SerialTransport` 隔离平台细节。Linux 样本的 Qt 5.15.2 标记见 `lib/libQt5Core.so.5`；Windows x86/x64 分别见包内 `Qt5Core.dll`；macOS 见 `QtCore.framework/Versions/5/QtCore` 与相邻 `Resources/Info.plist`。本机 Linux 构建环境为 Qt 5.15.19、CMake 4.3.4、G++ 15，存在 Qt5Core/Gui/Widgets 模块但未发现 Qt5SerialPort CMake/pkg-config 模块。该缺项只说明当前 Linux 主机无法直接配置串口切片依赖；不据此推断 Windows 或 macOS 的构建可行性。Qt6 与 Cargo/Rustc 未安装。此阶段不安装系统依赖、不修改工作区外环境。

公开 checkout 缺少应用级入口。建议后续新增顶层 CMake 工程和 `app/`，按 `ui/`、`session/`、`serial/`、`terminal/`、`logging/`、`persistence/` 分层。公开组件仅在逐项核对许可证、依赖和适用范围后选择链接；不得把未公开的 WindTerm 实现或发行包资产带入工程。

## 首个竖切及验收

交付“串口回显会话”：枚举设备、编辑参数、连接、断开并恢复非敏感配置。验收端使用三个平台各自的虚拟串口对端发送固定字节序列；文本编码与换行规则必须在测试用例中明示。逐字节比较接收缓存和日志载荷，并检查日志发送/接收方向。日志载荷记录由用户显式启用，默认关闭。正常可写路径还须验证日志队列按序排空、Close 被处理、UI 收到文件关闭确认。取消验收覆盖可及时返回的常规 open 路径，检查 UI 立即进入 `Cancelling` 且打开返回后设备句柄关闭；不要求中断被平台驱动无限期阻塞的同步 open。若进程关闭时 open 仍被阻塞，验收记录其等待行为，不作无等待退出承诺；若日志文件系统调用阻塞，记录 worker/退出等待，不要求强杀或无等待退出。

- 在 Linux、Windows、macOS 分别用虚拟/loopback 串口验收；平台覆盖不以交叉编译代替。
- 覆盖无设备、设备占用、权限不足、参数无效、打开失败、拔出、读写错误、快速重复连接/断开、常规 open 取消、窗口关闭和日志不可写；open 取消不以打断阻塞中的底层驱动调用为验收条件。
- 验收资源释放、错误可见性、UI 响应、逐字节收发一致、日志方向正确、显式启用后载荷与接收字节一致、重启后的配置恢复；正常可写条件下确认日志先排空记录再关闭文件并确认关闭。阻塞文件系统 write/flush/close 时允许 worker 和应用退出等待其返回，不要求强制终止 I/O。
- 没有设备实测证据的平台标记为“未做硬件验收”；静态调用链不等同于成功收发。

## README 功能声明与路线候选

以下分组忠实区分 README 当前功能声明、v2.7 路线说明与 2.x 后续候选。它们是规格输入，不代表本轮已经逆向、实现或验收。

### README 当前产品声明（待逐项核验 2.7.0 行为）

- **协议与连接**：SSH v2、Telnet、Raw TCP、Serial、Shell；SSH 认证后自动执行、ControlMaster、ProxyCommand/ProxyJump、agent 与转发、密码/公钥/keyboard-interactive/GSSAPI 登录、X11 及本地/远端/动态端口转发；XModem/YModem/ZModem；SFTP/SCP；本地文件管理器。
- **命令行环境**：Windows Cmd、PowerShell，以及管理员模式；Linux bash、zsh、PowerShell Core；macOS bash、zsh、PowerShell Core。README 的列举中 Windows shell 有重复项，规格不扩展其含义。
- **桌面 GUI**：Windows/macOS/Linux、多语言 UI、Unicode 13、会话对话框/树、自动补全、Free Type/Focus/Sync Input、凭据保护、命令面板与发送器、Explorer/Shell 面板、Quick Bar、Paste Dialog、本地/远端 Vim 模式、时间戳/折叠/大纲/分屏、Powerline、色彩方案、搜索预览与括号高亮、主题、tab 颜色/搜索/右侧关闭、透明度、复制粘贴手势、在线搜索、输入时隐藏鼠标、锁屏。
- **终端**：vt100/vt220/vt340/vt420/vt520、xterm、xterm-256-colors、Unicode/emoji/真彩/鼠标协议、自动换行、可自定义 protocol/term。README 另声明除 Tektronix 4014 外的 vttest 均通过；此为上游测试声明，不是本项目验收结果。
- **会话**：HTTP/SOCKS5 与跳板代理、手动和自动日志、会话重命名/复制、重启恢复会话与布局、启动时打开指定会话。
- **性能/内存**：README 宣称动态内存压缩通常可减少 20%–90% 工作集，并描述高性能、低内存、低延迟。该比例和历史性能表属于上游特定样本/环境的声明，不构成本项目指标或验收门槛；新实现需另建可复现实验。
- **状态冲突待核验**：README 当前功能列表列出 GSSAPI 自动登录与 Auto Completion；同一 README 的 v2.7 路线把 SSH GSSAPI Authentication 标为 postponed，把 Auto Complete 列入 2.x 候选。对指定 2.7.0 样本的实际行为与完成状态均待核验，不能用一处文字覆盖另一处。

### README 的 v2.7 路线说明（February 2025，仅作历史参考）

列项为尽可能解决问题、SSH Agent Forwarding、tmux integration；Command Snippet、SSH GSSAPI Authentication、Search in sessions 标注 postponed to a later version。路线说明还链接到 2.7 prerelease 3，因此不得将这些路线项直接视为 2.7.0 已完成。

### README 的 2.x 后续候选

External tools；Mosh、Rlogin；Auto Complete、Chat mode、Log viewer；FTP/FTPS；脚本、宏和插件系统；以及 README 的 “More ...”。这些是候选路线，不能归为 2.7.0 当前功能。Auto Complete 与当前功能列表的冲突见上文，目标版本状态待核验。

### 本项目的阶段路线

1. **串口竖切**：按本文件验收回显、状态、配置与用户显式启用的载荷日志。
2. **终端基础与本地连接**：Shell/PTy、终端解析、滚动缓冲和搜索；再按用户优先级扩展终端能力。
3. **网络协议与安全**：Telnet、Raw TCP、SSH、认证/host key、代理/转发。
4. **文件与传输**：SFTP/SCP、本地文件管理与传输协议。
5. **会话与 GUI 体验**：会话恢复、分屏、主题、自动补全、命令工具与桌面交互。
6. **扩展和性能**：脚本/宏/插件、tmux 等；性能目标以本项目基准定义。

## 本轮停止条件

规格审阅完成；接下来实现串口会话竖切。串口 open 取消为合作式请求，阻塞驱动调用可能延迟取消及退出；日志关闭会排空有界队列并关闭文件，但阻塞文件系统调用可能延迟线程及应用退出，不提供强杀或无等待退出保证。静态规格本身不代表代码/构建/设备验收。REA/Kuna 原始结果继续保存在 checkout 外的 `targets/2.7.0/analysis/`。
