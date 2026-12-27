# PRIME — PRe-boot Input MEthod

A small, portable, fully offline input method engine for Chinese, Japanese and Korean, written in C for the UEFI pre-boot environment. The same core runs as a Windows input method (TSF) and as an SDL3 desktop app for testing.

![PRIME Notepad running in UEFI firmware (QEMU/OVMF)](docs/images/notepad-ime.png)

*Notepad.efi in UEFI firmware. Glyph shapes follow the active input method (Japanese here).*

## Features

**Input methods**

| Language | Method | Data |
|---|---|---|
| Simplified Chinese | Full pinyin: whole-sentence conversion, partial selection, abbreviations, completion of the last syllable, `'` separator, common misspellings | rime-luna-pinyin + rime-essay, converted with OpenCC |
| Simplified Chinese | Double pinyin (Xiaohe, Microsoft, Ziranma, Sogou, Smart ABC) | Share the full pinyin dictionary |
| Simplified Chinese | Wubi 86 | rime-wubi |
| Simplified Chinese | Wubi + Pinyin (`wubi_pinyin`), no prefix required | Shares the Wubi 86 and full pinyin dictionaries |
| Traditional Chinese | Zhuyin (Dachen layout), Cangjie 5, Quick (Sucheng) | rime-luna-pinyin, rime-essay, rime-cangjie, rime-quick |
| Cantonese | Jyutping (toneless) | rime-cantonese |
| Japanese | Romaji kana-kanji conversion: whole sentences, bunsetsu editing (move, shrink, extend), per-segment candidates, F6–F10 kana / width conversion | Mozc |
| Korean | Two-set (dubeolsik) Hangul | — |

- Japanese conversion follows Mozc: a Viterbi decoder over the Mozc dictionary with part-of-speech connection costs and Mozc's segment boundary rules. On 308 sentences of Mozc's own evaluation set, the full dictionary gets 280 right (the unquantized reference gets 281). For slow firmware, a *lite* dictionary (38 MiB instead of 67 MiB) can replace it: list `japanese-lite` in place of `japanese` in `prime.ini`.
- Pinyin converts 97 of the 98 sentences of `tests/harness/pinyin_eval.txt`.
- New table-based (shape) or phonetic methods are a `methods/<id>.ini` file and a dictionary build rule; no C code.
- Optional learning ranks candidates by frequency and recency. It is off by default because it writes to the ESP.

**UEFI**

- **Notepad** — a text editor with inline preedit, segment underlines and a candidate window; UTF-8 / UTF-16, LF / CRLF; undo, find, go to line; a read-only **Markdown preview** (CommonMark + GitHub tables, task lists, alerts and footnotes) rendered with native LVGL widgets.
- **Keyboard Inspector** — shows what the firmware reports for each key and what PRIME makes of it.
- **`EFI_PRIME_PROTOCOL`** — `PrimeDxe.efi` lets several applications share one engine and its loaded dictionaries; the protocol header is BSD-2-Clause, so firmware, boot loaders and closed-source applications can use it. Applications can also link the engine statically.
- **Keyboard layouts** — US (ANSI), JIS 109, German, French and UK. PRIME reads the firmware's layout from HII and corrects the characters, including AltGr and dead keys.
- **Fonts** — GNU Unifont (bitmap, always available) or Noto Sans CJK through FreeType, with Simplified Chinese, Traditional Chinese, Hong Kong, Japanese or Korean glyph shapes chosen from the active input method.
- x64 and AArch64; dictionaries, fonts and settings are files on the ESP, not part of the binaries.

**Windows**

- `PrimeTsf.dll`, a TSF text service with Chinese (Simplified, Traditional, Hong Kong), Japanese and Korean profiles, inline preedit and a GDI candidate window. Apps using TSF UILess mode can draw the candidate list themselves, set page boundaries and control selection.
- About 300 KB, only system DLLs, Windows 7 and later (ARM64: Windows 10). Dictionaries are memory-mapped and shared by all processes.
- `PrimeSetup.exe` installs without PowerShell, so the package also works on Windows 7 and WinPE.

## Download

