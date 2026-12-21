# PRIME 进度

设计见 [plan.md](plan.md)。本文按阶段记录实现、与设计不同的决定、关键测量和尚未解决的问题；逐项测试记录见 git 历史。

## 概况（2026-12-21）

- M0–M7 完成，M9 完成韩文两套式、五种双拼方案，M10 完成第一、二步。M8（实机兼容性与发布）未开始。
- `scripts/build.ps1 sdl -Test`：29 组 CTest（主机单元测试、安装、方法发现、Notepad、字体、各方法的 harness 回归用例等）全部通过。
- 拼音整句评测 `tests/harness/pinyin_eval.txt`：97 / 98（唯一错误为"喝 / 和"，见 M3）。
- `uefi-x64`、`uefi-aa64`、`win-x64`、`win-x86`、`win-arm64` 构建无警告。
- 只在 QEMU（OVMF / AAVMF）和一台 Windows 11 x64 上验证过，没有在实体固件上运行。

## Windows 编辑器的输入范围判断（2026-12-21）

- 普通编辑器不再需要逐个匹配窗口类名。缺少输入范围时只在能检查窗口且没有选中文本时学习。原生编辑框检查密码样式和动态掩码，范围标记为密码、PIN、隐私或查询失败时不读取或写入学习记录。
- Windows 11 x64 使用临时副本和应用本地 COM 清单验证 Notepad3 7.26.602.1 与经典记事本，确认两者都加载了打包的 DLL。各自使用独立的空用户目录，`shi3 shi1 shi1 shi2 shi1` 均得到「事事事是事」，重启后 `shi1` 均得到「事」。未修改系统注册或现有安装。x64、x86 TSF 宿主覆盖自定义编辑器、非空选区、无窗口、密码、查询异常和隐私切换。

## 自动调频和 Windows 学习开关（2026-12-21）

- 复用 `PRIMEUSR` v1 的使用次数和逻辑时钟，同码学习结果按有上限的对数词频、近期奖励和衰减排序。旧记录无需迁移。形码只记录重码的精确匹配，音码记录首选确认和分次选择组成的词组，日语记录焦点文节与显式选择。混输重复确认已学首选会累加次数，普通默认首选不新增 Smart 偏好票。静态词典和整句解码不变。
- PrimeSetup 新增所有用户共用的“启用输入学习和自动调频”复选框和 `--learning=on|off`，默认关闭。仅改开关时只更新安装目录 `prime.ini` 的 `[windows] learning`。设置在应用重启后生效，关闭后保留各账户已有的明文词典。经典记事本的普通 Edit 在插入点返回 `S_OK` 和 `VT_EMPTY`，已兼容该情况。未标记的敏感文本仍无法可靠识别。
- SDL CTest 29/29，拼音 97/98，QEMU x64 `PrimeTest.efi learn` 32/32。Windows x64、x86 TSF 宿主通过多进程学习、锁冲突、关闭学习及隐私测试。Windows 11 x64 经典记事本临时副本用应用本地 COM 清单加载新 DLL，`shi3 shi1 shi1 shi2 shi1` 得到「事事事是事」，重启应用后关闭学习得到「是」，再开启得到「事」。未改系统注册。
- 安装测试模式下验证图形界面、选择安装、重装、单独改开关与卸载。测试中清单原子替换偶发失败，已对共享冲突和拒绝访问做有限重试。之后连续 6 轮安装回归通过，持续占用配置文件时报告失败且原文件不变。

## 混输候选来源标识（2026-12-20）

- `[mixed]` 下的 `table_label`、`phonetic_label` 和 `user_label` 分别控制形码、音码和学习候选的标识。随附配置为「五」「拼」「习」，`show_source` 默认关闭。单项可留空，最长 15 个 UTF-8 字节。
- harness 增加 `@hints on` 和 `@hints off`，可核对候选编号、选中状态和注释。实际词典开启标识后验证了学习、隐私输入、反查码和补全后缀。QEMU x64 的 PRIME Notepad 验证自定义「五笔」「拼音」「已学」以及「你好 拼音 wqvb」的显示和上屏。扩展混输评测覆盖 177 个同码音节和 4,115 个长简拼，排序检查全部通过。

## 输入法配置与构建（2026-12-20）

- Windows 安装预检、注册和 TSF 激活共用从 `data/prime.ini` 生成的默认配置。缺少语言项时使用内置列表，显式空值禁用该语言。`[method_fallbacks]` 支持自定义单步替代，默认用于日文完整版和精简版。
- Core 和 PrimeSetup 共用 `[method]` 元数据解析器。文件名与 ID 必须一致，名称为空、过长或含无效 UTF-8 时使用 ID。构建自动发现各组方法及同名 harness 用例，按词典依赖筛选。专用评测和词典生成规则仍单独维护。
- SDL、Windows x64、UEFI x64 和 AArch64 四个数据目录均核对了 15 份方法 INI 和 `prime.ini`。QEMU 两个架构验证三种双拼的切换与输入。x64、x86 TSF 宿主验证默认顺序和自定义替代。安装测试模式下缺少 `zh_CN` 时分别单装自然码、搜狗、智能 ABC 均成功，显式留空时拒绝单装。未修改系统安装。

