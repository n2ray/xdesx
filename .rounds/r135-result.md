# Round 135 — X11 clipboard: INCR + images (audit step 3)

Branch `stream/x11clip`, worktree `/Volumes/T2/Projects/xdesx-wt/s-x11clip`. Read: `r119-x11-audit-report.md`
§1.5 and §5 step 3, `stream-rules.md`, and `git log -p -- lorie/src/main/cpp/lorie/clipboard.c` (r82's adoption of X
copies is intact: `lorieAdoptClipboard` is still the one place a copy is taken over, and it now takes the length and
the type with the bytes).

No phone, no adb. Nothing pushed.

## Commits

1. `f8bfa089 clipboard: a copy larger than one property crosses in chunks, and an image crosses as image/png`
   (`lorie/clipboard.c`, `lorie/lorie.h`, `lorie/cmdentrypoint.cpp`) — the X server side.
2. `ada8a129 clipboard: an Android copy of an image reaches X clients as image/png`
   (`lorie/activity.cpp`, `LorieView.java`) — the app side: an image is read from its content URI and sent as PNG,
   and the announce says whether the phone's copy is text or an image.
3. `b0f53189 check: the clipboard area` (`linux/check/clipboard-check.sh`, `linux/check/all.sh`).
4. `68ae9278`, `5eb4ffd3` — what the negative control below taught the check (the server's list is the one with
   `TIMESTAMP`; each item says only what it can; a blocking `xclip` cannot hang the gate).
5. `c69ce65c check: the README lists the clipboard area` (`linux/check/README.md`).
6. `91598cba report: round 135` (this file).

## What the change is

