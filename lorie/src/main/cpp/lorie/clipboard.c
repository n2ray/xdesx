/* Copyright 2016-2019 Pierre Ossman for Cendio AB
 *
 * This is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This software is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this software; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307,
 * USA.
 */

#pragma clang diagnostic ignored "-Wunknown-pragmas"

#ifdef HAVE_DIX_CONFIG_H
#include <dix-config.h>
#endif

#include <android/log.h>
#include <X11/Xatom.h>
#include <windowstr.h>
#include <selection.h>
#include <propertyst.h>
#include <xacestr.h>

#include "lorie.h"

/* utility functions for text conversion */

static inline size_t lorieConvertLF(const char* src, char *dst, size_t bytes) {
    size_t i = 0, j = 0;
    for (; i < bytes; i++) {
        if (src[i] != '\r')
            dst[j++] = src[i];
        else if (bytes - i < 2 || src[i + 1] != '\n')
            dst[j++] = '\n';
    }
    return j;
}

static inline void lorieLatin1ToUTF8(unsigned char* out, const unsigned char* in) {
    while (*in)
        if (*in < 128)
            *out++ = *in++;
        else
            *out++ = 0xc2 + (*in > 0xbf), *out++ = (*in++ & 0x3f) + 0x80;
}

static inline int lorieCheckUTF8(const unsigned char *utf, size_t size) {
    for (size_t ix = 0; ix < size;) {
        unsigned char c = utf[ix];
        size_t length;

        if (c < 0x80) {
            ix++;
            continue;
        } else if (c >= 0xc2 && c <= 0xdf) {
            length = 2;
        } else if (c >= 0xe0 && c <= 0xef) {
            length = 3;
        } else if (c >= 0xf0 && c <= 0xf4) {
            length = 4;
        } else {
            return 0;
        }

        if (size - ix < length)
            return 0;
        for (size_t j = 1; j < length; j++)
            if ((utf[ix + j] & 0xc0) != 0x80)
                return 0;

        unsigned char second = utf[ix + 1];
        if ((c == 0xe0 && second < 0xa0) ||
            (c == 0xed && second >= 0xa0) ||
            (c == 0xf0 && second < 0x90) ||
            (c == 0xf4 && second >= 0x90))
            return 0;

        ix += length;
    }
    return 1;
}

static size_t lorieUtf8ToUCS4(const char* src, size_t max, unsigned* dst) {
    size_t count, consumed;

    *dst = 0xfffd;

    if (max == 0)
        return 0;

    consumed = 1;

    if ((*src & 0x80) == 0) {
        *dst = *src;
        count = 0;
    } else if ((*src & 0xe0) == 0xc0) {
        *dst = *src & 0x1f;
        count = 1;
    } else if ((*src & 0xf0) == 0xe0) {
        *dst = *src & 0x0f;
        count = 2;
    } else if ((*src & 0xf8) == 0xf0) {
        *dst = *src & 0x07;
        count = 3;
    } else {
        // Invalid sequence, consume all continuation characters
        src++;
        max--;
        while ((max-- > 0) && ((*src++ & 0xc0) == 0x80))
            consumed++;
        return consumed;
    }

    src++;
    max--;

    while (count--) {
        consumed++;

        // Invalid or truncated sequence?
        if ((max == 0) || ((*src & 0xc0) != 0x80)) {
            *dst = 0xfffd;
            return consumed;
        }

        *dst <<= 6;
        *dst |= *src & 0x3f;

        src++;
        max--;
    }

    // UTF-16 surrogate code point?
    if ((*dst >= 0xd800) && (*dst < 0xe000))
        *dst = 0xfffd;

    return consumed;
}

static const char *lorieUtf8ToLatin1(const char *src) {
    size_t sz;

    const char* in;
    size_t in_len;

    // Compute output size
    sz = 0;
    in = src;
    in_len = -1;
    while ((in_len > 0) && (*in != '\0')) {
        size_t len;
        unsigned ucs;

        len = lorieUtf8ToUCS4(in, in_len, &ucs);
        in += len;
        in_len -= len;
        sz++;
    }

    // Reserve space
    size_t capacity;
    if (__builtin_add_overflow(sz, (size_t) 1, &capacity))
        return NULL;
    unsigned char *out = calloc(capacity, 1);
    if (!out)
        return NULL;
    size_t position = 0;

    // And convert
    in = src;
    in_len = 4.294967295E9;
    while ((in_len > 0) && (*in != '\0')) {
        size_t len;
        unsigned ucs;

        len = lorieUtf8ToUCS4(in, in_len, &ucs);
        in += len;
        in_len -= len;

        if (ucs > 0xff)
            out[position++] = '?';
        else
            out[position++] = (unsigned char)ucs;
    }

    return (const char*) out;
}

/* end utility functions */

