/* SPDX-License-Identifier: MPL-2.0 */
/* The text service: activation, TSF sinks, keys and IME state. */
#include "tsf.h"
#include "win32_setup.h"

extern "C" {
#include "win32_input_mode.h"
#include "win32_key_translate.h"
}

namespace prime_tsf {

TextService::TextService()
{
    DllAddRef();
}

TextService::~TextService()
{
    ReleaseFinishes();
    DllRelease();
}

STDMETHODIMP TextService::QueryInterface(REFIID riid, void **ppv)
{
    if (!ppv)
        return E_INVALIDARG;
    *ppv = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx))
        *ppv = static_cast<ITfTextInputProcessorEx *>(this);
    else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink))
        *ppv = static_cast<ITfThreadMgrEventSink *>(this);
    else if (IsEqualIID(riid, IID_ITfKeyEventSink))
        *ppv = static_cast<ITfKeyEventSink *>(this);
    else if (IsEqualIID(riid, IID_ITfCompositionSink))
        *ppv = static_cast<ITfCompositionSink *>(this);
    else if (IsEqualIID(riid, IID_ITfDisplayAttributeProvider))
        *ppv = static_cast<ITfDisplayAttributeProvider *>(this);
    else if (IsEqualIID(riid, IID_ITfInputProcessorProfileActivationSink))
        *ppv = static_cast<ITfInputProcessorProfileActivationSink *>(this);
    else if (IsEqualIID(riid, IID_ITfCompartmentEventSink))
        *ppv = static_cast<ITfCompartmentEventSink *>(this);
    else if (IsEqualIID(riid, IID_ITfThreadFocusSink))
        *ppv = static_cast<ITfThreadFocusSink *>(this);
    if (!*ppv)
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) TextService::AddRef()
{
    return (ULONG)InterlockedIncrement(&refs_);
}

STDMETHODIMP_(ULONG) TextService::Release()
{
    LONG n = InterlockedDecrement(&refs_);
    if (n == 0)
        delete this;
    return (ULONG)n;
}

/* ----------------------------------------------------------- compartments */

static bool GetCompartment(IUnknown *owner, REFGUID guid, Ref<ITfCompartment> &out)
{
    Ref<ITfCompartmentMgr> mgr;
    if (!owner || FAILED(owner->QueryInterface(IID_ITfCompartmentMgr, mgr.put_void())))
        return false;
    return SUCCEEDED(mgr->GetCompartment(guid, out.put())) && out;
}

static_assert(PRIME_MODE_NATIVE == TF_CONVERSIONMODE_NATIVE &&
              PRIME_MODE_KATAKANA == TF_CONVERSIONMODE_KATAKANA &&
              PRIME_MODE_FULLSHAPE == TF_CONVERSIONMODE_FULLSHAPE &&
              PRIME_MODE_ROMAN == TF_CONVERSIONMODE_ROMAN &&
              PRIME_MODE_SYMBOL == TF_CONVERSIONMODE_SYMBOL);

/* S_FALSE/VT_EMPTY is not a request for direct input. */
static bool ReadDword(ITfCompartment *c, DWORD *value)
{
    VARIANT v;
    VariantInit(&v);
    bool valid = c->GetValue(&v) == S_OK && v.vt == VT_I4;
    if (valid)
        *value = (DWORD)v.lVal;
    VariantClear(&v);
    return valid;
}

static void WriteDword(ITfCompartment *c, TfClientId tid, DWORD value)
{
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = (LONG)value;
    HRESULT hr = c->SetValue(tid, &v);
    if (FAILED(hr))
        Log("SetValue(%08lx) failed (%08lx)", value, (DWORD)hr);
}

static bool ReadCompartment(IUnknown *owner, REFGUID guid)
{
    Ref<ITfCompartment> c;
    DWORD value;
    return GetCompartment(owner, guid, c) && ReadDword(c.get(), &value) && value != 0;
}

static void AdviseSink(IUnknown *source, REFIID riid, IUnknown *sink, DWORD *cookie)
{
    Ref<ITfSource> src;
    if (source && SUCCEEDED(source->QueryInterface(IID_ITfSource, src.put_void())))
        if (FAILED(src->AdviseSink(riid, sink, cookie)))
            *cookie = TF_INVALID_COOKIE;
}

