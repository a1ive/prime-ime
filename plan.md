# PRIME (PRe-boot Input MEthod) — Project Plan

## 1. 项目定位

实现一个轻量、可移植、支持多语言的输入法引擎，主要面向 UEFI Preboot Environment，同时支持在 Windows、Linux 等操作系统下运行和测试。

项目目标：

- 使用 C 语言实现，不依赖 C++ Runtime 或操作系统服务。Windows TSF 前端是唯一例外（C++，见 §7.4），它只调用 Core，不影响 Core 和 UEFI 部分。
- 支持静态链接和 EFI Protocol 两种使用方式。
- 输入法核心与 GUI、键盘驱动、平台实现解耦。
- 完全离线运行，不依赖 LLM 或网络服务。
- 尽可能复用现有开源输入法词典和码表。
- 中文输入达到智能 ABC 的基本转换水平。
- 日语输入达到传统文节及简单连文节转换水平。
- 提供基于 LVGL 的 Notepad，测试输入法和 Markdown 渲染。
- 为未来的 UEFI LLM Agent 提供文本交互基础设施。

许可证：代码主体采用 MPL-2.0，静态库的公开 API 头文件与 EFI Protocol 定义采用 BSD-2-Clause（见 §5.3）；词典、码表、字体等数据作为独立文件分发，各自保留上游许可证。

## 2. 总体架构

```
Application / Frontend
 ├─ Notepad (Raw text + Markdown Preview), LVGL, MD4C
 ├─ LLM Agent (Future plan)
 └─ Other Apps (GRUB, ...)

PRIME Binary
 ├─ Static Library (libprime.a)
 └─ EFI Protocol (PrimeDxe.efi)

PRIME Core
 ├─ Table (Wubi / Cangjie)
 ├─ Phonetic (Pinyin / KKC)
 ├─ Composition (Kana / Hangul)
 └─ Dictionary, Trie, Lattice, Viterbi, Context, Preedit, Segment, Candidate

Platform Abstraction / Keyboard Input
 ├─ UEFI (main)
 ├─ Desktop / SDL3 (test)
 └─ Windows TSF (Win32 + GDI, desktop / WinPE, §7.4)
```

核心设计原则：

- IME Core 不依赖 UEFI 和 LVGL。
- EFI Protocol 不负责绘制候选窗口。
- Keyboard Layout 与 Input Method 相互独立。
- IME Core 只处理**逻辑动作**（如 `PRIME_ACTION_IME_TOGGLE`），物理按键到逻辑动作的映射由平台层根据配置完成（见 §7.2）。
- 输入法算法与词典数据分离。词典、码表、字体、用户配置等外置，不嵌入 EFI binary。
- 尽可能将复杂的数据处理放在离线构建阶段。
- 应用内部统一使用 UTF-8。
- Core 不持有全局状态，内存分配通过初始化时传入的分配器回调完成；转换代价全部使用整数，不使用浮点。

## 3. 输入法支持范围

括号内为优先级和数据来源。P0 为第一版核心功能，P1 为近期扩展，P2 为后续功能。

| 语言 | 输入方式 | 优先级 | 数据来源 |
|---|---|---|---|
| 通用 | ASCII / Direct | P0 | — |
| 日文 | 罗马字假名汉字转换 | P0 | Mozc |
| 日文 | JIS 假名直接输入 | P2 | 键盘映射表 |
| 简体中文 | 全拼 | P0 | Rime（luna_pinyin + rime-essay）+ OpenCC |
| 简体中文 | 五笔86 | P0 | Rime |
| 繁体中文 | 注音 | P1 | Rime / McBopomofo |
| 繁体中文 | 仓颉 | P1 | Rime |
| 繁体中文 | 速成 | P1 | 仓颉码表 |
| 粤语 | 粤拼 | P1 | Rime Cantonese |
| 韩语 | 两套式谚文输入 | P2 | Unicode / libhangul |
| 韩语 | 汉字转换 | P2 | libhangul |
| 其他 | 双拼 | P2 | 配置文件 |

### 3.1 Table Engine（形码引擎）

适用于五笔、仓颉、速成等输入法。

实现内容为编码查询、前缀匹配、候选排序、词组输入、候选分页及选择。

新增一种形码输入法，原则上只需要提供码表和配置，不需要修改 C 代码。

### 3.2 Phonetic Engine（音码引擎）

适用于全拼、双拼、注音、粤拼及日语假名汉字转换。

核心算法：

```
Input Sequence
      ↓
Syllable / Kana Parsing
      ↓
Dictionary Prefix Lookup
      ↓
Lattice Construction
      ↓
Viterbi Decoding
      ↓
Candidate Generation
```

中文初期主要依赖词频和简单的切分代价。日语额外使用语法连接 ID 和连接代价矩阵。

不实现神经网络语言模型。

中文音节处理：

- 拼音 Trie 以**音节 ID**（无声调约 410 个）作为字母表，而不是字母串。音节切分、隔音符（`xi'an` / `xian`）、简拼（`zg` → 中国，按声母展开）及模糊音（P2）都在音节层处理。
- 主词典采用 **luna_pinyin**（Rime 的主力拼音方案，essay 正是为它设计的）。terra_pinyin 只保留作带声调数据的参考。
- 词组和词频来自 **rime-essay**（约 44 万条，格式为"词 + 词频"，**不含读音**）。rime-essay-simp（简体版，约 24 万条）自 2021 年起未更新，缺少近年新词，只作为可选的小词典（M3 的比较见 progress.md）。luna_pinyin 和 terra_pinyin 都通过 `use_preset_vocabulary: true` 引入 essay；terra_pinyin 本身只有约 1600 条带权重的条目。
- essay 中没有读音的词，需要由单字读音自动编码。dictgen 参考 librime 的 `src/rime/dict/entry_collector.cc` 实现这一步，包括多音字的取舍规则。
- luna_pinyin 和 essay 都是**繁体字形**（例如 essay 中只有"中國"，没有"中国"）。简体词典在离线阶段用 OpenCC 的 t2s 数据（`TSCharacters.txt`、`TSPhrases.txt`）转换，转换后合并重复词条的权重（例如 乾 / 幹 → 干）。繁体方案直接使用原始数据。

### 3.3 Composition Engine（字符组合引擎）

适用于日语罗马字转假名、韩语 Jamo 转 Hangul 等具有确定性转换规则的输入方式。

采用表驱动状态机，实现组合、拆解、退格以及未完成输入的处理。

日语 Composition Engine 的结果可以继续传入 Phonetic Engine。

## 4. 日语输入法专项设计

日语是整个输入法项目中算法最复杂的部分，采用简化版 Mozc 的技术路线。

| 功能 | 实现方式 |
|---|---|
| 罗马字转换 | 复用 Mozc 转换规则（`data/preedit/romanji-hiragana.tsv`） |
| 动词、形容词活用 | 复用预展开词典 |
| 音读、训读、熟字训 | 词典映射 |
| 送り仮名 | 词条及语法连接 |
| 词语切分 | Lattice + Viterbi |
| 语法约束 | Left ID / Right ID |
| 文节转换 | 最优路径及文节边界规则 |
| 候选选择 | 局部 K-best 搜索 |
| 文节长度调整 | 对受影响的读音区间重新解码，保留区间外已选的文节候选 |
| 未知词 | 原始假名回退 |
| 片假名转换 | Unicode 字符转换（F7 / F8） |
| 全角、半角转换 | 字符映射（F9 / F10） |

