/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Edit sessions: the document is brought in line with the core state
 * (commit text, preedit, display attributes, caret, candidate window).
 * Deferred sessions may read the current core only for their own target.
 * Commit text stays in the core until the application accepts the write.
 */
#include "tsf.h"

extern "C" {
#include "win32_utf16.h"
}

namespace prime_tsf {

static void SetCaret(TfEditCookie ec, ITfContext *pic, ITfRange *range, bool interim = false);

static HRESULT WriteText(TfEditCookie ec, ITfContext *pic, ITfComposition *comp,
                         const wchar_t *text, size_t len)
{
    Ref<ITfRange> range;
    HRESULT hr;
    if (comp) {
        hr = comp->GetRange(range.put());
        if (FAILED(hr))
            return hr;
        hr = range->SetText(ec, 0, text, (LONG)len);
        if (FAILED(hr))
            return hr;
        Ref<ITfProperty> prop;
        if (SUCCEEDED(pic->GetProperty(GUID_PROP_ATTRIBUTE, prop.put())))
            prop->Clear(ec, range.get());
    } else {
        Ref<ITfInsertAtSelection> ias;
        hr = pic->QueryInterface(IID_ITfInsertAtSelection, ias.put_void());
        if (FAILED(hr))
            return hr;
        hr = ias->InsertTextAtSelection(ec, 0, text, (LONG)len, range.put());
        if (FAILED(hr))
            return hr;
    }
    if (range && SUCCEEDED(range->Collapse(ec, TF_ANCHOR_END)))
        SetCaret(ec, pic, range.get());
    return S_OK;
}

/* Allocated before the first key. On focus or profile changes it takes
 * ownership of the old core and can finish even after the service detaches. */
class FinishSession {
public:
    FinishSession(ITfContext *context, Engine *owner) : pic(context), engine(owner)
    {
        pic->AddRef();
        DllAddRef();
    }
    void AddRef() { InterlockedIncrement(&refs_); }
    void Release()
    {
        if (!InterlockedDecrement(&refs_))
            delete this;
    }
    ITfContext *const pic;
    Engine *const engine;
    ITfComposition *comp = nullptr;
    prime_context_t *core = nullptr;
    FinishSession *next = nullptr;
    bool closing = false;
    bool done = false;
    bool focus_pending = false;

    bool queued = false;
    void ReleaseComposition()
    {
        ITfComposition *old = comp;
        comp = nullptr;
        closing = false;
        if (old)
            old->Release();
    }

    void Request(TfClientId id);
    HRESULT Finish(TfEditCookie ec)
    {
        HRESULT hr = Write(ec);
        done = SUCCEEDED(hr);
        return hr;
    }

private:
    HRESULT Write(TfEditCookie ec)
    {
        if (closing) {
            HRESULT hr = Close(ec);
            if (FAILED(hr))
                return hr;
        }
        WBuf text;
        size_t n;
        {
            CoreGuard g;
            if (prime_context_commit(core, nullptr) != PRIME_OK)
                return E_OUTOFMEMORY;
            const char *p = prime_context_peek_commit(core, &n);
            if (n && !text.assign_utf8(p, n))
                return E_OUTOFMEMORY;
        }
        if (comp || n) {
            HRESULT hr = WriteText(ec, pic, comp, n ? text.data : L"", text.len);
            if (FAILED(hr))
                return hr;
        }
        {
            CoreGuard g;
            prime_context_consume_commit(core, n);
        }
        SaveUsers(engine);
        return comp ? Close(ec) : S_OK;
    }

    HRESULT Close(TfEditCookie ec)
    {
        closing = true;
        Ref<ITfComposition> current;
        comp->AddRef();
        *current.put() = comp;
        HRESULT hr = current->EndComposition(ec);
        if (SUCCEEDED(hr))
            ReleaseComposition();
        return hr;
    }

