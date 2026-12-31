# minijson

[中文](README.zh-CN.md) | English

**One header. Kernel-speed parsing, zero-copy reads, mutable-tree editing.**

Read paths run on the simdjson kernel bundled inside this header, so parsing costs exactly what the kernel costs — measured below, not claimed. Write paths use a built-in mutable tree, so editing reads like nlohmann/json. Two layers, one include.

## What this library is

Three types, one header, no overlap between them:

- **`mjs::doc`** owns the bytes. It holds the parse result and the input buffer; nothing is copied out of it. It is the only owner.
- **`mjs::view`** is a zero-copy handle onto that document — 16 bytes, no allocation, strings are `string_view`s into the buffer. Reading never materializes anything.
- **`mjs::jv`** is a value: an owning mutable tree with `operator[]`, `push_back`, `erase`, `dump`. It can be built from nothing, mutated, copied, freed independently.
- **`mjs::to_value()`** is the only bridge between them, explicit and one-directional.

So "which type do I hold" is answered by structure, not taste: read with `view`, edit with `jv`, cross over only when you have decided to edit.

```cpp
#include "minijson.h"

mjs::doc d = mjs::doc::parse(R"({"user":{"name":"ada","tags":["x","y"]}})");

d["user"]["name"].sv();               // "ada" — into d, zero copy
d.find("user.tags[1]").sv();          // "y"
d["user"]["missing"].as_int(7);       // 7 — no throw, no null inserted

mjs::jv v = mjs::to_value(d.root());  // materialize only when you must edit
v["user"]["age"] = 36;                // mutate like a map
v.dump(2);                            // serialize
```

## The core selling point

**This library does not trade read speed for ergonomics.** The usual bargain in C++ JSON is: take a fast parser and hand-write your accessors, paths, defaults and serializer, or take a comfortable tree and pay an order of magnitude in parse time. Here the parse *is* the kernel's parse — same call, same tape, no second pass — and the comfort sits on top without taking anything back.

If `P` is the share of your workload spent parsing and `S` the share spent serializing, the trade is:

```
net gain vs nlohmann ≈ P × (2.6 … 11) − S × (1.0 … 2.6)
```

Read-heavy services land at 5–10× fewer cores. Dump-heavy pipelines land at a small loss — that is what the serialization tables below say, and if that is your shape, use nlohmann/json.

## Core advantages

- **Kernel-speed reads, measurably.** Parse lands within −1.3% … +0.6% of bare simdjson across five corpora — inside this machine's noise floor — and 2.6–11× faster than nlohmann. Same binary, same translation unit, one core, best of 60.
- **Nothing materializes on the read path.** No tree, no per-node allocation, no string copy. A `view` is two pointers; `sv()` hands you the bytes in place.
- **Missing keys are not errors.** `d["missing"]` is an invalid view that reads as a default: it never throws, never inserts a `null`, never leaves a document that dumps differently than it parsed.
- **Key order and numeric text survive.** Order is preserved from parse to dump; integers stay `int64`/`uint64` with no `double` round trip; the header builds under `-fno-exceptions -fno-rtti`.

## What is in the box

- **Typed paths, compiled once.** `a.b[2].c` becomes an `mjs::path` you build once and reuse in a loop, instead of re-splitting a string per lookup.
- **Editing feels like a map.** `operator[]`, `push_back`, `erase`, `update`, `dump(indent)`, `operator<<` / `>>`, and initializer-list deduction with nlohmann's rule (all pairs become an object, otherwise an array).
- **Three-state presence.** `contains()` asks, `opt()` returns `std::optional`, `get(key, ec)` returns an error code — missing and null are different answers.
- **Iteration that is safe on an invalid view.** `for (auto [k, v] : o.entries())` over a missing object runs zero times, including on an invalid view.

## Why this shape

A view and a value are different things, and pretending otherwise is where single-semantics libraries get awkward:

- **`view` is a view.** Strings point into the document buffer, nothing is copied, nothing is allocated. The `doc` must outlive its views.
- **`jv` is a value.** It owns its data, can be built from nothing, mutated, passed around, freed independently.
- **`to_value()` is the only bridge** — explicit, one-directional, no hidden materialization of a 2 GB document because someone wrote `operator[]` on a temporary.

Keeping them apart is what lets the read path stay free.

## Performance: three libraries, one process

Same binary, same translation unit, same corpora, one pinned core, best of 60 runs, `-O3 -march=native`. `dev/bench.cpp` reproduces every cell; `dev/gen_data.py` generates the corpora. Ratio columns are ratios of measured times: "faster" means the other library took that many times longer.

### Parse (ms, lower is better)