第一版不实现完整的全句 N-best 搜索，只生成最优转换路径以及当前文节的候选。尽量避免自行实现日语活用规则，将语言学上的复杂性留给词典和离线构建工具。

### 4.1 Mozc 数据导入

| 数据 | 文件（`src/data/`） | 说明 |
|---|---|---|
| 词典 | `dictionary_oss/dictionary0*.txt` | 约 128 万行，文本约 58 MB |
| POS ID | `dictionary_oss/id.def` | 2672 个 ID |
| 连接代价 | `dictionary_oss/connection_single_column.txt` | 2672 × 2672 ≈ 714 万项 |
| 文节边界判断 | `rules/segmenter.def` | 按左侧词的 `rid` 和右侧词的 `lid` 查询两词之间是否切分文节 |
| 前缀、后缀代价 | `rules/boundary.def` | 每个 POS ID 对应两个整数代价，前缀按词条的 `lid` 查询，后缀按 `rid` 查询 |
| POS 匹配 | `rules/pos_matcher_rule.def`、`rules/user_pos.def` | 用户词典及特殊词性 |
| 罗马字规则 | `preedit/romanji-hiragana.tsv` | Composition Engine 直接使用 |
| 评测集 | `dictionary_oss/evaluation.tsv` | Mozc 的评测结果快照，按命令和上游状态选取整句回归用例（§4.2） |

dictgen 分别导入两份规则。用同一 Mozc 修订生成参照数据，对所有有效的 `(rid, lid)` 组合逐对核对边界判断，再对每个 POS ID 分别核对前缀和后缀代价。

数据规模控制：

- 连接矩阵原始 int16 约 13.6 MB，需参考 Mozc 做量化或稀疏压缩。
- dictgen 支持生成 **full** 与 **lite** 两个版本。lite 版裁剪低频词和专有名词，用于读取速度较慢的固件。
- 需在实机上测量从 ESP 读取 20–40 MB 词典的耗时（见 §12）。

### 4.2 整句转换与文节交互验收

主机参考版本使用完整词表和未压缩的原始整数连接矩阵。先用 PRIME 的 Viterbi 解码器跑通从句首到句尾的最优路径，逐条记录整句首选文本和各文节的读音区间。

固定 Mozc 修订和回归集。`evaluation.tsv` 的 `output` 是 Mozc 当次的首选输出，`argument` 给出断言目标。在修订 `add20269d1d3` 的 683 条记录中，首轮采用以下 308 条上游标为 `OK:` 的用例，按命令分别统计 PRIME 的通过数。

| 命令 | 条数 | 对整句首选文本的断言 |
|---|---:|---|
| `Conversion Expected`（无排名后缀） | 233 | 等于 `argument` |
| `Conversion Match` | 40 | 按 Mozc 的 RE2 全串匹配规则匹配 `argument` |
| `Conversion Not Match` | 35 | 对 `argument` 做同样的全串匹配，结果为假 |

候选排名、预测、建议及上游标为 `FAILED:` 的记录另列。带排名的转换命令按跨文节候选组合计算名次，PRIME 支持该排名算法后再纳入对应评测。

用同一解码器、输入和断言比较三组结果。先比较主机参考版本与 full（完整词表、量化矩阵），测量量化影响。再比较 full 与 lite（裁剪词表、同一量化矩阵），测量裁剪影响。每次比较都列出首选文本变化、文节边界变化和新增失败的用例。

在 `tests/harness/` 中另设两类按键用例：

1. 将输入转成三个文节，为第一文节选一个非首选候选，再将焦点移到第二文节。从该状态分别测试伸长和缩短第二文节。检查第一文节的读音区间和所选文本，并确认按 Enter 后提交的整句保留该选择。
2. 移动与已选文节共用的边界，使其读音区间发生变化。检查受影响的文节按新读音重新解码，读音区间未变的已选文节仍保留所选文本。

## 5. 词典系统

### 5.1 数据来源

| 项目 | 用途 | 许可证 |
|---|---|---|
| Mozc | 日语词典及转换规则 | BSD-3 + IPAdic (NAIST) |
| rime-luna-pinyin | 普通话拼音主词典 | LGPL-3.0 |
| rime-terra-pinyin | 带声调的普通话词典（参考） | LGPL-3.0 |
| rime-essay | 中文词组及词频 | LGPL-3.0 |
| rime-essay-simp | 简体词组及词频（可选，停更） | LGPL-3.0 |
| rime-bopomofo | 注音映射规则 | LGPL-3.0 |
| rime-wubi | 五笔码表 | LGPL-3.0 |
| rime-cangjie | 仓颉码表 | LGPL-3.0 |
| rime-cantonese | 粤语词典 | CC-BY 4.0 + ODbL |
| McBopomofo | 台湾地区词汇及词频 | MIT |
| OpenCC | 简繁及地区词汇转换 | Apache-2.0 |
| GNU Unifont 18.0.01 | M0 起的默认字体 | 字形：GPL-2.0+（含字体嵌入例外）或 OFL-1.1 双许可；工具源码：GPL-2.0+ |

代码参考与依赖：

| 项目 | 用途 | 许可证 |
|---|---|---|
| librime | 算法参考（词典编译、自动编码），不链接 | BSD-3 |
| LVGL | GUI | MIT |
| MD4C | Markdown Parser | MIT |
| SDL3 | Desktop Backend | zlib |
| Weasel（小狼毫） | TSF 前端结构及兼容性参考（§7.4），不复制代码 | GPL-3.0 |
| FreeType | 阶段二字体渲染 | FTL / GPL-2.0 二选一，选用 FTL |
| EDK2 stable202611 | UEFI 头文件（只用 `MdePkg/Include`，位于 `ref/edk2-stable202611`） | BSD-2-Clause-Patent |

构建用到的 git 仓库（LVGL、SDL3、MD4C、Mozc、OpenCC、rime-luna-pinyin、rime-essay、rime-wubi、rime-cangjie、rime-quick、rime-cantonese）是 `deps/` 下的 git submodule，固定 commit，由 Dependabot 每周提更新 PR。EDK2 和 Unifont 按版本号获取到 `ref/`（`scripts/fetch-deps.ps1`）；其余只作参考的项目克隆到 `ref/` 目录下（被 .gitignore 忽略，不入库）。

### 5.4 本地测试环境

`qemu/` 目录不入库（被 .gitignore 忽略），内容如下：

- QEMU Windows binary（x86_64 / aarch64）。
- OVMF 固件：`X64_EFI.fd`、`IA32_EFI.fd`、`AA64_EFI.qcow2`。
- `qemu/uefi/` 作为 ESP 根目录，内含 EFI Shell（`EFI/BOOT/BOOTX64.EFI`）。构建产物和数据部署到 `qemu/uefi/EFI/PRIME/`。
- `run_qemu.bat`：q35 + vmware-svga（GOP）+ USB 键盘 / 平板，ESP 通过 `-drive file=fat:"uefi",snapshot=on` 挂载。

注意事项：

- `snapshot=on` 时，guest 对虚拟 FAT 的写入不会落盘。测试 Notepad 保存文件和用户词典写回时，需要另配一个不带 snapshot 的 FAT 镜像。
- vvfat 有容量上限（FAT16 约 500 MB），完整词典加 Noto 字体之后需要留意。
- 当前配置只覆盖 USB 键盘路径。测试 PS/2 键盘需去掉 `usb-kbd`。JIS 键位的上报方式需要另行验证，最终以实机为准。

