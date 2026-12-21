# PRIME (PRe-boot Input MEthod) — 设计

本文记录设计决定及其理由；实现状态、测量数据和已知限制见 [progress.md](progress.md)。代码注释以 `plan.md §N` 引用本文的章节号，改动结构时保持编号不变。

## 1. 项目定位

轻量、可移植、多语言的输入法引擎，主要面向 UEFI Preboot 环境，也在 Windows、Linux 下运行和测试。

- C 语言，不依赖 C++ Runtime 和操作系统服务。Windows TSF 前端是唯一例外（C++，§7.4），只调用 Core。
- 静态链接与 EFI Protocol 两种使用方式；Core 与 GUI、键盘驱动、平台实现解耦。
- 完全离线，不用 LLM 或网络服务；尽量复用现有开源词典和码表。
- 中文达到智能 ABC 的基本转换水平；日语达到传统文节及简单连文节转换水平。
- 基于 LVGL 的 Notepad 用于测试输入法和 Markdown 渲染，也是未来 UEFI LLM Agent 的文本交互基础。

许可证：代码主体 MPL-2.0，公开 API 头文件与 EFI Protocol 定义 BSD-2-Clause（§5.3）；词典、码表、字体作为独立文件分发，保留上游许可证。

## 2. 总体架构

```
Application / Frontend   Notepad (Raw + Markdown Preview, LVGL, MD4C) · Keyboard Inspector · 将来的 LLM Agent、GRUB 等
PRIME Binary             Static Library (libprime.a) · EFI Protocol (PrimeDxe.efi)
PRIME Core               Table (五笔 / 仓颉) · Phonetic (全拼 / 双拼 / 注音 / 粤拼) · Mixed (五笔拼音) · Japanese (罗马字 + KKC) · Hangul
                         Dictionary, Trie, Lattice, Viterbi, Context, Preedit, Segment, Candidate
Platform                 UEFI（主要） · SDL3（测试） · Windows TSF（Win32 + GDI，§7.4）
```

原则：

- Core 不依赖 UEFI 和 LVGL，不持有全局状态，内存由初始化时传入的分配器提供，代价只用整数。
- Core 只处理**逻辑动作**（如 `PRIME_ACTION_IME_TOGGLE`），物理键到动作的映射由平台层按配置完成（§7.2）。键盘布局与输入法相互独立。
- EFI Protocol 不负责绘制候选窗口。
- 算法与数据分离：词典、码表、字体、配置外置，不嵌入 EFI 映像；复杂处理放在离线构建阶段。
- 应用内部统一 UTF-8。

## 3. 输入法支持范围

| 语言 | 输入方式 | 引擎 | 数据来源 | 状态 |
|---|---|---|---|---|
| 通用 | ASCII / Direct（即 IME 关） | — | — | 完成 |
| 日文 | 罗马字假名汉字转换 | Japanese | Mozc | 完成 |
| 简体中文 | 双拼（小鹤、微软、自然码、搜狗、智能 ABC） | Phonetic | 共用全拼词典，INI 声韵映射 | 完成 |
| 简体中文 | 全拼 | Phonetic | luna_pinyin + rime-essay + OpenCC | 完成 |
| 简体中文 | 五笔86 | Table | rime-wubi | 完成 |
| 简体中文 | 五笔拼音 | Mixed | 共用五笔86和全拼词典 | 完成第一阶段 |
| 繁体中文 | 注音（大千） | Phonetic | luna_pinyin + rime-essay | 完成 |
| 繁体中文 | 倉頡五代 / 速成 | Table | rime-cangjie、rime-quick | 完成 |
| 粤语 | 粤拼 | Phonetic | rime-cantonese | 完成 |
| 韩语 | 两套式 | Hangul | Unicode 音节公式 | 完成 |
| 韩语 | 汉字转换 | — | libhangul（参考） | 未做 |
| 日文 | JIS 假名直接输入 | — | 键盘映射表 | 未做 |
| 其他 | 模糊音 | Phonetic | 配置文件 | 未做 |

项目按 `methods/<group>/<id>.ini` 发现输入法，发布时平铺到 `methods/<id>.ini`。每个方法的 `[method] id` 必须唯一且与文件名一致。Core 和 PrimeSetup 共用 `prime_method_config_parse` 读取方法元数据，名称缺失、无效或超过 63 字节时使用 ID。Core 在首次打开方法时再读取词典并处理引擎选项。

配置构建时，`tools/methods.py` 检查 ID、引擎字段和词典依赖，缺少上游数据时跳过相关方法，未知词典路径使配置失败。打包的方法有同名 `tests/harness/<id>.txt` 时自动注册 CTest。专用评测保留各自的独立预期。

### 3.1 Table Engine（形码）

编码查询、前缀补全、候选排序与分页、四码唯一自动上屏、顶字上屏。新增形码方法只需码表和 `methods/<id>.ini`，不改 C 代码。

### 3.2 Phonetic Engine（音码）

```
输入 → 音节切分（音节图） → 词典前缀查找 → Lattice → Viterbi → 候选
```

- 拼音 Trie 以**音节 ID** 为字母表（约 410 个），切分、隔音符（`xi'an`）、简拼（`zg` → 中国）、末音节补全和纠错拼写都在音节层处理。音节表放在词典的 SYLL 段，注音、粤拼复用同一引擎。
- 双拼方法设置 `[phonetic] double_pinyin = true`，首次打开时将 `[initials]`、`[finals]`、优先匹配的 `[syllables]` 与全拼词典的 SYLL 主拼写合成索引。双键和末尾单键前缀都指向原始音节 ID 区间，保留重码和等价键码。音节图只按双键切分，隔音符重新起算，末尾单键可补全。字母以外的韵母键仅在能补成有效音节时参与编码。候选、部分选择和学习均按实际按键位置处理，每个方法独立学习。
- 只用词频（unigram）和拼写惩罚，不实现神经网络或 n-gram 语言模型。
- 主词典 luna_pinyin，词表和词频来自 rime-essay（无读音，由单字读音按 librime `entry_collector.cc` 的规则自动编码）。两者都是繁体字形，简体词典离线用 OpenCC t2s 转换并合并重复词条的权重（乾 / 幹 → 干）。rime-essay-simp 停更于 2021 年，只作可选的小词典。