    ~FinishSession()
    {
        ReleaseComposition();
        pic->Release();
        if (core) {
            CoreGuard g;
            prime_context_destroy(core);
        }
        DllRelease();
    }
    LONG refs_ = 1;
};

class EditSession final : public ITfEditSession {
public:
    EditSession(TextService *svc, FinishSession *target) : svc_(svc), target_(target)
    {
        if (svc_)
            svc_->AddRef();
        target_->AddRef();
    }
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppv = static_cast<ITfEditSession *>(this);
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
    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        return svc_ ? svc_->Sync(ec, target_) : target_->Finish(ec);
    }

private:
    ~EditSession()
    {
        if (!svc_)
            target_->queued = false; /* TSF can cancel without calling DoEditSession. */
        target_->Release();
        if (svc_)
            svc_->Release();
    }
    LONG refs_ = 1;
    TextService *svc_;
    FinishSession *target_;
};

void FinishSession::Request(TfClientId id)
{
    if (queued || done || id == TF_CLIENTID_NULL)
        return;
    EditSession *es = new (std::nothrow) EditSession(nullptr, this);
    if (!es)
        return;
    queued = true;
    HRESULT result;
    pic->RequestEditSession(id, es, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &result);
    es->Release();
}

bool TextService::RetryFinishes(ITfContext *pic)
{
    if (retrying_)
        return false;
    retrying_ = true;
    bool ready = true;
    for (FinishSession **link = &finishes_; *link;) {
        FinishSession *f = *link;
        if (!f->done && f->pic == pic)
            f->Request(client_id_);
        if (f->done) {
            *link = f->next;
            f->Release();
        } else {
            ready &= f->pic != pic;
            link = &f->next;
        }
    }
    retrying_ = false;
    if (deactivate_pending_)
        Deactivate();
    return ready;
}

void TextService::ReleaseFinishes()
{
    FinishSession *target = target_;
    target_ = nullptr;
    if (target)
        target->Release();
    ReleaseComposition();
    while (finishes_) {
        FinishSession *f = finishes_;
        finishes_ = f->next;
        f->Release();
    }
}

bool TextService::FinishComposition(bool keep_context)
{
    if (!target_)
        return true;
    if (syncing_ || retrying_)
        return false;
    FinishSession *f = target_;
    {
        CoreGuard g;
        prime_state_t state;
        prime_context_get_state(ctx_, &state);
        if (composition_ || state.composing || state.commit_pending) {
            prime_context_t *replacement = nullptr;
            if (keep_context) {
                if (prime_context_create(engine_->engine, &replacement) != PRIME_OK)
                    return false;
                if (state.method != PRIME_METHOD_NONE)
                    prime_context_set_method(replacement, state.method);
                prime_context_set_enabled(replacement, state.enabled, nullptr);
                prime_context_set_ascii_punct(replacement, state.ascii_punct, nullptr);
            }
            f->core = ctx_;
            ctx_ = replacement;
        }
    }
    target_ = nullptr;
    if (f->core) {
        f->comp = composition_;
        f->closing = composition_written_;
        composition_ = nullptr;
        composition_written_ = false;
        f->next = finishes_;
        finishes_ = f;
        RetryFinishes(f->pic);
    } else {
        f->Release();
    }
    EndCandidates();
    if (keep_context)
        RetryMethodRestore();
    return true;
}

bool TextService::BindTarget(ITfContext *pic)
{
    if (syncing_ || retrying_ || deactivating_)
        return false;
    if (target_ && target_->pic != pic && !FinishComposition(true))
        return false;
    if (!RetryFinishes(pic) || !ctx_ || client_id_ == TF_CLIENTID_NULL)
        return false;
    if (!target_)
        target_ = new (std::nothrow) FinishSession(pic, engine_);
    return target_ != nullptr;
}