static void UnadviseSink(IUnknown *source, DWORD *cookie)
{
    Ref<ITfSource> src;
    if (*cookie != TF_INVALID_COOKIE && source &&
        SUCCEEDED(source->QueryInterface(IID_ITfSource, src.put_void())))
        src->UnadviseSink(*cookie);
    *cookie = TF_INVALID_COOKIE;
}

bool TextService::KeyboardDisabled(ITfContext *pic)
{
    return ReadCompartment(pic, GUID_COMPARTMENT_KEYBOARD_DISABLED) ||
           ReadCompartment(pic, GUID_COMPARTMENT_EMPTYCONTEXT);
}

void TextService::WriteInputMode()
{
    if (!ctx_ || writing_mode_ || deactivating_)
        return;
    prime_state_t st;
    {
        CoreGuard g;
        prime_context_get_state(ctx_, &st);
    }
    bool japanese = PRIMARYLANGID(kProfiles[profile_].lang) == LANG_JAPANESE;
    /* SetValue can synchronously notify both sinks. Publish one snapshot,
     * without holding the core lock or echoing unchanged values. */
    writing_mode_ = true;
    Ref<ITfCompartment> oc, conv;
    DWORD value = 0;
    if (GetCompartment(thread_mgr_, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, oc) &&
        (!ReadDword(oc.get(), &value) || (value != 0) != st.enabled))
        WriteDword(oc.get(), client_id_, st.enabled ? 1 : 0);
    /* TSF rejects SetValue on the compartment delivering OnChange. A host
     * may request additional modes (e.g. Katakana); consume only supported
     * bits and publish our full mode on the next local change. */
    if (!reading_conversion_ &&
        GetCompartment(thread_mgr_, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, conv)) {
        DWORD previous = 0;
        bool valid = ReadDword(conv.get(), &previous);
        DWORD mode = prime_win32_conversion(&st, japanese, previous);
        if (!valid || mode != previous)
            WriteDword(conv.get(), client_id_, mode);
    }
    writing_mode_ = false;
}

/* ------------------------------------------------------------- activation */

STDMETHODIMP TextService::Activate(ITfThreadMgr *tm, TfClientId tid)
{
    return ActivateEx(tm, tid, 0);
}

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr *tm, TfClientId tid, DWORD flags)
{
    if (!tm)
        return E_INVALIDARG;
    /* Activate has no flags. GetActiveFlags also supplies IMMERSIVEMODE
     * on Windows 8+. Never discard restrictions passed by ActivateEx. */
    Ref<ITfThreadMgrEx> ex;
    DWORD active = 0;
    if (SUCCEEDED(tm->QueryInterface(IID_ITfThreadMgrEx, ex.put_void())) &&
        SUCCEEDED(ex->GetActiveFlags(&active)))
        flags |= active;
    /* Decline unsupported modes before logging, opening files or adding UI. */
    if (flags & (TF_TMF_SECUREMODE | TF_TMF_COMLESS))
        return E_NOTIMPL;
    ui_only_ = (flags & TF_TMF_UIELEMENTENABLEDONLY) != 0;
    thread_blurred_ = false;
    Log("ActivateEx flags=%08lx%s%s%s", flags, (flags & TF_TMF_CONSOLE) ? " console" : "",
        (flags & TF_TMF_IMMERSIVEMODE) ? " immersive" : "", ui_only_ ? " UIElement" : "");
    thread_mgr_ = tm;
    thread_mgr_->AddRef();
    client_id_ = tid;

    AdviseSink(tm, IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink *>(this),
               &thread_mgr_cookie_);
    AdviseSink(tm, IID_ITfInputProcessorProfileActivationSink,
               static_cast<ITfInputProcessorProfileActivationSink *>(this), &activation_cookie_);
    AdviseSink(tm, IID_ITfThreadFocusSink, static_cast<ITfThreadFocusSink *>(this),
               &thread_focus_cookie_);
    Ref<ITfCompartment> oc;
    if (GetCompartment(tm, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, oc))
        AdviseSink(oc.get(), IID_ITfCompartmentEventSink,
                   static_cast<ITfCompartmentEventSink *>(this), &openclose_cookie_);
    Ref<ITfCompartment> conv;
    if (GetCompartment(tm, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, conv))
        AdviseSink(conv.get(), IID_ITfCompartmentEventSink,
                   static_cast<ITfCompartmentEventSink *>(this), &conversion_cookie_);

    Ref<ITfKeystrokeMgr> km;
    if (SUCCEEDED(tm->QueryInterface(IID_ITfKeystrokeMgr, km.put_void())))
        key_sink_ = SUCCEEDED(
            km->AdviseKeyEventSink(tid, static_cast<ITfKeyEventSink *>(this), TRUE));

    Ref<ITfCategoryMgr> cat;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ITfCategoryMgr, cat.put_void())))
        for (int i = 0; i < DA_COUNT; i++)
            cat->RegisterGUID(kAttrGuid[i], &attr_atom_[i]);

    cand_ = new (std::nothrow) CandidateWindow(this);
    if (!ui_only_)
        langbar_ = new (std::nothrow) LangBarButton(this);
    Ref<ITfLangBarItemMgr> lbm;
    if (langbar_ && SUCCEEDED(tm->QueryInterface(IID_ITfLangBarItemMgr, lbm.put_void())))
        lbm->AddItem(langbar_);

    /* The profile we were activated for. */
    Ref<ITfInputProcessorProfileMgr> pm;
    TF_INPUTPROCESSORPROFILE prof;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                   CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfileMgr,
                                   pm.put_void())) &&
        SUCCEEDED(pm->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &prof)) &&
        IsEqualCLSID(prof.clsid, kClsid))
        SwitchProfile(ProfileIndex(prof.guidProfile));
    else
        SwitchProfile(-1);
    return S_OK;
}