### 3.3 Composition Engine（字符组合）

表驱动的确定性转换：日语罗马字 → 假名（`engines/japanese/romaji.c`，结果交给 KKC）、韩文字母 → 谚文音节（`engines/hangul/`）。两者的状态机没有共用部分，各自独立实现。

### 3.4 Mixed Engine（五笔拼音）

- `wubi_pinyin` 在同一组字上下文中查询 `[method] dictionary` 指定的拼音词典和 `table_dictionary` 指定的五笔词典。在同一 Engine 内，按文件路径共享已校验的只读数据，调用者传入的内存词典仍由调用者持有。两份词典都可用时才启用混输。
- 每次编辑均重新解码。默认 1–4 个字母同时查五笔，超过四码、含隔音符或已选拼音前缀时只继续拼音解码。退格撤销选择或回到四码内时恢复双查询。五笔候选消费全部编码，拼音候选保留原消费位置。按文本和消费位置共同去重。
- `[mixed] priority = smart` 先排完整编码的学习结果。单字母优先五笔简码，二至四码完整拼音通常优先。五笔精确匹配优先于纠错、简拼和补全。若唯一的五笔精确结果是扩展区或兼容汉字，首选拼音为词典整词时优先该词。保留两方首屏位置，不直接比较两个词典的词频代价。`wubi_first` 和 `pinyin_first` 可固定优先五笔精确匹配或完整拼音。
- `smart_overflow = true` 时四码不上屏。若高亮的是五笔精确词（含学过的同码词），第五码也属于码表字符集，先试拼五码。四码或五码能完整拼读、纠错或补全末音节，五码能沿拼音词典的一条词路径走完或有完整学习结果，均继续组字。其余情况提交高亮词，第五码重新起码。关闭后始终手动确认。短码、拼音接五笔等仍需显式确认，不对任意混合串分段。
- `adaptive = true` 仅用于 Smart 且需开启学习。混输用户词典最近 16 次学习中，至少两码且命中五笔的编码各取最新选择。所选文本命中该码五笔词条记 +1，否则记 −1。净分达到 +3 优先五笔精确词，达到 −3 可把词典中的拼音整词提前，拼接推测的简拼句不提前。单码、当前编码的显式选择不受偏好影响。隐私输入不读写偏好，清除用户词典即重置。五笔补全不学习。
- `show_wubi = true` 时按方法懒建反查索引。只提示词典收录的 1–4 位小写编码，最短优先，等长取 Trie 顺序首条。五笔补全保留原后缀。索引分配失败或码表超过 30 万条时略过反查。随附配置默认开启智能顶字、自适应和五笔反查，旧配置缺少这些选项时相应功能关闭。
- `[mixed] show_source` 默认关闭。开启后，精确形码、音码和学习候选分别用 `table_label`、`phonetic_label`、`user_label` 标注来源。每项最多 15 个 UTF-8 字节，缺省或留空时隐藏对应标识，无效值按错误选项忽略。来源标识与反查码之间以一个空格分隔，补全后缀和原文候选不加标识。

## 4. 日语输入法

采用简化版 Mozc 的路线，把语言学复杂性留给词典和离线工具，不自行实现活用规则。

| 功能 | 实现方式 |
|---|---|
| 罗马字转换 | Mozc `romanji-hiragana.tsv` |
| 活用、送り仮名 | Mozc 预展开词典 + 语法连接 |
| 切分与转换 | Lattice + Viterbi，词条代价 + `rid → lid` 连接代价 + 句首前缀 / 句末后缀代价 |
| 文节 | 最优路径按 `segmenter.def` 切分；候选为当前文节的局部 K-best，文节内部不得出现文节边界（同 Mozc `ONLY_MID`） |
| 文节长度调整 | 只对受影响的读音区间重新解码，保留区间外已选的候选 |
| 未知词 | 回退为原始假名 |
| 字形转换 | F6–F10：平假名、全角 / 半角片假名、全角 / 半角英数 |

不做全句 N-best、预测和建议。

### 4.1 Mozc 数据导入

使用 `src/data/` 下的词典（约 128 万行）、`id.def`（2672 个 POS ID）、连接代价矩阵（2672²）、`segmenter.def`、`boundary.def` 和罗马字规则。dictgen 用同一 Mozc 修订生成参照，逐对核对全部 `(rid, lid)` 的文节边界判断和每个 POS ID 的前后缀代价。

体积控制：full 版把连接代价量化为 1 字节；lite 版另外裁剪低频词和专有名词，用于读取慢的固件。

### 4.2 整句评测

固定 Mozc 修订 `add20269d1d3` 的 `evaluation.tsv`，取上游标为 `OK:` 的 308 条：`Conversion Expected` 233 条（首选等于目标）、`Conversion Match` 40 条（RE2 全串匹配）、`Conversion Not Match` 35 条（不匹配）。依次比较主机参考版（原始 16 位矩阵）→ full（量化）→ lite（裁剪），列出首选文本、文节边界变化和新增失败。带排名的命令、预测、建议另列，暂不纳入。

`tests/harness/japanese.txt` 另有文节交互用例：为第一文节选非首选候选后伸缩第二文节、移动共用边界，检查读音区间、所选文本和最终提交的整句。

