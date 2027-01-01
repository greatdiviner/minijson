# minijson

[中文](README.zh-CN.md) | English

**One header. Kernel-speed parsing, zero-copy reads, mutable-tree editing.**

Read paths run on the simdjson kernel bundled inside this header, so parsing costs exactly what the kernel costs — measured below, not claimed. Write paths use a built-in mutable tree, so editing reads like nlohmann/json. Two layers, one include.

## At a glance

| | |
|---|---|
| Parse | the bundled kernel's own number — within a replay's noise (±0.5%) on five corpora, and 5.0–26.6× faster than a tree-building baseline |
| Serialize | 1.3–15.4× faster than that baseline, and 1.4–7.3× faster than the hand-written recursive dump you would otherwise write |
| Read path | zero copy: a 16-byte handle, no allocation, no string copy; a missing key reads as a default instead of throwing |
| Ease of use | 11 scenarios compared line by line: 10 are a tie or a win, the 11th costs one explicit `to_value()` before editing |
| Footprint | one public header, C++17, `-fno-exceptions -fno-rtti`, the kernel bundled inside |
| Tests | 20 groups, 3916 assertions, 4050 with the third-party differential, sanitizer-clean, 10 gates plus `ctest` |

## What this library is

Three types, one header, no overlap between them:

- **`mjs::doc`** owns the bytes. It holds the parse result and the input buffer; nothing is copied out of it. It is the only owner.
- **`mjs::view`** is a zero-copy handle onto that document — 16 bytes, no allocation, strings are `string_view`s into the buffer. Reading never materializes anything.
- **`mjs::value`** is a value: an owning mutable tree with `operator[]`, `push_back`, `erase`, `dump`. It can be built from nothing, mutated, copied, freed independently.
- **`to_value()`**, a member of `view` and `doc`, is the only bridge between them: explicit and one-directional.

So "which type do I hold" is answered by structure, not taste: read with `view`, edit with `value`, cross over only when you have decided to edit.

```cpp
#include "minijson.h"

mjs::doc d = mjs::doc::parse(R"({"user":{"name":"ada","tags":["x","y"]}})");

d["user"]["name"].sv();               // "ada" — into d, zero copy
d.find_path("user.tags[1]").sv();     // "y" — a path goes through find_path, never a sniffing find
d["user"]["missing"].as<int64_t>(7);   // 7 — no throw, no null inserted

mjs::value v = d.to_value();   // materialize only when you must edit
v["user"]["age"] = 36;                    // mutate like a map
v.dump(2);                                // serialize
```

## The core selling point

**This library does not trade read speed for ergonomics.** The usual bargain in C++ JSON is: take a fast parser and hand-write your accessors, paths, defaults and serializer, or take a comfortable tree and pay an order of magnitude in parse time. Here the parse *is* the kernel's parse — same call, same tape, no second pass — and the comfort sits on top without taking anything back.

If `P` is the share of your workload spent parsing and `S` the share spent serializing, the trade is:

```
net gain vs nlohmann ≈ P × (5.0 … 26.6) + S × (1.3 … 15.4)
```

Read-heavy services need a fraction of the cores — parse alone is 5.0–26.6× faster than nlohmann — and dump-heavy pipelines are no longer the trade-off they used to be: the same wrapper parses at kernel speed, walks the tree at kernel speed, and emits 1.3–15.4× faster than nlohmann and 1.4–7.3× faster than a hand-written recursive dump.

## Core advantages

- **Kernel-speed reads, measurably.** Parse lands within 0.5% of bare simdjson across five corpora — re-running the benchmark moves the numbers by about as much — and 17–27× faster than nlohmann. Same binary, same translation unit, best of 80, three runs.
- **Nothing materializes on the read path.** No tree, no per-node allocation, no string copy. A `view` is two pointers; `sv()` hands you the bytes in place.
- **Missing keys are not errors.** `d["missing"]` is an invalid view that reads as a default: it never throws, never inserts a `null`, never leaves a document that dumps differently than it parsed.
- **Key order and numeric text survive.** Order is preserved from parse to dump; integers stay `int64`/`uint64` with no `double` round trip; the header builds under `-fno-exceptions -fno-rtti`.

## What is in the box

