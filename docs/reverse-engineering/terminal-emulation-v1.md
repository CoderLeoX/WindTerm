# 终端模拟器核心规格 v1

状态：第二阶段基线，待 Reviewer 审阅。本文件是本项目的 clean-room 高层需求，不复制 WindTerm 的实现、界面、内部标识、字符串或资源，也不声称完整复刻 WindTerm。下面的序列、安全和资源边界都是本项目的新设计决策，不是目标样本事实。

## 证据等级与基线

- **上游 README 声明（仅作范围输入）**：[`README.md` 的 Term 条目](../../README.md#term)声称支持 VT100/VT220/VT340/VT420/VT520、xterm/xterm-256-colors、Unicode/emoji/真彩/鼠标/自动换行/可自定义终端类型，并称除 Tektronix 4014 外 vttest 已通过。这些未在目标样本上运行验证，不能作为本项目已实现能力或首版验收结果。
- **公开源码事实**：[`src/README.md`](../../src/README.md) 说明 WindTerm 仅部分开源，并列出 PTY、Telnet、循环缓冲等组件。checkout 可见 [`src/Pty/Pty.h`](../../src/Pty/Pty.h) 的读写/尺寸抽象、Unix 与 Windows PTY 实现、[`src/Protocols/TelnetProtocol.h`](../../src/Protocols/TelnetProtocol.h) 的 Telnet 协商定义及 [`src/Utility/CircularBuffer.h`](../../src/Utility/CircularBuffer.h)。当前公开 `src/` 中没有可识别的 WindTerm 终端 parser、cell model 或应用级 renderer；这只描述公开 checkout，不能证明发行包中不存在实现或恢复未公开源码。
- **本项目实现事实**：[`app/SerialSession.h`](../../app/SerialSession.h) 与 `app/SerialPortWorker.*` 提供新建的串口读写/状态 API；[`app/TerminalParser.*`](../../app/TerminalParser.cpp)、[`app/TerminalModel.*`](../../app/TerminalModel.cpp) 与 `app/TerminalWidget.*` 已接入应用。Linux CMake 编译已成功。该编译不验证运行时行为；应用运行、虚拟串口、硬件和 Windows/macOS 构建验收仍未完成，本文件描述的终端语义尚未由运行验收确认。
- **官方 2.7.0 样本静态事实**：SHA 记录在 checkout 外 `../targets/2.7.0/SHA256SUMS`，包清单和提取文件分别在 `../targets/2.7.0/inventory/`、`../targets/2.7.0/extracted/`。已确认 Linux x86-64 ELF64 与 Qt SerialPort `.so`、Windows x86 PE32 和 x64 PE32+ 且各含 Qt SerialPort DLL、macOS x86-64 Mach-O 且含 Qt SerialPort framework。这些只证明发行包中的文件与库存在；目标没有执行，不能据此确认终端行为。
- **标准依据**：ECMA-48 描述控制函数及表示形式，但不要求实现其全部功能。Unicode 13 UAX #11 提供东亚宽度属性；本项目不实现完整 UAX #29 grapheme segmentation。SSH PTY 与 Telnet 的字节/类型协商由 RFC 定义。xterm 文档只作非规范性互操作参考。
- **推断与未知**：终端核心适合与 transport、窗口工具包及平台 PTY 隔离，由字节解析器、cell model 和 renderer 构成。目标 2.7.0 的序列覆盖、Unicode 宽度策略、UTF-8/C1 处理、设备响应、输入编码、历史缓冲、异常恢复、线程和性能均未确认。README 的 vttest 声明不能替代这些证据。

## 模块与线程边界

1. **Transport adapter** 传递原始字节、错误和可选尺寸能力，不解释控制序列。串口使用现有 `SerialSession` API；PTY、SSH channel、Telnet adapter 属于后续阶段。
2. **串口 I/O worker** 独占 `QSerialPort` 并处理设备读写。RX 进入现有有界队列；队列满时丢弃新字节并累计可见计数。应用不假设所有设备都能被施加背压。
3. **Parser 与 Terminal Model** 在拥有 UI 的线程运行。UI 现有轮询路径每次经 `takeReceivedBytes()` 取出数据，是 RX 队列唯一消费者；当前普通文本 decoder 不得并行消费。parser/model 不持有 `QSerialPort`。
4. **Terminal I/O Mapper** 处理键盘/粘贴输入和有限设备响应。v1 的 parser 只在 UI 线程调用 `SerialSession::sendBytes()`。如果未来把 parser 移出 UI 线程，必须改用排队的响应 API；不得从 parser worker 直接调用 UI-affine session API。
5. **Renderer / Input View** 在 UI 线程读取模型并合并绘制，不按每个字节或 cell 排入无限 GUI 事件。模型与 Qt widget 分离。

串口 UI 按既有约定每 16 ms 最多取 64 KiB；队列上限为 1 MiB，满时丢弃新数据并显示丢失计数。解析工作每 tick 最多消费 64 KiB，尚未消费数据留在有限入口队列。用户输入和允许的响应经 `sendBytes()` 进入有界 TX 队列；拒绝时显示错误，不静默重试。串口没有远端窗口尺寸协商。

## v1 字节编码与解析规则

- 文本按 UTF-8 解码，仅支持 7-bit ESC 表示的控制序列；不提供单字节 C1 模式。原始 `0x80–0x9F` 按 UTF-8 输入字节处理，不能作为 C1 控制解释。
- 解析状态跨任意输入块保留，故拆分 UTF-8 scalar、ESC、CSI 或控制串不改变最终结果。Ground 中遇到 ESC 或 C0 控制字节而 UTF-8 decoder 尚有未完成 scalar 时，先输出一个 U+FFFD 并将该未完成 scalar 计为一次非法序列，再处理控制字节。其他非法 UTF-8 按 maximal invalid subsequence 替换并每段计一次。
- 在 Ground/Escape/CSI 中，支持的 BEL/BS/HT/LF/VT/FF/CR 执行各自定义动作并保持当前 parser 状态；CAN/SUB 取消未完成 Escape/CSI（包括超长 CSI discard），累计一次 parser-abort 并回 Ground；ESC 丢弃未完成 Escape/CSI（包括超长 CSI discard）、累计一次 parser-abort，并开始新的 Escape。Ground 中 CAN/SUB 不显示，只累计一次 ignored-control。上述三种状态中的其他不支持 C0 和 DEL 均不显示、每个字节累计一次 ignored-control 并保留当前状态。字符串态的 CAN/SUB 中止任何未完成字符串（包括超限 discard），累计一次 parser-abort 并回 Ground。除形成 ST 的 ESC `\\` 外，字符串态其他 C0/DEL 不显示、每字节累计一次 ignored-control。字符串中的 ESC 若后续不是 `\\`，只为该 ESC 累计一次 ignored-control，跟随字节继续按 opaque payload 扫描，不泄漏到文本。
- EOF/断开时，尚未完成的 UTF-8 scalar 输出一个 U+FFFD 并累计一次 invalid-UTF8；每个尚未完成的 Escape、CSI、字符串或字符串 discard parser 状态各累计一次 parser-abort，不显示残余字节。opaque 字符串内容不送入 UTF-8 decoder，因此不会再对同一字符串字节重复计 invalid-UTF8。EOF 后清空 decoder/parser 暂存状态；其他错误 UTF-8仍按 maximal invalid subsequence 规则计数。
- 计数器定义：`invalid-UTF8` 对每个 maximal invalid subsequence 计 1；控制字节打断未完成 UTF-8 时，对被替换的未完成 scalar 计 1。`ignored-control` 对每个被忽略的 C0/DEL 字节计 1；Ground CAN/SUB 和字符串态非 ST 的 ESC 各计 1。已由控制序列处理的字节、opaque payload 普通字节和被丢弃的未知完整 ESC/CSI 不计 ignored-control。`parser-abort` 对被 CAN/SUB 中止的未完成 Escape/CSI/字符串（含超长 discard）、被 ESC 重启的 Escape/CSI（含超长 CSI discard），以及 EOF/断开时仍未完成的 parser 状态各计 1。正常收到 final byte 结束 CSI discard 或收到合法 terminator 结束字符串均不计 parser-abort。`overlong-csi` 在 CSI 长度首次超过 256 bytes 的那个 CSI byte 上计 1；此后进入 discard，后续字节不重复计数。`overlong-string` 仅在某串 payload 第一次超过限额时计 1；进入 discard 后后续 payload 不重复计数。各计数器统计彼此独立的事件，同一字节可以触发不同计数器各自的一次事件，但同一事件不得在同一计数器重复计数。EOF 对 decoder 与 parser 各自未完成的状态计数后清空状态。
- 解析器状态至少包括 Ground、Escape、CSI 参数/中间/忽略、OSC、DCS、SOS、PM、APC 及对应 discard 状态。未知或不支持的完整 ESC/CSI 序列安全忽略。超长 CSI 丢弃至一个 final byte（`0x40–0x7E`）或 CAN/SUB 后才返回 Ground；丢弃期间不把字节重新解释为文本。
- CSI 最多 32 个参数、总长度最多 256 bytes。数值饱和至 65535，超出屏幕范围时再夹紧。CSI 长度从 ESC `[` introducer 开始，计入 introducer 及当前 CSI 状态已消费的所有 sequence bytes，包括参数、中间、final，以及在 CSI 中执行或忽略并保留该状态的 C0/DEL。CAN/SUB 和 ESC 优先作为中断/重启控制，不计入被取消 CSI 长度：CAN/SUB 中止并计 parser-abort 后回 Ground；ESC 中止、计 parser-abort 并开始新的 Escape。其他 byte 先按当前 CSI 状态分类：支持的 C0 先执行动作并保留 CSI；不支持 C0/DEL 先忽略并计 ignored-control；其余 sequence byte（含参数、中间、final）正常消费。再把该 byte 计入 CSI 长度；若总长首次超过 256，`overlong-csi` 加 1 并进入 discard，discard 中不显示任何字节到文本。若越限 byte 本身是 final byte（`0x40–0x7E`），丢弃整条 CSI 并立即回 Ground，不分派或执行该 final 对应命令，也不增加 parser-abort；否则丢弃后续 sequence bytes，直到 final byte 正常结束并回 Ground。若 final byte 使累计长度仍小于或等于 256，则正常分派/执行该 CSI 并结束回 Ground。discard 中的其他 C0/DEL 仍按状态规则处理并保持 discard；CAN/SUB 中止 discard、计 parser-abort 后回 Ground；ESC 中止 discard、计 parser-abort 并开始新的 Escape；EOF 仍处于 discard 时计一次 parser-abort。缺省参数按下表定义；对移动/计数操作，缺省值或零值均视为 1。只在私有模式处接受 `?` 前缀；不支持的前缀、中间字节、参数形式或序列忽略。SGR 的冒号子参数形式不支持。

### 支持的控制操作

| 输入 | v1 语义与默认值 |
|---|---|
| C0 `BEL BS HT LF VT FF CR` | BEL 消耗但不发声；BS 左移一列并夹紧；HT 到下一个 8 列制表位，若没有则到最后一列；LF/VT/FF 向下索引一行并保留列；CR 移到第 1 列。索引越过滚动区底端时滚动该区。 |
| ESC `D E H M 7 8 c` | D=index；E=下一行并回列 1；H=设置当前列制表位；M=反向索引；7/8 保存并恢复游标及 rendition；c=全复位两屏、模式、制表位、滚动区、游标及 rendition。 |
| CSI `A B C D E F G H f` | 游标上/下/右/左、下/上行并回列、绝对列、绝对行列；坐标对外 1-based。列移动夹在 viewport 内；默认模式下垂直移动夹在 viewport 内。Origin mode 开启时，A/B/E/F 相对垂直移动夹在滚动区内；H/f 地址行相对滚动区顶部并夹在该区内。DSR 6 的 row 相对滚动区顶部并夹在 1..滚动区高度内。 |
| CSI `J K X` | 擦除屏/行/字符，参数缺省 0；J/K 接受 0=游标至末端、1=起始至游标、2=全部。J 参数 3 按全屏清除处理（无历史缓冲）。X 缺省 1，从游标擦除指定数量。擦除写入当前背景色的空 cell，不移动游标。 |
| CSI `m` | SGR 缺省/空参数等同 0；0 恢复默认 rendition。1/3/4/7 分别开启 bold/italic/underline/inverse；22/23/24/27 分别关闭对应属性。30–37/90–97 选 8 色/亮前景，40–47/100–107 选 8 色/亮背景；39/49 分别恢复主题默认前景/背景。`38/48;5;n` 选择索引色，n 夹至 0–255；`38/48;2;r;g;b` 选择 RGB，各分量夹至 0–255。未知独立参数忽略。selector 为 5 时扩展色组由 selector 加 1 个分量构成，selector 为 2 时由 selector 加 3 个分量构成；缺分量或有非法分量时整组原子忽略，颜色不变，并跳过该组已有字段。未知/缺失 selector 时仅跳过 38/48 与 selector（若存在），后续参数继续独立解析。默认 rendition 是无属性、主题默认前景和背景；擦除生成当前背景色的空 cell，全复位恢复同一默认 rendition。 |
| CSI `r S T @ P L M` | `r` 设置滚动区，默认 1..viewport rows，必须满足 top < bottom，否则忽略；设置后游标归位。S/T 在滚动区向上/下滚动，缺省 1。@/P 在当前行插入/删除字符，X 为擦除字符；L/M 在滚动区插入/删除行。数量缺省 1，夹至可影响范围，新增 cell 为空白。 |
| CSI `s u` | 保存/恢复游标与 rendition；恢复后游标夹紧到当前 viewport/滚动区。 |
| CSI `n` | 仅参数 5、6 产生 DSR 响应，格式见“响应与远端声明”。其他参数不响应。 |
| 私有模式 `?1 ?6 ?7 ?25 ?1049 ?2004 h/l` | 分别切换 application cursor keys、origin、autowrap、cursor visibility、alternate screen、bracketed paste。仅 `h/l` 有效；未知模式忽略。autowrap、光标可见、普通游标键默认开；origin、alternate screen、bracketed paste 默认关。重复设置幂等。?1049 开启时保存主屏游标并进入清空的备用屏，关闭后回主屏并恢复/夹紧主屏游标。?2004 只影响本地粘贴编码，以 `ESC[200~`、`ESC[201~` 包围粘贴字节；不访问剪贴板远端内容。 |

ESC 7/8 与 CSI s/u 共用一组保存的游标/rendition 状态。Tab stop 初始为每 8 列一处（第 9、17…列，1-based）；ESC H 可增设，ESC c 恢复默认。`?6` 开启时游标地址以滚动区为基准；关闭时以 viewport 为基准。

### 字符串控制与安全恢复

7-bit 起始符为 OSC=`ESC ]`、DCS=`ESC P`、SOS=`ESC X`、PM=`ESC ^`、APC=`ESC _`。OSC 以 BEL 或 ST 结束；DCS/SOS/PM/APC 仅以 ST（`ESC \`）结束。CAN（`0x18`）或 SUB（`0x1A`）中止任一控制串并返回 Ground。字符串中非终止的 ESC 字节与后续字节按 ST 判定规则处理。

v1 不执行、不解析语义也不显示任何 OSC/DCS/SOS/PM/APC payload，包括标题更改、OSC 52、OSC 8、图像或文件/窗口命令。payload 定义为 introducer 之后、terminator 之前的所有字节。8 KiB 限额只计算 payload 字节，不含 introducer 或 terminator；parser 不保存 payload，判断 ST 时最多暂存一个 pending ESC。若 pending ESC 后接反斜杠构成 ST，则 ESC 和反斜杠都不计入 payload、ignored-control 或 overlong-string；若后续不是反斜杠，该 ESC 成为 payload，并按规则累计一次 ignored-control，跟随字节继续作为 payload 扫描。第一次使 payload 总字节数大于 8192 的 payload 字节使 `overlong-string` 加 1 并进入对应 discard-to-terminator 状态；后续字节不重复计数。若越限字节是非终止 ESC，它同时触发 `ignored-control` +1 与 `overlong-string` +1。ST lookahead 中的 ESC 不会提前计入 payload；只有确认它不是 ST 起始后才归入 payload。EOF 时若字符串仍有 pending ESC，因为没有后续反斜杠可形成 ST，该 ESC 结算为一个 payload byte 并累计 `ignored-control` +1；若它使 payload 首次超过 8192，同时累计 `overlong-string` +1；此前已超限则不重复累计。随后未闭合字符串另累计一次 `parser-abort`，并清空 pending 状态。超限后继续扫描正确 terminator 或 CAN/SUB，再返回 Ground；正常 terminator 结束不计 parser-abort，CAN/SUB 取消超限 discard 时计 parser-abort +1，EOF 仍在 discard 时也计 parser-abort +1。discard 期间 payload 永不泄漏到文本。BEL 仅结束 OSC；DCS 等串中的 BEL 是 payload，不会结束该串。上述安全边界和恢复规则是本项目设计选择，不是目标样本事实。

## Cell、游标、滚动与尺寸语义

- Terminal Model 创建时初始 viewport 为 80 列 × 24 行。UI 字体和布局就绪后，以实际可见 cell 几何 resize；有效尺寸范围为 1..500 列、1..200 行。串口连接不触发也不发送远端 resize。每个主/备用屏各一个网格；外部坐标 1-based，内部需保持一致映射。v1 无 scrollback，不提供回流。
- 自动换行默认开，采用 delayed wrap：写到最后一列后只置 pending-wrap；下一可显示 scalar 到来时先换行/必要时滚动。autowrap 关闭时继续覆盖最后一列。宽度为 2 的 scalar 若在多于 1 列的 viewport 最后一列且 autowrap 开则先换行；若 autowrap 关则在最后 cell 写 U+FFFD（宽度 1），不产生越界半个字符。viewport 只有 1 列时，宽度为 2 的 scalar 无法在换行后容纳，统一在唯一 cell 写 U+FFFD（宽度 1），autowrap 开关均如此。
- 按 Unicode scalar 写字符，并将组合标记附着到前一个有效 spacing cell。有效 base 必须是非 continuation、包含 spacing scalar 的 cell；未写入的空 cell 不是 base，擦除产生的普通空格 cell 是有效 base。若没有有效 base（例如空屏上先经 CSI C 移动再收到组合标记），写成 U+25CC dotted circle 加该标记，作为一个可见 cell；每 cell 的组合序列最多 64 UTF-8 bytes，超出的标记丢弃并计数，不另建 dotted-circle cell。不实现 emoji ZWJ grapheme；ZWJ 按零宽 scalar 处理，不触发 grapheme 合并。Unicode 13 East_Asian_Width 的 W/F 为双列，Ambiguous 按窄列，其余可显示 scalar 为单列；组合标记宽度为零。
- Resize 限制到硬上限。缩小时主屏和备用屏各保留底部最近行，裁掉右侧列，游标及保存游标夹紧；滚动区重置为全屏。扩大时在右侧补列、底部补空白行；不 reflow，不生成 scrollback。tab stop 保留仍在范围内的项，新列按每 8 列默认规则补充。
- 全屏/行/字符擦除只改 viewport cell；滚动、插入/删除行列只影响规定的滚动区或当前行。双列 cell 被部分擦除/裁切时，残留半格改为空白，禁止显示孤立宽字符尾格。主屏与备用屏内容分别保留；两屏共享当前 viewport 尺寸，并在 resize 时各自按上述规则裁剪或补空白。备用屏首次进入时清空，退出返回之前的主屏内容。

## 键盘与本地粘贴字节

以下输入序列是本项目 v1 的新互操作设计，不是 WindTerm 行为证据。普通可打印文本按 UTF-8 编码。键表只规定无 modifier 的导航/功能键；未列出的 keypad 键和导航/功能键 modifier 组合忽略。

| 按键 | 输出字节 |
|---|---|
| Enter / Backspace / Tab / Escape | CR (`0D`) / DEL (`7F`) / HT (`09`) / ESC (`1B`) |
| Up / Down / Right / Left，normal mode | `ESC [ A` / `ESC [ B` / `ESC [ C` / `ESC [ D` |
| Up / Down / Right / Left，application cursor mode | `ESC O A` / `ESC O B` / `ESC O C` / `ESC O D` |
| Home / End | `ESC [ H` / `ESC [ F` |
| Insert / Delete / PageUp / PageDown | `ESC [ 2 ~` / `ESC [ 3 ~` / `ESC [ 5 ~` / `ESC [ 6 ~` |
| F1–F4 | `ESC O P` / `ESC O Q` / `ESC O R` / `ESC O S` |
| F5–F12 | `ESC [ 15 ~` / `ESC [ 17 ~` / `ESC [ 18 ~` / `ESC [ 19 ~` / `ESC [ 20 ~` / `ESC [ 21 ~` / `ESC [ 23 ~` / `ESC [ 24 ~` |

只有方向键受 application cursor mode 影响。Ctrl+A–Z 发送 `0x01–0x1A`；Ctrl+Space 和 Ctrl+@ 均发送 NUL (`00`)。Ctrl+@ 接受 Control+Key_At 或文本 `@`，也接受 Qt 常见的 Control|Shift 与 Key_At/文本 `@` 事件组合；不同平台实际事件细节仍待运行验收。Alt+printable 不添加 ESC 前缀，直接按 widget text input 产生的文本字节处理。当前映射依赖 Qt key event 与平台输入法提供的键值/文本组合；其实际跨平台映射尚未验收。

本地粘贴仅由用户发起：先将粘贴文本编码为 UTF-8，再把 CRLF、孤立 CR 和孤立 LF 全部规范化成 CR (`0D`)，其余字节保持不变。若 `?2004` 开启，在规范化 payload 前后分别加 `ESC[200~` 与 `ESC[201~`。不实现远端剪贴板访问或 OSC 52。

## 响应与远端终端声明

v1 只响应 DSR：

- 输入 `ESC [ 5 n`，回复精确字节 `ESC [ 0 n`（hex `1B 5B 30 6E`）。
- 输入 `ESC [ 6 n`，回复 `ESC [ row ; col R`，其中 row/col 是无前导零的十进制 1-based 游标坐标；示例位于第 1 行第 1 列时，精确字节为 `ESC [ 1 ; 1 R`（hex `1B 5B 31 3B 31 52`）。Origin mode 开启时 row 相对滚动区顶部并夹至 1..滚动区高度，否则夹至 1..viewport 行数；col 总相对 viewport 左侧并夹至 1..viewport 列数。
- 不响应其他 DSR 参数、设备属性查询或厂商查询。响应只能从 UI 线程调用 `sendBytes()`。

v1 不设置或声明 `TERM`、SSH PTY terminal name 或 Telnet TTYPE，也不把内部 profile/能力表发送给远端。Telnet Terminal-Type 的后续声明需结合跨 Telnet/SSH 的整体能力矩阵另行决定，见 [RFC 1091](https://www.rfc-editor.org/rfc/rfc1091.html)。内部 profile 不是远端协商内容。

## 平台边界与验收计划

| 平台 | 当前可复核事实 | 推断与待验收 |
|---|---|---|
| Linux x86-64 | 官方包为 ELF64 且含 Qt SerialPort `.so`；公开 checkout 有 `UnixPty` 与通用 PTY 接口。 | 终端行为未知；新应用的 parser/UI/串口集成与本机串口开发依赖均需构建和 loopback 验收。 |
| Windows x86 | 官方包为 PE32 且含 Qt SerialPort DLL；checkout 有 Windows PTY 路径。 | 终端行为、构建、串口 loopback、worker/UI 线程边界均待原生验收。 |
| Windows x86-64 | 官方包为 PE32+ 且含 Qt SerialPort DLL；checkout 有 Windows PTY 路径。 | 与 x86 分别验收，不能由单一架构推断。 |
| macOS x86-64 | 官方包为 Mach-O 且 bundle 含 Qt SerialPort framework；checkout 的 `Q_OS_UNIX` 路径包含待确认的构建条件。 | 终端行为、原生构建、串口 loopback 与窗口集成均待 macOS 验收；Linux 结果不能替代。 |

**原创高层向量计划（本轮不创建或运行向量文件）**：

1. 对上述每条 C0/ESC/CSI/private-mode 支持项核验默认值、参数范围、坐标夹紧、滚动区、插删/擦除和主辅屏转换；逐 cell 核对结果。覆盖 Origin mode 下 A/B/E/F 与游标恢复在滚动区上下边界的夹紧、H/f 地址和 DSR 6 的相对行范围；带非 h/l final 的私有前缀（如 `?2J`、`?31m`）必须无副作用。
2. 对相同 UTF-8/控制流逐字节、每个字节边界、随机分块输入，比较最终 model、计数与响应，验证分块不变性；覆盖非法 UTF-8、EOF 尾部 flush 与不完整控制序列丢弃。
3. 覆盖 OSC/DCS/SOS/PM/APC 正常终止、CAN/SUB、EOF、超 8 KiB 后 discard-to-terminator；确认 payload 不显示、不触发副作用，终止符后的普通文本可恢复显示。
4. 覆盖尺寸 1×1、硬上限、缩小保留底部/左侧、扩展补空白、游标夹紧、双列字符擦除/裁剪时配对 cell 的背景色与属性、双列字符边界（1 列 viewport 中双列 scalar 在 autowrap 开/关时均写 U+FFFD；多列 viewport 最后一列在 autowrap 开时先换行、关闭时写 U+FFFD）、组合标记附着（空屏空 cell 不作为 base、擦除空格是有效 base、超上限直接丢弃）、无 scrollback 与两屏内容独立保留但尺寸共享。
5. 精确核对键盘映射、Ctrl/NUL（包括 Control|Shift 的 Ctrl+@ 事件输入路径）、Alt 文本、粘贴换行规范化和 bracketed-paste 包围字节；同时核对 DSR 5/6 响应字节、带正负号的 malformed DSR 无响应、其他查询无响应。断言 parser/model/sendBytes 在 UI 线程，`QSerialPort` 仅由 worker 所在线程访问，RX 队列仅由 UI `takeReceivedBytes()` 路径消费，超限计数可见。
6. 后续逐平台使用获授权的虚拟串口对端做固定字节收发和 UI/日志方向核对；当前串口虚拟回环尚未完成。随后再为 PTY、Telnet 与 SSH adapter 验收字节/resize 边界。

本轮只写验收计划，不创建或运行测试，不对目标运行 vttest，也不执行 WindTerm 样本。任何标准参考案例均由本项目按需原创最小向量，不复制完整第三方测试集。

## 参考路径与标准

- 公开仓库：[`README.md`](../../README.md#term)、[`src/README.md`](../../src/README.md)、[`src/Pty/Pty.h`](../../src/Pty/Pty.h)、[`src/Pty/UnixPty.h`](../../src/Pty/UnixPty.h)、[`src/Pty/WinPty.h`](../../src/Pty/WinPty.h)、[`src/Protocols/TelnetProtocol.h`](../../src/Protocols/TelnetProtocol.h)、[`src/Utility/CircularBuffer.h`](../../src/Utility/CircularBuffer.h)、[`app/SerialSession.h`](../../app/SerialSession.h)、[`app/README.md`](../../app/README.md)。
- 控制函数：[ECMA-48 第五版 (1991)](https://ecma-international.org/wp-content/uploads/ECMA-48_5th_edition_june_1991.pdf) 与 [Ecma 标准说明](https://ecma-international.org/publications-and-standards/standards/ecma-48/)。规范是通用基础，不表示本项目或目标完整实现。
- Unicode：[Unicode 13.0 版本页](https://www.unicode.org/standard/versions/Unicode13.0.0/)、[UAX #11](https://www.unicode.org/reports/tr11/tr11-38.html)、[UAX #29](https://www.unicode.org/reports/tr29/tr29-37.html)。
- Transport/Telnet 类型：[RFC 4254](https://www.rfc-editor.org/rfc/rfc4254.html)、[RFC 854](https://www.rfc-editor.org/rfc/rfc854.html)、[RFC 1073](https://www.rfc-editor.org/rfc/rfc1073.html)、[RFC 1091 Telnet Terminal-Type Option](https://www.rfc-editor.org/rfc/rfc1091.html)。
- 非规范互操作参考：[XTerm Control Sequences](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html)，可核对 SGR、功能键和 bracketed paste 的公开协议语境。它不是 WindTerm 行为证据；上表的选择属于本项目，不取用实现代码、目标输出或资产。