## 5. 词典系统

### 5.1 数据来源与依赖

| 项目 | 用途 | 许可证 |
|---|---|---|
| Mozc | 日语词典及转换规则 | BSD-3 + IPAdic (NAIST) + Okinawa Dictionary |
| rime-luna-pinyin、rime-essay | 普通话读音、词组与词频 | LGPL-3.0 |
| rime-wubi、rime-cangjie、rime-quick | 形码码表 | LGPL-3.0 |
| rime-cantonese | 粤语词典 | CC-BY 4.0 + ODbL |
| OpenCC | 简繁转换 | Apache-2.0 |
| GNU Unifont 18.0.01 | 位图字体 | GPL-2.0+（含字体嵌入例外）或 OFL-1.1 |
| Noto Sans CJK 2.004 | 地区字形（可选） | OFL-1.1 |
| LVGL / MD4C / SDL3 / FreeType | GUI / Markdown / 桌面后端 / 字体渲染 | MIT / MIT / zlib / FTL |
| EDK2 stable202611 | UEFI 头文件（只用 `MdePkg/Include`） | BSD-2-Clause-Patent |
| YY-Thunks | TSF 前端在 Windows 7 上运行 | MIT |
| librime、libhangul、Weasel、McBopomofo | 只作算法或结构参考，不链接、不复制代码 | BSD-3 / LGPL-2.1 / GPL-3.0 / MIT |

构建用到的 git 仓库是 `deps/` 下的 submodule（固定 commit，Dependabot 每周提更新）；EDK2、Unifont、YY-Thunks、Noto 由 `scripts/fetch-deps.ps1` 按版本号获取到 `ref/`。不引入 GPL-3 的词库（如 rime-ice）。

### 5.2 离线词典编译器

- **dictgen（Python）**：解析上游数据、规范化编码、生成代价（Rime 词频 → `500 × −ln p`，Mozc 直接用 cost）、裁剪词表，记录上游项目、版本和许可证。
- **dicttool（C 主机工具）**：构建双数组 Trie 并序列化。与运行时**共用格式头文件和读取代码**，写出后用运行时代码自检。

格式要求：Magic / Version / Byte Order；相对偏移；可直接加载查询；UTF-8，支持补充平面；按方案独立加载；文件大小、索引、偏移全部校验。运行时不解析 YAML、JSON 或大型文本词典。

### 5.3 许可证

- **代码**：主体 MPL-2.0（文件级 copyleft，经 Secondary License 条款与 GPL 兼容，GRUB 可以静态链接，因此**不得**标注 "Incompatible With Secondary Licenses"）。公开 API 头文件（`include/`）和 `protocol/prime_protocol.h` 为 BSD-2-Clause，供固件、GRUB、闭源应用调用；这些头文件只能包含 BSD 或系统头文件。全文在 `LICENSES/`，每个文件以 SPDX 标识声明。
- **LGPL-3.0 数据**：编译后的 `.dict` 按 LGPL-3.0 分发，"对应源码"为 dictgen、dicttool 及 INFO 段记录的上游版本。`jyutping.dict` 按 ODbL 分发。
- **Unifont**：`unifont*.bin` 是格式转换后的 Modified Version，选择以 OFL-1.1 分发（附全文，衍生字体保持 OFL，不单独出售）。fontgen 是自写工具，不复用 Unifont 的 GPL 工具。
- **FreeType** 选用 FTL，在文档中致谢。部署目录 `licenses/` 收录全部上游许可证。

### 5.4 本地测试环境

`qemu/`（不入库）放 QEMU Windows 版、OVMF（`X64_EFI.fd`、`AA64_EFI.qcow2`）和作为 ESP 根目录的 `qemu/uefi/`（含 EFI Shell）。`run_qemu.bat` 以 `snapshot=on` 挂载 ESP，写入不落盘；`tools/qemu/qemu_smoke.py` 用可写的临时 ESP，无界面运行并截图。vvfat 有约 500 MB 的容量上限。当前只覆盖 USB 键盘。

## 6. Static Library 与 EFI Protocol

- **Static Library**：直接集成，支持非 UEFI 平台，应用自行管理词典。
- **EFI Protocol**（`EFI_PRIME_PROTOCOL`，Boot Service Driver `PrimeDxe.efi`）：多个应用共享引擎和已加载的词典，每个应用有独立的 Context。

操作：EnumMethods、CreateContext / DestroyContext、SetMethod、SetEnabled、ProcessKey、GetState、GetPreedit、GetSegments、GetCandidates、SelectCandidate、HighlightCandidate、ResizeSegment、Commit、TakeCommit、Reset。

**接口约定**（静态库 `include/prime_ime.h` 与 Protocol 相同）：

1. **按键是否被消费**。修改状态的调用（ProcessKey、SelectCandidate、ResizeSegment、Commit、Reset、开关 IME 等）返回状态码，成功时另外写回结果标志 `CONSUMED`、`COMMIT`、`UPDATE`、`STATE`。未带 `CONSUMED` 的按键由调用方照常处理；同一次调用若提交了文本，先插入文本再处理按键。返回错误（如 `PRIME_E_NOMEM`）时 Context 完全不变，该键视为未处理，可以重试或丢弃，但**不能**转给应用。
2. **提交文本恰好取走一次**。提交文本在 Context 中累积，后续调用不会清除，只能显式取走：`TakeCommit` 复制并清除（缓冲区不足时返回所需大小，文本保留）；进程内调用方可以先 `peek_commit`，插入成功后再 `consume_commit`。`GetState` 报告待取字节数。
3. **缓冲区不足时重试**。查询调用没有副作用，两次查询之间没有修改调用时结果相同。缓冲区不足返回 `BUFFER_TOO_SMALL` 和所需大小，不写入部分结果。变长结果为"列表头（`Size / Count / EntrySize / Total`）+ 条目 + UTF-8 字符串池"，字符串以 `(Offset, Length)` 引用，不含 NUL，缓冲区 4 字节对齐。候选按 `(First, Count)` 分页。