There are no tagged releases yet. Every push to `master` is built by [GitHub Actions](https://github.com/a1ive/prime-ime/actions/workflows/ci.yml); open the latest successful run and download its artifacts (requires a GitHub account):

| Artifact | Contents |
|---|---|
| `prime-uefi-x64`, `prime-uefi-aa64` | The `EFI\PRIME` directory: applications, `PrimeDxe.efi`, dictionaries, layouts, Unifont |
| `prime-win-x64` | `PrimeTsf.dll`, `PrimeSetup.exe` and the data |
| `prime-win-x86`, `prime-win-arm64` | `PrimeTsf.dll` and `PrimeSetup.exe` only |

The CI builds do not include Noto Sans CJK; add `fonts/NotoSansCJK.ttc` ([Noto Sans CJK 2.004 Super OTC](https://github.com/notofonts/noto-cjk/releases)) for regional glyphs.

## Install and run

### UEFI

Copy the `prime-uefi-*` artifact to `\EFI\PRIME\` on a FAT-formatted ESP or USB drive, boot into a UEFI Shell, and run:

```
fs0:\EFI\PRIME\Notepad.efi notes.txt
fs0:\EFI\PRIME\KeyInspector.efi
```

File paths are relative to `\EFI\PRIME\`; a path starting with `\` is relative to the volume root. Secure Boot must be off unless you sign the images yourself. Settings are in `prime.ini` (input methods, keyboard layout, font, learning).

Applications load `PrimeDxe.efi` from their own directory the first time and leave it resident, so later applications start without reloading dictionaries. If the driver cannot be loaded (Secure Boot), they run the engine in-process.

| Key | Action |
|---|---|
| F12 / F11 | IME on / off; next input method (pinyin → Wubi → Wubi + Pinyin → Japanese → Cangjie → Quick → Jyutping → Zhuyin → Hangul → Xiaohe → Microsoft → Ziranma → Sogou → Smart ABC) |
| Ctrl+. or Ctrl+B | Switch Chinese / ASCII punctuation |
| Space, 1–9 | Convert / next candidate; pick a candidate |
| PageUp / PageDown | Candidate pages (pinyin and Wubi also `-` / `=`) |
| Enter / Esc | Commit as shown / cancel |
| ← / →, Shift+← / Shift+→ | Japanese: move between segments, shrink / extend a segment (Ctrl+K / Ctrl+L if the firmware does not report Shift) |
| F6 – F10 | Japanese: hiragana, katakana, half-width katakana, full-width / half-width alphanumerics |
| Ctrl+P | Markdown preview |
| Ctrl+R | Display resolution and UI scale (UEFI Notepad) |
| F1 | All Notepad shortcuts |
| F5 | Glyph region: auto → SC → TC → HK → JP → KR → Unifont |

Japanese example: type `nihongo`, press Space to get 日本語, Enter to commit. Zhuyin uses the Dachen layout, with tones on 6 3 4 7 and Space for the first tone.

#### Fuzzy full pinyin

Set `fuzzy = true` under `[phonetic]` in [pinyin.ini](methods/pinyin/pinyin.ini) and reload PRIME. The preset accepts `zongguoren` for 中国人 and `beijin` for 北京. It is off by default and applies only to standalone full pinyin (`id = pinyin`). Double pinyin and Wubi + Pinyin keep their own behavior.

- Edit `[fuzzy_initial]` for initials such as `zh = z`, `[fuzzy_final]` for finals such as `ang = an`, and `[fuzzy_syllable]` for whole readings such as `fa = hua`. Remove the leading `;` to enable an extra pair. Use lowercase letters and up to 128 pairs.
- Pairs work both ways. In `l = n r`, both `n` and `r` match `l`, but they do not match each other. Finals use the full written ending after the initial (including y/w as initials), so `iang = ian` and `uang = uan` are independent of `ang = an`.
- One initial and one final can change together. Each change adds `fuzzy_penalty` (default 1100) to the conversion cost. A whole-syllable rule costs one change and never chains. Raise the penalty to favor exact spellings. Abbreviations, completions and spelling corrections do not generate further variants.

#### Double pinyin

Select a layout from the table below. Type two keys per syllable and press Space to convert. The preedit shows the keys you typed. A final single key offers completions. An apostrophe starts a new pair. Enter commits the raw keys. Each layout has its own learned words.

| Layout | Method ID | Indicator | 你好 | 北京 | 西安 | 中国人 |
|---|---|---|---|---|---|---|
| Xiaohe 小鹤双拼 | [`flypy`](methods/shuangpin/flypy.ini) | 鹤 | `nihc` | `bwjk` | `xian` or `xiaj` | `vsgorf` |
| Microsoft 微软双拼 | [`mspy`](methods/shuangpin/mspy.ini) | 微 | `nihk` | `bzj;` | `xioj` or `xiaj` | `vsgorf` |
| Ziranma 自然码双拼 | [`zrm`](methods/shuangpin/zrm.ini) | 自 | `nihk` | `bzjy` | `xian` or `xiaj` | `vsgorf` |
| Sogou 搜狗双拼 | [`sogou`](methods/shuangpin/sogou.ini) | 搜 | `nihk` | `bzj;` | `xioj` or `xiaj` | `vsgorf` |
| Smart ABC 智能 ABC 双拼 | [`abc`](methods/shuangpin/abc.ini) | 智 | `nihk` | `bqjy` | `xioj` | `asgorf` |

In Microsoft and Sogou double pinyin, `;` completes a valid `ing` syllable even in ASCII punctuation mode. Elsewhere it types punctuation. For example, `bzj;;` commits 北京； in Chinese punctuation mode. The layouts use strict pairs without full-pinyin abbreviations, spelling corrections or Xiaohe shape codes.

To add a layout, copy [flypy.ini](methods/shuangpin/flypy.ini) or [mspy.ini](methods/shuangpin/mspy.ini) to `methods/<id>.ini` in the data directory. For source builds, put it in `methods/shuangpin/` and CMake will include it with the pinyin data. Set a unique matching `id`, `name` and `indicator`, keep `double_pinyin = true` and `dictionary = dict/pinyin.dict`, and add the ID to `[ime]` → `methods` or `[windows]` → `zh_CN` in `prime.ini`. On Windows include the method in the package and select it in Setup.

- `[initials]` and `[finals]` map each part to one key. Single letters default to themselves. The first key must be a lowercase letter. The second also accepts `;`, `,`, `.` and `/`.
- `[syllables]` overrides both parts. List zero initials here. For example, `an = an,aj` accepts two equivalent codes. Use lowercase and separate up to four pairs with commas and no spaces.
- Every canonical dictionary syllable needs a mapping. Multiple syllables may share a pair. The loader accepts up to 128 rules across the three sections and rejects incomplete layouts. All five layouts use `eh` for the rare standalone eh. In Smart ABC, this also spells chang. The syllables luan and lvan share `lp` in Smart ABC and `lr` in the other layouts.

#### Wubi + Pinyin

Select **五笔拼音** (`wubi_pinyin`, indicator **混**). Both `wqvb` and `nihao` offer **你好**. Try `wqvbkhlgnihao` followed by Space for **你好中国你好**. The fifth letter can start a new code after an exact Wubi match. A plausible pinyin continuation keeps the composition open, so `ruanjiankaifa` still gives **软件开发**. Press Space between words to force a boundary, especially after a short code or before an ambiguous abbreviation.

The default `priority = smart` favors single-letter Wubi and fully spelled pinyin from two letters on. For example, `ni` offers 你 and 悄. Exact Wubi normally beats abbreviations. When its only match is an extension or compatibility ideograph, a matching pinyin word can lead instead (`jsj` → 计算机). Choose `wubi_first` or `pinyin_first` to give exact Wubi or full pinyin a fixed preference.

The following settings are under `[mixed]` in [wubi_pinyin.ini](methods/mixed/wubi_pinyin.ini). Standalone Wubi and pinyin keep their own settings.

| Setting | Effect |
| --- | --- |
| `smart_overflow = true` | Wait for the fifth letter before committing the highlighted Wubi match. Set to `false` to always confirm manually. |
| `show_wubi = true` | Show the shortest known Wubi code beside a pinyin candidate, such as `你 wq` or `你好 wqvb`. Wubi completions keep their missing-letter hints. |
| `show_source = false` | Set to `true` to show the source before any Wubi code, for example `你好 拼 wqvb`. |
| `table_label = 五` | Label for exact Wubi matches. |
| `phonetic_label = 拼` | Label for pinyin candidates. |
| `user_label = 习` | Label for learned candidates. |
| `adaptive = true` | With Smart and learning enabled, recent corrections can favor one method on other ambiguous codes. Explicit choices for the current code take precedence. |

Each label accepts up to 15 UTF-8 bytes, for example `五笔`, `拼音` and `已学`. Omit a label or leave it empty to hide that source label. Reverse codes and Wubi completion hints remain available independently.

Learning is off by default. Repeated choices for the same input carry more weight than one recent correction. Ties favor the latest choice, and the frequency bonus declines as you choose other words. Wubi learns only exact matches with multiple candidates. Mixed input reinforces learned first choices but skips ordinary defaults so they do not vote on Smart ordering. Learning does not change sentence decoding.

Enable `learning = true` in `prime.ini` under `[windows]` for TSF or `[ime]` for UEFI and SDL. Mixed input uses a separate `wubi_pinyin.dict` user file. Private input ignores learned preferences.

#### Notepad display settings

Click the resolution in the title bar or press **Ctrl+R** while editing or previewing Markdown. Use ↑/↓, PageUp/PageDown or Home/End to select a resolution and ←/→ to change UI scale. You can also click the controls with a firmware pointer. The asterisk marks the current resolution.

- **Enter** applies the selection for this session. **Ctrl+S** in the picker also requests a save to `notepad.ini`.
- **Enter** again confirms the change. **Esc** or 10 seconds without confirmation restores the previous settings. If saving fails, the confirmed settings still apply for this session.
- With no preferred resolution, Notepad keeps the current usable GOP mode, including 4K and 8K. On exit it restores the original firmware mode. If a high resolution redraws slowly, try a lower one.

To see the modes offered by this firmware or override settings for one launch, run

```
fs0:\EFI\PRIME\Notepad.efi --list-modes
fs0:\EFI\PRIME\Notepad.efi --size 1920x1080 --scale 1 notes.md
```

Command-line options take precedence over `[display]` in `notepad.ini`, then `prime.ini`. Use `scale = 0` for automatic scaling (2× at widths of 1800 pixels or more, otherwise 1×), or `1` through `4` for a fixed scale. A nonzero `[font] size` still sets the outline font size in pixels. Remove the `resolution` and `scale` overrides from `notepad.ini` to inherit global settings.

### Windows

Extract `prime-win-x64`, put the files of `prime-win-x86` in an `x86\` subdirectory (32-bit applications need it) and those of `prime-win-arm64` in `arm64\`.

**Double-click `PrimeSetup.exe`** to choose input methods, or run `PrimeSetup.exe --gui [directory]`. Setup requests administrator rights. The window displays the UTF-8 `name` from the `[method]` section of each `methods/<id>.ini`. If the name is missing or invalid, it displays the method ID. It shows each method’s size and the total size of the installed files, counting shared dictionaries once. On an existing installation, checked methods are kept or added and unchecked ones are removed when you choose **Apply changes**. **Reset** restores the initial selection and learning setting. **Uninstall PRIME** requires confirmation.

The installed copy manages its own directory. To add more methods, open the full package and specify the same directory if you used a custom location. From a terminal you can still install directly with a command such as

```
PrimeSetup.exe install --methods=pinyin,japanese
```

This installs Pinyin and Japanese in %ProgramFiles%\PRIME. Append a directory to any command to use another location. Run the following commands from the full package when adding methods or upgrading.

| Command | Effect |
|---|---|
| `PrimeSetup.exe install` | Install all methods on a new machine or update the current selection |
| `PrimeSetup.exe install --methods=pinyin,japanese-lite` | Keep exactly Pinyin and the smaller Japanese dictionary |
| `PrimeSetup.exe install --add=wubi86` | Add Wubi to the current selection |
| `PrimeSetup.exe install --methods=wubi_pinyin` | Install only mixed input and both required dictionaries |
| `PrimeSetup.exe --learning=on` | Enable learning for all users of this installation without reinstalling |
| `PrimeSetup.exe --learning=off` | Disable learning and personalized ranking, keeping existing user files |
| `PrimeSetup.exe install --learning=on` | Enable learning during installation or upgrade |
| `PrimeSetup.exe list` | List installed method IDs |
| `PrimeSetup.exe uninstall --methods=pinyin` | Remove Pinyin. Removing the last method uninstalls PRIME |
| `PrimeSetup.exe uninstall` | Remove PRIME and its installed data |

Use the IDs shown in Setup or the filenames in `methods/` without `.ini`. Separate IDs with commas. Cangjie is shared by the Taiwan and Hong Kong profiles.

Setup and TSF read the ordered method lists in `[windows]` and the substitutions in `[method_fallbacks]`. Missing keys use the defaults compiled from [data/prime.ini](data/prime.ini). An empty value disables a language or substitution. For example, `japanese = japanese-lite` lets the Japanese profile use the smaller dictionary when only that variant is installed. PRIME checks one alternative per missing ID and keeps the first occurrence of each result.

PrimeSetup preserves the installed `prime.ini` and records the selection in `installed.ini`. When upgrading an older configuration, add the desired IDs (such as `zrm`, `sogou` or `abc`) to `[windows]` → `zh_CN` before installing those methods. Run `PrimeSetup.exe install --add=zrm,sogou,abc` to keep your current selection and add all three. On SDL and UEFI, add them to `[ime]` → `methods`. Only languages with selected methods in `[windows]` are registered. Run `install` again if you change the language assignments. Restart applications to pick up changes. To repair a damaged selection, use `install --methods=...` with the full list you want.

Use `arm64\PrimeSetup.exe` on ARM64 and `x86\PrimeSetup.exe` on 32-bit Windows. Then press Win+Space and pick **PRIME**; if it is missing, add the keyboard under Settings › Time & language › Language & region. Tap Shift, press Ctrl+Space or the Hankaku/Zenkaku / Han/Yeong key to turn the IME on or off; Ctrl+Shift+Space switches the method. The methods of each language are set in the `[windows]` section of `prime.ini`.

PRIME remembers the last method you chose from the tray menu or with Ctrl+Shift+Space for each language profile. If you choose Wubi in one app, you can keep using it in the next. When you return to unfinished input, the change takes effect after you finish or cancel it. PRIME stores the choice under `HKCU\Software\PRIME\Methods` even when learning is off. If the method is unavailable, PRIME uses the first working method in the configured order.

Reinstalling skips unchanged files; files in use are renamed to `*.old` and deleted at the next restart. Set `PRIME_TSF_LOG=<file>` to log to a file.

**Windows learning is off by default.** In PrimeSetup, check **Enable learning and automatic candidate ranking for all users**. Changing only this checkbox updates `[windows] learning` in the installed `prime.ini` without copying dictionaries or registering DLLs. Restart applications that use PRIME after turning it on or off. Upgrades keep the setting unless you explicitly change it. The separate `[ime]` setting does not enable Windows learning. Desktop applications under your account share selections by input method without a background service. Input codes, chosen words and phrases are stored **unencrypted** in `%LOCALAPPDATA%\PRIME\user\<id>.dict`.

PRIME suppresses personalization for recognized password, PIN and private fields, and when the scope query fails. When an editor such as Notepad3 omits the input scope, PRIME can learn at a caret in a checked window. It skips personalization when text is selected and the scope is missing. Custom fields that expose neither a privacy hint nor a recognizable password mask can look like ordinary text, so leave learning off in apps you do not trust to identify sensitive fields. AppContainer, low-integrity and elevated processes use only static dictionaries. To erase learned data, turn learning off, close applications using PRIME and remove the corresponding dictionary files from the user directory. Disabling learning or uninstalling PRIME leaves existing user files in place.

### Desktop (SDL3)

`build/sdl/stage/notepad.exe [--size 1280x800] [--zoom 2] [FILE]` and `keyinspect.exe` run the UEFI applications on Windows (Linux is untested). They do not use the system input method, so PRIME sees raw keys as in firmware.

### Chinese punctuation

With full or double pinyin, Wubi, Cangjie, Quick, Jyutping or Zhuyin active, press **Ctrl+.** to switch between Chinese and ASCII punctuation. UEFI also accepts **Ctrl+B** for firmware that cannot report Ctrl with a period. For example, typing `nihao,` in Pinyin produces `你好，` or `你好,`. You can switch while composing without losing your selection. In Zhuyin, use **Shift+,** and **Shift+.** for punctuation in either mode. The unshifted keys still type ㄝ and ㄡ.

PRIME Notepad and Keyboard Inspector show `[，。]` or `[,.]`. On Windows the language bar button turns from blue to green for ASCII punctuation and its tooltip names the mode.

Set `ascii_punct = true` under `[ime]` in `prime.ini` to start in ASCII mode on all platforms, including Windows. The default is `false`. Switching affects the current input context, survives method changes within it and leaves the configuration file unchanged. To rebind the shortcut, edit `punct_toggle` in the active layout's `[keymap]` or platform override section.

### Adding an input method

For a method that reuses an engine and its dictionaries, add `methods/<group>/<id>.ini` and list the ID in [data/prime.ini](data/prime.ini) under `[ime] methods` for SDL/UEFI and the desired `[windows]` profiles for Windows. Use a unique lowercase ASCII ID of up to 31 characters, matching the filename. Digits, underscores and internal or trailing hyphens are allowed. Set `name` to a UTF-8 label of up to 63 bytes.

CMake discovers methods in every group and stages them as `methods/<id>.ini`. It checks `dictionary` and, for mixed methods, `table_dictionary` against the dictionary build rules. A missing optional upstream skips dependent methods. An unknown dictionary path or a duplicate or mismatched ID stops configuration. Add `tests/harness/<id>.txt` to register a regression test automatically. A new dictionary still needs its own build and license rules.

## Build

Requirements: clang, lld-link and llvm-ar (LLVM 17 or later), CMake 3.21 or later, Ninja, Python 3. On Windows, `scripts/build.ps1` finds the LLVM, CMake and Ninja that come with Visual Studio.

```powershell
git submodule update --init      # upstream sources in deps/ (LVGL, SDL, FreeType, MD4C, Mozc, Rime data, OpenCC...)
scripts/fetch-deps.ps1           # ref/: EDK2 headers, Unifont, YY-Thunks (-NotoCJK: also Noto Sans CJK, 117 MB)
```

```powershell
scripts/build.ps1 uefi-x64 -Deploy   # UEFI images + data in build/uefi-x64/stage, copied to qemu/uefi/EFI/PRIME
scripts/build.ps1 uefi-aa64
scripts/build.ps1 sdl -Test          # desktop build, unit tests and IME regression tests
scripts/build.ps1 win-x64            # PrimeTsf.dll + data (win-x86 / win-arm64: DLL only)
scripts/tsf.ps1 install              # assemble build/package/PRIME and install it
scripts/tsf.ps1 install -Methods pinyin,japanese
scripts/tsf.ps1 install -Add wubi86
scripts/tsf.ps1 uninstall -Methods wubi86
```

Each build writes a `build/<preset>/stage/` directory laid out like `EFI\PRIME\`. With the tools on `PATH`, the presets also work directly (`cmake --preset uefi-x64`, `cmake --build --preset uefi-x64`, `ctest --preset sdl`).

UEFI builds pack static dictionaries and both Unifont files with Zstd by default. Keep the logical paths in the INI files unchanged. The loader looks for `dict/*.dict.zst` and `fonts/unifont*.bin.zst` first and tries the original file only if the compressed file is absent. Replace old copies when updating a USB drive. User dictionaries, the streamed TTC, SDL and Windows TSF data stay uncompressed.

To measure a USB drive, run `PrimeTest.efi bench` from the UEFI Shell. It opens each configured method in a fresh engine with CRC enabled and learning off, then checks both bitmap fonts. Each result gives bytes and firmware read calls, time in Read, unpacking (including buffer allocation), dictionary CRC, format validation, method initialization and total elapsed milliseconds including file open and close. It bypasses PrimeDxe but cannot flush firmware caches. For a comparison on the same device, replace the compressed files with their counterparts from `build/<preset>/raw/` and reboot. To build without the decoder, configure with `cmake --preset uefi-x64 -DPRIME_COMPRESS_ASSETS=OFF` and rebuild. Use `ON` to restore the default.

Testing:

- `tools/qemu/qemu_smoke.py` boots a stage directory in QEMU/OVMF without a window, sends keys and takes screenshots; it needs QEMU and OVMF in `qemu/` (see [plan.md §5.4](plan.md)).
- `build/sdl/prime_harness.exe --data build/sdl/stage --method pinyin "woshizhongguoren"` traces each key; `tests/harness/*.txt` are the regression cases run by `ctest`.
- `build/sdl/tools/dicttool/dicttool.exe info|lookup|predict|bench <dict>` inspects a dictionary.
- `cmake --build --preset sdl --target japanese_eval` reruns the Mozc evaluation.

[plan.md](plan.md) describes the design and [progress.md](progress.md) the status and known limitations of each part. [AGENTS.md](AGENTS.md) lists the rules for contributors.

## Credits

PRIME builds on these projects:

| Project | Used for | License |
|---|---|---|
| [Mozc](https://github.com/google/mozc) | Japanese dictionary, connection costs, segmenter and romaji rules | BSD-3-Clause; dictionary data includes IPAdic and the Okinawa Dictionary |
| [Rime](https://rime.im/) data: luna-pinyin, essay, wubi, cangjie, quick | Chinese readings, vocabulary, frequencies and code tables | LGPL-3.0 |
| [rime-cantonese](https://github.com/rime/rime-cantonese) | Cantonese dictionary | CC-BY-4.0 / ODbL-1.0 |
| [OpenCC](https://github.com/BYVoid/OpenCC) | Traditional → Simplified conversion of the pinyin dictionary | Apache-2.0 |
| [LVGL](https://lvgl.io/) | GUI | MIT |
| [MD4C](https://github.com/mity/md4c) | Markdown parser | MIT |
| [FreeType](https://freetype.org/) | Outline font rendering | FTL |
| [SDL](https://libsdl.org/) | Desktop backend | zlib |
| [Zstandard](https://github.com/facebook/zstd) | UEFI asset compression and decompression | BSD-3-Clause |
| [EDK2](https://github.com/tianocore/edk2) | UEFI headers | BSD-2-Clause-Patent |
| [GNU Unifont](https://unifoundry.com/unifont/) | Bitmap font | OFL-1.1 (chosen from GPL-2.0+ with font exception / OFL-1.1) |
| [Noto Sans CJK](https://github.com/notofonts/noto-cjk) | Regional CJK glyphs (optional) | OFL-1.1 |
| [YY-Thunks](https://github.com/Chuyu-Team/YY-Thunks) | Running the Windows DLL on Windows 7 | MIT |

Double pinyin key assignments were checked against the [Xiaohe](https://flypy.cc/) layout and the Rime [Xiaohe 0.18](https://github.com/rime/rime-double-pinyin/blob/master/double_pinyin_flypy.schema.yaml), [Microsoft 0.15](https://github.com/rime/rime-double-pinyin/blob/master/double_pinyin_mspy.schema.yaml), [Ziranma 0.15](https://github.com/rime/rime-double-pinyin/blob/master/double_pinyin.schema.yaml) and [Smart ABC 0.17](https://github.com/rime/rime-double-pinyin/blob/master/double_pinyin_abc.schema.yaml) schemes. The Sogou layout follows [Sogou’s input guide](https://pinyin.sogou.com/help.php?list=3&q=4) and the [Rime Ice key assignments](https://github.com/iDvel/rime-ice/blob/main/double_pinyin_sogou.schema.yaml).

[librime](https://github.com/rime/librime) (dictionary compilation and pinyin syllabification), [libhangul](https://github.com/libhangul/libhangul) and [Weasel](https://github.com/rime/weasel) (TSF structure) served as references; no code was copied.

Portions of this software are copyright © 2026 The FreeType Project (https://freetype.org). All rights reserved.

## License

The code is licensed under the [MPL-2.0](LICENSES/MPL-2.0.txt). The public API headers (`include/`) and the EFI protocol definition (`protocol/prime_protocol.h`) are under the [BSD-2-Clause](LICENSES/BSD-2-Clause.txt) license, so code under any license can call PRIME; see [LICENSE](LICENSE). Every file states its license with an SPDX identifier.

Dictionaries, fonts and other data are separate files under their upstream licenses: the Rime-based dictionaries are LGPL-3.0 (the corresponding source is `tools/dictgen`, `tools/dicttool` and the upstream versions recorded in each dictionary, shown by `dicttool info`), `jyutping.dict` is ODbL-1.0, and the fonts are OFL-1.1. All license texts are deployed in `licenses/`.
