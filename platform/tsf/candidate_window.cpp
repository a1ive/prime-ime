/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Candidate window: a non-activating popup in the application's thread,
 * drawn with GDI. Clicking a candidate selects it.
 */
#include "tsf.h"

#include <wchar.h>

namespace prime_tsf {

static const wchar_t kClassName[] = L"PrimeTsfCandidateWindow";
static ATOM g_class;

void CandidateWindow::UnregisterClass()
{
    if (g_class)
        ::UnregisterClassW(kClassName, g_module);
    g_class = 0;
}

CandidateWindow::~CandidateWindow()
{
    if (hwnd_)
        DestroyWindow(hwnd_);
    if (font_)
        DeleteObject(font_);
}

HWND CandidateWindow::EnsureWindow()
{
    if (hwnd_)
        return hwnd_;
    if (!g_class) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.style = CS_IME | CS_DROPSHADOW | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = g_module;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        g_class = RegisterClassExW(&wc);
        if (!g_class && GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
            g_class = 1;
    }
    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClassName, L"",
                            WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_module, this);
    return hwnd_;
}

void CandidateWindow::Hide()
{
    if (hwnd_ && IsWindowVisible(hwnd_))
        ShowWindow(hwnd_, SW_HIDE);
}

void CandidateWindow::UpdateFont()
{
    UINT dpi = GetDpiForWindow(hwnd_);
    if (!dpi)
        dpi = 96;
    if (font_ && dpi == font_dpi_)
        return;
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi)) {
        ncm.lfMessageFont = {};
        ncm.lfMessageFont.lfHeight = -MulDiv(12, dpi, 72);
        wcscpy_s(ncm.lfMessageFont.lfFaceName, L"Segoe UI");
    }
    LOGFONTW lf = ncm.lfMessageFont;
    lf.lfHeight = lf.lfHeight * 4 / 3;
    lf.lfQuality = CLEARTYPE_QUALITY;
    if (font_)
        DeleteObject(font_);
    font_ = CreateFontIndirectW(&lf);
    font_dpi_ = dpi;
}

static int Scale(int v, UINT dpi)
{
    return MulDiv(v, (int)dpi, 96);
}

static SIZE TextSize(HDC dc, const wchar_t *s)
{
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32W(dc, s, lstrlenW(s), &sz);
    return sz;
}

static void ItemLabel(wchar_t *buf, size_t n, uint32_t i)
{
    _snwprintf_s(buf, n, _TRUNCATE, L"%u.", (unsigned)(i + 1));
}

/* Item rectangles and the window size. */
void CandidateWindow::Layout(HDC dc, SIZE *size)
{
    UINT dpi = font_dpi_ ? font_dpi_ : 96;
    int pad = Scale(4, dpi), ipad = Scale(6, dpi), gap = Scale(4, dpi), sep = Scale(4, dpi);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    int h = tm.tmHeight + 2 * Scale(3, dpi);
    int x = pad, y = pad, maxw = 0;
    for (uint32_t i = 0; i < list_.count; i++) {
        wchar_t label[8];
        ItemLabel(label, 8, i);
        int w = TextSize(dc, label).cx + sep + TextSize(dc, list_.text[i]).cx;
        if (list_.comment[i][0])
            w += sep + TextSize(dc, list_.comment[i]).cx;
        w += 2 * ipad;
        if (vertical_) {
            item_[i] = { pad, y, pad + w, y + h };
            y += h;
            maxw = w > maxw ? w : maxw;
        } else {
            item_[i] = { x, pad, x + w, pad + h };
            x += w + gap;
        }
    }
    pager_ = {};
    bool paged = list_.page_size && list_.total > list_.page_size;
    if (vertical_) {
        for (uint32_t i = 0; i < list_.count; i++)
            item_[i].right = pad + maxw;
        if (paged) {
            pager_ = { pad, y, pad + maxw, y + h };
            y += h;
        }
        size->cx = pad + maxw + pad;
        size->cy = y + pad;
    } else {
        if (paged) {
            wchar_t p[32];
            _snwprintf_s(p, 32, _TRUNCATE, L"%u/%u",
                         (unsigned)(list_.page_start / list_.page_size + 1),
                         (unsigned)((list_.total + list_.page_size - 1) / list_.page_size));
            int w = TextSize(dc, p).cx + 2 * ipad;
            pager_ = { x, pad, x + w, pad + h };
            x += w + gap;
        }
        size->cx = x - gap + pad;
        size->cy = pad + h + pad;
    }
}