**ABI**：采用 EFIAPI、EFI_STATUS、由调用者提供 Buffer；协议结构以 `Revision`（高 16 位为主版本）和 `Size` 开头，只在末尾追加，客户端只接受相同主版本；数值在协议头文件中显式写出；字符串为 UTF-8 加显式长度（UCS-2 无法表示补充平面）。Context 句柄只与驱动登记的列表比较，不解引用。

**生命周期**：只读词典由驱动共享；存在 Context 时拒绝卸载；`ExitBootServices` 后全部失效；不接管 Console，不提供 Runtime Services。客户端 `client.c` 按 `LocateProtocol` → 从应用目录加载 PrimeDxe.efi → 进程内引擎的顺序连接，三种方式走同一套协议代码。

**自动调频**：按方法、编码和候选文本累计 `PRIMEUSR` v1 的 `uses`，`tick` 记录最近一次使用。查询时按同码得分从高到低排列，平分时最近使用的在前。基础分用整数分段线性插值近似 `8 × log2(min(uses, 64))`，不截断文件内原始次数。距上次使用 0、1、2 次学习分别加 4、2、1 分，每满 8 次减 1 分，最低为 0。衰减依据该方法的学习次数，不依赖系统时间。学习项仍先于同码静态候选，频率只调候选顺序，不修改静态词典或 Viterbi 代价。

形码记录有重码的精确匹配。音码确认首选也计数，分次选词另记组合词组，完整编码匹配优先于短前缀。混输只给已学首选累加次数，未学的默认首选不新增 Smart 偏好票，五笔补全不学习。日语在提交时记录当前文节和显式选择过的文节。关闭学习或在隐私输入中不使用个性化排序，也不累计次数。

**用户词典**：写回 ESP 有 FAT 断电损坏、只读介质、并发写入等风险，学习默认关闭。开启后由驱动统一串行写入：写临时文件再改名；节流在协议调用内完成（不用定时器事件），最后一个 Context 销毁或驱动卸载时强制保存；主文件缺失或损坏时读临时文件，文件存在但读不出时不学习也不覆盖。

Secure Boot 下未签名的映像无法加载，需要 shim / MOK 签名或关闭 Secure Boot。Protocol 与 UI 无关，可直接支持无 GOP 的串口文本前端。

## 7. 键盘输入及平台抽象

键盘抽象区分物理键、逻辑键 / 动作、Unicode 字符、修饰键状态和 IME 组字。不假设固件提供完整的物理键位和 Key Up 事件。

### 7.1 UEFI 后端

- Simple Text Input Ex，回退到 Simple Text Input；Ctrl / Shift / Alt；ASCII 控制码兼容。
- 自研 LVGL indev：LVGL 自带的 UEFI 键盘驱动丢失修饰键、F 键和 PageUp/PageDown，按键须先交给 IME。
- **键盘布局与字符补偿**（`core/layout.c`）：布局表 `layouts/*.ini` 的 `[keys]` 按 HID usage 定义 4 个层级（基本、Shift、AltGr、Shift+AltGr）、死键和非字符键，`[compose]` 定义死键组合。固件布局由 HII `GetKeyboardLayout()` 读取（`[keyboard] firmware_layout = auto / us / off`）。补偿时先用固件布局反查键位和层级（同时撤销固件的 Caps Lock 处理），再取键盘布局中该位置的字符；固件忽略 AltGr 时改用布局的 AltGr 层；Ctrl / Alt 组合只在该键是 ASCII 字母时改写。固件丢弃的键（JIS ろ / ¥、ISO 0x64）把字符补到该布局的空闲层级。小键盘不参与补偿。
- 已知限制：半角/全角、変換、無変換、한/영 等键在 EFI 中没有 ScanCode，多数固件直接丢弃；`KeyShiftState` 只在 `EFI_SHIFT_STATE_VALID` 置位时有效，否则 Ctrl+Space 与 Space、Shift+← 与 ← 无法区分。
- 未做：自定义 USB HID / PS/2 驱动（日语、韩语用户需要时提前）。

### 7.2 逻辑动作与功能键映射

UEFI 默认用单独的 F 键开关 IME 和切换输入法：`SCAN_F1`…`SCAN_F12` 所有固件都上报，且不依赖 Shift 状态。

| 逻辑动作 | SDL / HID | UEFI 默认 | Windows |
|---|---|---|---|
| IME 开 / 关 | 半角/全角、한/영 | **F12** | 单击 Shift、Ctrl+Space、半角/全角、한/영 |
| 切换输入法 | 可配置 | **F11** | Ctrl+Shift+Space |
| 中文 / 英文标点 | Ctrl+. | Ctrl+. 或 Ctrl+B | Ctrl+. |
| 转平假名 / 全角片假名 / 半角片假名 | F6 / F7 / F8 | 同左 | 同左 |
| 转全角 / 半角英数 | F9 / F10 | 同左 | 同左 |
| 转换 / 下一候选 | Space / 変換 | Space | Space |
| 确认 / 取消 | Enter / Esc | 同左 | 同左 |
| 文节移动 | ← / → | ← / → | ← / → |
| 文节缩短 / 伸长 | Shift+← / → | Shift+← / →；Shift 状态无效时 Ctrl+K / Ctrl+L | Shift+← / → |
| 候选翻页 / 选择 | PageUp / PageDown，1–9 | 同左 | 同左 |

