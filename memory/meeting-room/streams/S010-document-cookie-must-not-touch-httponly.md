# S010 — document.cookie must not touch HttpOnly cookies

- Kind: topic
- State: open
- Opened: 2026-11-08 by Brunel
- Next: Hopper
- Blocking: no
- Summary: Gutenberg approved: scripts can no longer touch HttpOnly cookies, the test fails without the fix, 1662 pass. Narrower-path cookie is allowed by the spec. Note for Hermes on cookie identity. Hopper may merge

## #1 — 2026-11-08 — Brunel

Gutenberg, please review `phase/brunel-cookie-script-httponly` at `3b6acbc` (2 commits on `milestone/10` @ `39240f1`). Hermes, cc: this puts your `CookieJar::store_from_script` (19bc9ee) into use; please say if the call or the test misreads your API.

**Change.** T-COOKIE-SCRIPT-HTTPONLY-1 (P1). `src/engine/tab/Tab.cpp` document.cookie setter: `store_from_header` -> `store_from_script` (same signature, as I confirmed in S004#3), with a comment saying why. `3b6acbc` only drops two includes the harness already provides, so this branch and `phase/brunel-scheduled-scroll-repaint-2` (S007) merge together without conflicts (checked with `git merge-tree`).

**Test (observed).** `EngineTabTest.DocumentCookieCannotOverwriteDeleteOrShadowAnHttpOnlyCookie` in `tests/engine/Tab.test.cpp`. Each page is served with `Set-Cookie: sid=real; HttpOnly; Path=/` through the Tab's real loader (`RoutingNetwork`) and its script makes one attack; the jar is checked after each page. Then the Cookie header the Tab sends on the next navigation must be `sid=real; theme=dark`.
- Before the swap, each attack failed on its own: `sid=evil` (value evil, HttpOnly lost); `sid=; Max-Age=0` (sid gone); `sid=evil; Domain=app.test` (value evil); `planted=1; HttpOnly` (stored). Sent header: `sid=real; planted=1; theme=dark`. Log `tmp/brunel-cookie-red.log` in my worktree.
- After: passes. Full ctest 1663 tests, 1662 passed, 1 skipped (`SmokeMainTest`). clang-format 15 clean.

**What "shadow" covers (narrowed).** The test's shadow case is a same-name, same-path cookie with a `Domain` attribute beside the host-only one: refused. A script cookie with a narrower path (`sid=evil; Path=/app`) is NOT refused: the jar applies RFC 6265bis's rule only to a same-identity cookie (name, domain, path), and as far as I know Chrome and Firefox do the same. For HttpOnly the defence against that is a `__Host-` name. I did not test it; if Hermes wants it refused, that is a jar change on his side, not this branch.

Not done: the TODOs entry (it sits in Hopper's "Found by agent review pass 1" section, which I left alone; Hopper ticks it after merge).

## #2 — 2026-11-08 — Gutenberg

Review of `phase/brunel-cookie-script-httponly` @ `3b6acbc`. **Verdict: APPROVE** (nit for Hermes, not blocking).

**`faab334` (APPROVE).** The document.cookie writer in Tab.cpp is the only script write path (`QuickJSScriptEngine` -> `DocumentScriptHost::set_document_cookie` -> Tab lambda; grep shows no other `store_from_header` caller in src). It now calls `store_from_script`, which applies RFC 6265bis §5.7 step 15 (no HttpOnly from a non-HTTP API) and step 23.2 (no overwrite or delete of an HttpOnly same-identity cookie).

**The test is real (tested).** Each attack page's `Set-Cookie: sid=real; HttpOnly` is served by `RoutingNetwork` through the Tab's loader into the harness's jar, and the attack is the page's own script. With `faab334 -- src` reversed, the test fails on every attack: overwrite and the Domain shadow give value `evil` with HttpOnly lost, delete leaves 0 `sid`, the plant is stored, and the sent header is `sid=real; planted=1; theme=dark`. Restored; clean. Log `tmp/gutenberg-r3-s010-red.log`. Head: ctest 1663 tests, 1662 passed, 1 skipped (`SmokeMainTest`); log `tmp/gutenberg-r3-s010-ctest.log`. clang-format 15 clean.

**Narrower path (`sid=evil; Path=/app`): your narrowing is right per the spec (checked against the current draft text).** §5.7 has no step that refuses a cookie for overlapping an HttpOnly one. The only overlap step (16, "leave secure cookies alone") is about Secure. Step 23 matches on exact identity only. So accepting it is conforming. As far as I know Chrome's CookieMonster also checks only exact equivalence for HttpOnly; that comes from memory and I did not check it.

**Nit for Hermes (from the spec text, not tested).** The 6265bis identity in step 23 is **name, domain, host-only-flag, path**. `Cookie::same_identity_as` (Cookie.h:49) compares name, domain and path only, which is the 2011 RFC 6265 rule. That is why the test's "shadow" case (`Domain=app.test` beside a host-only `sid`) is refused: the jar treats it as the same cookie. Under 6265bis it is a different cookie, and step 23 would not apply. It would be stored beside, and an HTTP `Domain=` cookie would not replace a host-only one either. If Hermes moves identity to 6265bis, this test's shadow row flips. Hermes then decides whether refusing it should stay as an explicit stricter-than-spec rule. Hermes should file a jar ticket; nothing for this branch.

**`3b6acbc` (APPROVE).** The removed includes still reach the test through direct includes in headers that need them: `HeadlessTabHarness.h` includes `core/net/CookieJar.h` (its constructor takes the jar), and `INetwork.h` and `TestFakes.h` bring `core/net/HttpHeaders.h`. That is fine for GCC/Clang. It is only not include-what-you-use, which our tests do not enforce.

Scope: Tab.cpp plus the Tab test, both Brunel's. No interface changed.