bool TextService::PrepareUser(ITfContext *pic)
{
    if (!engine_ || !engine_->learning)
        return ctx_ != nullptr;
    if (!target_ || target_->pic != pic || syncing_ || retrying_)
        return false;
    /* A synchronous edit request may re-enter us or deactivate the TIP. */
    FinishSession *target = target_;
    target->AddRef();
    bool allowed = CheckInputScope(pic, client_id_);
    bool current = target_ == target && ctx_ && !deactivating_;
    target->Release();
    if (!current)
        return false;
    prime_state_t st;
    {
        CoreGuard g;
        prime_context_set_private(ctx_, !allowed);
        prime_context_get_state(ctx_, &st);
    }
    if (allowed && st.enabled && !st.composing && st.method != PRIME_METHOD_NONE &&
        !SyncUser(engine_, st.method, false)) {
        /* Leave a damaged or unreadable file untouched. Avoid stale personal
         * suggestions until a later composition can refresh successfully. */
        CoreGuard g;
        prime_context_set_private(ctx_, true);
    }
    return true;
}

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr *focus, ITfDocumentMgr *)
{
    if (focus && target_) {
        Ref<ITfContext> top;
        if (SUCCEEDED(focus->GetTop(top.put())) && target_ && target_->pic == top.get()) {
            /* The queued edit will refresh the list at the new caret. */
            target_->focus_pending = false;
            return S_OK;
        }
    }
    /* Excel 2007 reports document -> NULL -> same document when a key
     * opens the cell editor. Hide the list immediately, but give the
     * original context until the next asynchronous edit to regain focus. */
    if (!focus && target_ && composition_ && !composition_written_) {
        if (!target_->focus_pending) {
            target_->focus_pending = true;
            if (!RequestSync())
                FinishComposition(true);
        }
    } else {
        FinishComposition(true);
    }
    SaveUsers(engine_);
    EndCandidates();
    return S_OK;
}

STDMETHODIMP TextService::OnPopContext(ITfContext *pic)
{
    if (target_ && target_->pic == pic) {
        FinishComposition(true);
        EndCandidates();
    }
    return S_OK;
}

HRESULT TextService::CandidateAction(CandidateElement *source, UINT index, CandidateCommand command)
{
    if (source != element_ || !target_ || !ctx_ || candidates_stale_ || syncing_ ||
        retrying_ || deactivating_)
        return E_UNEXPECTED;
    if (engine_->learning && command != CandidateCommand::Abort && !PrepareUser(target_->pic))
        return E_UNEXPECTED;
    if (source != element_ || candidates_stale_)
        return E_UNEXPECTED;
    uint32_t result = 0;
    prime_status_t status;
    {
        CoreGuard g;
        if (command == CandidateCommand::Abort) {
            status = prime_context_reset(ctx_, &result);
        } else if (command == CandidateCommand::Finalize) {
            status = prime_context_select_candidate(ctx_, index, &result);
            /* Selecting a Japanese segment only changes the preedit. */
            if (status == PRIME_OK && PRIMARYLANGID(kProfiles[profile_].lang) == LANG_JAPANESE) {
                uint32_t commit = 0;
                status = prime_context_commit(ctx_, &commit);
                result |= commit;
            }
        } else {
            status = prime_context_highlight_candidate(ctx_, index, &result);
        }
    }
    /* A partial phonetic selection may open a new list for the remainder. */
    if (command == CandidateCommand::Finalize && status == PRIME_OK)
        EndCandidates();
    Apply(result);
    return status == PRIME_OK ? S_OK : E_FAIL;
}

bool TextService::RequestSync()
{
    if (!target_ || client_id_ == TF_CLIENTID_NULL || (syncing_ && !target_->focus_pending))
        return false;
    EditSession *es = new (std::nothrow) EditSession(this, target_);
    if (!es)
        return false;
    HRESULT result = E_FAIL;
    DWORD timing = target_->focus_pending ? TF_ES_ASYNC : TF_ES_ASYNCDONTCARE;
    HRESULT hr = target_->pic->RequestEditSession(client_id_, es, timing | TF_ES_READWRITE, &result);
    es->Release();
    return SUCCEEDED(hr) && SUCCEEDED(result);
}