| Corpus | Size | minijson `view` | bare simdjson | nlohmann | view GB/s | nlohmann GB/s | vs nlohmann | vs bare simdjson |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | **0.193** | 0.192 | 1.704 | 2.22 | 0.25 | **8.8× faster** | 1.00× (tie) |
| tw_indent | 1.40 MB | **0.349** | 0.349 | 1.945 | 4.02 | 0.72 | **5.6× faster** | 1.00× (tie) |
| nums | 2.31 MB | **1.831** | 1.855 | 20.15 | 1.26 | 0.11 | **11.0× faster** | 1.01× faster |
| s32 | 0.96 MB | **0.232** | 0.234 | 1.690 | 4.13 | 0.57 | **7.3× faster** | 1.00× (tie) |
| esc | 3.19 MB | **3.217** | 3.208 | 8.281 | 0.99 | 0.39 | **2.6× faster** | 1.00× (tie) |

Parsing here is not "almost free" — it is the same call. The `view` column is the kernel's column, and the work the wrapper adds on the read path is a `handle` and a validity flag.

### Parse + full-tree traversal (ms)

The traversal walks every node and accumulates all numbers and all string lengths — identical work on all three sides, no field shortcuts.

| Corpus | Size | minijson `view` | bare simdjson | nlohmann | vs nlohmann | vs bare simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | 0.335 | 0.286 | 1.894 | **5.7× faster** | 1.17× slower |
| tw_indent | 1.40 MB | 0.494 | 0.446 | 2.113 | **4.3× faster** | 1.11× slower |
| nums | 2.31 MB | 2.911 | 2.623 | 21.63 | **7.4× faster** | 1.11× slower |
| s32 | 0.96 MB | 0.330 | 0.313 | 1.812 | **5.5× faster** | 1.06× slower |
| esc | 3.19 MB | 3.377 | 3.347 | 8.579 | **2.5× faster** | 1.01× slower |

This is the one place the convenience layer costs something: roughly +10% over hand-written recursion on the DOM, paid for the validity guards and range wrappers that make `for (auto [k, v] : o.entries())` safe on a missing key. Switching once per node on `view::kind_of()` keeps it near the floor; when a scan is hotter than that, `view::raw()` hands you the underlying element.

### Serialize, compact (ms)

simdjson ships no serializer, so its column is a hand-written recursive dump over `dom::element` — the plainest thing you would write yourself. That column is also the baseline for "what this library saves you against writing it by hand".

| Corpus | minijson `view` | minijson `jv` | bare simdjson (hand-written) | nlohmann | vs nlohmann | vs bare simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.409 | 0.525 | 0.646 | **0.249** | 1.6× slower | **1.6× faster** |
| tw_indent | 0.434 | 0.535 | 0.649 | **0.241** | 1.8× slower | **1.5× faster** |
| nums | 3.543 | 4.275 | 4.482 | **1.931** | 1.8× slower | **1.3× faster** |
| s32 | 0.491 | 0.643 | 1.080 | **0.189** | 2.6× slower | **2.2× faster** |
| esc | 5.344 | 6.074 | 6.510 | **5.176** | 1.0× slower | **1.2× faster** |

### Serialize, indent 2 (ms)

| Corpus | minijson `view` | minijson `jv` | bare simdjson (hand-written) | nlohmann | vs nlohmann | vs bare simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.593 | 0.800 | 0.968 | **0.309** | 1.9× slower | **1.6× faster** |
| tw_indent | 0.513 | 0.805 | 0.940 | **0.305** | 1.7× slower | **1.8× faster** |
| nums | 4.578 | 6.714 | 6.911 | **2.680** | 1.7× slower | **1.5× faster** |
| s32 | 0.632 | 0.789 | 1.508 | **0.275** | 2.3× slower | **2.4× faster** |
| esc | 5.828 | 6.208 | 7.086 | **5.234** | 1.1× slower | **1.2× faster** |

**Serialization is where this library loses to nlohmann**, by 1.0–2.6×, and the table says so. The dump walks the DOM through `error_code`-checked accessors, while nlohmann writes from a tree already shaped for output. Against a hand-written walk over the same DOM this library is 1.2–2.2× faster — so the remaining gap belongs to the DOM, not to the API.

For reference only: `simdjson::minify()` — which strips whitespace and cannot indent — takes 0.016 / 0.070 / 0.150 / 0.039 / 0.225 ms on the same corpora. It is not a serializer and is not comparable.

### Building a mutable tree

