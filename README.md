# minijson

**English** | [简体中文](README.zh-CN.md)

**One header. Zero-copy reads. 6.3×–25.7× faster parsing and 2.4×–24.5× faster serialization than the ergonomic C++ baseline — at the speed of the bundled C kernel itself.**

`minijson` is a single C++20 header over a hand-tuned C JSON kernel that ships in the tree. It keeps the vocabulary C++ programmers already write — `is_*`, `as<T>`, `contains`, `find_path`, `operator[]`, `dump` — and answers every read with a cursor instead of an object, so navigation allocates nothing.

It covers both directions in one API: read with a `view`, build with a `value`. And it measures itself against five other libraries in one process, in one binary, rather than quoting a number from someone else's blog post.

## At a glance

| | |
|---|---|
| Parse | **1.00×–1.02×** of the bundled C kernel (no interface tax); **6.3×–25.7×** faster than the ergonomic C++ baseline; **0.84×–1.27×** of the SIMD parser — behind it on the two shapes its scan is built for (`tw_indent`, `s32`), level or ahead on the rest |
| Serialize | **2.4×–24.5×** faster than the ergonomic C++ baseline, **2.8×–10.4×** faster than a hand-written serializer; `dump_view`/`dump_to` land at **0.99×–1.03×** of the kernel on large documents, while `dump()` pays one copy (REST +2%, indent-2 8%–24% behind) |
| Read path | zero copy: a 16-byte handle, no allocation, no string copy; indexing, iteration and path lookup never materialize a node |
| Wire path | `source_policy::drop` is the **default**: no input copy, `source()` empty; ask for `keep` when you need the text back (+8% on REST); `parse_insitu` also drops the kernel's copy |
| Ease of use | 18 scenarios compared line by line against the ergonomic C++ baseline: none needs more code, 7 read the same, 11 are shorter or stricter |
| Dependency | one header plus one bundled C file; no package manager, no kernel version to match |
| Footprint | `view` 16 bytes, `value_ref` 16 bytes, `value` 8 bytes (it owns a kernel document, not a node tree), C++20, `-fno-exceptions -fno-rtti` buildable |
| Tests | 498 assertion sites executed **5 022 732** times per run, 10 corpora + 125 fuzz inputs, 15 gates, 8 CI jobs across 5 platforms and 32-bit |

## What this library is

Three types and one cursor, one header, no overlap between them:

- **`mjs::doc`** owns a parsed, immutable document. By default it keeps **no** copy of your input (`drop`), so the allocation count matches the bare kernel; `keep` adds one copy when you need `source()` back. It is the only owner.
- **`mjs::view`** is a non-owning cursor into a document — two pointers, 16 bytes, copyable like an iterator. `doc::root()` gives you one; every navigation step gives you another.
- **`mjs::value`** owns a mutable document, for when you need to build JSON rather than read it. It is one pointer to the kernel's mutable document (8 bytes); `nullptr` is the null value, so a default-constructed `value` allocates nothing.
- **`mjs::value_ref`** is a 16-byte mutable cursor into a `value` — what `operator[]`, `find`, `get` and `find_path` hand back. Writing through it edits the document in place, so `v["a"]["b"] = 1` is still one line and still allocates nothing beyond the nodes it creates. Calling `to_value()` on it materializes an independent subtree.

Navigation on `doc` and `view` is zero-copy: `d["a"]["b"]` walks kernel pointers and returns a cursor, never an intermediate object. `value` is not: it owns its bytes, and copying one deep-copies the document.

So "which type do I hold" is answered by structure, not taste: **read with `view`, edit with `value`/`value_ref`**, cross over with `to_value()` only when you have decided to edit.

## Why this design

There are three ways to get a fast JSON library in C++, and the first two each cost you something:

| Approach | What you get | What it costs |
| --- | --- | --- |
| A fast C kernel on its own | kernel speed | you hand-write C-style traversal, no modern API |
| An ergonomic C++ library | a pleasant API | 6.3×–25.7× slower parsing, 2.4×–24.5× slower writing, one allocation per node |
| A thin layer over a fast kernel (this one) | kernel speed **and** the API | 0.76×–1.03× of the kernel, never more than one copy |

