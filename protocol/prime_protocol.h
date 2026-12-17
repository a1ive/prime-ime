/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * EFI_PRIME_PROTOCOL: the PRIME input method engine as a UEFI boot service
 * protocol (plan.md §6), installed by PrimeDxe.efi.
 *
 * The driver loads the input methods and dictionaries once; every
 * application creates its own input context. The protocol draws nothing:
 * applications show the preedit and candidates themselves, map physical
 * keys to logical actions with their own keymap, and insert committed text.
 *
 * Include <Uefi.h> (or an equivalent that defines the EFI base types)
 * before this header. It depends on nothing else.
 *
 * Conventions
 *
 * - Strings are UTF-8 with explicit byte lengths and no NUL terminator.
 * - Every structure starts with a Size field (and the protocol with
 *   Revision and Size), so later revisions can append fields: a caller
 *   sets Size to the size it knows, the driver fills no more than that and
 *   writes back the size it filled. List entries are EntrySize bytes apart.
 * - Calls that change a context (ProcessKey, SetMethod, SetEnabled,
 *   SelectCandidate, HighlightCandidate, ResizeSegment, Commit, Reset)
 *   write EFI_PRIME_RESULT_* flags to *Result (optional) on success:
 *     CONSUMED  the application must not handle the key itself;
 *     COMMIT    this call added commit text: take and insert it first,
 *               then (if not CONSUMED) handle the key;
 *     UPDATE    preedit, segments or candidates changed;
 *     STATE     the IME, method or punctuation mode changed.
 *   On any error the context is unchanged, *Result is 0 and the key counts
 *   as not handled: retry or drop it, but do not give it to the
 *   application (EFI_OUT_OF_RESOURCES may succeed on a retry).
 * - Committed text accumulates in the context until TakeCommit removes it;
 *   no other call drops it. GetState reports how many bytes are pending.
 * - Queries (GetState, GetPreedit, GetSegments, GetCandidates,
 *   EnumMethods) have no side effects. Variable-size results go into one
 *   caller buffer, all or nothing: if *BufferSize is too small they return
 *   EFI_BUFFER_TOO_SMALL with the size needed and write nothing. Without a
 *   call that changes the context in between, a retry returns the same
 *   result (UEFI has no preemption and a context belongs to one caller).
 *   List buffers are an EFI_PRIME_LIST header, Count entries and a string
 *   pool; EFI_PRIME_STRING offsets count from the start of the buffer,
 *   which must be 4-byte aligned.
 *
 * Lifetime
 *
 * - A context is an opaque handle owned by the application that created
 *   it; destroy it before exiting. Stale handles return
 *   EFI_INVALID_PARAMETER. The driver refuses to unload (EFI_ACCESS_DENIED)
 *   while contexts exist.
 * - After ExitBootServices() every function returns EFI_UNSUPPORTED.
 * - The driver saves user dictionaries ([ime] learning in prime.ini) itself,
 *   throttled and when the last context is destroyed.
 */
#ifndef PRIME_PROTOCOL_H
#define PRIME_PROTOCOL_H

#define EFI_PRIME_PROTOCOL_GUID \
  { 0x06fd260f, 0x8dd6, 0x4c26, { 0x88, 0x49, 0xd2, 0x8b, 0x49, 0xb2, 0x66, 0x68 } }

/* Major version in the high 16 bits: a client accepts the same major and
 * any minor; check Revision for new actions and Size for new functions. */
#define EFI_PRIME_REVISION_PUNCT 0x00010001
#define EFI_PRIME_PROTOCOL_REVISION EFI_PRIME_REVISION_PUNCT
#define EFI_PRIME_REVISION_MAJOR(r) ((r) >> 16)

typedef struct _EFI_PRIME_PROTOCOL EFI_PRIME_PROTOCOL;
typedef VOID *EFI_PRIME_CONTEXT;

/* ---------------------------------------------------------- constants */

/* Result flags of the calls that change a context. */
#define EFI_PRIME_RESULT_CONSUMED 0x0001
#define EFI_PRIME_RESULT_COMMIT   0x0002
#define EFI_PRIME_RESULT_UPDATE   0x0004
#define EFI_PRIME_RESULT_STATE    0x0008

#define EFI_PRIME_METHOD_NONE 0xFFFFFFFF

