/* SPDX-License-Identifier: MPL-2.0 */
/* Exercise the staged DLL with real thread compartments. No registration,
 * profile installation, keyboard injection or changes to the default IME. */
#include "tsf.h"
#include "test_registry.h"

using prime_tsf::Ref;

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static bool Set(ITfCompartment *c, TfClientId tid, LONG value)
{
    VARIANT v = {};
    v.vt = VT_I4;
    v.lVal = value;
    return c->SetValue(tid, &v) == S_OK;
}

static bool Is(ITfCompartment *c, LONG value)
{
    VARIANT v = {};
    bool match = c->GetValue(&v) == S_OK && v.vt == VT_I4 && v.lVal == value;
    VariantClear(&v);
    return match;
}

static int Test(HMODULE dll, bool japanese_only)
{
    auto get = (decltype(&DllGetClassObject))GetProcAddress(dll, "DllGetClassObject");
    CLSID cls;
    CHECK(get && SUCCEEDED(CLSIDFromString(L"{D7582517-4891-442E-80CA-28DF84AE9F3B}", &cls)));
    Ref<IClassFactory> factory;
    CHECK(SUCCEEDED(get(cls, IID_IClassFactory, factory.put_void())));
    Ref<ITfTextInputProcessorEx> service;
    CHECK(SUCCEEDED(factory->CreateInstance(nullptr, IID_ITfTextInputProcessorEx,
                                            service.put_void())));
    Ref<ITfThreadMgrEx> tm;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                     IID_ITfThreadMgrEx, tm.put_void())));
    TfClientId tid;
    CHECK(SUCCEEDED(tm->ActivateEx(&tid, TF_TMAE_NOACTIVATETIP)));
    Ref<ITfCompartmentMgr> mgr;
    Ref<ITfCompartment> oc, conv;
    CHECK(SUCCEEDED(tm->QueryInterface(IID_ITfCompartmentMgr, mgr.put_void())));
    CHECK(SUCCEEDED(mgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, oc.put())));
    CHECK(SUCCEEDED(mgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION,
                                         conv.put())));
    CHECK(Set(oc.get(), tid, 0) && Set(conv.get(), tid, 0));
    CHECK(service->ActivateEx(tm.get(), tid, TF_TMAE_SECUREMODE) == E_NOTIMPL);
    CHECK(service->ActivateEx(tm.get(), tid, TF_TMAE_UIELEMENTENABLEDONLY | TF_TMAE_SECUREMODE)
          == E_NOTIMPL);
    CHECK(service->ActivateEx(tm.get(), tid, TF_TMAE_COMLESS) == E_NOTIMPL);
    CHECK(Is(oc.get(), 0) && Is(conv.get(), 0));
    CHECK(SUCCEEDED(service->Activate(tm.get(), tid)));

    constexpr LONG native = TF_CONVERSIONMODE_NATIVE;
    constexpr LONG japanese = native | TF_CONVERSIONMODE_FULLSHAPE | TF_CONVERSIONMODE_ROMAN;
    if (japanese_only) {
        /* No activation notification: the installed profile must be the fallback. */
        CHECK(Is(oc.get(), 1) && Is(conv.get(), japanese));
        CHECK(SUCCEEDED(service->Deactivate()));
        CHECK(SUCCEEDED(tm->Deactivate()));
        return 0;
    }

    /* Select the Chinese profile even if another PRIME profile is installed. */
    Ref<ITfInputProcessorProfileActivationSink> profiles;
    CHECK(SUCCEEDED(service->QueryInterface(IID_ITfInputProcessorProfileActivationSink,
                                            profiles.put_void())));
    auto select = [&](const wchar_t *id) {
        GUID guid;
        return SUCCEEDED(CLSIDFromString(id, &guid)) &&
               SUCCEEDED(profiles->OnActivated(TF_PROFILETYPE_INPUTPROCESSOR, 0, cls,
                                                GUID_NULL, guid, nullptr, TF_IPSINK_FLAG_ACTIVE));
    };
    CHECK(select(L"{D8651622-243F-493A-8AE5-CB39A1EADA9B}"));
    constexpr LONG chinese = native | TF_CONVERSIONMODE_SYMBOL;
    CHECK(Is(oc.get(), 1) && Is(conv.get(), chinese));
    CHECK(Set(conv.get(), tid, native));
    CHECK(Set(oc.get(), tid, 0) && Is(conv.get(), 0));
    CHECK(Set(oc.get(), tid, 1) && Is(conv.get(), native));
    CHECK(Set(conv.get(), tid, 0) && Is(oc.get(), 0));
    CHECK(Set(conv.get(), tid, chinese) && Is(oc.get(), 1));

    CHECK(select(L"{F6C738B5-C0A7-4A12-B077-02A83E626A64}"));
    CHECK(Is(conv.get(), japanese));
    CHECK(Set(conv.get(), tid, 0) && Is(oc.get(), 0));
    CHECK(Set(conv.get(), tid, native | TF_CONVERSIONMODE_KATAKANA) && Is(oc.get(), 1));
    CHECK(Is(conv.get(), native | TF_CONVERSIONMODE_KATAKANA));
    CHECK(Set(oc.get(), tid, 0) && Set(oc.get(), tid, 1) && Is(conv.get(), japanese));

    CHECK(select(L"{CDEADC3B-2A6C-478B-B7B1-0BC968064221}") && Is(conv.get(), native));
    CHECK(select(L"{4D590AAE-ADC9-4448-9145-B84FE22786D8}") && Is(conv.get(), chinese));
    CHECK(Set(conv.get(), tid, native));
    CHECK(select(L"{C9129062-4664-405B-8F12-D1AEB4C17526}") && Is(conv.get(), chinese));
    CHECK(SUCCEEDED(service->Deactivate()));
    CHECK(Set(conv.get(), tid, 0) && Is(oc.get(), 1));
    CHECK(Set(oc.get(), tid, 0) && Set(oc.get(), tid, 1) && Is(conv.get(), 0));
    CHECK(SUCCEEDED(tm->Deactivate()));
    /* The legacy Activate entry point must respect the thread's flags too. */
    CHECK(SUCCEEDED(tm->ActivateEx(&tid, TF_TMAE_NOACTIVATETIP | TF_TMAE_UIELEMENTENABLEDONLY)));
    CHECK(SUCCEEDED(service->Activate(tm.get(), tid)));
    CHECK(SUCCEEDED(service->Deactivate()));
    CHECK(SUCCEEDED(tm->Deactivate()));
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    bool japanese_only = argc == 3 && !wcscmp(argv[2], L"--japanese-only");
    CHECK((argc == 2 || japanese_only) && SUCCEEDED(CoInitialize(nullptr)));
    TestRegistry registry;
    CHECK(registry.Init());
    HMODULE dll = LoadLibraryW(argv[1]);
    CHECK(dll);
    int result = Test(dll, japanese_only);
    CoUninitialize();
    FreeLibrary(dll);
    return result;
}