不引入 GPL-3 的词库（如 rime-ice），以免影响分发策略。

### 5.2 离线词典编译器

dictgen 分为两部分：

- **前端（Python）**：解析上游数据、规范化编码、生成词语代价（Rime 词频转换为 −log 代价，Mozc 直接使用 cost）、裁剪词表，并保留上游许可证和版本信息。
- **构建器（C，host tool）**：构建 Double-array Trie，序列化为二进制词典。构建器与运行时**共用格式头文件和校验代码**，避免 Python 和 C 各维护一份格式实现。纯 Python 构建百万级 key 的双数组也太慢。

词典格式设计要求：

- 明确的 Magic、Version、Byte Order。
- 使用相对偏移量而非指针。
- 支持直接加载和查询。
- 字符串使用 UTF-8。
- 支持 Unicode Supplementary Plane。
- 支持按语言及输入方案独立加载。
- 对文件大小、索引和偏移量进行完整检查。

数据结构优先考虑 Double-array Trie。若后续确实需要进一步压缩，再考虑 LOUDS Trie 或 Minimal FST。

第一版不在 UEFI 运行时解析 YAML、JSON 或大型文本词典。

### 5.3 许可证管理

- 代码：
  - **主体 MPL-2.0**（IME Core、引擎、libc shim、平台层、控件、应用、工具、测试）。MPL-2.0 是文件级 copyleft，并且通过 Secondary License 条款与 GPL 兼容，GRUB 可以静态链接 libprime。因此**不得**标注 "Incompatible With Secondary Licenses"。
  - **公开接口 BSD-2-Clause**：静态库的公开 API 头文件（`include/`）和 EFI Protocol 定义（`protocol/prime_protocol.h`）。调用方（EDK2 / 固件代码、GRUB、闭源应用）包含这些头文件或实现 Protocol 客户端时不受 copyleft 约束；修改 PRIME 实现本身仍须按 MPL-2.0 公开对应文件。
  - 这些 BSD 头文件只能包含其他 BSD 头文件或系统头文件，不得包含 MPL 文件。
  - 许可证全文位于 `LICENSES/`（`MPL-2.0.txt`、`BSD-2-Clause.txt`），`LICENSE` 说明划分；每个源文件以 SPDX 标识声明许可证，部署目录 `licenses/` 同样附带这两份全文。
- LGPL-3.0 数据：编译后的 `.dict` 属于衍生作品，按 LGPL-3.0 分发，并提供"对应源码"，即 dictgen 及上游版本信息。
- ODbL 数据：由 rime-cantonese 编译的 `jyutping.dict` 必须以 ODbL 分发。
- Unifont：字形以 GPL-2.0+（含字体嵌入例外）与 SIL OFL-1.1 双许可（见 Unifont `NEWS`、`ChangeLog` 及 `OFL-1.1.txt`）。由 fontgen 转换得到的 `unifont.bin` 属于格式转换后的 Modified Version，选择以 **OFL-1.1** 分发：
  - 附带 OFL 全文及版权声明；
  - 衍生字体保持 OFL；
  - 不单独出售字体。

  Unifont 未声明 Reserved Font Name，可以沿用名称。OFL 允许字体与任何软件捆绑分发，不影响 PRIME 代码的许可证。Unifoundry 2021 年的法律备忘录强调，衍生作品不得以其他条款发布或置于公有领域。fontgen 是我们自己编写的工具，不复用 Unifont 的 GPL 工具源码。
- FreeType：选用 FTL，需要在文档中致谢。
- 每个 `.dict` 文件头记录上游项目、版本及许可证标识。部署目录 `licenses/` 收录全部上游许可证原文。

## 6. Static Library 与 EFI Protocol

- **Static Library**：直接集成到应用，支持非 UEFI 平台，应用自行管理词典，无外部 Driver 依赖。
- **EFI Protocol**：Boot Service Driver，多个应用共享引擎和已加载的词典，每个应用有独立的 IME Context。

建议的 Protocol 名称：`EFI_PRIME_PROTOCOL`

公开接口需要覆盖以下操作：

| API | 功能 |
|---|---|
| EnumMethods | 枚举可用输入法 |
| CreateContext | 创建输入会话 |
| DestroyContext | 销毁输入会话 |
| SetMethod | 切换输入法 |
| ProcessKey | 处理标准化按键 / 逻辑动作 |
| GetState | 获取输入状态快照 |
| GetPreedit | 获取未确认文本 |
| GetSegments | 获取文节信息 |
| GetCandidates | 按页获取候选词 |
| SelectCandidate | 选择候选词 |
| ResizeSegment | 调整文节边界 |
| Commit | 确认输入 |
| Reset | 重置状态 |

ABI 设计：

- 采用 Opaque Context Handle、EFIAPI、EFI_STATUS 和 Revision，由调用者提供 Buffer。
- 所有结构体带 `Size` / `Revision` 字段，以便向后兼容。
- 字符串统一使用 **UTF-8 加显式长度**，不使用 CHAR16。UCS-2 无法表示补充平面。
- 候选按页批量获取，避免逐个调用。

接口约定（静态库 `include/prime_ime.h` 与 Protocol 相同）：

1. **按键是否被消费**。修改状态的调用（ProcessKey、SelectCandidate、ResizeSegment、Commit、Reset、开关 IME）返回状态码，成功时另外写回结果标志（`CONSUMED`、`COMMIT`、`UPDATE`、`STATE`）。
   - 只有返回成功时结果标志才有意义。未带 `CONSUMED` 的按键由调用方按常规处理；同一次调用若提交了文本，调用方先插入文本，再处理按键。
   - 返回错误（内存不足为 `EFI_OUT_OF_RESOURCES` / `PRIME_E_NOMEM`）时 Context 不变：预编辑、候选、文节、待取的提交文本都与调用前相同。该按键视为未处理，调用方可以重试或丢弃，但不能转给应用。
2. **提交文本恰好取走一次**。提交文本在 Context 中累积，后续调用（包括修饰键、切换输入法）不会清除它，只能显式取走。
   - `TakeCommit(Ctx, Buffer, Size)` 复制并清除全部待取文本。Buffer 不足时返回 `EFI_BUFFER_TOO_SMALL`，写回所需字节数，文本保留。
   - 进程内调用方可以先读取（`prime_context_peek_commit`），插入成功后再按字节数移除（`prime_context_consume_commit`），插入失败时文本仍在。
   - `GetState` 报告待取的字节数。`COMMIT` 标志表示本次调用新增了提交文本。
3. **缓冲区不足时重试**。查询调用（GetState、GetPreedit、GetSegments、GetCandidates 等）没有副作用；Context 只由第 1 条列出的调用修改。UEFI 没有抢占，Context 也不跨应用共享，因此两次查询之间没有修改调用时，状态不变，重试必定得到同一结果，不需要版本号。
   - 缓冲区不足时返回 `EFI_BUFFER_TOO_SMALL` 并写回所需大小，不写入部分结果。
   - 大小以字节计，覆盖整个输出。变长结果（候选、文节）采用"描述符数组 + UTF-8 字符串池"放在同一个 Buffer 中；字符串使用显式长度，不含 NUL。
   - 候选按 `(First, Count)` 分页，`Count` 是上限，写回实际条数。只有连已有条目都放不下时才返回 `EFI_BUFFER_TOO_SMALL`。

生命周期：