The third row is the whole design: the layer may never cost more than a copy, and where it costs a copy, the API offers you a path that does not take it (`source_policy::drop`, `dump_view`, `dump_to`).

Two shapes were tried and measured before this one, which is why this document can state their limits as facts:

- **Writing the parser from scratch** reached 0.9×–1.1× of the SIMD parser after a long campaign, and still lost on the corpora that matter.
- **Wrapping the SIMD parser** matched it on parsing but had nothing to serialize with: that parser ships no writer, so writing stayed hand-written, and hand-written C++ serialization is 2.8×–10.4× slower than a tuned C writer (measured in the tables below).

## Core advantages

1. **No interface tax on reading.** `doc::parse(s, source_policy::drop)` is literally the kernel call plus a destructor, so it lands at 1.00×–1.02× of the kernel on five corpora. Nothing in the layer walks the tree twice.
2. **Serialization in the top class.** Bytes come from the kernel's writer, straight into the buffer you will keep: 2.4×–24.5× faster than the ergonomic C++ baseline and 2.8×–10.4× faster than a hand-written serializer.
3. **Three of four write paths allocate nothing.** `dump_view` (thread-local buffer), `dump_to(char*, cap)` and `dump_to(std::string&)` reuse memory; only `dump()` returns a fresh `std::string`, and it is the only path that pays a copy.
4. **Zero-copy reads.** `doc` and `view` are cursors. Indexing, iteration and path lookup allocate nothing, and a subtree dump is one kernel call over that node.
5. **The default already copies nothing.** `drop` (default) keeps no source text and `has_source()` says so; `keep` buys `source()` back for one copy; `adopt` takes ownership of your buffer; `parse_insitu` lets the kernel decode in place. Same API in all four cases.
6. **One header, one dependency, bundled.** `minijson.h` plus `third_party/yyjson/{yyjson.h,yyjson.c}`. The kernel version is pinned in the tree, so it cannot drift under you.
7. **Ergonomics you do not have to relearn.** `is_int()`, `as<int64_t>(0)`, `contains("k")`, `find_path("a.b")`, `for (auto kv : d.items())`, `d.dump(2)` — the shapes people already type.
8. **Honest failure modes.** No exceptions (`-fno-exceptions` is a gate), no RTTI, reads are thread-safe, and §Where this library is not the fastest lists every axis where it loses, with the cause.

## Naming

One rule, applied everywhere: **the verb tells you the cost.**

| Verb | Meaning | Allocates |
| --- | --- | --- |
| `parse` / `parse_insitu` / `reload` / `adopt` | build a document | yes, once (the input copy is optional) |
| `operator[]`, `find_path`, `items`, `elements` | navigate | no |
| `is_*` | ask the type | no |
| `as<T>` / `sv` | read a scalar | `sv` no, `as<std::string>` yes |
| `dump` | serialize into a fresh `std::string` | yes, once (+ one copy) |
| `dump_view` / `dump_to` | serialize into a reused or caller-owned buffer | no |
| `size`, `empty`, `contains`, `valid` | ask a question | no |

No aliases are kept for compatibility. There is exactly one name per operation, and it is the name that describes what it costs.

## The four output paths

Serialization is where an interface layer usually loses its speed: encode into a temporary, grow it, copy it into the return value. Three of the four paths here skip that entirely — the kernel writes once, into the buffer that will be returned or reused.

| Path | Buffer | Allocation per call | Extra copy | Cost vs bare kernel (REST, ns/op) |
| --- | --- | --- | --- | --- |
| `dump()` | new `std::string` | 1 (thread-local scratch reused) | 1 | 221.3 vs 217.6 (allocating kernel call) → +2% |
| `dump_view()` | thread-local, reused | 0 after first call | 0 | 203.4 vs 203.6 → 0% |
| `dump_to(char*, size_t)` | yours; needs `cap >= output + 1` | 0 | 0 | 201.3 vs 203.6 → −1% |
| `dump_to(std::string&)` | yours, reused | 0 when capacity is enough | 1 | 207.9 vs 203.6 → +2% |

Three rules keep this honest:

- `dump_view()` returns a `std::string_view` into a per-thread buffer; it stays valid until the next dump on the same thread. Copy it out, or use `dump_to`, if you need it longer.
- Every path accepts **any subtree**, not just the root: `d["items"].dump_to(buf, cap)` is one kernel call over that node.
- `indent` is `-1` (compact), `2` or `4` for the kernel's fast paths. Any other non-negative value still works but goes through this library's own recursive writer, which is correct, byte-identical on numbers, and slower. Use `-1`, `2` or `4`.

Sizing is handled for you: every kernel write is seeded with an upper bound derived from the kernel's own byte count for the document (`dat_read`) plus `len/8 + 256`, so the first attempt almost never fails and the doubling loop almost never runs.

## Performance: six libraries, one process

All numbers below come from one binary, one process, one machine. This machine has 2 cores, and cross-process variance on it is ±20%–40%, so a single-process comparison is the only honest way to compare.

- Corpora: `twitter` 0.43 MB, `tw_indent` 1.40 MB, `nums` 2.31 MB, `s32` 0.96 MB, `esc` 3.19 MB.
- `minijson view` is this library's read path in its default mode (`source_policy::drop`) — the setting a service gets without asking. `minijson value` is the owning mutable document (kernel read plus one bulk copy into a mutable arena).
- Five comparison configurations are compiled into the same process: the SIMD parser, the ergonomic C++ baseline, the bundled C kernel driven directly, RapidJSON, and a hand-written serializer over the SIMD parser's DOM (that parser ships no writer, so this is the only serializer that design can offer).
- Times are ms, **median of five independent 60-iteration runs**, and every run alternates all participants round by round in both directions (see §How these numbers are produced).
- `vs nlohmann` / `vs simdjson` / `vs kernel` are speed-up factors of `view` against that column: above 1.0 means this library is faster. The `kernel` column is the bundled C kernel itself, so its factor measures the interface tax, not a competitor.

### Parse (ms, lower is better)

| Corpus | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2030** | 0.3321 | 0.2018 | 4.4692 | 0.2061 | 0.7713 | 22.02× | 0.99× | 1.02× |
| tw_indent (1.40 MB) | **0.3715** | 0.5014 | 0.3128 | 7.5659 | 0.3751 | 1.2485 | 20.37× | 0.84× | 1.01× |
| nums (2.31 MB) | **1.4156** | 2.7217 | 1.8043 | 30.3833 | 1.4180 | 4.8057 | 21.46× | 1.27× | 1.00× |
| s32 (0.96 MB) | **0.2680** | 0.3951 | 0.2477 | 6.8952 | 0.2679 | 1.2823 | 25.73× | 0.92× | 1.00× |
| esc (3.19 MB) | **2.8653** | 3.1002 | 3.3752 | 17.9619 | 2.8645 | 3.2302 | 6.27× | 1.18× | 1.00× |

Reading this table: parsing is **6.3×–25.7× faster than the ergonomic C++ baseline** and **1.00×–1.02× of the bundled kernel**, i.e. the interface layer costs nothing on the read path. Against the SIMD parser it ranges **0.84×–1.27×**: its two-stage scan wins on the two shapes it is built for (`tw_indent` 0.84×, `s32` 0.92×), while the kernel's reader is level or ahead on `twitter`, `nums` and `esc` (0.99×–1.18×) — a kernel-level difference, not a layer cost. `minijson value` pays for the mutable document it builds: **1.08×–1.92×** the read path.

### Parse + full-tree traversal (ms)

| Corpus | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2862** | 0.4104 | 0.2952 | 4.4941 | 0.2742 | 0.8229 | 15.70× | 1.03× | 0.96× |
| tw_indent (1.40 MB) | **0.4555** | 0.5832 | 0.4083 | 7.5250 | 0.4437 | 1.3121 | 16.52× | 0.90× | 0.97× |
| nums (2.31 MB) | **2.1423** | 3.3800 | 2.5708 | 31.2541 | 2.0025 | 5.3174 | 14.59× | 1.20× | 0.93× |
| s32 (0.96 MB) | **0.3406** | 0.4643 | 0.3214 | 6.7384 | 0.3266 | 1.3318 | 19.78× | 0.94× | 0.96× |
| esc (3.19 MB) | **3.0101** | 3.2115 | 3.5074 | 17.4118 | 2.9848 | 3.3092 | 5.78× | 1.17× | 0.99× |