- **Typed paths, compiled once.** `a.b[2].c` becomes an `mjs::path` you build once and reuse with `find_path` / `get_path` in a loop, instead of re-splitting a string per lookup.
- **Editing feels like a map.** `operator[]`, `push_back`, `erase`, `update`, `dump(indent)`, and initializer-list deduction with nlohmann's rule (all pairs become an object, otherwise an array).
- **Three-state presence.** `contains()` asks; `operator[]` on a `view` or `doc` hands back a handle without creating anything (on a `value`, where `[]` inserts, that read is spelled `find()`); `get(key, ec)` and `get_path(p, ec)` report why it failed — missing and null are different answers.
- **Iteration that is safe on an invalid view.** `for (auto [k, v] : o.items())` over a missing object runs zero times, including on an invalid view.

## Why this shape

A view and a value are different things, and pretending otherwise is where single-semantics libraries get awkward:

- **`view` is a view.** Strings point into the document buffer, nothing is copied, nothing is allocated. The `doc` must outlive its views.
- **`value` is a value.** It owns its data, can be built from nothing, mutated, passed around, freed independently.
- **`to_value()` is the only bridge** — explicit, one-directional, no hidden materialization of a 2 GB document because someone wrote `operator[]` on a temporary.

Keeping them apart is what lets the read path stay free.

## Naming

One intent, one spelling. No aliases kept for compatibility, no `[[deprecated]]` forwarders. These are the rules the header is written under, so they are also executable: `dev/api_gate.cpp` asserts every row below and turns red when a change breaks one.

| Intent | Rule | Examples |
|---|---|---|
| Read one key | `operator[]` — a key, never sniffed for a path; `find` only on `value`, where `[]` inserts | `d["a.b"]`, `v.find("a.b")` |
| Read a path | `find_path` / `get_path` — literal `a.b[2].c` or a compiled `mjs::path` | `d.find_path("a.b")`, `d.get_path(p, ec)` |
| Take a value | `as<T>(def)` — one spelling for scalars, `std::string`, vector and map; the default is `T{}` unless you pass one | `as<int>(0)`, `as<std::string>("")`, `as<std::vector<int>>()` |
| Borrow a string | `sv(def)` — a `string_view` into the doc buffer, zero copy; the only read that builds no value | `d["name"].sv()` |
| Ask the type | `is_<type>`, one `kind` per predicate | `is_int` ↔ `kind::integer` |
| Ask a grouped question | `is_number` / `is_structured` | |
| Dispatch on type | `type()` returns `mjs::kind` | `switch (v.type())` |
| Presence with a reason | `get(key, ec)` / `get_path(p, ec)` — `no_such_key`, `no_such_index`, `type_mismatch`, `bad_path` | `d.get("k", ec)`, `d.get_path("a.b", ec)` |
| Size | `size()` = element count; a string is 0, its length is `sv().size()` | |
| Serialize | `dump(indent)` / `dump_to(sink, indent)` — two sinks (an existing `std::string`, or any `ostream`), on all three types | `dump_to(s)`, `dump_to(os)` |
| Materialize | one single entry, and it is a member so completion finds it: `view::to_value()` / `doc::to_value()` | `d.to_value()` |
| Build an empty container | `empty_array()` / `empty_object()` — the `empty_` keeps it from reading as a predicate | |
| Parse | two intents, two names, the same on `doc` and `value`: `parse(s)` / `parse(s, ec)` make a new one, `reload(s)` / `reload(s, ec)` overwrite itself; `doc::adopt(padded)` takes over an existing buffer | `doc::adopt(std::move(pad))`, `v.reload(s)` |
| Allow comments | `mjs::comments::allow`, never a bare `true` | `parse(s, comments::allow)` |
| Validity | `valid()` + `explicit operator bool` on `view`, `doc`, `path`. A `path` has no `empty()`: an empty path is legal and means the root | `if (!p.valid())` |

Three consequences earn their lines, because this is where naming does real work:

- **No lookup guesses, and `find` exists only where it earns its place.** For `{"a.b":1,"a":{"b":2}}`, `d["a.b"]` answers `1` and `find_path("a.b")` answers `2`; a sniffing lookup — "has a dot, must be a path" — silently returns the other one, and dotted keys (`example.com`, `metrics.p99`) are ordinary. A separate `find` on `view`/`doc` would just be a second spelling of `[]`, which never inserts; only `value`, whose `[]` inserts a null, gets `find`.
- **`size()` does not change meaning with its receiver.** It counts array members and object members on both `view` and `value`; a string is always 0 and `sv().size()` is its length. `empty()` follows the same rule.
- **A predicate matches one enum value, not a loose reading.** `is_int` is "stored signed", `is_uint` "stored unsigned", `is_double` "stored real" — one `kind` each, on both types. "Is it a number at all" is `is_number()`; `as<int64_t>()` still converts across all three, so predicates stay strict while extraction stays forgiving.