/* EFI_PRIME_KEY_EVENT.Key */
#define EFI_PRIME_KEY_NONE               0
#define EFI_PRIME_KEY_CHAR               1  /* character key, see Code / Text */
#define EFI_PRIME_KEY_SPACE              2
#define EFI_PRIME_KEY_ENTER              3
#define EFI_PRIME_KEY_TAB                4
#define EFI_PRIME_KEY_BACKSPACE          5
#define EFI_PRIME_KEY_ESCAPE             6
#define EFI_PRIME_KEY_INSERT             7
#define EFI_PRIME_KEY_DELETE             8
#define EFI_PRIME_KEY_HOME               9
#define EFI_PRIME_KEY_END                10
#define EFI_PRIME_KEY_PAGE_UP            11
#define EFI_PRIME_KEY_PAGE_DOWN          12
#define EFI_PRIME_KEY_UP                 13
#define EFI_PRIME_KEY_DOWN               14
#define EFI_PRIME_KEY_LEFT               15
#define EFI_PRIME_KEY_RIGHT              16
#define EFI_PRIME_KEY_F1                 17 /* F1..F24 are 17..40 */
#define EFI_PRIME_KEY_F24                40
#define EFI_PRIME_KEY_PRINT_SCREEN       41
#define EFI_PRIME_KEY_SCROLL_LOCK        42
#define EFI_PRIME_KEY_PAUSE              43
#define EFI_PRIME_KEY_MENU               44
#define EFI_PRIME_KEY_ZENKAKU_HANKAKU    45
#define EFI_PRIME_KEY_HENKAN             46
#define EFI_PRIME_KEY_MUHENKAN           47
#define EFI_PRIME_KEY_KATAKANA_HIRAGANA  48
#define EFI_PRIME_KEY_EISU               49
#define EFI_PRIME_KEY_HANGUL             50
#define EFI_PRIME_KEY_HANJA              51
#define EFI_PRIME_KEY_MODIFIER           52 /* a modifier key alone */

/* EFI_PRIME_KEY_EVENT.Modifiers */
#define EFI_PRIME_MOD_SHIFT       0x0001
#define EFI_PRIME_MOD_CTRL        0x0002
#define EFI_PRIME_MOD_ALT         0x0004
#define EFI_PRIME_MOD_SUPER       0x0008
#define EFI_PRIME_MOD_ALTGR       0x0010
#define EFI_PRIME_MOD_CAPS_LOCK   0x0100
#define EFI_PRIME_MOD_NUM_LOCK    0x0200
#define EFI_PRIME_MOD_SCROLL_LOCK 0x0400
#define EFI_PRIME_MOD_UNKNOWN     0x8000 /* firmware without EFI_SHIFT_STATE_VALID */

/* EFI_PRIME_KEY_EVENT.Flags */
#define EFI_PRIME_KEYF_REPEAT    0x0001
#define EFI_PRIME_KEYF_PARTIAL   0x0002 /* modifier-only report */
#define EFI_PRIME_KEYF_CTRL_CODE 0x0004 /* derived from an ASCII control code */
#define EFI_PRIME_KEYF_KEYPAD    0x0008
#define EFI_PRIME_KEYF_REMAPPED  0x0010 /* character replaced by layout compensation */

/* EFI_PRIME_KEY_EVENT.Action: the logical action the application's keymap
 * assigned to the key (plan.md §7.2). */
#define EFI_PRIME_ACTION_NONE              0
#define EFI_PRIME_ACTION_IME_TOGGLE        1
#define EFI_PRIME_ACTION_METHOD_NEXT       2
#define EFI_PRIME_ACTION_TO_HIRAGANA       3
#define EFI_PRIME_ACTION_TO_KATAKANA       4
#define EFI_PRIME_ACTION_TO_HALF_KATAKANA  5
#define EFI_PRIME_ACTION_TO_FULL_ALNUM     6
#define EFI_PRIME_ACTION_TO_HALF_ALNUM     7
#define EFI_PRIME_ACTION_CONVERT           8
#define EFI_PRIME_ACTION_CANDIDATE_PREV    9
#define EFI_PRIME_ACTION_CANDIDATE_NEXT    10
#define EFI_PRIME_ACTION_COMMIT            11
#define EFI_PRIME_ACTION_CANCEL            12
#define EFI_PRIME_ACTION_SEGMENT_PREV      13
#define EFI_PRIME_ACTION_SEGMENT_NEXT      14
#define EFI_PRIME_ACTION_SEGMENT_SHRINK    15
#define EFI_PRIME_ACTION_SEGMENT_EXPAND    16
#define EFI_PRIME_ACTION_PAGE_PREV         17
#define EFI_PRIME_ACTION_PAGE_NEXT         18
#define EFI_PRIME_ACTION_SELECT_1          19 /* SELECT_1..SELECT_9 are 19..27 */
#define EFI_PRIME_ACTION_SELECT_9          27
#define EFI_PRIME_ACTION_BACKSPACE         28
#define EFI_PRIME_ACTION_DELETE            29
#define EFI_PRIME_ACTION_PUNCT_TOGGLE      30 /* 1.1 */