void CandidateWindow::Paint(HDC dc)
{
    UINT dpi = font_dpi_ ? font_dpi_ : 96;
    int ipad = Scale(6, dpi), sep = Scale(4, dpi);
    RECT all = { 0, 0, size_.cx, size_.cy };
    HBRUSH bg = GetSysColorBrush(COLOR_WINDOW);
    FillRect(dc, &all, bg);
    HBRUSH frame = CreateSolidBrush(GetSysColor(COLOR_GRAYTEXT));
    FrameRect(dc, &all, frame);
    DeleteObject(frame);
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ old = SelectObject(dc, font_);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);

    for (uint32_t i = 0; i < list_.count; i++) {
        RECT r = item_[i];
        bool hl = list_.page_start + i == list_.highlight;
        if (hl)
            FillRect(dc, &r, GetSysColorBrush(COLOR_HIGHLIGHT));
        COLORREF fg = GetSysColor(hl ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
        COLORREF dim = hl ? fg : GetSysColor(COLOR_GRAYTEXT);
        int x = r.left + ipad, y = r.top + (r.bottom - r.top - tm.tmHeight) / 2;
        wchar_t label[8];
        ItemLabel(label, 8, i);
        SetTextColor(dc, dim);
        TextOutW(dc, x, y, label, lstrlenW(label));
        x += TextSize(dc, label).cx + sep;
        SetTextColor(dc, fg);
        TextOutW(dc, x, y, list_.text[i], lstrlenW(list_.text[i]));
        x += TextSize(dc, list_.text[i]).cx + sep;
        if (list_.comment[i][0]) {
            SetTextColor(dc, dim);
            TextOutW(dc, x, y, list_.comment[i], lstrlenW(list_.comment[i]));
        }
    }
    if (pager_.right > pager_.left) {
        wchar_t p[32];
        _snwprintf_s(p, 32, _TRUNCATE, L"%u/%u",
                     (unsigned)(list_.page_start / list_.page_size + 1),
                     (unsigned)((list_.total + list_.page_size - 1) / list_.page_size));
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        RECT r = pager_;
        DrawTextW(dc, p, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    }
    SelectObject(dc, old);
}

void CandidateWindow::Show(const CandidateList &list, const RECT &anchor, bool vertical)
{
    if (!EnsureWindow())
        return;
    list_ = list;
    vertical_ = vertical;
    if (list_.count > MAX_CANDIDATES)
        list_.count = MAX_CANDIDATES;
    UpdateFont();

    HDC dc = GetDC(hwnd_);
    HGDIOBJ old = SelectObject(dc, font_);
    Layout(dc, &size_);
    SelectObject(dc, old);
    ReleaseDC(hwnd_, dc);

    /* Below the composition, or above it when there is no room. */
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT &wa = mi.rcWork;
    int gap = Scale(2, font_dpi_);
    int x = anchor.left, y = anchor.bottom + gap;
    if (y + size_.cy > wa.bottom)
        y = anchor.top - size_.cy - gap;
    if (x + size_.cx > wa.right)
        x = wa.right - size_.cx;
    if (x < wa.left)
        x = wa.left;
    if (y < wa.top)
        y = wa.top;
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, size_.cx, size_.cy,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

int CandidateWindow::HitTest(POINT pt) const
{
    for (uint32_t i = 0; i < list_.count; i++)
        if (PtInRect(&item_[i], pt))
            return (int)i;
    return -1;
}

LRESULT CALLBACK CandidateWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    CandidateWindow *self = (CandidateWindow *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        break;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (self && self->font_) {
            /* Double buffered. */
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, self->size_.cx, self->size_.cy);
            HGDIOBJ old = SelectObject(mem, bmp);
            self->Paint(mem);
            BitBlt(dc, 0, 0, self->size_.cx, self->size_.cy, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DPICHANGED:
        return 0;
    case WM_LBUTTONUP:
        if (self) {
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            int i = self->HitTest(pt);
            if (i >= 0)
                self->svc_->SelectCandidate(self->list_.page_start + (uint32_t)i);
        }
        return 0;
    case WM_NCDESTROY:
        if (self)
            self->hwnd_ = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace prime_tsf