STDMETHODIMP TextService::Deactivate()
{
    if (!thread_mgr_ || deactivating_)
        return S_OK;
    if (syncing_ || retrying_) {
        deactivate_pending_ = true;
        return S_OK;
    }
    deactivating_ = true;
    deactivate_pending_ = false;
    EndCandidates();
    FinishComposition(false);
    DestroyContext();
    ReleaseFinishes();
    delete cand_;
    cand_ = nullptr;
    if (langbar_) {
        Ref<ITfLangBarItemMgr> lbm;
        if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfLangBarItemMgr, lbm.put_void())))
            lbm->RemoveItem(langbar_);
        langbar_->Detach();
        langbar_->Release();
        langbar_ = nullptr;
    }
    if (key_sink_) {
        Ref<ITfKeystrokeMgr> km;
        if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr, km.put_void())))
            km->UnadviseKeyEventSink(client_id_);
        key_sink_ = false;
    }
    Ref<ITfCompartment> oc;
    if (GetCompartment(thread_mgr_, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, oc))
        UnadviseSink(oc.get(), &openclose_cookie_);
    Ref<ITfCompartment> conv;
    if (GetCompartment(thread_mgr_, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, conv))
        UnadviseSink(conv.get(), &conversion_cookie_);
    UnadviseSink(thread_mgr_, &thread_focus_cookie_);
    UnadviseSink(thread_mgr_, &activation_cookie_);
    UnadviseSink(thread_mgr_, &thread_mgr_cookie_);
    thread_mgr_->Release();
    thread_mgr_ = nullptr;
    client_id_ = TF_CLIENTID_NULL;
    profile_ = -1;
    deactivating_ = false;
    return S_OK;
}

void TextService::DestroyContext()
{
    method_pending_ = false;
    SaveUsers(engine_, true);
    CoreGuard g;
    if (ctx_)
        prime_context_destroy(ctx_);
    ctx_ = nullptr;
    engine_ = nullptr;
}

void TextService::SwitchProfile(int profile)
{
    if (profile == profile_ && ctx_) {
        if (RestoreMethod())
            StateChanged();
        return;
    }
    {
        CoreGuard guard;
        unsigned mask = InstalledProfilesLocked();
        if (!mask)
            return;
        if (profile < 0 || !(mask & (1u << profile))) {
            profile = 0;
            while (!(mask & (1u << profile)))
                profile++;
        }
    }
    if (!FinishComposition(false) || !thread_mgr_)
        return;
    SaveUsers(engine_, true);
    {
        CoreGuard g;
        if (ctx_)
            prime_context_destroy(ctx_);
        ctx_ = nullptr;
        profile_ = profile;
        engine_ = GetEngineLocked(profile);
        if (engine_) {
            ULONGLONG t0 = GetTickCount64();
            if (prime_context_create(engine_->engine, &ctx_) != PRIME_OK)
                ctx_ = nullptr;
            else
                Log("%s: context ready in %u ms", prime_profile_keys[profile],
                    (unsigned)(GetTickCount64() - t0));
        }
    }
    RestoreMethod();
    StateChanged();
}