/* EFI_PRIME_SEGMENT.Status */
#define EFI_PRIME_SEGMENT_INPUT     0 /* raw input (code, kana) */
#define EFI_PRIME_SEGMENT_CONVERTED 1
#define EFI_PRIME_SEGMENT_FOCUSED   2 /* the segment the candidates belong to */

/* EFI_PRIME_STATE.Flags */
#define EFI_PRIME_STATE_ENABLED   0x0001 /* IME on */
#define EFI_PRIME_STATE_COMPOSING 0x0002 /* preedit not empty */
#define EFI_PRIME_STATE_HAS_PUNCT 0x0004 /* 1.1: method supports punctuation switching */
#define EFI_PRIME_STATE_ASCII_PUNCT 0x0008 /* 1.1: context prefers ASCII punctuation */

/* --------------------------------------------------------- structures */

typedef struct {
  UINT32 Size;       /* sizeof (EFI_PRIME_KEY_EVENT) */
  UINT16 Key;        /* EFI_PRIME_KEY_* */
  UINT16 Modifiers;  /* EFI_PRIME_MOD_* */
  UINT32 Code;       /* KEY_CHAR: the key's character, ASCII letters in lower case */
  UINT32 Text;       /* Unicode code point the key types, 0 if none */
  UINT16 Action;     /* EFI_PRIME_ACTION_* */
  UINT16 Flags;      /* EFI_PRIME_KEYF_* */
} EFI_PRIME_KEY_EVENT;

typedef struct {
  UINT32 Size;           /* IN: the caller's sizeof; OUT: bytes filled */
  UINT32 Flags;          /* EFI_PRIME_STATE_* */
  UINT32 Method;         /* current method index or EFI_PRIME_METHOD_NONE */
  UINT32 CandidateCount;
  UINT32 PageSize;
  UINT32 PageStart;      /* index of the first candidate of the current page */
  UINT32 Highlight;      /* index of the highlighted candidate */
  UINT32 SegmentCount;
  UINT32 FocusSegment;
  UINT32 Cursor;         /* caret, byte offset in the preedit */
  UINT32 PreeditLength;  /* bytes */
  UINT32 CommitPending;  /* bytes of committed text not yet taken */
} EFI_PRIME_STATE;

typedef struct {
  UINT32 Offset;  /* from the start of the buffer */
  UINT32 Length;  /* bytes */
} EFI_PRIME_STRING;

/* Header of a list buffer; the entries follow at offset Size. */
typedef struct {
  UINT32 Size;       /* sizeof (EFI_PRIME_LIST) */
  UINT32 Count;      /* entries in this buffer */
  UINT32 EntrySize;  /* distance between entries */
  UINT32 Total;      /* entries in the whole list (candidates: all, not just this page) */
} EFI_PRIME_LIST;

typedef struct {
  EFI_PRIME_STRING Id;         /* "wubi86" (methods/<id>.ini) */
  EFI_PRIME_STRING Name;       /* "五笔86" */
  EFI_PRIME_STRING Language;   /* "zh_CN" */
  EFI_PRIME_STRING Engine;     /* "table", "phonetic", "japanese" */
  EFI_PRIME_STRING Indicator;  /* short status-bar label */
} EFI_PRIME_METHOD_INFO;

typedef struct {
  UINT32 Start;         /* byte offset in the preedit */
  UINT32 Length;        /* bytes */
  UINT32 Status;        /* EFI_PRIME_SEGMENT_* */
  UINT32 ReadingBegin;  /* Japanese: code point range of the segment's reading; */
  UINT32 ReadingEnd;    /* 0, 0 for other methods */
} EFI_PRIME_SEGMENT;

typedef struct {
  EFI_PRIME_STRING Text;
  EFI_PRIME_STRING Comment;  /* hint shown next to it (rest of the code); may be empty */
} EFI_PRIME_CANDIDATE;

/* ---------------------------------------------------------- functions */

/* List the input methods (EFI_PRIME_LIST of EFI_PRIME_METHOD_INFO) in
 * method-next order. Buffer may be NULL to ask for the size. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_ENUM_METHODS)(
  IN EFI_PRIME_PROTOCOL *This,
  IN OUT UINTN *BufferSize,
  OUT VOID *Buffer OPTIONAL
  );

/* New context with the default IME state and the first method that opens. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_CREATE_CONTEXT)(
  IN EFI_PRIME_PROTOCOL *This,
  OUT EFI_PRIME_CONTEXT *Context
  );

/* Discard a context (and any text it holds). */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_DESTROY_CONTEXT)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context
  );