- 所有可变输入状态保存在独立 Context 中，只读词典由 Driver 共享。存在活动 Context 时不允许卸载 Driver。
- 不接管系统 Console，不提供 Runtime Services。
- 调用方执行 `ExitBootServices` 后，Protocol 及所有 Context 失效。
- 客户端（`client.c`）连接顺序：`LocateProtocol` → 从同目录 `LoadImage` 加载 PrimeDxe.efi → 回退到静态链接。

ABI 细节（M5 定稿，`protocol/prime_protocol.h`）：

- 协议结构以 `Revision`（高 16 位为主版本）和 `Size` 开头，新版本只在末尾追加函数；客户端只接受相同主版本。
- 键码、逻辑动作、修饰键、结果标志等取值在协议头文件中显式写出，实现侧用静态断言保证与 Core 一致。协议头文件只依赖 EFI 基本类型。
- 变长结果的列表头为 `Size / Count / EntrySize / Total`，条目按 `EntrySize` 步进，字符串以 `(Offset, Length)` 引用缓冲区内的字符串池，缓冲区须 4 字节对齐。
- 协议安装在驱动的 Image Handle 上；Context 句柄只与驱动登记的列表比较，不解引用，失效句柄返回 `EFI_INVALID_PARAMETER`。
- 客户端在三种方式下都经过同一套协议代码：常驻驱动、由客户端加载的驱动、进程内引擎（静态回退）。

用户词典：

- 写回 ESP 存在 FAT 断电损坏、只读介质、多 Context 并发写入等风险。学习功能默认关闭。
- 开启后采用"写临时文件 → 改名"的方式保存，由 Driver 统一串行写入，并做节流。
- 节流在协议调用内完成（不使用定时器事件，以免在调用中途修改引擎状态），最后一个 Context 销毁或驱动卸载时强制保存。
- 读取时主文件缺失或损坏则读临时文件；文件存在但读不出（I/O 错误）时不学习也不覆盖。

其他：

- Secure Boot 开启时，未签名的 PrimeDxe.efi / Notepad.efi 无法加载。用户文档需说明 shim/MOK 签名或关闭 Secure Boot 的步骤。
- 为无 GOP、仅有串口控制台的场景（硬件排障常见）预留纯文本前端。Protocol 与 UI 无关，可以直接支持。

## 7. 键盘输入及平台抽象

Keyboard Abstraction Layer 必须区分：

- Physical Key
- Logical Key / Logical Action
- Unicode Character
- Modifier State
- IME Composition

### 7.1 UEFI 后端

| 功能 | 优先级 |
|---|---|
| Simple Text Input Ex | P0 |
| Simple Text Input fallback | P0 |
| Ctrl、Shift、Alt 状态处理 | P0 |
| ASCII Control Code 兼容 | P0 |
| 自研 LVGL indev（见下） | P0 |
| Keyboard Inspector | P0 |
| HII Keyboard Layout（读取固件布局） | P1 |
| ANSI / JIS / ISO 布局支持 | P1 |
| 固件布局 → 键盘布局字符补偿（含死键） | P1 |
| 自定义 USB HID Driver | P2（日语用户需要时可提前） |
| 自定义 PS/2 Driver | P2 |

需要重点测试 JIS 特殊符号、日元符号与反斜杠、Ctrl 控制字符、AltGr、修饰键有效性以及 Firmware 自动重复按键。

**键盘布局与字符补偿**（`include/prime_layout.h`、`core/layout.c`）：

- 布局表放在 `layouts/*.ini` 的 `[keys]` 段，**按 HID usage 定义**，每个键有 4 个层级（基本、Shift、AltGr、Shift+AltGr），也可以是死键（`dead:^`）或不产生字符的键（`Zenkaku`）。`[compose]` 段定义死键组合。`ansi.ini` 的 `[keys]` 与 EDK2 UsbKbDxe 的默认 US 布局一致。
- 固件布局：`[keyboard] firmware_layout = auto` 时，用 `EFI_HII_DATABASE_PROTOCOL.GetKeyboardLayout()` 读取当前布局（`EFI_KEY` → HID usage），读不到就用内置 US；`us` 表示总按内置 US 处理；`off` 表示不补偿。
- 补偿：先用固件布局反查字符，得到键位和层级（同时撤销固件对 Caps Lock 的处理），再在键盘布局里查出该位置的字符。固件忽略了 AltGr 时（`RIGHT_ALT_PRESSED` 有效，但固件的这个键没有 AltGr 字符），改用键盘布局的 AltGr 层。Ctrl / Alt 组合键只有在键盘布局里那个键是 ASCII 字母时才改写（AZERTY 上的 Ctrl+A 按标着 A 的键），数字等保持固件的字符。死键状态由调用方保存，没有组合时依次输出重音符和字符。
- 固件丢弃的键（UsbKbDxe 只认 0x04–0x65；OVMF 的 US 布局也不给 0x64 分配字符）：对应字符由布局补到空闲层级上。JIS：Shift+0 = `_`，AltGr+^ = `\`、AltGr+Shift+^ = `|`，AltGr+/ = `\`、AltGr+Shift+/ = `_`；JIS 的半角/全角（0x35）以 `` ` `` / `~` 上报，查表后识别为 `Zenkaku`。ISO 布局（de、fr、uk）把 0x64 键的字符补到 AltGr 层。`prime_layout_unreachable()` 列出补不到的字符，启动时写入日志。
- 小键盘不参与补偿：固件上报的小键盘数字与主键区数字无法区分（AZERTY 上小键盘数字因此会变成主键区的 `&é"…`）。

不假设 Firmware 提供完整的物理键位及 Key Up 事件。

已知限制：

- 半角/全角、変換、無変換、かな等键在 EFI 中**没有 ScanCode**，绝大多数固件会直接丢弃。
- `KeyShiftState` 仅在 `EFI_SHIFT_STATE_VALID` 置位时有效，许多固件不置位。此时 Ctrl+Space 与 Space、Shift+← 与 ← 无法区分。
- LVGL 自带的 `lv_uefi_indev_keyboard` 只映射方向键、Enter、Esc、Tab 等，会丢失修饰键、F 键和 PageUp/PageDown。因此需要**自研 indev**，在 LVGL 之前把按键交给 IME。

### 7.2 逻辑动作与功能键映射

IME Core 只接收逻辑动作。平台层根据 `layouts/*.ini` 中的 keymap 把物理键映射为逻辑动作。

UEFI 默认映射**只使用单独的 F 键**（`SCAN_F1`…`SCAN_F12` 由所有固件上报，且不依赖 Shift 状态），不使用 Shift+F 组合。

| 逻辑动作 | SDL / HID 物理键 | UEFI 默认 |
|---|---|---|
| IME 开 / 关 | 半角/全角 | **F12** |
| 切换输入法 | 可配置 | **F11** |
| 转平假名 | F6 | F6 |
| 转全角片假名 | F7 / 無変換 | F7 |
| 转半角片假名 | F8 | F8 |
| 转全角英数 | F9 | F9 |
| 转半角英数 | F10 | F10 |
| 转换 / 下一候选 | Space / 変換 | Space |
| 确认 | Enter | Enter |
| 取消 | Esc | Esc |
| 文节移动 | ← / → | ← / → |
| 文节缩短 / 伸长 | Shift+← / Shift+→ | Shift+←/→；Shift 状态无效时用 Ctrl+K / Ctrl+L（以 ASCII 控制码 0x0B / 0x0C 识别） |
| 候选翻页 | PageUp / PageDown | PageUp / PageDown |
| 候选选择 | 1–9 | 1–9 |

约定：