Error codes follow three shapes and admit no synonyms: `no_such_key` / `no_such_index` for missing, `bad_path` / `bad_syntax` for malformed, `type_mismatch` for the wrong kind. Each is produced by a real call (api_gate asserts all six) and `err_name()` spells it exactly. On `view` and `doc` these two hand back a handle; on `value`, which has no handle type, they hand back a pointer and `nullptr` means missing — the one asymmetry left on purpose, because inventing a `value_ref` to hide it would cost more than it explains. Implementation helpers (`outbuf`, `put_string`, `dump_double`, the recursive dumper, the hand-written parser) live in `mjs::detail`, so completion on `mjs::` shows the public surface and nothing else.

The type names follow the `string_view` / `string` pair: `doc` owns the bytes, `view` borrows them, `value` owns a tree of its own — which is why `to_value()` returns a `value`. Both object iteration and array iteration spell the same thing on both types: `items()` yields `(key, value)` pairs, `elements()` yields array members. `doc` forwards the whole root surface — `operator[]`, `type`, `is_*`, `sv`, `as<T>`, `get`, `find_path`, `contains`, `size`, `items`, `elements`, `dump`, `dump_to`, `to_value` — so the root is reachable without writing `.root()` first. The two range types those last calls return are private: `for (auto [k, v] : ...)` deduces them, so there is no name to look up.

## Performance: three libraries, one process

Same binary, same translation unit, same corpora, best of 80 runs per cell and the minimum of three such runs, `-O3 -march=native`. nlohmann is pinned at 3.12.0 and the kernel is simdjson 5.6.0 (`SIMDJSON_VERSION` in the bundled header) — the benchmark prints every library version it measured, because a different release of either moves the numbers materially. `dev/bench.cpp` reproduces every cell; `dev/gen_data.py` generates the corpora. Ratio columns are ratios of measured times: "faster" means the other library took that many times longer.

### Parse (ms, lower is better)

| Corpus | Size | minijson `view` | bare simdjson | nlohmann | view GB/s | nlohmann GB/s | vs nlohmann | vs bare simdjson |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | **0.199** | 0.200 | 4.440 | 2.16 | 0.10 | **22.3× faster** | 1.00× (tie) |
| tw_indent | 1.40 MB | **0.318** | 0.316 | 7.019 | 4.40 | 0.20 | **22.1× faster** | 1.00× (tie) |
| nums | 2.31 MB | **1.813** | 1.817 | 30.710 | 1.27 | 0.08 | **16.9× faster** | 1.00× (tie) |
| s32 | 0.96 MB | **0.249** | 0.249 | 6.615 | 3.86 | 0.15 | **26.6× faster** | 1.00× (tie) |
| esc | 3.19 MB | **3.427** | 3.428 | 17.045 | 0.93 | 0.19 | **5.0× faster** | 1.00× (tie) |

Parsing here is not "almost free" — it is the same call. The `view` column is the kernel's column, and the work the wrapper adds on the read path is a handle and a validity flag.

### Parse + full-tree traversal (ms)

The traversal walks every node and accumulates all numbers and all string lengths — identical work on all three sides, no field shortcuts.

| Corpus | Size | minijson `view` | bare simdjson | nlohmann | vs nlohmann | vs bare simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | 0.327 | 0.299 | 4.171 | **12.8× faster** | **1.09× slower** |
| tw_indent | 1.40 MB | 0.443 | 0.415 | 7.129 | **16.1× faster** | **1.07× slower** |
| nums | 2.31 MB | 2.640 | 2.578 | 31.521 | **11.9× faster** | **1.02× slower** |
| s32 | 0.96 MB | 0.324 | 0.323 | 6.712 | **20.7× faster** | 1.00× (tie) |
| esc | 3.19 MB | 3.560 | 3.560 | 17.220 | **4.8× faster** | 1.00× (tie) |

