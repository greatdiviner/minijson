# minijson

**English** | [简体中文](README.zh-CN.md)

**One header. Zero interface tax. 6.2×–27.1× the parsing speed and 2.0×–24.0× the writing speed of the ergonomic C++ baseline (2.2×–26.9× with the buffer-reusing writers) — at 0.99×–1.00× of the C kernel it wraps, measured in a direct A/B.**

`minijson` is one C++17 header over a hand-tuned C JSON kernel that ships in the tree. It keeps the vocabulary C++ programmers already type — `is_*`, `as<T>`, `contains`, `find_path`, `operator[]`, `dump` — and answers every read with a cursor instead of an object, so navigation allocates nothing.

Both directions come from one API: read with `doc`/`view`, build with `value`, write through the 16-byte `value_ref` it hands back. Nothing here is a second implementation — parsing, serialization and the mutable document are all the kernel's own code, and the interface layer is measured against that kernel in every benchmark run.

Nothing in this document is a claim you have to take on faith. The benchmarks, the 18 scenario comparisons, the 1 827-cell method matrix and the differential fuzzer are all in the repository, all run on every commit, and all re-runnable with one command each.

## Contents

- **Getting started** — [Start here](#start-here-the-five-lines-you-will-actually-write) · [Install](#install) · [Stability and support](#stability-and-support)
- **What it is** — [At a glance](#at-a-glance) · [Why this library](#why-this-library) · [What this library is](#what-this-library-is) · [Why this design](#why-this-design)
- **Using it** — [Naming](#naming-the-verb-tells-you-the-cost) · [The four write paths](#the-four-write-paths) · [Writing costs](#writing-every-verb-and-what-it-costs) · [Building a mutable document](#building-a-mutable-document) · [One verb, three receivers](#one-verb-three-receivers) · [Semantics worth knowing](#semantics-worth-knowing) · [Behind an HTTP service](#behind-an-http-service-the-per-request-recipe)
- **Numbers** — [Performance](#performance-six-libraries-one-process) · [Where it is not the fastest](#where-this-library-is-not-the-fastest) · [Ease of use](#ease-of-use-the-same-six-tasks-both-libraries-line-by-line)
- **Evidence** — [Every call ends in the kernel](#every-call-ends-in-the-kernel) · [Production readiness](#production-readiness) · [What it deliberately does not do](#what-it-deliberately-does-not-do)

Three ways in, depending on why you opened this page:

| If you are | Read in this order |
| --- | --- |
| evaluating it for a service | [Start here](#start-here-the-five-lines-you-will-actually-write) → [Performance](#performance-six-libraries-one-process) → [Ease of use](#ease-of-use-the-same-six-tasks-both-libraries-line-by-line) → [Production readiness](#production-readiness) |
| adopting it | [Install](#install) → [Semantics worth knowing](#semantics-worth-knowing) → [Stability and support](#stability-and-support) |
| checking the claims | [Every call ends in the kernel](#every-call-ends-in-the-kernel) → [Production readiness](#production-readiness) → the gates it cites |

## Start here: the five lines you will actually write

Those five lines are the whole library; everything after this section is those lines plus options.

```cpp
#include "minijson.h"

std::string body = R"({"order":{"id":7},"name":"ada","items":[]})";   // your bytes, already owned
auto d = mjs::doc::parse(body);                  // 1. parse: your input is not copied
int64_t id = d["order"]["id"].as<int64_t>(0);    // 2. read: a 16-byte cursor, no allocation
std::string_view name = d["name"].sv();           //    borrow the bytes instead of copying them
std::string out;                                 // 3. write: kernel bytes into your own buffer
d.dump_to(out);                                  //    (use dump() when you want a fresh string)
mjs::value v;                                    // 4. edit: own a mutable document (8 bytes)
v["items"].push_back(1);                          //    value_ref is the cursor (16 bytes)
```

The two tables below answer the two questions that come up first, and §Semantics worth knowing collects the rest.

### Which parse overload

All of them report failure through `valid()` or an `err&`, and none of them throws:

| Your input | Write | Why |
| --- | --- | --- |
| text you hold once and never replay | `doc::parse(body)` | the default: no copy of the input, and the fastest parse row in the per-request table |
| a `std::string` you own **and** you need `source()` back | `doc::adopt(std::move(body))` | one O(1) move instead of the full copy `keep` pays |
| something you cannot hand over (a `const char*`, a mapped region) but you still need `source()` | `doc::parse(body, mjs::source_policy::keep)` | exactly one copy, no more |
| a very large string, memory-bound, bytes disposable | `doc::parse_insitu(std::move(body))` | string values stay in your buffer instead of a second pool — but **the buffer is rewritten** (so `source()` is gone), and it is *not* faster: see the per-request table |
| you want to edit, or parse straight into a mutable tree | `value::parse(body)` | builds the mutable document directly, at about twice the read path |
| the byte offset of a failure matters | add `ec, bad_pos`: `doc::parse(body, ec, bad_pos)` | the same path with one more out-parameter |

### Which handle for what

| You want | Hold | Size |
| --- | --- | --- |
| read, zero copy | `doc` as the owner, `view` as the cursor | 56 B / 16 B |
| edit | `value` as the owner, `value_ref` as the cursor | 8 B / 16 B |
| cross over | `to_value()` on a `doc` / `view`, and `root()` back | one bulk copy, once |

## At a glance

| | |
|---|---|
| Parse | **0.99×–1.00×** of the bundled C kernel in a direct A/B, i.e. no interface tax (0.89×–1.01× inside the six-way loop, whose kernel column only resolves ±20%); **6.2×–27.1×** faster than the ergonomic C++ baseline; **0.78×–1.19×** of the SIMD parser — behind it on the one shape its two-stage scan is built for (`tw_indent`), level on two, ahead on two; **1.13×–5.04×** faster than RapidJSON's DOM parser (2.88×–4.05× once both DOMs are walked) |
| Serialize | **2.0×–24.0×** faster than the ergonomic C++ baseline through `dump()`, and **2.2×–26.9×** through the buffer-reusing `dump_view`/`dump_to`, **1.7×–10.3×** faster than a hand-written serializer; `dump_view`/`dump_to` land at **0.93×–0.98×** of the kernel, while `dump()` pays one zero-fill (REST +9%); **2.25×–7.76×** faster than RapidJSON's writer compact, **1.97×–5.19×** at indent 2 |
| Read path | zero copy by construction: a 16-byte handle, no allocation, no string copy; indexing, iteration and path lookup never materialize a node |
| Default mode | `parse(s)` already copies nothing (`drop`) and is the fastest path; `keep` buys `source()` back for one copy (+7% on REST); `has_source()` reports which one you have |
| Write path | `create → mutate → dump` on a kernel-owned mutable document; a scalar write is in place (no node per assignment), `push_back`/`emplace_back`/`add` land in one kernel call, and the full edit vocabulary (`insert`, `erase`, `clear`, `merge_patch`, `update`) plus one-line `MJS_FIELDS` struct mapping |
| Ease of use | 18 scenarios compared line by line against the ergonomic C++ baseline: **none needs more code**, 7 read the same, 11 are shorter or stricter |
| Dependency | one header plus one bundled C file; no package manager, no kernel version to match |
| Footprint | `view` 16 B, `value_ref` 16 B, `value` 8 B (it owns a document, not a node tree), `doc` 56 B, `path` 32 B; C++17 or later; `-fno-exceptions -fno-rtti` buildable |
| Evidence | **689** runtime assertion sites + **110** compile-time assertions (`bash dev/assert_count.sh` recounts them); **5 022 872** checks in the conformance run alone; **1 827** method × handle × state cells; 10 benchmark corpora (12.6 MB) + 14 real-protocol payloads (300 KB, 7 519 nodes) + 125 fuzz inputs; 3-way differential; ASan + TSan + UBSan; 32-bit; 3 compilers; **19** gates plus a perf gate; 9 CI jobs |

## Why this library

1. **No interface tax on reading.** `doc::parse` is the kernel call, a BOM skip, and a destructor — nothing else. Five corpora, 40 alternating rounds each: **0.99×–1.00×** of the kernel. Nothing in the layer walks the document twice, and nothing allocates per node.
2. **No interface tax on writing, either.** Bytes come out of the kernel writer straight into the buffer you keep: **0.93×–1.02×** of the kernel for `dump_view`/`dump_to`, and **2.2×–26.9×** faster than the ergonomic baseline. The document side matches: a scalar write through a held handle is **1.04×** of the kernel's own `set_*` (0.28 ns, A/B in one loop), `push_back(int)` is one kernel call, and an assignment allocates nothing — an earlier version built a node per write and grew by 23 bytes per write.
3. **The fast default is the default.** `parse(s)` drops the source copy, so a service gets the fast path by writing the obvious line — and `has_source()` reports whether the text can still be replayed, instead of making the caller remember which overload it used.
4. **Zero-copy reads are structural, not a mode.** `doc` and `view` are 16-byte cursors. `d["a"]["b"]`, `find_path("a.b[2]")`, `items()`, `elements()` and a subtree `dump()` allocate nothing; there is no "fast mode" to remember to turn on.
5. **Writing is one line and no extra objects.** `value` owns a mutable kernel document (8 bytes: one pointer; `nullptr` is the null value), and `value_ref` is the cursor into it — so `v["a"]["b"] = 1` reads like the ergonomic baseline and still costs one node.
6. **One header, one pinned kernel.** `minijson.h` plus `third_party/yyjson/{yyjson.h,yyjson.c}`. No package manager, no ABI to match, no version drift: the kernel is in the tree, at a version that cannot move under you.
7. **Honest failure modes.** No exceptions, no RTTI, reads are thread-safe under TSan, and every axis where this library loses is measured and listed with its cause (§Where this library is not the fastest).
8. **The escape hatch is fenced off.** Hand-written hot scans get the kernel pointer from `mjs::detail::raw()`. It lives in `detail` because it tracks the kernel: no kernel type appears on the public surface, so a kernel upgrade never breaks your code.

## What this library is

Three types and one cursor, one header, no overlap between them:

- **`mjs::doc`** owns a parsed, immutable document (56 bytes). By default it keeps **no** copy of your input (`drop`), so its allocation count matches the bare kernel; `keep` adds one copy when you need `source()` back. It is the only owner.
- **`mjs::view`** is a non-owning cursor into a document — two pointers, 16 bytes, copyable like an iterator. `doc::root()` gives you one; every navigation step gives you another.
- **`mjs::value`** owns a mutable document, for when you need to build JSON rather than read it (8 bytes: one pointer to the kernel's mutable document). `valid()` answers "do I hold a document at all", so a failed `parse` is detectable without inventing a sentinel value.
- **`mjs::value_ref`** is a 16-byte mutable cursor into a `value` — what `operator[]`, `find`, `get` and `find_path` hand back. Writing through it edits the document in place, so `v["a"]["b"] = 1` is still one line. `to_value()` on it materializes an independent subtree.

Navigation on `doc` and `view` is zero-copy: `d["a"]["b"]` walks kernel pointers and returns a cursor, never an intermediate object. `value` is not: it owns its bytes, and copying one deep-copies the document.

So "which type do I hold" is answered by structure, not taste: **read with `view`, edit with `value`/`value_ref`**, and cross over with `to_value()` only at the moment you have decided to edit.

## Why this design

There are three ways to get a fast JSON library in C++, and the first two each cost you something:

| Approach | What you get | What it costs |
| --- | --- | --- |
| A fast C kernel on its own | kernel speed | you hand-write C-style traversal; no modern API |
| An ergonomic C++ library | a pleasant API | 6.2×–27.1× slower parsing, 2.2×–26.9× slower writing, one allocation per node |
| A thin layer over a fast kernel (this one) | kernel speed **and** the API | 0.93×–1.02× of the kernel; never more than one zero-fill |

The third row is the whole design: the layer may never cost more than a copy, and where it does cost a copy, the API offers a path that does not take it (`source_policy::drop`, `dump_view`, `dump_to`).

Two other shapes were built and measured before this one, which is why this document can state their limits as facts rather than opinions:

- **Writing the parser from scratch** reached 0.9×–1.1× of the SIMD parser after a long campaign, and still lost on the corpora that matter.
- **Wrapping the SIMD parser** matched it on parsing but had nothing to serialize with: that parser ships no writer, so writing stayed hand-written — and hand-written C++ serialization is 2.8×–10.4× slower than a tuned C writer (measured in the tables below).

## Naming: the verb tells you the cost

One rule, applied everywhere:

| Verb | Meaning | Allocates |
| --- | --- | --- |
| `parse` / `parse_insitu` / `reload` / `reload_insitu` / `adopt` | build a document | yes, once (the input copy is opt-in) |
| `keep_source` / `comments_on` | turn on exactly one parse switch, as a `parse_opts` | no |
| `operator[]`, `find_path`, `items`, `elements` | navigate | no |
| `mjs::index(arr)` | turn an array into a random-access vector | yes, one vector |
| `is_*` | ask the type | no |
| `as<T>` / `sv` | read a scalar | `sv` no, `as<std::string>` yes |
| `dump` | serialize into a fresh `std::string` you own | yes, once (plus one copy) |
| `dump_view` / `dump_to` | serialize into a reused or caller-owned buffer | no |
| `operator=` on a `value_ref` | overwrite this node in place | no (a string still lands in the arena) |
| `push_back` / `emplace_back` / `add` / `insert` | append or insert one node | yes, one node (object keys are copied) |
| `erase` / `clear` / `merge_patch` / `update` | remove / empty / merge | no |
| `size`, `empty`, `contains`, `valid`, `has_source` | ask a question | no |

No aliases are kept for compatibility. There is exactly one name per operation, and it is the name that describes what it costs.

One name needs a gloss: **`insitu` is the kernel's word for *in situ* (in its original place)** — the kernel decodes escapes directly over the bytes you handed it and therefore rewrites them. That is not what `adopt` does (it only takes ownership, the bytes stay untouched), and it is not C++'s `in_place` (which constructs an object inside storage you provide).

### Why the two sides are not mirror images

Symmetry is not a goal; it follows ownership. Three asymmetries, and the reason for each:

- **`find` is on `value` / `value_ref`, not on `view` / `doc`.** On a read-only handle `operator[]` already returns an invalid view when the key is absent (`minijson.h:884`), so it *is* `find`. On a writable handle `operator[]` inserts on a miss, which is the one reason `find` has to exist as a separate name.
- **`adopt` / `parse_insitu` / `reload_insitu` are on `doc`, not on `value`.** They exist to skip the input copy for a document that only reads. A `value` copies into a mutable arena anyway, so `parse_insitu` saves nothing measurable — 340–357 ns against 324 ns for plain `parse` on the 656 B order body — and the overload would be growth with no payoff.
- **Only `-1`, `2`, `4` are kernel layouts.** The kernel writes compact and two-space; every other non-negative indent goes through this library's own writer, as `## Where this library is not the fastest` says.

The second positional argument is `parse_opts` on every handle and every overload: `mjs::keep_source()` and `mjs::comments_on()` are the one-switch spellings, and 3.0.0 deleted the four convenience overloads that used to put `source_policy` in that slot on `doc` and `comments` on `value` (`docs/PLAN-3.0.0-surface.md`).

## The four write paths

Serialization is where an interface layer usually loses its speed: encode into a temporary, grow it, copy it into the return value. Three of the four paths here skip that entirely — the kernel writes once, into the buffer that will be returned or reused.

| Path | Buffer | Allocation per call | Extra copy | Cost vs bare kernel (REST, ns/op) |
| --- | --- | --- | --- | --- |
| `dump()` | new `std::string` you own | 1 (thread-local scratch reused) | 1 | 239.7 vs 211.2 → +13% |
| `dump_view()` | thread-local, reused | 0 after first call | 0 | 206.3 vs 211.2 → −2% |
| `dump_to(char*, size_t)` | yours; `cap >= output + 8 × nesting + 16` keeps it to one write | 0 | 0 | 212.0 vs 211.2 → 0% |
| `dump_to(std::string&)` | yours, reused | 0 when capacity is enough | 1 | 216.0 vs 211.2 → +2% |

Three rules keep this honest:

- `dump_view()` returns a `std::string_view` into a per-thread buffer, valid until the next dump on that thread. Copy it out, or use `dump_to`, if you need it longer. `dump()` never hands back borrowed memory — it always returns a string you own.
- Every path accepts **any subtree**, not just the root: `d["items"].dump_to(buf, cap)` is one kernel call over that node.
- `indent` is `-1` (compact), `2` or `4` for the kernel's own layouts. Any other non-negative value still works: the kernel writes compact and this library inserts the whitespace, so every escape and every digit still comes from the kernel (`dev/write_api_test.cpp` N1–N3 assert that stripping whitespace gives back the kernel's bytes exactly), but it costs 3×–5× the compact time. Use `-1`, `2` or `4` on a hot path.

Sizing has two paths, and they are not the same trick:

- **`doc`/`view`** start from `max` of the kernel's own read size for that document and this thread's last output for the same indent, plus `8 × 64 + 16` bytes — the kernel's writer keeps its container stack at the end of the buffer, so it needs `output + 8 × nesting depth + 16`, and 64 levels of headroom covers every message seen so far. That is one kernel pass in the common case; a miss costs exactly one extra pass, because the retry jumps straight to the safe bound instead of doubling blindly.
- **`value`** has no source text to consult, so it starts from the largest output this thread has produced so far plus the same fixed margin, and multiplies when that is not enough.

## Writing: every verb, and what it costs

The read side is where a thin wrapper has an easy time. The write side is where they usually lose: they build a temporary value and copy it in, and they rebuild the node on every scalar assignment — which also leaks, because the replaced node never returns to the arena. Both are gone here. A scalar assignment is the kernel's own in-place `set_*`, so the node keeps its address; `push_back(int)` and `emplace_back()` are one kernel call each; and the whole edit vocabulary is the kernel's own.

One action per iteration, on this machine (2 cores), median of three full runs, minimum of five rounds inside each run:

| Action | minijson | bare kernel | vs kernel | vs the ergonomic baseline |
| --- | --- | --- | --- | --- |
| Overwrite a scalar through a held handle | 0.27 ns | 0.28 ns | **1.04×** | 107× faster than its 28.8 ns |
| `v["k"] = 1`, key looked up every time | 9.71 ns | 7.55 ns | 1.29× slower | 3.0× faster than its 28.8 ns |
| Build a 1 000-int array, held handle | 1.85 ns/element | 1.84 ns/element | **1.01×** | 22.2× faster than its 41.2 µs |
| Build a 1 000-int array, `v["a"].push_back(i)` each time | 3.12 ns/element | — | — | — |
| Build a 100-key object with `add` | 6.20 ns/key | 5.63 ns/key | 1.10× slower | 12.0× faster than its 74.7 ns |
| Build a 100-key object with `operator[]` | 152 ns/key | — | — | 2.0× slower than its 74.7 ns |
| Struct → object, one `MJS_FIELDS` line | 125.5 ns | 67.6 ns (same sequence, hand-written) | 1.86× slower | **6.5× faster** than its 6 hand-written fields (820 ns) |

Three things to read off that table:

- **A held handle writes at the kernel's own cost, measured A/B inside one loop.** 0.27 ns against 0.28 ns is the entire action, so an interface tax would show up as a whole nanosecond, not as noise; the gap is the measurement's own resolution.
- **`v["a"].push_back(i)` in a loop re-looks-up `"a"` every iteration.** That is the 3.12 against 1.85: 1.7× the cost, all of it key scanning, none of it the layer. The rule is the read side's rule — hold the handle.
- **`add()` is 1.10× the kernel, and that is the honest floor.** The kernel's `obj_add_int` stores your key pointer without copying, so it is only safe when the key outlives the document; `add()` takes a temporary `std::string` key and therefore must copy it. The copy is the price of keeping a lifetime rule out of the API. And `operator[]` on a 100-key object is 152 ns/key because a kernel object is a linked list: `add()` appends in O(1), `[]` has to scan. **The struct-mapping row is the one place where hand-writing the same kernel sequence wins, and it is a different race than the one that matters.** Reflecting a struct goes through one generic visitor and one `value_ref` handle per field, which is 1.86× what six hand-written `strncpy`+`insert` calls cost (125.5 ns against 67.6 ns) — about 9 ns per field. Against the ergonomic baseline the ordering flips completely: six hand-written nlohmann assignments cost 820 ns, so one `MJS_FIELDS` line is **6.5× faster** than writing the fields out by hand. An earlier revision of this table reported 1 010 ns and "1.2× slower" for this row: that measurement overwrote a single long-lived document 200 000 times, which measures nothing but the kernel's grow-only arena (the bare kernel costs 0.85 µs/op in that same shape, five times what it costs here with a fresh document). Both sides of this row now build a fresh document and a fresh object per iteration, and both include the same read-back.

The verbs, in full. All of them exist on `value` and on `value_ref`, with the same names and the same meanings:

| Verb | Does | Notes |
| --- | --- | --- |
| `v["k"] = x` / `v[i] = x` | find or create the node, then overwrite it in place | the node's address never changes |
| `push_back(x)` | append one value to an array, hand back the node it appended | scalars, strings, `value`, `value_ref`, containers, structs; the handle is the array element itself |
| `emplace_back()` | append one empty node and hand it back | `v.emplace_back()["id"] = 1` |
| `add(key, x)` | append one object member, no duplicate check | O(1) per key |
| `insert(i, x)` | insert at index; past the end appends | O(1) at the end |
| `erase(key)` / `erase(i)` | remove one member / element | returns whether it existed |
| `clear()` | empty the container this node holds | a scalar is left alone |
| `merge_patch(other)` | RFC 7396: objects merge, `null` deletes a key, other types replace | the standard PATCH semantics |
| `update(other)` | shallow member merge | one `operator[]` per member |

Structs and containers map both ways with one line each. `struct Person { std::string name; int age; MJS_FIELDS(name, age) };` gives you `mjs::value v(person);`, `v["p"] = person;` and `Person back = v["p"].as<Person>();`. Fields missing from the JSON keep the default you wrote in the struct; fields it does not know are ignored. `std::vector<T>`, `std::map<K, V>`, nested structs and `std::vector<struct>` all go through those same two functions. A struct that uses `MJS_FIELDS` must live at namespace scope: the macro defines a member template, and a function-local class cannot have one.

## Performance: six libraries, one process

All numbers below come from one binary, one process, one machine. This machine has 2 cores, and cross-process variance on it is ±20%–40%, so a single-process comparison is the only honest way to compare.

- Corpora: `twitter` 0.43 MB, `tw_indent` 1.40 MB, `nums` 2.31 MB, `s32` 0.96 MB, `esc` 3.19 MB.
- `minijson view` is this library's read path in its default mode (`source_policy::drop`) — what a service gets without asking. `minijson value` is the owning mutable document (kernel read plus one bulk copy into a mutable arena).
- Six comparison configurations are compiled into the same process: the SIMD parser, the ergonomic C++ baseline, the bundled C kernel driven directly, RapidJSON, and a hand-written serializer over the SIMD parser's DOM (that parser ships no writer, so this is the only serializer that design can offer). RapidJSON is header-only and is picked up from `RAPIDJSON_INC`; when it is not configured the column prints `—`, never `0.0000`.
- Times are ms, **median of three independent runs, each cell the minimum of five 60-iteration rounds**; every run alternates all participants round by round, in both directions (see §How these numbers are produced).
- `vs nlohmann` / `vs simdjson` / `vs RapidJSON` / `vs kernel` are speed-up factors of `view` against that column: above 1.0 means this library is faster. The `kernel` column is the bundled kernel itself, so its factor measures the interface tax, not a competitor. Every participant with its own timing column has its own ratio column — no cell is left for the reader to divide by hand.

### Parse (ms, lower is better)

| Corpus | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs RapidJSON | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2063** | 0.3322 | 0.2032 | 4.4731 | 0.2073 | 0.7761 | 21.68× | 0.98× | 3.76× | 1.00× |
| tw_indent (1.40 MB) | **0.4058** | 0.5342 | 0.3146 | 7.5820 | 0.4060 | 1.2052 | 18.68× | 0.78× | 2.97× | 1.00× |
| nums (2.31 MB) | **1.6467** | 3.0855 | 1.8090 | 30.7771 | 1.4597 | 4.8449 | 18.69× | 1.10× | 2.94× | 0.89× |
| s32 (0.96 MB) | **0.2552** | 0.3819 | 0.2504 | 6.9160 | 0.2558 | 1.2859 | 27.10× | 0.98× | 5.04× | 1.00× |
| esc (3.19 MB) | **2.8914** | 3.1507 | 3.4392 | 17.9485 | 2.9083 | 3.2633 | 6.21× | 1.19× | 1.13× | 1.01× |

Reading this table: parsing is **6.2×–27.1× faster than the ergonomic C++ baseline**, and **0.89×–1.01× of the bundled kernel as measured inside this six-way loop** — but a dedicated `view`-vs-kernel A/B over the same corpora returns **0.990×–1.003×** (§How these numbers are produced), so read the interface layer as costing nothing on the read path and the `nums` cell of the kernel column (0.89×) as this loop's own allocator state, not a layer cost. Against the SIMD parser it ranges **0.78×–1.19×**: that parser's two-stage scan wins on the one shape it is built for (`tw_indent` 0.78×), the kernel's reader is level on `twitter` and `s32` (0.98×), and ahead on `nums` and `esc` (1.10× and 1.19×). This is a kernel-level difference, not a layer cost — the same numbers appear when the kernel is called directly. RapidJSON's DOM parser is **1.13×–5.04× slower than `view`** here (0.78 ms against 0.21 ms on `twitter`, 5.04× on `s32`) — the widest gap any participant shows on parse. `minijson value` pays for the mutable document it builds: **1.09×–1.87×** the read path.

### Parse + full traversal (ms)

| Corpus | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs RapidJSON | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2892** | 0.6073 | 0.3048 | 4.5197 | 0.2704 | 0.8336 | 15.63× | 1.05× | 2.88× | 0.93× |
| tw_indent (1.40 MB) | **0.4880** | 0.8121 | 0.4164 | 7.5522 | 0.4688 | 1.2715 | 15.48× | 0.85× | 2.61× | 0.96× |
| nums (2.31 MB) | **2.4022** | 5.8140 | 2.5700 | 31.2155 | 2.2024 | 5.3751 | 12.99× | 1.07× | 2.24× | 0.92× |
| s32 (0.96 MB) | **0.3288** | 0.4494 | 0.3246 | 6.7470 | 0.3165 | 1.3331 | 20.52× | 0.99× | 4.05× | 0.96× |
| esc (3.19 MB) | **3.0370** | 3.2592 | 3.5541 | 16.7525 | 3.0188 | 3.3524 | 5.52× | 1.17× | 1.10× | 0.99× |

Traversal adds **5%–46%** over parsing and allocates nothing: no node objects, no strings, no vectors. Iterating a `view` is pointer stepping through the kernel's own arrays. On `nums` (a 2.31 MB array of doubles) the walk is the expensive part of the row — which is why the `value` column looks comparatively cheaper there: it pays the walk once, at build time. RapidJSON narrows to **1.10×–4.05×** of `view` once its own DOM is walked too: its walk is cheaper than its parse on every corpus, so the gap shrinks, but the ordering never changes.

### Serialize, compact (ms, lower is better)

| Corpus | minijson `view` | minijson `value` | hand-written / simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs RapidJSON | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.1353** | 0.1673 | 0.6686 | 1.2828 | 0.1297 | 0.6802 | 9.48× | 4.94× | 5.03× | 0.96× |
| tw_indent (1.40 MB) | **0.1508** | 0.1677 | 0.6692 | 1.2866 | 0.1335 | 0.6828 | 8.53× | 4.44× | 4.53× | 0.89× |
| nums (2.31 MB) | **1.0604** | 1.2569 | 4.3416 | 6.6855 | 1.0268 | 4.7982 | 6.30× | 4.09× | 4.52× | 0.97× |
| s32 (0.96 MB) | **0.0980** | 0.1522 | 1.0069 | 2.3481 | 0.0997 | 0.7603 | 23.96× | 10.27× | 7.76× | 1.02× |
| esc (3.19 MB) | **2.6235** | 2.2581 | 4.4079 | 5.3842 | 2.7306 | 5.8904 | 2.05× | 1.68× | 2.25× | 1.04× |

### Serialize, indent 2 (ms)

| Corpus | minijson `view` | minijson `value` | hand-written / simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs RapidJSON | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2252** | 0.2544 | 0.9892 | 1.5388 | 0.2141 | 0.9091 | 6.83× | 4.39× | 4.04× | 0.95× |
| tw_indent (1.40 MB) | **0.2357** | 0.2525 | 0.9642 | 1.5408 | 0.2168 | 0.9295 | 6.54× | 4.09× | 3.94× | 0.92× |
| nums (2.31 MB) | **1.5747** | 1.6924 | 6.3806 | 9.0061 | 1.4939 | 6.3915 | 5.72× | 4.05× | 4.06× | 0.95× |
| s32 (0.96 MB) | **0.1578** | 0.2058 | 1.1831 | 2.6214 | 0.1238 | 0.8197 | 16.61× | 7.50× | 5.19× | 0.78× |
| esc (3.19 MB) | **2.9901** | 2.8040 | 4.6294 | 5.8085 | 3.0087 | 5.8982 | 1.94× | 1.55× | 1.97× | 1.01× |

Writing is where the interface layer earns its keep: **2.0×–24.0× faster than the ergonomic C++ baseline** and **1.7×–10.3× faster than a hand-written serializer**, because the bytes come out of a C writer tuned for exactly this. Against the bundled kernel the compact path lands at **0.89×–1.04×** and the indent-2 path at **0.78×–1.01×**. RapidJSON's writer is **2.25×–7.76× slower than `view`** compact and **1.97×–5.19×** at indent 2 (compact: 0.76 ms against 0.098 ms on `s32`). What is left is not a copy but a zero-fill: this column is `dump()`, which must hand back an owning `std::string`, and C++17 `resize()` initialises every byte before the kernel writes over it. `dump_view()` and `dump_to()`, which give the kernel a buffer that is already sized, do not pay that (see the REST table: 0.93×–0.98× of the kernel).

Every row is printed only when a same-run byte check says `yes`: compact, indent-2, the `value` writer and the kernel's own writer are compared byte for byte on each corpus, and the parsed document is compared node by node against the kernel's.

### The per-request case: one 656-byte body

Throughput tables hide what services actually pay: a fixed per-document cost that does not shrink with the document. This measures one order-like response body — nested object, four-element array of objects, UTF-8 strings, integers, booleans — 200 000 times per round, median of five rounds.

| Operation | ns/op | vs bare kernel |
| --- | --- | --- |
| `yyjson_read` + free (kernel) | 346.5 | baseline |
| `mjs::doc::parse` (default, `drop`) | **348.2** | +1% |
| `mjs::doc::parse` (`keep`, opt-in) | 369.0 | +7% |
| `mjs::doc::parse_insitu` (timed with the hand-off `std::string`) | 368.0 | +6% |
| `yyjson_val_write` + free (kernel) | 220.7 | baseline |
| `yyjson_val_write_buf` (kernel, caller buffer) | 211.2 | −4% |
| `mjs::doc::dump_to(char*)` | **212.0** | −4% |
| `mjs::doc::dump_view()` | 206.3 | −7% |
| `mjs::doc::dump_to(std::string&)` | 216.0 | −2% |
| `mjs::doc::dump()` | 239.7 | +9% |
| subview `dump()` (the `items` array) | 133.4 | — |
| subview `dump_to(char*)` | 100.9 | — |

The round trip is **348 ns in, 212 ns out** with the default parse plus `dump_to(char*)`, against 347 ns and 221 ns for calling the kernel by hand. A single core with nothing else to do therefore completes about **1.8 million** round trips per second; the layer is worth a few ns per side on small documents, and its cost stays flat on large ones because nothing in it scales with node count.

### Behind an HTTP service: the per-request recipe

REST is the shape the table above was measured for: many small documents, both directions, latency instead of throughput. There this header costs **+1% reading and −2% writing** against calling the kernel by hand. Five rules decide whether a service actually sees those numbers.

```cpp
mjs::err ec{}; size_t at = 0;
auto req = mjs::doc::parse(std::string_view{conn.body}, ec, at);  // +1% over the kernel
if (!req) return reply_400(conn, ec, at);                        // ec and at go into the body
mjs::value resp;                                                 // build the answer
resp["order"]["id"] = req["order"]["id"].as<int64_t>(0);
resp.dump_to(conn.out);                                          // overwrites, keeps capacity: no clear()
                                                                 // (dump_to(conn.out, 2) for indent-2)
conn.write(conn.out);                                            // one uv_write, no extra copy
```

1. **Never hold a `dump_view()` across an `await`.** It answers with a `std::string_view` into a **thread-local** buffer, and the next dump on that thread overwrites it. The next libuv callback on that thread normally runs before your write completes, so either write it with no suspension point in between, copy it out (`std::string(dump_view())`), or use `dump_to(conn.out)` and hand the string you own to the socket.
2. **Do not reach for `parse_insitu` on the request path.** It takes `std::string&&`: the document takes ownership of the body buffer, so that buffer cannot carry the next request, and its row above is **+6%, not a saving** — the copy it removes is the few hundred bytes you had already paid moving them off the socket. It earns its place on a large, memory-bound body that would otherwise pay for a second pool.
3. **Parse into `doc`; build with `value`; cross only where you must.** `value::parse` builds the mutable tree directly at roughly twice the read cost, and `to_value()` copies a whole tree in one go. An endpoint that only echoes a field back pays for a mutation it never performs.
4. **One `doc` per request, one writer per `value`.** Concurrent `dump` on a shared `doc` and one `view` per thread are TSan-clean (gate step 11, `dev/tsan.cpp`); concurrent writes to one `value` are outside the contract, and the failure mode is a damaged document rather than an exception. A libuv loop per thread already gives you exactly one writer, so this costs nothing to obey.
5. **Keep the JSON in one translation unit.** This header costs **≈1.2 s more per translation unit** than the bare kernel does (1.4–1.6 s against 0.26 s, `-fsyntax-only`, C++23), so include it in the HTTP layer rather than in every file that happens to touch a byte.

What a REST layer still has to supply itself: **RFC 6901 JSON Pointer** — `find_path` speaks this library's own `a.b[2].c`, not `/a/b/2`; **RFC 6902 JSON Patch** — only the RFC 7396 merge semantics are here; **incremental encoding** — every `dump*` writes one whole document, so page long lists or drive the kernel's writer per element; and any escaping policy past the kernel's default, since unicode escaping is not exposed. The full call-surface contract for a service — what to use, what to keep out of the request path, and why each one costs what it costs — is in [`docs/REST-SURFACE.md`](docs/REST-SURFACE.md).

### Random index into a 1 000-element array (ns per lookup)

The tables above measure whole documents going through a pipeline once. This one measures the opposite shape: one document, queried over and over at random subscripts. It is the only place in this README where an interface layer changes the complexity class, so it gets its own table (`dev/bench_index.cpp`, same participants, one process, one shared index sequence).

| Access | minijson `view` | `view` + `mjs::index` | minijson `value` | `value` + `mjs::index` | simdjson `at()` | nlohmann | yyjson (kernel) | RapidJSON |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 000 objects, `a[k]["id"]` | 751.5 | **4.8** | 652.6 | 8.3 | 696.4 | 13.5 | 734.6 | 6.1 |
| 1 000 integers, `a[k]` | 3.7 | **3.3** | 514.0 | 3.5 | 277.5 | 2.7 | 3.2 | 2.4 |

- **Objects: `mjs::index` is 156× faster than reading through the document**, and 2.8× / 1.3× faster than nlohmann / RapidJSON, which store array elements contiguously and index them in O(1) by construction. The 751.5 ns cell is what an O(i) walk costs: the kernel's array becomes a node chain the moment one element is a container, so a lookup near the end walks ~500 nodes.
- **Integers: there is nothing left to win.** A scalar-only array is flat in the kernel, so `a[k]` is already `first + k`. nlohmann (2.7) and RapidJSON (2.4) sit marginally ahead of `view` (3.7) because their element holds the number inline while ours carries a type tag; `mjs::index` closes that to 3.3 — level with the kernel's own 3.2.
- **simdjson's `at()` is linear even in its DOM** (277.5 ns on integers, 696.4 on objects): it walks its iterator to the requested element. That is the API it chose to offer, not a statement about its parsing speed, which is the fastest column in §Parse.
- **A mutable `value` pays the walk on every read** (514.0 ns on integers): the kernel's mutable array is always a chain. That is why `mjs::index` is not an optimization there but the normal way to read repeatedly.
- **Every row is also a correctness check.** All six libraries read the same 2 000 subscripts and must produce the same sum; the program prints `same yes` per shape and refuses to report a cell otherwise.

### How these numbers are produced

The benchmark (`dev/bench.sh`, `dev/bench_rest.cpp`) is part of the repository, and two details of its method matter for reading the tables:

- **All participants are timed in the same round, alternating, and the round alternates direction.** Timing one library at a time lets whichever column runs first heat the allocator into a state that suits it, and then the same code measured next runs cold: on `nums` that produced "the C++ wrapper parses 29% faster than the kernel it wraps", which is impossible. Alternating both orders removes most of it. Verified independently: a two-participant head-to-head (`view` vs the kernel call it wraps, 40 alternating rounds, min of each) gives **0.990×–1.003×** on all five corpora. Six participants in one loop still leave a residue — the `vs kernel` column reports 0.89× on `nums` while that head-to-head reports 1.000× — which is why that column is read as ±10%–20%, and why the head-to-head is the number quoted for the interface tax.
- **Each cell is the median of three full runs, and each of those is the minimum of five rounds**, because single runs on this machine move by up to 20% per cell. The `vs kernel` column inside the six-way loop is therefore the honest resolution limit: read 0.89×–1.01× as "identical" (the direct A/B above is what settles it), and read the 0.78× cell as a noise-floor artifact of a column that cannot resolve better than ±10%–20% on a 2-core box.
- **The write side is measured separately** (`dev/bench_write.cpp`, also driven by `dev/bench.sh`): it answers "what does one assignment, one `push_back`, one new key cost" rather than "how many MB/s", because those two questions have different denominators. `dev/perf_gate.sh` turns the resulting ratios into a pass/fail gate that runs in CI.
- **The random-index table has its own harness** (`dev/bench_index.cpp`, also driven by `dev/bench.sh`; its minijson-vs-kernel cells are gated in `dev/perf_gate.sh`): one document, one precomputed index sequence shared by all six libraries, the minimum of 20 rounds, and no cell is printed unless all six sum to the same value.

## Where this library is not the fastest

Every entry below is measured, and every one has a known cause:

1. **Parsing is 0.78×–1.19× of the SIMD parser — behind on one corpus, level on two, ahead on two.** Its two-stage scan wins where the shape suits it: `tw_indent` (0.78×), the whitespace-heavy one. `twitter` and `s32` land at 0.98× — level — and the kernel's reader is ahead on `nums` (1.10×) and `esc` (1.19×). Kernel-level difference, not a layer cost: the same numbers appear when the kernel is called directly.
2. **`dump()` is 0.89×–1.04× of the kernel on compact output and 0.78×–1.01× on indent-2, i.e. up to 22% behind on the worst cell (`s32`, indent-2).** Returning a `std::string` means its bytes have to be zero-filled by `resize()` before the kernel writes over them; that is one memset of the output size. `dump_view()` and `dump_to()` hand the kernel a buffer that is already sized and land at 0.93×–0.98× of the kernel.
3. **The owning document costs 1.09×–1.87× the read path.** `value::parse` runs the kernel reader, then asks the kernel for one bulk copy of its document into a mutable one — no second parse, no input copy, but a mutable document is an arena: nothing returns to the allocator on `erase`, and indexing a mutable array is O(i) (a scalar-only read-only array is O(1); `mjs::index` covers the rest, §Performance). Build a wide object with `add()` (O(1) per key) rather than `operator[]`, which has to scan it.
4. **Only `-1`, `2`, `4` are the kernel's own layouts.** Any other non-negative `indent` is the kernel's compact output with whitespace inserted: every escape and every digit still comes from the kernel, and the gate asserts the byte-level equivalence by stripping whitespace back out — but the pass costs 3×–5× the compact time.
5. **`operator[]` on an object is a kernel key scan.** One lookup is cheap; a loop that re-indexes a wide object by the same key is O(n) per access. Hold the `view` (or the `value_ref`) once instead of re-finding it.
6. **One path is bounded by the C++ stack, not the kernel.** `to_value()` converts node by node recursively (20 000 levels fit an 8 MB stack). Parsing into a `doc`, and the kernel's bulk copy behind `value::parse`, are not bounded: 200 000 levels parse fine. For untrusted input, call `mjs::nesting_depth(s)` first — one pass, brackets inside strings ignored.
7. **Integers outside 64-bit range become doubles.** The kernel degrades them rather than rejecting them; detecting that in a full-tree scan costs more than it is worth. `1e400` is still rejected.
8. **On a flat scalar array, `a[k]` is 1.4×–1.5× nlohmann's and RapidJSON's random access** — 3.7 ns against 2.7 and 2.4. Their element stores the number inline; ours carries a type tag and a document pointer. Both are constant time, so the gap is 1.3 ns of dispatch per lookup; `mjs::index` closes it to 3.3 ns, level with the kernel's own 3.2. This is the only per-lookup cell measured here where those two libraries are ahead.
9. **`add()` copies object keys, `operator[]` scans for them, and `MJS_FIELDS` pays a visitor tax.** 1.10× the kernel per key for `add`, because the kernel's `obj_add_*` borrows your key pointer and `add()` accepts a temporary; 152 ns/key for `operator[]` on a 100-key object, because a kernel object is a linked list; 1.86× the hand-written kernel sequence for struct mapping (9 ns per field over six fields), because each field goes through the visitor and one `value_ref`. All three are measured in §Writing, all three have a workaround (hold the handle, use `add`, write the fields out if six nanoseconds per field decides your workload), and the struct path is still 6.5× faster than hand-written nlohmann.

## Every call ends in the kernel

A thin wrapper is worth the claim only if you can point at the kernel calls. This is the audit — every public entry point with the `yyjson` call it ends in. It is a complete list, not a sample:

| Public surface | Ends in |
| --- | --- |
| `doc::parse` (every overload), `doc::parse_insitu`, `doc::reload` | `yyjson_read_opts` — `YYJSON_READ_INSITU` for `parse_insitu`, `YYJSON_READ_ALLOW_COMMENTS` for `comments::allow`; `source_policy::keep` adds one local copy of the input so `source()` can replay it |
| `is_null` … `is_object`, `is_structured`, `type()` | `yyjson_is_null/_bool/_int/_uint/_real/_str/_arr/_obj`, `yyjson_get_type` |
| `as<T>()`, `operator T()`, `sv()` | `yyjson_get_bool`, `yyjson_get_sint`, `yyjson_get_uint`, `yyjson_get_real`, `yyjson_get_str`, `yyjson_get_len` |
| `operator[](std::string_view)`, `get(key, ec)`, `contains(key)` | `yyjson_obj_getn` |
| `operator[](size_t)` | `yyjson_arr_get` |
| `size()`, `empty()`, `begin()` / `end()` | `yyjson_obj_size`, `yyjson_arr_size`, `yyjson_obj_iter_init/_next`, `yyjson_arr_iter_init/_next` |
| compiled path (`mjs::path p("a.b[2].c")`, then `d[p]`) | one `yyjson_obj_getn` / `yyjson_arr_get` per segment, nothing else |
| `dump(indent)`, `dump_view(indent)`, `dump_to(char*, cap)`, `dump_to(std::string&)` on `doc` / `view` | `yyjson_val_write_opts`, `yyjson_val_write_buf` |
| the same four on `value` / `value_ref` | `yyjson_mut_val_write_opts`, `yyjson_mut_val_write_buf` |
| `value::parse`, `doc::to_value()`, `value` copy constructor | `yyjson_read_opts` + `yyjson_doc_mut_copy` / `yyjson_mut_doc_mut_copy` — one bulk kernel copy, not a re-parse |
| `= nullptr`, `= true`, `= 1`, `= 1.5`, `= "s"` on a handle | `yyjson_mut_set_null`, `_bool`, `_sint`, `_uint`, `_real`, `_strncpy` |
| `push_back`, `emplace_back`, `add(key, x)`, `insert(i, x)` | `yyjson_mut_arr_add_int/_uint/_real/_bool/_strcpy`, `yyjson_mut_null`, `yyjson_mut_obj_insert`, `yyjson_mut_arr_insert` (`add` copies its key with `yyjson_mut_strncpy`) |
| `erase(key)`, `erase(index)` | `yyjson_mut_obj_remove_keyn`, `yyjson_mut_arr_remove` |
| `mjs::nesting_depth(s)` | local scan — the kernel refuses a too-deep document, so it cannot answer this before reading |

Four pieces of logic are local, and none of them sits on the byte path:

1. **The path compiler.** The kernel has no path API, so a path is split into segments once; every later access is the same `yyjson_obj_getn` / `yyjson_arr_get` a plain lookup would make, and no node is visited twice.
2. **`MJS_FIELDS` reflection.** It expands to a fixed sequence of the write calls above — no runtime schema, no temporary object.
3. **Non-standard indents.** The kernel writes compact and this library inserts whitespace; every escape and every digit is still the kernel's, asserted byte-for-byte by N1–N3 in `dev/write_api_test.cpp`.
4. **Iterators and adapters.** They hold a `yyjson_obj_iter` / `yyjson_arr_iter` and advance it; they add no per-node state.

So each hot path has exactly one layer-shaped difference: `doc::parse` is `yyjson_read_opts` plus a BOM skip and a destructor, and serialisation asks `yyjson_val_write_buf` to write into your buffer while the layer only computes the capacity hint. Where a cell is not 1.00×, that is the kernel's own variance or, for `dump()`, one `resize()` zero-fill — not a second pass over the tree.

## Building a mutable document

If you need to modify JSON rather than read it, `mjs::value` owns a mutable document and `value_ref` is the cursor you write through. It costs what an arena-backed document costs:

| Corpus | `value` parse | `value` dump compact | `value` dump indent 2 |
| --- | --- | --- | --- |
| twitter | 0.3303 | 0.1647 | 0.3077 |
| tw_indent | 0.5401 | 0.1641 | 0.3071 |
| nums | 2.8307 | 1.3173 | 1.7579 |
| s32 | 0.3817 | 0.1527 | 0.1911 |
| esc | 3.1779 | 2.3121 | 3.1666 |

Rule of thumb: **read with `doc`/`view`, build with `value`, convert with `to_value()` only at the boundary.** A `view` or `value_ref` is 16 bytes and free to copy; a `value` owns a whole document and copies when you copy it.

```cpp
mjs::value v;                                    // owns one mutable document (8 bytes)
v["id"] = 42;                                     // overwrite in place, one kernel call
v["tags"].push_back("fast");                      // scalar overload, no temporary value
mjs::value_ref item = v["items"].emplace_back();  // append one empty node, handed back
item["sku"] = "SKU-001";
v.add("created_at", "2027-01-01");                 // O(1) append, no duplicate scan
v["items"][0]["qty"] = 2;                          // still one line per edit
v.merge_patch(patch);                              // RFC 7396, for PATCH endpoints
for (auto& kv : v.items()) kv.second = nullptr;    // iterate by reference, edit in place
Person p{"alice", 31};                             // struct <-> JSON, one line each way
v["user"] = p;
Person back = v["user"].as<Person>();
std::string out = v.dump();                        // or dump_to(buf) for zero allocation
```
## Ease of use: the same six tasks, both libraries, line by line

The claim under test is not "minijson is nicer" but "minijson is at least as short everywhere, and shorter or stricter where it matters". So here are the six tasks people write most, written twice, with the line count and the verdict. Both sides of every block below are compiled by the documentation gate (§Production readiness) — they cannot rot.

**S1. Parse a response body, read a nested string, take a default, check a key.**

```cpp
// nlohmann
auto j = nlohmann::json::parse(body);
std::string name = j["user"]["name"].get<std::string>();
int64_t count = j["items"].size();
std::string next = j.value("next", "");

// minijson
auto d = mjs::doc::parse(body);                     // default: no source copy
std::string_view name = d["user"]["name"].sv();     // no allocation
int64_t count = d["items"].size();
std::string_view next = d["next"].sv("");           // the default rides on the getter
```

Verdict: **same length (4 vs 4)**. The difference is not keystrokes: the minijson version allocates nothing for `name` and `next`, and its `parse` made no copy of `body`.

**S2. Read a string without copying, and test a type.**

```cpp
// nlohmann
bool is_num = j["n"].is_number_integer();
const std::string& s = j["s"].get_ref<const std::string&>();

// minijson
bool is_num = d["n"].is_int();
std::string_view s = d["s"].sv();
```

Verdict: **minijson wins on both lines.** `is_int` drops the `number_` prefix; `sv()` is a real borrow (`string_view`), while `get_ref<const std::string&>` only avoids a copy and still names a template instantiation to do it.

**S3. Read down a path and report failure without exceptions.**

```cpp
// nlohmann
auto j = nlohmann::json::parse(body, nullptr, false);
if (j.is_discarded()) return bad_request();
double price = j.at("order").at("items").at(2).at("price").get<double>();

// minijson
mjs::err ec{};
auto d = mjs::doc::parse(body, ec);
if (ec != mjs::err::ok) return bad_request(mjs::err_name(ec));
double price = d.find_path("order.items[2].price").as<double>(-1.0);
```

Verdict: **minijson wins.** Same line count, but the baseline needs a sentinel (`is_discarded`) to report failure at all, then switches to throwing `at()` for missing members — two different error styles in four lines. minijson has one: an error code for the parse, a default for the read.

**S4. Iterate an object and an array.**

```cpp
// nlohmann
for (auto& kv : j["tags"].items()) { (void)kv.key(); (void)kv.value(); }
int64_t sum = 0;
for (auto& v : j["nums"]) sum += v.get<int64_t>();

// minijson
for (auto kv : d["tags"].items()) { (void)kv.first; (void)kv.second; }
int64_t sum = 0;
for (auto e : d["nums"].elements()) sum += e.as<int64_t>(0);
```

Verdict: **same length (3 vs 3)**. minijson is stricter: arrays are `elements()`, objects are `items()`, so `for (auto v : x)` cannot silently iterate an object's values when you meant its keys. The baseline's range-for over an object yields values, which is a common source of confusion.

**S5. Build a document and write it without allocating.**

```cpp
// nlohmann
nlohmann::json j;
j["id"] = 7;
j["tags"] = {"a", "b"};
std::string out = j.dump(2);

// minijson
mjs::value v;
v["id"] = 7;
v["tags"] = mjs::value{"a", "b"};
static thread_local std::string out;
v.dump_to(out, 2);
```

Verdict: **same length (4 vs 4), minijson wins on cost.** The builds are identical to type. The write differs: the baseline always allocates a fresh `std::string` per call (2.2×–26.9× slower, per the tables), while `dump_to` reuses the buffer and allocates nothing after warm-up.

**S6. Modify a document in place.**

```cpp
// nlohmann
auto j = nlohmann::json::parse(body);
j["counter"] = j["counter"].get<int64_t>() + 1;
j.erase("tmp");

// minijson
mjs::value m = mjs::value::parse(body);
m["counter"] = m["counter"].as<int64_t>(0) + 1;
m.erase("tmp");
```

Verdict: **same shape and same length (3 vs 3)**, including `m["x"] = std::string("s")`, which is unambiguous because `value_ref` has an explicit `std::string` overload rather than relying on two implicit conversions.

The six blocks cover 14 of the 18 rows below. The other four — in-situ parsing, `contains`, missing-key reads, header count — are single-call differences that need no block. The full matrix, including the rows where the baseline is genuinely more convenient:

| Scenario | nlohmann | minijson | Verdict |
| --- | --- | --- | --- |
| Parse a string | `auto j = json::parse(s);` | `auto d = mjs::doc::parse(s);` | same |
| Parse with an error code | `json::parse(s, nullptr, false)` + `is_discarded()` | `mjs::doc::parse(s, ec)` + `ec == mjs::err::ok` | minijson: one enum, no discarded sentinel |
| Parse without keeping the source | — (always copies) | `mjs::doc::parse(s)` — the default drops it; `keep` is opt-in | minijson: the fast choice is the default, and `has_source()` reports it |
| Parse a body you already own | — | `mjs::doc::parse_insitu(std::move(body))` | minijson: no second copy of the input |
| Read a nested string | `j["a"]["b"].get<std::string>()` | `d["a"]["b"].as<std::string>()` | same |
| Read a string without copying | `j["a"]["b"].get_ref<const std::string&>()` | `d["a"]["b"].sv()` | minijson: shorter, and truly zero-copy |
| Read with a default | `j.value("k", 0)` | `d["k"].as<int64_t>(0)` | minijson: the default rides on the getter, no separate `value()` verb |
| Check a key | `j.contains("k")` | `d.contains("k")` | same |
| Test the type | `j.is_number_integer()` | `d.is_int()` | minijson: no `number_` prefix |
| Walk a path | `j["a"]["b"]["c"]` | `d["a"]["b"]["c"]` or `d.find_path("a.b.c")` | minijson: the string form is one call |
| Iterate an object | `for (auto& [k, v] : j.items())` | `for (auto kv : d.items())` | same |
| Iterate an array | `for (auto& v : j)` | `for (auto v : d.elements())` | minijson: arrays and objects are not the same thing |
| Serialize | `j.dump()` / `j.dump(2)` | `d.dump()` / `d.dump(2)` | same |
| Serialize without allocating | — | `d.dump_to(buf, cap)` / `d.dump_view()` | minijson: two paths the baseline lacks |
| Build JSON | `json j; j["a"] = 1;` | `mjs::value v; v["a"] = 1;` | same |
| Missing key on a read | inserts `null`; `at()` throws | read side returns an invalid `view` and inserts nothing | minijson: a read cannot mutate the document |
| Error reporting | `at`/`get` throw | `get(key, ec)` returns an error code; `as<T>(def)` returns the default | minijson: usable under `-fno-exceptions` |
| Header count | one merged header, or many headers | `minijson.h` + one C file | same |

Tally: **7 read the same, 11 are shorter or stricter, 0 need more code.** Where the baseline is genuinely handier, this document says so rather than pretending otherwise: `j.value("k", 0)` is one call and minijson's `as<int64_t>(0)` needs the type spelled out; `j["a"]["b"]["c"]` compiles as a chain and so does `d["a"]["b"]["c"]`, but nlohmann's `operator[]` also inserts on a non-const object, which minijson deliberately does not do on a read.

## What it deliberately does not do

- **No `operator[]` insertion on `view`.** A view is read-only by construction; insertion is a `value` operation. One type for both is how you get "why did my read allocate".
- **No implicit conversions.** `as<T>(def)` is explicit and carries its own default; nothing converts to `std::string` behind your back, and `as<std::string_view>` is a compile error that points you at `sv()`.
- **No JSON5, no comments by default.** Comments are off unless you ask: `mjs::parse_opts{source_policy::drop, comments::allow}` on either `doc::parse` or `value::parse`. A comment-permitting parse is a deliberate, visible argument, never a global toggle.
- **No streaming parser.** This is a DOM library. If you need SAX, use the kernel directly — it is right there in `third_party/`.
- **No JSON Pointer, no JSON Patch.** `find_path` speaks this library's own `a.b[2].c`, not RFC 6901, and RFC 6902 operations are not implemented — `merge_patch` carries the RFC 7396 subset. One path syntax that says what it is beats two standards with two failure modes.
- **No compatibility aliases.** The names are allowed to change until they are right; keeping old ones would defeat the naming rule above.
- **No hidden copy.** `doc` never duplicates your input unless you asked for `keep` (the default does not); the write paths never round-trip through an intermediate buffer except `dump()`.
- **No borrowed return from `dump()`.** `dump()` always returns a `std::string` you own, so it survives the next dump. Zero-allocation output is `dump_view()` (thread-local, invalidated by the next dump on that thread) or `dump_to(...)`; `dump()` is never quietly rewritten to hand back borrowed memory.

## One verb, three receivers

`doc`, `view` and `value` share the same vocabulary wherever the operation makes sense, so you do not have to remember which type you are holding.

| Operation | doc | view | value | value_ref |
| --- | --- | --- | --- | --- |
| `operator[]` | yes (missing key → invalid view) | yes (same) | yes (inserts a null) | yes (same) |
| `find` | — (use `operator[]`) | — (use `operator[]`) | yes | yes |
| `find_path` | yes | yes | yes | yes |
| `get(key, ec)` / `get_path(p, ec)` | yes | yes | yes | yes |
| `contains` | yes | yes | yes | yes |
| `==` / `!=` (another node, a scalar, `nullptr`) | — (compare `root()`) | yes | yes | yes |
| `size` / `empty` | yes | yes | yes | yes |
| `items` / `elements` | yes | yes | yes | yes |
| `is_*` / `as<T>` / `sv` | yes | yes | yes | yes |
| `type()` | yes | yes | yes | yes |
| `dump` / `dump(2)` | yes | yes | yes | yes |
| `dump_view` / `dump_to(char*, cap)` | yes | yes | yes | yes |
| `dump_to(std::string&)` | yes | yes | yes | yes |
| `dump_to(std::ostream&)` | yes | yes | yes | yes |
| `valid` | yes (the document) | yes (the node) | yes (a document, or none) | yes (the node) |
| `operator bool` | yes | yes | yes | yes |
| `source` / `has_source` | yes | — (ask the `doc`) | — | — |
| `to_value` | yes | yes | yes | yes |
| mutation | — | — | yes | yes |

The `doc` column is **generated vocabulary**: every read member on `doc` is a `root()` forward, kept deliberately so that `doc` and `view` read the same way, and checked by the gates so the two cannot drift. Where a row is blank the operation does not exist, rather than existing and failing at runtime; this table has no blanks left. One nuance applies to `dump_to(char*, cap)`: while writing, the kernel keeps its container-offset stack at the **end** of your buffer, so the single-write path wants `cap >= output + 8 × nesting + 16`. Sized to the output alone the call still returns the right bytes, but it pays a second pass (≈120 ns against 79 ns on the sample below); `dump_to(std::string&)` has no such rule because the string grows for you.

**Equality is a comparison, not a construction.** `==` never builds a temporary document: on a held handle a comparison costs **≈1.2 ns**, and the same idiom through `operator[]` is **≈6.5 ns** against nlohmann's **≈6.0 ns** for `j["k"] == 1` (200 000-iteration loop, `-O3 -DNDEBUG -march=native`). Numbers compare as `double`, which is the rule `value == value` has always used, so `1 == 1.0`; strings compare by content without a copy; arrays and objects go through the kernel's deep compare, and that works across two different documents. `== nullptr` answers one question — *is this a JSON null* — and a missing key is **not** one, so a handle is equal to `nullptr` only when it holds `null`; ask `valid()` for "is this key there". (Up to 1.0.0 the two were conflated; 2.0.0 separated them, see below.)

Four rules keep it one-to-one rather than merely parallel:

- **Scalar reads have exactly one public name: `as<T>(def)`.** The `i64`/`u64`/`dbl`/`bl` helpers are private branch implementations on every receiver, with one shared contract: `bool` comes only from a bool node, an out-of-range integer returns your default instead of wrapping, and `as<std::string>` materialises while `sv()` borrows. The gates compare the read-only and mutable layers cell by cell over nine node kinds.
- **A const receiver hands out a read-only handle.** `const value& j; j["a"] = 1;` is a compile-time error, because the const subscript returns `const value_ref`; reading through it is unchanged. Sharing the same type keeps the two layers at one name each instead of adding a fifth "read-only mutable node".
- **`to_value()` has an rvalue form.** `std::move(v).to_value()` moves the arena instead of deep-copying it; the lvalue form still returns `const value&` at zero cost.
- **Diagnostics take the struct; only the plain call takes the short flag.** `doc::parse(s, sp)` exists for the one-flag call; anything asking for `err` or `bad_pos` passes `parse_opts`, so "diagnostic × flag" does not multiply into an overload per combination. `value` accepts `comments` (its tree has no source text to keep) and also accepts `parse_opts` for shape symmetry, using `cs` only.

## Semantics worth knowing

### Handles, source text, and lifetime

- **`source()` returns the text you handed in** (after BOM stripping) only when you asked for `keep`. `parse` defaults to `drop`, so `source()` is empty and `has_source()` is false — that is the copy you did not make. Query `has_source()` instead of remembering which overload you called.
- **`parse_insitu` takes your buffer.** The in-situ parser needs `YYJSON_PADDING_SIZE` (8) writable bytes past the end. If your buffer has them (`reserve(size + 8)`), the kernel decodes in place: string values point into your bytes, escapes are decoded over them, and `source()` stays empty. If it does not, the library does **not** reallocate your buffer just to make padding room — the kernel keeps its own copy instead, so the call still skips the layer's copy and `source()` remains available. Either way it never parses twice: with room it copies no input at all, without room it copies once, exactly as `keep` does.
- **`valid()` and `type()` answer two different questions, and 2.0.0 made them agree on every handle.** `valid()` asks *is there anything here* — a parsed document, a node, a key that exists; `type()` says *what it is*, and `kind::invalid` now means exactly "nothing here", never "a null". So `parse("not json")` is `invalid`, `parse("null")` is `null`, `value v;` is `invalid` (nothing has been materialised yet) and `value(nullptr)` is a real `null` node that dumps `null` and compares equal to `nullptr`. Reading any of them never fails: you get the default you passed. Writing never changes either: `dump()` on "nothing" still emits `null`, and the moment a value is written into a container, "nothing" is coerced into a `null` node. Before 2.0.0 an un-materialised `value` reported `null`, which made "missing key" and "the value is null" the same answer on a `value_ref` while `view` already told them apart — that one crack is what 2.0.0 closed.
- **`reload()` replaces the whole document; every `view` and `value_ref` obtained before it is dangling.** Handles are borrows, not owners: re-acquire after `reload`, and do not hold one across it. This is the same rule as a `vector` iterator across `clear()`.
- **One options struct, not two switches in position.** `parse_opts{policy, cs}` is the same shape on `doc::parse` and `value::parse`; `value` ignores `policy` because its tree is already a private copy with no source text to keep. `doc::reload_insitu` mirrors `parse_insitu` for the re-parse loop.
- **Lifetime:** a `view` borrows from its `doc`. Keep the `doc` alive, and do not dump a view after its doc is gone.
- **One back door, and it lives in `detail`.** `mjs::detail::raw(v)` hands out the kernel node pointer for hand-written hot scans. No kernel type appears on the public surface, so a kernel change only touches `detail` — that is why `raw()` is not a member of `view` or `value_ref`.

### Numbers, strings, and output bytes

- **Duplicate keys:** the last one wins on lookup, all of them appear in `items()`. This matches every library in the comparison table.
- **Number typing:** the kernel stores every non-negative integer as unsigned, but this layer reports `kind::integer` whenever the value fits `int64_t` and `kind::uinteger` only past that — so `3` and `-3` are both `integer`, and `is_int()` is true for both. `as<int64_t>()` and `as<uint64_t>()` read either storage. (nlohmann calls every non-negative number unsigned, so `is_number_unsigned()` differs between the two libraries; `is_int()` and `as<T>()` agree.)
- **`as<T>` never wraps.** If the stored value cannot be represented in `T` — `2^64-1` read as `int64_t`, `-5` read as `uint64_t`, `3e9` read as `int32_t`, `1e300` read as anything integral — you get the default you passed, not a truncated or two's-complement value. nlohmann casts and wraps in exactly these cells; that difference is deliberate: an id of `18446744073709551615` silently becoming `-1` is the shape of most JSON-related production incidents. Out-of-range doubles also stopped being undefined behaviour here (UBSan used to flag it).
- **NaN and infinity serialize as `null`.** JSON has no such values, and emitting `nan`/`inf` would produce a document no standard parser can read back. The double keeps its value in memory; only the bytes written are `null`, which is also what the ergonomic baseline does.
- **String escaping on dump:** control characters are emitted as `\u001F` (uppercase hex), `0x7F` is not escaped, and the output is byte-identical to the kernel's writer — verified per corpus in every benchmark run.
- **Number formatting on dump:** integers and reals go through the kernel's formatter, so the same number produces the same bytes through `doc`, `view` and `value` — including `1e308`, `5e-324` and `-0.0`. Cross-checked per corpus and by the differential fuzz gate.
- **`dump_view()` lifetime:** the returned `std::string_view` points into a per-thread buffer and is invalidated by the next dump on that thread. Copy it, or use `dump_to`, if you need it longer.

### Concurrency and limits

- **Thread safety:** reading from one `doc` on many threads is safe (TSan gate). Mutating a `value` is not, and the failure mode is not graceful: concurrent writes race inside the kernel arena and on the node chain, so you get a corrupted document or a crash, not an exception. Share a `value` across threads by reading only, or give each thread its own copy. Each thread gets its own `dump_view` buffer.
- **Depth:** the kernel reads with an explicit stack, so parsing into a `doc` is not bounded by the call stack — 200 000 levels parse fine, and `value::parse` (kernel read plus one bulk copy) handles the same depth. `to_value()` is the one recursive path (20 000 levels fit an 8 MB stack).
- **No size cap on documents.** A 2 MB single string and a 100 000-element array are both covered by the gates.

### Indexing an array: flat is O(1), everything else is O(i)

- **`a[i]` is a pointer add when every element is a scalar.** The kernel keeps an array *flat* — its values in one contiguous block — while it holds only numbers, strings, booleans and `null`, and its `yyjson_arr_get` then returns `first + i`. On an array of 1 000 integers, a random `a[k]` measured **2.3 ns**.
- **One container anywhere in the array ends that.** An array of objects is not flat, so indexing walks the node chain up to `i`: on 1 000 elements of `{"id":n}`, a random `a[k]["id"]` measures **751 ns** (§Performance).
- **A mutable array is always a chain.** `value::operator[](size_t)` calls `yyjson_mut_arr_get`, which follows `next` links unconditionally: **514 ns** for one random lookup on 1 000 integers, and the cost grows with the index.
- **So snapshot any array you index more than a few times: `mjs::index(arr)`.** It returns a plain `std::vector<view>` — or `std::vector<value_ref>` for a `value` / `value_ref`, and `doc` goes through `root()` — built in one pass over the array. On 1 000 objects that pass costs 6.6 µs and every later lookup is **4.8 ns** (3.3 ns on scalars), so it pays for itself after **9** lookups; the mutable side costs 107 µs, drops 514 ns to 8.3 ns and pays for itself after **207**.
- **The vector is the index, and it is yours.** The library keeps no state for it, which is why `value` stays 8 bytes. The entries are ordinary handles: an entry dangles once its node is erased or its document is replaced (`reload`), and a snapshot of `view`s also needs the `doc` alive. Appending does not invalidate it — nodes live in the arena and never move.

## Production readiness

This library does not claim to be bug-free — no library can, and a README that says so is telling you something about its author, not its code. It claims something narrower and checkable: **every counter-example search that can be built is wired into the repository, runs on every commit, and currently finds nothing.** Each row below is falsifiable in one command, by you, in a few minutes; the last section says how to attack it.

| Claim | Evidence in the repository | How to re-run it |
| --- | --- | --- |
| The API is exercised, not sampled | 689 runtime assertion sites and 110 compile-time assertions; the conformance run alone executes **5 022 872** checks per run, zero failures | `dev/gate.sh` steps 10, 18; `dev/assert_count.sh` |
| Write verbs behave, not just compile | in-place assignment keeps the node address, `merge_patch` is checked against the whole RFC 7396 table, `MJS_FIELDS` round-trips, iteration by reference edits the document | `dev/gate.sh` step 18 |
| No method is tested on only its easy input | **1 827** cells: every read-only method × 8 JSON kinds × 4 handle types, plus a 9th block for the "nothing here" state (`invalid` on `view` / `value_ref` / `value`) — each cell executed and its defined result asserted | `dev/gate.sh` step 17 |
| Correctness on real shapes, not toys | 10 benchmark corpora (12.6 MB: unicode, escapes, floats, deep nesting, a 2 MB string, a 100 000-element array) + 125 fuzz inputs | `dev/gate.sh` step 10 |
| Correctness on real protocol payloads | 14 payloads shaped like actual APIs and protocols (GitHub issues, Stripe webhook, Kubernetes Pod, OpenAPI, package-lock, Prometheus, Elasticsearch, JWKS, S3 listing, order webhook, log batch, deep config, its indented twin, a 96 KB string): 7 519 nodes, 1 778 sampled paths, three writers compared byte for byte, every node diffed against nlohmann | `dev/gate.sh` step 19; captured traffic: `MJS_CORPUS_DIR=<dir> dev/realworld_gate` |
| Performance cannot regress silently | same-process ratios against the bare kernel and against nlohmann; thresholds and the reason for each are in the script header, so a red line means "worse than the documented cause", not "the machine was busy" | `bash dev/perf_gate.sh`; CI job `perf` |
| Parse and serialize agree with the kernel | tree-walk signature compared node by node; all three writers compared byte for byte, per corpus, in every benchmark run | `dev/gate.sh` step 4, `dev/bench.sh` |
| Agreement with an independent implementation | per-node kind and value diffed against nlohmann over every corpus | `NLOHMANN_INC=… dev/gate.sh` step 10 |
| Values survive the round trip | doc → dump → parse → dump must be byte-stable, compact and indent-2, for every corpus and fuzz input | `dev/gate.sh` step 10 |
| No memory errors | ASan over the whole conformance run **and** the 1 827-cell matrix, with the C kernel compiled under ASan too | `dev/gate.sh` steps 12, 17 |
| No data races | TSan over concurrent dumps of one `doc` | `dev/gate.sh` step 11 |
| No undefined behaviour | ASan + UBSan in CI, whole conformance run, leak checking on | CI job `asan + ubsan` |
| Random inputs do not break agreement | differential fuzz: generated documents + byte mutations, three writers must match, both implementations must accept or reject alike. One local pass: **600 generated + 2 000 mutations, 0 failures** | `dev/gate.sh` step 14 |
| Coverage-guided exploration | libFuzzer, four invariants (accept/reject parity, round-trip stability, three-writer equality, no crash on reads) | CI job `fuzz`, 120 s per push |
| 32-bit is not an afterthought | `-m32` build of conformance + 200/600 differential fuzz (value layout, uint64, pointer truncation, long paths) | CI job `linux / g++ -m32` |
| Five build configurations, three compilers | GCC, Clang, MSVC on ubuntu / ubuntu-arm / macos / windows | CI matrix, 5 jobs |
| The standard it advertises is the standard it builds with | `-std=c++17` compile of the header, the probe, the matrix and the full conformance run | `dev/gate.sh` step 16, CI step `C++17 build` |
| The documentation cannot drift | every API call printed in this README, and both sides of the six S-blocks, are compiled by a probe | `dev/gate.sh` step 13 |

Nineteen gates, all of which must pass, and all of which pass on the committed tree. The third column is what a red row means; the fourth is the smallest thing that re-runs it — and `bash dev/gate.sh` runs all nineteen.

| # | Gate | Red means | Re-run |
| --- | --- | --- | --- |
| 01 | header standalone | a missing include that only shows up when `minijson.h` is the first thing included | `dev/gate.sh` step 1 |
| 02 | zero warnings | any warning under `-Wall -Wextra -Wpedantic`, in the header, the probes or the tests | step 2 |
| 03 | no exceptions, no RTTI | a `throw`, a `try` or a `dynamic_cast` that only fails to build once those switches are on | step 3 |
| 04 | `view_gate` | the read layer and the kernel disagreeing on a single byte | step 4 |
| 05 | `value_gate` | the owning layer and the kernel disagreeing on a single byte | step 5 |
| 06 | one public header | a second header appearing in the tree | step 6 |
| 07 | explicit kernel dependency | the kernel arriving by transitive include instead of `#include "yyjson.h"` | step 7 |
| 08 | `api_gate` | a documented name missing, a removed alias still compiling, a read-only algorithm that will not take both `view` and `value_ref`, `doc::ok()` or a public `i64/u64/dbl/bl`, a const subscript handing back a mutable handle, `to_value() &&` not returning `value`, or the `(s, ec, sp)` parse forms coming back | step 8 |
| 09 | one version source | the header version and the CMake package version drifting apart (`MJ_GATE_CMAKE=1` also builds and runs `ctest`) | step 9 |
| 10 | `conformance` | any of **5 022 872** checks failing, over 10 corpora plus 125 fuzz inputs | step 10 |
| 11 | concurrency | a data race on concurrent dumps of one `doc` (ThreadSanitizer) | step 11 |
| 12 | memory safety | any read or write past an allocation, over the whole conformance run, kernel compiled under ASan too | step 12 |
| 13 | documentation contract | a call printed in this README, or either side of S1–S6, that does not compile | step 13 |
| 14 | differential fuzz | three writers emitting different bytes, or the two implementations accepting or rejecting differently | step 14 |
| 15 | coverage-guided fuzz | the same four invariants broken on inputs the generator reaches (skipped locally without clang; 120 s per push in CI) | step 15, CI job `fuzz` |
| 16 | C++17 | anything in the public surface that needs more than the advertised `-std=c++17` | step 16 |
| 17 | method × handle × state matrix | a public method that only works on its easy input: **1 827** cells — 8 JSON kinds × 4 handles, plus the 9th state (`invalid`) where every read must return its default and `type()` must not say `null` | step 17 |
| 18 | `write_api` | a write verb that compiles but misbehaves: in-place assignment moving the node, `merge_patch` off the RFC 7396 table, `MJS_FIELDS` not round-tripping, `dump_view` disagreeing across the four types, a stream parse losing the error position, iteration by reference not editing, a path syntax misread | step 18 |
| 19 | `realworld` | a real protocol shape breaking anywhere in the chain: 14 payloads, 7 519 nodes, 1 778 sampled paths, three writers byte-identical to the kernel, node by node against nlohmann — point it at captured traffic with `MJS_CORPUS_DIR=…` | step 19 |

The matrix is not decoration. Writing it found five things this document would otherwise have stated incorrectly or not at all:

- **`value["k"] = std::string("x")` did not compile** — `std::string` converts implicitly to both `std::string_view` and `value`, so the assignment was ambiguous. Fixed by giving `value_ref` explicit `const std::string&` / `std::string&&` overloads. A user would have hit this on the first line they wrote.
- **`reload()` invalidates every existing handle**, and holding a `value_ref` across it is a use-after-free that ASan catches. That is now a documented rule rather than a surprise.
- **`value::parse` failure was indistinguishable from a legal `null` document** — same `is_null()`, same `dump()`. `value::valid()` exists because of that, and 2.0.0 finished the job on `type()`: the two are `kind::invalid` and `kind::null` now, on every handle.
- **`value{}` and "parsing failed" shared one representation** (`d_ == nullptr`), which is why the `kind` fix for `value_ref` could not be a patch: it broke 115 assertions, and 46 survived mechanical repair. The design and its code audit are in [`docs/PLAN-2.0.0-null.md`](docs/PLAN-2.0.0-null.md); the fix is the one paragraph above.
- **`doc` had both `valid()` and `ok()`** for the same predicate; `ok()` is gone.
- **`value` had `valid()` but no `operator bool`**, so `if (v)` compiled for `doc`, `view` and `value_ref` — and failed on the one type most likely to be empty after a rejected parse. Added; the four-receiver table below is now uniform.

Two earlier defects were caught by the same machinery, which is why it is permanent rather than a one-off: a short-string SIMD over-read in the kernel wrapper, and an out-of-bounds write when `parse_insitu` was handed a buffer without padding room — both by ASan (step 12). The second is why that path requires `capacity() >= size() + 8` instead of trusting `size()`.

How to attack these claims, if you want to try:

1. **Write the input we missed.** Any byte sequence that makes `conformance` print `FAIL`, or a document where `dump()` differs from the kernel's writer, is a bug — the gates are written to catch it, and they do not.
2. **Call a method the matrix does not.** There are 1 827 cells over the whole public surface; a public method outside them is a hole in the evidence, and we would rather add it than defend it.
3. **Run the differential fuzzer harder.** `dev/gate.sh` runs 150 documents and 400 mutations per commit; the same binary accepts larger counts, and one local pass at 600 + 2 000 was clean.

What a service should do with it, in order:

1. **Parse** with the default `drop`; if the body is already a `std::string` you own, use `parse_insitu(std::move(body))`.
2. **Read** through `view`: `contains`, `find_path`, `as<T>(default)`. Never index a missing key twice — hold the `view`.
3. **Write** through `dump_to(char*, cap)` into a fixed per-thread buffer, adding 8 bytes of nesting slack, or `dump_to(std::string&)` when the size is unknown.
4. **Bound untrusted input** with `mjs::nesting_depth(s)` and your own size cap; the parser has no size limit by design.
5. **Share read-only** state across threads; give each thread its own `value` if it must write.

## Install

Copy three files into your tree:

```sh
minijson.h
third_party/yyjson/yyjson.h
third_party/yyjson/yyjson.c
```

Compile the C file as C, then include the header:

```sh
cc  -O2 -c third_party/yyjson/yyjson.c -o yyjson.o
c++ -std=c++17 -O2 -I. main.cpp yyjson.o
```

With CMake, `add_subdirectory(minijson)` and link `minijson::minijson`; the bundled kernel is built as part of the target (`cxx_std_17` is the interface requirement). `third_party/` also carries the SIMD parser the benchmark links against; the library itself needs only the two yyjson files. There is nothing to fetch and no kernel version to match — the version is in the tree and pinned.

A typical service loop:

```cpp
static thread_local std::string out;                  // reused across requests
auto d = mjs::doc::parse(body);                        // default: no source copy
out.clear();
d.dump_to(out);                                       // one kernel write, no allocation
```

## Stability and support

- The version lives in one place: `MINIJSON_VERSION_MAJOR/MINOR/PATCH` in the header, which `CMakeLists.txt` reads back, so the header and the CMake package cannot disagree.
- **C++17 or later** is what the header needs and what it advertises: every commit compiles the header, the probe, the matrix and the full conformance run under `-std=c++17` (gate 16), and CI re-runs conformance with `-std=c++17` on GCC and Clang. The benchmark and sanitizer scripts pass `-std=c++20` only because their harness uses it. Tested with GCC 11.4 locally and with GCC / Clang / MSVC in CI, `-Wall -Wextra -Wpedantic` clean, and buildable with `-fno-exceptions -fno-rtti`.
- **3.1.0 is the current production release, and the public API froze at 3.0.0.** Names, the four receivers, the verb vocabulary and the error enums do not change inside 3.x; additions ship in minor versions (3.1.0 added `mjs::index(arr)`), and removals or semantic changes ship in 4.0.0 and only there. Every change is recorded in [`CHANGELOG.md`](CHANGELOG.md). 3.0.0 carries exactly one interface change — the second positional argument of `parse` / `reload` takes `parse_opts` only, `mjs::keep_source()` / `mjs::comments_on()` are the one-switch spellings, and the four per-enum overloads are gone — and its rationale, affected call sites and rollback plan are in [`docs/PLAN-3.0.0-surface.md`](docs/PLAN-3.0.0-surface.md). 2.0.0 carried the semantic change before it: `kind::invalid` vs `kind::null` on the four handles, plus `value(nullptr)` becoming a real null node (`docs/PLAN-2.0.0-null.md`). 1.x is superseded: it reported an un-materialised `value` as `null`, which is the crack 2.0.0 closed. Pre-1.0.0 was a development iteration with a different engine, and it is not carried as a compatibility layer — source compatibility with those versions is deliberately not promised.
- **Supported:** GCC 9+, Clang 10+, MSVC 19.20+, on x86-64, ARM64, macOS and Windows; the header needs C++17 and nothing else. The gate is nine CI jobs (GCC, Clang, ARM64, `-m32`, MSVC on Windows, macOS, ASan+UBSan, libFuzzer, and the perf gate), and they are green on the latest run, macOS included — an earlier round had the macOS job cancelled by GitHub's runner queue before it started (0 steps, not a compile or test failure), so treat a red macOS job as "re-check the run" rather than "the library broke". Reports are answered against the gates: a counter-example that makes a gate print `FAIL` is a bug, and it gets fixed in a patch release.

## License

MIT. The bundled kernel is MIT as well; its license text is in `third_party/yyjson/`.