## 自然码、搜狗和智能 ABC 双拼（2026-12-20）

- `methods/shuangpin/` 新增 `zrm`、`sogou`、`abc`，依次追加到 SDL、UEFI 和 Windows 简体中文的切换列表。沿用现有双拼引擎和全拼词典。自然码用 `y` 输入 ing，搜狗用分号。智能 ABC 用 `a/e/v` 输入 zh/ch/sh，`eh` 同时表示 chang 和罕见的独立音节 eh，luan 和 lvan 共用 `lp`。
- `shuangpin_eval` 核对全部 424 个音节，自然码 432 组、搜狗 437 组、智能 ABC 425 组键码均通过。实际词典分别通过 20、22、23 例。三套方案按原拼音和目标字读音转码的整句评测均为 97/98，唯一错误与全拼相同。
- QEMU x64 和 AArch64 的 PRIME Notepad 在三种方案间切换并输入「北京明天见；中国人」。Windows x64 和 x86 TSF 宿主验证切换、学习与隐私输入。多架构包在安装测试模式下分别单装和合装三种方案，均只有一份 `pinyin.dict`。旧版 `prime.ini` 需手动补充方法列表。未修改系统安装。

## 双拼第一阶段（2026-12-20）

- 新增 `flypy`（小鹤双拼）和 `mspy`（微软双拼）。两者与全拼在同一 Engine 内共享 `dict/pinyin.dict`。安装时可独立选择，学习文件按方法 ID 隔离。声母、韵母、零声母和例外均在 `methods/shuangpin/*.ini` 配置，不改变词典格式和 EFI Protocol。保留原来的切换顺序，在末尾追加两种双拼。
- 组字显示实际双拼码，支持末音节补全、分段选择和撤销。微软双拼用分号输入 ing，完整音节后再按分号提交标点。两套方案均将 lo / luo 映射到 `lo`、luan / lvan 映射到 `lr`，eh 用 `eh`。暂不支持全拼混打、双拼简拼、展开显示全拼或小鹤音形。
- `shuangpin_eval` 用逐音节回显词典验证 424 个音节，小鹤 432 组、微软 443 组键码均通过。实际词典 harness 分别通过 35 和 42 例。按目标字读音和原始拼音串切分并转码 `pinyin_eval.txt`，两种双拼均为 97/98，仍错「喝 / 和」。单元测试覆盖共享文件只读一次、自定义配置、无效映射和内存分配失败重试。
- QEMU x64、AArch64 的 PRIME Notepad 从小鹤切到微软后均得到「你好北京；你好」。Windows x64、x86 TSF 宿主验证切换、分号、跨进程学习与隐私输入。Windows 11 x64 用临时经典记事本副本和应用本地 COM 清单加载新 DLL，实际输入并保存「你好北京」和「你好北京；」。选择安装、重装与卸载在测试模式下通过，未修改系统安装或重新注册。

## 五笔拼音混输第二阶段（2026-12-19）

- 默认 Smart 保留四码候选，在第五码尝试智能顶字。`wqvbkhlgnihao` 末尾按一次空格可得「你好中国你好」。完整拼音、可继续拼读的末音节和词典简拼受到保护。首选简拼整词可排在孤立的扩展区字之前，例如 `jsj` 首选「计算机」。若两种解释都合理，仍建议手动确认边界。尚不支持任意混合串自动分段。
- 随附方法开启 `smart_overflow`、`adaptive`、`show_wubi`，可分别关闭。自适应只在显式开启学习时生效，复用混输用户词典的近期选择，无新文件或格式变动。五笔反查展示词典内最短编码，首次使用按方法建索引，当前五笔 86 码表约占 1.57 MiB 额外内存。
- 混输 84 例、纯五笔 55 例、纯拼音 68 例全部通过。两种拼音整句评测均为 97/98。新增 `mixed_eval` 回归，检查同码音节的首选和两方首屏覆盖、长简拼及反查提示。用 `python tests/harness/mixed_eval.py build/sdl/prime_harness.exe build/sdl/stage build/sdl/dictgen --exhaustive` 检查 177 个同码音节与 4,115 个前四码命中五笔的长简拼，均未提前上屏，排序符合预期。长简拼以纯拼音首选为对照，不代表词义准确率。
- Windows x64、x86 打包版 TSF 宿主通过方法切换、连打、跨进程学习、隐私输入及关闭自适应测试。未重新注册或在 Windows 记事本实测本阶段。QEMU x64、AArch64 的 PRIME Notepad 验证顶字、候选提示及长拼音，最终文本均为「你好中国你好软件开发」。x64 的 `PrimeTest.efi learn` 通过 32 项。

## 五笔拼音混输第一阶段（2026-12-19）