- F6–F10 沿用微软 IME、Mozc、ATOK 的日语转换约定，**不得**分配给其他功能。
- F1–F5 留给应用（Notepad：F1 帮助，F2/F3 查找等）。
- 変換和無変換不单独占用 F 键：Space 承担转换，F7 承担片假名转换。
- 笔记本可能需要 Fn 才能输入 F 键。Notepad 状态栏需显示当前 IME 开关键。
- QEMU GTK 窗口会抢占 F10（菜单栏），测试时注意。

### 7.3 Desktop 后端

使用 SDL3 提供 Windows/Linux 下的显示、键盘、鼠标及调试支持。桌面端可直接映射真实的半角/全角、変換、無変換键。

所有 IME 算法、词典及 Markdown 渲染测试应尽可能在桌面环境完成，只有 Firmware 相关功能才需要进入 QEMU 或实体机。

### 7.4 Windows TSF 前端

把 PRIME 注册为真正的 Windows 输入法（TSF Text Input Processor），在日常使用中发现问题。它体积小，除 YY-Thunks（让 x86 / x64 版在 Windows 7 上运行）外不依赖第三方库，也可以部署到 WinPE。SDL3 后端继续用于测试。

**形态**

- 进程内 COM DLL（`PrimeTsf.dll`），由 TSF 加载到每个有文本输入的 GUI 进程。不依赖 LVGL 和 SDL3，界面用 Win32 + GDI。
- 每个进程、每个语言 profile 一个 engine，首次激活时创建，DLL 卸载时销毁；每个 TSF 线程（`ITfThreadMgr`）一个 context。所有 Core 调用都持有进程内的一把锁，调用 TSF 时不持锁。不设服务进程：Weasel 用 WeaselServer + IPC，PRIME 的 Core 足够小，进程内即可，也更适合 WinPE。
- C++17，不用异常、RTTI、STL 容器和 ATL/WRL，COM 接口用多重继承实现。静态链接 CRT（`/MT`），只依赖系统 DLL。所有 COM 回调都不能让错误传出：DLL 崩溃会带崩宿主程序。
- MSVC 或 clang-cl，使用 Windows SDK 的 `msctf.h`。64 位系统需要 x64 和 x86 两个 DLL（32 位程序加载 x86 版），ARM64 设备还需要 ARM64 版（x64 模拟程序另需 ARM64X，参考 Weasel 的 `arm64x_wrapper`）。WinPE 只需与 PE 相同的架构。
- 最低支持 Windows 7（ARM64 为 Windows 10）。MSVC 14.50 起官方不再支持以 Windows 7/8/8.1 为目标，SDK 头文件也按 Windows 10 声明 API（`_WIN32_WINNT=0x0A00`），因此 x86 / x64 链接 YY-Thunks（MIT）的 Windows 7 导入库：Windows 7 之后才有的函数（`GetDpiForWindow`、`SystemParametersInfoForDpi` 等）在首次调用时用 `GetProcAddress` 查找，找不到时使用其 `ThunksList.md` 中的替代实现（例如按系统 DPI）。链接后 `tools/check_win7_imports.py` 用 YY-Thunks 附带的 Windows 7 导出表检查导入表。已知差异：`ToUnicodeEx` 的 flag 4（不改变键盘状态）需要 Windows 10 1607，更早的系统忽略它，使用死键布局时 `KeyText()` 会消耗死键状态；中日韩的默认布局没有死键，暂不处理。

**TSF 接口**

| 接口 | 用途 | 对应 Core |
|---|---|---|
| `ITfTextInputProcessorEx` | 激活、停用 | 创建/销毁 engine 与 context |
| `ITfThreadMgrEventSink`、`ITfThreadFocusSink` | 焦点切换 | 结束组字 |
| `ITfKeyEventSink` | 按键 | `prime_context_process_key()` |
| `ITfCompositionSink`、`ITfEditSession` | 组字、提交 | preedit、commit |
| `ITfDisplayAttributeProvider` | 文节下划线 | `prime_segment_t.status` |
| `ITfContextView::GetTextExt` | 候选窗定位 | — |
| `GUID_COMPARTMENT_KEYBOARD_OPENCLOSE`、`GUID_LBI_INPUTMODE` | 开关状态、托盘图标 | `prime_context_set_enabled()`、方法的 `indicator` |

**按键**

- 用 VK、扫描码和 `GetKeyboardState()` 生成 `prime_key_event_t`（`platform/win32/win32_key_translate.c`，C 代码，在主机单元测试中覆盖），再经 `prime_keymap_apply()` 映射为逻辑动作。键位配置沿用 `data/layouts/`，平台段为 `[keymap.windows]`：F11 / F12 留给应用（全屏、开发者工具），IME 开关改为 `Zenkaku`、`Ctrl+Space`，`method_next` 改为 `Ctrl+Shift+Space`。IME 关闭时只把开关和 `method_next` 交给 Core，其余键直接交给应用。`VK_CONVERT`、`VK_NONCONVERT`、`VK_DBE_*`、`VK_KANJI` 对应日文键。新增 `PRIME_KEY_SOURCE_WIN32`（在枚举末尾追加）。
- TSF 要求在 `OnTestKeyDown` 中先回答是否吃键，而 Core 处理之后才知道 `CONSUMED`。采用 Weasel 的做法：在 `OnTestKeyDown` 中直接处理按键，吃键时记下 pending，随后的 `OnKeyDown` 直接返回"已吃"。重复的 `OnTestKeyDown`（Word）返回 pending 的结果；只发 `OnKeyDown` 的程序照常处理。Core 不需要新增预判 API。
- Core 没有按键松开事件。按下被吃掉的键，松开也吃掉；其余放行。单击 Shift 切换中英这类依赖松开的功能由前端实现（按下与松开之间没有其他键时调用 `prime_context_set_enabled()`），不进入 Core。
- 按 §6 的约定，`process_key` 返回错误时 context 不变，该键不能交给应用，即吃掉。

**组字与提交**

- 文本修改都在 edit session 中进行（`TF_ES_ASYNCDONTCARE | TF_ES_READWRITE`）。处理按键后按结果标志操作：`COMMIT` 时用 `prime_context_peek_commit()` 取出提交文本，插入成功后再 `consume_commit`；`UPDATE` 时更新组字范围的文本和显示属性。
- preedit 内嵌显示在应用中。三种文节状态各对应一种显示属性（INPUT 虚线、CONVERTED 细实线、FOCUSED 粗线），光标取自 `state.cursor`。Core 使用 UTF-8 字节偏移，TSF 使用 UTF-16，转换只在前端边界进行。
- 焦点离开、切换 profile 或停用时，按显示的内容提交（与 LVGL 前端切换目标时相同）。组字立即与服务脱离，由单独的 edit session 在原文档中结束，之后的按键不会写进旧文档。应用自己终止组字（`OnCompositionTerminated`）时，文档保留显示的文本，context 被 reset。

**候选窗**

- 宿主进程内的 popup（`WS_POPUP`，`WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE`），不抢焦点。鼠标点击候选调用 `prime_context_select_candidate()`。
- 用 `GetTextExt` 取组字范围的屏幕矩形，在其下方显示；靠近工作区边缘时移到上方或平移。
- GDI 双缓冲（DIB section），按窗口所在显示器的 DPI 缩放。横排显示编号、候选、注释（剩余编码）和分页标记。
- 字体：桌面使用系统 UI 字体，缺字由 GDI 字体链接处理。WinPE 字体可能不全，可以改用 `fonts/unifont*.bin` 在 DIB 上绘制位图字形；需要从 `widgets/font` 拆出不依赖 LVGL 的读取代码。
- 暂不做 UILess 模式（`ITfCandidateListUIElement`，用于全屏游戏），以后需要时再加。

