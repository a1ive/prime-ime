/* SPDX-License-Identifier: MPL-2.0 */
/* A real TSF UIElement sink, with and without TF_TMAE_UIELEMENTENABLEDONLY.
 * No system registration, keyboard injection, window or caret required. */
#include "tsf.h"
#include "test_registry.h"

using prime_tsf::Ref;
using List = ITfCandidateListUIElementBehavior;

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

class Host final : public ITfUIElementSink, public ITfContextOwner, public ITfEditSession {
public:
    Ref<ITfUIElementMgr> mgr;
    Ref<List> list;
    ITfContext *ctx = nullptr;
    ITfTextInputProcessorEx *deactivate = nullptr;
    DWORD id = TF_INVALID_UIELEMENTID;
    UINT begins = 0, ends = 0, updates = 0;
    bool valid = true, layout = false;
    BOOL allow = FALSE;
    const wchar_t *expected = nullptr;

    STDMETHODIMP QueryInterface(REFIID iid, void **out) override
    {
        *out = nullptr;
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_ITfUIElementSink))
            *out = static_cast<ITfUIElementSink *>(this);
        else if (IsEqualIID(iid, IID_ITfContextOwner))
            *out = static_cast<ITfContextOwner *>(this);
        else if (IsEqualIID(iid, IID_ITfEditSession))
            *out = static_cast<ITfEditSession *>(this);
        return *out ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP BeginUIElement(DWORD next, BOOL *show) override
    {
        valid &= id == TF_INVALID_UIELEMENTID;
        id = next;
        ++begins;
        updates = 0;
        Ref<ITfUIElement> element;
        valid &= mgr->GetUIElement(id, element.put()) == S_OK && element &&
                 element->QueryInterface(IID_ITfCandidateListUIElementBehavior,
                                         list.put_void()) == S_OK;
        *show = allow;
        return S_OK;
    }
    STDMETHODIMP UpdateUIElement(DWORD current) override
    {
        DWORD flags = 0;
        valid &= current == id && list && list->GetUpdatedFlags(&flags) == S_OK;
        if (!updates)
            valid &= flags == (TF_CLUIE_DOCUMENTMGR | TF_CLUIE_COUNT | TF_CLUIE_STRING |
                               TF_CLUIE_SELECTION | TF_CLUIE_PAGEINDEX | TF_CLUIE_CURRENTPAGE);
        ++updates;
        if (deactivate)
            deactivate->Deactivate();
        return S_OK;
    }
    STDMETHODIMP EndUIElement(DWORD current) override
    {
        valid &= current == id;
        ++ends;
        id = TF_INVALID_UIELEMENTID;
        return S_OK;
    }

    STDMETHODIMP GetACPFromPoint(const POINT *, DWORD, LONG *) override { return E_NOTIMPL; }
    STDMETHODIMP GetTextExt(LONG, LONG, RECT *rc, BOOL *clipped) override
    {
        if (!layout)
            return E_NOTIMPL;
        *rc = { 20, 20, 50, 40 };
        *clipped = FALSE;
        return S_OK;
    }
    STDMETHODIMP GetScreenExt(RECT *) override { return E_NOTIMPL; }
    STDMETHODIMP GetStatus(TF_STATUS *s) override { *s = {}; return S_OK; }
    STDMETHODIMP GetWnd(HWND *w) override { *w = nullptr; return S_OK; }
    STDMETHODIMP GetAttribute(REFGUID, VARIANT *v) override { VariantInit(v); return S_FALSE; }
    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        Ref<ITfRange> text;
        LONG moved;
        WCHAR buf[128];
        ULONG n;
        if (ctx->GetStart(ec, text.put()) != S_OK ||
            FAILED(text->ShiftEnd(ec, 128, &moved, nullptr)) ||
            FAILED(text->GetText(ec, 0, buf, 128, &n)) ||
            n != wcslen(expected) || wmemcmp(buf, expected, n))
            return E_FAIL;
        return S_OK;
    }
    bool Text(TfClientId tid, const wchar_t *s)
    {
        expected = s;
        HRESULT hr = E_FAIL;
        return ctx->RequestEditSession(tid, this, TF_ES_SYNC | TF_ES_READ, &hr) == S_OK &&
               hr == S_OK;
    }
};

static bool Label(List *list, UINT i, const wchar_t *expected)
{
    BSTR s = nullptr;
    bool ok = list->GetString(i, &s) == S_OK && s && *s && (!expected || !wcscmp(s, expected));
    SysFreeString(s);
    return ok;
}

static BOOL CALLBACK FindPopup(HWND w, LPARAM found)
{
    wchar_t name[64];
    if (GetClassNameW(w, name, 64) && !wcscmp(name, L"PrimeTsfCandidateWindow"))
        *(HWND *)found = w;
    return TRUE;
}

static HWND Popup()
{
    HWND w = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), FindPopup, (LPARAM)&w);
    return w;
}

static void DrainMessages()
{
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
}