void TextService::Apply(uint32_t r)
{
    if (r & (PRIME_RESULT_COMMIT | PRIME_RESULT_UPDATE | PRIME_RESULT_STATE)) {
        candidates_stale_ = true;
        RequestSync();
    }
    if (r & PRIME_RESULT_STATE)
        StateChanged();
    SaveUsers(engine_);
}

void TextService::ReleaseComposition()
{
    ITfComposition *comp = composition_;
    composition_ = nullptr;
    composition_written_ = false;
    if (comp)
        comp->Release();
}

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie, ITfComposition *comp)
{
    /* The application ended it (click, focus change): the document keeps
     * the text it shows; the core forgets the composition. */
    if (comp != composition_) {
        for (FinishSession *f = finishes_; f; f = f->next) {
            if (comp == f->comp) {
                bool preedit_visible = !f->closing;
                f->ReleaseComposition();
                /* The document kept the visible preedit. Reset just that
                 * state, leaving any undelivered commit text queued. */
                if (preedit_visible) {
                    CoreGuard g;
                    prime_context_reset(f->core, nullptr);
                }
                break;
            }
        }
        return S_OK;
    }
    ReleaseComposition();
    if (ctx_ && !syncing_) {
        CoreGuard g;
        prime_context_reset(ctx_, nullptr);
    }
    EndCandidates();
    RetryMethodRestore();
    return S_OK;
}

HRESULT TextService::StartComposition(TfEditCookie ec, ITfContext *pic)
{
    Ref<ITfInsertAtSelection> ias;
    Ref<ITfRange> range;
    Ref<ITfContextComposition> cc;
    if (FAILED(pic->QueryInterface(IID_ITfInsertAtSelection, ias.put_void())) ||
        FAILED(ias->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, nullptr, 0, range.put())) ||
        FAILED(pic->QueryInterface(IID_ITfContextComposition, cc.put_void())))
        return E_FAIL;
    ITfComposition *comp = nullptr;
    HRESULT hr = cc->StartComposition(ec, range.get(), static_cast<ITfCompositionSink *>(this),
                                      &comp);
    if (FAILED(hr) || !comp) {
        Log("StartComposition refused (%08lx)", (unsigned long)hr);
        return E_FAIL; /* the application refused it */
    }
    composition_ = comp;
    return S_OK;
}

void TextService::SetAttribute(TfEditCookie ec, ITfContext *pic, ITfRange *range, int attr)
{
    Ref<ITfProperty> prop;
    if (FAILED(pic->GetProperty(GUID_PROP_ATTRIBUTE, prop.put())))
        return;
    if (attr < 0) {
        prop->Clear(ec, range);
        return;
    }
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = (LONG)attr_atom_[attr];
    prop->SetValue(ec, range, &v);
}

static void SetCaret(TfEditCookie ec, ITfContext *pic, ITfRange *range, bool interim)
{
    TF_SELECTION sel;
    sel.range = range;
    sel.style.ase = TF_AE_NONE;
    sel.style.fInterimChar = interim;
    pic->SetSelection(ec, 1, &sel);
}

HRESULT TextService::EndComposition(TfEditCookie ec)
{
    Ref<ITfComposition> comp;
    composition_->AddRef();
    *comp.put() = composition_;
    HRESULT hr = comp->EndComposition(ec);
    if (SUCCEEDED(hr))
        ReleaseComposition();
    return hr;
}