**词典与内存**

- `prime_host_t.read_file` 用只读文件映射实现：`CreateFileW`（`FILE_SHARE_READ | FILE_SHARE_DELETE`）→ `CreateFileMappingW(PAGE_READONLY)` → `MapViewOfFile(FILE_MAP_READ)`；`free_file` 调用 `UnmapViewOfFile`。所有进程共用系统缓存中的同一份物理页。
- Core 不用修改：词典只借用缓冲区，不复制也不写入，只要求 4 字节对齐（映射地址按 64 KB 对齐）。各引擎 `method_init` 在堆上分配的数据都很小。
- 必须这样做的原因：japanese.dict 70 MB、jyutping 35 MB、pinyin 19 MB。如果读进堆，30 个进程就要占用 GB 级内存。
- `verify_checksum = false`：否则每个进程首次打开时都要读遍整个文件。词典在构建时已由 dicttool 自检。`prime_dict_open()` 的结构检查（逐项扫描 entries 和 key index）保留，因为运行时不信任词典内容；需要测量它在每个进程首次打开时的耗时。
- 方法在首次选中时才打开词典（现有行为）。
- 映射期间文件不能被覆盖。更新词典时使用新文件名，或者先把旧文件改名（`FILE_SHARE_DELETE` 允许），再放入新文件；已经打开的进程继续使用旧映射。
- WinPE 的 X: 盘是内存中的 boot.wim，词典页还要解压到缓存中，建议只部署 japanese-lite。

**用户词典**