/* Switch method, discarding the composition. A method whose dictionary
 * cannot be opened returns an error and the current method stays. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_SET_METHOD)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN UINT32 Method,
  OUT UINT32 *Result OPTIONAL
  );

/* Turn the IME on or off; turning it off commits the composition as typed. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_SET_ENABLED)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN BOOLEAN Enabled,
  OUT UINT32 *Result OPTIONAL
  );

/* Handle a key (its Action already set by the application's keymap). */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_PROCESS_KEY)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN CONST EFI_PRIME_KEY_EVENT *Key,
  OUT UINT32 *Result OPTIONAL
  );

typedef EFI_STATUS (EFIAPI *EFI_PRIME_GET_STATE)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN OUT EFI_PRIME_STATE *State
  );

/* The preedit text (empty when not composing). */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_GET_PREEDIT)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN OUT UINTN *BufferSize,
  OUT CHAR8 *Buffer OPTIONAL
  );

/* All segments of the preedit (EFI_PRIME_LIST of EFI_PRIME_SEGMENT). */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_GET_SEGMENTS)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN OUT UINTN *BufferSize,
  OUT VOID *Buffer OPTIONAL
  );

/* Candidates First .. First + Count - 1 that exist (EFI_PRIME_LIST of
 * EFI_PRIME_CANDIDATE; Count in the header is the number returned, Total
 * the whole list). Typically First = PageStart, Count = PageSize. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_GET_CANDIDATES)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN UINT32 First,
  IN UINT32 Count,
  IN OUT UINTN *BufferSize,
  OUT VOID *Buffer OPTIONAL
  );

/* Choose candidate Index (absolute). EFI_NOT_FOUND if there is none. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_SELECT_CANDIDATE)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN UINT32 Index,
  OUT UINT32 *Result OPTIONAL
  );

/* Move the highlight to candidate Index (absolute). */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_HIGHLIGHT_CANDIDATE)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN UINT32 Index,
  OUT UINT32 *Result OPTIONAL
  );

/* Grow (Delta > 0) or shrink (< 0) the focused segment. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_RESIZE_SEGMENT)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN INT32 Delta,
  OUT UINT32 *Result OPTIONAL
  );

/* Commit the composition as shown (what the commit action does). */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_COMMIT)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  OUT UINT32 *Result OPTIONAL
  );

/* Discard the composition. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_RESET)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  OUT UINT32 *Result OPTIONAL
  );

/* Copy all pending commit text and remove it from the context. If it does
 * not fit, EFI_BUFFER_TOO_SMALL with the size needed, and the text stays. */
typedef EFI_STATUS (EFIAPI *EFI_PRIME_TAKE_COMMIT)(
  IN EFI_PRIME_PROTOCOL *This,
  IN EFI_PRIME_CONTEXT Context,
  IN OUT UINTN *BufferSize,
  OUT CHAR8 *Buffer OPTIONAL
  );

struct _EFI_PRIME_PROTOCOL {
  UINT32 Revision;  /* EFI_PRIME_PROTOCOL_REVISION */
  UINT32 Size;      /* sizeof (EFI_PRIME_PROTOCOL) of the driver */
  EFI_PRIME_ENUM_METHODS         EnumMethods;
  EFI_PRIME_CREATE_CONTEXT       CreateContext;
  EFI_PRIME_DESTROY_CONTEXT      DestroyContext;
  EFI_PRIME_SET_METHOD           SetMethod;
  EFI_PRIME_SET_ENABLED          SetEnabled;
  EFI_PRIME_PROCESS_KEY          ProcessKey;
  EFI_PRIME_GET_STATE            GetState;
  EFI_PRIME_GET_PREEDIT          GetPreedit;
  EFI_PRIME_GET_SEGMENTS         GetSegments;
  EFI_PRIME_GET_CANDIDATES       GetCandidates;
  EFI_PRIME_SELECT_CANDIDATE     SelectCandidate;
  EFI_PRIME_HIGHLIGHT_CANDIDATE  HighlightCandidate;
  EFI_PRIME_RESIZE_SEGMENT       ResizeSegment;
  EFI_PRIME_COMMIT               Commit;
  EFI_PRIME_RESET                Reset;
  EFI_PRIME_TAKE_COMMIT          TakeCommit;
};

#endif
