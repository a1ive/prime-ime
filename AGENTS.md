# AGENTS.md

给在本仓库中工作的编码代理（及人类贡献者）的约定。设计以 [plan.md](plan.md) 为准，进度记录在 [progress.md](progress.md)。

## 构建与测试

```powershell
git submodule update --init           # deps/：构建用到的上游源码（固定 commit）
scripts/fetch-deps.ps1                 # ref/：EDK2 头文件、Unifont 发布包与 YY-Thunks（-NotoCJK：再加 Noto Sans CJK；-WindowsOnly：只取 YY-Thunks）
scripts/build.ps1 sdl -Test            # 主机单元测试 + harness 回归用例（每次改动后运行）
scripts/build.ps1 uefi-x64 -Deploy     # EFI 镜像 → qemu/uefi/EFI/PRIME
scripts/build.ps1 uefi-aa64
python tools/qemu/qemu_smoke.py --arch x64 --steps "wait:25;shot:a;key:ctrl-q;wait:3"
scripts/build.ps1 win-x64              # PrimeTsf.dll + 数据（win-x86 / win-arm64 只构建 DLL）
scripts/tsf.ps1 install                # 组装 build/package/PRIME 并用其中的 PrimeSetup.exe 安装、注册 Windows 输入法（package：只组装）
```

UEFI 构建应当没有任何警告。修改平台层或 UI 后，要用 `qemu_smoke.py` 截图检查。

## 规则

