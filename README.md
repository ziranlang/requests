# Requests compatibility

The `requests` entry implements a measured subset of Requests 2.32.3 in portable
C99. Python, TypeScript, JavaScript, Lua, Java and C99 callers share the same
objects and implementation. Generated `requests.d.ts` describes the registered
exports; declarations are not a complete conformance claim.

`Request(...).prepare()` builds request state. `Session.prepare_request()` merges
session defaults. `get`, `post`, the other verb functions and `Session` methods
use the shared HTTP client contract. Response content retains the original bytes;
`text` observes the current encoding. HTTP statuses 400–599 cause
`raise_for_status()` to raise `HTTPError` with the response and request attached.
Transport failures use the Requests exception hierarchy.

`iter_content` returns a stateful iterator. Raw reads begin when it advances,
and raw EOF marks the response consumed. Cached content supports whole-body
None, zero and negative chunk sizes, boolean integer sizes and incremental
UTF-8 replacement decoding. `content` exhausts that iterator with 10240-byte
read requests and caches bytes joined by the shared Bytes implementation.
`close` closes an unconsumed raw object, then calls an available `release_conn`;
it preserves the content cache and consumed flag. Close failures stop release.
These operations have focused comparisons; complete transport streaming,
all codecs and argument validation remain open.

`Response.json(**kwargs)` returns the decoded JSON value. Numeric callbacks
receive the original token spelling through `parse_int`, `parse_float` and
`parse_constant`. `object_pairs_hook` receives ordered tuples, including duplicate
keys, and takes precedence over `object_hook`; the latter receives each decoded
dictionary. `strict=False` permits literal control characters inside strings.
The default decoder accepts `NaN`, `Infinity` and `-Infinity`. `cls` constructs a
custom decoder with the remaining keywords and calls its `decode` method.
Callback results retain object identity. Callback errors propagate, while JSON
decoder errors receive the Requests exception wrapper.

Invalid JSON raises
`JSONDecodeError`, inheriting `InvalidJSONError` and the compatible JSON error.
The error exposes `msg`, `doc`, `pos`, `lineno`, `colno` and one formatted string
in `args`. Positions and columns count Python codepoints, including when earlier
characters require UTF-16 surrogate pairs. Requests owns these names, messages
and exception types; grammar validation and original offsets use `ziran/json`'s
shared scanner. The portable scanner allows 512 pending nonempty containers,
with no additional frame for an innermost empty container.

When no response encoding is set, JSON detects UTF-8, UTF-16 and UTF-32 from
the leading BOM or null-byte pattern. `utils.guess_json_utf` exposes the same
detection. Requests removes the detected BOM and calls shared strict byte
decoders. A decoded JSON grammar error keeps its original document and
codepoint position. Detection does not change `Response.encoding`.

The implementation depends on `http` for transport and multipart wire encoding,
`bytes` for binary encoding, `text` for UTF-8, `python-urllib` for URL operations,
`python` for shared Python values, truth conversion and error fields, and `json`
for grammar diagnostics and the neutral value reader. See the exact revisions
in `zx-package.json`.

Remaining compatibility work includes arbitrary-precision default JSON integers,
complete Python scalar/descriptor/slot semantics for decoder options,
additional text codecs and complete charset
detection, complete streaming lifetime, cookies,
digest/proxy authentication, retries, environment/proxy settings and complete
nested namespaces. Shared host transport limits still apply. A passing public
name probe establishes its observed operations only.

The SDK retains the pinned 118-name inventory and comparison evidence at
[Requests coverage](https://ziran-lang.org/coverage/requests). Its source checkout
contains six-frontend probes, real loopback transport tests and a research/gap
record in `tests/coverage/requests`. These are separate from CI, Android device
verification and publication of a package or site.