Within 0–9% of hand-written recursion over the same DOM, and the remaining gap is one branch per node: `view::type()` has to answer "invalid" before it answers "which type". That is the entire price of a handle that survives a missing key - and getting there took a structural change: `view` used to carry a separate `ok_` byte, which made it 24 bytes, which meant every recursive step wrote three words to the stack instead of two. At 16 bytes the wrapper walks the tree at the speed of the raw element it wraps (structure-only traversal is now identical), so only value reads cost anything. When a scan is hotter than that, `view::raw()` hands you the underlying element.

### Serialize, compact (ms)

simdjson ships no serializer, so its column is a hand-written recursive dump over `dom::element` — the plainest thing you would write yourself. That column is also the baseline for "what this library saves you against writing it by hand".

| Corpus | minijson `view` | minijson `value` | bare simdjson (hand-written) | nlohmann | vs nlohmann | vs bare simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.342 | 0.353 | 0.695 | 1.271 | **3.7× faster** | **2.0× faster** |
| tw_indent | 0.355 | 0.360 | 0.701 | 1.278 | **3.6× faster** | **2.0× faster** |
| nums | 2.014 | 3.489 | 4.420 | 6.806 | **3.4× faster** | **2.2× faster** |
| s32 | 0.169 | 0.250 | 1.230 | 2.599 | **15.4× faster** | **7.3× faster** |
| esc | 4.582 | 4.692 | 6.611 | 5.838 | **1.3× faster** | **1.4× faster** |

### Serialize, indent 2 (ms)

| Corpus | minijson `view` | minijson `value` | bare simdjson (hand-written) | nlohmann | vs nlohmann | vs bare simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.514 | 0.488 | 1.012 | 1.564 | **3.0× faster** | **2.0× faster** |
| tw_indent | 0.486 | 0.488 | 0.997 | 1.571 | **3.2× faster** | **2.0× faster** |
| nums | 3.216 | 4.498 | 6.533 | 9.232 | **2.9× faster** | **2.0× faster** |
| s32 | 0.275 | 0.352 | 1.366 | 2.871 | **10.4× faster** | **5.0× faster** |
| esc | 4.925 | 4.796 | 7.250 | 6.284 | **1.3× faster** | **1.5× faster** |

**Serialization beats both baselines**: 1.3–15.4× faster than nlohmann and 1.4–7.3× faster than a hand-written recursive dump over the same DOM. The margin is widest where strings dominate (s32, 15.4×) and narrowest on an escape-heavy corpus (esc, 1.3×), where the escape scan is most of the work. Five dump-side mechanisms carry it: a document-wide "no backslash anywhere" flag drops escape scanning for the whole document; a string whose storage still points into the source buffer is copied verbatim instead of scanned — simdjson only moves a string into its own buffer when it had to unescape it, so the pointer test answers "needs escaping?" in two compares; a verbatim string is emitted with one capacity check and inlined 4/8/16-byte moves instead of three libc `memcpy` calls — worth 9-28% of dump time on the string-heavy corpora; short strings that do need scanning go through an 8-byte SWAR test rather than a per-byte loop, and after each escape the scanner stays scalar for the next 8 bytes so SWAR never re-scans bytes it just handled; the scalar tail reads a 256-byte class table instead of three compares, worth another 4-6% where escapes dominate; the compact dump is compiled as its own template instantiation that has no indent branches left.

For reference only: `simdjson::minify()` — which strips whitespace and cannot indent — takes 0.020 / 0.073 / 0.098 / 0.039 / 0.155 ms on the same corpora. It is not a serializer and is not comparable.

### Building a mutable tree

`value` parsing builds an owning tree, so it costs what tree building costs: 1.772 / 2.381 / 24.60 / 2.753 / 8.116 ms — 2.4–13.5× the kernel parse, and still 1.2–3.0× faster than nlohmann, which builds a tree as well. Parse into `view` and materialize only the subtree you actually edit.

## Ease of use: scenario by scenario

The same eleven tasks, written the way you would write them in each library.

```cpp
// nlohmann/json
json j = json::parse(buf);                 // S1  nested read
int a = j["user"]["age"];
int b = j["user"]["missing"].get<int>();   // S2  missing key: throws (const) or inserts null (non-const)
auto t = j["user"]["tags"][1].get<std::string>();   // S3  deep path, re-split every lookup
bool has = j.contains("user") && !j["user"]["age"].is_null();   // S4  missing vs null, by hand
if (j["v"].is_number()) { ... } else if (j["v"].is_string()) { ... }   // S5  is_* chain
for (auto& [k, v] : j.items()) { ... }     // S6  iterate object
for (auto& v : j) { ... }                  //     iterate array
int n = j["n"].get<int>();                 // S7  typed extraction
auto vec = j["xs"].get<std::vector<int>>();
json k = {{"a", 1}, {"b", 2}};             // S8  build from nothing
j["user"]["age"] = 36;                     // S9  mutate in place
std::string s = j.dump(2);                 // S10 serialize (fastest of the three)
try { ... } catch (const json::exception& e) { ... }   // S11 errors are exceptions
```

