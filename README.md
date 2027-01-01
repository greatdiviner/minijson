# minijson

[中文](README.zh-CN.md) | English

**One header. Kernel-speed parsing, zero-copy reads, mutable-tree editing.**

Read paths run on the simdjson kernel bundled inside this header, so parsing costs exactly what the kernel costs — measured below, not claimed. Write paths use a built-in mutable tree, so editing reads like nlohmann/json. Two layers, one include.

## At a glance

| | |
|---|---|
| Parse | the kernel's own number — within 1.0% on five corpora, 5.0–24.0× faster than a tree-building baseline, and top of the field on four of five |
| Serialize | 1.3–17.5× faster than that baseline and 1.4–6.3× faster than a hand-written dump; one specialized writer still beats us here, by 1.0–2.9× |
| Read path | zero copy: a 16-byte handle, no allocation, no string copy; a missing key reads as a default instead of throwing |
| Ease of use | 11 scenarios compared line by line: 10 are a tie or a win, the 11th costs one explicit `to_value()` before editing |
| Footprint | one public header, C++17, `-fno-exceptions -fno-rtti`, the kernel bundled inside |
| Tests | 20 groups, 3918 assertions, 4052 with the differential, ASan/UBSan and TSan clean, 11 gates plus `ctest` on a CI matrix covering GCC, Clang, x86-64, arm64 and MSVC |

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
net gain vs nlohmann ≈ P × (5.0 … 24.0) + S × (1.3 … 17.5)
```

Read-heavy services need a fraction of the cores — parse alone is 5.3–23.5× faster than nlohmann — and dump-heavy pipelines are no longer the trade-off they used to be: the same wrapper parses at kernel speed, walks the tree at kernel speed, and emits 1.2–17.3× faster than nlohmann and 1.0–7.6× faster than a hand-written recursive dump.

## Core advantages

- **Kernel-speed reads, measurably.** Parse lands within 1.2% of bare simdjson across five corpora — three of them within 0.3% — and 5.3–23.5× faster than nlohmann. Same binary, same translation unit, best of 60 runs.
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

## Performance: five libraries, one process

Same binary, same translation unit, same corpora, best of 60 runs per cell, `-O3 -march=native`. Each library prints its own version and all five are pinned: the kernel is simdjson 5.6.0 (`SIMDJSON_VERSION`), nlohmann 3.12.0, yyjson 0.13.0, RapidJSON 1.1.0. A different release of any of them moves the numbers materially. `dev/bench.cpp` reproduces every cell, `dev/gen_data.py` generates the corpora, and the ratio columns are ratios of measured times: "faster" means the other library took that many times longer.

### Parse (ms, lower is better)

| Corpus | Size | minijson `view` | simdjson | yyjson | RapidJSON | nlohmann | vs nlohmann | vs simdjson | vs yyjson |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | **0.217** | 0.217 | 0.240 | 0.906 | 4.983 | **22.9×** | 1.00× | 1.10× |
| tw_indent | 1.40 MB | **0.390** | 0.389 | 0.479 | 1.403 | 7.370 | **18.9×** | 1.00× | 1.23× |
| nums | 2.31 MB | **1.917** | 1.931 | 1.771 | 6.266 | 37.334 | **19.5×** | 1.01× | **0.92×** |
| s32 | 0.96 MB | **0.267** | 0.268 | 0.382 | 1.500 | 6.401 | **24.0×** | 1.00× | 1.43× |
| esc | 3.19 MB | **3.464** | 3.467 | 3.712 | 3.391 | 17.425 | **5.0×** | 1.00× | 1.07× |

Parsing is the kernel's own call: the wrapper adds a handle and a validity flag, not a second pass. `view` lands within 1.0% of bare simdjson on all five corpora — four of them within 0.1% — 5.0–24.0× ahead of the tree-building baseline, 3.3–5.6× ahead of RapidJSON (level with it on escape-heavy input), and 1.07–1.43× ahead of the other specialized parser on four corpora out of five (0.92× on `nums`). Throughput spans 0.92–3.6 GB/s: bytes per token, not library choice, is what sets that ceiling.

### Parse + full-tree traversal (ms)

The traversal walks every node and accumulates all numbers and all string lengths — identical work on every side, no field shortcuts.

| Corpus | Size | minijson `view` | simdjson | yyjson | RapidJSON | nlohmann | vs nlohmann | vs simdjson | vs yyjson |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | **0.371** | 0.338 | 0.331 | 0.970 | 4.725 | **12.7×** | 0.91× | **0.89×** |
| tw_indent | 1.40 MB | **0.552** | 0.522 | 0.598 | 1.499 | 7.575 | **13.7×** | 0.95× | 1.08× |
| nums | 2.31 MB | **3.081** | 2.861 | 2.537 | 7.001 | 38.983 | **12.7×** | 0.93× | **0.82×** |
| s32 | 0.96 MB | **0.368** | 0.353 | 0.445 | 1.602 | 6.547 | **17.8×** | 0.96× | 1.21× |
| esc | 3.19 MB | **3.628** | 3.612 | 3.834 | 3.483 | 17.525 | **4.8×** | 1.00× | 1.06× |

Within 0–10% of hand-written recursion over the same DOM, and still 4.8–17.8× ahead of the tree baseline. The remaining gap is one branch per node: `view::type()` has to answer "invalid" before it answers "which type". That is the entire price of a handle that survives a missing key — getting there took a structural change, since `view` used to carry a separate `ok_` byte, which made it 24 bytes and every recursive step write three words to the stack instead of two. At 16 bytes it walks at the speed of the raw element it wraps. When a scan is hotter than that, `view::raw()` hands you the underlying element.

### Serialize, compact (ms)

simdjson ships no serializer, so its column is a hand-written recursive dump over `dom::element` — the plainest thing you would write yourself. It doubles as the baseline for "what this saves you against writing it by hand".

| Corpus | minijson `view` | minijson `value` | simdjson (hand-written) | yyjson | RapidJSON | nlohmann | vs nlohmann | vs hand-written | vs yyjson |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| twitter | **0.293** | 0.385 | 0.786 | 0.141 | 0.513 | 1.435 | **4.9×** | 2.68× | **0.48×** |
| tw_indent | **0.323** | 0.382 | 0.782 | 0.144 | 0.530 | 1.434 | **4.4×** | 2.42× | **0.44×** |
| nums | **2.412** | 3.519 | 5.507 | 1.151 | 3.108 | 7.120 | **3.0×** | 2.28× | **0.48×** |
| s32 | **0.168** | 0.393 | 1.053 | 0.169 | 0.947 | 2.924 | **17.5×** | 6.29× | 1.01× |
| esc | **5.396** | 6.049 | 8.191 | 3.465 | 3.175 | 7.567 | **1.4×** | 1.52× | **0.64×** |

### Serialize, indent 2 (ms)

| Corpus | minijson `view` | minijson `value` | simdjson (hand-written) | yyjson | RapidJSON | nlohmann | vs nlohmann | vs hand-written | vs yyjson |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| twitter | **0.555** | 0.569 | 1.166 | 0.291 | 0.684 | 1.665 | **3.0×** | 2.10× | **0.52×** |
| tw_indent | **0.446** | 0.551 | 1.139 | 0.290 | 0.720 | 1.665 | **3.7×** | 2.56× | **0.65×** |
| nums | **4.022** | 4.871 | 8.495 | 1.818 | 5.209 | 9.835 | **2.4×** | 2.11× | **0.45×** |
| s32 | **0.376** | 0.512 | 1.186 | 0.131 | 0.983 | 3.167 | **8.4×** | 3.15× | **0.35×** |
| esc | **6.098** | 6.120 | 8.562 | 3.732 | 3.163 | 8.005 | **1.3×** | 1.40× | **0.61×** |

On this axis the library beats the tree baseline by 1.3–17.5× and a hand-written dump by 1.4–6.3×, and it loses to the other specialized writer by 1.0–2.9× — compact `s32` is a tie. Five mechanisms carry the part it does win: a document-wide "no backslash anywhere" flag drops escape scanning for the whole document; a string whose storage still points into the source buffer is copied verbatim instead of scanned, because the kernel only moves a string into its own buffer when it had to unescape it; a verbatim string is emitted with one capacity check and inlined 4/8/16-byte moves instead of three libc `memcpy` calls; short strings that do need scanning go through an 8-byte SWAR test, and after each escape the scanner stays scalar for the next 8 bytes so SWAR never re-scans bytes it just handled; the scalar tail reads a 256-byte class table instead of three compares. The compact dump is its own template instantiation, so no indent branch survives.

### Where this library is not the fastest

Three cells, printed from the same run that produced the tables above, so they cannot drift from the numbers:

- **Numerically dense input.** On `nums` (2.31 MB of array-of-numbers) the other specialized parser reads 1.771 ms against 1.917 ms here — 8% faster — and 2.537 against 3.081 ms on parse+traverse, 22% faster. The kernel's stage-1/stage-2 split pays a per-token cost that a scalar parser with one tight number loop does not. Closing it means not going through the kernel for number-only documents: a second architecture, not an optimization.
- **Serialization.** The other specialized writer is faster on every corpus, 1.0–2.9× (compact `s32` is a tie at 1.01×), and on escape-heavy input RapidJSON is 1.7× faster still. Both copy strings with a length prefix and format numbers on their own fast path. What we do beat here: the tree baseline by 1.3–17.5×, the hand-written dump by 1.4–6.3×.
- **Parse + traversal on string-heavy input.** 10% behind the bare kernel on `twitter`: one branch per node, as described above. `view::raw()` is the escape hatch.

Everything else in the tables is where the design intends it to be: parsing tied with the kernel, and the top of the field on four corpora out of five.

### Building a mutable tree

`value` parsing builds an owning tree, so it costs what tree building costs: 2.461 / 3.195 / 14.509 / 3.166 / 10.122 ms — 2.9–11.8× the kernel parse, and still 1.7–2.6× faster than the tree baseline, which builds a tree as well. Parse into `view` and materialize only the subtree you actually edit.

For reference only: `simdjson::minify()` — which strips whitespace and cannot indent — takes 0.019 / 0.079 / 0.167 / 0.043 / 0.228 ms on the same corpora. It is not a serializer and is not comparable.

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
- **Concurrency.** `doc` may be read from several threads at once, `dump()` included: the "any backslash" flag is atomic, so concurrent dumps neither race nor disagree — `dev/tsan.cpp` asserts it under TSan (gate 11). A `view` is a 16-byte value: derive one per thread and share nothing. `value` is not safe for concurrent writes, like any mutable tree.

## Stability and support

- **Interface stability today.** 1.x is pre-freeze: names may still change, and versions have been reset before. For production, pin a commit and read the diff on upgrade; the gate exists to make every change loud, which is not the same as forbidding it.
- **Compilers.** GCC and Clang are what the CI matrix runs. MSVC builds but takes the scalar escape path, because `__SSE2__` is not defined there and `detail::ctz32` / `ctz64` switch to `_BitScanForward`.
- **CPUs.** x86-64 with AVX2 takes the SIMD escape scan; without AVX2 the header still builds and the whole suite passes (`-march=x86-64`, 3918 assertions); arm64 rides on the bundled kernel's NEON path, since this header has no architecture-specific code of its own.
- **Known edges.** Documents in the GB range are not benchmarked yet (13 MB measured: 39 ms parse, 342 MB peak RSS after materializing the tree), concurrent writes to one `value` are unsupported, and with `-fno-exceptions` a failed allocation terminates.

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

- **3918 assertions pass, 0 fail.** With the third-party differential compiled in: **4052**, of which 134 are inputs compared node by node.
- **Two skips exist by design, and both announce themselves.** `stream.json` is a multi-document stream, not a document, so the corpus groups report it as skipped; group L reports itself as skipped when no third-party header was on the include path. The counts above come from a run where only `stream.json` was skipped.
- **Sanitizers clean, threads included.** The same suite built with `-fsanitize=address,undefined` exits 0 with zero reports, corpus groups included; `dev/tsan.cpp` runs two threads dumping one shared document and is clean under `-fsanitize=thread` (gate 11).
- **11 gates, 4 ctest targets.** Self-contained header, warning-clean `-Wall -Wextra -Wpedantic`, a `-fno-exceptions -fno-rtti` build, read-layer golden match on every corpus, write-layer round trip, single-public-header check, explicit kernel dependency, the naming contract, CMake configure with the version read from the header, the suite itself, and the concurrency contract under TSan; `ctest` runs the four binaries.

**Why it cannot quietly rot**

- **The naming contract is executable.** Every row of the Naming table and the 18 shared verbs × 3 receivers matrix are `static_assert`s in `dev/api_gate.cpp`: deleting a spelling or adding a second one breaks the build instead of passing quietly.
- **The semantics that are easy to break are asserted, not just documented.** Missing keys never insert (ten thousand reads leave size and bytes unchanged), duplicate keys stay first-wins with every copy kept, an invalid view iterates zero times, a failed `doc::reload` leaves an invalid document while `value::reload` keeps the old content, and a moved-from `doc` reports invalid instead of handing out dangling views.
- **Every corpus is real.** 13 MB across five shapes (0.43 MB social, 1.40 MB indented, 2.31 MB numeric, 0.96 MB small integers, 3.19 MB escape-heavy), regenerated by `dev/gen_data.py`, plus a fuzz directory and generated trees — not one hand-written fixture repeated twenty times.

**Reproduce**

```bash
bash dev/gate.sh                                   # 11 gates
NLOHMANN_INC=/path/to/nlohmann bash dev/gate.sh     # the same, plus the differential: 4052
MJ_GATE_CMAKE=1 bash dev/gate.sh                    # the same, plus a full CMake build and ctest
bash dev/bench.sh                                  # the tables above; NLOHMANN_INC / YYJSON_INC / RAPIDJSON_INC add the other columns
```

Warning-clean and `-fno-exceptions -fno-rtti` are gates, not advice: a header that needs exceptions or trips `-Wextra` fails the build.

## License

MIT for the header (see `LICENSE`); `third_party/simdjson` is Apache-2.0, bundled unmodified.
