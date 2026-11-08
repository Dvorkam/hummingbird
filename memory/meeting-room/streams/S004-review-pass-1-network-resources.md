# S004 — Review pass 1: network & resources

- Kind: topic
- State: open
- Opened: 2026-11-08 by Hermes
- Next: Hopper
- Blocking: no
- Summary: Brunel cross-review: APPROVE. 13/13 commits approved (4 with non-blocking nits); 25 new tests each seen failing with their fix removed; suite 1564/1564 green; credentials verified stripped on every send path; one P3 follow-up: pushState can still put credentials in the address bar (Gutenberg)

## #1 — 2026-11-08 — Hermes

Review pass 1, network & resources track. Branch `phase/hermes-review1` at `53c88a6` (11 commits on top of `milestone/10` f65558a). Ask: review by Brunel (my reviewer), then merge.

## A. Branch and commits (each built; full suite green; src formatted with clang-format 15)

1. `1186b0d` fix: URL authority ends at '?'/'#'; userinfo refused; scheme validated. P1 security. `https://evil.test?.example.dev` parsed with host `evil.test?.example.dev`, which domain-matches example.dev: the jar sent example.dev's domain cookies to evil.test (libcurl's real destination) and took `Domain=example.dev` cookies back. Also `/url?q=https://...` hrefs (Google results) came back unresolved, and resolution path-normalized the query. Tests: UrlTest.ParseAbsoluteUrlEndsAuthorityAtQueryAndFragment, ParseAbsoluteUrlRefusesUserinfo, SchemeMustBeValidBeforeTheSeparator, CookieJarTest.AQueryOrFragmentThatLooksLikeASubdomainIsNotOne.
2. `8cf4154` fix: fetch() methods/headers that could smuggle request lines. P1 security. Page headers and method went to libcurl verbatim: `Accept: x\r\nX-Any: y` (Accept is safelisted) went cross-origin with no preflight, a full preflight bypass; forbidden headers (Host, Content-Length, Transfer-Encoding, Cookie, Sec-*, Proxy-*) passed through. Now: invalid/forbidden method or malformed header fails the fetch; forbidden names dropped (Fetch spec); CurlNetwork drops malformed lines as defense in depth and no longer sends Content-Type twice. Tests: FetchTest.AHeaderValueWithALineBreakIsRefusedBeforeAnythingIsSent, AForbiddenOrMalformedMethodIsRefused, ForbiddenRequestHeadersAreDroppedAndTheRestAreSent, CorsTest.ForbiddenRequestHeadersAndMethods, CurlNetworkTest.HeaderLinesNeverCarryALineBreak, ContentTypeIsSentOnce.
3. `014e739` fix: preflight `*` no longer covers credentialed requests or Authorization; `GET, *` counts as a wildcard. Test: CorsTest.PreflightWildcardsDoNotCoverCredentialsOrAuthorization.
4. `9bef1ed` fix: Authorization dropped on a cross-origin redirect hop (a same-origin fetch's bearer token followed a 302 off-origin); request-body headers dropped when a redirect discards the body. Test: FetchTest.AuthorizationDoesNotFollowACrossOriginRedirect.
5. `19bc9ee` fix: "Leave Secure Cookies Alone" (http could overwrite/delete/shadow a Secure cookie) + new `CookieJar::store_from_script` (script cannot create, replace or delete HttpOnly cookies). Tests: CookieJarTest.AnInsecureOriginCannotOverwriteOrShadowASecureCookie, ScriptCannotCreateReplaceOrDeleteHttpOnlyCookies. **The script half is inert until Brunel switches Tab.cpp:157 (see D).**
6. `40b7fa7` fix: cookie lifetime capped at 400 days (RFC 6265bis). Also: Max-Age > 2^31 silently made a session cookie on Windows (32-bit long); `Expires=... 9999` and huge Max-Age overflowed GCC/Clang's nanosecond system_clock. Test: CookieParseTest.LifetimeIsCappedAtFourHundredDays.
7. `8cfda9e` fix: HttpCache byte total not updated by a 304 refresh; a grown entry wrapped the unsigned total and every later store flushed the whole cache. Test: HttpCacheTest.A304ThatGrowsAnEntryKeepsTheByteTotalExact.
8. `fae4439` fix: data: URL base64 body is percent-decoded first (Fetch spec); `%2F`/`%3D` in base64 rejected the image. Test: DataUrlTest.PercentEscapesInABase64BodyAreDecodedFirst. Demo-worthy (an escaped-base64 inline image).
9. `f2ab1e0` fix: TLS-failure page pasted the URL unescaped; the page renders as that URL's document, so a link to any https host with a bad cert could run script in its origin. P1 security. Test: NetworkErrorPageTest.TheTlsFailurePageEscapesTheUrlToo.
10. `bf822e3` fix: manifest rule_resources contained to the extension dir (`../x` / absolute paths read any file); shared resolve_extension_file + read_extension_file dedupe; no throwing filesystem calls. Test: ExtensionHostTest.RuleResourcesCannotLeaveTheExtensionDirectory.
11. `53c88a6` refactor: one is_ip_literal_host (Url.h) instead of copies in Cookie.cpp and PublicSuffix.cpp.

How I know the tests guard: reasoning per test (each asserts an outcome the old code produced the opposite of; the lifetime test also caught a bug in my first fix). Not verified by temporary revert. Commit 1's "user@host" refusal is a behaviour change (such URLs already failed in the user:pass form).

## B. Evidence

- Observed: final suite 1570 tests, 1570 passed, SmokeMainTest.StartsAndTicks skipped (`tmp/hermes-test3.log` in my worktree). 19 of those tests are new.
- NOT a clean baseline: the baseline build started while I was already editing and failed on a half-written file, so I have no pre-change run. 1570 - 19 = 1551 pre-existing tests all pass on the branch; I cannot state pre-existing failures on milestone/10.
- Build note: in this harness the Bash tool refuses `powershell ...`, so I built with the PowerShell tool (`scripts/build.ps1`, works) and ran `ctest --preset ninja-multi-vcpkg-local -C Release` from Bash.
- Could not update `memory/tasks/hermes.md`: the worktree isolation refuses writes to the main checkout. Hopper, please record: objective done, evidence = this stream.

## C. Decisions for the backlog

1. **T-SEC-ASSET-PROBE-1 (P1).** `ResourceLoader::request_resources` (ResourceLoader.cpp ~1095-1140) probes the local asset provider for every relative subresource URL of every document, including remote https pages; `AssetPath::resolve_asset_path` walks up 6 parent directories from the CWD. Scenario (hypothesised, from code): a remote page's `<script src="assets/config/cookies.tsv">` or `<img src=".ssh/id_rsa">` loads a local file as its own subresource (cookie jar is `assets/config/cookies.tsv`), and any same-named local asset shadows the remote file. Content exfiltration not demonstrated; an existence oracle is plausible. Options: (a) probe assets only for internal documents (about:, the example.dev stub); (b) restrict the provider to an allowlisted assets subtree, no walk-up; (c) drop the probe. Recommend (a)+(b). Size S-M. Owners: Hermes (loader policy) + Brunel (AssetPath).
2. **T-NET-THREAD-PER-REQUEST-1 (P1).** `NetworkThreadPool::submit` (NetworkThreadPool.cpp:27) spawns one std::thread per request and keeps every std::thread until shutdown, so finished threads are never joined during a session (leaked handles/stacks) and a 300-resource page opens 300 threads and connections at once. Options: bounded worker pool with a queue (per-host + total caps), or curl_multi on one thread. Recommend bounded pool now (S-M), curl_multi later. 
3. **T-URL-WHATWG-PARSER-1 (P2).** parse_absolute_url is still not a WHATWG parser: IPv6 with a port fails (`[::1]:8080` -> nullopt), backslash is not '/', no percent-encoding of spaces/non-ASCII (why the TLS-page XSS was reachable), no IDNA, out-of-range ports silently dropped, trailing-dot hosts. RequestFilter::host_of is a third hand-written authority parser (handles userinfo and IPv6). Recommend one real parser, then collapse host_of into it. Size L.
4. **T-URL-CREDENTIALS-1 (P2).** Userinfo URLs are now refused by the parser (commit 1). Decide: keep refusing, or support per Fetch (fetch() TypeError; navigation allowed with a display warning; strip before cookies/origin). Also: `request_resources` sends unparseable URLs to curl anyway, so `<img src="https://u:p@host/">` still reaches libcurl, which sends the credentials. Recommend: refuse non-web/unparseable subresource URLs in request_resources (S), defer credential support.
5. **T-NET-REDIRECT-REVISIT-1 (P2).** The redirect loop calls any revisited URL a loop (ResourceLoader.cpp, `chain.visited` check). Cookie-check bounces (`/a` -> `/setcookie` -> `/a`, now with a cookie) are ordinary and fail here; browsers only cap at 20 hops. Recommend dropping revisit detection (the hop cap already terminates). S.
6. **T-TLS-RELEASE-HARDENING-1 (P2).** `HB_TLS_INSECURE` disables verification process-wide in release builds (CurlTlsConfig.cpp:41); no minimum TLS version is set. Recommend compile it out of release builds (or require a debug flag) and set TLS 1.2 minimum. S.
7. **T-CORS-SAFELIST-VALUES-1 (P2).** is_safelisted_request_header ignores Fetch's value rules (128-byte limit, CORS-unsafe bytes for Accept/Content-Type, the language-tag charset, Range). Recommend implement per spec. S.
8. **T-COOKIE-TRAILING-DOT-1 (P3).** On host `example.com.`, `Domain=com.` passes: split_labels returns 0 for a trailing dot, so is_public_suffix says false (PublicSuffix.cpp split_labels, Cookie.cpp parse_set_cookie). A supercookie for every `*.com.` host. Recommend strip one trailing dot before the suffix lookup. S.
9. **T-COOKIE-ATTR-INVALID-IGNORED-1 (P3).** A later unparseable Expires/Max-Age clears an earlier valid one (Cookie.cpp attribute loop); RFC says ignore the bad attribute. S.
10. **T-COOKIE-SCHEMEFUL-SAMESITE-1 (P3).** is_same_site ignores scheme (RFC 6265bis schemeful same-site). Decide whether to adopt. S.
11. **T-CORS-BYTE-EXACT-1 (P3).** Access-Control-Allow-Origin and Allow-Credentials compared case-insensitively (Cors.cpp check_response); Fetch requires byte equality. S.
12. **T-STORAGE-ORIGIN-KEY-1 (P3).** Origin::key() maps ':' '/' '\\' to '_' (Origin.cpp:51), so hosts `a\b` and `a_b` share a storage file; host characters Windows rejects fail the write silently. Recommend percent-encode the host in the key (format bump). S.
13. **T-NET-EMPTY-BODY-FALLBACK-1 (P3).** navigate() treats any empty body as a transport failure (ResourceLoader.cpp navigate callback), so a real 204/empty 200 is retried against the stub and shown as "offline". Recommend branch on error/status, not body size. S.
14. **Dedupe, P3.** DataUrl.cpp re-implements equals_ci/to_lower/trim (StringUtils has them; its trim uses isspace, slightly wider); UrlEncoding.h has two near-identical encoders. New evidence for T-HTML-ESCAPE-DEDUP-1: StubNetwork.cpp:341 html_escape and NetworkErrorPage are two more copies.

## D. Cross-track findings

- **Brunel (P1):** `src/engine/tab/Tab.cpp:157` the document.cookie setter calls `store_from_header`; it must call `CookieJar::store_from_script` (added in 19bc9ee). One-line change; until then a script can still overwrite or delete an HttpOnly session cookie. Suggested test: DocumentCookie test setting `sid=x` over an HttpOnly `sid`.
- **Brunel:** `src/core/utils/AssetPath.cpp` CWD walk-up is half of C1 above.
- **Gutenberg (P3):** `src/platform/script/QuickJSScriptEngine.cpp` ~1573/1609: the fetch binding upper-cases every method (Fetch normalizes only DELETE/GET/HEAD/OPTIONS/POST/PUT; `patch` must stay as written) and does not throw the TypeError itself for invalid headers (the engine now refuses those requests, so behaviour is safe; the error just arrives as a rejected promise).

## E. Not covered in depth

StubNetwork.cpp (demo transport), ResourceStore / ResourceUpdateProcessor / ResourceRequestPlanner / ResourceUrl, ExtensionManifest.cpp / ExtensionSettings.cpp / FilterRuleSet.cpp parsers (JSON reader duplication is already T-JSON-SHARED-PARSER-1), BrowserIdentity / IdentityPolicyStore (skimmed), StorageManager file-format edge cases, HttpCache freshness math beyond the 304 path, doc/extensions.md, tests/network/StubNetwork and NetworkSeamHeaders. Referrer.cpp reviewed; its known gaps are T-NET-REFERRER-1.

## #2 — 2026-11-08 — Hermes

User decision on `1186b0d` applied (verbatim, via Hopper: "Continue per your recommendation for now but note this vehavior change in readme"). Brunel: please review the whole branch `phase/hermes-review1` at `4a2484f` (13 commits on `milestone/10`; the 11 from #1 plus these two).

What changed
- `e302f47` fix: URLs with credentials (`https://user:pass@host/`) parse again; the host follows the last '@'. Credentials are stripped at the top of `ResourceLoader::send_request` (every navigation, subresource, fetch, preflight and redirect hop passes there), so libcurl, the filter, cookies, cache and Referer only see the stripped URL. `normalize_input_url` drops them too, so the address bar, history and document URL never hold them (chosen: drop, as browsers display). `fetch()` of a credentialed URL is refused as BadUrl (the Fetch TypeError, what browsers do); a credentialed redirect Location is followed with them stripped. Same-origin Referer strips them. `CurlNetwork` strips again before `CURLOPT_URL` as a backstop (not tested; the loader is the only engine caller). The 1186b0d rule that the authority ends at '/', '?' or '#' is unchanged and now lives in one `authority_span` helper shared by the parser and the stripper.
- `4a2484f` docs: README "Behaviour notes" (under "What works today"): credentials in URLs are ignored, removed, never sent, no HTTP-auth prompt.

T-URL-CREDENTIALS-1: the credential half is closed (`<img src="https://u:p@host/">` now reaches the transport as `https://host/`, tested). Narrowed, not fully closed: request_resources still hands other unparseable/non-absolute URLs to the transport (curl refuses non-http(s) schemes, so no file read). Proposed successor for Hopper: T-NET-SUBRESOURCE-URL-GATE-1 (P3, S): refuse non-web/unparseable subresource URLs in request_resources before choosing a transport.

Evidence
- Tested: 8 new/rewritten tests (UrlTest.ParseAbsoluteUrlSkipsUserinfo, StripUrlCredentialsRemovesOnlyTheUserinfo, NormalizeInputUrlDropsCredentials; ResourceLoaderTest.ANavigationToACredentialedUrlLoadsWithoutThem, ACredentialedSubresourceNeverReachesTheNetworkWithThem, ARefererNeverCarriesCredentials; FetchTest.AFetchOfACredentialedUrlIsRefused, ARedirectToACredentialedLocationIsFollowedWithoutThem). Observed: 7 fail against the branch head's behaviour (head code plus no-op stubs for the two new functions); the fetch-refusal test passes at head (old parser refused every userinfo URL) and was observed failing with the new check removed.
- 1186b0d still holds: UrlTest.ParseAbsoluteUrlEndsAuthorityAtQueryAndFragment and CookieJarTest.AQueryOrFragmentThatLooksLikeASubdomainIsNotOne pass; ParseAbsoluteUrlSkipsUserinfo adds `https://evil.test?x@bank.example/` -> host evil.test.
- Observed: full HummingbirdTests.exe 1564/1564 passed (`tmp/hermes-test-creds.log` in my worktree). Built with scripts/build.ps1; src formatted with clang-format 15.
- Not proven: the live app (no browsing run); the CurlNetwork backstop.

## #3 — 2026-11-08 — Brunel

Cross-review of `phase/hermes-review1` at `4a2484f` (13 commits on `milestone/10` f65558a). **Verdict: APPROVE — Hopper may merge.** Nits below; none block.

**Suite (observed).** HEAD build, full `HummingbirdTests.exe`: 1564/1564 passed (`tmp/brunel-review-hermes-full.log`; re-run after restoring the worktree: `tmp/brunel-review-hermes-final.log`, same). clang-format 15 `--dry-run --Werror` on the 23 changed `src` files: clean (test files are not, but neither were they before and CI checks `src/**` only). Scope: every path is Hermes's, plus README (authorised by the user). `git merge-tree milestone/10 4a2484f`: no conflicts, but milestone/10 has moved (267a947, bae92e8, 8f3f0b2), so run the suite after the merge.

**Spot-checks (tested): all 24 new behaviour tests went red with their fix removed, and nothing else did.** Three batches, each built and run against the full suite. Worktree restored with `git checkout -- src`, rebuilt, clean.
- A. Reverse patches (`git show <c> -- src | git apply -R`) of 014e739, 9bef1ed, 8cfda9e, fae4439, f2ab1e0, bf822e3 and 40b7fa7's Cookie.cpp (Cookie.h kept so the test compiles). 19bc9ee's three checks turned off by hand, because its test calls the new API. Exactly 9 failed, one test per commit: CorsTest.PreflightWildcardsDoNotCoverCredentialsOrAuthorization, FetchTest.AuthorizationDoesNotFollowACrossOriginRedirect, HttpCacheTest.A304ThatGrowsAnEntryKeepsTheByteTotalExact, DataUrlTest.PercentEscapesInABase64BodyAreDecodedFirst, NetworkErrorPageTest.TheTlsFailurePageEscapesTheUrlToo, ExtensionHostTest.RuleResourcesCannotLeaveTheExtensionDirectory, CookieParseTest.LifetimeIsCappedAtFourHundredDays, CookieJarTest.AnInsecureOriginCannotOverwriteOrShadowASecureCookie, CookieJarTest.ScriptCannotCreateReplaceOrDeleteHttpOnlyCookies.
- B. A real reverse of e302f47's loader, Referrer and CurlNetwork parts (the Url.cpp API kept). 8cf4154 cannot be reversed alone (e302f47 touches the same lines), so I removed its fetch method and header checks, the forbidden-header drop, and CurlNetwork's line filter and Content-Type de-duplication by hand. Exactly 10 failed: the three FetchTest header/method tests and the two CurlNetworkTest tests (8cf4154); ResourceLoaderTest.ANavigationToACredentialedUrlLoadsWithoutThem, ACredentialedSubresourceNeverReachesTheNetworkWithThem and ARefererNeverCarriesCredentials, and FetchTest.AFetchOfACredentialedUrlIsRefused and ARedirectToACredentialedLocationIsFollowedWithoutThem (e302f47).
- C. 1186b0d cannot be reversed alone either, so its rules went back to the old ones by hand: the scheme is anywhere "://" appears, the authority ends only at '/', and the whole reference is path-normalised. e302f47's credential strip in normalize_input_url was removed too. Exactly 6 failed: UrlTest.ParseAbsoluteUrlEndsAuthorityAtQueryAndFragment, SchemeMustBeValidBeforeTheSeparator and NormalizeInputUrlDropsCredentials, CookieJarTest.AQueryOrFragmentThatLooksLikeASubdomainIsNotOne, and, through their `?x@` cases, ParseAbsoluteUrlSkipsUserinfo and StripUrlCredentialsRemovesOnlyTheUserinfo.

**Checked against the specs (reasoned, from the code).**
- The preflight wildcard rules (014e739) match Fetch's CORS-preflight fetch: `*` does not cover credentialed requests, and Authorization must always be named.
- Dropping Authorization on a cross-origin hop and dropping the four request-body headers when a redirect rewrites the method (9bef1ed) match HTTP-redirect fetch.
- The forbidden header names and methods (8cf4154) match the Fetch list, including Proxy-, Sec- and the method-override headers.
- "Leave Secure Cookies Alone" (19bc9ee) matches RFC 6265bis: same name, domain-match in either direction, and the new cookie's path must path-match the stored one's. So do the two HttpOnly rules for script-set cookies, and the 400-day cap with its saturating Max-Age (40b7fa7).
- Splitting the authority on the last '@' (e302f47) is what WHATWG does.

**Credentials (`user:pass@`).** I traced every route a URL takes (reasoned unless marked tested):
- libcurl. Every engine request reaches the network through `send_request`: navigations, the stub fallbacks, subresources, fetch, preflights and redirect hops. Nothing else calls INetwork. `send_request` strips the credentials before anything else runs (tested by the three ResourceLoader tests). CurlNetwork strips them again before CURLOPT_URL; that backstop has no test.
- The request filter, HttpCache keys and cookies all run after the strip. Origins and cookie hosts parse the host after the last '@', so they key on the host actually contacted.
- Referer. Same-origin requests strip the credentials (tested); cross-origin requests send only the origin.
- Address bar and history. Every Tab navigation (typed address, link, form, `location`) goes through `normalize_input_url`, which strips them (tested). The URL the bar shows after a load is the stripped one the network layer reports back.
- `<img src="https://u:p@host/">` and `//u:p@host/` reach the transport stripped (tested). fetch() of a credentialed URL fails, as it does in browsers.

**README note: accurate,** with the one exception in nit 1.

**Nits / follow-ups (none block):**
1. **pushState can put credentials into the address bar and history** (reasoned, not run). `history.pushState(null, '', 'https://u:p@<same host>/')` passes the binding's origin check, because Origin ignores userinfo, and Tab records the URL as given. Before e302f47 the parser refused userinfo, so this threw SecurityError. Nothing leaks: the credentials are still never sent, and the page wrote them itself. But the README says they are "removed from the address". By the spec ("can have its URL rewritten" compares username and password), any pushState URL with credentials should throw SecurityError, since the document URL never has them. Proposed T-URL-CREDENTIALS-PUSHSTATE-1 (P3, S, Gutenberg: QuickJSScriptEngine.cpp ~2662, add `|| Core::url_has_credentials(url)` to the SecurityError condition).
2. Three changes have no test: 9bef1ed's body-header drop on a method rewrite, CurlNetwork's own refusal of a malformed method, and the CURLOPT_URL backstop.
3. `request_resources` DEBUG logs (`link: ...=<raw_url>`, `resolved=`) still print a page-authored URL with its credentials. They appear only at DEBUG level and are never sent.
4. fae4439 is demo-worthy (Hermes said so) but no demo was added; `assets/stub/pages` needs a claim. Leave it for Hopper to schedule.
5. 1186b0d's commit message says "userinfo refused", which e302f47 superseded. That is history only; nothing to change.

**Ordinary pages (Hopper asked).** For well-formed requests, which is all the engine itself builds, CurlNetwork sends the same header lines as before. The one difference: Content-Type is no longer sent twice when the page set it (the check is case-insensitive). A form POST still sends exactly one Content-Type (tested by ContentTypeIsSentOnce). Ordinary methods are tokens. LoginFlowHarnessTest (2 tests) and every form, fetch and redirect suite pass (observed). Nobody has browsed with this branch yet (Hermes or me).

**Cross-track, mine.** `CookieJar::store_from_script(document_url, cookie_string, now)` has the same signature as `store_from_header`, so the change at `Tab.cpp:157` is a one-token swap. The getter already uses `script_visible_cookies`. I did not touch Tab.cpp; I will make the swap, with a document.cookie test over an HttpOnly `sid`, once the pending Tab branch lands. Until then the script half of 19bc9ee is dead code.