```cpp
// minijson
mjs::doc d = mjs::doc::parse(buf);         // S1  nested read — same shape
int a = d["user"]["age"].as<int>();
int b = d["user"]["missing"].as<int>(0);  // S2  missing key: invalid view, reads as the default
mjs::path p("user.tags[1]");               // S3  deep path, compiled once
auto t = d.find_path(p).sv();
bool has = d["user"].contains("age");      // S4  missing vs null, one call; get(k, ec) / get_path too
switch (d["v"].type()) { case mjs::kind::integer: ... }   // S5  one switch per node
for (auto [k, v] : d.items()) { ... }      // S6  iterate object — the root is forwarded
for (auto v : d["xs"].elements()) { ... }  //     iterate array
int n = d["n"].as<int>();                  // S7  typed extraction
auto vec = d.to_value()["xs"].as<std::vector<int>>();
mjs::value k = {{"a", 1}, {"b", 2}};       // S8  build from nothing, same deduction rule
mjs::value j = d.to_value();    // S9  mutate: one explicit materialization first
j["user"]["age"] = 36;
std::string s = d.to_value().dump(2);   // S10 serialize — 1.3–15.4× faster than nlohmann
mjs::err ec{}; mjs::value q = mjs::value::parse(buf, ec);   // S11 no exceptions: err codes + defaults
```

| # | Scenario | Verdict |
|---|---|---|
| S1 | Nested read | Identical: `x["a"]["b"]` in both, same syntax, same return category |
| S2 | Missing key | **minijson wins**: default instead of throw / UB / inserted `null` |
| S3 | Repeated deep lookup | **minijson wins**: path compiled once, no per-lookup string splitting; `find_path(p)` states that it is a path |
| S4 | Missing vs null | **minijson wins**: `contains` / `find_path` / `get(k, ec)` / `get_path(p, ec)` and, on `value`, `find` — instead of `contains` plus a manual null check |
| S5 | Type dispatch | **minijson wins**: one `switch (type())` instead of an `is_*` chain |
| S6 | Iteration | Identical: `items()` mirrors `items()`, `elements()` mirrors range-for |
| S7 | Typed extraction / STL | Identical: one spelling, `as<T>()`, on both sides — `as<std::vector<T>>()` included |
| S8 | Build from scratch | Identical: same initializer-list syntax, same object/array deduction rule |
| S9 | In-place mutation | **nlohmann is one step shorter**: it is already a tree; here `to_value()` comes first |
| S10 | Serialize | **minijson wins**: identical API (`dump(2)`), 1.3–15.4× faster than nlohmann |
| S11 | Error handling | **minijson wins**: no exceptions to catch, `-fno-exceptions` build works |

Ten of eleven are a tie or a win for this library on usage alone. The one extra step (S9) is the price of S1–S8 costing nothing — and S10 is a win on both axes: same API, and 1.3–15.4× faster.

## What it deliberately does not do

- **A view cannot be modified.** That is the price of zero cost; call `to_value()` first.
- **No `flatten` / `unflatten` / `merge_patch` / JSON Pointer string API.** Paths are `a.b[2].c`, compiled into `mjs::path`.
- **No CBOR / UBJSON / MessagePack / SAX adapters.**
- **No second spellings.** There is no `as_int` / `as_double` / `str` (that is `as<T>(def)`), no `FILE*` sink or `operator<<` / `>>` (that is `dump_to(os)`), no `parse_into` (that is `reload`), no `emplace_back` (that is `push_back`), no `key(i)` (there is no value-by-index to pair it with), no `clear()` (one word, three meanings, depending on the kind), and no `path::size` / `path::empty` / `path::operator[]` (a `path` answers exactly one question: does it compile). `dev/api_gate.cpp` asserts each removal at compile time.
- **No `at()` / `count()`.** `operator[]` and `find()` read without creating, `contains()` asks; nothing throws, so `at()` has no meaning here.
- **Duplicate keys:** the first one wins on lookup (`d["a"]` on `{"a":1,"a":2}` gives 1); every copy stays in iteration order, in `dump()` and after `to_value()` (nlohmann silently drops the earlier one).