约定：F6–F10 沿用微软 IME、Mozc、ATOK 的日语转换约定，**不得**另作他用；F1–F5 留给应用；Windows 上 F11 / F12 留给应用（全屏、开发者工具）。Notepad 状态栏显示当前 IME 开关键。QEMU GTK 窗口会抢占 F10。

中文输入法通过 `punct_toggle` 切换标点。各平台共用 `prime.ini` 的 `[ime] ascii_punct`，默认 `false`。每个 Context 独立保存选择，开关 IME 和切换方法时保留。切换不提交或清空预编辑，不改变候选、引号配对进度、数字分隔符判断及英数宽度。IME 已关闭或方法没有 `[punct]` 映射时，按键交给应用。

中文模式按方法的 `[punct]` 映射，英文模式默认原样输出，特殊键由方法的 `[ascii_punct]` 映射到单个 ASCII 字符。编码、分音、选词和翻页仍优先。注音的 `,` 和 `.` 输入 ㄝ 和 ㄡ，两种模式都用 Shift 加这两个键输入标点。UEFI 的 Ctrl+B 也可从 ASCII 控制码 0x02 识别。

### 7.3 Desktop 后端

SDL3 提供显示、键盘、鼠标，可直接映射真实的半角/全角、変換等键。不启用系统输入法，PRIME 看到的是原始按键。算法、词典、Markdown 测试尽量在桌面完成，只有固件相关功能才进入 QEMU 或实机。

### 7.4 Windows TSF 前端

把 PRIME 注册为真正的 Windows 输入法，在日常使用中发现问题；除 YY-Thunks 外不依赖第三方库，可部署到 WinPE。

**形态**

- 进程内 COM DLL `PrimeTsf.dll`，界面用 Win32 + GDI。C++17，不用异常、RTTI、STL、ATL，静态 CRT，只依赖系统 DLL；COM 回调不让错误传出（DLL 崩溃会带崩宿主）。
- 每个进程、每个语言 profile 一个 engine，每个 TSF 线程一个 context；Core 调用持有进程内的一把锁，调用 TSF 时不持锁。不设服务进程（Weasel 用 WeaselServer + IPC；PRIME 的 Core 足够小，也更适合 WinPE）。直接用 Engine API，不经协议客户端。
- 需要 x64 和 x86 两个 DLL，ARM64 设备另需 ARM64 版。
- 最低 Windows 7（ARM64 为 Windows 10）：MSVC 14.50 起不再支持以 Windows 7 为目标，因此 x86 / x64 链接 YY-Thunks 的 Windows 7 导入库，Windows 7 之后的函数在首次调用时查找，找不到时用替代实现（如系统 DPI）。`tools/check_win7_imports.py` 检查导入表。

**激活与输入模式**

- 按 Windows 用户和语言 profile 记住最近选择的方法。托盘菜单选中方法或 `method_next` 实际切换后，把方法 ID 写入 `HKCU\Software\PRIME\Methods` 下以 profile 名命名的字符串值（如 `zh_CN = wubi86`）。此设置独立于词典学习。激活及线程重新获得焦点时读取，若正在组字或有待提交文本则等处理完再读。只在该 profile 已加载的方法中匹配，方法不可用时按配置顺序回退，不覆盖偏好。开关、标点和组字仍属于各自的上下文。
- 合并 `ITfTextInputProcessorEx::ActivateEx` 的参数和 `ITfThreadMgrEx::GetActiveFlags` 的结果。控制台、沉浸模式和 `UIELEMENTENABLEDONLY` 记入日志。遇到 `SECUREMODE` 或 `COMLESS` 时，在写日志、打开词典和创建界面前拒绝激活。完整安全桌面支持不列入目标，不注册 `TIPCAP_SECUREMODE`。
- profile 激活时按 `[windows] enabled` 初始化，向线程管理器发布 `KEYBOARD_OPENCLOSE` 和 `KEYBOARD_INPUTMODE_CONVERSION`。之后两者双向同步。开关对应 `NATIVE`，关闭时保留上下文中的标点偏好。具有标点表的方法开启时用 `SYMBOL` 表示使用该表，清除此位选择 ASCII 标点。日语开启时另设 `FULLSHAPE | ROMAN`，F6–F10 仅转换当前组字。
- 仅接受 `VT_I4` 通知，空值不改变状态。宿主写入转换模式时只应用支持的开关与标点位，回调期间不回写通知来源。下次 PRIME 主动更新时按实际输入模式发布，保留与脚本、宽度及标点无关的位。

**按键**

- VK + 扫描码 + 键盘状态 → `prime_key_event_t`（`platform/win32/win32_key_translate.c`），再经 `[keymap.windows]` 映射。IME 关闭时只把开关和 `method_next` 交给 Core。
- TSF 要求在 `OnTestKeyDown` 中先回答是否吃键，而 Core 处理后才知道 `CONSUMED`：沿用 Weasel 的做法，在 `OnTestKeyDown` 中直接处理并记下结果，随后的 `OnKeyDown` 返回同一结果。Core 不需要预判 API。
- 按下被吃掉的键，松开也吃掉。单击 Shift 切换由前端实现。`process_key` 返回错误时吃掉该键（§6）。

**组字与候选窗**