bool TextService::CompositionRect(TfEditCookie ec, ITfContext *pic, RECT *rc)
{
    Ref<ITfRange> range;
    Ref<ITfContextView> view;
    BOOL clipped;
    if (composition_ && SUCCEEDED(composition_->GetRange(range.put())) &&
        SUCCEEDED(pic->GetActiveView(view.put())) &&
        SUCCEEDED(view->GetTextExt(ec, range.get(), rc, &clipped)) &&
        (rc->left || rc->top || rc->right || rc->bottom))
        return true;
    /* No layout (yet): the system caret, if the application has one. */
    GUITHREADINFO gti = { sizeof(gti) };
    if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) && gti.hwndCaret) {
        POINT tl = { gti.rcCaret.left, gti.rcCaret.top };
        POINT br = { gti.rcCaret.right, gti.rcCaret.bottom };
        ClientToScreen(gti.hwndCaret, &tl);
        ClientToScreen(gti.hwndCaret, &br);
        *rc = { tl.x, tl.y, br.x, br.y };
        return true;
    }
    return false;
}

HRESULT TextService::Sync(TfEditCookie ec, FinishSession *target)
{
    if (target_ != target || !ctx_ || syncing_ || retrying_)
        return S_OK;
    if (target->focus_pending) {
        FinishComposition(true);
        return S_OK;
    }
    syncing_ = true;
    HRESULT hr = SyncDocument(ec, target->pic);
    syncing_ = false;
    if (deactivate_pending_)
        Deactivate();
    else
        RetryMethodRestore();
    return hr;
}

