/* SPDX-License-Identifier: MPL-2.0 */
/* A small TSF host for learning and method tests. Each process has
 * its own service, document and scope. No registration or input injection. */
#include "tsf.h"
#include "test_registry.h"
#include <initguid.h>
#include <inputscope.h>

using prime_tsf::Ref;

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

/* Test commands outside the InputScope enumeration. */
enum {
    PlainEdit = -100, PasswordEdit = -101, Windowless = -102, CustomEditor = -103,
    MaskedEdit = -104, BrokenWindow = -105, MalformedScope = -106, BrokenScope = -107,
    PrivateEditor = -108, BrokenAttribute = -109
};

class Owner final : public ITfContextOwner, public ITfInputScope, public ITfEditSession {
public:
    ITfContext *context = nullptr;
    InputScope scope = IS_DEFAULT;
    unsigned queries = 0;
    HWND edit = nullptr;
    int fixture = 0;
    bool select_all = false;
    ~Owner() { if (edit) DestroyWindow(edit); }

    STDMETHODIMP QueryInterface(REFIID iid, void **out) override
    {
        *out = nullptr;
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_ITfContextOwner))
            *out = static_cast<ITfContextOwner *>(this);
        else if (IsEqualIID(iid, IID_ITfInputScope))
            *out = static_cast<ITfInputScope *>(this);
        else if (IsEqualIID(iid, IID_ITfEditSession))
            *out = static_cast<ITfEditSession *>(this);
        return *out ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP GetACPFromPoint(const POINT *, DWORD, LONG *) override { return E_NOTIMPL; }
    STDMETHODIMP GetTextExt(LONG, LONG, RECT *, BOOL *) override { return E_NOTIMPL; }
    STDMETHODIMP GetScreenExt(RECT *) override { return E_NOTIMPL; }
    STDMETHODIMP GetStatus(TF_STATUS *s) override { *s = {}; return S_OK; }
    STDMETHODIMP GetWnd(HWND *w) override
    {
        *w = edit;
        return fixture == BrokenWindow ? E_FAIL : S_OK;
    }
    STDMETHODIMP GetAttribute(REFGUID id, VARIANT *v) override
    {
        VariantInit(v);
        if (!IsEqualGUID(id, GUID_PROP_INPUTSCOPE))
            return S_FALSE;
        if (fixture == BrokenAttribute)
            return E_FAIL;
        if (fixture == MalformedScope) {
            v->vt = VT_I4;
            return S_OK;
        }
        if (fixture == PlainEdit || fixture == PasswordEdit || fixture == Windowless ||
            fixture == CustomEditor)
            return S_OK; /* No input scope declared. */
        v->vt = VT_UNKNOWN;
        v->punkVal = static_cast<ITfInputScope *>(this);
        return S_OK;
    }
    STDMETHODIMP GetInputScopes(InputScope **scopes, UINT *n) override
    {
        queries++;
        if (scope == IS_XML)
            return E_FAIL; /* simulate a broken scope provider */
        *scopes = (InputScope *)CoTaskMemAlloc(2 * sizeof(InputScope));
        if (!*scopes)
            return E_OUTOFMEMORY;
        (*scopes)[0] = IS_DEFAULT;
        (*scopes)[1] = scope;
        *n = 2;
        return S_OK;
    }
    STDMETHODIMP GetPhrase(BSTR **, UINT *) override { return E_NOTIMPL; }
    STDMETHODIMP GetRegularExpression(BSTR *) override { return E_NOTIMPL; }
    STDMETHODIMP GetSRGS(BSTR *) override { return E_NOTIMPL; }
    STDMETHODIMP GetXML(BSTR *) override { return E_NOTIMPL; }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        Ref<ITfRange> text;
        CHECK(SUCCEEDED(context->GetStart(ec, text.put())));
        LONG moved;
        CHECK(SUCCEEDED(text->ShiftEnd(ec, 256, &moved, nullptr)));
        if (select_all) {
            TF_SELECTION sel = { text.get(), { TF_AE_END, FALSE } };
            CHECK(moved > 0 && context->SetSelection(ec, 1, &sel) == S_OK);
        }
        WCHAR buf[256];
        ULONG length;
        CHECK(SUCCEEDED(text->GetText(ec, 0, buf, 256, &length)));
        printf("%u", queries);
        for (ULONG i = 0; i < length; i++)
            printf(" %04x", (unsigned)buf[i]);
        puts("");
        fflush(stdout);
        return S_OK;
    }
};