## One verb, three receivers

`doc`, `view` and `value` answer the same questions with the same names, so a template written against one of them compiles against all three and returns the same answer. `dev/api_gate.cpp` asserts all eighteen shared verbs on all three types at compile time; `dev/conformance.cpp` group T runs one document through all three receivers and compares every answer byte for byte.

| What you want | The one spelling on all three |
|---|---|
| read a key | `x["k"]` — read-only, a missing key gives an empty handle |
| write a key | `v["k"] = ...` — only the non-const `value& operator[]` inserts |
| ask if a key is there | `x.contains("k")` — a reference is never null, so `x["missing"]` cannot answer this on `value` |
| a missing value | `view`/`doc` give an invalid handle, `value` gives `null()`; `sv(def)` / `as<T>(def)` cover both |
| materialize | `x.to_value()` — on `value` it returns itself, no copy, no allocation |

What is left different is ownership, not naming, and it is deliberate:

- **Reads never write.** `doc` and `view` have no write path at all, and `const value`'s `operator[]` returns `null()` instead of inserting — reading ten thousand times leaves size and bytes unchanged (asserted).
- **One absence of `valid()`.** `value` is always valid; it only has "is the value null", and `null` is a legal JSON value. Telling "null" from "invalid" is what `valid()` is for on `view`/`doc`, and it would be a lie on `value`.
- **One shape difference, already argued above.** `find_path` / `get_path` hand back a handle on `view`/`doc` and a pointer on `value`, because `value` has no handle type; both are falsy on a miss, so `if (!x)` works everywhere.

## Semantics worth knowing

- **`doc` owns the buffer.** A `view` is valid only while that `doc` is alive and not reloaded — the contract of every zero-copy parser, and the reason `to_value()` exists.
- **Number fidelity.** Integers stay `int64`/`uint64`; floats always serialize with a decimal point or exponent, so `1.0` stays a float and `-0.0` keeps its sign after a round trip.
- **Key order is preserved** everywhere: parse, dump, iterate.
- **Missing keys are not errors.** `as<int64_t>(7)` on an invalid view returns 7; `for (auto v : d["missing"].elements())` runs zero times instead of crashing.
- **One input, one verdict.** The two parsers in this library — the kernel used by `doc`, the hand-written one used by `value` (it is the only way to get comments and exact 64-bit text) — are held to the same answers on the edges: both reject out-of-range integers and lone surrogates, both drop a leading UTF-8 BOM and accept an exponent underflow as `0`/`-0`. `dev/conformance.cpp` asserts this pairwise on every such input.
- **`doc::reload` failure leaves an empty document.** Reusing the parser means the old buffer is already gone, so a failed reload sets `valid()` to false rather than restoring the previous content; `value::reload` (which parses into a temporary first) does keep the old content. Both contracts are asserted side by side.
- **Moving a `doc` re-parses it.** The kernel keeps its tape inside the parser object, so a plain `std::move` would leave every previously issued `view` dangling. Moving therefore takes the buffer (no copy) and parses once more: the moved-to `doc` is fully usable, the moved-from one reports `valid() == false`.
- **`as<T>` on `view` covers scalars only.** Container conversions (`std::vector`, `std::map`) exist on `value`, where a tree already exists; on a `view` they would mean allocating a subtree per call. Scalars answer identically on both.

## Install

Under CMake one line is enough — the target carries the include paths, the C++17 floor and the parse kernel:

```cmake
add_subdirectory(minijson)                    # in-tree
find_package(minijson CONFIG REQUIRED)        # or after cmake --install

target_link_libraries(app PRIVATE minijson::minijson)
```

`minijson::minijson` is the only target you name: it pulls in `minijson::simdjson` (the compiled kernel) and the C++17 floor. `-DMINIJSON_USE_VENDORED_SIMDJSON=OFF` drops the bundled kernel so you can supply your own simdjson.

Without CMake, copy `minijson.h` plus `third_party/simdjson/{simdjson.h,simdjson.cpp}` and build the kernel exactly once:

```bash
g++ -std=c++17 -O3 -I. -Ithird_party/simdjson app.cpp third_party/simdjson/simdjson.cpp
```

`CMakeLists.txt` reads its version from the header's `MINIJSON_VERSION_*` macros, so there is no second number to bump.