static int Test(HMODULE dll, DWORD flags)
{
    Host host;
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
    CHECK(SUCCEEDED(tm->ActivateEx(&tid, TF_TMAE_NOACTIVATETIP | flags)));
    Ref<ITfSource> src, owner;
    DWORD cookie, owner_cookie;
    CHECK(SUCCEEDED(tm->QueryInterface(IID_ITfUIElementMgr, host.mgr.put_void())));
    CHECK(SUCCEEDED(tm->QueryInterface(IID_ITfSource, src.put_void())));
    CHECK(SUCCEEDED(src->AdviseSink(IID_ITfUIElementSink, static_cast<ITfUIElementSink *>(&host),
                                    &cookie)));
    CHECK(SUCCEEDED(service->ActivateEx(tm.get(), tid, flags)));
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
    Ref<ITfKeyEventSink> keys;
    CHECK(SUCCEEDED(service->QueryInterface(IID_ITfKeyEventSink, keys.put_void())));
    Ref<ITfDocumentMgr> doc, reported;
    Ref<ITfContext> ctx;
    TfEditCookie ec;
    CHECK(SUCCEEDED(tm->CreateDocumentMgr(doc.put())));
    CHECK(SUCCEEDED(doc->CreateContext(tid, 0, nullptr, ctx.put(), &ec)));
    CHECK(SUCCEEDED(ctx->QueryInterface(IID_ITfSource, owner.put_void())));
    CHECK(SUCCEEDED(owner->AdviseSink(IID_ITfContextOwner, static_cast<ITfContextOwner *>(&host),
                                      &owner_cookie)));
    CHECK(SUCCEEDED(doc->Push(ctx.get())));
    host.ctx = ctx.get();
    BYTE state[256] = {};
    CHECK(SetKeyboardState(state));
    auto send = [&](const char *input) {
        while (*input) {
            UINT vk = (UINT)*input++;
            BOOL eaten = FALSE;
            if (FAILED(keys->OnKeyDown(ctx.get(), vk, MapVirtualKeyW(vk, 0) << 16, &eaten)) ||
                !eaten)
                return false;
            keys->OnKeyUp(ctx.get(), vk, 0, &eaten);
        }
        return true;
    };
    CHECK(send("SHI"));
    CHECK(host.valid && host.begins == 1 && host.updates && !host.ends && host.list);
    List *list = host.list.get();
    Ref<ITfCandidateListUIElement> readable;
    CHECK(list->QueryInterface(IID_ITfCandidateListUIElement, readable.put_void()) == S_OK);
    GUID guid;
    CHECK(readable->GetGUID(&guid) == S_OK && !IsEqualGUID(guid, GUID_NULL));
    CHECK(list->GetDocumentMgr(reported.put()) == S_OK && reported.get() == doc.get());
    BOOL shown = TRUE;
    CHECK(list->IsShown(&shown) == S_OK && !shown && !Popup());
    UINT count, page, pages, selection;
    CHECK(list->GetCount(&count) == S_OK && count > 10);
    CHECK(Label(list, 0, L"是") && Label(list, 2, L"事") && Label(list, count - 1, nullptr));
    BSTR s;
    CHECK(list->GetString(count, &s) == E_INVALIDARG && !s);
    CHECK(list->SetSelection(count) == E_INVALIDARG);
    CHECK(list->GetPageIndex(nullptr, 0, &pages) == S_OK && pages == (count + 4) / 5);
    UINT starts[3] = {};
    CHECK(list->GetPageIndex(starts, 3, &pages) == S_FALSE && starts[1] == 5 && starts[2] == 10);
    CHECK(list->SetPageIndex(starts, 3) == S_OK);
    starts[1] = 2;
    starts[2] = 2;
    CHECK(list->SetPageIndex(starts, 3) == E_INVALIDARG);
    starts[2] = 6;
    CHECK(list->SetPageIndex(starts, 3) == S_OK);
    CHECK(send("\x22")); /* VK_NEXT */
    CHECK(list->GetSelection(&selection) == S_OK && selection == 2);
    CHECK(list->GetCurrentPage(&page) == S_OK && page == 1);
    DWORD changed;
    CHECK(list->GetUpdatedFlags(&changed) == S_OK &&
          changed == (TF_CLUIE_SELECTION | TF_CLUIE_CURRENTPAGE));
    CHECK(send("1") && host.Text(tid, L"事") && host.ends == 1);
    CHECK(FAILED(list->Abort()) && FAILED(list->Show(TRUE)));
    CHECK(send("SHI") && host.list->SetSelection(1) == S_OK);
    CHECK(host.list->Finalize() == S_OK && host.Text(tid, L"事时"));
    host.layout = true;
    CHECK(send("SHI") && !Popup());
    CHECK(host.list->Show(TRUE) == S_OK && host.list->IsShown(&shown) == S_OK && shown);
    CHECK(IsWindowVisible(Popup()));
    CHECK(host.list->Show(FALSE) == S_OK && !IsWindowVisible(Popup()));
    CHECK(host.list->Abort() == S_OK && host.Text(tid, L"事时"));
    host.allow = TRUE;
    CHECK(send("SHI") && IsWindowVisible(Popup()));
    CHECK(host.list->Show(FALSE) == S_OK && host.updates && host.valid && !IsWindowVisible(Popup()));
    CHECK(host.list->Show(TRUE) == S_OK && IsWindowVisible(Popup()));
    Ref<ITfThreadFocusSink> focus;
    CHECK(SUCCEEDED(service->QueryInterface(IID_ITfThreadFocusSink, focus.put_void())));
    CHECK(focus->OnKillThreadFocus() == S_OK && host.ends == host.begins && !IsWindowVisible(Popup()));
    host.allow = FALSE;
    CHECK(focus->OnSetThreadFocus() == S_OK && host.begins == host.ends + 1);
    CHECK(send("\x1b") && host.begins == host.ends);
    /* Excel 2007 briefly clears document focus when the first letter
     * opens a cell for editing. The same context then regains focus. */
    Ref<ITfThreadMgrEventSink> docs;
    CHECK(SUCCEEDED(service->QueryInterface(IID_ITfThreadMgrEventSink, docs.put_void())));
    CHECK(send("P") && host.begins == host.ends + 1);
    CHECK(docs->OnSetFocus(nullptr, doc.get()) == S_OK && host.begins == host.ends);
    CHECK(docs->OnSetFocus(doc.get(), nullptr) == S_OK);
    DrainMessages();
    CHECK(host.begins == host.ends + 1);
    CHECK(send("INYIN") && Label(host.list.get(), 0, L"拼音"));
    CHECK(send("\x1b") && host.Text(tid, L"事时"));
    /* Switching documents or staying unfocused must finish the old preedit. */
    Ref<ITfDocumentMgr> other;
    Ref<ITfContext> other_ctx;
    CHECK(SUCCEEDED(tm->CreateDocumentMgr(other.put())));
    CHECK(SUCCEEDED(other->CreateContext(tid, 0, nullptr, other_ctx.put(), &ec)));
    CHECK(SUCCEEDED(other->Push(other_ctx.get())));
    for (int i = 0; i < 2; ++i) {
        CHECK(send("P") && docs->OnSetFocus(nullptr, doc.get()) == S_OK);
        if (i)
            CHECK(docs->OnSetFocus(other.get(), nullptr) == S_OK);
        DrainMessages();
        CHECK(docs->OnSetFocus(doc.get(), i ? other.get() : nullptr) == S_OK);
        CHECK(host.begins == host.ends && send("SHI") && Label(host.list.get(), 0, L"是"));
        CHECK(send("\x1b") && host.Text(tid, i ? L"事时pp" : L"事时p"));
    }
    other->Pop(TF_POPF_ALL);
    /* A partial selection closes the old list before opening the next one.
     * A retained interface must not be able to select into the new list. */
    CHECK(send("ZHONGGUOREN") && Label(host.list.get(), 1, L"中国"));
    Ref<List> first;
    CHECK(host.list->QueryInterface(IID_ITfCandidateListUIElementBehavior, first.put_void()) == S_OK);
    CHECK(first->SetSelection(1) == S_OK && first->Finalize() == S_OK);
    CHECK(host.begins == host.ends + 1 && Label(host.list.get(), 0, L"人"));
    CHECK(FAILED(first->Finalize()) && FAILED(first->SetSelection(0)));
    CHECK(host.list->Finalize() == S_OK && host.Text(tid, L"事时pp中国人"));
    CHECK(select(L"{F6C738B5-C0A7-4A12-B077-02A83E626A64}"));
    CHECK(send("NIHONGO ") && Label(host.list.get(), 0, L"日本語"));
    CHECK(host.list->SetSelection(1) == S_OK && host.list->Finalize() == S_OK);
    CHECK(host.Text(tid, L"事时pp中国人ニホンゴ"));
    CHECK(send("NIHONGO "));
    host.deactivate = service.get();
    CHECK(send(" ") && host.valid && host.begins == host.ends && !Popup());
    CHECK(FAILED(host.list->Finalize()) && FAILED(host.list->GetDocumentMgr(reported.put())));
    CHECK(SUCCEEDED(service->Deactivate()));
    owner->UnadviseSink(owner_cookie);
    doc->Pop(TF_POPF_ALL);
    src->UnadviseSink(cookie);
    tm->Deactivate();
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    CHECK(argc == 2 && SUCCEEDED(CoInitialize(nullptr)));
    TestRegistry registry;
    CHECK(registry.Init());
    HMODULE dll = LoadLibraryW(argv[1]);
    CHECK(dll);
    int result = Test(dll, TF_TMAE_UIELEMENTENABLEDONLY);
    if (!result)
        result = Test(dll, 0);
    CoUninitialize();
    FreeLibrary(dll);
    return result;
}