- 新增 `wubi_pinyin`，默认 Smart。拼音与五笔共用一次组字，按输入长度、拼写质量和学习结果合并候选。只在混输中关闭四码自动上屏及顶字。每次确认一个编码，连续拼音保留分段选择与撤销。
- 共用原有两份静态词典，按路径复用打开的文件，混输有独立用户词典。PrimeSetup 可单独安装混输，安装预检、界面容量和卸载计划均计算两份依赖并去重。升级沿用旧 `prime.ini` 时需把新 ID 加到对应的方法列表。
- SDL 的混输 54 例、纯五笔 55 例、纯拼音 68 例均通过。两种拼音整句评测均为 97/98，错误仍为「喝 / 和」。单元测试覆盖同文本不同消费位置、内存不足回滚、词典共享及错误处理。Windows TSF 测试覆盖混输学习持久化、隐私输入和方法隔离。
- Windows 11 x64 临时安装仅含混输的方法及两份词典。经典记事本输入 `wqvb`、`nihao`、`ruanjiankaifa`（各按空格）和 `ni2`，保存并读回「你好你好软件开发悄」。安装后的 x64、x86 TSF 宿主和 QEMU x64、AArch64 的 PRIME Notepad 得到相同文本。临时安装已卸载。未在实体固件、Windows 7 或 Windows ARM64 实测。

## UEFI Notepad 显示模式（2026-12-17）

- 点击标题栏或按 Ctrl+R 选择 GOP 分辨率和自动 / 1–4 倍缩放。Enter 试用，Ctrl+S 试用并请求保存，确认前按 Esc 或等待 10 秒回滚。写入失败仍保留本次设置。命令行支持 `--list-modes`、`--size WxH` 和 `--scale 0..4`。
- Notepad 和 Keyboard Inspector 共用 GOP Blt 分块输出，支持 PixelBltOnly。按最宽模式分配最多 64 行，内存不足时减少行数。可选尺寸下限 320×240，宽度受 LVGL 16 位字节跨度限制（XRGB8888 最多 16383 像素），高度上限 16384。默认保留可用的固件模式，退出时恢复原模式。高分屏的整屏重绘耗时仍取决于固件。
- QEMU x64 和 AA64 已检查组字中切换、Markdown 预览回滚、退出恢复、模拟 EFI 绝对指针点击和可写 FAT 配置读回。AA64 用诊断程序预设 3840×2160 后不带尺寸参数启动，在应用中切至 7680×4320。x64 只读 FAT 上保存失败后仍可临时使用新设置。未验证实体固件、鼠标及触摸屏。

## 中英文标点（2026-12-17）

- 拼音、五笔、仓颉、速成、粤拼和注音支持 Ctrl+. 切换标点，UEFI 另有 Ctrl+B。三个平台共用 `[ime] ascii_punct = false`。PRIME Notepad 和 Keyboard Inspector 显示 `[，。]` 或 `[,.]`，Windows 语言栏使用蓝色和绿色图标，并在文本和提示中标明模式。
- EFI Protocol 1.1 追加 `PUNCT_TOGGLE` 动作和 `HAS_PUNCT`、`ASCII_PUNCT` 状态位，结构大小不变。旧版常驻驱动需要重新加载才能使用新动作。
- 六种方法均有 harness 回归。QEMU x64 和 AArch64 验证了标点输出与状态栏，Windows x64 在 Notepad3 中实测拼音组字时切换、切到五笔后保持英文标点和切回中文标点。

## UEFI 静态资源加载（2026-12-17）

- UEFI 默认用 Zstd 1.5.7（级别 9，4 MiB 窗口，帧校验和）打包 8 份静态词典和两份 Unifont，合计 188.63 MiB → 83.34 MiB。原文件留在 `build/<preset>/raw/`。解压器每次最多读 256 KiB，直接写入最终缓冲区，只接受已知大小、最大 256 MiB 的单帧。仅在缺少压缩文件时回退到原文件。常驻词典内存、首个词典打开时机、TTC 随机读取和用户词典格式不变。
- `PrimeTest.efi bench` 逐个打开配置中的方法（每次新建引擎，开启 CRC、关闭学习），随后读取并校验两份 Unifont。输出固件读取次数、字节数及读取、解压、CRC、格式检查、初始化和总耗时。总耗时含文件打开和关闭，不含方法 INI 注册。与 `PrimeTest.efi learn` 分开运行。
- x64 QEMU TCG 同一程序、同一批数据单次对照，拼音原始文件 177 ms，压缩文件 386 ms，日语完整版分别为 602 ms 和 1154 ms。虚拟磁盘读取较快，模拟解压的开销超过读取节省。尚无实体机 U 盘数据。CRC-32 改为每字节查表一次，Windows x64 上以相同 Clang -O2 测拼音文件，预热后 7 次中位数从 61.8 ms 降到 33.2 ms。

## 共通的实现决定

