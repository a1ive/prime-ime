/* SPDX-License-Identifier: MPL-2.0 */
/* DLL entry points, class factory and registration (regsvr32). */
#include "tsf.h"
#include "win32_setup.h"

#include <olectl.h>

namespace prime_tsf {

HINSTANCE g_module;
static LONG g_refs;

void DllAddRef() { InterlockedIncrement(&g_refs); }
void DllRelease() { InterlockedDecrement(&g_refs); }

/* {D7582517-4891-442E-80CA-28DF84AE9F3B} */
const CLSID kClsid = { 0xd7582517, 0x4891, 0x442e,
                       { 0x80, 0xca, 0x28, 0xdf, 0x84, 0xae, 0x9f, 0x3b } };

const GUID kAttrGuid[DA_COUNT] = {
    /* input {47B0FB88-6BE1-46DC-9B76-34859D988970} */
    { 0x47b0fb88, 0x6be1, 0x46dc, { 0x9b, 0x76, 0x34, 0x85, 0x9d, 0x98, 0x89, 0x70 } },
    /* converted {10AB0E0D-3602-47B9-BAC9-61775AA8B6D0} */
    { 0x10ab0e0d, 0x3602, 0x47b9, { 0xba, 0xc9, 0x61, 0x77, 0x5a, 0xa8, 0xb6, 0xd0 } },
    /* focused {D80D7D74-3463-403D-97D0-461F74805458} */
    { 0xd80d7d74, 0x3463, 0x403d, { 0x97, 0xd0, 0x46, 0x1f, 0x74, 0x80, 0x54, 0x58 } },
};

const Profile kProfiles[] = {
    { MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED),
      { 0xd8651622, 0x243f, 0x493a, { 0x8a, 0xe5, 0xcb, 0x39, 0xa1, 0xea, 0xda, 0x9b } },
      L"PRIME 输入法", L"中", L"英", L"英文" },
    { MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL),
      { 0x4d590aae, 0xadc9, 0x4448, { 0x91, 0x45, 0xb8, 0x4f, 0xe2, 0x27, 0x86, 0xd8 } },
      L"PRIME 輸入法", L"中", L"英", L"英文" },
    { MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_HONGKONG),
      { 0xc9129062, 0x4664, 0x405b, { 0x8f, 0x12, 0xd1, 0xae, 0xb4, 0xc1, 0x75, 0x26 } },
      L"PRIME 輸入法", L"中", L"英", L"英文" },
    { MAKELANGID(LANG_JAPANESE, SUBLANG_JAPANESE_JAPAN),
      { 0xf6c738b5, 0xc0a7, 0x4a12, { 0xb0, 0x77, 0x02, 0xa8, 0x3e, 0x62, 0x6a, 0x64 } },
      L"PRIME 日本語入力", L"あ", L"A", L"直接入力" },
    { MAKELANGID(LANG_KOREAN, SUBLANG_KOREAN),
      { 0xcdeadc3b, 0x2a6c, 0x478b, { 0xb7, 0xb1, 0x0b, 0xc9, 0x68, 0x06, 0x42, 0x21 } },
      L"PRIME 한국어 입력기", L"가", L"A", L"영문" },
};
const int kProfileCount = sizeof(kProfiles) / sizeof(kProfiles[0]);
static_assert(kProfileCount == PRIME_PROFILE_COUNT, "language profile count");

int ProfileIndex(REFGUID guid)
{
    for (int i = 0; i < kProfileCount; i++)
        if (IsEqualGUID(guid, kProfiles[i].guid))
            return i;
    return -1;
}

/* ---------------------------------------------------------- class factory */

class ClassFactory final : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory *>(this);
            DllAddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { DllAddRef(); return 2; }
    STDMETHODIMP_(ULONG) Release() override { DllRelease(); return 1; }
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_INVALIDARG;
        *ppv = nullptr;
        if (outer)
            return CLASS_E_NOAGGREGATION;
        TextService *ts = new (std::nothrow) TextService();
        if (!ts)
            return E_OUTOFMEMORY;
        HRESULT hr = ts->QueryInterface(riid, ppv);
        ts->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) override
    {
        if (lock)
            DllAddRef();
        else
            DllRelease();
        return S_OK;
    }
};

static ClassFactory g_factory;

/* ----------------------------------------------------------- registration */

static const GUID *const kCategories[] = {
    &GUID_TFCAT_TIP_KEYBOARD,
    &GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER,
    &GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,
    &GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,
    &GUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT,
    &GUID_TFCAT_TIPCAP_UIELEMENTENABLED,
};

static void ClsidKey(wchar_t *buf, size_t n)
{
    wchar_t guid[40];
    StringFromGUID2(kClsid, guid, 40);
    wsprintfW(buf, L"CLSID\\%s", guid);
    (void)n;
}

