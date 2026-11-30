# AGENTS.md

给在本仓库中工作的编码代理（及人类贡献者）的约定。设计以 [plan.md](plan.md) 为准，进度和已知限制记录在 [progress.md](progress.md)。

## 构建与测试

```powershell
git submodule update --init           # deps/：构建用到的上游源码（固定 commit）
scripts/fetch-deps.ps1                 # ref/：EDK2 头文件、Unifont、YY-Thunks（-NotoCJK 加 Noto Sans CJK；-WindowsOnly 只取 YY-Thunks）
scripts/build.ps1 sdl -Test            # 主机单元测试 + harness 回归用例（每次改动后运行）
scripts/build.ps1 uefi-x64 -Deploy     # → qemu/uefi/EFI/PRIME（另有 uefi-aa64）
python tools/qemu/qemu_smoke.py --arch x64 --steps "wait:25;shot:a;key:ctrl-q;wait:3"
scripts/build.ps1 win-x64              # PrimeTsf.dll + 数据（win-x86 / win-arm64 只构建 DLL）
scripts/tsf.ps1 install                # 组装 build/package/PRIME 并用 PrimeSetup.exe 安装
```

uefi-\*、win-\* 构建不得有警告（CI 视警告为失败）。修改平台层或 UI 后用 `qemu_smoke.py` 截图检查。

## 通用规则

- **IME Core（`core/`、`include/`）** 不依赖 UEFI、LVGL 和平台层；无全局可变状态；内存来自调用者传入的分配器；只用整数；字符串为 UTF-8 加显式长度。
- **UEFI 是 freestanding**：只能用 `libc/include` 已有的函数（没有 `sscanf`、文件 I/O、浮点 printf）。缺的函数加到 `libc/`，并在 `tests/test_core.c` 中测试。EDK2 头文件只经 `platform/uefi/prime_efi.h` 引入。
- **`deps/`、`ref/` 只读**。绕过上游问题时在本仓库写 shim。新增构建依赖加为 `deps/` 下的 submodule；`ref/` 中的内容由 `scripts/fetch-deps.ps1` 按版本号和 SHA-256 获取，升级时同步修改脚本和 CMake 中的版本号。
- **LVGL 是 master（v10）**：API 以 `deps/lvgl/include/lvgl` 为准；许多 getter 不接受 NULL，要传具体对象。
- 新文件加 SPDX 头：`include/` 和 `protocol/prime_protocol.h` 用 `BSD-2-Clause`（只能包含 BSD 或系统头文件，不放实现），其余 `MPL-2.0`。代码注释用英文。
- 构建产物只出现在 `build/`；`ref/`、`qemu/`、`build/` 不入库。

## 分模块规则

- **输入法**：修改 IME 行为时同步更新 `tests/harness/*.txt`。新增形码或音码方法只加 `methods/<name>/<id>.ini`、dictgen 步骤和 CMake 词典规则，不改 C 代码（音节表在词典的 SYLL 段）。Phonetic Engine 改动后另跑 `tests/harness/pinyin_eval.txt`，得分不得下降。
- **词典格式**只在 `include/prime_dict_format.h` 定义，`tools/dicttool` 与运行时共用读取代码；格式变化时提升 `PRIME_DICT_VERSION`。运行时不信任词典：所有偏移和 Trie 访问做边界检查（`tests/test_ime.c` 有随机损坏测试）。
- **键位**：`data/layouts/ansi.ini` 与 `core/keymap.c` 的内置默认值逐字一致（有测试）。F6–F10 固定用于日语转换，F1–F5 留给应用。Windows 键位在 `[keymap.windows]` 段。
- **应用按键**由 indev hook 以 `prime_key_event_t` 依次交给 IME、快捷键和 `prime_textedit_handle_key()`，不用 `LV_EVENT_KEY`。`prime_textbuf.c`、`prime_textcodec.c` 不依赖 LVGL，改动时在 `tests/test_textbuf.c` 补测试。
- **Markdown**：`prime_md.c`（不依赖 LVGL）在 `tests/test_markdown.c` 中以 `prime_md_dump()` 对照测试；`prime_markdown.c` 的每个顶层块恰好对应一个子对象（增量更新依赖这一点）。预览行为在 `tests/test_notepad.c`。改动渲染后用 `qemu_smoke.py --copy tests/markdown/sample.md` 截图。
- **字体**：`tools/fontgen/fontgen.py` 与 `prime_unifont_format.h` 同步修改，格式变化时提升 `PRIME_UFNT_VERSION`。FreeType 只编译 `cmake/freetype.cmake` 列出的模块（与 `prime_ftmodule.h` 同步），选项在 `prime_ftoption.h` 中对上游默认值 `#undef`。字体文件只经 `prime_fontfile_t` 流式读取，内容不可信，偏移都要检查。改动后跑 `test_font`，并用 `qemu_smoke.py --copy tests/markdown/regions.md --app "Notepad.efi regions.md"` 按 F5 检查各地区字形。
- **EFI Protocol**：`protocol/prime_protocol.h` 只依赖 EFI 基本类型，数值显式写出，与 Core 的一致性由 `protocol/service.c` 的静态断言保证。ABI 只在末尾追加，不兼容的修改提升主版本。应用经 `prime_client.h` 使用 IME。改动协议、驱动或用户词典后运行 `qemu_smoke.py --set ime.learning=true --run "PrimeTest.efi learn"`。
- **Windows TSF（`platform/tsf/`）** 是唯一的 C++ 代码：C++17，无异常、RTTI、STL、ATL，静态 CRT，只依赖系统 DLL；COM 回调不让错误传出。Core 调用持有 `CoreGuard`，持锁时不调用 TSF；直接用 Engine API。与 COM 无关的逻辑放在 `platform/win32/`（C，不包含 `<windows.h>`），在 `tests/test_core.c` 中测试。改动后构建 `win-x64`、`win-x86`，并在记事本中实际输入（`PRIME_TSF_LOG=<文件>` 打开日志）。
- **Windows 7 兼容**（ARM64 为 Windows 10）：x86 / x64 链接 YY-Thunks 的 Windows 7 导入库，之后的 API 只能用其 `ThunksList.md` 中列出的，否则用 `GetProcAddress`；`tools/check_win7_imports.py` 在链接后检查导入表。升级 YY-Thunks 时同步修改 `fetch-deps.ps1` 的版本号、SHA-256 和 CMake 的 `PRIME_YY_THUNKS_DIR`。
- **安装程序 `PrimeSetup.exe`（`platform/tsf/setup.c`）**：C + Win32，不依赖 PowerShell；可测试的逻辑在 `platform/win32/win32_setup.c`（`tests/test_core.c`）；`.prime-tsf-files` 清单格式保持兼容。改动后在临时目录中以 `PRIME_SETUP_TEST=1` 和 `__COMPAT_LAYER=RunAsInvoker` 运行安装、重装、卸载。
