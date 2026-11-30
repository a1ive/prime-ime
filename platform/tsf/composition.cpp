/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Edit sessions: the document is brought in line with the core state
 * (commit text, preedit, display attributes, caret, candidate window).
 * Sessions may run later (TF_ES_ASYNCDONTCARE); they always read the
 * current core state, and commit text stays in the core until inserted.
 */
#include "tsf.h"

extern "C" {
#include "win32_utf16.h"
}

namespace prime_tsf {

class EditSession final : public ITfEditSession {
public:
    EditSession(TextService *svc, ITfContext *pic) : svc_(svc), pic_(pic)
    {
        svc_->AddRef();
        pic_->AddRef();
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
    STDMETHODIMP DoEditSession(TfEditCookie ec) override { return svc_->Sync(ec, pic_); }

private:
    ~EditSession()
    {
        pic_->Release();
        svc_->Release();
    }
    LONG refs_ = 1;
    TextService *svc_;
    ITfContext *pic_;
};

/* Ends a detached composition with its final text. */
class FinishSession final : public ITfEditSession {
public:
    FinishSession(ITfComposition *comp, ITfContext *pic) : comp_(comp), pic_(pic)
    {
        comp_->AddRef();
        pic_->AddRef();
        DllAddRef();
    }
    WBuf text;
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
        Ref<ITfRange> range;
        if (SUCCEEDED(comp_->GetRange(range.put()))) {
            Ref<ITfProperty> prop;
            if (SUCCEEDED(pic_->GetProperty(GUID_PROP_ATTRIBUTE, prop.put())))
                prop->Clear(ec, range.get());
            range->SetText(ec, 0, text.data ? text.data : L"", (LONG)text.len);
        }
        comp_->EndComposition(ec);
        return S_OK;
    }

private:
    ~FinishSession()
    {
        comp_->Release();
        pic_->Release();
        DllRelease();
    }
    LONG refs_ = 1;
    ITfComposition *comp_;
    ITfContext *pic_;
};

void TextService::FinishComposition(bool commit)
{
    if (!composition_)
        return;
    FinishSession *fs = new (std::nothrow) FinishSession(composition_, comp_context_);
    if (ctx_) {
        CoreGuard g;
        uint32_t r;
        if (commit && prime_context_commit(ctx_, &r) == PRIME_OK) {
            size_t n;
            const char *c = prime_context_peek_commit(ctx_, &n);
            if (fs && fs->text.assign_utf8(c, n))
                prime_context_consume_commit(ctx_, n);
        } else {
            prime_context_reset(ctx_, &r);
        }
    }
    if (fs) {
        HRESULT hr;
        if (client_id_ != TF_CLIENTID_NULL)
            comp_context_->RequestEditSession(client_id_, fs, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE,
                                              &hr);
        fs->Release();
    }
    ReleaseComposition();
    if (cand_)
        cand_->Hide();
}

void TextService::RequestSync(ITfContext *pic)
{
    if (!pic || client_id_ == TF_CLIENTID_NULL)
        return;
    EditSession *es = new (std::nothrow) EditSession(this, pic);
    if (!es)
        return;
    HRESULT hr;
    pic->RequestEditSession(client_id_, es, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hr);
    es->Release();
}

void TextService::Apply(ITfContext *pic, uint32_t r)
{
    if (r & (PRIME_RESULT_COMMIT | PRIME_RESULT_UPDATE | PRIME_RESULT_STATE)) {
        /* A composition lives in one document. */
        RequestSync(composition_ ? comp_context_ : pic);
    }
    if (r & PRIME_RESULT_STATE)
        StateChanged();
}

void TextService::ReleaseComposition()
{
    if (composition_)
        composition_->Release();
    if (comp_context_)
        comp_context_->Release();
    composition_ = nullptr;
    comp_context_ = nullptr;
}

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie, ITfComposition *comp)
{
    /* The application ended it (click, focus change): the document keeps
     * the text it shows; the core forgets the composition. */
    if (comp != composition_)
        return S_OK;
    ReleaseComposition();
    if (ctx_) {
        CoreGuard g;
        uint32_t r;
        prime_context_reset(ctx_, &r);
    }
    if (cand_)
        cand_->Hide();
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
    comp_context_ = pic;
    pic->AddRef();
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

static void SetCaret(TfEditCookie ec, ITfContext *pic, ITfRange *range, bool interim = false)
{
    TF_SELECTION sel;
    sel.range = range;
    sel.style.ase = TF_AE_NONE;
    sel.style.fInterimChar = interim;
    pic->SetSelection(ec, 1, &sel);
}

/* Replace the composition with text (the commit) and end it. */
void TextService::EndComposition(TfEditCookie ec, ITfContext *pic, const wchar_t *text, size_t len)
{
    Ref<ITfRange> range;
    if (SUCCEEDED(composition_->GetRange(range.put()))) {
        SetAttribute(ec, pic, range.get(), -1);
        range->SetText(ec, 0, text, (LONG)len);
        range->Collapse(ec, TF_ANCHOR_END);
        SetCaret(ec, pic, range.get());
    }
    composition_->EndComposition(ec);
    ReleaseComposition();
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

HRESULT TextService::Sync(TfEditCookie ec, ITfContext *pic)
{
    /* A composition in another document (focus moved without the
     * application terminating it) is left as it is. */
    if (composition_ && comp_context_ != pic)
        ReleaseComposition();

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
            commit_bytes = 0;
        size_t plen;
        const char *p = prime_context_preedit(ctx_, &plen);
        if (plen && preedit.assign_utf8(p, plen)) {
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
    if (commit_bytes) {
        bool ok = false;
        if (composition_) {
            EndComposition(ec, pic, commit.data, commit.len);
            ok = true;
        } else {
            Ref<ITfInsertAtSelection> ias;
            Ref<ITfRange> range;
            if (SUCCEEDED(pic->QueryInterface(IID_ITfInsertAtSelection, ias.put_void())) &&
                SUCCEEDED(ias->InsertTextAtSelection(ec, 0, commit.data, (LONG)commit.len,
                                                     range.put()))) {
                range->Collapse(ec, TF_ANCHOR_END);
                SetCaret(ec, pic, range.get());
                ok = true;
            }
        }
        if (ok && ctx_) {
            CoreGuard g;
            prime_context_consume_commit(ctx_, commit_bytes);
        }
    }

    /* 2. The preedit, inline. */
    if (preedit.len) {
        if (!composition_ && FAILED(StartComposition(ec, pic))) {
            HeapFree(GetProcessHeap(), 0, cands);
            if (cand_)
                cand_->Hide();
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
    } else if (composition_) {
        EndComposition(ec, pic, L"", 0);
    }

    /* 3. Candidates under the composition. */
    RECT rc;
    if (cand_) {
        if (cands->count && composition_ && CompositionRect(ec, pic, &rc))
            cand_->Show(*cands, rc, engine_ && engine_->vertical);
        else
            cand_->Hide();
    }
    HeapFree(GetProcessHeap(), 0, cands);
    return S_OK;
}

} // namespace prime_tsf