STDMETHODIMP TextService::OnActivated(DWORD type, LANGID, REFCLSID clsid, REFGUID, REFGUID profile,
                                      HKL, DWORD flags)
{
    if (type == TF_PROFILETYPE_INPUTPROCESSOR && IsEqualCLSID(clsid, kClsid) &&
        (flags & TF_IPSINK_FLAG_ACTIVE))
        SwitchProfile(ProfileIndex(profile));
    return S_OK;
}

/* ----------------------------------------------------------------- state */

/* Profile names and method IDs are ASCII. Store IDs, since the installed
 * subset and the order in prime.ini can change between activations. */
static const char kMethodsKey[] = "Software\\PRIME\\Methods";

void TextService::RememberMethod(uint32_t previous)
{
    if (!ctx_)
        return;
    prime_method_info_t info;
    {
        CoreGuard g;
        prime_state_t st;
        prime_context_get_state(ctx_, &st);
        /* method_next can just turn on a disabled IME. */
        if (st.method == previous ||
            prime_engine_method_info(engine_->engine, st.method, &info) != PRIME_OK)
            return;
    }
    method_pending_ = false;
    if (!UserThreadAllowed())
        return;
    /* Method metadata lives for the lifetime of the process engine. */
    LONG rc = RegSetKeyValueA(HKEY_CURRENT_USER, kMethodsKey, prime_profile_keys[profile_],
                              REG_SZ, info.id, (DWORD)strlen(info.id) + 1);
    if (rc != ERROR_SUCCESS)
        Log("cannot save method preference (%ld)", rc);
}

bool TextService::RestoreMethod()
{
    method_pending_ = false;
    if (!ctx_ || deactivating_)
        return false;
    /* set_method discards preedit. Wait for the original composition and
     * any queued commit before reading the latest choice, once, at idle. */
    prime_state_t st;
    {
        CoreGuard g;
        prime_context_get_state(ctx_, &st);
    }
    if (syncing_ || st.composing || st.commit_pending) {
        method_pending_ = true;
        return false;
    }
    char id[PRIME_SETUP_ID];
    DWORD size = sizeof(id);
    if (!UserThreadAllowed() ||
        RegGetValueA(HKEY_CURRENT_USER, kMethodsKey, prime_profile_keys[profile_], RRF_RT_REG_SZ,
                     nullptr, id, &size) != ERROR_SUCCESS || size < 2 || strlen(id) + 1 != size)
        return false;

    CoreGuard g;
    uint32_t index = prime_win32_preferred_method(engine_->engine, id);
    return index != PRIME_METHOD_NONE && index != st.method &&
           prime_context_set_method(ctx_, index) == PRIME_OK;
}

void TextService::RetryMethodRestore()
{
    if (method_pending_ && !thread_blurred_ && RestoreMethod())
        StateChanged();
}

void TextService::StateChanged()
{
    WriteInputMode();
    if (langbar_)
        langbar_->Update();
}

STDMETHODIMP TextService::OnChange(REFGUID guid)
{
    if (writing_mode_ || deactivating_ || !ctx_)
        return S_OK;
    bool conversion = IsEqualGUID(guid, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION);
    if (!conversion && !IsEqualGUID(guid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE))
        return S_OK;
    Ref<ITfCompartment> c;
    DWORD value;
    if (GetCompartment(thread_mgr_, guid, c) && ReadDword(c.get(), &value)) {
        if (conversion) {
            reading_conversion_ = true;
            SetEnabled((value & TF_CONVERSIONMODE_NATIVE) != 0, &value);
            reading_conversion_ = false;
        } else {
            SetEnabled(value != 0);
        }
    }
    return S_OK;
}