HRESULT TextService::SyncDocument(TfEditCookie ec, ITfContext *pic)
{
    if (composition_written_) {
        HRESULT hr = EndComposition(ec);
        if (FAILED(hr))
            return hr;
    }

    /* Snapshot the core. */
    WBuf commit, preedit;
    size_t commit_bytes = 0;
    struct { LONG start, len; int attr; } seg[PRIME_MAX_SEGMENTS];
    uint32_t nseg = 0;
    LONG cursor = 0;
    CandidateList *cands = (CandidateList *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                      sizeof(CandidateList));
    if (!cands)
        return E_OUTOFMEMORY;
    if (ctx_) {
        CoreGuard g;
        const char *c = prime_context_peek_commit(ctx_, &commit_bytes);
        if (commit_bytes && !commit.assign_utf8(c, commit_bytes))
            commit_bytes = SIZE_MAX;
        size_t plen;
        const char *p = prime_context_preedit(ctx_, &plen);
        if (plen && !preedit.assign_utf8(p, plen))
            commit_bytes = SIZE_MAX;
        if (preedit.len) {
            prime_segment_t segs[PRIME_MAX_SEGMENTS];
            uint32_t n = PRIME_MAX_SEGMENTS;
            if (prime_context_get_segments(ctx_, segs, &n) == PRIME_OK) {
                for (uint32_t i = 0; i < n; i++) {
                    LONG a = (LONG)prime_utf16_offset(p, plen, segs[i].start);
                    LONG b = (LONG)prime_utf16_offset(p, plen, segs[i].start + segs[i].length);
                    if (b <= a)
                        continue;
                    seg[nseg].start = a;
                    seg[nseg].len = b - a;
                    seg[nseg].attr = segs[i].status == PRIME_SEGMENT_FOCUSED   ? DA_FOCUSED
                                     : segs[i].status == PRIME_SEGMENT_CONVERTED ? DA_CONVERTED
                                                                                 : DA_INPUT;
                    nseg++;
                }
            }
            prime_state_t st;
            prime_context_get_state(ctx_, &st);
            cursor = (LONG)prime_utf16_offset(p, plen, st.cursor);
            if (st.candidate_count) {
                prime_candidate_t cand[MAX_CANDIDATES];
                uint32_t ps = st.page_size < MAX_CANDIDATES ? st.page_size : MAX_CANDIDATES;
                cands->count = prime_context_get_candidates(ctx_, st.page_start, cand, ps);
                cands->page_start = st.page_start;
                cands->highlight = st.highlight;
                cands->total = st.candidate_count;
                cands->page_size = st.page_size;
                for (uint32_t i = 0; i < cands->count; i++) {
                    size_t n1 = prime_utf8_to_utf16(cand[i].text, cand[i].text_len,
                                                    (uint16_t *)cands->text[i], MAX_CAND_TEXT - 1);
                    cands->text[i][n1 < MAX_CAND_TEXT ? n1 : MAX_CAND_TEXT - 1] = 0;
                    size_t n2 = prime_utf8_to_utf16(cand[i].comment, cand[i].comment_len,
                                                    (uint16_t *)cands->comment[i],
                                                    MAX_CAND_COMMENT - 1);
                    cands->comment[i][n2 < MAX_CAND_COMMENT ? n2 : MAX_CAND_COMMENT - 1] = 0;
                }
            }
        }
    }

    bool korean = profile_ >= 0 && PRIMARYLANGID(kProfiles[profile_].lang) == LANG_KOREAN;
    /* 1. Commit text, in place of the composition or at the selection. */
    if (commit_bytes == SIZE_MAX) {
        HeapFree(GetProcessHeap(), 0, cands);
        return E_OUTOFMEMORY;
    }
    if (commit_bytes || (!preedit.len && composition_)) {
        HRESULT hr = WriteText(ec, pic, composition_, commit_bytes ? commit.data : L"", commit.len);
        if (SUCCEEDED(hr)) {
            {
                CoreGuard g;
                prime_context_consume_commit(ctx_, commit_bytes);
            }
            if (composition_) {
                composition_written_ = true;
                hr = EndComposition(ec);
            }
        }
        if (FAILED(hr)) {
            HeapFree(GetProcessHeap(), 0, cands);
            return hr;
        }
    }

    /* 2. The preedit, inline. */
    if (preedit.len) {
        if (!composition_ && FAILED(StartComposition(ec, pic))) {
            HeapFree(GetProcessHeap(), 0, cands);
            EndCandidates();
            return S_OK;
        }
        Ref<ITfRange> range;
        if (SUCCEEDED(composition_->GetRange(range.put()))) {
            range->SetText(ec, 0, preedit.data, (LONG)preedit.len);
            SetAttribute(ec, pic, range.get(), -1);
            if (!nseg) {
                seg[0] = { 0, (LONG)preedit.len, DA_INPUT };
                nseg = 1;
            }
            for (uint32_t i = 0; i < nseg; i++) {
                Ref<ITfRange> r;
                LONG moved;
                if (FAILED(range->Clone(r.put())))
                    continue;
                r->Collapse(ec, TF_ANCHOR_START);
                r->ShiftEnd(ec, seg[i].start + seg[i].len, &moved, nullptr);
                r->ShiftStart(ec, seg[i].start, &moved, nullptr);
                SetAttribute(ec, pic, r.get(), seg[i].attr);
            }
            Ref<ITfRange> caret;
            if (korean) {
                /* Korean composes one syllable, selected as an interim
                 * character (block caret). With a plain caret after it,
                 * IMM applications (CUAS) end the composition at once. */
                SetCaret(ec, pic, range.get(), true);
            } else if (SUCCEEDED(range->Clone(caret.put()))) {
                LONG moved;
                caret->Collapse(ec, TF_ANCHOR_START);
                caret->ShiftEnd(ec, cursor, &moved, nullptr);
                caret->ShiftStart(ec, cursor, &moved, nullptr);
                SetCaret(ec, pic, caret.get());
            }
        }
    }

    /* 3. Host-rendered lists don't need a caret rectangle. */
    RECT rc;
    if (cands->count && composition_ && !target_->focus_pending && !thread_blurred_ &&
        !deactivate_pending_)
        PublishCandidates(pic, *cands, CompositionRect(ec, pic, &rc) ? &rc : nullptr);
    else
        EndCandidates();
    HeapFree(GetProcessHeap(), 0, cands);
    return S_OK;
}

} // namespace prime_tsf