#define log(prio, ...) __android_log_print(ANDROID_LOG_ ## prio, "LorieNative", __VA_ARGS__)
extern ScreenPtr pScreenPtr;

static int (*origProcSendEvent)(ClientPtr) = NULL;
static int (*origProcConvertSelection)(ClientPtr) = NULL;
static Atom xaTIMESTAMP = 0, xaTEXT = 0, xaCLIPBOARD = 0, xaTARGETS = 0, xaSTRING = 0, xaUTF8_STRING = 0,
            xaINCR = 0, xaImagePng = 0;
static Bool clipboardEnabled = FALSE;

/* What the CLIPBOARD selection holds here.  The type is known before the bytes are: the phone's announce says
 * whether it copied text or an image, so a client that asks for TARGETS first is told the truth. */
static struct {
    char *data;
    size_t len;
    Atom type;          /* xaUTF8_STRING or xaImagePng */
} cache;

/* A copy that does not fit one property crosses in chunks: the owner promises a size (INCR), then writes one chunk
 * each time the reader deletes the previous one, and a zero-length chunk ends it.  Both directions need the property's
 * changes, which is what PropertyStateCallback reports - one transfer each way at a time, and sends per requester. */
#define INCR_CHUNK (64u * 1024)
/* A transfer that never ends must not grow the server without bound; the phone's own limit is the same 64 MB. */
#define INCR_MAX (64u << 20)
/* The pastes in flight together may hold two whole copies - a client that never reads to the end must not be able to
 * keep one allocated per request, and one big paste must not lock the clipboard against the next one. */
#define INCR_INFLIGHT_MAX (2 * INCR_MAX)
/* A chunk is 64 KB and the reader's next delete asks for the next one: a reader that has not come back in this long has
 * gone, and its transfer (and the copy it holds) goes with it. */
#define INCR_IDLE_MS (10 * 1000)

/* An X client's copy being received from it.  A transfer has a number: the next chunk is asked for with a property
 * delete queued behind the change that delivered the last one, and when that delete runs the transfer may be over (its
 * owner lost the selection, the phone copied) while a new transfer uses the same property name - a stale delete must
 * not take the new one's first chunk. */
static struct {
    Atom property;
    Atom target;
    char *data;
    size_t len, capacity;
    CARD32 seq;
} incrReceive;
static CARD32 incrReceiveSeq;

/* This server's copy being served to a client that pastes. */
struct LorieIncrSend {
    ClientPtr client;
    Window requestor;
    Atom property;
    Atom type;
    char *data;
    size_t len, offset;
    Bool pending;       /* a write is on the work queue */
    Bool dead;          /* finished, or the requester is gone: freed by that write */
    OsTimerPtr timer;   /* armed while the requester has a chunk to take: no delete for INCR_IDLE_MS ends it */
    struct LorieIncrSend* next;
};
static struct LorieIncrSend *incrSendHead;

/* The target we asked the selection's owner for, until its answer is taken: what makes a property on the root window
 * ours to read. */
static Atom clipboardRequested = 0;

static int lorieOwnSelection(Atom selection);

struct LorieDataTarget {
    ClientPtr client;
    Atom selection;
    Atom target;
    Atom property;
    Window requestor;
    CARD32 time;
    struct LorieDataTarget* next;
} *lorieDataTargetHead;

/* One phone read serves all simultaneous requests. A late reply must never replace a newer selection. */
static uint32_t phoneSerial;
static OsTimerPtr phoneTimer;

static void finishPhonePastes(Bool available);

static CARD32 phoneTimeout(__unused OsTimerPtr timer, __unused CARD32 now, __unused void *arg) {
    finishPhonePastes(FALSE);
    return 0;
}

void lorieEnableClipboardSync(Bool enable) {
    clipboardEnabled = enable;
}

/* the cache, and what a copy is taken from it */

static void lorieClearCache(void) {
    free(cache.data);
    cache.data = NULL;
    cache.len = 0;
}

/* A copy made in an X client is ours from now on: the phone has it (lorieSendClipboardData), and the selection is held
 * here with the bytes, so the next paste is answered by this X server itself. Waiting for the phone to announce the
 * change back would put four processes, a binder call and the app's foreground state between a copy and its paste; a
 * client that pastes does not wait that long, and the gate read an empty selection for it. */
static void lorieAdoptClipboard(char *data, size_t len, Atom type) {
    lorieClearCache();
    cache.data = data;
    cache.len = len;
    cache.type = type;

    if (lorieOwnSelection(xaCLIPBOARD) != Success)
        log(ERROR, "Could not take the CLIPBOARD selection over");
}

/* Text from either side, in the one form both keep: LF line ends and UTF-8.  An old Latin-1 copy (the STRING target)
 * is widened on the way. */