void TextService::SetEnabled(bool enabled, const DWORD *conversion)
{
    if (!ctx_)
        return;
    uint32_t r = 0;
    {
        CoreGuard g;
        prime_state_t st;
        prime_context_get_state(ctx_, &st);
        if (st.enabled != enabled && prime_context_set_enabled(ctx_, enabled, &r) != PRIME_OK)
            return;
        if (conversion) {
            bool ascii = prime_win32_ascii_punct(&st, *conversion);
            if (ascii != st.ascii_punct) {
                uint32_t punct = 0;
                prime_context_set_ascii_punct(ctx_, ascii, &punct);
                r |= punct;
            }
        }
    }
    if (r)
        Apply(r);
}

void TextService::ToggleEnabled()
{
    UiState ui;
    GetUiState(&ui);
    if (ui.ready)
        SetEnabled(!ui.enabled);
}

void TextService::GetUiState(UiState *ui)
{
    memset(ui, 0, sizeof(*ui));
    const Profile &p = kProfiles[profile_ >= 0 ? profile_ : 0];
    prime_method_info_t info = {};
    {
        CoreGuard g;
        if (ctx_) {
            prime_state_t st;
            prime_context_get_state(ctx_, &st);
            ui->ready = true;
            ui->enabled = st.enabled;
            ui->has_punct = st.enabled && st.has_punct;
            ui->ascii_punct = st.ascii_punct;
            if (st.method != PRIME_METHOD_NONE)
                prime_engine_method_info(engine_->engine, st.method, &info);
        }
    }
    WBuf w;
    if (info.name && w.assign_utf8(info.name, strlen(info.name)))
        lstrcpynW(ui->method, w.data, 32);
    if (!ui->ready)
        lstrcpynW(ui->indicator, L"!", 8);
    else if (!ui->enabled)
        lstrcpynW(ui->indicator, p.off, 8);
    else if (info.indicator && w.assign_utf8(info.indicator, strlen(info.indicator)))
        lstrcpynW(ui->indicator, w.data, 8);
    else
        lstrcpynW(ui->indicator, p.on, 8);
}

void TextService::ShowMethodMenu(POINT pt)
{
    if (!ctx_ || !cand_ || ui_only_)
        return;
    HWND owner = cand_->EnsureWindow();
    HMENU menu = CreatePopupMenu();
    if (!menu || !owner)
        return;
    int profile = profile_;
    uint32_t count, current;
    {
        CoreGuard g;
        prime_state_t st;
        prime_context_get_state(ctx_, &st);
        current = st.enabled ? st.method : PRIME_METHOD_NONE;
        count = prime_engine_method_count(engine_->engine);
        for (uint32_t i = 0; i < count && i < 64; i++) {
            prime_method_info_t info;
            WBuf w;
            if (prime_engine_method_info(engine_->engine, i, &info) == PRIME_OK && info.name &&
                w.assign_utf8(info.name, strlen(info.name)))
                AppendMenuW(menu, MF_STRING | (i == current ? MF_CHECKED : 0), 100 + i, w.data);
        }
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (current == PRIME_METHOD_NONE ? MF_CHECKED : 0), 1,
                kProfiles[profile_ >= 0 ? profile_ : 0].direct);
    int cmd = (int)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x,
                                    pt.y, owner, nullptr);
    DestroyMenu(menu);
    if (!ctx_ || profile_ != profile)
        return;
    if (cmd == 1) {
        SetEnabled(false);
    } else if (cmd >= 100 && (uint32_t)(cmd - 100) < count) {
        {
            CoreGuard g;
            if (prime_context_set_method(ctx_, (uint32_t)(cmd - 100)) != PRIME_OK) {
                Log("cannot open method %d", cmd - 100);
                return;
            }
        }
        RememberMethod();
        SetEnabled(true);
        Apply(PRIME_RESULT_UPDATE | PRIME_RESULT_STATE);
    }
}

/* ------------------------------------------------------------------ focus */

bool TextService::FocusContext(Ref<ITfContext> &out)
{
    Ref<ITfDocumentMgr> dm;
    return thread_mgr_ && SUCCEEDED(thread_mgr_->GetFocus(dm.put())) && dm &&
           SUCCEEDED(dm->GetTop(out.put())) && out;
}

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr *, ITfDocumentMgr *)
{
    /* Commit what is shown into the document that loses the focus, as the
     * LVGL front end does when its target changes. */
    FinishComposition(true);
    SaveUsers(engine_);
    EndCandidates();
    return S_OK;
}

