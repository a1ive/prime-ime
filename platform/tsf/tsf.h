/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PrimeTsf.dll: PRIME as a Windows TSF text input processor (plan.md §7.4).
 *
 * One engine per language profile and process (dictionaries are mapped
 * read-only, so all processes share their pages), one context per TSF
 * thread. Every call into the core is made with the core lock held; TSF is
 * never called with it held.
 */
#ifndef PRIME_TSF_H
#define PRIME_TSF_H

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <msctf.h>
#include <ctffunc.h>
#include <stdio.h>
#include <wchar.h>
#include <new>

#include "prime.h"

namespace prime_tsf {

/* ---------------------------------------------------------------- module */

extern HINSTANCE g_module;
void DllAddRef();
void DllRelease();

extern const CLSID kClsid;

enum { DA_INPUT, DA_CONVERTED, DA_FOCUSED, DA_COUNT };
extern const GUID kAttrGuid[DA_COUNT];

struct Profile {
    LANGID lang;
    GUID guid;
    const wchar_t *description;
    const wchar_t *on;   /* indicator when on and the method has none */
    const wchar_t *off;  /* indicator when off */
    const wchar_t *direct; /* method menu entry that turns the IME off */
};
extern const Profile kProfiles[];
extern const int kProfileCount;
int ProfileIndex(REFGUID guid); /* -1 if not ours */

/* Release-on-scope COM pointer. */
template <class T> class Ref {
public:
    Ref() : p_(nullptr) {}
    ~Ref() { reset(); }
    Ref(const Ref &) = delete;
    Ref &operator=(const Ref &) = delete;
    T *get() const { return p_; }
    T *operator->() const { return p_; }
    T **put() { reset(); return &p_; }
    void **put_void() { return reinterpret_cast<void **>(put()); }
    void reset() { if (p_) { p_->Release(); p_ = nullptr; } }
    explicit operator bool() const { return p_ != nullptr; }
private:
    T *p_;
};

/* Growable UTF-16 buffer (no CRT containers). */
struct WBuf {
    wchar_t *data = nullptr;
    size_t len = 0;
    WBuf() = default;
    WBuf(const WBuf &) = delete;
    WBuf &operator=(const WBuf &) = delete;
    ~WBuf();
    bool assign_utf8(const char *s, size_t n);
};

/* ---------------------------------------------------------------- engine */

void CoreLock();
void CoreUnlock();
struct CoreGuard {
    CoreGuard() { CoreLock(); }
    ~CoreGuard() { CoreUnlock(); }
    CoreGuard(const CoreGuard &) = delete;
    CoreGuard &operator=(const CoreGuard &) = delete;
};

struct Engine {
    prime_engine_t *engine;
    prime_keymap_t keymap;
    bool shift_toggle;  /* a tap on Shift toggles the IME */
    bool vertical;      /* candidate list layout */
    bool learning;      /* explicit Windows opt-in, allowed process token */
    wchar_t user_dir[MAX_PATH];
    uint32_t cached_method;
    BY_HANDLE_FILE_INFORMATION cached_file;
};

bool InitUserStore(Engine *engine);
bool UserThreadAllowed();
bool CheckInputScope(ITfContext *pic, TfClientId tid);
bool SyncUser(Engine *engine, uint32_t index, bool closing);
void SaveUsers(Engine *engine, bool closing = false);

/* The engine of a profile, created on first use (core lock held). NULL if
 * it cannot be created; the reason went to the debug log. */
Engine *GetEngineLocked(int profile);
unsigned InstalledProfilesLocked();
void ShutdownEngines();
void Log(const char *fmt, ...);

/* ------------------------------------------------------------ candidates */

enum { MAX_CANDIDATES = 10, MAX_CAND_TEXT = 64, MAX_CAND_COMMENT = 32 };

struct CandidateList {
    uint32_t count;      /* on this page */
    uint32_t page_start; /* absolute index of the first one */
    uint32_t highlight;  /* absolute */
    uint32_t total;
    uint32_t page_size;
    wchar_t text[MAX_CANDIDATES][MAX_CAND_TEXT];
    wchar_t comment[MAX_CANDIDATES][MAX_CAND_COMMENT];
};

class TextService;
class FinishSession;
class CandidateElement;
enum class CandidateCommand { Highlight, Finalize, Abort };

class CandidateWindow final {
public:
    explicit CandidateWindow(TextService *svc) : svc_(svc) {}
    ~CandidateWindow();
    void Show(const CandidateList &list, const RECT &anchor, bool vertical);
    void Hide();
    bool Visible() const { return hwnd_ && IsWindowVisible(hwnd_); }
    HWND EnsureWindow();
    static void UnregisterClass();

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    void UpdateFont();
    void Layout(HDC dc, SIZE *size);
    void Paint(HDC dc);
    int HitTest(POINT pt) const;