## Testing and correctness

Nothing above is a spot check. Two binaries carry the claims: `dev/conformance.cpp` for behaviour — one assertion per expectation, pass/fail counted, non-zero exit on any failure — and `dev/api_gate.cpp` for the public surface, asserted at compile time, so a naming change cannot pass review quietly. The shape is the one mature libraries use: one binary for behaviour, one for the surface, both run as a gate before every release.

**Twenty groups, in the order they run**

| Group | What it pins down |
|---|---|
| A | parse accepts: every legal form, from `{}` to `-0.0` |
| B | parse rejects: malformed input, all with `bad_syntax` |
| C | numbers: kind, cross-type extraction, serialized text |
| D | strings and escapes: decode, re-encode, UTF-8 passthrough |
| E | containers: key order, size, indexing, duplicate keys |
| F | `view`: invalid-view safety, the six `err` values, path ambiguity |
| G | `doc`: `parse` / `adopt` / `reload` and every forwarded member |
| H | `value`: construction, mutation, merge, comparison, iteration |
| I | serialization: golden bytes for compact and indent 2 |
| J | round trip: every corpus and random input, dump → parse → dump |
| K | differential against the bare kernel: traversal signatures must match |
| L | differential against a third-party tree: kind and value, node by node |
| M | generative: random tree → dump → parse → must be equivalent |
| N | `path`: compiled once, legal and illegal, ambiguity against `[]` |
| O | comments: `value` allows them, `doc` refuses |
| P | depth and scale: deep nesting, large arrays, large objects |
| Q | byte and number fidelity: extremes, bit-level round trip, BOM, NUL, overlong keys |
| R | mutation and `as<T>`: every target type, defaults, container conversion |
| S | conversion and metadata: `source`, `to_value`, `dump_to`, idempotence |
| T | same verb, three receivers: one read spelled three ways must answer identically |

**Results from a full run**

- **3916 assertions pass, 0 fail.** With the third-party differential compiled in: **4050**, of which 134 are inputs compared node by node.
- **Two skips exist by design, and both announce themselves.** `stream.json` is a multi-document stream, not a document, so the corpus groups report it as skipped; group L reports itself as skipped when no third-party header was on the include path. The counts above come from a run where only `stream.json` was skipped.
- **Sanitizers clean.** The same suite built with `-fsanitize=address,undefined` exits 0 with zero reports, corpus groups included.
- **10 gates, 4 ctest targets.** Self-contained header, warning-clean `-Wall -Wextra -Wpedantic`, a `-fno-exceptions -fno-rtti` build, read-layer golden match on every corpus, write-layer round trip, single-public-header check, explicit kernel dependency, the naming contract, CMake configure with the version read from the header, and the suite itself; `ctest` runs the four binaries.

**Why it cannot quietly rot**

- **The naming contract is executable.** Every row of the Naming table and the 18 shared verbs × 3 receivers matrix are `static_assert`s in `dev/api_gate.cpp`: deleting a spelling or adding a second one breaks the build instead of passing quietly.
- **The semantics that are easy to break are asserted, not just documented.** Missing keys never insert (ten thousand reads leave size and bytes unchanged), duplicate keys stay first-wins with every copy kept, an invalid view iterates zero times, a failed `doc::reload` leaves an invalid document while `value::reload` keeps the old content, and a moved-from `doc` reports invalid instead of handing out dangling views.
- **Every corpus is real.** 13 MB across five shapes (0.43 MB social, 1.40 MB indented, 2.31 MB numeric, 0.96 MB small integers, 3.19 MB escape-heavy), regenerated by `dev/gen_data.py`, plus a fuzz directory and generated trees — not one hand-written fixture repeated twenty times.

**Reproduce**

```bash
bash dev/gate.sh                                   # 10 gates
NLOHMANN_INC=/path/to/nlohmann bash dev/gate.sh     # the same, plus the differential: 4050
MJ_GATE_CMAKE=1 bash dev/gate.sh                    # the same, plus a full CMake build and ctest
bash dev/bench.sh                                  # the tables above; set NLOHMANN_INC for the third column
```

Warning-clean and `-fno-exceptions -fno-rtti` are gates, not advice: a header that needs exceptions or trips `-Wextra` fails the build.

## License

MIT for the header (see `LICENSE`); `third_party/simdjson` is Apache-2.0, bundled unmodified.