static void lorieTakeText(const void *bytes, size_t size, Bool latin1) {
    size_t len, capacity;
    char *text;

    if (__builtin_add_overflow(size, (size_t) 1, &capacity) || !(text = malloc(capacity)))
        return lorieSendClipboardData("", 0);
    len = lorieConvertLF(bytes, text, size);
    text[len] = 0;

    if (latin1) {
        size_t utf8Capacity;
        char *utf8;

        if (__builtin_mul_overflow(len, (size_t) 2, &utf8Capacity) ||
            __builtin_add_overflow(utf8Capacity, (size_t) 1, &utf8Capacity) || !(utf8 = calloc(utf8Capacity, 1))) {
            free(text);
            return lorieSendClipboardData("", 0);
        }
        lorieLatin1ToUTF8((unsigned char*) utf8, (unsigned char*) text);
        free(text);
        text = utf8;
        len = strlen(utf8);
    } else if (!lorieCheckUTF8((const unsigned char*) text, len)) {
        dprintf(2, "Invalid UTF-8 sequence in clipboard\n");
        free(text);
        return lorieSendClipboardData("", 0);
    }

    log(DEBUG, "Sending clipboard to clients (%zu bytes)\n", len);
    lorieSendClipboardData(text, len);
    lorieAdoptClipboard(text, len, xaUTF8_STRING);      /* the cache owns text now */
}

/* The phone's clipboard can not take an image: Android wants a content URI for one, and this app has no provider in
 * front of what an X client copies (see the round's report).  X clients still get it, from the cache. */
static void lorieTakeImage(const void *bytes, size_t size) {
    size_t capacity;
    char *png;

    if (__builtin_add_overflow(size, (size_t) 1, &capacity) || !(png = malloc(capacity)))
        return;
    memcpy(png, bytes, size);
    png[size] = 0;
    lorieAdoptClipboard(png, size, xaImagePng);
}

/* functions related to clipboard receiving */

static void lorieSelectionRequest(Atom selection, Atom target) {
    Selection *pSel;

    if (clipboardEnabled && dixLookupSelection(&pSel, selection, serverClient, DixGetAttrAccess) == Success) {
        xEvent event = {0};
        event.u.u.type = SelectionRequest;
        event.u.selectionRequest.owner = pSel->window;
        event.u.selectionRequest.time = currentTime.milliseconds;
        event.u.selectionRequest.requestor = pScreenPtr->root->drawable.id;
        event.u.selectionRequest.selection = selection;
        event.u.selectionRequest.target = target;
        event.u.selectionRequest.property = target;
        clipboardRequested = target;    /* the request whose answer is taken, and nothing else's (lorieProcSendEvent) */
        WriteEventsToClient(pSel->client, 1, &event);
    }
}

static Bool lorieHasAtom(Atom atom, const Atom list[], size_t size) {
    for (size_t i = 0; i < size; i++)
        if (list[i] == atom)
            return TRUE;

    return FALSE;
}

/* The bytes a target of the cache is made of, and the type they are served with: text as it is or narrowed to Latin-1
 * for the old STRING target, an image untouched.  bytes->latin1, when set, belongs to the caller. */
struct LorieBytes {
    const char *data;
    size_t len;
    Atom type;
    char *latin1;
};

static Bool lorieCacheBytes(Atom target, struct LorieBytes *bytes) {
    memset(bytes, 0, sizeof(*bytes));
    if (!cache.data)
        return FALSE;

    if (target == xaImagePng) {
        if (cache.type != xaImagePng)
            return FALSE;
        bytes->data = cache.data;
        bytes->len = cache.len;
        bytes->type = xaImagePng;
        return TRUE;
    }

    if (cache.type != xaUTF8_STRING)
        return FALSE;

    bytes->data = cache.data;
    bytes->len = cache.len;
    bytes->type = xaUTF8_STRING;

    if (target == xaSTRING || target == xaTEXT) {
        char *latin1 = (char*) lorieUtf8ToLatin1(cache.data);
        if (!latin1)
            return FALSE;
        bytes->data = bytes->latin1 = latin1;
        bytes->len = strlen(latin1);
        bytes->type = xaSTRING;
    }

    return TRUE;
}

static void lorieIncrSendUnlink(struct LorieIncrSend *send) {
    struct LorieIncrSend **link = &incrSendHead;

    while (*link && *link != send)
        link = &(*link)->next;
    if (*link)
        *link = send->next;

    if (send->timer) {
        TimerFree(send->timer);
        send->timer = NULL;
    }
    free(send->data);
    free(send);
}

/* Takes a transfer out: at once when none of it is queued, else the write that is queued frees it - it must not run
 * into a transfer that has been freed under it. */
static void lorieIncrSendDrop(struct LorieIncrSend *send) {
    send->dead = TRUE;
    if (!send->pending)
        lorieIncrSendUnlink(send);
}