    TextService *svc_;
    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr;
    UINT font_dpi_ = 0;
    bool vertical_ = false;
    CandidateList list_ = {};
    RECT item_[MAX_CANDIDATES] = {};
    RECT pager_ = {};
    SIZE size_ = {};
};

/* ---------------------------------------------------- language bar button */

class LangBarButton final : public ITfLangBarItemButton, public ITfSource {
public:
    explicit LangBarButton(TextService *svc);
    void Detach() { svc_ = nullptr; }
    void Update();

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    /* ITfLangBarItem */
    STDMETHODIMP GetInfo(TF_LANGBARITEMINFO *info) override;
    STDMETHODIMP GetStatus(DWORD *status) override;
    STDMETHODIMP Show(BOOL show) override;
    STDMETHODIMP GetTooltipString(BSTR *tip) override;
    /* ITfLangBarItemButton */
    STDMETHODIMP OnClick(TfLBIClick click, POINT pt, const RECT *area) override;
    STDMETHODIMP InitMenu(ITfMenu *menu) override;
    STDMETHODIMP OnMenuSelect(UINT id) override;
    STDMETHODIMP GetIcon(HICON *icon) override;
    STDMETHODIMP GetText(BSTR *text) override;
    /* ITfSource */
    STDMETHODIMP AdviseSink(REFIID riid, IUnknown *punk, DWORD *cookie) override;
    STDMETHODIMP UnadviseSink(DWORD cookie) override;

private:
    ~LangBarButton();
    LONG refs_ = 1;
    TextService *svc_;
    ITfLangBarItemSink *sink_ = nullptr;
};

/* ---------------------------------------------------------- text service */

struct UiState {
    bool ready;         /* a context exists */
    bool enabled;
    bool has_punct;
    bool ascii_punct;
    wchar_t indicator[8];
    wchar_t method[32];
};

class TextService final : public ITfTextInputProcessorEx,
                    public ITfThreadMgrEventSink,
                    public ITfKeyEventSink,
                    public ITfCompositionSink,
                    public ITfDisplayAttributeProvider,
                    public ITfInputProcessorProfileActivationSink,
                    public ITfCompartmentEventSink,
                    public ITfThreadFocusSink {
public:
    TextService();

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* ITfTextInputProcessor(Ex) */
    STDMETHODIMP Activate(ITfThreadMgr *tm, TfClientId tid) override;
    STDMETHODIMP ActivateEx(ITfThreadMgr *tm, TfClientId tid, DWORD flags) override;
    STDMETHODIMP Deactivate() override;

    /* ITfThreadMgrEventSink */
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr *) override { return S_OK; }
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr *) override { return S_OK; }
    STDMETHODIMP OnSetFocus(ITfDocumentMgr *focus, ITfDocumentMgr *prev) override;
    STDMETHODIMP OnPushContext(ITfContext *) override { return S_OK; }
    STDMETHODIMP OnPopContext(ITfContext *pic) override;

    /* ITfKeyEventSink */
    STDMETHODIMP OnSetFocus(BOOL foreground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext *pic, WPARAM wp, LPARAM lp, BOOL *eaten) override;
    STDMETHODIMP OnKeyDown(ITfContext *pic, WPARAM wp, LPARAM lp, BOOL *eaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext *pic, WPARAM wp, LPARAM lp, BOOL *eaten) override;
    STDMETHODIMP OnKeyUp(ITfContext *pic, WPARAM wp, LPARAM lp, BOOL *eaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext *, REFGUID, BOOL *eaten) override;

    /* ITfCompositionSink */
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ec, ITfComposition *comp) override;

    /* ITfDisplayAttributeProvider */
    STDMETHODIMP EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **out) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo **out) override;

    /* ITfInputProcessorProfileActivationSink */
    STDMETHODIMP OnActivated(DWORD type, LANGID lang, REFCLSID clsid, REFGUID catid,
                             REFGUID profile, HKL hkl, DWORD flags) override;

    /* ITfCompartmentEventSink */
    STDMETHODIMP OnChange(REFGUID guid) override;

    /* ITfThreadFocusSink */
    STDMETHODIMP OnSetThreadFocus() override;
    STDMETHODIMP OnKillThreadFocus() override;

    /* Edit session body: bring the document in line with the core. */
    HRESULT Sync(TfEditCookie ec, FinishSession *target);

    /* From the candidate window and the language bar. */
    void SelectCandidate(uint32_t index);
    void ToggleEnabled();
    void ShowMethodMenu(POINT pt);
    void GetUiState(UiState *state);

