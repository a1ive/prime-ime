/* SPDX-License-Identifier: MPL-2.0 */
/* Display attributes of the three segment states (prime_segment_status_t). */
#include "tsf.h"

namespace prime_tsf {

static const wchar_t *const kAttrName[DA_COUNT] = { L"PRIME input", L"PRIME converted",
                                                      L"PRIME focused segment" };

static TF_DISPLAYATTRIBUTE AttrInfo(int i)
{
    TF_DISPLAYATTRIBUTE a = {};
    a.crText.type = TF_CT_NONE;
    a.crBk.type = TF_CT_NONE;
    a.crLine.type = TF_CT_NONE;
    a.lsStyle = i == DA_INPUT ? TF_LS_DOT : TF_LS_SOLID;
    a.fBoldLine = i == DA_FOCUSED;
    a.bAttr = i == DA_INPUT ? TF_ATTR_INPUT
              : i == DA_FOCUSED ? TF_ATTR_TARGET_CONVERTED
                                  : TF_ATTR_CONVERTED;
    return a;
}

class DisplayAttributeInfo final : public ITfDisplayAttributeInfo {
public:
    explicit DisplayAttributeInfo(int i) : i_(i) { DllAddRef(); }
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDisplayAttributeInfo)) {
            *ppv = static_cast<ITfDisplayAttributeInfo *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    STDMETHODIMP_(ULONG) Release() override
    {
        LONG n = InterlockedDecrement(&refs_);
        if (n == 0)
            delete this;
        return (ULONG)n;
    }
    STDMETHODIMP GetGUID(GUID *guid) override
    {
        if (!guid)
            return E_INVALIDARG;
        *guid = kAttrGuid[i_];
        return S_OK;
    }
    STDMETHODIMP GetDescription(BSTR *desc) override
    {
        if (!desc)
            return E_INVALIDARG;
        *desc = SysAllocString(kAttrName[i_]);
        return *desc ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP GetAttributeInfo(TF_DISPLAYATTRIBUTE *attr) override
    {
        if (!attr)
            return E_INVALIDARG;
        *attr = AttrInfo(i_);
        return S_OK;
    }
    STDMETHODIMP SetAttributeInfo(const TF_DISPLAYATTRIBUTE *) override { return E_NOTIMPL; }
    STDMETHODIMP Reset() override { return S_OK; }

private:
    ~DisplayAttributeInfo() { DllRelease(); }
    LONG refs_ = 1;
    int i_;
};

class EnumDisplayAttributeInfo final : public IEnumTfDisplayAttributeInfo {
public:
    explicit EnumDisplayAttributeInfo(int pos) : pos_(pos) { DllAddRef(); }
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumTfDisplayAttributeInfo)) {
            *ppv = static_cast<IEnumTfDisplayAttributeInfo *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    STDMETHODIMP_(ULONG) Release() override
    {
        LONG n = InterlockedDecrement(&refs_);
        if (n == 0)
            delete this;
        return (ULONG)n;
    }
    STDMETHODIMP Clone(IEnumTfDisplayAttributeInfo **out) override
    {
        if (!out)
            return E_INVALIDARG;
        *out = new (std::nothrow) EnumDisplayAttributeInfo(pos_);
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP Next(ULONG count, ITfDisplayAttributeInfo **out, ULONG *fetched) override
    {
        if (!out)
            return E_INVALIDARG;
        ULONG n = 0;
        while (n < count && pos_ < DA_COUNT) {
            out[n] = new (std::nothrow) DisplayAttributeInfo(pos_);
            if (!out[n])
                break;
            n++;
            pos_++;
        }
        if (fetched)
            *fetched = n;
        return n == count ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override
    {
        pos_ = 0;
        return S_OK;
    }
    STDMETHODIMP Skip(ULONG count) override
    {
        pos_ = pos_ + (int)count > DA_COUNT ? DA_COUNT : pos_ + (int)count;
        return pos_ < DA_COUNT ? S_OK : S_FALSE;
    }

private:
    ~EnumDisplayAttributeInfo() { DllRelease(); }
    LONG refs_ = 1;
    int pos_;
};

HRESULT CreateDisplayAttributeEnum(IEnumTfDisplayAttributeInfo **out)
{
    if (!out)
        return E_INVALIDARG;
    *out = new (std::nothrow) EnumDisplayAttributeInfo(0);
    return *out ? S_OK : E_OUTOFMEMORY;
}

HRESULT CreateDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo **out)
{
    if (!out)
        return E_INVALIDARG;
    *out = nullptr;
    for (int i = 0; i < DA_COUNT; i++) {
        if (IsEqualGUID(guid, kAttrGuid[i])) {
            *out = new (std::nothrow) DisplayAttributeInfo(i);
            return *out ? S_OK : E_OUTOFMEMORY;
        }
    }
    return E_INVALIDARG;
}

} // namespace prime_tsf