/* The requester has its chunk and has not come back for the next one: the transfer is over. */
static CARD32 lorieIncrSendTimeout(__unused OsTimerPtr timer, __unused CARD32 now, void *arg) {
    struct LorieIncrSend *send = (struct LorieIncrSend*) arg;

    log(DEBUG, "Paste of %zu bytes stopped at %zu: no chunk was taken for %d s", send->len, send->offset,
        INCR_IDLE_MS / 1000);
    lorieIncrSendDrop(send);    /* frees the timer that fired, as this callback must */
    return 0;
}

/* One client asking twice for the same property would have two transfers writing it: the older one goes, so a paste
 * that is asked again restarts instead of interleaving with itself. */
static void lorieIncrSendCancel(Window requestor, Atom property) {
    struct LorieIncrSend *send, *next;

    for (send = incrSendHead; send; send = next) {
        next = send->next;
        if (send->requestor == requestor && send->property == property)
            lorieIncrSendDrop(send);
    }
}

/* What the transfers in flight hold together: refused over INCR_INFLIGHT_MAX, see there. */
static size_t lorieIncrSendInFlight(void) {
    struct LorieIncrSend *send;
    size_t total = 0;

    for (send = incrSendHead; send; send = send->next)
        total += send->len;
    return total;
}

/* The requester takes a chunk by deleting the property, so the next one is written from the work queue: deleting is
 * how a reader that reads with GetProperty(delete) asks, and that call frees the property after our callback returns -
 * a write made from inside it would land in the property it is about to free. */
static Bool lorieIncrSendWork(__unused ClientPtr client, void *closure) {
    struct LorieIncrSend *send = (struct LorieIncrSend*) closure;
    WindowPtr pWin;
    size_t size;

    send->pending = FALSE;

    if (!send->dead) {
        size = send->len - send->offset;
        if (size > INCR_CHUNK)
            size = INCR_CHUNK;

        if (dixLookupWindow(&pWin, send->requestor, serverClient, DixSetPropAccess) != Success ||
            dixChangeWindowProperty(serverClient, pWin, send->property, send->type, 8, PropModeReplace, size,
                                    send->data + send->offset, TRUE) != Success)
            send->dead = TRUE;
        else if (size > 0) {
            send->offset += size;
            /* The requester now has a chunk: it has INCR_IDLE_MS to take it, or the transfer goes (lorieIncrSendTimeout) */
            send->timer = TimerSet(NULL, 0, INCR_IDLE_MS, lorieIncrSendTimeout, send);
            if (send->timer) return TRUE;
        } else
            send->dead = TRUE;  /* the empty property ended the transfer */
    }

    lorieIncrSendUnlink(send);
    return TRUE;
}

static void lorieIncrSendQueue(struct LorieIncrSend *send) {
    if (send->pending)
        return;
    if (!QueueWorkProc(lorieIncrSendWork, NULL, send)) {
        send->dead = TRUE;      /* no work slot: this transfer can not go on, and nothing is queued to free it */
        lorieIncrSendUnlink(send);
        return;
    }
    send->pending = TRUE;
}

/* The reader of an INCR transfer must delete the property, and a property must not be deleted from inside the change
 * that delivered it: the work queue runs it before the server next waits. */
struct LoriePendingDelete {
    Atom property;
    CARD32 seq;
};

static void lorieIncrReceiveFree(void);

static Bool lorieDeletePropertyWork(__unused ClientPtr client, void *closure) {
    struct LoriePendingDelete *pending = (struct LoriePendingDelete*) closure;

    if (pending->seq == incrReceive.seq)    /* still the transfer it was queued for */
        DeleteProperty(serverClient, pScreenPtr->root, pending->property);
    free(pending);
    return TRUE;
}

static void lorieDeleteProperty(Atom property) {
    struct LoriePendingDelete *pending = calloc(1, sizeof(*pending));

    if (!pending)
        return lorieIncrReceiveFree();      /* the next chunk can not be asked for: this copy ends here */
    pending->property = property;
    pending->seq = incrReceive.seq;
    if (!QueueWorkProc(lorieDeletePropertyWork, NULL, pending)) {
        free(pending);
        lorieIncrReceiveFree();
    }
}

static void lorieIncrReceiveFree(void) {
    free(incrReceive.data);
    memset(&incrReceive, 0, sizeof(incrReceive));
    incrReceiveSeq++;                       /* a delete queued for this transfer finds another number now */
    clipboardRequested = 0;
}

static void lorieIncrReceiveDone(void) {
    Atom target = incrReceive.target;
    char *data = incrReceive.data;
    size_t len = incrReceive.len;

    incrReceive.data = NULL;
    lorieIncrReceiveFree();

    if (target == xaImagePng)
        lorieTakeImage(data, len);
    else
        lorieTakeText(data, len, target != xaUTF8_STRING);
    free(data);
}

/* One chunk of an X client's copy: the bytes are taken out here, and deleting the property is what asks the owner for
 * the next chunk.  A zero-length chunk is the end. */
