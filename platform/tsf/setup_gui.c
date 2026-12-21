/* SPDX-License-Identifier: MPL-2.0 */
/* Native method picker. The installer owns the file plan and all mutations. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <process.h>
#include <stdio.h>
#include <wchar.h>

#include "setup_gui.h"

#define WM_SETUP_DONE (WM_APP + 1)

static const SetupView *view;
static bool chinese;
static bool updating;
static bool busy;
static bool uninstall;
static bool learning;
static bool setting_only;
static prime_methods_t selected;
static HFONT title_font, bold_font;

#define TR(zh, en) (chinese ? L##zh : L##en)

static void FormatSize(wchar_t out[48], uint64_t bytes)
{
    if (bytes < 1024) {
        swprintf_s(out, 48, L"%llu B", (unsigned long long)bytes);
        return;
    }
    uint64_t unit = bytes < 1048576 ? 1024 : 1048576;
    uint64_t tenths = bytes / unit * 10 + (bytes % unit * 10 + unit / 2) / unit;
    swprintf_s(out, 48, L"%llu.%u %s", (unsigned long long)(tenths / 10),
               (unsigned)(tenths % 10), unit == 1024 ? L"KiB" : L"MiB");
}

static void Update(HWND dlg)
{
    HWND list = GetDlgItem(dlg, IDC_METHODS);
    updating = true;
    selected.count = 0;
    int added = 0, removed = 0;
    bool can_select = false;
    for (int i = 0; i < view->catalog.count; i++) {
        const char *id = view->catalog.id[i];
        bool installed = prime_methods_has(&view->installed, id);
        bool checked = ListView_GetCheckState(list, i) != 0;
        if (checked)
            prime_methods_add(&selected, id, strlen(id));
        else if (view->available[i])
            can_select = true;
        added += checked && !installed;
        removed += !checked && installed;
        const wchar_t *status = L"";
        if (installed && !checked)
            status = TR("将移除", "Remove");
        else if (!view->available[i])
            status = TR("缺少文件", "Missing files");
        else if (installed)
            status = TR("已安装", "Installed");
        else if (checked)
            status = TR("将安装", "Install");
        ListView_SetItemText(list, i, 2, (wchar_t *)status);
    }
    wchar_t text[256], current[48], after[48];
    swprintf_s(text, ARRAYSIZE(text), TR("已选 %d / %d 项", "%d of %d selected"),
               selected.count, view->catalog.count);
    SetDlgItemTextW(dlg, IDC_SUMMARY, text);
    learning = IsDlgButtonChecked(dlg, IDC_LEARNING) == BST_CHECKED;
    setting_only = view->tracked && learning != view->learning && !added && !removed;
    uint64_t bytes = view->current;
    bool ok = setting_only || (selected.count && SetupPreview(&selected, &bytes));
    if (ok && learning != view->learning)
        bytes = (uint64_t)((int64_t)bytes + view->learning_size_delta);
    FormatSize(current, view->current);
    if (ok)
        FormatSize(after, bytes);
    else
        wcscpy_s(after, ARRAYSIZE(after), L"—");
    if (view->existing)
        swprintf_s(text, ARRAYSIZE(text), TR("当前占用 %s      修改后 %s",
                                             "Current size  %s      After changes  %s"), current, after);
    else
        swprintf_s(text, ARRAYSIZE(text), TR("预计安装大小  %s", "Estimated size  %s"), after);
    SetDlgItemTextW(dlg, IDC_DISK_SIZE, text);
    const wchar_t *hint = TR("总大小包含程序和公共文件，共享词典只计算一次。",
                             "Includes program files. Shared dictionaries count once.");
    if (setting_only)
        hint = TR("只更改学习设置。请在应用更改后重启使用 PRIME 的应用。",
                  "Only the learning setting will change. Restart apps using PRIME afterward.");
    else if (!selected.count)
        hint = TR("请至少选择一种输入法。", "Select at least one input method.");
    else if (!ok)
        hint = view->error;
    else if (view->existing && (added || removed)) {
        swprintf_s(text, ARRAYSIZE(text), TR("将添加 %d 项，移除 %d 项。保留个人词典。",
                                             "Adding %d and removing %d. User dictionaries are kept."),
                   added, removed);
        hint = text;
    } else if (view->in_place)
        hint = TR("如需添加其他输入法，请从完整安装包启动。", "Open the full package to add other methods.");
    SetDlgItemTextW(dlg, IDC_STATUS, hint);
    EnableWindow(GetDlgItem(dlg, IDOK), ok);
    EnableWindow(GetDlgItem(dlg, IDC_NONE), selected.count != 0);
    EnableWindow(GetDlgItem(dlg, IDC_ALL), can_select);
    updating = false;
}

static void SelectRows(HWND dlg, int command)
{
    HWND list = GetDlgItem(dlg, IDC_METHODS);
    updating = true;
    for (int i = 0; i < view->catalog.count; i++) {
        bool installed = prime_methods_has(&view->installed, view->catalog.id[i]);
        bool checked = command == IDC_RESTORE && view->existing
                           ? installed
                           : command != IDC_NONE && (view->available[i] || installed);
        ListView_SetCheckState(list, i, checked);
    }
    if (command == IDC_RESTORE)
        CheckDlgButton(dlg, IDC_LEARNING, view->learning ? BST_CHECKED : BST_UNCHECKED);
    Update(dlg);
}

static HFONT LabelFont(HWND dlg, int id, int scale)
{
    LOGFONTW lf;
    if (!GetObjectW((HFONT)SendMessageW(dlg, WM_GETFONT, 0, 0), sizeof(lf), &lf))
        return NULL;
    lf.lfWeight = FW_SEMIBOLD;
    lf.lfHeight = MulDiv(lf.lfHeight, scale, 100);
    HFONT font = CreateFontIndirectW(&lf);
    if (font)
        SendDlgItemMessageW(dlg, id, WM_SETFONT, (WPARAM)font, TRUE);
    return font;
}

static void InitDialog(HWND dlg)
{
    HICON icon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
    SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)icon);
    SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    title_font = LabelFont(dlg, IDC_TITLE, 145);
    bold_font = LabelFont(dlg, IDC_DISK_SIZE, 110);
    SetWindowTextW(dlg, TR("PRIME 安装程序", "PRIME Setup"));
    SetDlgItemTextW(dlg, IDC_TITLE, view->existing ? TR("管理 PRIME 输入法", "Manage PRIME")
                                                 : TR("安装 PRIME 输入法", "Install PRIME"));
    SetDlgItemTextW(dlg, IDC_HINT, view->existing
        ? TR("勾选要保留或添加的输入法，取消勾选将移除该项。",
             "Check methods to keep or add. Uncheck a method to remove it.")
        : TR("选择需要安装的输入法。之后可以重新运行安装程序进行修改。",
             "Choose input methods. Run Setup again to change your selection."));
    wchar_t location[48];
    swprintf_s(location, ARRAYSIZE(location), TR("目录 (%s)", "Folder (%s)"), view->arch);
    SetDlgItemTextW(dlg, IDC_LOCATION, location);
    SetDlgItemTextW(dlg, IDC_TARGET, view->target);
    SetDlgItemTextW(dlg, IDC_ALL, TR("全选(&A)", "Select &all"));
    SetDlgItemTextW(dlg, IDC_NONE, TR("清空(&N)", "&None"));
    SetDlgItemTextW(dlg, IDC_RESTORE, TR("还原(&R)", "&Reset"));
    SetDlgItemTextW(dlg, IDC_LEARNING,
                    TR("启用输入学习和自动调频（所有用户）(&L)",
                       "Enable &learning and automatic candidate ranking for all users"));
    SetDlgItemTextW(dlg, IDC_PRIVACY,
                    TR("输入编码和选词以明文保存在各用户的本机目录。关闭后保留已有记录。",
                       "Input codes and selections are saved unencrypted in each user's local folder. "
                       "Turning this off keeps existing records."));
    SetDlgItemTextW(dlg, IDC_REMOVE, TR("卸载 PRIME…", "Uninstall PRIME…"));
    ShowWindow(GetDlgItem(dlg, IDC_REMOVE), view->existing ? SW_SHOW : SW_HIDE);
    SetDlgItemTextW(dlg, IDOK, view->existing ? TR("应用更改", "Apply changes") : TR("安装", "Install"));
    SetDlgItemTextW(dlg, IDCANCEL, TR("取消", "Cancel"));

    HWND list = GetDlgItem(dlg, IDC_METHODS);
    ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT |
                                          LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    RECT row = { 0, 0, 1, 13 };
    MapDialogRect(dlg, &row);
    HIMAGELIST spacing = ImageList_Create(1, row.bottom, ILC_COLOR32, 1, 1);
    if (spacing)
        ListView_SetImageList(list, spacing, LVSIL_SMALL); /* owned by the list */
    const wchar_t *columns[] = { TR("输入法", "Input method"), TR("方法 ID", "Method ID"),
                                 TR("状态", "Status"), TR("大小", "Size") };
    const int widths[] = { 36, 25, 20, 19 };
    RECT r;
    GetClientRect(list, &r);
    int width = r.right - GetSystemMetrics(SM_CXVSCROLL) - 2;
    updating = true;
    for (int i = 0; i < 4; i++) {
        LVCOLUMNW col = { 0 };
        col.mask = LVCF_FMT | LVCF_TEXT | LVCF_WIDTH;
        col.fmt = i == 3 ? LVCFMT_RIGHT : LVCFMT_LEFT;
        col.pszText = (wchar_t *)columns[i];
        col.cx = width * widths[i] / 100;
        ListView_InsertColumn(list, i, &col);
    }
    for (int i = 0; i < view->catalog.count; i++) {
        wchar_t id[PRIME_SETUP_ID], name[PRIME_SETUP_NAME], size[48];
        swprintf_s(id, ARRAYSIZE(id), L"%S", view->catalog.id[i]);
        LVITEMW item = { 0 };
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = id;
        if (view->names[i][0] &&
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, view->names[i], -1,
                                name, ARRAYSIZE(name)))
            item.pszText = name;
        if (ListView_InsertItem(list, &item) != i) {
            EndDialog(dlg, 1);
            return;
        }
        ListView_SetItemText(list, i, 1, id);
        if (view->available[i])
            FormatSize(size, view->bytes[i]);
        else
            wcscpy_s(size, ARRAYSIZE(size), L"—");
        ListView_SetItemText(list, i, 3, size);
    }
    SelectRows(dlg, IDC_RESTORE);
    ListView_SetItemState(list, 0, LVIS_FOCUSED, LVIS_FOCUSED);
    SetFocus(list);
}