- **IME Core（`core/`、`include/`）**：不依赖 UEFI、LVGL 和平台层；不使用全局可变状态；内存通过调用者传入的分配器获得；只用整数，不用浮点；字符串一律 UTF-8 加显式长度。
- **UEFI 目标是 freestanding**：只能使用 `libc/include` 中已有的函数（没有 `sscanf`、文件 I/O 和浮点 printf）。缺少的函数加到 `libc/`，并在 `tests/test_core.c` 中补充测试。
- **EDK2 头文件**只通过 `platform/uefi/prime_efi.h` 引入。
- **`deps/`、`ref/` 是只读的上游源码**，不修改；需要绕过上游问题时，在本仓库中写 shim（例如 `platform/uefi/efi.h`）。构建用到的 git 仓库是 `deps/` 下的 submodule（固定 commit，Dependabot 每周提更新 PR，CI 通过后再合并）；EDK2、Unifont 和只作参考的仓库放在 `ref/`，由 `scripts/fetch-deps.ps1` 按版本号获取（Unifont 校验 SHA-256，升级版本时同步修改脚本和 CMake 中的版本号）。新增构建依赖时加为 `deps/` 下的 submodule。
- **LVGL 是 master（v10 开发版）**：API 以 `deps/lvgl/include/lvgl` 为准，许多 v9 API 已删除或改名。
- `data/layouts/ansi.ini` 必须与 `core/keymap.c` 中的内置默认值逐字一致（有测试检查）。
- `tools/fontgen/fontgen.py` 与 `widgets/font/prime_unifont_format.h` 同步修改，格式变化时提升 `PRIME_UFNT_VERSION`。
- **FreeType（`deps/freetype`）**：只编译 `cmake/freetype.cmake` 列出的模块，模块表 `widgets/font/freetype/prime_ftmodule.h` 与之同步；选项在 `prime_ftoption.h` 中对上游默认值做 `#undef`，不复制上游文件。`prime_ftsystem.c` 代替上游 ftsystem.c（不支持按路径打开）。字体文件只通过 `prime_fontfile_t`（块缓存）以流方式读取，不整体读入；字体文件内容不可信，`prime_fontfile.c` 的偏移都要检查（`tests/test_font.c` 有截断和随机损坏测试）。FreeType 内存走 LVGL 堆。改动字体代码后跑 `test_font`，并用 `qemu_smoke.py --copy tests/markdown/regions.md --app "Notepad.efi regions.md"` 按 F5 截图检查各地区字形。
- 词典格式只在 `include/prime_dict_format.h` 定义，`tools/dicttool` 与运行时共用读取代码（`core/dictionary.c`、`core/trie.c`）；格式变化时提升 `PRIME_DICT_VERSION`。运行时不得信任词典内容：所有偏移和 Trie 访问都要做边界检查（`tests/test_ime.c` 有随机损坏测试）。
- 修改 IME 行为时，同步更新 `tests/harness/*.txt` 回归用例。
- 应用的按键由 indev hook 以 `prime_key_event_t` 依次交给 IME（`widgets/ime`）、快捷键和 `prime_textedit_handle_key()`，不使用 LVGL 的 `LV_EVENT_KEY`（没有修饰键）。`widgets/textedit/prime_textbuf.c`、`prime_textcodec.c` 不依赖 LVGL，改动时在 `tests/test_textbuf.c` 补充测试。
- **Markdown（`widgets/markdown/`）**：`prime_md.c` 把 MD4C 的回调整理成文档树，不依赖 LVGL，改动时在 `tests/test_markdown.c` 补充用例（`prime_md_dump()` 的文本对照）；`prime_markdown.c` 只把文档树变成 LVGL 控件，每个顶层块恰好对应一个子对象（增量更新依赖这一点）。Notepad 的预览行为在 `tests/test_notepad.c` 中测试。改动渲染后用 `qemu_smoke.py --copy tests/markdown/sample.md` 截图检查。
- LVGL v10 的许多 getter 不接受 NULL（如 `lv_display_get_horizontal_resolution(NULL)` 返回 0），要传入具体对象。
- 新增形码输入法只需加 `methods/<name>/<id>.ini`、dictgen 步骤和 CMake 中的词典规则，不改 C 代码。音码输入法（Phonetic Engine）同理：音节表由词典的 SYLL 段提供，不写在 C 代码里。
- Phonetic Engine 改动后，除 `tests/harness/pinyin.txt` 外，再跑一遍 `tests/harness/pinyin_eval.txt`（整句准确率评测，不在 ctest 中），确认得分没有下降。
- **EFI Protocol**：`protocol/prime_protocol.h` 只依赖 EFI 基本类型，数值显式写出；改动 Core 的键码、动作或结果标志时同步修改并保持 `protocol/service.c` 的静态断言通过。ABI 只能在末尾追加（结构体字段、协议函数），不兼容的修改要提升主版本。应用通过 `prime_client.h` 使用 IME，不直接创建 Engine。改动协议、驱动或用户词典后，在 QEMU 中运行 `PrimeTest.efi learn`（`qemu_smoke.py --set ime.learning=true --run "PrimeTest.efi learn"`）。
- F6–F10 固定用于日语转换；F1–F5 留给应用（plan.md §7.2）。
- **Windows TSF 前端（`platform/tsf/`）** 是唯一的 C++ 代码：C++17，不用异常、RTTI、STL 和 ATL，静态 CRT，只依赖系统 DLL；COM 回调不能让错误传出（DLL 崩溃会带崩宿主程序）。Core 调用都持有 `CoreGuard`，持锁时不调用 TSF。它直接使用 Engine API（不经 `prime_client.h`）。与 COM 无关的逻辑放在 `platform/win32/`（C，不包含 `<windows.h>`），在 `tests/test_core.c` 中测试。Windows 键位在 `[keymap.windows]` 段。改动后构建 `win-x64` 和 `win-x86`，无警告，并在记事本中实际输入验证（`PRIME_TSF_LOG=<文件>` 打开日志）。
- **TSF 前端最低支持 Windows 7**（ARM64 为 Windows 10）：x86 / x64 链接 YY-Thunks 的 Windows 7 导入库（`ref/YY-Thunks-*`，MIT），Windows 7 之后的 API 只能用 YY-Thunks `ThunksList.md` 中列出的，否则用 `GetProcAddress`。链接后 `tools/check_win7_imports.py` 按 Windows 7 的导出表检查导入表，不通过则构建失败。
- **安装程序 `PrimeSetup.exe`（`platform/tsf/setup.c`）** 用 C 和 Win32 编写，不依赖 PowerShell（Windows 7、WinPE），同样链接 YY-Thunks 并检查导入表；`scripts/tsf.ps1` 只负责组装安装包和调用它。安装包与安装目录布局相同（x64 文件在顶层，x86、ARM64 的 DLL 和 PrimeSetup.exe 在 `x86\`、`arm64\`）。路径分类、清单解析、各架构安装哪些文件放在 `platform/win32/win32_setup.c`，在 `tests/test_core.c` 中测试；`.prime-tsf-files` 清单格式保持兼容。改动后在临时目录中以 `PRIME_SETUP_TEST=1`（不检查管理员权限，只打印 regsvr32 命令）和 `__COMPAT_LAYER=RunAsInvoker` 运行安装、重装、卸载。升级 YY-Thunks 时同步修改 `scripts/fetch-deps.ps1` 中的版本号与 SHA-256 和 CMake 中的 `PRIME_YY_THUNKS_DIR`。
- 新文件加 SPDX 头：`include/` 下的公开 API 头文件和 `protocol/prime_protocol.h` 用 `BSD-2-Clause`，其余一律 `MPL-2.0`（见 LICENSE）。BSD 头文件只能包含 BSD 头文件或系统头文件，实现代码不要放进 `include/`。代码注释用英文。
- 构建产物只出现在 `build/`；`ref/`、`qemu/`、`build/` 不入库。
- **CI（`.github/workflows/ci.yml`）** 在 Windows 上构建全部 preset 并运行 `sdl` 测试；uefi-*、win-* 构建日志中出现任何警告即失败。构建结果（各 preset 的 `stage/`）作为 artifact 上传。