- §6 的设计假设所有 context 共用一个 engine。TSF 下每个进程有自己的 engine：一个进程学到的内容其他进程看不到，各自保存时后写入的覆盖先写入的。
- 第一版关闭学习（WinPE 也不需要）。之后的方案：保存时用命名 mutex 加锁，读出磁盘上的版本合并后写回；发现文件变化（时间戳）时重新加载。这需要 Core 提供合并用户词典的接口。
- AppContainer 进程（Edge、商店应用、开始菜单搜索）不能写用户目录，这些进程只读用户词典，不保存。
- 数据目录：只读数据放在安装目录（`%ProgramFiles%\PRIME\`，布局与 `EFI\PRIME\` 相同）。DLL 在自己的目录或上一级目录中找 `prime.ini`（x86 DLL 在 `x86\` 下）。以后的用户词典放在 `%LOCALAPPDATA%\PRIME\user\`，由 host 的 `read_file` / `write_file` 按路径前缀映射。
- 配置：`prime.ini` 的 `[windows]` 段给出各 profile 的方法列表（如 `zh_CN = pinyin, wubi86`）、激活时的开关状态、Shift 切换和候选排列；`[ime]` 段的方法列表、校验和学习选项不用于 Windows。

**注册与部署**

- `DllRegisterServer` 注册 COM 类（`InprocServer32`，`ThreadingModel = Apartment`），并用 `ITfInputProcessorProfileMgr::RegisterProfile` 为每种语言注册一个 profile，共用一个 CLSID。profile 决定可用的方法：zh-CN 为拼音、五笔，zh-TW 为注音、仓颉，zh-HK 为粤拼、仓颉、速成，ja-JP 为日文。
- `ITfCategoryMgr` 注册：`GUID_TFCAT_TIP_KEYBOARD`、`TIPCAP_IMMERSIVESUPPORT`、`TIPCAP_SYSTRAYSUPPORT`、`TIPCAP_INPUTMODECOMPARTMENT`、`DISPLAYATTRIBUTEPROVIDER`。`TIPCAP_SECUREMODE`（登录、UAC 界面）在确认安全模式下不写文件之后再加；`TIPCAP_UIELEMENTENABLED` 在实现 UILess 后再加。
- 安装：文件放在 Program Files 下（ALL APPLICATION PACKAGES 默认可读），用 `regsvr32` 注册本机架构的 DLL 和（64 位系统上）x86 DLL。安装程序是 `PrimeSetup.exe`（C + Win32，各架构一个，随 DLL 放在安装包中），不依赖 PowerShell：Windows 7 自带的 PowerShell 2.0 没有 `Get-FileHash`，WinPE 默认不带 PowerShell，嵌入式的定制版本也可能没有。安装包与安装目录布局相同（x64 在顶层，x86、ARM64 在 `x86\`、`arm64\`），`scripts/tsf.ps1 package` 从各 preset 的 stage 组装。PrimeSetup 用 `IsWow64Process2`（没有时用 `IsWow64Process`）判断本机架构，32 位进程经 `Sysnative` 调用本机 regsvr32；64 位 WinPE 通常没有 WOW64，只注册本机 DLL。没有变化的文件跳过；正在使用的文件（已加载的 DLL、已映射的词典）不能覆盖，先改名为 `*.old` 再复制新文件，旧文件在重启时或之后的安装中删除。
- WinPE：注册表在内存中，每次启动都要注册（在 `startnet.cmd` 中运行 `PrimeSetup.exe` 或 `regsvr32`），或者在制作镜像时把注册项写入离线 SOFTWARE hive。官方 WinPE 是否带完整的 TSF（msctf.dll、ctfmon）需要验证；第三方 PE 一般都带。

**开发与测试**

- 与 COM 无关的逻辑（键码转换、UTF-8/UTF-16 偏移转换、候选窗布局计算）放在独立文件中，在主机单元测试中覆盖。
- DLL 一旦加载就被所有进程锁定。开发时每次构建使用带序号的文件名重新注册（新进程加载新文件），或者注销后再替换。
- 在记事本、Edge、Windows Terminal、cmd（conhost）中验证，调试时把调试器附加到宿主进程。

**参考**

- `ref/weasel/WeaselTSF`（GPL-3.0）：只参考结构和兼容性处理（按键测试序列、组字、显示属性、注册分类），不复制代码。PRIME 主体是 MPL-2.0。
- Microsoft Windows-classic-samples 中的 SampleIME（C++ TSF + GDI 候选窗），使用前核实许可证。

## 8. Notepad 测试应用

Notepad 是第一阶段的集成测试程序，也是未来 LLM Agent GUI 的原型。

### 8.1 Raw Mode

支持基本纯文本编辑功能，包括：

- 新建、打开及保存文件。
- UTF-8 多行编辑。
- 光标移动、文本选择。
- 剪切、复制、粘贴。
- 撤销、重做。
- IME Preedit、候选窗口、文节调整。
- 输入语言及输入法切换。
- 行列号、字符编码、IME 开关键状态栏。
- Keyboard Inspector。

编辑控件自研（`widgets/textedit`），不使用 `lv_textarea`：

- `lv_textarea` 把全部文本放在一个 label 中，大文件编辑很慢，而且不支持按文节绘制下划线。
- 文本存储采用 gap buffer 或 piece table，按行布局与渲染。

### 8.2 Preview Mode

使用 MD4C 解析 Markdown，通过原生 LVGL Widget 渲染，不经过 HTML。

| Markdown 功能 | 优先级 |
|---|---|
| 标题、段落 | P0 |
| 粗体、斜体 | P0 |
| 有序、无序列表 | P0 |
| Inline Code | P0 |
| Fenced Code Block | P0 |
| GFM Table | P0 |
| Blockquote | P0 |
| Horizontal Rule | P0 |
| 链接、代码复制 | P1 |
| 任务列表 | P1 |
| 语法高亮 | 不实现 |
| 图片、LaTeX、Mermaid | 不实现 |
| HTML/CSS | 不支持 |

- Raw 和 Preview 共用同一份源文本。Notepad 用 Ctrl+P 切换（F1–F5 已分配），预览只读。
- GFM Table 使用 grid 布局加 spangroup 实现，因为 `lv_table` 的单元格不支持行内样式。
- 使用 Unifont 期间的样式变通：标题用整数倍放大，粗体通过横向偏移 1px 重绘伪造，斜体暂以颜色区分。
- Markdown Renderer 封装为独立的 LVGL 组件，预留 `set_text()`、`append_text()` 和 `clear()` 接口，供未来 Agent 的流式输出使用。
- 第一版采用完整文档解析，不实现增量解析及 WYSIWYG 编辑。

## 9. 第三方依赖与工具链

### 9.1 第三方依赖

| 项目 | 用途 |
|---|---|
| LVGL | GUI |
| MD4C | Markdown Parser |
| SDL3 | Desktop Backend |
| Windows SDK | TSF 前端（只用系统 API，§7.4） |
| YY-Thunks | TSF 前端在 Windows 7 上运行（导入库，§7.4） |
| GNU Unifont | 默认位图字体（M0 起） |
| FreeType | CFF/OTF 字体渲染（M7） |
| Noto Sans CJK Super OTC | 中日韩地区字形（M7，可选部署） |
| Mozc Data | 日语转换数据 |
| Rime Data | 中文转换数据 |
| libhangul（后期参考） | 韩文输入 |

第三方依赖尽量保持最少。Mozc 和 librime 只作为算法及数据来源，不直接引入其完整运行时。

### 9.2 字体策略

**阶段一：Unifont（M0 起）**

- 选择原因：
  - BMP 全部字形约 2 MB，覆盖假名、汉字、谚文和注音。
  - 位图字体，不需要栅格化器，因此不需要 FreeType 和 `setjmp`。
  - 宽度只有 8px / 16px 两种，与 East Asian Width 对应，便于计算列号、对齐候选窗口。
  - GRUB 使用同一字体。
- 字体变体（来自 `font/precompiled/`）：
  - `unifont` + `unifont_upper` 合并为 `unifont.bin`。前者覆盖 Plane 0 共 57086 个字形；后者覆盖 Plane 1 共 49903 个、Plane 2 共 6586 个、Plane 3 共 1110 个。
  - `unifont_jp` 合并 `unifont_upper` 后生成 `unifont_jp.bin`。它用公有领域的 Izumi 字体（JIS X 0213）替换了 Plane 0 中约 9880 个字形，另含 Plane 2 的 1778 个字形，可在阶段一提供日本字形。
  - 按界面语言或当前输入法选择 `unifont.bin` 或 `unifont_jp.bin`。
- 接入方式：
  - 离线工具 `tools/fontgen` 把 `.hex` 转换为 `fonts/unifont*.bin`（码点 → 偏移的索引，1bpp 位图）。
  - 运行时由自定义 `lv_font_t`（实现 `get_glyph_dsc` / `get_glyph_bitmap`）加载。整数倍放大（如 2x = 32px）在加载器中完成。
  - 不使用 lv_font_conv 把字体编译成 C 数组，以保持字体外置。
- 已知局限：
  - 原生只有 16px，高分辨率 GOP 需要整数倍放大。
  - 除 `unifont_jp` 外没有 SC/TC/HK/KR 地区字形差异，默认汉字多为大陆字形。
  - 补充平面覆盖不完整：CJK 扩展 B 约有 4.2 万字，Unifont 只覆盖 Plane 2 的 6586 个。
  - 没有粗体、斜体及多种字号。

**阶段二：FreeType + Noto Sans CJK（M7 引入）**

- 使用 Super OTC（单个 TTC 文件，按 face index 选择地区），不分别部署 5 个地区的 OTF（合计约 80 MB）。2.004 版的 `NotoSansCJK.ttc` 共 45 个 face：Noto Sans CJK 七种字重 × JP / KR / SC / TC / HK，Noto Sans Mono CJK Regular / Bold × 五个地区。
- 按需读取字体文件：平台层提供随机读取接口（UEFI 为 `EFI_FILE_PROTOCOL` 的 SetPosition + Read），`prime_fontfile_t` 在其上做 4 KiB 块缓存（默认 1 MiB，4 路组相联），FreeType 通过 `FT_OPEN_STREAM` 的读回调访问。大块读取（CFF 索引等）绕过缓存。
- 选择 face 不靠固定序号：读取 TTC 各 face 的 `name` 表（排版家族名 / 子家族名），按"家族名最后一个词是地区代码、是否含 Mono、字重"打分。单 face 字体（如普通 TTF）所有角色都用 face 0，粗体用 `FT_GlyphSlot_Embolden`。
- 字体角色：界面、编辑器、候选窗、代码用等宽的 Noto Sans Mono CJK（西文半角、汉字全角，与 Unifont 的 8 / 16 px 网格一致）；Markdown 正文用 Noto Sans CJK Regular，粗体和 h1 用 Bold（h1 为 2 倍，h2 为 1.5 倍）。同一 face 的不同字号共享 `FT_Face`，各自一个 `FT_Size` 和字形缓存（LRU，默认每个字体 1 MiB）。
- 行高取 OS/2 typo 框（Noto 为 1 em）加 0.25 em 行距：16 px 字体行高 20 px。
- 地区：`[font] region = auto` 时按当前输入法的语言选择（zh_CN → SC，zh_TW → TC，zh_HK / yue_HK → HK，ja → JP，ko → KR），切换输入法时重建字体；也可固定为某一地区。
- Unifont 通过 `font->fallback` 作为缺字兜底保留（随后是 Montserrat 的 LV_SYMBOL 图标）；字体文件缺失或无法解析时整体回退到 Unifont。JP 地区的 Unifont 用 `unifont_jp.bin`。

### 9.3 UEFI 工具链

- 使用 CMake + clang + lld-link，目标三元组 `x86_64-unknown-windows` / `aarch64-unknown-windows`。
- 编译参数：`-ffreestanding -fshort-wchar -mno-red-zone`（x86_64）。
- 子系统：应用使用 `efi_application`，PrimeDxe 使用 `efi_boot_service_driver`。
- UEFI 头文件使用 EDK2 的 `MdePkg/Include`，只用头文件，不使用 EDK2 的构建系统和库。LVGL 的 UEFI 驱动通过 `LV_USE_UEFI_INCLUDE` 指向一个包装头文件。
- 自带精简 libc shim（`libc/`），提供 MD4C 以及后期 FreeType 需要的 `mem*`、`str*`、`qsort`、`setjmp`/`longjmp` 等函数。LVGL 配置为使用内置的 stdlib（`LV_STDLIB_BUILTIN`，包括 TLSF 分配器、`lv_snprintf` 和字符串函数），尽量减少 shim 的范围。FreeType 引入后，shim 的工作量会明显增加。

## 10. 项目目录结构

```
prime-ime/
├── CMakeLists.txt
├── README.md
├── plan.md
├── progress.md
├── AGENTS.md
├── LICENSE                   # 许可证划分说明
├── LICENSES/                 # MPL-2.0.txt, BSD-2-Clause.txt
├── include/                  # BSD-2-Clause
│   ├── prime.h
│   ├── prime_types.h
│   └── prime_dict_format.h   # 运行时与 dicttool 共用
├── core/
│   ├── context.c
│   ├── dictionary.c
│   ├── trie.c
│   ├── lattice.c
│   ├── viterbi.c
│   ├── candidate.c
│   └── keymap.c              # 逻辑动作定义
├── engines/
│   ├── table/
│   ├── phonetic/
│   └── composition/
├── methods/
│   ├── direct/
│   ├── pinyin/
│   ├── wubi/
│   ├── bopomofo/
│   ├── cangjie/
│   ├── jyutping/
│   ├── japanese/
│   └── hangul/
├── platform/
│   ├── uefi/                 # 含自研 LVGL indev、按键映射
│   ├── sdl/
│   ├── win32/                # VK → prime_key_event_t（C，不依赖 COM）
│   └── tsf/                  # Windows 输入法 DLL（C++，Win32 + GDI，§7.4）
├── libc/                     # UEFI 精简 libc shim
├── protocol/
│   ├── prime_protocol.h      # BSD-2-Clause
│   ├── driver.c
│   └── client.c
├── widgets/
│   ├── ime/
│   ├── textedit/
│   ├── markdown/
│   └── font/                 # Unifont 加载器、FreeType 字体、字体组装
├── apps/
│   └── notepad/
├── third_party/
├── data/
├── tools/
│   ├── dictgen/              # Python 前端
│   ├── dicttool/             # C host tool：Trie 构建与序列化
│   └── fontgen/              # Unifont .hex → unifont.bin
└── tests/
    └── harness/              # 命令行测试：按键序列 → 转换结果