static bool SetString(HKEY key, const wchar_t *name, const wchar_t *value)
{
    DWORD bytes = (DWORD)((lstrlenW(value) + 1) * sizeof(wchar_t));
    return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, bytes) == ERROR_SUCCESS;
}

static HRESULT RegisterServer(const wchar_t *path)
{
    wchar_t name[64];
    ClsidKey(name, 64);
    HKEY key, inproc;
    if (RegCreateKeyExW(HKEY_CLASSES_ROOT, name, 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS)
        return SELFREG_E_CLASS;
    bool ok = SetString(key, nullptr, L"PRIME");
    if (RegCreateKeyExW(key, L"InprocServer32", 0, nullptr, 0, KEY_WRITE, nullptr, &inproc,
                        nullptr) == ERROR_SUCCESS) {
        ok = SetString(inproc, nullptr, path) && ok;
        ok = SetString(inproc, L"ThreadingModel", L"Apartment") && ok;
        RegCloseKey(inproc);
    } else {
        ok = false;
    }
    RegCloseKey(key);
    return ok ? S_OK : SELFREG_E_CLASS;
}

static void UnregisterServer()
{
    wchar_t name[64];
    ClsidKey(name, 64);
    RegDeleteTreeW(HKEY_CLASSES_ROOT, name);
}

static HRESULT RegisterProfiles(const wchar_t *path, unsigned mask)
{
    Ref<ITfInputProcessorProfileMgr> mgr;
    HRESULT hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ITfInputProcessorProfileMgr, mgr.put_void());
    if (FAILED(hr))
        return hr;
    for (int i = 0; i < kProfileCount; i++) {
        const Profile &p = kProfiles[i];
        if (!(mask & (1u << i))) {
            /* An absent profile is normal on a fresh install and when the
             * native server already removed it before the x86 pass. */
            TF_INPUTPROCESSORPROFILE existing = {};
            if (mgr->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR, p.lang, kClsid, p.guid,
                                nullptr, &existing) == S_OK) {
                hr = mgr->UnregisterProfile(kClsid, p.lang, p.guid, 0);
                if (FAILED(hr))
                    return hr;
            }
            continue;
        }
        hr = mgr->RegisterProfile(kClsid, p.lang, p.guid, p.description,
                                  (ULONG)lstrlenW(p.description), path, (ULONG)lstrlenW(path), 0,
                                  nullptr, 0, TRUE, 0);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

static void UnregisterProfiles()
{
    Ref<ITfInputProcessorProfileMgr> mgr;
    if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITfInputProcessorProfileMgr, mgr.put_void())))
        return;
    for (int i = 0; i < kProfileCount; i++)
        mgr->UnregisterProfile(kClsid, kProfiles[i].lang, kProfiles[i].guid, 0);
}

static HRESULT RegisterCategories(bool add)
{
    Ref<ITfCategoryMgr> mgr;
    HRESULT hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ITfCategoryMgr, mgr.put_void());
    if (FAILED(hr))
        return hr;
    for (const GUID *cat : kCategories) {
        hr = add ? mgr->RegisterCategory(kClsid, *cat, kClsid)
                 : mgr->UnregisterCategory(kClsid, *cat, kClsid);
        if (FAILED(hr) && add)
            return hr;
    }
    return S_OK;
}

} // namespace prime_tsf

using namespace prime_tsf;

extern "C" BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = inst;
        DisableThreadLibraryCalls(inst);
    } else if (reason == DLL_PROCESS_DETACH && !reserved) {
        /* FreeLibrary (not process exit): no object is left (DllCanUnloadNow). */
        ShutdownEngines();
        CandidateWindow::UnregisterClass();
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **ppv)
{
    if (!ppv)
        return E_INVALIDARG;
    *ppv = nullptr;
    if (!IsEqualCLSID(clsid, kClsid))
        return CLASS_E_CLASSNOTAVAILABLE;
    return g_factory.QueryInterface(riid, ppv);
}

STDAPI DllCanUnloadNow()
{
    return g_refs == 0 ? S_OK : S_FALSE;
}

STDAPI DllRegisterServer()
{
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_module, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return SELFREG_E_CLASS;
    unsigned mask;
    {
        CoreGuard guard;
        mask = InstalledProfilesLocked();
    }
    if (!mask)
        return SELFREG_E_CLASS;
    HRESULT hr = RegisterServer(path);
    if (SUCCEEDED(hr))
        hr = RegisterProfiles(path, mask);
    if (SUCCEEDED(hr))
        hr = RegisterCategories(true);
    if (FAILED(hr)) {
        UnregisterProfiles();
        RegisterCategories(false);
        UnregisterServer();
    }
    return hr;
}

STDAPI DllUnregisterServer()
{
    UnregisterProfiles();
    RegisterCategories(false);
    UnregisterServer();
    return S_OK;
}