private:
    ~TextService();
    friend class CandidateElement;
    void PublishCandidates(ITfContext *pic, const CandidateList &list, const RECT *anchor);
    void EndCandidates();
    bool HostPage(prime_candidate_page_t *page);
    HRESULT CandidateAction(CandidateElement *source, UINT index, CandidateCommand command);

    bool ProcessKeyDown(ITfContext *pic, WPARAM wp, LPARAM lp);
    bool ProcessKeyUp(ITfContext *pic, WPARAM wp, LPARAM lp);
    void Apply(uint32_t result);
    bool RequestSync();
    bool BindTarget(ITfContext *pic);
    bool PrepareUser(ITfContext *pic);
    bool RetryFinishes(ITfContext *pic);
    void ReleaseFinishes();
    bool FocusContext(Ref<ITfContext> &out);
    bool KeyboardDisabled(ITfContext *pic);
    void SwitchProfile(int profile);
    void DestroyContext();
    void RememberMethod(uint32_t previous = PRIME_METHOD_NONE);
    bool RestoreMethod();
    void RetryMethodRestore();
    void StateChanged();
    void WriteInputMode();
    void SetEnabled(bool enabled, const DWORD *conversion = nullptr);

    /* Commit (or drop) the composition and detach it at once; an edit
     * session of its own ends it in its document later. */
    bool FinishComposition(bool keep_context);
    HRESULT StartComposition(TfEditCookie ec, ITfContext *pic);
    HRESULT EndComposition(TfEditCookie ec);
    HRESULT SyncDocument(TfEditCookie ec, ITfContext *pic);
    void ReleaseComposition();
    void SetAttribute(TfEditCookie ec, ITfContext *pic, ITfRange *range, int attr);
    bool CompositionRect(TfEditCookie ec, ITfContext *pic, RECT *rc);

    LONG refs_ = 1;
    ITfThreadMgr *thread_mgr_ = nullptr;
    TfClientId client_id_ = TF_CLIENTID_NULL;
    DWORD thread_mgr_cookie_ = TF_INVALID_COOKIE;
    DWORD activation_cookie_ = TF_INVALID_COOKIE;
    DWORD thread_focus_cookie_ = TF_INVALID_COOKIE;
    DWORD openclose_cookie_ = TF_INVALID_COOKIE;
    DWORD conversion_cookie_ = TF_INVALID_COOKIE;
    bool key_sink_ = false;
    TfGuidAtom attr_atom_[DA_COUNT] = {};

    ITfComposition *composition_ = nullptr;
    FinishSession *target_ = nullptr;
    FinishSession *finishes_ = nullptr;
    bool composition_written_ = false;
    bool syncing_ = false;
    bool retrying_ = false;
    bool deactivating_ = false;
    bool deactivate_pending_ = false;

    int profile_ = -1;
    Engine *engine_ = nullptr;
    prime_context_t *ctx_ = nullptr;
    CandidateWindow *cand_ = nullptr;
    CandidateElement *element_ = nullptr;
    bool ui_only_ = false;
    bool thread_blurred_ = false;
    bool method_pending_ = false;
    bool candidates_stale_ = false;
    LangBarButton *langbar_ = nullptr;

    /* Key event bookkeeping (see OnTestKeyDown). */
    bool pending_down_ = false, pending_up_ = false;
    WPARAM pending_down_vk_ = 0, pending_up_vk_ = 0;
    uint8_t eaten_[32] = {}; /* VKs whose key-down was eaten */
    bool shift_armed_ = false;
    bool writing_mode_ = false;
    bool reading_conversion_ = false;
};

HRESULT CreateDisplayAttributeEnum(IEnumTfDisplayAttributeInfo **out);
HRESULT CreateDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo **out);

} // namespace prime_tsf

#endif
