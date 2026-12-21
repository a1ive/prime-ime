/* SPDX-License-Identifier: MPL-2.0 */
/* Input scopes belong to the current selection, not to a process, profile,
 * document or even HWND. Ask before the core sees the key. */
#include "tsf.h"
#include <initguid.h> /* GUID_PROP_INPUTSCOPE is not in uuid.lib. */
#include <inputscope.h>

extern "C" {
#include "win32_input_mode.h"
}

namespace prime_tsf {

static_assert(IS_PASSWORD == 31 && IS_PRIVATE == 61 && IS_NUMERIC_PASSWORD == 63 &&
              IS_NUMERIC_PIN == 64 && IS_ALPHANUMERIC_PIN == 65 && IS_ALPHANUMERIC_PIN_SET == 66);

static bool AllowsLearning(IUnknown *value)
{
    Ref<ITfInputScope> property;
    if (!value || value->QueryInterface(IID_ITfInputScope, property.put_void()) != S_OK ||
        !property)
        return false;
    InputScope *scopes = nullptr;
    UINT count = 0;
    bool ok = property->GetInputScopes(&scopes, &count) == S_OK && scopes && count;
    for (UINT i = 0; ok && i < count; i++)
        ok = !prime_win32_private_scope(scopes[i]);
    CoTaskMemFree(scopes);
    return ok;
}

class ScopeSession final : public ITfEditSession {
public:
    ScopeSession(ITfContext *pic, bool has_window) : pic_(pic), has_window_(has_window)
    {
        pic_->AddRef();
    }
    STDMETHODIMP QueryInterface(REFIID iid, void **out) override
    {
        if (!out)
            return E_INVALIDARG;
        *out = nullptr;
        if (!IsEqualIID(iid, IID_IUnknown) && !IsEqualIID(iid, IID_ITfEditSession))
            return E_NOINTERFACE;
        *out = static_cast<ITfEditSession *>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    STDMETHODIMP_(ULONG) Release() override
    {
        LONG n = InterlockedDecrement(&refs_);
        if (!n)
            delete this;
        return (ULONG)n;
    }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        Ref<ITfReadOnlyProperty> prop;
        HRESULT hr = pic_->GetAppProperty(GUID_PROP_INPUTSCOPE, prop.put());
        /* S_FALSE means the owner does not support this property. Errors
         * and malformed responses must never take the missing-scope path. */
        if (hr != S_FALSE && (hr != S_OK || !prop))
            return S_FALSE;
        TF_SELECTION sel = {};
        ULONG fetched = 0;
        if (pic_->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched) != S_OK ||
            fetched != 1 || !sel.range)
            return S_FALSE;
        VARIANT v;
        VariantInit(&v);
        if (hr == S_OK)
            hr = prop->GetValue(ec, sel.range, &v);
        BOOL empty = FALSE;
        /* Both S_FALSE and S_OK/VT_EMPTY occur in ordinary editors. A
         * nonempty range can span conflicting scopes. Without an explicit
         * scope require a checked window and a single insertion point. */
        bool ordinary = has_window_ && (hr == S_OK || hr == S_FALSE) &&
                        v.vt == VT_EMPTY && sel.range->IsEmpty(ec, &empty) == S_OK && empty;
        sel.range->Release();
        if (hr == S_OK && v.vt == VT_UNKNOWN)
            ordinary = AllowsLearning(v.punkVal);
        VariantClear(&v);
        return ordinary ? S_OK : S_FALSE;
    }

private:
    ~ScopeSession() { pic_->Release(); }
    LONG refs_ = 1;
    ITfContext *pic_;
    bool has_window_;
};

/* Only interpret class-specific style bits and messages on native edit
 * controls. Other editors need no class registration to use learning. */
static bool CheckWindow(HWND hwnd)
{
    wchar_t name[256];
    if (!RealGetWindowClassW(hwnd, name, ARRAYSIZE(name)))
        return false;
    if (_wcsicmp(name, L"Edit") && _wcsnicmp(name, L"RichEdit", 8))
        return true;
    SetLastError(ERROR_SUCCESS);
    LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    if ((!style && GetLastError() != ERROR_SUCCESS) || (style & ES_PASSWORD))
        return false;
    /* A mask can also be applied after creation with EM_SETPASSWORDCHAR. */
    DWORD_PTR mask = 0;
    return SendMessageTimeoutW(hwnd, EM_GETPASSWORDCHAR, 0, 0,
                               SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 50, &mask) && !mask;
}

bool CheckInputScope(ITfContext *pic, TfClientId tid)
{
    if (!UserThreadAllowed())
        return false;
    Ref<ITfContextView> view;
    HWND hwnd = nullptr;
    if (pic->GetActiveView(view.put()) != S_OK || !view || view->GetWnd(&hwnd) != S_OK)
        return false;
    if (hwnd && !CheckWindow(hwnd))
        return false;
    /* A view may expose its containing window instead of the editor. */
    HWND focus = GetFocus();
    if (focus && focus != hwnd && (!hwnd || IsChild(hwnd, focus)) && !CheckWindow(focus))
        return false;
    ScopeSession *session = new (std::nothrow) ScopeSession(pic, hwnd != nullptr);
    if (!session)
        return false;
    HRESULT result = E_FAIL;
    HRESULT hr = pic->RequestEditSession(tid, session, TF_ES_SYNC | TF_ES_READ, &result);
    session->Release();
    return hr == S_OK && result == S_OK;
}

} // namespace prime_tsf