static unsigned __stdcall ApplyWorker(void *param)
{
    int code = SetupApply(&selected, uninstall, learning, setting_only);
    PostMessageW((HWND)param, WM_SETUP_DONE, (WPARAM)code, 0);
    return 0;
}

static void Apply(HWND dlg, bool remove)
{
    if (remove) {
        wchar_t question[1400];
        swprintf_s(question, ARRAYSIZE(question),
                   TR("确定从以下目录卸载 PRIME 和所有输入法？\n\n%s\n\n个人词典将保留。",
                      "Remove PRIME and all its methods from this folder?\n\n%s\n\nUser dictionaries will be kept."),
                   view->target);
        if (MessageBoxW(dlg, question, L"PRIME", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
    }
    uninstall = remove;
    busy = true;
    const int controls[] = { IDC_METHODS, IDC_ALL, IDC_NONE, IDC_RESTORE, IDC_LEARNING,
                             IDC_REMOVE, IDOK, IDCANCEL };
    for (size_t i = 0; i < ARRAYSIZE(controls); i++)
        EnableWindow(GetDlgItem(dlg, controls[i]), FALSE);
    SetDlgItemTextW(dlg, IDC_DISK_SIZE, remove ? TR("正在卸载…", "Uninstalling…")
                                         : TR("正在应用更改…", "Applying changes…"));
    ShowWindow(GetDlgItem(dlg, IDC_STATUS), SW_HIDE);
    ShowWindow(GetDlgItem(dlg, IDC_PROGRESS), SW_SHOW);
    SendDlgItemMessageW(dlg, IDC_PROGRESS, PBM_SETMARQUEE, TRUE, 30);
    uintptr_t worker = _beginthreadex(NULL, 0, ApplyWorker, dlg, 0, NULL);
    if (!worker) {
        EndDialog(dlg, 1);
    } else {
        CloseHandle((HANDLE)worker);
    }
}

static INT_PTR CALLBACK DialogProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG:
        InitDialog(dlg);
        return FALSE;
    case WM_NOTIFY:
        if (!busy && !updating && ((NMHDR *)lp)->idFrom == IDC_METHODS &&
            ((NMHDR *)lp)->code == LVN_ITEMCHANGED) {
            const NMLISTVIEW *lv = (const NMLISTVIEW *)lp;
            if ((lv->uNewState ^ lv->uOldState) & LVIS_STATEIMAGEMASK)
                Update(dlg);
        }
        break;
    case WM_COMMAND:
        if (busy)
            return TRUE;
        switch (LOWORD(wp)) {
        case IDC_LEARNING:
            Update(dlg);
            return TRUE;
        case IDC_NONE:
        case IDC_ALL:
        case IDC_RESTORE:
            SelectRows(dlg, LOWORD(wp));
            return TRUE;
        case IDOK:
        case IDC_REMOVE:
            if (IsWindowEnabled(GetDlgItem(dlg, LOWORD(wp))) &&
                (LOWORD(wp) == IDOK ? (setting_only || selected.count != 0) : view->existing))
                Apply(dlg, LOWORD(wp) == IDC_REMOVE);
            return TRUE;
        case IDCANCEL:
            EndDialog(dlg, 0);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        if (!busy)
            EndDialog(dlg, 0);
        return TRUE;
    case WM_SETUP_DONE: {
        if (!busy)
            return TRUE;
        if (!wp) {
            const wchar_t *message = uninstall
                ? TR("PRIME 已卸载。个人词典已保留。", "PRIME removed. User dictionaries were kept.")
                : setting_only ? TR("学习设置已保存。请重启正在使用 PRIME 的应用。",
                                    "Learning setting saved. Restart apps using PRIME.")
                : TR("安装完成。请重启正在使用输入法的应用，按 Win+空格 切换输入法。",
                     "Setup complete. Restart apps using PRIME and press Win+Space to switch keyboards.");
            wchar_t result[2600];
            swprintf_s(result, ARRAYSIZE(result), L"%s%s%s%s", message,
                       view->restart ? TR("\n重启系统后将删除占用中的旧文件。",
                                          "\nWindows will delete files in use at the next restart.") : L"",
                       view->warning[0] ? L"\n\n" : L"", view->warning);
            MessageBoxW(dlg, result, L"PRIME", MB_OK | (view->warning[0] ? MB_ICONWARNING : MB_ICONINFORMATION));
        }
        EndDialog(dlg, (INT_PTR)wp);
        return TRUE;
    }
    }
    return FALSE;
}

int SetupDialog(const SetupView *setup)
{
    view = setup;
    chinese = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
    INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS };
    if (!InitCommonControlsEx(&controls))
        return 1;
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_SETUP),
                                     NULL, DialogProc, 0);
    if (title_font)
        DeleteObject(title_font);
    if (bold_font)
        DeleteObject(bold_font);
    return result == 0 ? 0 : 1;
}