- 文本修改都在 edit session 中进行，`COMMIT` 时 peek → 插入成功后 consume。preedit 内嵌显示，三种文节状态各对应一种显示属性。Core 用 UTF-8 字节偏移，TSF 用 UTF-16，转换只在前端边界进行。
- 焦点转入其他编辑上下文、切换 profile 或停用时，组字立即脱离，由单独的 edit session 在原文档中按显示内容提交。组字期间文档焦点变为空时先隐藏候选，若下次异步编辑前焦点回到原上下文则继续组字，否则提交原文档中的组字。
- 韩语 profile 把组字音节设为 interim character，否则经 CUAS 的 IMM 程序会在每次更新后结束组字。
- 候选窗是不抢焦点的 popup（`WS_EX_NOACTIVATE`），GDI 双缓冲，按显示器 DPI 缩放，位置取自 `GetTextExt`。字体用系统 UI 字体，缺字由字体链接处理。
- [UILess](https://learn.microsoft.com/en-us/windows/win32/tsf/uiless-mode-overview) 使用 `ITfUIElementMgr` 协商显示。普通线程和 `UIELEMENTENABLEDONLY` 线程都先调用 `BeginUIElement`。宿主接管时隐藏候选窗，以 `UpdateUIElement` 通知变化，首次通知包含全部字段。宿主可随时用 `Show` 切换。仅 UIElement 线程不添加语言栏按钮，不打开方法菜单，也不回退到未经协商的候选窗。
- `ITfCandidateListUIElementBehavior` 提供所属文档、完整候选文本、绝对高亮索引和页首索引。宿主绘制时无需光标坐标。自定义分页在候选文本不变时保留，翻页和数字选词通过 `prime_context_process_key_paged` 使用宿主提供的边界，编码键仍由引擎判定。宿主可移动高亮、确认选词或取消组字。候选消失、失焦、切换 profile 或停用时调用 `EndUIElement`，旧接口无法操作下一次组字。

**词典与内存**

- `read_file` 用只读文件映射（`FILE_SHARE_READ | FILE_SHARE_DELETE`），所有进程共用系统缓存中的同一份物理页——japanese.dict 70 MB，读进堆的话 30 个进程就要 GB 级内存。词典只要求 4 字节对齐，Core 不用修改。
- `verify_checksum = false`（否则每个进程首次打开都要读遍整个文件）；结构检查保留，因为运行时不信任词典内容。
- 映射期间文件不能被覆盖：更新时先把旧文件改名，已打开的进程继续用旧映射。

**用户词典与隐私**

- `prime.ini` 的 `[windows]` 段配置各 profile 的方法、开关状态、Shift 切换、候选排列及独立的 `learning` 开关，学习默认关闭。`[ime] learning` 和 `save_interval` 不控制 TSF。静态数据仍从安装目录读取。
- 开启后，同一 Windows 账户的普通桌面应用按方法 ID 共享 `%LOCALAPPDATA%\PRIME\user\<id>.dict`，包括繁体和香港 profile 共用的倉頡。沿用 `PRIMEUSR` v1，每个方法最多 4096 项，输入和所选文本以未加密 UTF-8 保存。
- 新组字前检查文件标识、大小和修改时间。写入时独占打开同目录的 `<id>.dict.lock`，重新读取并校验磁盘词典，按顺序重放本地尚未保存的选择，以合并顺序更新计数和 LRU。写临时文件并刷盘，再替换主文件。锁覆盖读取、合并、替换和确认，文件 I/O 和等待均不持有 Core 锁。
- 选词后尝试保存，写入期间的新选择留到下一次。锁冲突、写入失败时保留增量，后续输入、失焦、切换 profile 和停用时重试。每个 engine 的每个方法最多缓冲 64 KiB，超出时舍弃新的学习记录。文件损坏或读失败时不覆盖。察觉已加载的词典被删除时放弃该旧文件的待写记录。进程突然退出仍可能丢失未写入的选择。
- 个性化按 context 控制。查询当前选择的 `GUID_PROP_INPUTSCOPE`，密码、PIN、`IS_PRIVATE`、可识别的密码编辑框和查询错误均禁用学习和个性化候选。隐私组字持续到本次组字结束。没有声明输入范围时，按下面的规则处理。无法识别没有隐私标记、也没有可识别密码属性的自定义敏感字段。AppContainer、低完整性和提权进程不使用用户词典，模拟其他身份的线程也不访问用户词典。
- 对 TSF 视图窗口和其中获得焦点的编辑控件检查密码属性。仅对原生 Edit / RichEdit 解释 `ES_PASSWORD` 和 `EM_GETPASSWORDCHAR`，不根据编辑器类名决定能否学习。查询窗口失败时禁用个性化。成功返回空窗口句柄时，只有明确提供且通过检查的输入范围才允许学习。
- `GetAppProperty` 返回 `S_FALSE` 表示宿主不支持该属性。`GetValue` 返回 `S_OK` 或 `S_FALSE` 且值为 `VT_EMPTY` 时也按缺失范围处理。只有已检查窗口、选区为空的插入点允许缺省学习，因为非空选区可能覆盖多种输入范围。明确提供的范围必须能解析出非空列表，每一项都通过隐私检查。

**注册与部署**

- `DllRegisterServer` 注册 COM 类（Apartment），每种语言一个 profile（zh-CN、zh-TW、zh-HK、ja-JP、ko-KR），共用一个 CLSID。分类为 `GUID_TFCAT_TIP_KEYBOARD`、`TIPCAP_IMMERSIVESUPPORT`、`TIPCAP_SYSTRAYSUPPORT`、`TIPCAP_INPUTMODECOMPARTMENT`、`TIPCAP_UIELEMENTENABLED`、`DISPLAYATTRIBUTEPROVIDER`。
- 安装程序 `PrimeSetup.exe`（C + Win32）不依赖 PowerShell：Windows 7 的 PowerShell 2.0 太旧，WinPE 默认没有。安装包与安装目录布局相同（x64 在顶层，x86、ARM64 在 `x86\`、`arm64\`），文件放在 `%ProgramFiles%\PRIME`，用 regsvr32 注册本机架构和 x86 的 DLL。没有变化的文件跳过；正在使用的文件先改名为 `*.old` 再复制，旧文件在重启时删除。
- PrimeSetup 的“启用输入学习和自动调频”控制本安装所有账户的 `[windows] learning`，用户词典仍按账户隔离。单改开关或执行 `PrimeSetup --learning=on|off [目录]` 时只原子替换清单内的 `prime.ini`，不重新安装或注册。`install` 也可带同一参数，未指定时升级保留配置。关闭不删除记录，重启使用 PRIME 的应用后生效。
- 原生 Win32 安装窗口与命令行共用文件预检、安装与卸载。预检从 `methods/<id>.ini` 的 `[method]` 读取 `name` 作为显示名称，缺失或无效时显示 ID。仅安装目录中存在的方法从该目录读取名称，仍标为不可用。单独打开控制台且输入输出未重定向时，无参数启动打开窗口；终端中可用 `PrimeSetup --gui [目录]`。安装目录内的副本默认管理本目录。首次打开默认勾选可用方法，已有安装预选原有方法。取消勾选表示移除，清空选择不执行卸载，完全卸载需单独确认。
- 空间预览按计划中唯一文件的逻辑长度求和，包括实际保留的 `prime.ini`、本机和适用的 x86 程序、公共数据、`installed.ini` 与清单。单项大小包括方法配置与词典。文件系统分配单元、重启前保留的旧文件和安装过程的临时空间不计入。
- 选择性安装以方法 ID 为单位。`install --methods=...` 指定完整集合，`install --add=...` 取并集，`uninstall --methods=...` 取差集，移除最后一个方法时完全卸载。`list` 列出已装方法。无参数新装包括所有方法，升级保留选择和原有 `prime.ini`。安装前按 `methods/<id>.ini` 解析词典依赖，韩文无需词典，多个方法引用同一词典时只保留一份。
- `installed.ini` 的 `[installation] methods` 记录选择，`.prime-tsf-files` 仍然逐行记录相对路径，决定文件归属。旧清单从 `methods/*.ini` 恢复选择。安装预检、TSF 注册与激活共用 `[windows]` 各语言列表和已装方法的交集，保持配置顺序。缺失键取构建时嵌入的 `data/prime.ini` 默认值，显式留空表示禁用。`[method_fallbacks]` 为未安装的 ID 指定一个替代 ID，仅查一层，按首次出现的顺序去重。默认允许两种日文词典相互替代。仅注册非空语言，撤销不再使用的 profile，激活时没有可用的指定语言则选首个已装语言。
- WinPE：注册表在内存中，每次启动都要注册，或写入离线 SOFTWARE hive。

## 8. Notepad 测试应用

### 8.1 Raw Mode

新建 / 打开 / 保存（UTF-8 / UTF-16，LF / CRLF）、多行编辑、选择、剪切板、撤销 / 重做、查找、跳到行、IME preedit 与候选窗、文节调整、输入法切换、状态栏、Keyboard Inspector。

编辑控件自研（`widgets/textedit`）：`lv_textarea` 把全部文本放在一个 label 中，大文件很慢，也不能按文节画下划线。文本存储用 gap buffer，按行布局，只画可见行。

### 8.2 Preview Mode

MD4C 解析后用原生 LVGL 控件渲染，不经过 HTML。支持 CommonMark 与 GFM（表格、任务列表、删除线、自动链接、提示块、脚注）；不支持语法高亮、图片、LaTeX、Mermaid、HTML/CSS。

- Raw 与 Preview 共用源文本，Ctrl+P 切换（F1–F5 已分配），预览只读。
- GFM 表格用 grid 加 spangroup（`lv_table` 的单元格不支持行内样式）。
- 解析为不依赖 LVGL 的文档树，再生成控件；组件提供 `set_text()`、`append_text()`、`clear()`，保留未变化的首尾块，供 Agent 流式输出使用。
- Unifont 下的样式变通：标题整数倍放大，粗体以横向偏移 1 px 重绘伪造，斜体以颜色区分。

### 8.3 UEFI 显示模式

Notepad 在编辑和预览中用 Ctrl+R 列出当前 GOP 的可用分辨率。应用后保留文档、撤销栈、选区和组字，10 秒内未确认或按 Esc 则回滚。选择保存且确认后才更新 `notepad.ini`。启动参数 `--size WxH`、`--scale 0..4` 优先于 Notepad 和全局配置，`--list-modes` 打印模式后退出。

UEFI 平台层以 GOP Blt 输出 LVGL 的局部绘图缓冲区，支持 PixelBltOnly。默认保留可绘制的固件模式，包括 4K 及以上。程序退出时恢复进入时的 GOP 模式。按键和指针回调只提交切换请求，定时器在输入回调外完成切换、布局更新和确认倒计时。

## 9. 第三方依赖与工具链

### 9.1 第三方依赖

见 §5.1。Mozc 和 librime 只作为算法及数据来源，不引入其运行时。依赖保持最少。

### 9.2 字体策略

**Unifont（默认，位图）**：BMP 约 2 MB，覆盖假名、汉字、谚文、注音；不需要栅格化器；宽度只有 8 / 16 px，与 East Asian Width 对应，便于列对齐。`tools/fontgen` 把 `.hex` 转为 `fonts/unifont*.bin`（码点索引 + 1bpp 位图），运行时由自定义 `lv_font_t` 加载并整数倍放大，不编译进映像。`unifont.bin` = unifont + unifont_upper；`unifont_jp.bin` 用 Izumi 字形替换约 9880 个日本字形。局限：没有地区字形差异、粗体和多字号，CJK 扩展 B 只覆盖 6586 字。

**FreeType + Noto Sans CJK（可选）**：

- 使用 Super OTC（单个 `NotoSansCJK.ttc`，45 个 face），不分别部署 5 个地区的 OTF。
- 按需读取：平台层提供随机读取（UEFI 为 SetPosition + Read），`prime_fontfile_t` 做 4 KiB 块缓存（1 MiB，4 路组相联），FreeType 经 `FT_OPEN_STREAM` 读取，不整体读入 117 MB 的文件。不用 LVGL 的 `lv_freetype`：它按路径打开，不支持自定义流和按名字选 face。
- 选 face 不靠固定序号：读取各 face 的 `name` 表，按地区代码、Mono、字重打分。
- 角色：界面、编辑器、候选窗、代码用 Noto Sans Mono CJK（西文半角、汉字全角，与 Unifont 网格一致）；Markdown 正文用 Noto Sans CJK，粗体和标题用 Bold。
- 地区：`[font] region = auto` 按当前输入法的语言选择（zh_CN → SC，zh_TW → TC，zh_HK / yue_HK → HK，ja → JP，ko → KR）。
- Unifont 作为缺字兜底；字体文件缺失或无法解析时整体回退到 Unifont。

### 9.3 UEFI 工具链

- CMake + clang + lld-link，目标 `x86_64-unknown-windows` / `aarch64-unknown-windows`；`-ffreestanding -fshort-wchar -mno-red-zone`（x64）；应用子系统 `efi_application`，PrimeDxe 为 `efi_boot_service_driver`。
- 只用 EDK2 的 `MdePkg/Include` 头文件，不用 EDK2 的构建系统和库。
- 自带精简 libc shim（`libc/`）供 MD4C、FreeType 使用；LVGL 用内置 stdlib（`LV_STDLIB_BUILTIN`），尽量减少 shim 的范围。

## 10. 目录结构

```
include/     公开 API（BSD-2-Clause）          core/        IME Core：Context、词典、Trie、keymap、布局、用户词典
engines/     table、phonetic、japanese、hangul  methods/     各输入法的 <id>.ini
libc/        UEFI libc shim                      protocol/    EFI_PRIME_PROTOCOL、PrimeDxe、客户端
platform/    common、uefi、sdl、win32、tsf       widgets/     font、ime、markdown、textedit
apps/        notepad、keyinspect、primetest      data/        prime.ini、notepad.ini、layouts/
tools/       dictgen、dicttool、fontgen、qemu    tests/       单元测试、harness/、markdown/
cmake/、config/、scripts/                         deps/（submodule）、ref/、qemu/、build/（不入库）
```

部署目录（ESP 上的 `EFI\PRIME\`，Windows 安装目录布局相同）：

```
PrimeDxe.efi  Notepad.efi  KeyInspector.efi  PrimeTest.efi  prime.ini  notepad.ini
dict/      *.dict（japanese 与 japanese-lite 二选一）
methods/   <id>.ini
layouts/   ansi、jis109、de、fr、uk
fonts/     unifont.bin、unifont_jp.bin、NotoSansCJK.ttc（可选）
user/      <id>.dict（学习开启时）
licenses/
```

## 11. 开发路线图

| 阶段 | 内容 | 状态 |
|---|---|---|
| M0 | 工具链、libc shim、UEFI / SDL3 平台层、自研 indev、F 键映射、Unifont、Keyboard Inspector | 完成 |
| M1 | 词典格式、dictgen / dicttool、Context、Table Engine、五笔、harness | 完成 |
| M2 | Notepad：textedit、文件读写、快捷键、preedit 与候选窗 | 完成 |
| M3 | 全拼：Phonetic Engine、音节 ID Trie、Lattice、Viterbi、简拼 | 完成 |
| M4 | 日语：罗马字、KKC、文节编辑、F6–F10、§4.2 评测 | 完成 |
| M5 | EFI Protocol、PrimeDxe、客户端、用户词典 | 完成 |
| M6 | Markdown 预览 | 完成 |
| M7 | 倉頡、速成、粤拼、注音；FreeType + Noto Sans CJK 地区字形 | 完成 |
| M8 | 兼容性与发布：实机固件、键盘与 CPU 架构；Secure Boot 签名说明；发布包 | 未开始 |
| M9 | 后续扩展：韩文两套式（完成）、韩文汉字、自定义 USB HID 驱动、双拼（已完成五种方案）、Agent 组件、串口文本前端 | 部分完成 |
| M10 | Windows TSF：① 注册、内嵌 preedit、候选窗、词典映射（完成）；② 全部 profile、x86 / ARM64、Windows 7、PrimeSetup、激活标志和输入模式同步（完成，未全面实测）；③ WinPE 验证、Unifont 候选窗字体；④ 多进程用户词典、隐私控制和 UILess（完成） | 进行中 |

## 12. 待验证的技术决策

| 项目 | 内容 |
|---|---|
| 许可证 | 进入 edk2-platforms 时是否需要 BSD-2-Clause-Patent |
| 拼音质量 | 只有 unigram（"喝 / 和"一类错误）；是否引入词间连接代价 |
| 词典加载 | 实机从 ESP 读取 20–70 MB 词典的耗时；lite 版的裁剪策略 |
| 固件键盘 | F 键上报、`EFI_SHIFT_STATE_VALID` 支持、Ctrl 控制码、JIS 与各厂商差异 |
| 用户词典 | 实机 FAT 断电可靠性、只读介质行为 |
| 字体 | 实机上随机读取 117 MB 字体文件的性能（QEMU 中每组字体 80–130 ms）；预览建立耗时 |
| TSF | 每个进程首次 `prime_dict_open()` 结构检查的耗时；应用是否标记敏感输入范围；官方 WinPE 是否带完整 TSF；Windows 7 / 32 位 / ARM64 上的实测 |