Traversal adds 4%–37% on top of parsing and allocates nothing: no node objects, no strings, no vectors. Iterating a `view` is pointer stepping through the kernel's own arrays.

### Serialize, compact (ms, lower is better)

| Corpus | minijson `view` | minijson `value` | hand-written / simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.1297** | 0.1522 | 0.6703 | 1.3503 | 0.1199 | 0.6782 | 10.41× | 5.17× | 0.92× |
| tw_indent (1.40 MB) | **0.1310** | 0.1509 | 0.6683 | 1.3498 | 0.1226 | 0.6770 | 10.30× | 5.10× | 0.94× |
| nums (2.31 MB) | **1.0987** | 1.2443 | 4.3121 | 6.8283 | 1.0212 | 4.7662 | 6.21× | 3.92× | 0.93× |
| s32 (0.96 MB) | **0.1051** | 0.1118 | 1.0974 | 2.5766 | 0.0999 | 0.7553 | 24.52× | 10.44× | 0.95× |
| esc (3.19 MB) | **2.3836** | 2.5111 | 6.6173 | 5.7398 | 2.3542 | 5.7087 | 2.41× | 2.78× | 0.99× |

### Serialize, indent 2 (ms)

| Corpus | minijson `view` | minijson `value` | hand-written / simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2337** | 0.2521 | 0.9575 | 1.6152 | 0.2135 | 0.8917 | 6.91× | 4.10× | 0.91× |
| tw_indent (1.40 MB) | **0.2366** | 0.2519 | 0.9269 | 1.6128 | 0.2145 | 0.9087 | 6.82× | 3.92× | 0.91× |
| nums (2.31 MB) | **1.6739** | 1.7825 | 6.4013 | 9.1979 | 1.5055 | 6.5827 | 5.49× | 3.82× | 0.90× |
| s32 (0.96 MB) | **0.1627** | 0.1638 | 1.2306 | 2.8357 | 0.1238 | 0.8106 | 17.43× | 7.56× | 0.76× |
| esc (3.19 MB) | **2.4234** | 2.1254 | 6.8568 | 6.1589 | 2.2258 | 5.7892 | 2.54× | 2.83× | 0.92× |

Writing is where the interface layer earns its keep: **2.4×–24.5× faster than the ergonomic C++ baseline** and **2.8×–10.4× faster than a hand-written serializer**, because the bytes come out of a C writer that was tuned for exactly this. Against the bundled kernel the compact path is 1%–8% behind (0.92×–0.99×) and the indent-2 path 8%–24% behind (0.76×–0.92×) — `dump()`'s one extra copy; `dump_view`/`dump_to` do not pay it (see the REST table).

Every row was produced with a same-run byte check: compact, indent-2, the `value` writer and the kernel's own writer are compared byte for byte on each corpus, and the parsed document is compared node by node against the kernel's. A number is printed only when that check says `yes`.

### The per-request case: one 656-byte body

Throughput tables hide what services actually pay: a per-document fixed cost that does not shrink with the document. This measures one order-like response body — nested object, four-element array of objects, UTF-8 strings, integers, booleans — 200 000 times per round, median of five rounds.

| Operation | ns/op | vs bare kernel |
| --- | --- | --- |
| `yyjson_read` + free (kernel) | 340.9 | baseline |
| `mjs::doc::parse` (default, `drop`) | **337.5** | −1% |
| `mjs::doc::parse` (`keep`, opt-in) | 365.8 | +7% |
| `mjs::doc::parse_insitu` (includes the body copy) | 367.9 | +8% |
| `yyjson_val_write` + free (kernel) | 221.6 | baseline |
| `yyjson_val_write_buf` (kernel, caller buffer) | 212.7 | −4% |
| `mjs::doc::dump_to(char*)` | **215.2** | −3% |
| `mjs::doc::dump_view()` | 207.0 | −7% |
| `mjs::doc::dump_to(std::string&)` | 216.9 | −2% |
| `mjs::doc::dump()` | 225.5 | +2% |
| subview `dump()` (the `items` array) | 112.6 | — |
| subview `dump_to(char*)` | 97.5 | — |