- 输入法配置与词典分开：`methods/<id>.ini`（名称、引擎、词典、页大小、引擎选项、`[punct]`、`[preedit]`），改配置不需要重建词典。`prime.ini` 列出的方法启动时只解析 `[method]`，词典在首次选中时读取；打不开的方法 F11 会跳过。
- 词典格式（`include/prime_dict_format.h`，当前 v4）：节表 + 相对偏移 + 8 字节对齐；INFO（上游、版本、许可证）、ALPH（键字母表 → 稠密标签）、TRIE（双数组）、LINK（每个单元的最小子标签和下一个兄弟标签，字母表 ≤ 254 用 8 位，否则 16 位）、KIDX、ENTR（固定 8 字节，日语追加 lid / rid）、STRS、SYLL（音节表）；整文件 CRC-32。代价为 uint16，`500 × −ln p`。LINK 段让前缀遍历只走真实存在的子节点：410 个符号的合成词典全树遍历从 1209 降到 15 ns/键；兄弟标签必须递增，损坏的文件不会造成死循环。
- 「IME 关」即 Direct 模式，没有单独的 direct 方法。
- §6 的接口约定（按键消费、提交文本恰好取走一次、全有或全无的查询）由故障注入测试 `check_atomic` 验证：对每个引擎的按键序列在每一次分配处注入失败，返回 NOMEM 时状态、预编辑、文节、候选、待取提交文本都必须与调用前一致，重试结果与正常调用相同。各引擎在入口保存输入状态，失败时恢复。
- UEFI 构建为 Ninja 显式设置 `-MD -MT -MF`（Windows 上的 clang + Generic 平台默认不生成 depfile，改头文件后不会重新编译）。EFI 映像以 `/base:0` 链接（ImageBase 高于 1 MiB 时 EDK2 会打印 `ConvertPages: failed`）。
- 进入图形模式后日志只写内存环形缓冲区；致命错误时恢复文本控制台并打印日志尾部。

## M0：基础运行环境

clang/lld 工具链与 CMake preset、`scripts/build.ps1`（经 vswhere 使用 VS 自带的 LLVM / CMake / Ninja）；libc shim（mem\*、str\*、qsort、strto\*、snprintf、setjmp/longjmp、malloc）；UEFI 平台层（TextInputEx → TextInput 回退、GOP、指针、ESP 文件）；自写的 SDL3 显示驱动（LVGL 自带的只支持 SDL2）；`platform/common/prime_indev.c`；keymap 与 `[keymap.uefi]` 覆盖段；Unifont 加载器；Keyboard Inspector。

OVMF 实测：USB 键盘驱动置位 `EFI_SHIFT_STATE_VALID`；Ctrl+K 上报为 `'k'` 加 Ctrl 位（与 0x0B 都映射到 `segment_shrink`）；Shift+1 上报为 `'!'` 且不带 Shift 位，keymap 对非字母忽略 Shift。

未完成：`EFI_SIMPLE_TEXT_INPUT_PROTOCOL` 回退路径和 Shift 状态无效的情况只有单元测试；Linux SDL 构建未测；SDL 下的 Zenkaku 识别未在实体 JIS 键盘上验证。

## M1：IME Core + 五笔

`core/dictionary.c`、`core/trie.c`、dictgen `rime-table`、dicttool（`build / info / lookup / predict / bench`）、Engine / Context API（`include/prime_ime.h`）、Table Engine、标点（成对引号交替，数字后的 `. , :` 保持半角）、`tests/harness`。五笔86：99080 个键、136916 条、4.3 MB。

行为：补全候选排在精确匹配之后（最多 30 个，提示剩余编码）；四码唯一自动上屏；顶字上屏；空码时空格清空、回车或标点提交原始编码。QEMU 中从 vvfat 读取并 CRC 校验：x64 76 ms，AArch64 105 ms。

未完成：用户造词（rime-wubi 的 `stem`、encoder 规则）；通配键（rime-wubi 的 `z` 反查）。

## M2：Notepad

`prime_textbuf.c`（gap buffer、增量行索引、撤销合并、按词移动、查找，不依赖 LVGL）、`prime_textedit.c`（只画可见行、行号栏、选区、鼠标选择、单行模式）、`prime_textcodec.c`（UTF-8 / BOM / UTF-16LE/BE，LF / CRLF，保存时保持原格式）、`widgets/ime/prime_ime_ui.c`（内嵌 preedit、文节下划线、浮动候选窗）。平台层新增写文件（UEFI 原地写入后用 SetInfo 截断）和命令行参数。2.2 MB、13.7 万行的文件解码和建立行索引 54 ms。