STDMETHODIMP TextService::OnSetThreadFocus()
{
    thread_blurred_ = false;
    Ref<ITfContext> pic;
    if (FocusContext(pic))
        RetryFinishes(pic.get());
    if (RestoreMethod())
        StateChanged();
    RequestSync();
    return S_OK;
}

STDMETHODIMP TextService::OnKillThreadFocus()
{
    thread_blurred_ = true;
    SaveUsers(engine_);
    EndCandidates();
    return S_OK;
}

STDMETHODIMP TextService::OnSetFocus(BOOL)
{
    return S_OK;
}

/* ------------------------------------------------------------------- keys */

static bool IsShift(WPARAM vk)
{
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
}

/* The character the key types with Shift, Caps Lock and AltGr only. */
static uint32_t KeyText(UINT vk, UINT scan, const BYTE *ks)
{
    BYTE s[256] = {};
    s[VK_SHIFT] = ks[VK_SHIFT];
    s[VK_LSHIFT] = ks[VK_LSHIFT];
    s[VK_RSHIFT] = ks[VK_RSHIFT];
    s[VK_CAPITAL] = ks[VK_CAPITAL] & 1;
    s[VK_NUMLOCK] = ks[VK_NUMLOCK] & 1;
    if ((ks[VK_RMENU] & 0x80) && (ks[VK_LCONTROL] & 0x80))
        s[VK_CONTROL] = s[VK_LCONTROL] = s[VK_MENU] = s[VK_RMENU] = 0x80;
    WCHAR buf[8];
    /* 4: do not change the keyboard state (dead keys), Windows 10 1607+. */
    int n = ToUnicodeEx(vk, scan, s, buf, 8, 4, GetKeyboardLayout(0));
    if (n == 1)
        return buf[0];
    if (n == 2 && buf[0] >= 0xd800 && buf[0] <= 0xdbff && buf[1] >= 0xdc00 && buf[1] <= 0xdfff)
        return 0x10000 + ((buf[0] - 0xd800) << 10) + (buf[1] - 0xdc00);
    return 0;
}

bool TextService::ProcessKeyDown(ITfContext *pic, WPARAM wp, LPARAM lp)
{
    UINT vk = (UINT)wp & 0xff;
    bool repeat = (lp >> 30) & 1;
    if (IsShift(vk)) {
        /* Not Ctrl+Shift / Alt+Shift (keyboard layout hotkeys). */
        if (!repeat)
            shift_armed_ = !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000) &&
                           !(GetKeyState(VK_LWIN) & 0x8000) && !(GetKeyState(VK_RWIN) & 0x8000);
    } else {
        shift_armed_ = false;
    }
    if (!ctx_ || !pic || prime_win32_is_modifier(vk) || KeyboardDisabled(pic))
        return false;

    BYTE ks[256];
    if (!GetKeyboardState(ks))
        return false;
    UINT scan = (UINT)(lp >> 16) & 0xff;
    bool korean = profile_ >= 0 && PRIMARYLANGID(kProfiles[profile_].lang) == LANG_KOREAN;
    prime_win32_key_t key = { vk, scan, ((lp >> 24) & 1) != 0, repeat, ks, KeyText(vk, scan, ks),
                              korean };
    prime_key_event_t ev;
    if (!prime_win32_translate_key(&key, &ev))
        return false;
    prime_keymap_apply(&engine_->keymap, &ev);

    if (!BindTarget(pic) || !PrepareUser(pic))
        return false;
    uint32_t r = 0;
    prime_state_t st;
    {
        CoreGuard g;
        prime_context_get_state(ctx_, &st);
        /* Off: only the IME keys reach the core (direct input). */
        if (!st.enabled && ev.action != PRIME_ACTION_IME_TOGGLE &&
            ev.action != PRIME_ACTION_METHOD_NEXT)
            return false;
        /* On error the context is unchanged and the key must not reach the
         * application (prime_ime.h). */
        prime_candidate_page_t page;
        if (prime_context_process_key_paged(ctx_, &ev, HostPage(&page) ? &page : nullptr, &r)
            != PRIME_OK)
            return true;
    }
    if (ev.action == PRIME_ACTION_METHOD_NEXT)
        RememberMethod(st.method);
    if (ev.action == PRIME_ACTION_IME_TOGGLE || ev.action == PRIME_ACTION_METHOD_NEXT)
        r |= PRIME_RESULT_STATE;
    Apply(r);
    return (r & PRIME_RESULT_CONSUMED) != 0;
}