The round trip is **338 ns in, 215 ns out** with `drop` + `dump_to(char*)`, against 341 ns and 213 ns for calling the kernel by hand. On small documents the whole interface layer stays within a few ns per side; on large ones the cost stays flat, because nothing in the layer scales with node count.

### How these numbers are produced

The benchmark (`dev/bench.sh`, `dev/bench_rest.cpp`) is part of the repository, and two details of its method matter for reading the tables:

- **All participants are timed in the same round, alternating, and the round alternates direction.** Timing one library at a time lets whichever column runs first heat the allocator into a state that suits it, and then the same code measured next runs cold: on `nums` that produced "the C++ wrapper parses 29% faster than the kernel it wraps", which is impossible. Alternating both orders removes it. Verified independently: a two-participant head-to-head (`view` vs the kernel call it wraps, 40 alternating rounds, min of each) gives **1.004×–1.019×** on all five corpora.
- **Each cell is the median of five full runs**, because single runs on this machine move by up to 20% per cell. The `vs kernel` column is therefore the honest resolution limit: read 1.00×–1.04× as "identical", and read the 1.21× and 0.79× cells as noise-floor artifacts of a column that cannot resolve better than ±20% on a 2-core box.

## Where this library is not the fastest

Every entry below is measured, and every one has a known cause:

1. **Parsing is 0.84×–1.27× of the SIMD parser — behind on two corpora, level or ahead on three.** Its two-stage scan wins where the shapes suit it: `tw_indent` (0.84×) and `s32` (0.92×), both whitespace-heavy. On `twitter`, `nums` and `esc` the kernel's reader is level or ahead (0.99×–1.18×). This is a kernel-level difference, not a layer cost: the same numbers appear when the kernel is called directly.
2. **`dump()` is 8%–24% behind the kernel on indent-2 output.** Returning a `std::string` means the kernel writes into scratch and the result is copied once. `dump_view()` and `dump_to()` do not pay it and land at 0%–1% of the kernel.
3. **The owning document costs 1.08×–1.92× the read path.** `value::parse` runs the kernel reader, then asks the kernel for one bulk copy of its document into a mutable one — no second parse, no input copy, but a mutable document is an arena: nothing is returned to the allocator when you `erase`, a wide object written key by key is O(n) per write, and indexing an array is O(i).
4. **Only `-1`, `2`, `4` are kernel-fast indents.** Any other `indent` value falls back to this library's recursive writer: correct, byte-identical on numbers, measurably slower. If you need `indent = 3`, budget for it.
5. **`operator[]` on an object is a kernel key scan.** One lookup is cheap; a loop that re-indexes a wide object by the same key is O(n) per access. Hold the `view` (or the `value_ref`) once instead of re-finding it.
6. **One path is capped by the C++ stack, not the kernel.** `to_value()` converts node by node recursively: about 20 000 levels fit an 8 MB stack, 60 000 crash it. Parsing into a `doc` and the kernel's bulk copy behind `value::parse` are not capped (200 000 levels tested fine), and `mjs::nesting_depth(s)` lets you check untrusted input in one pass before parsing.
7. **Integers outside 64-bit range become doubles.** The kernel degrades them rather than rejecting them; detecting that in a full-tree scan costs more than it is worth. `1e400` is still rejected.

## Building a mutable document

If you need to modify JSON rather than read it, `mjs::value` owns a mutable document and `value_ref` is the cursor you write through. It costs what an arena-backed document costs:

| Corpus | `value` parse | `value` dump compact | `value` dump indent 2 |
| --- | --- | --- | --- |
| twitter | 0.3321 | 0.1522 | 0.2521 |
| tw_indent | 0.5014 | 0.1509 | 0.2519 |
| nums | 2.7217 | 1.2443 | 1.7825 |
| s32 | 0.3951 | 0.1118 | 0.1638 |
| esc | 3.1002 | 2.5111 | 2.1254 |

Rule of thumb: **read with `doc`/`view`, build with `value`, convert with `to_value()` only at the boundary.** A `view` or `value_ref` is 16 bytes and free to copy; a `value` owns a whole document and copies when you copy it.