static void lorieIncrReceiveChunk(PropertyPtr prop) {
    Bool done = prop->size == 0;

    if (prop->format != 8 || incrReceive.len + prop->size > INCR_MAX)
        return lorieIncrReceiveFree();      /* not this protocol, or more than the phone can take */

    if (prop->size) {
        size_t capacity = incrReceive.capacity ? incrReceive.capacity : INCR_CHUNK;
        char *grown;

        while (capacity < incrReceive.len + prop->size)
            capacity *= 2;
        if (capacity > incrReceive.capacity) {
            if (!(grown = realloc(incrReceive.data, capacity)))
                return lorieIncrReceiveFree();
            incrReceive.data = grown;
            incrReceive.capacity = capacity;
        }
        memcpy(incrReceive.data + incrReceive.len, prop->data, prop->size);
        incrReceive.len += prop->size;
    }

    if (done)
        lorieIncrReceiveDone();
    else
        lorieDeleteProperty(prop->propertyName);
}

/* The owner answered a large copy with the size instead of the bytes: ask for the first chunk, and keep what follows. */
static void lorieIncrReceiveStart(Atom property) {
    Atom target = clipboardRequested;

    lorieIncrReceiveFree();             /* clears clipboardRequested too, and the chunks are matched by it */
    clipboardRequested = target;
    incrReceive.property = property;
    incrReceive.target = target;
    incrReceive.seq = ++incrReceiveSeq;
    lorieDeleteProperty(property);
}

static void loriePropertyChanged(__unused CallbackListPtr *callbacks, __unused void *data, void *args) {
    PropertyStateRec *rec = (PropertyStateRec*) args;
    struct LorieIncrSend *send;

    if (rec->state == PropertyDelete) {
        for (send = incrSendHead; send; send = send->next)
            if (send->requestor == rec->win->drawable.id && send->property == rec->prop->propertyName) {
                if (send->timer) {      /* the requester took its chunk: the transfer is not stalled */
                    TimerFree(send->timer);
                    send->timer = NULL;
                }
                lorieIncrSendQueue(send);
                return;
            }
        return;
    }

    /* An X client answered our ConvertSelection on the root window: either the bytes themselves, which the
     * SelectionNotify that follows reads, or the promise of them. */
    if (rec->win != pScreenPtr->root || !clipboardRequested || rec->prop->propertyName != clipboardRequested)
        return;

    if (rec->prop->type == xaINCR)
        lorieIncrReceiveStart(rec->prop->propertyName);
    else if (incrReceive.property == rec->prop->propertyName)
        lorieIncrReceiveChunk(rec->prop);
}

static void lorieHandleSelection(Atom target) {
    PropertyPtr prop;
    if (target != xaTARGETS && target != xaSTRING && target != xaUTF8_STRING && target != xaImagePng)
        return;

    if (dixLookupProperty(&prop, pScreenPtr->root, target, serverClient, DixReadAccess) != Success)
        return;

    log(DEBUG, "Selection notification for CLIPBOARD (target %s, type %s)\n", NameForAtom(target), NameForAtom(prop->type));

    if (target == xaTARGETS && prop->type == XA_ATOM && prop->format == 32) {
        /* Text first: an editor's copy offers it beside its image and the phone keeps text best */
        if (lorieHasAtom(xaUTF8_STRING, (const Atom*)prop->data, prop->size))
            lorieSelectionRequest(xaCLIPBOARD, xaUTF8_STRING);
        else if (lorieHasAtom(xaSTRING, (const Atom*)prop->data, prop->size))
            lorieSelectionRequest(xaCLIPBOARD, xaSTRING);
        else if (lorieHasAtom(xaImagePng, (const Atom*)prop->data, prop->size))
            lorieSelectionRequest(xaCLIPBOARD, xaImagePng);
        return;
    }

    if (prop->type == xaINCR) {
        /* The owner named a size instead of the bytes.  loriePropertyChanged() is where that transfer runs; this is
         * the guard for one it could not take over. */
        return;
    }

    clipboardRequested = 0;

    if (target == xaImagePng) {
        if (prop->type == xaImagePng && prop->format == 8)
            lorieTakeImage(prop->data, prop->size);
        else
            lorieSendClipboardData("", 0);
    } else if (prop->format == 8 && (prop->type == xaSTRING || prop->type == xaUTF8_STRING)) {
        /* The type can differ from the target: a client that answers STRING for UTF8_STRING means Latin-1 */
        lorieTakeText(prop->data, prop->size, prop->type == xaSTRING);
    } else
        lorieSendClipboardData("", 0);
}