```

建议的部署目录：

```
EFI/
└── PRIME/
    ├── PrimeDxe.efi
    ├── Notepad.efi
    ├── prime.ini
    ├── notepad.ini
    │
    ├── dict/
    │   ├── pinyin.dict
    │   ├── wubi86.dict
    │   ├── japanese.dict          # full
    │   └── japanese-lite.dict     # lite
    │
    ├── tables/
    │   ├── romaji.tsv
    │   └── shuangpin.tsv
    │
    ├── fonts/
    │   ├── unifont.bin            # unifont + unifont_upper
    │   ├── unifont_jp.bin         # unifont_jp + unifont_upper
    │   └── NotoSansCJK.ttc        # 阶段二：Noto Sans CJK Super OTC（可选）
    │
    ├── layouts/                   # 布局（[keys]）及逻辑动作 keymap
    │   ├── ansi.ini
    │   ├── jis109.ini
    │   ├── de.ini
    │   ├── fr.ini
    │   └── uk.ini
    │
    ├── locale/
    │   ├── en.ini
    │   ├── zh_CN.ini
    │   ├── zh_TW.ini
    │   └── ja_JP.ini
    │
    ├── user/
    │   ├── pinyin.dict
    │   ├── japanese.dict
    │   └── history.dat
    │
    └── licenses/
```

## 11. 开发路线图

先用最简单的五笔贯通数据、算法、API 和 UI。IME Core 与 GUI 并行推进，Markdown 渲染器放到 Protocol 之后，避免前期时间都花在 GUI 上。

**M0：基础运行环境**
clang/lld 工具链、libc shim、UEFI / SDL3 平台层、自研 LVGL indev、逻辑动作与 F 键映射、Unifont 加载器、Keyboard Inspector。

**M1：IME Core + 五笔**（可与 M2 并行）
dictgen 与 dicttool、Dictionary、Table Engine、Context。命令行测试 harness（按键序列 → 转换结果）在桌面和 CI 上运行。

**M2：Notepad 基础功能**
自研 textedit、文件读写、基本快捷键、Preedit 与候选窗口、输入法切换。

**M3：中文全拼**
引入 rime-essay。Phonetic Engine、音节 ID Trie、Lattice、Viterbi、简拼，达到智能 ABC 级别的音节切分及词组转换。

**M4：日文输入法**
实现 Romaji、假名汉字转换（KKC）、文节候选与边界调整、F6–F10 转换。按 §4.1 核对 Mozc 导入数据，按 §4.2 建立整句主机基线，依次评测 full 的矩阵量化和 lite 的词表裁剪，并用按键回归验证文节调整后的候选保留行为。

**M5：EFI Protocol**
PrimeDxe.efi 与 Protocol Client，验证静态链接与共享 Driver 两种使用方式，以及用户词典写入策略。

**M6：Markdown Renderer**
MD4C 与 LVGL Widgets，实现 Raw / Preview 模式及表格、代码块渲染（Unifont 样式变通）。

**M7：繁体中文、粤语与地区字形**
Bopomofo / Cangjie / Quick / Jyutping 复用现有引擎。引入 FreeType 和 Noto Sans CJK Super OTC，实现地区字形选择。

**M8：兼容性与发布**
OVMF、实体机、CI，覆盖不同 Firmware、键盘及 CPU 架构；Secure Boot 签名说明。

**M9：后续扩展**
Hangul、自定义 USB HID 驱动、其他输入方案，向 LLM Agent 提供组件，以及串口文本前端。

**M10：Windows TSF 前端**（§7.4，不依赖 M6–M9，可以提前进行）
1. 最小可用：注册、五笔、内嵌 preedit、GDI 候选窗、词典文件映射，x64。
2. 拼音、日文（文节显示属性、F6–F10）、繁体与粤语 profile，x86 / ARM64。
3. WinPE 部署验证，Unifont 候选窗字体。
4. 多进程用户词典（合并保存）、UILess 模式、安全桌面。

## 12. 待验证的技术决策

| 项目 | 内容 |
|---|---|
| 项目许可证 | 已定：主体 MPL-2.0，公开 API 头文件与 EFI Protocol BSD-2-Clause（§5.3）；进入 edk2-platforms 时是否需要 BSD-2-Clause-Patent 待评估 |
| 拼音词典质量 | essay 自动编码的多音字准确率；OpenCC t2s 转换后的权重合并 |
| Mozc 数据导入 | 活用词形、文节边界判断与前后缀代价的上游对照（§4.1）、矩阵量化及词表裁剪对转换结果的影响（§4.2） |
| 词典加载性能 | 实机上从 ESP 读取 20–40 MB 词典的耗时；lite 版裁剪策略 |
| 词典格式 | Double-array Trie 的空间及查询性能 |
| LVGL 自研 textedit | Preedit、文节下划线及候选窗口定位 |
| LVGL Spangroup | CJK 混排与换行已验证（M6）；QEMU TCG 中 plan.md（168 块）建立预览约 250 ms，实机待测 |
| 字体 | Unifont 放大效果；阶段二已实现（M7），实机上 117 MB 字体文件的随机读取性能待测（QEMU 中每组字体 80–130 ms） |
| EFI Protocol ABI | 已定（§6 接口约定与 ABI 细节，M5）；实机固件上的验证待 M8 |
| Firmware 键盘 | F 键上报、`EFI_SHIFT_STATE_VALID` 支持情况、Ctrl 控制码、JIS 及不同厂商兼容性 |
| 用户词典写入 | 策略已定（§6，M5）；实机 FAT 断电可靠性待 M8 测量 |
| TSF 词典打开耗时 | 映射后每个进程首次 `prime_dict_open()` 的结构检查耗时（尤其 japanese.dict）（§7.4） |
| TSF 多进程用户词典 | 合并保存的方式及 Core 接口（§7.4） |
| WinPE 中的 TSF | 官方 WinPE 是否带完整 TSF；conhost 中的输入法支持；注册方式（§7.4） |