static int Test(HMODULE dll)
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
    CHECK(SUCCEEDED(service->Activate(tm.get(), tid)));
    Ref<ITfInputProcessorProfileActivationSink> profiles;
    CHECK(SUCCEEDED(service->QueryInterface(IID_ITfInputProcessorProfileActivationSink,
                                            profiles.put_void())));
    GUID zh;
    CHECK(SUCCEEDED(CLSIDFromString(L"{D8651622-243F-493A-8AE5-CB39A1EADA9B}", &zh)));
    CHECK(SUCCEEDED(profiles->OnActivated(TF_PROFILETYPE_INPUTPROCESSOR, 0, cls, GUID_NULL,
                                         zh, nullptr, TF_IPSINK_FLAG_ACTIVE)));
    Ref<ITfKeyEventSink> keys;
    CHECK(SUCCEEDED(service->QueryInterface(IID_ITfKeyEventSink, keys.put_void())));
    Ref<ITfThreadFocusSink> focus;
    CHECK(SUCCEEDED(service->QueryInterface(IID_ITfThreadFocusSink, focus.put_void())));
    Owner owner;
    WNDCLASSW editor = {};
    editor.lpfnWndProc = DefWindowProcW;
    editor.hInstance = GetModuleHandleW(nullptr);
    editor.lpszClassName = L"PrimeTestEditor";
    CHECK(RegisterClassW(&editor));
    Ref<ITfDocumentMgr> doc;
    Ref<ITfContext> ctx;
    TfEditCookie ec;
    CHECK(SUCCEEDED(tm->CreateDocumentMgr(doc.put())));
    CHECK(SUCCEEDED(doc->CreateContext(tid, 0, nullptr, ctx.put(), &ec)));
    Ref<ITfSource> src;
    DWORD cookie;
    CHECK(SUCCEEDED(ctx->QueryInterface(IID_ITfSource, src.put_void())));
    CHECK(SUCCEEDED(src->AdviseSink(IID_ITfContextOwner, static_cast<ITfContextOwner *>(&owner),
                                    &cookie)));
    CHECK(SUCCEEDED(doc->Push(ctx.get())));
    owner.context = ctx.get();
    BYTE state[256] = {};
    CHECK(SetKeyboardState(state));
    char line[64];
    while (fgets(line, sizeof(line), stdin)) {
        int scope;
        char input[32];
        CHECK(sscanf(line, "%d %31s", &scope, input) == 2);
        owner.fixture = scope;
        if (owner.edit) {
            DestroyWindow(owner.edit);
            owner.edit = nullptr;
        }
        if (scope <= PlainEdit && scope != Windowless) {
            bool native = scope == PlainEdit || scope == PasswordEdit || scope == MaskedEdit;
            DWORD style = WS_POPUP | (scope == PasswordEdit ? ES_PASSWORD : 0);
            owner.edit = CreateWindowW(native ? L"Edit" : editor.lpszClassName, nullptr, style,
                                       0, 0, 100, 30, nullptr, nullptr, editor.hInstance, nullptr);
            CHECK(owner.edit);
            if (scope == MaskedEdit)
                SendMessageW(owner.edit, EM_SETPASSWORDCHAR, L'*', 0);
        }
        owner.scope = scope == BrokenScope ? IS_XML : scope == PrivateEditor ? IS_PRIVATE :
                      scope <= PlainEdit ? IS_DEFAULT : (InputScope)scope;
        owner.select_all = !strcmp(input, ":select");
        if (owner.select_all) {
            input[0] = 0;
        } else if (!strcmp(input, ":blur") || !strcmp(input, ":focus")) {
            CHECK(SUCCEEDED(input[1] == 'b' ? focus->OnKillThreadFocus() : focus->OnSetThreadFocus()));
            input[0] = 0;
        } else if (!strcmp(input, ":next") || !strcmp(input, ":toggle")) {
            state[VK_CONTROL] = state[VK_LCONTROL] = 0x80;
            if (input[1] == 'n')
                state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
            CHECK(SetKeyboardState(state));
            strcpy_s(input, " ");
        }
        for (const char *p = input; *p; ++p) {
            UINT vk = *p == ';' ? VK_OEM_1 : (UINT)*p;
            BOOL eaten = FALSE;
            CHECK(SUCCEEDED(keys->OnKeyDown(ctx.get(), vk, MapVirtualKeyW(vk, 0) << 16, &eaten)));
            CHECK(eaten);
            keys->OnKeyUp(ctx.get(), vk, 0, &eaten);
        }
        if (state[VK_CONTROL]) {
            memset(state, 0, sizeof(state));
            CHECK(SetKeyboardState(state));
        }
        HRESULT hr = E_FAIL;
        DWORD access = owner.select_all ? TF_ES_READWRITE : TF_ES_READ;
        CHECK(ctx->RequestEditSession(tid, &owner, TF_ES_SYNC | access, &hr) == S_OK);
        CHECK(hr == S_OK);
    }
    CHECK(SUCCEEDED(service->Deactivate()));
    src->UnadviseSink(cookie);
    doc->Pop(TF_POPF_ALL);
    tm->Deactivate();
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    CHECK((argc == 2 || argc == 3) && SUCCEEDED(CoInitialize(nullptr)));
    TestRegistry registry;
    CHECK(registry.Init(argc == 3 ? argv[2] : nullptr));
    HMODULE dll = LoadLibraryW(argv[1]);
    CHECK(dll);
    int result = Test(dll);
    CoUninitialize();
    FreeLibrary(dll);
    return result;
}