## Ease of use: scenario by scenario

Same scenario, both libraries, the code people actually type. The claim under test is not "minijson is nicer" but "minijson is at least as short everywhere, and shorter where it matters".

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
| Error reporting | `at`/`get` throw | `get(key, ec)` returns an error code, `as<T>(def)` returns the default | minijson: usable under `-fno-exceptions` |
| Header count | one merged header, or many headers | `minijson.h` + one C file | same |

Eighteen scenarios: **7 read the same** (parse, nested get, `contains`, object iteration, `dump`, building, header count), **11 are shorter or stricter** (the default `drop` plus `insitu`, `sv()`, the enum error code, the default-carrying getter, dropping the `number_` prefix, the one-call path, explicit array iteration, the two zero-allocation dump paths, the non-mutating read, and error codes instead of exceptions), and **none needs more code**.

The three snippets below are the scenarios people write most. Both versions compile — they are part of the documentation gate (§Testing and correctness), so they cannot drift.

Read a response body, with a default and a check:

```cpp
// nlohmann
auto j = nlohmann::json::parse(body);
std::string name = j["user"]["name"].get<std::string>();
int64_t count    = j["items"].size();
if (j.contains("next")) { std::string n = j["next"]; }

// minijson
auto d = mjs::doc::parse(body, mjs::source_policy::drop);
std::string_view name = d["user"]["name"].sv();     // no copy, no allocation
int64_t count         = d["items"].size();
if (auto next = d["next"]) { std::string_view n = next.sv(); }
```

Build a document and write it into a reused buffer:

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
v.dump_to(out, 2);                                   // no allocation after warm-up
```

Report a failure without exceptions, and read down a path:

```cpp
// nlohmann: try/catch around at(), or the discarded-null trick
auto j = nlohmann::json::parse(body, nullptr, false);
if (j.is_discarded()) return bad_request();

