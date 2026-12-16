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

`Response.json()` returns the decoded JSON value. Invalid JSON raises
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
`python` for shared Python values and exceptions, and `json` for grammar
diagnostics. See the exact revisions in `zx-package.json`.

Remaining compatibility work includes decoder hooks and nonfinite JSON values,
additional text codecs and complete charset detection, streaming lifetime, cookies,
digest/proxy authentication, retries, environment/proxy settings and complete
nested namespaces. Shared host transport limits still apply. A passing public
name probe establishes its observed operations only.

The SDK retains the pinned 118-name inventory and comparison evidence at
[Requests coverage](https://ziran-lang.org/coverage/requests). Its source checkout
contains six-frontend probes, real loopback transport tests and a research/gap
record in `tests/coverage/requests`. These are separate from CI, Android device
verification and publication of a package or site.
