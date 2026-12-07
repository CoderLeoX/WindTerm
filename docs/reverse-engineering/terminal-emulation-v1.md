# 终端模拟器核心规格 v1

状态：终端核心实现与项目自有高层向量测试已接入；Linux CMake build 和向量测试通过。尚未运行 GUI、虚拟串口/协议对端或目标样本，Windows/macOS 也未原生构建验收。本文件记录项目高层需求和 clean-room 约束意图，不提供 WindTerm 行为证据。应用尚未完成文件来源审计、相似性扫描或逐行对照，故不能据此证明 clean-room 作者身份或完整复刻。下面的序列、安全和资源边界都是本项目的新设计决策，不是目标样本事实。

## 证据等级与基线

- **上游 README 声明（仅作范围输入）**：[`README.md` 的 Term 条目](../../README.md#term)声称支持 VT100/VT220/VT340/VT420/VT520、xterm/xterm-256-colors、Unicode/emoji/真彩/鼠标/自动换行/可自定义终端类型，并称除 Tektronix 4014 外 vttest 已通过。这些未在目标样本上运行验证，不能作为本项目已实现能力或首版验收结果。
- **公开源码事实**：[`src/README.md`](../../src/README.md) 说明 WindTerm 仅部分开源，并列出 PTY、Telnet、循环缓冲等组件。checkout 可见 [`src/Pty/Pty.h`](../../src/Pty/Pty.h) 的读写/尺寸抽象、Unix 与 Windows PTY 实现、[`src/Protocols/TelnetProtocol.h`](../../src/Protocols/TelnetProtocol.h) 的 Telnet 协商定义及 [`src/Utility/CircularBuffer.h`](../../src/Utility/CircularBuffer.h)。当前公开 `src/` 中没有可识别的 WindTerm 终端 parser、cell model 或应用级 renderer；这只描述公开 checkout，不能证明发行包中不存在实现或恢复未公开源码。
- **本项目实现事实**：[`app/SerialSession.h`](../../app/SerialSession.h) 与 `app/SerialPortWorker.*` 提供新建的串口读写/状态 API；[`app/TerminalParser.*`](../../app/TerminalParser.cpp)、[`app/TerminalModel.*`](../../app/TerminalModel.cpp) 与 `app/TerminalWidget.*` 已接入应用。`terminal-core-vectors` 对 Unicode maximal-subpart、ESC/CSI/string 边界、SGR 恢复、Unicode 13 Mark 表及 reset/clear 等原创向量通过；Linux CMake 编译通过。这些不验证 GUI、设备收发或运行时平台事件；虚拟串口、硬件、协议对端和 Windows/macOS 原生构建验收仍未完成。
- **官方 2.7.0 样本静态事实**：SHA 记录在 checkout 外 `../targets/2.7.0/SHA256SUMS`，包清单和提取文件分别在 `../targets/2.7.0/inventory/`、`../targets/2.7.0/extracted/`。已确认 Linux x86-64 ELF64 与 Qt SerialPort `.so`、Windows x86 PE32 和 x64 PE32+ 且各含 Qt SerialPort DLL、macOS x86-64 Mach-O 且含 Qt SerialPort framework。这些只证明发行包中的文件与库存在；目标没有执行，不能据此确认终端行为。
- **标准依据**：ECMA-48 描述控制函数及表示形式，但不要求实现其全部功能。Unicode 13 UAX #11 提供东亚宽度属性；本项目不实现完整 UAX #29 grapheme segmentation。SSH PTY 与 Telnet 的字节/类型协商由 RFC 定义。xterm 文档只作非规范性互操作参考。
- **推断与未知**：终端核心适合与 transport、窗口工具包及平台 PTY 隔离，由字节解析器、cell model 和 renderer 构成。目标 2.7.0 的序列覆盖、Unicode 宽度策略、UTF-8/C1 处理、设备响应、输入编码、历史缓冲、异常恢复、线程和性能均未确认。README 的 vttest 声明不能替代这些证据。

## 模块与线程边界

1. **Transport adapter** 传递应用字节、错误和 transport 自身支持的可选尺寸能力，不解释终端控制序列。终端核心作用于当前 active `ByteSession`：Serial、Raw TCP、Telnet 或 SSH。各 transport 的配置、安全和协议契约分别由其文档定义；本文件不重写这些契约。
2. **Transport worker** 独占各自的设备/socket/libssh 对象并处理 I/O。RX 进入 transport 的有界队列；满时按该 transport 契约丢弃并累计可见计数。Telnet 在 codec 层剥离协议控制字节后才把应用字节交给终端；其他 transport 按其已定义的字节边界供给终端。应用不假设所有 peer/设备都能施加背压。
3. **Parser 与 Terminal Model** 在拥有 UI 的线程运行。UI 每次仅由 active session 的 `takeReceivedBytes()` 唯一消费 RX 队列；不得由 transport、文本 decoder 或其他路径并行消费。parser/model 不持有串口、socket、Telnet worker 或 libssh 对象。
4. **Terminal I/O Mapper** 处理键盘/粘贴输入和有限设备响应。键盘、粘贴及 DSR 响应都经 active `ByteSession::sendBytes()`；Telnet facade 在该调用路径编码应用数据，具体协议控制由 Telnet 规格定义。Parser 只在 UI 线程调用 send API；若未来将 parser 移出 UI 线程，必须改为排队的响应 API。
5. **Renderer / Input View** 在 UI 线程读取模型并合并绘制，不按每个字节或 cell 排入无限 GUI 事件。模型与 Qt widget 分离。

共享终端 UI 每 16 ms 最多从 active session 取 64 KiB；Serial、Raw TCP、Telnet、SSH 的应用 RX 队列均按各自已定义的有界策略处理，超限损失须可见。解析工作每 tick 最多消费 64 KiB，尚未消费数据留在有限入口队列。用户输入和允许的响应经 active `ByteSession::sendBytes()` 进入对应的有界 TX 路径；拒绝时显示错误，不静默重试。尺寸能力遵循 transport：Serial 与 Raw TCP 不发送远端 resize；Telnet 按现有 Telnet v1 contract 以 NAWS 更新可见 cell 几何且不声明 TTYPE；SSH 继续使用 SSH v1 固定 `TERM=dumb`，并按 SSH v1 contract 更新 PTY 尺寸。终端规格不改变各 transport 的连接参数。

## v1 字节编码与解析规则

- 文本按 UTF-8 解码，仅支持 7-bit ESC 表示的控制序列；不提供单字节 C1 模式。原始 `0x80–0x9F` 按 UTF-8 输入字节处理，不能作为 C1 控制解释。
- 解析状态跨任意输入块保留，故拆分 UTF-8 scalar、ESC、CSI 或控制串不改变最终结果。Ground 中遇到 ESC 或 C0 控制字节而 UTF-8 decoder 尚有未完成 scalar 时，先输出一个 U+FFFD 并将该未完成 scalar 计为一次非法序列，再处理控制字节。其他非法 UTF-8 按 Unicode Core Specification 13.0.0 §3.9.6 的 D93b maximal-subpart 规则替换：每个最长初始合法前缀（或一个无法继续的单字节）产生一个 U+FFFD，decoder 随后从该子序列之后继续。非法序列计数等于因此输出的 U+FFFD 数。
- UTF-8 规定性向量：`E0 80 41` → `U+FFFD U+FFFD A` / invalid-UTF8 +2；`ED A0 80` → 3 个 U+FFFD / +3；`F0 80 80 41` → `U+FFFD U+FFFD U+FFFD A` / +3；`F4 90 80 80` → 4 个 U+FFFD / +4；有效截断前缀 `E2 82` 在 EOF → 1 个 U+FFFD / +1。剩余非法 continuation byte 各自重新处理；有效 ASCII 保留。组合标记与 General_Category 判定固定使用 Unicode 13.0 数据，不依赖各平台 Qt runtime category。
- 在 Ground/Escape/CSI 中，支持的 BEL/BS/HT/LF/VT/FF/CR 执行各自定义动作并保持当前 parser 状态；CAN/SUB 取消未完成 Escape/CSI（包括超长 CSI discard），累计一次 parser-abort 并回 Ground；ESC 丢弃未完成 Escape/CSI（包括超长 CSI discard）、累计一次 parser-abort，并开始新的 Escape。Ground 中 CAN/SUB 不显示，只累计一次 ignored-control。上述三种状态中的其他不支持 C0 和 DEL 均不显示、每个字节累计一次 ignored-control 并保留当前状态。字符串态的 CAN/SUB 中止任何未完成字符串（包括超限 discard），累计一次 parser-abort 并回 Ground。除形成 ST 的 ESC `\\` 外，字符串态其他 C0/DEL 不显示、每字节累计一次 ignored-control。字符串中的 ESC 若后续不是 `\\`，只为该 ESC 累计一次 ignored-control，跟随字节继续按 opaque payload 扫描，不泄漏到文本。
- EOF/断开时，尚未完成的 UTF-8 scalar 输出一个 U+FFFD 并累计一次 invalid-UTF8；每个尚未完成的 Escape、CSI、字符串或字符串 discard parser 状态各累计一次 parser-abort，不显示残余字节。opaque 字符串内容不送入 UTF-8 decoder，因此不会再对同一字符串字节重复计 invalid-UTF8。EOF 后清空 decoder/parser 暂存状态；其他错误 UTF-8 仍按 Unicode 13 D93b maximal-subpart 规则计数。
- 计数器定义：`invalid-UTF8` 对每个 maximal subpart 替换计 1；控制字节打断未完成 UTF-8 时，对被替换的未完成 scalar 计 1。`ignored-control` 对每个被忽略的 C0/DEL 字节计 1；Ground CAN/SUB 和字符串态非 ST 的 ESC 各计 1。已由控制序列处理的字节、opaque payload 普通字节和被丢弃的未知完整 ESC/CSI 不计 ignored-control。`parser-abort` 对被 CAN/SUB 中止的未完成 Escape/CSI/字符串（含超长 discard）、被 ESC 重启的 Escape/CSI（含超长 CSI discard）、以及 EOF/断开时仍未完成的 parser 状态各计 1。正常收到 final byte 结束 CSI/Escape discard 或收到合法 terminator 结束字符串均不计 parser-abort。`overlong-csi` 在 CSI 长度首次超过 256 bytes 的那个 CSI byte 上计 1；`overlong-csi-parameters` 在第 33 个参数首次被引入时计 1；`overlong-escape` 在 Escape sequence 第一次超过 32 bytes 时计 1。各超限计数之后只进入 discard，不重复计同一超限事件。`overlong-string` 仅在某串 payload 第一次超过限额时计 1。各计数器统计彼此独立的事件，同一字节可以触发不同计数器各自的一次事件，但同一事件不得在同一计数器重复计数。EOF 对 decoder 与 parser 各自未完成的状态计数后清空状态。
- 解析器状态至少包括 Ground、Escape、EscapeIntermediate、CSI 参数/中间/忽略、CSI discard、OSC、DCS、SOS、PM、APC 及对应 discard 状态。未知或不支持的完整 ESC/CSI 序列安全忽略。Escape 序列总长度上限为 32 bytes（含 ESC introducer、intermediate 和 final）；首次越限后 `overlong-escape` 加 1，丢弃到 final byte 或 CAN/SUB/ESC，期间不输出文本。final 正常结束 discard 不计 parser-abort；CAN/SUB 取消未完成序列计 parser-abort +1 并回 Ground；ESC 计 parser-abort +1 并开始新 Escape；EOF 仍未结束时计 parser-abort +1。超长 CSI 丢弃至一个 final byte（`0x40–0x7E`）或 CAN/SUB 后才返回 Ground；丢弃期间不把字节重新解释为文本。
- CSI 最多 32 个参数、总长度最多 256 bytes。空字段也计一个参数；当分隔符将引入第 33 个参数时，立即计一次 `overlong-csi-parameters`，整条 CSI 不执行并进入 discard，直到 final byte、CAN、SUB 或 ESC。final 结束 discard 不计 parser-abort；CAN/SUB 中止计 parser-abort +1 并回 Ground；ESC 中止计 parser-abort +1 并开始新 Escape；EOF 仍处于 discard 时计 parser-abort +1。长度上限和参数上限是独立事件；若同一 byte 同时越过两个上限，各自计数一次。数值饱和至 65535，超出屏幕范围时再夹紧。CSI 长度从 ESC `[` introducer 开始，计入 introducer 及当前 CSI 状态已消费的所有 sequence bytes，包括参数、中间、final，以及在 CSI 中执行或忽略并保留该状态的 C0/DEL。CAN/SUB 和 ESC 优先作为中断/重启控制，不计入被取消 CSI 长度：CAN/SUB 中止并计 parser-abort 后回 Ground；ESC 中止、计 parser-abort 并开始新的 Escape。其他 byte 先按当前 CSI 状态分类：支持的 C0 先执行动作并保留 CSI；不支持 C0/DEL 先忽略并计 ignored-control；其余 sequence byte（含参数、中间、final）正常消费。再把该 byte 计入 CSI 长度；若总长首次超过 256，`overlong-csi` 加 1 并进入 discard，discard 中不显示任何字节到文本。若越限 byte 本身是 final byte（`0x40–0x7E`），丢弃整条 CSI 并立即回 Ground，不分派或执行该 final 对应命令，也不增加 parser-abort；否则丢弃后续 sequence bytes，直到 final byte 正常结束并回 Ground。若 final byte 使累计长度仍小于或等于 256，则正常分派/执行该 CSI 并结束回 Ground。discard 中的其他 C0/DEL 仍按状态规则处理并保持 discard；CAN/SUB 中止 discard、计 parser-abort 后回 Ground；ESC 中止 discard、计 parser-abort 并开始新的 Escape；EOF 仍处于 discard 时计一次 parser-abort。缺省参数按下表定义；对移动/计数操作，缺省值或零值均视为 1。只在私有模式处接受 `?` 前缀；不支持的前缀、中间字节、参数形式或序列忽略。SGR 的冒号子参数形式不支持。

### 支持的控制操作

| 输入 | v1 语义与默认值 |
|---|---|
| C0 `BEL BS HT LF VT FF CR` | BEL 消耗但不发声；BS 左移一列并夹紧；HT 到下一个 8 列制表位，若没有则到最后一列；LF/VT/FF 向下索引一行并保留列；CR 移到第 1 列。索引越过滚动区底端时滚动该区。 |
| ESC `D E H M 7 8 c` | D=index；E=下一行并回列 1；H=设置当前列制表位；M=反向索引；7/8 保存并恢复游标及 rendition；c=全复位两屏、模式、制表位、滚动区、游标及 rendition。 |
| CSI `A B C D E F G H f` | 游标上/下/右/左、下/上行并回列、绝对列、绝对行列；坐标对外 1-based。列移动夹在 viewport 内；默认模式下垂直移动夹在 viewport 内。Origin mode 开启时，A/B/E/F 相对垂直移动夹在滚动区内；H/f 地址行相对滚动区顶部并夹在该区内。DSR 6 的 row 相对滚动区顶部并夹在 1..滚动区高度内。H/f 的 row、column 缺省、空字段或数值 0 均映射为 1；例如 `CSI H` 到 (1,1)，`CSI ;5H` 到 (1,5)。未使用的额外参数忽略。 |
| CSI `J K X` | 擦除屏/行/字符，参数缺省 0；J/K 接受 0=游标至末端、1=起始至游标、2=全部。J 参数 3 清除主屏历史（备用屏不受影响）。X 缺省 1，从游标擦除指定数量。擦除写入当前背景色的空 cell，不移动游标。 |
| CSI `m` | SGR 缺省/空参数等同 0；0 恢复默认 rendition。1/3/4/7 分别开启 bold/italic/underline/inverse；22/23/24/27 分别关闭对应属性。30–37/90–97 选 8 色/亮前景，40–47/100–107 选 8 色/亮背景；39/49 分别恢复主题默认前景/背景。`38/48;5;n` 选择索引色，n 夹至 0–255；`38/48;2;r;g;b` 选择 RGB，各分量夹至 0–255。未知独立参数忽略。selector 为 5 时扩展色组由 selector 加 1 个分量构成，selector 为 2 时由 selector 加 3 个分量构成；缺分量、空字段或结构非法时整组原子忽略，不改变该组目标颜色。坏组只消费 38/48、selector 及其前面的有效分量；遇到第一个缺失/空/非法分量时，从该字段位置恢复独立参数解析，不吞掉后续参数。例如 `38;2;1;;31;4m` 不把 31 当蓝分量；空字段按普通 SGR 空参数=0 处理，随后 31、4 独立生效，且这些重新解析的独立参数会照常修改 rendition（该空字段执行 SGR 0 会复位 rendition）。未知/缺失 selector 时仅跳过 38/48 与 selector（若存在），后续参数继续独立解析并照常生效。默认 rendition 是无属性、主题默认前景和背景；擦除生成当前背景色的空 cell，全复位恢复同一默认 rendition。 |
| CSI `r S T @ P L M` | `r` 设置滚动区，默认 1..viewport rows，必须满足 top < bottom，否则忽略；设置后游标归位。S/T 在滚动区向上/下滚动，缺省 1。@/P 在当前行插入/删除字符，X 为擦除字符；L/M 在滚动区插入/删除行。数量缺省 1，夹至可影响范围，新增 cell 为空白。 |
| CSI `s u` | 保存/恢复游标与 rendition；恢复后游标夹紧到当前 viewport/滚动区。 |
| CSI `n` | 仅参数 5、6 产生 DSR 响应，格式见“响应与远端声明”。其他参数不响应。 |
| 私有模式 `?1 ?6 ?7 ?25 ?1049 ?2004 h/l` | 分别切换 application cursor keys、origin、autowrap、cursor visibility、alternate screen、bracketed paste。仅 `h/l` 有效；未知模式忽略。autowrap、光标可见、普通游标键默认开；origin、alternate screen、bracketed paste 默认关。重复设置幂等。?1049 开启时保存主屏游标并进入清空的备用屏，关闭后回主屏并恢复/夹紧主屏游标。?2004 只影响本地粘贴编码，以 `ESC[200~`、`ESC[201~` 包围粘贴字节；不访问剪贴板远端内容。 |

ESC 7/8 与 CSI s/u 共用一组保存的游标/rendition 状态。Tab stop 初始为每 8 列一处（第 9、17…列，1-based）；ESC H 可增设，ESC c 恢复默认。`?6` 开启时游标地址以滚动区为基准；关闭时以 viewport 为基准。

### 字符串控制与安全恢复

7-bit 起始符为 OSC=`ESC ]`、DCS=`ESC P`、SOS=`ESC X`、PM=`ESC ^`、APC=`ESC _`。OSC 以 BEL 或 ST 结束；DCS/SOS/PM/APC 仅以 ST（`ESC \`）结束。CAN（`0x18`）或 SUB（`0x1A`）中止任一控制串并返回 Ground。字符串中非终止的 ESC 字节与后续字节按 ST 判定规则处理。

v1 不执行、不解析语义也不显示任何 OSC/DCS/SOS/PM/APC payload，包括标题更改、OSC 52、OSC 8、图像或文件/窗口命令。payload 定义为 introducer 之后、terminator 之前的所有字节。8 KiB 限额只计算 payload 字节，不含 introducer 或 terminator；parser 不保存 payload，判断 ST 时最多暂存一个 pending ESC。若 pending ESC 后接反斜杠构成 ST，则 ESC 和反斜杠都不计入 payload、ignored-control 或 overlong-string；若后续不是反斜杠，该 ESC 成为 payload，并按规则累计一次 ignored-control，跟随字节继续作为 payload 扫描。第一次使 payload 总字节数大于 8192 的 payload 字节使 `overlong-string` 加 1 并进入对应 discard-to-terminator 状态；后续字节不重复计数。若越限字节是非终止 ESC，它同时触发 `ignored-control` +1 与 `overlong-string` +1。ST lookahead 中的 ESC 不会提前计入 payload；只有确认它不是 ST 起始后才归入 payload。EOF 时若字符串仍有 pending ESC，因为没有后续反斜杠可形成 ST，该 ESC 结算为一个 payload byte 并累计 `ignored-control` +1；若它使 payload 首次超过 8192，同时累计 `overlong-string` +1；此前已超限则不重复累计。随后未闭合字符串另累计一次 `parser-abort`，并清空 pending 状态。超限后继续扫描正确 terminator 或 CAN/SUB，再返回 Ground；正常 terminator 结束不计 parser-abort，CAN/SUB 取消超限 discard 时计 parser-abort +1，EOF 仍在 discard 时也计 parser-abort +1。discard 期间 payload 永不泄漏到文本。BEL 仅结束 OSC；DCS 等串中的 BEL 是 payload，不会结束该串。上述安全边界和恢复规则是本项目设计选择，不是目标样本事实。

## Cell、游标、滚动与尺寸语义

- Terminal Model 创建时初始 viewport 为 80 列 × 24 行。UI 字体和布局就绪后，以实际可见 cell 几何 resize；有效尺寸范围为 1..500 列、1..200 行。串口连接不触发也不发送远端 resize。每个主/备用屏各一个网格；外部坐标 1-based，内部需保持一致映射。主屏保存最多 10,000 行且最多 200,000 个逻辑 cell 的滚屏历史；这不是字节上限。滚轮可回看，持续输出时保持查看位置，滚回底部恢复跟随。备用屏不写入历史，也不响应历史滚轮。
- 自动换行默认开，采用 delayed wrap：写到最后一列后只置 pending-wrap；下一可显示 scalar 到来时先换行/必要时滚动。autowrap 关闭时继续覆盖最后一列。宽度为 2 的 scalar 若在多于 1 列的 viewport 最后一列且 autowrap 开则先换行；若 autowrap 关则在最后 cell 写 U+FFFD（宽度 1），不产生越界半个字符。viewport 只有 1 列时，宽度为 2 的 scalar 无法在换行后容纳，统一在唯一 cell 写 U+FFFD（宽度 1），autowrap 开关均如此。
- 按 Unicode scalar 写字符，并将组合标记附着到前一个有效 spacing cell。有效 base 必须是非 continuation、包含 spacing scalar 的 cell；未写入的空 cell 不是 base，擦除产生的普通空格 cell 是有效 base。若没有有效 base（例如空屏上先经 CSI C 移动再收到组合标记），写成 U+25CC dotted circle 加该标记，作为一个可见 cell；每 cell 的组合序列最多 64 UTF-8 bytes，超出的标记丢弃并计数，不另建 dotted-circle cell。不实现 emoji ZWJ grapheme；ZWJ 按零宽 scalar 处理，不触发 grapheme 合并。Unicode 13 East_Asian_Width 的 W/F 为双列，Ambiguous 按窄列，其余可显示 scalar 为单列；组合标记宽度为零。
- Resize 限制到硬上限。缩小时主屏和备用屏各保留底部最近行，主屏有输出时被裁掉的顶部行进入历史；裁掉右侧列，游标及保存游标夹紧；滚动区重置为全屏。扩大时在右侧补列、底部补空白行；历史按原宽度保存，显示时截断或补空白，不 reflow。tab stop 保留仍在范围内的项，新列按每 8 列默认规则补充。
- 全屏/行/字符擦除只改 viewport cell；滚动、插入/删除行列只影响规定的滚动区或当前行。双列 cell 被部分擦除/裁切时，残留半格改为空白，禁止显示孤立宽字符尾格。主屏与备用屏内容分别保留；两屏共享当前 viewport 尺寸，并在 resize 时各自按上述规则裁剪或补空白。备用屏首次进入时清空，退出返回之前的主屏内容。

### 连接生命周期、清屏与当前实现状态

- `finishInput()` 只结束本次输入流：对未完成 UTF-8 scalar 输出规定的 U+FFFD 并计数，对未完成 parser 状态按前述 EOF 规则计数，然后清空 decoder/parser 暂存；它不清除 cell model。断开后最后画面保持可查看。
- 每个新连接 generation，以及切换 active transport 后，在该 generation 的第一批 RX 字节进入 parser 前，必须 reset parser 与 model。reset 覆盖 primary/alternate screens、当前与保存游标、rendition、scroll region、各私有模式、tab stops、pending wrap 及 parser/decoder 状态，禁止上一连接状态泄漏。切换后仍按当前 viewport 几何初始化/调整 model。
- UI 的 Clear Screen 命令仅清除当前 active screen 并将该 screen 的当前游标移到 home；不清除 inactive screen，不改变保存游标、rendition、scroll region、模式、tab stops、parser 或 transport 状态。它不同于 ESC `c` 全复位。
- 鼠标左键拖动选取当前可见网格，选区含两端 cell、跨行使用换行分隔，宽字符续格不重复复制；Ctrl+Shift+C 将选区写入剪贴板，Ctrl+C 始终发送 0x03。输入数据、滚动、窗口尺寸变化和屏幕切换会清除选区；暂停显示快照时不支持选区。选区限于可见网格，不自动跨视口滚动。
- Ctrl+Shift+F 打开终端查找，Ctrl+Shift+G/H 查找下一项/上一项并在两端循环；逐行、不区分大小写的字面匹配限 256 个 UTF-16 code unit，拒绝仅空白查询，不跨行，不搜索缩窄后被裁切的列。主屏包含其有界历史，备用屏仅搜索备用网格；定位匹配并用选区高亮、允许复制。输入、手动滚动、调整尺寸或鼠标选区使当前定位失效，搜索词保留到连接重置；F3 等按键继续交给远程程序。暂停快照时不能查找。
- **本切片实现事实**：连接开始和 transport 切换时，UI 在新输入前 reset parser/model；断开 `finishInput()` 保留最后屏幕；Clear Screen 只清活动 screen 并 home 活动游标。ESC 序列有 32-byte 上限与 discard 恢复，CSI 有独立 256-byte 与 32-parameter 限额，超限参数立即 discard；组合 Mark 判定使用固定 Unicode 13.0 数据；畸形 SGR 扩展色组不改该颜色，并从首个空/坏字段继续解析独立参数。
- **未完成验收**：上述契约目前有核心向量覆盖，但尚未通过 GUI/设备/协议互操作或 Windows/macOS 原生运行验收；高层验收计划中其余 cell、屏幕、线程、键盘与 transport 项仍需按平台逐项执行。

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

终端核心不重写 transport 的远端声明：Serial 与 Raw TCP 没有远端终端类型或 resize 协商；Telnet v1 不声明 TTYPE，NAWS 仍按现有 Telnet v1 contract 更新可见 cell 几何；SSH v1 继续固定使用 `TERM=dumb`，并按 SSH v1 contract 随 viewport 几何更新 PTY 尺寸。不得因本终端的有限能力而自行改报 xterm 类型或发送内部 profile/能力表。后续若改变声明名或能力矩阵，须另行更新 transport 规格；Telnet TTYPE 见 [RFC 1091](https://www.rfc-editor.org/rfc/rfc1091.html)。

## 平台边界与验收计划

| 平台 | 当前可复核事实 | 推断与待验收 |
|---|---|---|
| Linux x86-64 | 官方包为 ELF64 且含 Qt SerialPort `.so`；公开 checkout 有 `UnixPty` 与通用 PTY 接口。 | 终端行为未知；新应用的 parser/UI/串口集成与本机串口开发依赖均需构建和 loopback 验收。 |
| Windows x86 | 官方包为 PE32 且含 Qt SerialPort DLL；checkout 有 Windows PTY 路径。 | 终端行为、构建、串口 loopback、worker/UI 线程边界均待原生验收。 |
| Windows x86-64 | 官方包为 PE32+ 且含 Qt SerialPort DLL；checkout 有 Windows PTY 路径。 | 与 x86 分别验收，不能由单一架构推断。 |
| macOS x86-64 | 官方包为 Mach-O 且 bundle 含 Qt SerialPort framework；checkout 的 `Q_OS_UNIX` 路径包含待确认的构建条件。 | 终端行为、原生构建、串口 loopback 与窗口集成均待 macOS 验收；Linux 结果不能替代。 |

**原创高层验收矩阵（部分核心向量已实现）**：

1. 对控制项核验默认值、参数范围、坐标夹紧、滚动区、擦除和屏幕转换；覆盖 Origin mode 下 A/B/E/F、H/f 和 DSR 6。逐 cell 确认 `CSI H`→(1,1)、`CSI ;5H`→(1,5)、`CSI 0;0f`→(1,1)。验证 32 参数 CSI 可进命令分派；分隔符引入第 33 参数时整条命令不执行、`overlong-csi-parameters` +1 并 discard 至 final/CAN/SUB/ESC。
2. CSI 长度向量覆盖总长第 256 byte（含 final）正常执行与第 257 byte 越限；若第 257 byte 是 final，命令不得执行、`overlong-csi` +1、不计 parser-abort。若越限 byte 非 final，则 discard 至 final。对 Escape、CSI、CSI discard、Escape discard、字符串、字符串 discard 分别输入 CAN 与 SUB，核对回 Ground 和恰好一次 parser-abort；对 ESC 则核对 Escape/CSI discard 中 abort 并启动新 Escape，而字符串中 ESC 按 ST/payload 规则处理。EscapeIntermediate 覆盖第 32/33 byte；33rd final 只结束 discard、不执行序列，CAN/SUB/ESC/EOF 按规则计数。
3. 对非法 UTF-8逐块/分块核对 `E0 80 41`、`ED A0 80`、`F0 80 80 41`、`F4 90 80 80` 和 EOF `E2 82`：结果分别为 2、3、3、4、1 个 U+FFFD，invalid-UTF8 计数相同，ASCII `A` 保留；组合标记数据应与固定 Unicode 13.0 表一致。
4. 字符串状态向量覆盖 8192/8193 payload byte、pending ESC + EOF、超限 byte 为非终止 ESC、正常 ST/OSC BEL、超限后 CAN/SUB/EOF。验证 8193rd payload byte 只触发一次 overlong-string；若其为非终止 ESC，同时 ignored-control +1；pending ESC 于 EOF 结算为 payload/ignored-control 后，对未闭合串 parser-abort +1；terminator 的 ESC `\\` 不计 payload。每个状态均核对计数、恢复状态和不泄漏文本。
5. 覆盖尺寸 1×1、硬上限、缩小保留底部/左侧、扩展补空白、游标夹紧、双列字符擦除/裁剪、组合标记附着、clear-screen 只清 active screen/home active cursor、inactive screen/cursor 与模式不变、连接 generation reset 和断开保留最后画面。
6. 精确核对键盘映射、Ctrl/NUL（包括 Control|Shift 的 Ctrl+@ 事件输入路径）、Alt 文本、粘贴换行规范化和 bracketed-paste 包围字节；核对 DSR 5/6 响应字节、带正负号的 malformed DSR 无响应、其他查询无响应。断言 parser/model/sendBytes 在 UI 线程，所有 worker 只在所属线程操作设备/socket/libssh，RX 仅由 active session 的 UI `takeReceivedBytes()` 路径消费，超限计数可见。
7. 按 Serial、Raw TCP、Telnet、SSH 分别验收共享 parser 和 sendBytes 路径；核对 Serial/Raw TCP 不发送远端 resize、Telnet 发送 NAWS 但不声明 TTYPE、SSH 仍声明 `TERM=dumb` 且更新 PTY 尺寸。随后逐平台使用获授权的虚拟串口/网络/PTY 对端核对固定字节与 resize。当前串口虚拟回环、协议互操作以及 Windows/macOS 原生验收均未完成。

当前 `app/tests/TerminalCoreTests.cpp` 实现并运行了上述第 1–5 项中的核心向量子集：D93b 边界字节逐字节喂入、截断 UTF-8 EOF、ESC 0x30–0x3F final/32–33 byte、CSI 256–257 byte 与 32–33 参数/H/f 默认值、CSI 参数/长度 discard 和字符串 discard 上 CAN/SUB 恢复及恰好一次 abort 计数、坏 SGR 颜色组恢复、OSC 8192–8193/pending ESC EOF、Unicode 13 Mark 固定性、parser/model reset，以及清空备用屏后主屏游标不变。新增向量覆盖历史容量及淘汰、回看锚定、宽字符裁剪、部分滚动区、备用屏与 resize；`terminal-widget-scroll-vectors` 在 Qt offscreen 环境发送滚轮事件，覆盖角度与像素增量及模式切换。Linux 定向 CTest 通过；offscreen 事件不代表桌面视觉或物理触控板验收。本轮未运行目标 vttest、WindTerm 样本或协议对端；表中其余验收项仍是待执行计划，且不复制完整第三方测试集。

## 参考路径与标准

- 公开仓库：[`README.md`](../../README.md#term)、[`src/README.md`](../../src/README.md)、[`src/Pty/Pty.h`](../../src/Pty/Pty.h)、[`src/Pty/UnixPty.h`](../../src/Pty/UnixPty.h)、[`src/Pty/WinPty.h`](../../src/Pty/WinPty.h)、[`src/Protocols/TelnetProtocol.h`](../../src/Protocols/TelnetProtocol.h)、[`src/Utility/CircularBuffer.h`](../../src/Utility/CircularBuffer.h)、[`app/SerialSession.h`](../../app/SerialSession.h)、[`app/README.md`](../../app/README.md)。
- 控制函数：[ECMA-48 第五版 (1991)](https://ecma-international.org/wp-content/uploads/ECMA-48_5th_edition_june_1991.pdf) 与 [Ecma 标准说明](https://ecma-international.org/publications-and-standards/standards/ecma-48/)。规范是通用基础，不表示本项目或目标完整实现。
- Unicode：[Unicode 13.0 Core Specification PDF](https://www.unicode.org/versions/Unicode13.0.0/UnicodeStandard-13.0.pdf) §3.9.6 / D93b（maximal subpart）、[Unicode 13.0 版本页](https://www.unicode.org/standard/versions/Unicode13.0.0/)、[UAX #11](https://www.unicode.org/reports/tr11/tr11-38.html)、[UAX #29](https://www.unicode.org/reports/tr29/tr29-37.html)。
- Transport/Telnet 类型：[RFC 4254](https://www.rfc-editor.org/rfc/rfc4254.html)、[RFC 854](https://www.rfc-editor.org/rfc/rfc854.html)、[RFC 1073](https://www.rfc-editor.org/rfc/rfc1073.html)、[RFC 1091 Telnet Terminal-Type Option](https://www.rfc-editor.org/rfc/rfc1091.html)。
- 非规范互操作参考：[XTerm Control Sequences](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html)，可核对 SGR、功能键和 bracketed paste 的公开协议语境。它不是 WindTerm 行为证据；上表的选择属于本项目，不取用实现代码、目标输出或资产。