static int lorieProcSendEvent(ClientPtr client) {
    REQUEST(xSendEventReq)
    REQUEST_SIZE_MATCH(xSendEventReq);
    __typeof__(stuff->event.u.selectionNotify)* e = &stuff->event.u.selectionNotify;

    if (clipboardEnabled && e->requestor == pScreenPtr->root->drawable.id &&
        stuff->event.u.u.type == SelectionNotify && e->selection == xaCLIPBOARD && e->target == e->property &&
        e->target == clipboardRequested)    /* the answer to the request we wait for, not a late one for another */
        lorieHandleSelection(e->target);

    return origProcSendEvent(client);
}

static void lorieSelectionCallback(__unused CallbackListPtr *callbacks, __unused void * data, void * args) {
    SelectionInfoRec *info = (SelectionInfoRec *) args;

    if (info->selection->selection == xaCLIPBOARD && info->selection->client != serverClient) {
        /* What was crossing was the owner before this one's: it is not this copy, and its queued deletes are stale */
        finishPhonePastes(FALSE);
        lorieIncrReceiveFree();
        if (clipboardEnabled && info->kind == SelectionSetOwner && info->selection->client)
            lorieSelectionRequest(xaCLIPBOARD, xaTARGETS);
    }
}

/* end functions related to clipboard receiving */

/* functions related to clipboard announcing and sending */

/* Write one target of the cache onto the requester's window.  Above one chunk the requester is told the size and
 * fetches the bytes chunk by chunk (lorieIncrSendWork), which is the only form a large copy travels in. */
static int lorieServeCache(ClientPtr client, WindowPtr pWin, Atom target, Atom property, Window requestor) {
    struct LorieBytes bytes;
    struct LorieIncrSend *send;
    int rc;

    if (!lorieCacheBytes(target, &bytes))
        return BadMatch;

    if (bytes.len > INCR_CHUNK) {
        CARD32 total;

        if (lorieIncrSendInFlight() + bytes.len > INCR_INFLIGHT_MAX) {
            rc = BadAlloc;              /* the pastes in flight already hold a whole copy (INCR_INFLIGHT_MAX) */
            goto out;
        }
        if (!(send = calloc(1, sizeof(*send))) || !(send->data = malloc(bytes.len))) {
            free(send);
            rc = BadAlloc;
            goto out;
        }
        memcpy(send->data, bytes.data, bytes.len);
        send->len = bytes.len;
        send->client = client;
        send->requestor = requestor;
        send->property = property;
        send->type = bytes.type;
        /* The INCR announcement itself can be the last property the requester ever sees. */
        send->timer = TimerSet(NULL, 0, INCR_IDLE_MS, lorieIncrSendTimeout, send);
        if (!send->timer) {
            free(send->data);
            free(send);
            rc = BadAlloc;
            goto out;
        }
        send->next = incrSendHead;
        incrSendHead = send;

        total = (CARD32) bytes.len;     /* what the requester is promised; exactly this is sent */
        rc = dixChangeWindowProperty(serverClient, pWin, property, xaINCR, 32, PropModeReplace, 1, &total, TRUE);
        if (rc != Success) {
            send->dead = TRUE;          /* the transfer is what frees it */
            lorieIncrSendQueue(send);
        }
    } else
        rc = dixChangeWindowProperty(serverClient, pWin, property, bytes.type, 8, PropModeReplace, bytes.len,
                                     bytes.data, TRUE);

out:
    free(bytes.latin1);
    return rc;
}