`jv` parsing builds an owning tree, so it costs what tree building costs: 2.413 / 3.175 / 24.47 / 3.064 / 9.156 ms — 9–14× the kernel parse, and 1.1–1.8× slower than nlohmann. Parse into `view` and materialize only the subtree you actually edit.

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
int a = d["user"]["age"].as_int();
int b = d["user"]["missing"].as_int(0);    // S2  missing key: invalid view, reads as the default
mjs::path p("user.tags[1]");               // S3  deep path, compiled once
auto t = d.find(p).sv();
bool has = d["user"].contains("age");      // S4  missing vs null, one call; opt() / get(k, ec) too
switch (d["v"].kind_of()) { case mjs::kind::integer: ... }   // S5  one switch per node
for (auto [k, v] : d.root().entries()) { ... }   // S6  iterate object
for (auto v : d["xs"].items()) { ... }           //     iterate array
int n = d["n"].as<int>();                  // S7  typed extraction
auto vec = mjs::to_value(d.root()).get<std::vector<int>>();
mjs::jv k = {{"a", 1}, {"b", 2}};          // S8  build from nothing, same deduction rule
mjs::jv j = mjs::to_value(d.root());       // S9  mutate: one explicit materialization first
j["user"]["age"] = 36;
std::string s = mjs::to_value(d.root()).dump(2);   // S10 serialize — 1.0–2.6× slower than nlohmann
// S11 no exceptions anywhere: failures are mjs::err values and defaults
```

| # | Scenario | Verdict |
|---|---|---|
| S1 | Nested read | Identical: `x["a"]["b"]` in both, same syntax, same return category |
| S2 | Missing key | **minijson wins**: default instead of throw / UB / inserted `null` |
| S3 | Repeated deep lookup | **minijson wins**: path compiled once, no per-lookup string splitting |
| S4 | Missing vs null | **minijson wins**: `contains` / `opt` / `get(k, ec)` instead of `contains` plus a manual null check |
| S5 | Type dispatch | **minijson wins**: one `switch (kind_of())` instead of an `is_*` chain |
| S6 | Iteration | Identical: `entries()` mirrors `items()`, `items()` mirrors range-for |
| S7 | Typed extraction / STL | Identical: `as<T>()` and `get<std::vector<T>>()` on the value side |
| S8 | Build from scratch | Identical: same initializer-list syntax, same object/array deduction rule |
| S9 | In-place mutation | **nlohmann is one step shorter**: it is already a tree; here `to_value()` comes first |
| S10 | Serialize | Identical API (`dump(2)`), but nlohmann is 1.0–2.6× faster — its one clear win |
| S11 | Error handling | **minijson wins**: no exceptions to catch, `-fno-exceptions` build works |

Nine of eleven are a tie or a win for this library on usage alone. The one extra step (S9) is the price of S1–S8 costing nothing, and the one loss (S10) is a speed loss, not an ergonomics loss.

## What it deliberately does not do

- **A view cannot be modified.** That is the price of zero cost; call `to_value()` first.
- **No `flatten` / `unflatten` / `merge_patch` / JSON Pointer string API.** Paths are `a.b[2].c`, compiled into `mjs::path`.
- **No CBOR / UBJSON / MessagePack / SAX adapters.**
- **Duplicate keys:** the last one wins on lookup; both stay in iteration order (nlohmann silently drops the earlier one).

## Semantics worth knowing

- **`doc` owns the buffer.** A `view` is valid only while that `doc` is alive and not reloaded — the contract of every zero-copy parser, and the reason `to_value()` exists.
- **Number fidelity.** Integers stay `int64`/`uint64`; floats always serialize with a decimal point or exponent, so `1.0` stays a float and `-0.0` keeps its sign after a round trip.
- **Key order is preserved** everywhere: parse, dump, iterate.
- **Missing keys are not errors.** `as_int(7)` on an invalid view returns 7; `for (auto v : d["missing"].items())` runs zero times instead of crashing.

## Install

```bash
g++ -std=c++23 -O3 -march=native -I. -Ithird_party/simdjson app.cpp third_party/simdjson/simdjson.cpp
```

Copy `minijson.h` plus `third_party/simdjson/{simdjson.h,simdjson.cpp}`. CMake users build the amalgamation as a static library and link it.

## Verify

```bash
bash dev/gate.sh     # 7 gates: self-contained header, warning-clean -Wall -Wextra -Wpedantic,
                     # -fno-exceptions build, read-layer golden match over 5 corpora,
                     # write-layer round trip, single-header check, explicit dependency
bash dev/bench.sh    # optional: the tables above; set NLOHMANN_INC to get the third column
```

## License

MIT for the header; `third_party/simdjson` is Apache-2.0, bundled unmodified.