**INCR, both directions, one mechanism.** A copy bigger than one property crosses as: the owner names a size (a
property of type `INCR`), the reader deletes the property, the owner writes a chunk per delete, and a zero-length
chunk ends it. The X server both reads that (an X client's copy, which it takes over as r82 made it do) and writes it
(a paste of what the phone sent). Both are driven by `PropertyStateCallback` — the property changes the server
already reports for every window — so no polling and no fake client.

Two things the code has to get right, and does:

* **Nothing is deleted or written from inside the callback that reports it.** A reader that reads with
  `GetProperty(delete=True)` (xclip does) has its property freed by `ProcGetProperty` *after* the change callback
  returns; a chunk written from inside that callback would land in the property about to be freed, and both sides
  would wait forever. Chunk writes and property deletes are queued (`QueueWorkProc`), which runs before the server
  next blocks.
* **The bytes a paste serves are a snapshot.** A transfer in flight holds its own copy, so a second copy arriving
  mid-transfer cannot change what the first paste gets.

Chunk size 64 KB (`INCR_CHUNK`); a receive stops at 64 MB (`INCR_MAX`), the same limit the app's side of the socket
already had. Text is validated as UTF-8 and converted for line ends *after* the last chunk is in, because a chunk
boundary can fall inside a multi-byte character.

**Images.** The cache holds a type with the bytes: `UTF8_STRING` or `image/png`.
* Android → X: the app reads the clipboard image (a screenshot is passed through as PNG; a photo is decoded and
  re-encoded once, since X clients are only offered `image/png`), sends the bytes with the mime, and the server offers
  `image/png` in TARGETS and serves it (in chunks if it is big).
* The announce carries the mime, so a client asking TARGETS *before* the bytes are read is answered with the right
  type instead of being offered text for an image.
* X → Android (an X client's `image/png` copy): **not done on the Android side.** The X side keeps it and serves it to
  X clients (a paste inside the desktop works), but it is not sent to the phone. Android needs a content URI for an
  image on the clipboard, and that means a provider that serves the file: this app's `XdesxFiles` DocumentsProvider
  serves only the folder shared with the guest, so the app would have to write the PNG into that folder (visible to
  the guest, and to the user) and put `content://<applicationId>.files/shared/<name>` on the clipboard, relying on
  Android's URI grant to the pasting app. That is a product decision plus a device test, not a one-line addition, so
  this round does not guess it. Everything the server side needs is in place (`lorieTakeImage` already caches an X
  client's image/png with its type).
* A paste that asks for the type the selection does not hold is refused (`BadMatch` → `SelectionNotify(None)`), so an
  image copy does not hand bytes to a text paste, or the other way round.

**`text/uri-list`: left out.** Neither side can use the other's names: the guest's paths mean nothing to Android, and
Android's `content://` URIs mean nothing to an X client. A bridge would have to move the file itself, which is Xdnd's
job (r119 §1.6), not a clipboard target's.

Deleted along the way: `strlen()` on clipboard text (length now travels with the data), the duplicate property-size
arithmetic in the text paths, and the `data == NULL` special case in `lorieConvertSelection` (it reads the cache,
which is what the parameter was standing in for).

## What is verified, and how

1. **Java compiles** (`:lorie:compileDebugJavaWithJavac`, JDK 21, SDK/NDK 29): BUILD SUCCESSFUL.
2. **The three changed native units compile with the real toolchain and flags**: `clipboard.c`,
   `cmdentrypoint.cpp`, `activity.cpp` were built by the generated `build.ninja` with
   `aarch64-none-linux-android30` and the project's `-Wall -Werror=…` set — clean, no new warnings (the two warning
   blocks in `activity.cpp`/`cmdentrypoint.cpp` are pre-existing `%llu`-vs-`uint64_t` ones on untouched lines).
3. **Lab test of both state machines against a real X server and a real, independent INCR implementation** (Lima
   `mesa2604`, Xvfb `:97`, xclip 0.13 unpacked into `~/r135/root` — no system install). A twin client
   (`~/r135/work/twin.c`) runs *the algorithm clipboard.c implements* — requestor root or a window, delete-to-ask,
   64 KB chunks, zero-length terminator — and xclip is on the other side:

   ```
   a) an X client copies 2 MB of text; the reader is the server's algorithm     PASS  2097152 bytes identical
   b) the server's algorithm owns; a real client pastes 2 MB                    PASS  2097152 bytes identical
   c) an X client copies an image/png (1.4 MB); the server's algorithm reads    PASS  1471213 bytes identical
   d) the server's algorithm owns an image/png; a real client pastes it         PASS  1471213 bytes identical
   e) small copies stay in one property, both ways                              PASS  identical
   6 passed, 0 failed
   ```

   Read against xclip's source: it writes the INCR marker as a *zero-item* property (the server writes one item with
   the size), selects `PropertyChangeMask` on the requestor window, and its reader deletes the property after every
   chunk and stops on a zero-length one — the same sequence the server implements, so both ends were exercised in
   the form they really use (`~/r135/work/lab.sh`).
4. **Negative control of the new check** (`bash linux/check/clipboard-check.sh` on Xvfb with xclip and no bridge):
   the bridge-specific lines FAIL ("the server did not take the copy over", "TARGETS is not the server's list",
   "image/png is offered, but not by the server") while the plain "the bytes went round" lines PASS — the check
   measures the server and not xclip, and it does not hang.

## Not verified here

* **The full native build/link does not complete on this Mac**, and it is the environment, not this round:
  * `recipes/glamor.cmake` copies libepoxy's `gen_dispatch.py` and *un-patches* it with
    `patch -R --dry-run`, and `CMakeLists.txt:target_apply_patch` probes with `patch -R --dry-run` too. Apple's
    `patch(1)` asks "Ignore -R? [y]" on `/dev/tty` and answers **yes**, where GNU patch (CI) refuses; so on macOS the
    recipes "un-patch" files that were never patched (`.rej` files all over the submodules) and the configure dies
    with "glamor: generating libepoxy's gl sources failed". I ran the object-level compiles above to get past it and
   then restored every submodule (`git -C <submodule> checkout -- .`, no submodule pointer changed).
  * The xkbcomp target also hits `locale.h: unknown type name 'locale_t'` while compiling libx11 sources — a
    consequence of the same half-applied patches in my run (libx11 had `Xrm.c.rej`), on a target this round does not
    touch.
  * Claude builds in CI; this is a local-toolchain limitation worth writing into `stream-rules.md` one day: **the
    recipes need GNU patch**, so a Mac build needs `gpatch` in front of `patch`.
* **No phone test.** Everything below needs the device.

## Needs a phone test (exact commands)

Fresh beta, then in the desktop's terminal (right-click the desktop → Open Terminal):

```
bash check/clipboard-check.sh          # the new area; expect every line PASS + the one MANUAL
```

or the whole gate: `bash check/all.sh --beta <version>`. The MANUAL item it prints is the Android→X direction, done
by hand twice:

```
# 1. copy a long text (2 MB) in an Android app (a note, a mail), come back to the desktop, then:
xclip -sel c -o | wc -c                        # expect 2097152
# 2. copy an image in Android (open a screenshot in Photos → "Copy image"), then:
xclip -sel c -o -t image/png > /tmp/c.png      # then open /tmp/c.png in an image viewer
```

Also worth one look in logcat when a copy misbehaves: `adb logcat -d | grep -E "LorieNative|CLIP"` — the bridge logs
"Selection notification for CLIPBOARD (target … type …)" at DEBUG and "sending clipboard image, N bytes" on the app
side.

## Open questions

* **Android→X text of 2 MB** goes through `setClipboardText` on the app's main thread (`activity.cpp` calls it from
  the event thread via JNI); a 2 MB `String` on the clipboard is what Android itself does for a mail, so this is
  expected to be fine, but it is the one path this round could not exercise at all.
* **X→Android image** (see above): the app needs a provider-backed file. `XdesxFiles` could serve it from the shared
  folder; a `FileProvider` over `cacheDir` would not be visible to the guest, which is probably the better choice
  (the clipboard image is not a file the guest should see). Either way it needs a device test of the URI grant.
* **`image/png` from the phone when the copy has several items**: `clipboardPng` takes the first item that is an
  image; Android's "copy image" makes one item, a screenshot too.
* **`INCR_MAX` = 64 MB** is inherited from the socket limit; a phone copying a 100 MB text loses it silently at the
  same place it did before, with a log line from the app side only. Not touched here.
* The Android→X direction keeps `clipboardSyncEnabled` semantics unchanged (Android only lets the focused app read
  the clipboard, hence `computerClipboard`); an image copy made while xdesx is in the background is therefore not
  seen until the desktop is focused and the announce fires.