static int lorieConvertSelection(ClientPtr client, Atom selection, Atom target, Atom property, Window requestor, CARD32 time) {
    Selection *pSel;
    WindowPtr pWin;
    int rc;

    Atom realProperty;

    xEvent event;

    log(DEBUG, "Selection request for %s (type %s)",
        NameForAtom(selection), NameForAtom(target));

    rc = dixLookupSelection(&pSel, selection, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    /* We do not validate the time argument because neither does
     * dix/selection.c and some clients (e.g. Qt) relies on this */

    rc = dixLookupWindow(&pWin, requestor, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    if (property != None)
        realProperty = property;
    else
        realProperty = target;

    /* Even a small result or TARGETS can reuse a previous INCR property. */
    lorieIncrSendCancel(requestor, realProperty);

    /* FIXME: MULTIPLE target */

    if (target == xaTARGETS) {
        Atom targets[6];
        size_t count = 0;

        targets[count++] = xaTARGETS;
        targets[count++] = xaTIMESTAMP;
        if (cache.type == xaImagePng)
            targets[count++] = xaImagePng;
        else {
            targets[count++] = xaSTRING;
            targets[count++] = xaTEXT;
            targets[count++] = xaUTF8_STRING;
        }

        rc = dixChangeWindowProperty(serverClient, pWin, realProperty,
                                     XA_ATOM, 32, PropModeReplace, count, targets, TRUE);
        if (rc != Success)
            return rc;
    } else if (target == xaTIMESTAMP) {
        rc = dixChangeWindowProperty(serverClient, pWin, realProperty,
                                     XA_INTEGER, 32, PropModeReplace, 1,
                                     &pSel->lastTimeChanged.milliseconds,
                                     TRUE);
        if (rc != Success)
            return rc;
    } else if (cache.data == NULL) {
        struct LorieDataTarget* ldt;

        if ((target != xaSTRING) && (target != xaTEXT) &&
            (target != xaUTF8_STRING) && (target != xaImagePng))
            return BadMatch;

        ldt = calloc(1, sizeof(struct LorieDataTarget));
        if (ldt == NULL)
            return BadAlloc;

        ldt->client = client;
        ldt->selection = selection;
        ldt->target = target;
        ldt->property = property;
        ldt->requestor = requestor;
        ldt->time = time;

        if (!lorieDataTargetHead) {
            phoneTimer = TimerSet(NULL, 0, INCR_IDLE_MS, phoneTimeout, NULL);
            if (!phoneTimer) {
                free(ldt);
                return BadAlloc;
            }
            lorieRequestClipboard(++phoneSerial);
        }
        ldt->next = lorieDataTargetHead;
        lorieDataTargetHead = ldt;

        return Success;
    } else {
        rc = lorieServeCache(client, pWin, target, realProperty, requestor);
        if (rc != Success)
            return rc;
    }

    event.u.u.type = SelectionNotify;
    event.u.selectionNotify.time = time;
    event.u.selectionNotify.requestor = requestor;
    event.u.selectionNotify.selection = selection;
    event.u.selectionNotify.target = target;
    event.u.selectionNotify.property = realProperty;
    WriteEventsToClient(client, 1, &event);
    return Success;
}

static int lorieProcConvertSelection(ClientPtr client) {
    Bool paramsOkay;
    WindowPtr pWin;
    Selection *pSel;
    int rc;

    REQUEST(xConvertSelectionReq)
    REQUEST_SIZE_MATCH(xConvertSelectionReq);

    rc = dixLookupWindow(&pWin, stuff->requestor, client, DixSetAttrAccess);
    if (rc != Success)
        return rc;

    paramsOkay = ValidAtom(stuff->selection) && ValidAtom(stuff->target);
    paramsOkay &= (stuff->property == None) || ValidAtom(stuff->property);
    if (!paramsOkay) {
        client->errorValue = stuff->property;
        return BadAtom;
    }

    /* Do we own this selection? */
    rc = dixLookupSelection(&pSel, stuff->selection, client, DixReadAccess);
    if (rc == Success && pSel->client == serverClient && pSel->window == pScreenPtr->root->drawable.id) {
        /* A copy that is not here yet is asked of the phone, and answered when it arrives (lorieDataTargetHead) */
        rc = lorieConvertSelection(client, stuff->selection,
                                   stuff->target, stuff->property,
                                   stuff->requestor, stuff->time);
        if (rc != Success) {
            xEvent event;

            memset(&event, 0, sizeof(xEvent));
            event.u.u.type = SelectionNotify;
            event.u.selectionNotify.time = stuff->time;
            event.u.selectionNotify.requestor = stuff->requestor;
            event.u.selectionNotify.selection = stuff->selection;
            event.u.selectionNotify.target = stuff->target;
            event.u.selectionNotify.property = None;
            WriteEventsToClient(client, 1, &event);
        }

        return Success;
    }

    return origProcConvertSelection(client);
}

static int lorieOwnSelection(Atom selection) {
    Selection *pSel;
    int rc;

    SelectionInfoRec info;

    rc = dixLookupSelection(&pSel, selection, serverClient, DixSetAttrAccess);
    if (rc == Success) {
        if (pSel->client && (pSel->client != serverClient)) {
            xEvent event = {
                    .u.selectionClear.time = currentTime.milliseconds,
                    .u.selectionClear.window = pSel->window,
                    .u.selectionClear.atom = pSel->selection
            };
            event.u.u.type = SelectionClear;
            WriteEventsToClient(pSel->client, 1, &event);
        }
    } else if (rc == BadMatch) {
        pSel = dixAllocateObjectWithPrivates(Selection, PRIVATE_SELECTION);
        if (!pSel)
            return BadAlloc;

        pSel->selection = selection;

        rc = XaceHookSelectionAccess(serverClient, &pSel, DixCreateAccess | DixSetAttrAccess);
        if (rc != Success) {
            free(pSel);
            return rc;
        }

        pSel->next = CurrentSelections;
        CurrentSelections = pSel;
    }
    else
        return rc;

    pSel->lastTimeChanged = currentTime;
    pSel->window = pScreenPtr->root->drawable.id;
    pSel->pWin = pScreenPtr->root;
    pSel->client = serverClient;

    log(DEBUG, "Grabbed %s selection", NameForAtom(selection));

    info.selection = pSel;
    info.client = serverClient;
    info.kind = SelectionSetOwner;
    CallCallbacks(&SelectionCallback, &info);

    return Success;
}

void lorieHandleClipboardAnnounce(uint32_t mime) {
    finishPhonePastes(FALSE);
    lorieClearCache();
    lorieIncrReceiveFree();         /* a copy of the older one that was still crossing is not this one */
    /* What the phone holds is known already, so a client that asks for TARGETS before the bytes are read is answered
     * with the right target instead of one the copy can not become */
    cache.type = mime == LORIE_CLIPBOARD_PNG ? xaImagePng : xaUTF8_STRING;

    int rc;

    log(DEBUG, "Remote clipboard announced, grabbing local ownership");

    rc = lorieOwnSelection(xaCLIPBOARD);
    if (rc != Success)
        log(ERROR, "Could not set CLIPBOARD selection");
}

static void finishPhonePastes(Bool available) {
    if (phoneTimer) {
        TimerFree(phoneTimer);
        phoneTimer = NULL;
    }
    while (lorieDataTargetHead) {
        struct LorieDataTarget *t = lorieDataTargetHead;
        lorieDataTargetHead = t->next;
        if (!available || lorieConvertSelection(t->client, t->selection, t->target, t->property,
                                                 t->requestor, t->time) != Success) {
            xEvent event = {0};
            event.u.u.type = SelectionNotify;
            event.u.selectionNotify.time = t->time;
            event.u.selectionNotify.requestor = t->requestor;
            event.u.selectionNotify.selection = t->selection;
            event.u.selectionNotify.target = t->target;
            event.u.selectionNotify.property = None;
            WriteEventsToClient(t->client, 1, &event);
        }
        free(t);
    }
}

void lorieHandleClipboardData(const char* data, size_t len, uint32_t mime, uint32_t serial) {
    if (!lorieDataTargetHead || serial != phoneSerial)
        return;

    if (!clipboardEnabled || cache.data) {
        finishPhonePastes(FALSE);
        return;
    }
    /* Only serve this batch. Never re-enter the cache-miss path on allocation failure. */
    cache.data = malloc(len + 1);
    if (!cache.data) {
        finishPhonePastes(FALSE);
        return;
    }
    memcpy(cache.data, data, len);
    cache.data[len] = 0;
    cache.len = len;
    cache.type = mime == LORIE_CLIPBOARD_PNG ? xaImagePng : xaUTF8_STRING;
    finishPhonePastes(TRUE);

    /* The phone's copy is read again for every paste: a newer copy there is not always announced (no focus change, a
     * listener the system does not call), and a kept one would paste the older text instead */
    lorieClearCache();
}

/* end functions related to clipboard announcing and sending */

static void lorieClientStateCallback(__unused CallbackListPtr *callbacks, __unused void *data, void *args) {
    ClientPtr client = ((NewClientInfoRec *) args)->client;
    struct LorieIncrSend *send, *next;
    if (client->clientState != ClientStateGone)
        return;

    struct LorieDataTarget **link = &lorieDataTargetHead;
    while (*link) {
        struct LorieDataTarget *target = *link;
        if (target->client == client) {
            *link = target->next;
            free(target);
        } else {
            link = &target->next;
        }
    }

    if (!lorieDataTargetHead) finishPhonePastes(FALSE);

    /* A paste in flight to a client that is gone: the work that would write its next chunk is what frees it */
    for (send = incrSendHead; send; send = next) {
        next = send->next;
        if (send->client == client)
            lorieIncrSendDrop(send);
    }
}

void lorieInitClipboard(void) {
#define ATOM(name) xa##name = MakeAtom(#name, strlen(#name), TRUE)
    ATOM(TIMESTAMP); ATOM(TEXT); ATOM(CLIPBOARD); ATOM(TARGETS); ATOM(STRING); ATOM(UTF8_STRING);
#undef ATOM
    xaINCR = MakeAtom("INCR", 4, TRUE);
    xaImagePng = MakeAtom("image/png", 9, TRUE);

    cache.type = xaUTF8_STRING;     /* nothing is known yet: text is what a copy most likely is */

    if (!origProcConvertSelection) {
        origProcConvertSelection = ProcVector[X_ConvertSelection];
        ProcVector[X_ConvertSelection] = lorieProcConvertSelection;
    }

    if (!origProcSendEvent) {
        origProcSendEvent = ProcVector[X_SendEvent];
        ProcVector[X_SendEvent] = lorieProcSendEvent;
    }

    if (!AddCallback(&SelectionCallback, lorieSelectionCallback, NULL))
        FatalError("Adding SelectionCallback failed\n");
    if (!AddCallback(&ClientStateCallback, lorieClientStateCallback, NULL))
        FatalError("Adding ClientStateCallback failed\n");
    if (!AddCallback(&PropertyStateCallback, loriePropertyChanged, NULL))
        FatalError("Adding PropertyStateCallback failed\n");
}
