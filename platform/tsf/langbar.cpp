/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Input mode button (GUID_LBI_INPUTMODE): shown in the notification area
 * on Windows 8 and later. Left click toggles the IME, right click lists
 * the input methods of the profile.
 */
#include "tsf.h"

#include <olectl.h>

namespace prime_tsf {

LangBarButton::LangBarButton(TextService *svc) : svc_(svc)
{
    DllAddRef();
}

LangBarButton::~LangBarButton()
{
    if (sink_)
        sink_->Release();
    DllRelease();
}

STDMETHODIMP LangBarButton::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_INVALIDARG;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfLangBarItem) ||
        IsEqualIID(riid, IID_ITfLangBarItemButton))
        *ppv = static_cast<ITfLangBarItemButton *>(this);
    else if (IsEqualIID(riid, IID_ITfSource))
        *ppv = static_cast<ITfSource *>(this);
    if (!*ppv)
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) LangBarButton::AddRef()
{
    return (ULONG)InterlockedIncrement(&refs_);
}

STDMETHODIMP_(ULONG) LangBarButton::Release()
{
    LONG n = InterlockedDecrement(&refs_);
    if (n == 0)
        delete this;
    return (ULONG)n;
}

STDMETHODIMP LangBarButton::GetInfo(TF_LANGBARITEMINFO *info)
{
    if (!info)
        return E_INVALIDARG;
    info->clsidService = kClsid;
    info->guidItem = GUID_LBI_INPUTMODE;
    info->dwStyle = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
    info->ulSort = 0;
    lstrcpynW(info->szDescription, L"PRIME", TF_LBI_DESC_MAXLEN);
    return S_OK;
}

STDMETHODIMP LangBarButton::GetStatus(DWORD *status)
{
    if (!status)
        return E_INVALIDARG;
    *status = 0;
    return S_OK;
}

STDMETHODIMP LangBarButton::Show(BOOL)
{
    return E_NOTIMPL;
}

STDMETHODIMP LangBarButton::GetTooltipString(BSTR *tip)
{
    if (!tip)
        return E_INVALIDARG;
    UiState ui = {};
    if (svc_)
        svc_->GetUiState(&ui);
    wchar_t buf[64];
    if (ui.method[0])
        _snwprintf_s(buf, 64, _TRUNCATE, L"PRIME: %s%s", ui.method,
                     !ui.enabled ? L" (off)" : !ui.has_punct ? L"" :
                     ui.ascii_punct ? L" (ASCII punctuation)" : L" (Chinese punctuation)");
    else
        lstrcpynW(buf, L"PRIME", 64);
    *tip = SysAllocString(buf);
    return *tip ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP LangBarButton::OnClick(TfLBIClick click, POINT pt, const RECT *)
{
    if (!svc_)
        return S_OK;
    if (click == TF_LBI_CLK_LEFT)
        svc_->ToggleEnabled();
    else
        svc_->ShowMethodMenu(pt);
    return S_OK;
}

STDMETHODIMP LangBarButton::InitMenu(ITfMenu *)
{
    return E_NOTIMPL;
}

STDMETHODIMP LangBarButton::OnMenuSelect(UINT)
{
    return E_NOTIMPL;
}

/* The indicator ("五", "英") as white text on a filled square, readable
 * on light and dark task bars. */
STDMETHODIMP LangBarButton::GetIcon(HICON *icon)
{
    if (!icon)
        return E_INVALIDARG;
    *icon = nullptr;
    UiState ui = {};
    if (svc_)
        svc_->GetUiState(&ui);
    int size = GetSystemMetrics(SM_CXSMICON);
    if (size <= 0)
        size = 16;

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!color)
        return E_FAIL;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ oldbmp = SelectObject(dc, color);
    RECT r = { 0, 0, size, size };
    COLORREF bg = ui.enabled ? RGB(0, 103, 192) : RGB(96, 96, 96);
    if (ui.has_punct && ui.ascii_punct)
        bg = RGB(0, 115, 92);
    HBRUSH fill = CreateSolidBrush(bg);
    FillRect(dc, &r, fill);
    DeleteObject(fill);
    LOGFONTW lf = {};
    lf.lfHeight = -size * 7 / 8;
    lf.lfWeight = FW_BOLD;
    lf.lfQuality = ANTIALIASED_QUALITY;
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(lf.lfFaceName, L"Microsoft YaHei UI", LF_FACESIZE);
    HFONT font = CreateFontIndirectW(&lf);
    HGDIOBJ oldfont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    DrawTextW(dc, ui.indicator, -1, &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, oldfont);
    DeleteObject(font);
    SelectObject(dc, oldbmp);
    DeleteDC(dc);
    /* GDI leaves alpha at 0: the square is opaque. */
    GdiFlush();
    uint32_t *px = (uint32_t *)bits;
    for (int i = 0; i < size * size; i++)
        px[i] |= 0xff000000u;

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii = { TRUE, 0, 0, mask, color };
    *icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return *icon ? S_OK : E_FAIL;
}

STDMETHODIMP LangBarButton::GetText(BSTR *text)
{
    if (!text)
        return E_INVALIDARG;
    UiState ui = {};
    if (svc_)
        svc_->GetUiState(&ui);
    wchar_t label[16];
    _snwprintf_s(label, 16, _TRUNCATE, L"%s%s", ui.indicator[0] ? ui.indicator : L"PRIME",
                 !ui.has_punct ? L"" : ui.ascii_punct ? L" [,.]" : L" [，。]");
    *text = SysAllocString(label);
    return *text ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP LangBarButton::AdviseSink(REFIID riid, IUnknown *punk, DWORD *cookie)
{
    if (!IsEqualIID(riid, IID_ITfLangBarItemSink))
        return CONNECT_E_CANNOTCONNECT;
    if (sink_)
        return CONNECT_E_ADVISELIMIT;
    if (!punk || !cookie ||
        FAILED(punk->QueryInterface(IID_ITfLangBarItemSink, (void **)&sink_))) {
        sink_ = nullptr;
        return E_NOINTERFACE;
    }
    *cookie = 1;
    return S_OK;
}

STDMETHODIMP LangBarButton::UnadviseSink(DWORD cookie)
{
    if (cookie != 1 || !sink_)
        return CONNECT_E_NOCONNECTION;
    sink_->Release();
    sink_ = nullptr;
    return S_OK;
}

void LangBarButton::Update()
{
    if (sink_)
        sink_->OnUpdate(TF_LBI_ICON | TF_LBI_TEXT | TF_LBI_TOOLTIP);
}

} // namespace prime_tsf