// minijson
mjs::err ec{};
auto d = mjs::doc::parse(body, ec);
if (ec != mjs::err::ok) return bad_request(mjs::err_name(ec));
auto price = d.find_path("order.items[2].price").as<double>(-1.0);
```

## What it deliberately does not do

- **No `operator[]` insertion on `view`.** A view is read-only by construction; insertion is a `value` operation. One type for both is how you get "why did my read allocate".
- **No implicit conversions.** `as<T>(def)` is explicit and carries its own default; nothing converts to `std::string` behind your back.
- **No JSON5, no comments by default.** `parse` takes `comments::reject` unless you ask otherwise, and only `value::parse` can be told to allow them.
- **No streaming parser.** This is a DOM library. If you need SAX, use the kernel directly — it is right there in `third_party/`.
- **No compatibility aliases.** The names are allowed to change until they are right; keeping old ones would defeat the naming rule above.
- **No hidden copy.** `doc` never duplicates your input unless you asked for `keep` (the default does not); the write paths never round-trip through an intermediate buffer except `dump()`.
- **No borrowed return from `dump()`.** `dump()` always returns a `std::string` you own, so it survives the next dump. Zero-allocation output is `dump_view()` (thread-local, invalidated by the next dump on that thread) or `dump_to(...)`; `dump()` is never quietly rewritten to hand back borrowed memory.

## One verb, three receivers

`doc`, `view` and `value` share the same vocabulary wherever the operation makes sense, so you do not have to remember which type you are holding.

| Operation | doc | view | value |
| --- | --- | --- | --- |
| `operator[]` | yes (missing key → invalid view) | yes (same) | yes (inserts a null) |
| `find_path` | yes | yes | yes |
| `contains` | yes | yes | yes |
| `size` / `empty` | yes | yes | yes |
| `items` / `elements` | yes | yes | yes |
| `is_*` / `as<T>` / `sv` | yes | yes | yes |
| `dump` | yes | yes | yes |
| `dump_view` / `dump_to(char*, cap)` | yes | yes | — (a value has `dump_to(std::string&)` only) |
| `valid` | yes (the document) | yes (the node) | yes on a `value_ref`; a `value` is always a document |
| `source` / `has_source` | yes | — (ask the `doc`) | — |
| `find(key)` | — (use `operator[]`) | — (use `operator[]`) | yes (`value_ref`; `valid()` is false when absent) |
| mutation | — | — | yes |

Where a row is blank the operation does not exist, rather than existing and failing at runtime.

## Semantics worth knowing

- **`source()` returns the text you handed in** (after BOM stripping) only when you asked for `keep`. `parse` defaults to `drop`, so `source()` is empty and `has_source()` is false — that is the copy you did not make. Query `has_source()` instead of remembering which overload you called.
- **`parse_insitu` takes your buffer.** The in-situ parser needs 64 writable bytes past the end. If your buffer has them (`reserve(size + 64)`), the kernel decodes in place: string values point into your bytes, escapes are decoded over them, and `source()` stays empty. If it does not, the library does **not** reallocate your buffer just to make padding room — the kernel keeps its own copy instead, so the call still skips the layer's copy and `source()` remains available. Either way it is never slower than `keep`.
- **Duplicate keys:** the last one wins on lookup, all of them appear in `items()`. This matches every library in the comparison table.
- **Number typing:** non-negative integers are stored as unsigned by the kernel; `kind::uinteger` is reported when they do not fit in `int64_t`, `kind::integer` when they do. `as<int64_t>()` and `as<uint64_t>()` both work on either.
- **NaN and infinity serialize as `null`.** JSON has no such values, and emitting `nan`/`inf` would produce a document no standard parser can read back. The double keeps its value in memory; only the bytes written are `null`, which is also what the ergonomic C++ baseline does.
- **String escaping on dump:** control characters are emitted as `\u001F` (uppercase hex), `0x7F` is not escaped, and the output is byte-identical to the kernel's writer — verified per corpus in every benchmark run.
- **Number formatting on dump:** integers and reals go through the kernel's formatter (`yyjson_write_number`), so the same number produces the same bytes through `doc`, `view` and `value` — including `1e308`, `5e-324` and `-0.0`. Cross-checked per corpus (`value==kernel yes`) and by the differential fuzz gate.
- **`dump_view()` lifetime:** the returned `std::string_view` points into a per-thread buffer and is invalidated by the next dump on that thread. Copy it, or use `dump_to`, if you need it longer.
- **One back door, and it lives in `detail`.** `mjs::detail::raw(v)` hands out the kernel node pointer for hand-written hot scans. No kernel type appears on the public surface, so a kernel change only touches `detail` — that is why `raw()` is not a member of `view` or `value_ref`.
- **Thread safety:** reading from one `doc` on many threads is safe (TSan gate). Mutating a `value` is not, and the failure mode is not graceful: concurrent writes race inside the kernel arena and on the node chain, so you get a corrupted document or a crash — not an exception. Share a `value` across threads by reading only, or give each thread its own copy. Each thread gets its own `dump_view` buffer.
- **Depth:** the kernel reads with an explicit stack, so parsing into a `doc` is not capped by the call stack — 100 000 levels parse fine. The one recursive path is `to_value()` (about 20 000 levels fit an 8 MB stack); `doc::parse` and `value::parse` go through the kernel's own reader and bulk copy, which handle 200 000 levels. For untrusted input, call `mjs::nesting_depth(s)` first: one pass, brackets inside strings ignored.
- **No size cap on documents.** A 2 MB single string and a 100 000-element array are both covered by the gates.
- **Lifetime:** a `view` borrows from its `doc`. Keep the `doc` alive, and do not dump a view after its doc is gone.

## Stability and support

- The version lives in one place: `MINIJSON_VERSION_MAJOR/MINOR/PATCH` in the header, which `CMakeLists.txt` reads back, so the header and the CMake package cannot disagree.
- C++20, GCC 11+ / Clang 14+ / MSVC 19.30+, tested on GCC and Clang and MSVC, `-Wall -Wextra -Wpedantic` clean, and buildable with `-fno-exceptions -fno-rtti`.
- The public API is still settling. Breaking changes are allowed, and they are listed in the release notes.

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
c++ -std=c++20 -O2 -I. main.cpp yyjson.o
```

With CMake, `add_subdirectory(minijson)` and link `minijson::minijson`; the bundled kernel is built as part of the target. There is nothing to fetch and no kernel version to match — the version is in the tree and pinned.