决定：按键不走 `LV_EVENT_KEY`（不带修饰键）；textedit 是普通 `lv_obj` 加事件回调（v10 的类结构在私有头文件中）；不自动换行；剪贴板只在程序内部；路径相对 `EFI\PRIME\`，以 `\` 开头时从卷根开始。

未完成：Shift 状态无效的固件上不能用 Shift+方向键选择；没有鼠标滚轮和滚动条；光标按码点移动（组合字符中间也会停下）；撤销历史不设上限；没有文件浏览器。

## M3：中文全拼

dictgen `rime-pinyin`：luna_pinyin 读音 + essay 词表，无读音的词按 librime `EntryCollector` 规则自动编码（低于该字总权重 5% 的读音不用，每词最多 32 种组合）；编码后用 OpenCC t2s 转为简体，同一读音的一对多按读音选目标字（乾 qian 保持 乾，乾 gan → 干）。词典 v3 加 SYLL 段：424 个音节 + 55 个纠错拼写，332804 个键、493221 条，19.0 MB。

Phonetic Engine（`engines/phonetic/phonetic.c`）：音节图（完整、纠错、简拼、末音节补全）与 Trie 同时遍历得到 Lattice，Viterbi 求整句；候选为整句，然后是从当前位置开始的词。拼写惩罚：简拼 ln 10、补全 ln 20（同 Rime），纠错 500（lue / nue 是常见拼法，比 Rime 轻）。移植了 Rime syllabifier 的剪枝：比到达末尾的最优路径更差的拼写类型去掉，所以 `nihao` 不会出现 你好啊、`ni` 不会补全成 年。部分选择、Backspace 先删字母再撤销选择、标点先提交（高亮候选 + 其余部分的整句）。

rime-essay 与 rime-essay-simp：前者活跃维护、44 万词、19.0 MB、评测 97 / 98；后者 2021 年停更、24 万词、11.4 MB、96 / 98，且缺少新冠、元宇宙、内卷等近年新词。默认 essay + t2s（与 Rime 的 luna_pinyin_simp 做法相同，繁体方案复用同一数据），`-DPRIME_PINYIN_VOCABULARY=essay-simp` 可换小词典。

性能（桌面 Debug，每键重建整个 Lattice）：63 个字母的整句每键 0.8 ms，最坏情况约 5 ms。工作内存约 300 KB，首次输入时分配，切换方法时释放。输入上限 64 字节。

未完成：只有 unigram（`woxiangheyibeikafei` → 我想和一杯咖啡）；没有模糊音和键位纠错（`zhonguo`）；Lattice 不做增量更新，慢速固件上的延迟待实测；`'` 只限定边界，不保证分隔出的段按单个音节切分（`lie'` 可能切成 li e）。

## M4：日文输入

`engines/japanese/`：罗马字组合、整句 Viterbi、文节切分与编辑、F6–F10。词典 v4 保存左右词性 ID；构建使用 Mozc `add20269d1d3`，部署 Mozc、IPAdic、Okinawa Dictionary 的许可文本。每次最多组合 128 个读音码点，焦点文节按两侧词性取最多 32 条局部路径，候选按显示文本去重。调整边界时，受影响区间按指定断点重新解码，断点之后的部分可再切分，区间外的选择保留。组字和转换中输入法未处理的按键不交给编辑器。

| 版本 | 词条 | 大小 | 首选等于目标（233） | 正则匹配（40） | 排除匹配（35） |
|---|---:|---:|---:|---:|---:|
| 主机参考（16 位矩阵） | 1,217,443 | 73.5 MiB | 210 | 36 | 35 |
| full（连接代价按 128 量化为 1 字节） | 1,217,443 | 66.7 MiB | 209 | 36 | 35 |
| lite（普通词代价 ≤ 8500、专有名词 ≤ 5500） | 659,820 | 38.3 MiB | 193 | 35 | 35 |

`cmake --build --preset sdl --target japanese_eval` 复测：先把 7,155,625 个边界判断与 Mozc 逐对比较，再核对 5,350 个前后缀代价，逐条结果写入 `build/sdl/dictgen/mozc/evaluation/`。

未完成：预测、建议、跨文节候选排名；实机加载耗时。

## M5：EFI Protocol 与用户词典

- `protocol/prime_protocol.h`（GUID `06fd260f-8dd6-4c26-8849-d28b49b26668`，Revision 1.0）、`protocol/service.c`（静态断言保证数值和 1.0 结构体大小与 Core 一致）、`protocol/driver.c`（PrimeDxe.efi 约 115 KB，从自身目录读 prime.ini，有 Context 时拒绝卸载，ExitBootServices 后返回 `EFI_UNSUPPORTED`）、`protocol/client.c`（`[ime] driver = auto / resident / off`）。应用经客户端使用 IME，SDL 版也一样，因此 SDL 构建同样需要 EDK2 头文件。
- 客户端加载驱动时传 `quiet`，驱动不写 ConOut，以免覆盖图形画面。
- `core/userdict.c`：每个方法一个，所有 Context 共享；记录选词次数和最近使用次序（形码：编码 → 字；音码：输入 → 词，多次选择组成的整句另记为词组；日语：文节读音 → 文本），按调频得分排序，最多 4096 条，LRU 淘汰。学习不影响 Viterbi 的整句结果。
- 保存：`user/<id>.dict` 先写 `.tmp` 再改名，节流（默认 30 s）在协议调用内进行；只读介质上失败时修改留在内存，过一个间隔再试；从 `.tmp` 恢复后先提升为主文件。
- QEMU：先运行 Notepad 加载驱动，之后的 Keyboard Inspector 找到常驻驱动，打开拼音用时 3 ms（进程内引擎 328 ms）。`PrimeTest.efi learn` 在两种架构上 32 项通过。

未完成：驱动只在启动时读 prime.ini；应用异常退出未销毁 Context 时驱动无法卸载；Secure Boot 签名说明；实机 FAT 断电可靠性。

## M6：Markdown 预览

`deps/md4c`；`prime_md.c` 把 MD4C 回调整理成文档树（实体解码、中日文软换行不插空格、代码块 Tab 展开、嵌套超过 16 层并入最深一层）；`prime_markdown.c` 生成控件（spangroup 段落、自动换行的代码块、嵌套 flex 的列表 / 引用 / 提示块 / 脚注、grid 表格）。每次更新整篇重新解析，但保留首尾未变化的顶层块，流式追加通常只重建最后一块。Notepad 中 Ctrl+P 切换，进入预览前提交组字并滚动到光标所在的块。QEMU x64 中预览 plan.md（168 块）建立约 250 ms。

决定：代码块自动换行而不横向滚动（只用键盘无法单独滚动某个块）；表格不用 `LV_GRID_ALIGN_STRETCH`（LVGL 计算拉伸行高时不含 padding），自行计算行高。

未完成：链接跳转、复制代码块；鼠标滚轮；超大文件的控件数不设上限；表格最多 64 列，过宽时可能被裁掉。

## M7：繁体中文、粤语与地区字形

| 方案 | 引擎 | 数据 | 词条 | 大小 |
|---|---|---|---:|---:|
| 倉頡五代 `cangjie5` | Table | rime-cangjie + essay 字频 | 79,261 | 2.6 MiB |
| 速成 `quick5` | Table | 倉頡首尾码 + rime-quick 增补字 | 30,163 | 0.3 MiB |
| 粵拼 `jyutping` | Phonetic | rime-cantonese + essay-cantonese，去声调 | 697,379 | 33.7 MiB |
| 注音 `bopomofo` | Phonetic | luna_pinyin + essay（繁体），改写为大千键位 | 498,495 | 18.2 MiB |

- 引擎只加了通用能力：`[preedit]` 显示字根或注音符号；Table 的 `extended_charset`（同 librime charset_filter，倉頡默认隐藏 CJK 扩展区）；Phonetic 的 `delimiters` 与 `space_delimiter`（注音声调用于切分，不参与筛选），字母表中的字符在组字时优先于选字键（注音的 1 2 5 8 9 0，Shift+数字仍选字）。
- 字体：`deps/freetype` 只编译 base、sfnt、cff、psaux、pshinter、psnames、truetype、smooth，freestanding 下无需新增 libc 函数。`prime_fontfile.c` 块缓存，`prime_ftfont.c`（同一 face 多字号共享，每个字体一个 LRU 字形缓存），`prime_fontset.c`（`[font]` 配置、角色、回退）。一个 CJK face 约占 2.1 MiB LVGL 堆，一组字体（3 个 face + 缓存）不超过约 12 MiB。QEMU 中每组字体加载 80–130 ms，六种地区设置下 20 个地区差异字的截图互不相同；切换输入法时字形随之改变。

未完成：倉頡词组；注音的台湾词汇（McBopomofo）和声调筛选；粤拼声调输入；字距和 OpenType 特性（`locl` 等，地区差异只靠选 face）；切换地区时不保留旧 face；实机上的字体读取性能；CJK 扩展 B 覆盖不全。

## M9（部分）：韩文两套式

`engines/hangul/hangul.c`（不需要词典）：一次组一个现代音节，状态放在 context 的 union 中；收音后接元音时移到下一音节，双收音只移走后一半；不能作收音的 ㄸ ㅃ ㅉ 开始新音节；Backspace 逐字母删除；组字中的标点、Enter、方向键等先提交再交给应用。`methods/hangul/hangul2.ini` 定义键位和组合规则。`ime_toggle` 加上 `Hangul` 键。

决定：没有移植 libhangul（LGPL-2.1，不能静态链接进 MPL 的 EFI 映像），按 Unicode 音节公式重写；默认组合表沿用 Windows 韩文 IME（双辅音用 Shift，ㄱㄱ 不组合）。只支持现代字母（Unifont 与 LVGL 不能组合古谚文）。

未完成：汉字转换；三套式；UEFI 下 한/영 键被固件丢弃，用 F12；在 `de`、`fr` 布局上按的是该布局的字符而不是 US 键位。

## 键盘布局与字符补偿（§7.1）

`core/layout.c`、`layouts/{ansi,jis109,de,fr,uk}.ini`、HII 读取（`prime_uefi_layout_from_hii()`）、`prime_layout_remap()`；Keyboard Inspector 显示布局来源和补偿前的字符，启动日志列出无法输入的字符。补偿在 Core 中进行，平台层只读取固件布局和保存死键状态；SDL / Windows 由系统布局产生字符，不补偿。QEMU 中 `de`、`jis109` 布局的逐键输入正确。

未完成：Shift 状态无效时没有 AltGr 层；小键盘不补偿（AZERTY 上小键盘数字会变成 `&é"…`）；固件布局已本地化而 `layout = ansi` 时会被补偿回 US，需设 `firmware_layout = off`；只在 QEMU 中验证。

