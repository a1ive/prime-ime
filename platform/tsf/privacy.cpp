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
    if (!value || FAILED(value->QueryInterface(IID_ITfInputScope, property.put_void())) ||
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
    ScopeSession(ITfContext *pic, bool plain_edit) : pic_(pic), plain_edit_(plain_edit)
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
        if (hr == S_FALSE)
            return S_OK; /* Ordinary legacy controls may not supply a scope. */
        if (hr != S_OK || !prop)
            return S_FALSE;
        TF_SELECTION sel = {};
        ULONG fetched = 0;
        if (pic_->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched) != S_OK ||
            fetched != 1 || !sel.range)
            return S_FALSE;
        VARIANT v;
        VariantInit(&v);
        hr = prop->GetValue(ec, sel.range, &v);
        BOOL empty = FALSE;
        /* Classic Notepad's Edit reports an absent scope as S_OK/VT_EMPTY.
         * Accept this only at a caret in a verified non-password Edit.
         * An empty value over a selection can span conflicting scopes. */
        bool ordinary = (hr == S_FALSE || (hr == S_OK && plain_edit_)) && v.vt == VT_EMPTY &&
                        sel.range->IsEmpty(ec, &empty) == S_OK && empty;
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
    bool plain_edit_;
};

bool CheckInputScope(ITfContext *pic, TfClientId tid)
{
    if (!UserThreadAllowed())
        return false;
    Ref<ITfContextView> view;
    HWND hwnd = nullptr;
    bool plain_edit = false;
    if (SUCCEEDED(pic->GetActiveView(view.put())) && view &&
        SUCCEEDED(view->GetWnd(&hwnd)) && hwnd) {
        wchar_t name[64];
        if (GetClassNameW(hwnd, name, 64)) {
            bool edit = !_wcsicmp(name, L"Edit");
            if (edit || !_wcsnicmp(name, L"RichEdit", 8)) {
                LONG style = GetWindowLongW(hwnd, GWL_STYLE);
                if (style & ES_PASSWORD)
                    return false;
                plain_edit = edit && style != 0;
            }
        }
    }
    ScopeSession *session = new (std::nothrow) ScopeSession(pic, plain_edit);
    if (!session)
        return false;
    HRESULT result = E_FAIL;
    HRESULT hr = pic->RequestEditSession(tid, session, TF_ES_SYNC | TF_ES_READ, &result);
    session->Release();
    return hr == S_OK && result == S_OK;
}

} // namespace prime_tsf
