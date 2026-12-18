/* SPDX-License-Identifier: MPL-2.0 */
/* One UIElement per visible or host-rendered candidate list. The application
 * can keep an interface after EndUIElement, even after the TIP deactivates. */
#include "tsf.h"
#include "win32_utf16.h"

namespace prime_tsf {

static const GUID kCandidateGuid = {
    0x6f9e8d93, 0x25d3, 0x4387, {0xad, 0x3d, 0x09, 0x14, 0xb6, 0xa1, 0x71, 0x32}
};
static constexpr DWORD kAll = TF_CLUIE_DOCUMENTMGR | TF_CLUIE_COUNT | TF_CLUIE_SELECTION |
                              TF_CLUIE_STRING | TF_CLUIE_PAGEINDEX | TF_CLUIE_CURRENTPAGE;

class CandidateElement final : public ITfCandidateListUIElementBehavior {
public:
    explicit CandidateElement(TextService *svc) : svc_(svc) { DllAddRef(); }

    STDMETHODIMP QueryInterface(REFIID iid, void **out) override
    {
        if (!out)
            return E_INVALIDARG;
        *out = nullptr;
        if (!IsEqualIID(iid, IID_IUnknown) && !IsEqualIID(iid, IID_ITfUIElement) &&
            !IsEqualIID(iid, IID_ITfCandidateListUIElement) &&
            !IsEqualIID(iid, IID_ITfCandidateListUIElementBehavior))
            return E_NOINTERFACE;
        *out = static_cast<ITfCandidateListUIElementBehavior *>(this);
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

    STDMETHODIMP GetDescription(BSTR *out) override
    {
        if (!out)
            return E_INVALIDARG;
        *out = SysAllocString(L"PRIME candidates");
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP GetGUID(GUID *out) override { return Return(out, kCandidateGuid); }
    STDMETHODIMP Show(BOOL show) override
    {
        if (!svc_)
            return E_UNEXPECTED;
        bool was_shown = show_;
        show_ = show != FALSE;
        if (notifying_)
            return S_OK;
        Render();
        /* A host can take over an already visible list mid-composition.
         * Its first update must include everything, even without a new key. */
        if (was_shown && !show_ && svc_) {
            AddRef();
            flags_ = kAll;
            notifying_ = true;
            mgr_->UpdateUIElement(id_);
            notifying_ = false;
            if (!svc_)
                Finish();
            else if (show_)
                Render();
            Release();
        }
        return S_OK;
    }
    STDMETHODIMP IsShown(BOOL *out) override
    {
        return Return<BOOL>(out, svc_ && svc_->cand_ && svc_->cand_->Visible());
    }
    STDMETHODIMP GetUpdatedFlags(DWORD *out) override { return Return(out, flags_); }
    STDMETHODIMP GetDocumentMgr(ITfDocumentMgr **out) override
    {
        if (!out)
            return E_INVALIDARG;
        *out = doc_.get();
        if (!*out)
            return E_UNEXPECTED;
        (*out)->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetCount(UINT *out) override { return Return<UINT>(out, list_.total); }
    STDMETHODIMP GetSelection(UINT *out) override { return Return<UINT>(out, list_.highlight); }
    STDMETHODIMP GetString(UINT index, BSTR *out) override
    {
        if (!out)
            return E_INVALIDARG;
        *out = nullptr;
        if (index >= list_.total)
            return E_INVALIDARG;
        const char *s = (const char *)offsets_ + offsets_[index];
        size_t n = offsets_[index + 1] - offsets_[index];
        UINT len = (UINT)prime_utf8_to_utf16(s, n, nullptr, 0);
        *out = SysAllocStringLen(nullptr, len);
        if (!*out)
            return E_OUTOFMEMORY;
        prime_utf8_to_utf16(s, n, (uint16_t *)*out, len);
        return S_OK;
    }
    STDMETHODIMP GetPageIndex(UINT *starts, UINT size, UINT *count) override
    {
        if (!count || (!starts && size))
            return E_INVALIDARG;
        *count = page_count_;
        for (UINT i = 0; i < size && i < page_count_; ++i)
            starts[i] = pages_ ? pages_[i] : i * list_.page_size;
        return size && size < page_count_ ? S_FALSE : S_OK;
    }
    STDMETHODIMP SetPageIndex(UINT *starts, UINT count) override
    {
        if (!svc_)
            return E_UNEXPECTED;
        if (!starts || !count || count > list_.total || starts[0])
            return E_INVALIDARG;
        for (UINT i = 1; i < count; ++i)
            if (starts[i] <= starts[i - 1] || starts[i] >= list_.total)
                return E_INVALIDARG;
        UINT *copy = new (std::nothrow) UINT[count];
        if (!copy)
            return E_OUTOFMEMORY;
        memcpy(copy, starts, count * sizeof(UINT));
        delete[] pages_;
        pages_ = copy;
        page_count_ = count;
        return S_OK;
    }
    STDMETHODIMP GetCurrentPage(UINT *out) override { return Return(out, Page()); }

    STDMETHODIMP SetSelection(UINT index) override { return Act(index, CandidateCommand::Highlight); }
    STDMETHODIMP Finalize() override { return Act(list_.highlight, CandidateCommand::Finalize); }
    STDMETHODIMP Abort() override { return Act(0, CandidateCommand::Abort); }

    bool HostPage(prime_candidate_page_t *page) const
    {
        if (!pages_ || show_)
            return false;
        UINT i = Page();
        page->previous = i ? pages_[i - 1] : 0;
        page->start = pages_[i];
        page->end = i + 1 < page_count_ ? pages_[i + 1] : list_.total;
        return true;
    }

    bool Init(ITfThreadMgr *tm, ITfContext *pic)
    {
        return SUCCEEDED(tm->QueryInterface(IID_ITfUIElementMgr, mgr_.put_void())) && mgr_ &&
               SUCCEEDED(pic->GetDocumentMgr(doc_.put())) && doc_;
    }

    bool Publish(const CandidateList &list, const RECT *anchor)
    {
        if (!Snapshot(list))
            return false;
        anchored_ = anchor != nullptr;
        if (anchor)
            anchor_ = *anchor;
        /* Begin and Update synchronously call the application's sink. It may
         * change focus, hide us, or request deactivation before Begin returns. */
        notifying_ = true;
        bool ok = true;
        if (id_ == TF_INVALID_UIELEMENTID) {
            BOOL show = TRUE;
            DWORD id = TF_INVALID_UIELEMENTID;
            ok = mgr_->BeginUIElement(this, &show, &id) == S_OK && id != TF_INVALID_UIELEMENTID;
            if (ok) {
                id_ = id;
                show_ = show_ && show;
            }
        }
        if (ok && svc_ && !show_)
            mgr_->UpdateUIElement(id_);
        notifying_ = false;
        if (!svc_)
            Finish();
        else if (ok)
            Render();
        return ok;
    }

    void Detach()
    {
        svc_ = nullptr;
        if (!notifying_)
            Finish();
    }

private:
    ~CandidateElement()
    {
        delete[] pages_;
        if (offsets_)
            HeapFree(GetProcessHeap(), 0, offsets_);
        DllRelease();
    }
    template<class T> static HRESULT Return(T *out, T value)
    {
        if (!out)
            return E_INVALIDARG;
        *out = value;
        return S_OK;
    }
    UINT Page() const
    {
        if (!pages_)
            return list_.highlight / list_.page_size;
        UINT i = 0;
        while (i + 1 < page_count_ && pages_[i + 1] <= list_.highlight)
            ++i;
        return i;
    }
    HRESULT Act(UINT index, CandidateCommand command)
    {
        if (!svc_ || notifying_)
            return E_UNEXPECTED;
        if (index >= list_.total)
            return E_INVALIDARG;
        TextService *svc = svc_;
        svc->AddRef();
        HRESULT hr = svc->CandidateAction(this, index, command);
        svc->Release();
        return hr;
    }
    void Finish()
    {
        if (id_ != TF_INVALID_UIELEMENTID) {
            DWORD id = id_;
            id_ = TF_INVALID_UIELEMENTID;
            mgr_->EndUIElement(id);
        }
        doc_.reset();
        mgr_.reset();
    }
    void Render()
    {
        if (!svc_->cand_)
            return;
        if (show_ && anchored_ && !svc_->deactivate_pending_)
            svc_->cand_->Show(list_, anchor_, svc_->engine_->vertical);
        else
            svc_->cand_->Hide();
    }

    /* The GDI window only needs ten short labels. The TSF host can ask for
     * any absolute index, including long sentences and off-page candidates.
     * Copy UTF-8 into one allocation; never retain a core pointer across COM. */
    bool Snapshot(const CandidateList &list)
    {
        UINT *next;
        size_t bytes = (list.total + 1) * sizeof(UINT);
        {
            CoreGuard g;
            prime_candidate_t c;
            for (UINT i = 0; i < list.total; ++i) {
                if (!prime_context_get_candidates(svc_->ctx_, i, &c, 1) ||
                    c.text_len > UINT_MAX - bytes)
                    return false;
                bytes += c.text_len;
            }
            next = (UINT *)HeapAlloc(GetProcessHeap(), 0, bytes);
            if (!next)
                return false;
            next[0] = (list.total + 1) * sizeof(UINT);
            for (UINT i = 0; i < list.total; ++i) {
                prime_context_get_candidates(svc_->ctx_, i, &c, 1);
                memcpy((char *)next + next[i], c.text, c.text_len);
                next[i + 1] = next[i] + (UINT)c.text_len;
            }
        }
        bool first = !offsets_;
        UINT old_page = first ? 0 : Page();
        flags_ = first ? kAll : 0;
        if (list.total != list_.total)
            flags_ |= TF_CLUIE_COUNT;
        if (list.highlight != list_.highlight)
            flags_ |= TF_CLUIE_SELECTION;
        if (first || offsets_[list_.total] != bytes || memcmp(next, offsets_, bytes))
            flags_ |= TF_CLUIE_STRING;
        if ((flags_ & TF_CLUIE_STRING) || list.page_size != list_.page_size) {
            delete[] pages_;
            pages_ = nullptr;
            page_count_ = (list.total + list.page_size - 1) / list.page_size;
            flags_ |= TF_CLUIE_PAGEINDEX;
        }
        if (offsets_)
            HeapFree(GetProcessHeap(), 0, offsets_);
        offsets_ = next;
        list_ = list;
        if (old_page != Page())
            flags_ |= TF_CLUIE_CURRENTPAGE;
        return true;
    }

    LONG refs_ = 1;
    TextService *svc_; /* weak until Detach */
    Ref<ITfUIElementMgr> mgr_;
    Ref<ITfDocumentMgr> doc_;
    DWORD id_ = TF_INVALID_UIELEMENTID, flags_ = 0;
    bool notifying_ = false, show_ = true, anchored_ = false;
    RECT anchor_ = {};
    CandidateList list_ = {};
    UINT *offsets_ = nullptr, *pages_ = nullptr;
    UINT page_count_ = 0;
};

void TextService::EndCandidates()
{
    CandidateElement *old = element_;
    element_ = nullptr;
    if (cand_)
        cand_->Hide();
    if (old) {
        old->Detach();
        old->Release();
    }
}

bool TextService::HostPage(prime_candidate_page_t *page)
{
    return element_ && !candidates_stale_ && element_->HostPage(page);
}

void TextService::PublishCandidates(ITfContext *pic, const CandidateList &list, const RECT *anchor)
{
    if (!element_) {
        CandidateElement *e = new (std::nothrow) CandidateElement(this);
        if (e && (!e->Init(thread_mgr_, pic) || thread_blurred_ || !composition_)) {
            e->Release();
            e = nullptr;
        }
        element_ = e;
    }
    candidates_stale_ = false;
    if (element_) {
        CandidateElement *e = element_;
        e->AddRef();
        bool ok = e->Publish(list, anchor);
        bool current = element_ == e;
        e->Release();
        if (ok || !current)
            return;
        EndCandidates();
        return;
    }
    /* A legacy desktop without a UI manager still gets the normal popup.
     * A restricted thread must never show an unnegotiated window. */
    if (!ui_only_ && cand_ && anchor && composition_ && !thread_blurred_)
        cand_->Show(list, *anchor, engine_->vertical);
    else if (cand_)
        cand_->Hide();
}

} // namespace prime_tsf