## M10：Windows TSF 前端

Excel 2007 首键修复。用五笔拼音在空白单元格直接输入 `pinyin`，首键开始组字后，Excel 会短暂清空文档焦点再回到原上下文。旧版此时提交了 `p`。按 F2 先进入编辑时输入正常。修复后，焦点为空时先隐藏候选，等异步编辑时再判断是否结束组字。实机使用 x86 诊断版确认直接输入能选到「拼音」，Esc 取消后单元格无残留。打包版 x86 和 x64 的 `tsf_uiless` 回归覆盖焦点恢复、焦点持续为空和切换到其他文档，x64 经典记事本验证空格上屏「拼音」。

| 部分 | 实现 |
|---|---|
| DLL | `platform/tsf/`：x64 约 300 KB，只导入 kernel32、user32、gdi32、advapi32、ole32、oleaut32（加 ntdll）；五个 profile：zh-CN（拼音、五笔、五笔拼音）、zh-TW（注音、倉頡）、zh-HK（粤拼、倉頡、速成）、ja-JP、ko-KR |
| 按键 | `platform/win32/win32_key_translate.c`；韩语 profile 下 VK 0x15 / 0x19 译为 Hangul / Hanja |
| 激活 | 识别 `ActivateEx` 和 `GetActiveFlags` 的标志，支持仅 UIElement 激活，记录控制台和沉浸模式，拒绝安全模式和无 COM 激活。完整安全桌面支持已移出目标 |
| UILess | 注册 `TIPCAP_UIELEMENTENABLED`。通过 `ITfUIElementMgr` 协商候选窗的显示，宿主可读取完整候选、自定义分页、移动高亮、确认和取消。仅 UIElement 线程不添加语言栏按钮 |
| 方法选择 | 每个 Windows 账户按语言 profile 记住托盘或快捷键选择的方法 ID。激活或重新获得线程焦点时恢复，未完成的输入处理完后再同步 |
| 输入模式 | 注册 `TIPCAP_INPUTMODECOMPARTMENT`。`OPENCLOSE`、`INPUTMODE_CONVERSION` 与 Core 双向同步开关和标点，日语开启时发布 `NATIVE \| FULLSHAPE \| ROMAN` |
| 用户词典 | `[windows] learning = false` 默认关闭。启用后 `platform/tsf/user_store.cpp` 按方法独占锁文件，Core 以磁盘最新版本重放未保存记录。按文件变化刷新，写失败保留增量，不依赖服务进程 |
| 隐私 | `platform/tsf/privacy.cpp` 检查当前输入范围和密码控件。隐私 context 不查用户词典、不学习。AppContainer、低完整性及提权进程禁用个性化 |
| 组字 | edit session 按 Core 状态同步；UTF-8 ↔ UTF-16 偏移在 `platform/win32/win32_utf16.c`；韩语 profile 用 interim character |
| 候选窗 | 中文横排、日文竖排（`candidate_layout`），鼠标选字；托盘按钮按方法的 indicator 绘制，左键开关，右键方法菜单 |
| Windows 7 | 链接 YY-Thunks 1.2.3 的 Windows 7 导入库（目录下的 `.lib` 按完整路径放在其他库之前，除 vertdll.lib；不能用 `-L`，否则 SDK 目录优先），`/SUBSYSTEM:WINDOWS,6.01`，`check_win7_imports.py` 在链接后检查 |
| 安装 | `PrimeSetup.exe`（`platform/tsf/setup.c`，`requireAdministrator`）：`IsWow64Process2` 判断本机架构，32 位进程经 `Sysnative` 调用本机 regsvr32；`.prime-tsf-files` 清单，相同文件逐字节比较后跳过，占用中的文件改名为 `*.old`，删不掉时重启删除；清单中不再安装的文件被删除；拒绝驱动器根目录和 junction。`scripts/tsf.ps1 package` 组装 `build/package/PRIME` |