bool TextService::ProcessKeyUp(ITfContext *pic, WPARAM wp, LPARAM)
{
    UINT vk = (UINT)wp & 0xff;
    if (IsShift(vk)) {
        bool tap = shift_armed_;
        shift_armed_ = false;
        if (tap && engine_ && engine_->shift_toggle && (!pic || !KeyboardDisabled(pic)))
            ToggleEnabled();
        return false; /* applications see the Shift release */
    }
    shift_armed_ = false;
    bool eaten = (eaten_[vk >> 3] >> (vk & 7)) & 1;
    eaten_[vk >> 3] &= (uint8_t)~(1u << (vk & 7));
    return eaten;
}

/*
 * TSF asks with OnTestKeyDown whether a key will be eaten before it calls
 * OnKeyDown, but the core knows only after handling it. As Weasel does,
 * the key is handled in OnTestKeyDown and the answer kept for the
 * OnKeyDown that follows. Some applications send OnTestKeyDown twice
 * (Word) or OnKeyDown alone; both work.
 */
STDMETHODIMP TextService::OnTestKeyDown(ITfContext *pic, WPARAM wp, LPARAM lp, BOOL *eaten)
{
    pending_up_ = false;
    if (pending_down_ && pending_down_vk_ == wp) {
        *eaten = TRUE;
        return S_OK;
    }
    pending_down_ = false;
    bool e = ProcessKeyDown(pic, wp, lp);
    *eaten = e;
    if (e) {
        pending_down_ = true;
        pending_down_vk_ = wp;
        eaten_[(wp & 0xff) >> 3] |= (uint8_t)(1u << (wp & 7));
    }
    return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext *pic, WPARAM wp, LPARAM lp, BOOL *eaten)
{
    pending_up_ = false;
    if (pending_down_ && pending_down_vk_ == wp) {
        pending_down_ = false;
        *eaten = TRUE;
        return S_OK;
    }
    pending_down_ = false;
    bool e = ProcessKeyDown(pic, wp, lp);
    *eaten = e;
    if (e)
        eaten_[(wp & 0xff) >> 3] |= (uint8_t)(1u << (wp & 7));
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext *pic, WPARAM wp, LPARAM lp, BOOL *eaten)
{
    pending_down_ = false;
    if (pending_up_ && pending_up_vk_ == wp) {
        *eaten = TRUE;
        return S_OK;
    }
    pending_up_ = false;
    bool e = ProcessKeyUp(pic, wp, lp);
    *eaten = e;
    if (e) {
        pending_up_ = true;
        pending_up_vk_ = wp;
    }
    return S_OK;
}

STDMETHODIMP TextService::OnKeyUp(ITfContext *pic, WPARAM wp, LPARAM lp, BOOL *eaten)
{
    pending_down_ = false;
    if (pending_up_ && pending_up_vk_ == wp) {
        pending_up_ = false;
        *eaten = TRUE;
        return S_OK;
    }
    pending_up_ = false;
    *eaten = ProcessKeyUp(pic, wp, lp);
    return S_OK;
}

STDMETHODIMP TextService::OnPreservedKey(ITfContext *, REFGUID, BOOL *eaten)
{
    *eaten = FALSE;
    return S_OK;
}

/* ------------------------------------------------------------- candidates */

void TextService::SelectCandidate(uint32_t index)
{
    if (!ctx_)
        return;
    if (engine_->learning) {
        Ref<ITfContext> pic;
        if (!FocusContext(pic) || !PrepareUser(pic.get()))
            return;
    }
    uint32_t r = 0;
    {
        CoreGuard g;
        if (prime_context_select_candidate(ctx_, index, &r) != PRIME_OK)
            return;
    }
    Apply(r);
}

/* ------------------------------------------------------- display attributes */

STDMETHODIMP TextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **out)
{
    return CreateDisplayAttributeEnum(out);
}

STDMETHODIMP TextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo **out)
{
    return CreateDisplayAttributeInfo(guid, out);
}

} // namespace prime_tsf