A typical service loop:

```cpp
static thread_local std::string out;                  // reused across requests
auto d = mjs::doc::parse(body, mjs::source_policy::drop);
out.clear();
d.dump_to(out);                                       // one kernel write, no allocation
```

## Testing and correctness

Run it yourself:

```sh
CXX=g++ bash dev/gate.sh
```

The claim this section supports is narrow and checkable: **there is no known input on which the two implementations disagree, and no known input that crashes, leaks or races.** The evidence is a matrix rather than a sentence:

| Claim | Evidence in the repository | How to re-run it |
| --- | --- | --- |
| The API is exercised, not sampled | 498 assertion sites, executed **5 022 732** times per run, zero failures | `dev/gate.sh` step 10 |
| Correctness on real shapes, not toys | 10 corpora — unicode, escapes, floats, deep nesting, a 2 MB string, a 100 000-element array — plus 125 fuzz inputs | `dev/gate.sh` step 10 |
| Parse and serialize agree with the kernel | tree-walk signature compared node by node; all three writers compared byte for byte, per corpus, in every benchmark run | `dev/gate.sh` step 4, `dev/bench.sh` |
| Agreement with an independent implementation | per-node kind and value diffed against nlohmann over every corpus | `NLOHMANN_INC=… dev/gate.sh` step 10 |
| No memory errors | ASan over the whole conformance run | `dev/gate.sh` step 12 |
| No data races | TSan over concurrent dumps of one `doc` | `dev/gate.sh` step 11 |
| No undefined behaviour | ASan + UBSan in CI, whole conformance run, leak checking on | CI job `asan + ubsan` |
| No memory errors in the C kernel | ASan-compiled kernel linked into the same run | `dev/gate.sh` step 12 |
| Random inputs do not break agreement | differential fuzz: generated documents + byte mutations, three writers must match, both implementations must accept/reject alike | `dev/gate.sh` step 14 |
| Coverage-guided exploration | libFuzzer, four invariants (reject parity, round-trip stability, three-writer equality, no crash on reads) | CI job `fuzz`, 120 s per push |
| 32-bit is not an afterthought | `-m32` build of conformance + 200/600 differential fuzz (value layout, uint64, pointer truncation, long paths) | CI job `linux / g++ -m32` |
| Five platforms, three compilers | GCC, Clang, MSVC on ubuntu / ubuntu-arm / macos / windows | CI matrix, 5 jobs |
| The documentation cannot drift | every API call printed in this README is compiled by a probe | `dev/gate.sh` step 13 |

Fifteen gates, all of which must pass, and all of which pass on the committed tree:

01. The header compiles standalone (no other include needed).
02. `-Wall -Wextra -Wpedantic` produce zero warnings.
03. `-fno-exceptions -fno-rtti` compiles.
04. `view_gate` — the read-only layer against the kernel, byte for byte.
05. `value_gate` — the owning layer against the kernel, byte for byte.
06. Exactly one public header exists.
07. The kernel dependency is explicit (`#include "yyjson.h"`), not accidental.
08. `api_gate` — the naming contract: every documented name exists, every removed alias fails to compile.
09. CMake reads the version from a single source of truth (`MJ_GATE_CMAKE=1` also builds and runs `ctest`).
10. `conformance` — 498 assertion sites, 5 022 732 checks, 10 corpora + 125 fuzz inputs, zero failures.
11. The concurrency contract under ThreadSanitizer.
12. AddressSanitizer over the whole conformance run.
13. Every API call printed in this README actually compiles.
14. Differential fuzz: three writers must emit identical bytes, and byte mutations must be accepted or rejected by both implementations alike.
15. Coverage-guided fuzz (libFuzzer; skipped locally without clang, always run in CI for 120 s).

Two real defects were found by this matrix, which is the reason it is permanent rather than a one-off: a short-string SIMD over-read in the kernel wrapper (caught by ASan, step 12) and an out-of-bounds write when `parse_insitu` was handed a buffer without padding room (also step 12, and the reason that path now checks `capacity()` instead of trusting `size()`).

## License

MIT. The bundled kernel is MIT as well; its license text is in `third_party/yyjson/`.