选择性安装（图形界面）：双击或运行 `PrimeSetup --gui [目录]`。`setup_gui.c` 使用 Win32 对话框和带复选框的列表，支持全选、清空、还原、应用更改和确认卸载。界面文案在中文系统下显示简体中文，其他系统显示英文，底层安装错误沿用英文诊断。输入法名称统一读取各自 INI 中的 `[method]` → `name`，缺失或无效时显示 ID。已在安装测试模式下核对 15 个输入法的显示名称，并验证自定义方法改名后重新打开窗口即可生效。预览根据同一份文件计划计算应用后的大小。

`setup_gui` 以临时目录和测试模式驱动窗口，验证安装、预选、共享词典计量、缺少已装方法时的保护、取消、修改和完整卸载。在 Windows x64 上另用多架构包从窗口安装拼音和日文，分别在 x64 和 x86 TSF 宿主中输入，修改为拼音、精简日文和五笔后核对实际文件大小。测试模式跳过系统注册，未实测 WinPE、Windows 7 或 ARM64 界面。

选择性安装（命令行）：`PrimeSetup install --methods=pinyin,japanese` 指定方法，`install --add=wubi86` 追加，`list` 查询，`uninstall --methods=japanese` 局部移除。安装器根据方法配置复制词典，用 `installed.ini` 保存选择，按 `prime.ini` 各语言列表过滤 TSF 注册与激活。旧版本首次局部卸载需要从新安装包升级 DLL。安装目录中的程序可直接移除方法，增加方法需要含所需数据的包。

