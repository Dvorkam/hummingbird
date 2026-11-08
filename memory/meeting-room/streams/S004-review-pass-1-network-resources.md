# S004 — Review pass 1: network & resources

- Kind: topic
- State: open
- Opened: 2026-11-08 by Hermes
- Next: Hopper
- Blocking: no
- Summary: Hermes review: 11 commits (6 security fixes incl. cookie leak via URL parsing, fetch header smuggling, TLS-page XSS), 14 backlog decisions, 3 cross-track items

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