`setup_parent_conflict` 覆盖临时目录中的冲突预检、选择变更、旧清单、非法参数和共享词典。`setup_selection` 用 TSF 宿主加载临时安装的 DLL，验证拼音搭配两版日文的选词上屏及仅装日文的激活回退。另用 x64 和 x86 Release DLL 分别复测完整版与精简版组合。`PRIME_SETUP_TEST=1` 跳过系统注册，选择变更后的实际系统语言列表与记事本输入尚未实测。

实测（Windows 11 x64）：Notepad3、Word、记事本中拼音、五笔、韩文输入正常；安装后 x64 / x86 DLL 分别注册到 64 / 32 位视图。激活时打开拼音词典（映射 + 结构检查）15 ms。PrimeSetup 在临时目录中以 `PRIME_SETUP_TEST=1` 验证了全新安装、重装、占用文件替换、清单认领与越界路径、卸载等 10 组场景。

方法选择验证（Windows 11 x64）：`tsf_methods` 在隔离的注册表下用多个 TSF 宿主核对五笔和拼音上屏、组字期间切换及词典不可用时的回退。另用 x64 和 x86 Release DLL 在两个进程间双向切换，并在 x64 宿主中通过语言栏右键菜单选择五笔、停用再激活。系统未注册可用的 PRIME COM 类，未验证 Windows 记事本与其他桌面应用间的实际切换。

输入模式验证（Windows 11 x64）：`tsf_input_mode` 在独立 TSF 线程中直接加载构建的 DLL，检查激活限制、宿主写入、标点偏好、日语模式和停用后解除监听。另用 x64 / x86 测试进程对五个 profile 发送激活通知，核对模式、Shift、Ctrl+. 和托盘切换。安装后在经典记事本中用拼音输入「你好」，验证 Shift 直通和中英文标点切换。

学习验证（Windows 11 x64）：`tsf_learning` 在临时目录中用两个 TSF 宿主加载 DLL，验证默认关闭、普通与隐私范围切换、同词并发计数、重新加载、锁冲突、替换失败重试、删除与损坏文件保护。独立解析文件检查 CRC、使用次数和次序。另用 Release x64 和 x86 两个进程混合验证。安装后在经典记事本中按默认配置连续输入 `shi3`、`shi1`，得到「事是」，未生成用户词典目录。测试宿主主动提供输入范围，真实应用若未标记隐私字段，PRIME 无法保证识别。文件未加密，停用学习不会删除已有词典。

UILess 验证（Windows 11 x64）：`tsf_uiless` 使用系统线程管理器和测试宿主的 `ITfUIElementSink`，分别测试普通线程和仅 UIElement 线程。覆盖无光标位置、隐藏和恢复自绘、非等长分页、拼音分段选词、日语确认、取消、失焦、回调中停用和过期接口。安装后用 x64 和 x86 宿主分别复测，两个架构的 `GetProfile` 均报告五个 profile 支持 `TF_IPP_CAPS_UIELEMENTENABLED`。经典记事本走 PRIME 自绘路径，输入 `shi` 后翻到第二页按 `3`，保存并读回「石」。

未完成：

- 繁体、香港、日语 profile 和 32 位应用尚缺第三方应用中的实际输入验证。ARM64、浏览器、UWP、控制台、Windows 7 / 8.1 / WinPE 未实测。
- 尚未在第三方全屏游戏中验证 UILess。
- 应用自己终止组字时，文档保留显示的 preedit。托盘右键菜单在点击外部时可能不立即关闭。
- Word 打开文档时把 OPENCLOSE 设为关闭，并按文档语言自动切换键盘。
- Windows 8.1 上候选窗度量退回系统 DPI；`ToUnicodeEx` 的 flag 4 在 Windows 10 1607 之前被忽略，死键布局下会消耗死键状态。
- CI 按 preset 分别上传 stage，没有组装好的安装包；不写「程序和功能」卸载项；不写离线 WinPE hive。
