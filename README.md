# minijson

**English** | [简体中文](README.zh-CN.md)

**One header. Zero-copy reads. 4.9×–21.3× faster parsing and 2.2×–18.8× faster serialization than the ergonomic C++ baseline — at the speed of the bundled C kernel itself.**

`minijson` is a single C++20 header over a hand-tuned C JSON kernel that ships in the tree. It keeps the vocabulary C++ programmers already write — `is_*`, `as<T>`, `contains`, `find_path`, `operator[]`, `dump` — and answers every read with a cursor instead of an object, so navigation allocates nothing.

It covers both directions in one API: read with a `view`, build with a `value`. And it measures itself against five other libraries in one process, in one binary, rather than quoting a number from someone else's blog post.

## At a glance

| | |
|---|---|
| Parse | **0.98×–1.04×** of the bundled C kernel (no interface tax); **4.9×–21.3×** faster than the ergonomic C++ baseline; **0.68×–0.98×** of the SIMD parser — behind it on all five corpora, worst on number-heavy input |
| Serialize | **2.2×–18.8×** faster than the ergonomic C++ baseline, **2.1×–10.0×** faster than a hand-written serializer; `dump_view`/`dump_to` land at **0.99×–1.02×** of the kernel, while `dump()` pays one copy (REST +2%, indent-2 3%–27% behind) |
| Read path | zero copy: a 16-byte handle, no allocation, no string copy; indexing, iteration and path lookup never materialize a node |
| Wire path | `source_policy::drop` removes the interface layer's input copy; `parse_insitu` removes the kernel's copy too |
| Ease of use | 18 scenarios compared line by line against the ergonomic C++ baseline: none needs more code, 7 read the same, 11 are shorter or stricter |
| Dependency | one header plus one bundled C file; no package manager, no kernel version to match |
| Footprint | `view` 16 bytes, `value` 96 bytes, C++20, `-fno-exceptions -fno-rtti` buildable |
| Tests | 440 assertion sites executed **5 022 727** times per run, 10 corpora + 125 fuzz inputs, 15 gates, 8 CI jobs across 5 platforms and 32-bit |

## What this library is

Three types, one header, no overlap between them:

- **`mjs::doc`** owns a parsed document. It holds the kernel document and, by default, one copy of the source text so `source()` keeps working. It is the only owner.
- **`mjs::view`** is a non-owning cursor into a document — two pointers, 16 bytes, copyable like an iterator. `doc::root()` gives you one; every navigation step gives you another.
- **`mjs::value`** is a standalone, mutable, owning tree, for when you need to build JSON rather than read it.

Navigation on `doc` and `view` is zero-copy: `d["a"]["b"]` walks kernel pointers and returns a cursor, never an intermediate object. Only `mjs::value` copies, because only `mjs::value` is meant to own.

So "which type do I hold" is answered by structure, not taste: **read with `view`, edit with `value`**, cross over only when you have decided to edit.

## Why this design

There are three ways to get a fast JSON library in C++, and the first two each cost you something:

| Approach | What you get | What it costs |
| --- | --- | --- |
| A fast C kernel on its own | kernel speed | you hand-write C-style traversal, no modern API |
| An ergonomic C++ library | a pleasant API | 4.9×–21.3× slower parsing, 2.2×–18.8× slower writing, one allocation per node |
| A thin layer over a fast kernel (this one) | kernel speed **and** the API | 0.79×–1.04× of the kernel, never more |

The third row is the whole design: the layer may never cost more than a copy, and where it costs a copy, the API offers you a path that does not take it (`source_policy::drop`, `dump_view`, `dump_to`).

Two shapes were tried and measured before this one, which is why this document can state their limits as facts:

- **Writing the parser from scratch** reached 0.9×–1.1× of the SIMD parser after a long campaign, and still lost on the corpora that matter.
- **Wrapping the SIMD parser** matched it on parsing but had nothing to serialize with: that parser ships no writer, so writing stayed hand-written, and hand-written C++ serialization is 2.1×–10.0× slower than a tuned C writer (measured in the tables below).

## Core advantages

1. **No interface tax on reading.** `doc::parse(s, source_policy::drop)` is literally the kernel call plus a destructor, so it lands at 0.98×–1.04× of the kernel on five corpora. Nothing in the layer walks the tree twice.
2. **Serialization in the top class.** Bytes come from the kernel's writer, straight into the buffer you will keep: 2.2×–18.8× faster than the ergonomic C++ baseline and 2.1×–10.0× faster than a hand-written serializer.
3. **Three of four write paths allocate nothing.** `dump_view` (thread-local buffer), `dump_to(char*, cap)` and `dump_to(std::string&)` reuse memory; only `dump()` returns a fresh `std::string`, and it is the only path that pays a copy.
4. **Zero-copy reads.** `doc` and `view` are cursors. Indexing, iteration and path lookup allocate nothing, and a subtree dump is one kernel call over that node.
5. **You choose what to copy.** `keep` (default) preserves `source()`; `drop` gives the copy back; `adopt` takes ownership of your buffer; `parse_insitu` lets the kernel decode in place. Same API in all four cases.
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
- `minijson view` is this library's read path with `source_policy::drop` — the setting recommended for services. `minijson value` is the owning tree.
- Five comparison configurations are compiled into the same process: the SIMD parser, the ergonomic C++ baseline, the bundled C kernel driven directly, RapidJSON, and a hand-written serializer over the SIMD parser's DOM (that parser ships no writer, so this is the only serializer that design can offer).
- Times are ms, **median of five independent 60-iteration runs**, and every run alternates all participants round by round in both directions (see §How these numbers are produced).
- `vs nlohmann` / `vs simdjson` / `vs kernel` are speed-up factors of `view` against that column: above 1.0 means this library is faster. The `kernel` column is the bundled C kernel itself, so its factor measures the interface tax, not a competitor.

### Parse (ms, lower is better)

| Corpus | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2199** | 1.3445 | 0.1999 | 4.6843 | 0.2218 | 0.7435 | 21.30× | 0.91× | 1.01× |
| tw_indent (1.40 MB) | **0.4768** | 1.6609 | 0.3704 | 6.5114 | 0.4761 | 1.2216 | 13.66× | 0.78× | 1.00× |
| nums (2.31 MB) | **2.0554** | 11.5159 | 1.9665 | 34.0307 | 2.1296 | 5.0298 | 16.56× | 0.96× | 1.04× |
| s32 (0.96 MB) | **0.3528** | 1.7147 | 0.2413 | 5.7579 | 0.3615 | 1.5402 | 16.32× | 0.68× | 1.02× |
| esc (3.19 MB) | **3.2394** | 5.6943 | 3.1595 | 15.9183 | 3.2537 | 3.2200 | 4.91× | 0.98× | 1.00× |

Reading this table: parsing is **4.9×–21.3× faster than the ergonomic C++ baseline** and **0.98×–1.04× of the bundled kernel**, i.e. the interface layer costs nothing on the read path. Against the SIMD parser it is **behind on all five corpora** (0.68×–0.98×): that parser's two-stage SIMD design is genuinely faster at scanning digits and whitespace, and the gap is widest on `s32` (0.68×) and `tw_indent` (0.78×), which are exactly the shapes it is built for. `minijson value` pays for the tree it builds: 1.8×–6.1× the read path.

### Parse + full-tree traversal (ms)

| Corpus | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.3012** | 1.5388 | 0.2963 | 4.8480 | 0.3010 | 0.8306 | 16.10× | 0.98× | 1.00× |
| tw_indent (1.40 MB) | **0.5681** | 1.8208 | 0.4681 | 6.5946 | 0.5593 | 1.2886 | 11.61× | 0.82× | 0.98× |
| nums (2.31 MB) | **2.7880** | 12.3313 | 2.6871 | 36.4754 | 2.7061 | 5.5568 | 13.08× | 0.96× | 0.97× |
| s32 (0.96 MB) | **0.4429** | 1.7951 | 0.3133 | 5.8345 | 0.4162 | 1.6340 | 13.17× | 0.71× | 0.94× |
| esc (3.19 MB) | **3.3849** | 5.9001 | 3.3027 | 16.2105 | 3.3506 | 3.3338 | 4.79× | 0.98× | 0.99× |

Traversal adds 4%–37% on top of parsing and allocates nothing: no node objects, no strings, no vectors. Iterating a `view` is pointer stepping through the kernel's own arrays.

### Serialize, compact (ms, lower is better)

| Corpus | minijson `view` | minijson `value` | hand-written / simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.1318** | 0.4343 | 0.6619 | 1.3978 | 0.1289 | 0.4820 | 10.61× | 5.02× | 0.98× |
| tw_indent (1.40 MB) | **0.1468** | 0.4350 | 0.6668 | 1.4061 | 0.1351 | 0.5070 | 9.58× | 4.54× | 0.92× |
| nums (2.31 MB) | **1.8710** | 6.3633 | 4.5006 | 7.1602 | 1.7173 | 3.4793 | 3.83× | 2.41× | 0.92× |
| s32 (0.96 MB) | **0.1350** | 0.4942 | 1.3531 | 2.5342 | 0.1638 | 0.8157 | 18.77× | 10.02× | 1.21× |
| esc (3.19 MB) | **3.0213** | 5.4775 | 6.1943 | 6.6144 | 2.9742 | 2.6716 | 2.19× | 2.05× | 0.98× |

### Serialize, indent 2 (ms)

| Corpus | minijson `view` | minijson `value` | hand-written / simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.3103** | 0.6056 | 1.0045 | 1.6247 | 0.2487 | 0.5393 | 5.24× | 3.24× | 0.80× |
| tw_indent (1.40 MB) | **0.3185** | 0.6026 | 0.9944 | 1.6562 | 0.2523 | 0.5819 | 5.20× | 3.12× | 0.79× |
| nums (2.31 MB) | **2.5459** | 7.5592 | 6.7231 | 9.2836 | 2.2200 | 5.4214 | 3.65× | 2.64× | 0.87× |
| s32 (0.96 MB) | **0.1987** | 0.6151 | 1.4731 | 2.7415 | 0.1726 | 0.8735 | 13.80× | 7.41× | 0.87× |
| esc (3.19 MB) | **3.0510** | 5.5522 | 6.4264 | 7.1651 | 2.9561 | 2.6718 | 2.35× | 2.11× | 0.97× |

Writing is where the interface layer earns its keep: **2.2×–18.8× faster than the ergonomic C++ baseline** and **2.1×–10.0× faster than a hand-written serializer**, because the bytes come out of a C writer that was tuned for exactly this. Against the bundled kernel the compact path is within noise (0.92×–1.21×) and the indent-2 path is 3%–27% behind, which is the one extra copy `dump()` performs — `dump_view`/`dump_to` do not pay it (see the REST table).

Every row was produced with a same-run byte check: compact, indent-2, the `value` writer and the kernel's own writer are compared byte for byte on each corpus, and the parsed tree is compared node by node against the kernel's. A number is printed only when that check says `yes`.

### The per-request case: one 656-byte body

Throughput tables hide what services actually pay: a per-document fixed cost that does not shrink with the document. This measures one order-like response body — nested object, four-element array of objects, UTF-8 strings, integers, booleans — 200 000 times per round, median of five rounds.

| Operation | ns/op | vs bare kernel |
| --- | --- | --- |
| `yyjson_read` + free (kernel) | 372.1 | baseline |
| `mjs::doc::parse` (`drop`) | **373.4** | +0.3% |
| `mjs::doc::parse` (`keep`, default) | 395.2 | +6% |
| `mjs::doc::parse_insitu` (includes the body copy) | 390.4 | +5% |
| `yyjson_val_write` + free (kernel) | 217.6 | baseline |
| `yyjson_val_write_buf` (kernel, caller buffer) | 203.6 | −6% |
| `mjs::doc::dump_to(char*)` | **201.3** | −1% |
| `mjs::doc::dump_view()` | 203.4 | 0% |
| `mjs::doc::dump_to(std::string&)` | 207.9 | +2% |
| `mjs::doc::dump()` | 221.3 | +2% |
| subview `dump()` (the `items` array) | 112.6 | — |
| subview `dump_to(char*)` | 97.5 | — |

The round trip is **373 ns in, 201 ns out** with `drop` + `dump_to(char*)`, against 372 ns and 204 ns for calling the kernel by hand. On small documents the whole interface layer is under 2 ns per side; on large ones the cost stays flat, because nothing in the layer scales with node count.

### How these numbers are produced

The benchmark (`dev/bench.sh`, `dev/bench_rest.cpp`) is part of the repository, and two details of its method matter for reading the tables:

- **All participants are timed in the same round, alternating, and the round alternates direction.** Timing one library at a time lets whichever column runs first heat the allocator into a state that suits it, and then the same code measured next runs cold: on `nums` that produced "the C++ wrapper parses 29% faster than the kernel it wraps", which is impossible. Alternating both orders removes it. Verified independently: a two-participant head-to-head (`view` vs the kernel call it wraps, 40 alternating rounds, min of each) gives **1.004×–1.019×** on all five corpora.
- **Each cell is the median of five full runs**, because single runs on this machine move by up to 20% per cell. The `vs kernel` column is therefore the honest resolution limit: read 1.00×–1.04× as "identical", and read the 1.21× and 0.79× cells as noise-floor artifacts of a column that cannot resolve better than ±20% on a 2-core box.

## Where this library is not the fastest

Every entry below is measured, and every one has a known cause:

1. **Parsing is 0.68×–0.98× of the SIMD parser — behind on every corpus.** Its two-stage SIMD scan beats a general-purpose C scanner on digits and whitespace; `s32` (0.68×) and `tw_indent` (0.78×) are the worst cases, and even `esc` only ties (0.98×). This is a kernel-level difference, not a layer cost: the same gap appears when the kernel is called directly.
2. **`dump()` is 3%–27% behind the kernel on indent-2 output.** Returning a `std::string` means the kernel writes into scratch and the result is copied once. `dump_view()` and `dump_to()` do not pay it and land at 0%–1% of the kernel.
3. **The owning tree costs 1.8×–6.1× the read path.** `value::parse` runs the kernel reader and fills a mutable tree in one pass (no second parser, no input copy), but a tree is a tree: one `value` per node, one string per key and value, one vector per container.
4. **Only `-1`, `2`, `4` are kernel-fast indents.** Any other `indent` value falls back to this library's recursive writer: correct, byte-identical on numbers, measurably slower. If you need `indent = 3`, budget for it.
5. **`operator[]` on an object is a kernel key scan.** One lookup is cheap; a loop that re-indexes a wide object by the same key is O(n) per access. Hold the `view` (or the `value*`) once instead of re-finding it.
6. **Two paths are capped by the C++ stack, not the kernel.** `to_value()` is recursive: about 20 000 levels work, 25 000 crash an 8 MB stack. `value::parse`/`reload` cap the build at 512 levels by design. Parsing into a `doc` is not capped at all (100 000 levels fine), and `mjs::nesting_depth(s)` lets you check untrusted input in one pass before parsing.
7. **Integers outside 64-bit range become doubles.** The kernel degrades them rather than rejecting them; detecting that in a full-tree scan costs more than it is worth. `1e400` is still rejected.

## Building a mutable tree

If you need to modify JSON rather than read it, `mjs::value` is the owning tree. It costs what an owning tree costs:

| Corpus | `value` parse | `value` dump compact | `value` dump indent 2 |
| --- | --- | --- | --- |
| twitter | 1.3445 | 0.4343 | 0.6056 |
| tw_indent | 1.6609 | 0.4350 | 0.6026 |
| nums | 11.5159 | 6.3633 | 7.5592 |
| s32 | 1.7147 | 0.4942 | 0.6151 |
| esc | 5.6943 | 5.4775 | 5.5522 |

Rule of thumb: **read with `doc`/`view`, build with `value`, convert with `to_value()` only at the boundary.** A `view` is 16 bytes and free to copy; a `value` is a tree and is not.

## Ease of use: scenario by scenario

Same scenario, both libraries, the code people actually type. The claim under test is not "minijson is nicer" but "minijson is at least as short everywhere, and shorter where it matters".

| Scenario | nlohmann | minijson | Verdict |
| --- | --- | --- | --- |
| Parse a string | `auto j = json::parse(s);` | `auto d = mjs::doc::parse(s);` | same |
| Parse with an error code | `json::parse(s, nullptr, false)` + `is_discarded()` | `mjs::doc::parse(s, ec)` + `ec == mjs::err::ok` | minijson: one enum, no discarded sentinel |
| Parse without keeping the source | — (always copies) | `mjs::doc::parse(s, mjs::source_policy::drop)` | minijson: offers a choice the baseline does not have |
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

Eighteen scenarios: **7 read the same** (parse, nested get, `contains`, object iteration, `dump`, building, header count), **11 are shorter or stricter** (the `drop` and `insitu` options, `sv()`, the enum error code, the default-carrying getter, dropping the `number_` prefix, the one-call path, explicit array iteration, the two zero-allocation dump paths, the non-mutating read, and error codes instead of exceptions), and **none needs more code**.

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
- **No hidden copy.** `doc` never duplicates your input unless you asked for `keep`; the write paths never round-trip through an intermediate buffer except `dump()`.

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
| `valid` | yes (the document) | yes (the node) | — (a value is always a node) |
| `find(key)` | — (use `operator[]`) | — (use `operator[]`) | yes (`const value*`, null when absent) |
| mutation | — | — | yes |

Where a row is blank the operation does not exist, rather than existing and failing at runtime.

## Semantics worth knowing

- **`source()` returns the text you handed in** (after BOM stripping) for `keep` documents only. Under `drop` it is empty — that is the copy you chose not to make.
- **`parse_insitu` takes your buffer.** The in-situ parser needs 64 writable bytes past the end. If your buffer has them (`reserve(size + 64)`), the kernel decodes in place: string values point into your bytes, escapes are decoded over them, and `source()` stays empty. If it does not, the library does **not** reallocate your buffer just to make padding room — the kernel keeps its own copy instead, so the call still skips the layer's copy and `source()` remains available. Either way it is never slower than `keep`.
- **Duplicate keys:** the last one wins on lookup, all of them appear in `items()`. This matches every library in the comparison table.
- **Number typing:** non-negative integers are stored as unsigned by the kernel; `kind::uinteger` is reported when they do not fit in `int64_t`, `kind::integer` when they do. `as<int64_t>()` and `as<uint64_t>()` both work on either.
- **NaN and infinity serialize as `null`.** JSON has no such values, and emitting `nan`/`inf` would produce a document no standard parser can read back. The double keeps its value in memory; only the bytes written are `null`, which is also what the ergonomic C++ baseline does.
- **String escaping on dump:** control characters are emitted as `\u001F` (uppercase hex), `0x7F` is not escaped, and the output is byte-identical to the kernel's writer — verified per corpus in every benchmark run.
- **Number formatting on dump:** integers and reals go through the kernel's formatter (`yyjson_write_number`), so the same number produces the same bytes through `doc`, `view` and `value` — including `1e308`, `5e-324` and `-0.0`. Cross-checked per corpus (`value==kernel yes`) and by the differential fuzz gate.
- **`dump_view()` lifetime:** the returned `std::string_view` points into a per-thread buffer and is invalidated by the next dump on that thread. Copy it, or use `dump_to`, if you need it longer.
- **Thread safety:** reading from one `doc` on many threads is safe (TSan gate). Mutating a `value` is not, and the failure mode is not graceful: concurrent writes race on its child `std::vector`, so you get a corrupted tree, a mismatched size/capacity pair, or a crash inside `realloc` — not an exception. Share a `value` across threads by reading only, or give each thread its own copy. Each thread gets its own `dump_view` buffer.
- **Depth:** the kernel reads with an explicit stack, so parsing into a `doc` is not capped by the call stack — 100 000 levels parse fine. Two recursive paths are: `to_value()` (about 20 000 levels fit an 8 MB stack) and the builder behind `value::parse`/`reload` (capped at 512 levels by design, so deep input fails cleanly). For untrusted input, call `mjs::nesting_depth(s)` first: one pass, brackets inside strings ignored.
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
| The API is exercised, not sampled | 440 assertion sites, executed **5 022 727** times per run, zero failures | `dev/gate.sh` step 10 |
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
10. `conformance` — 440 assertion sites, 5 022 727 checks, 10 corpora + 125 fuzz inputs, zero failures.
11. The concurrency contract under ThreadSanitizer.
12. AddressSanitizer over the whole conformance run.
13. Every API call printed in this README actually compiles.
14. Differential fuzz: three writers must emit identical bytes, and byte mutations must be accepted or rejected by both implementations alike.
15. Coverage-guided fuzz (libFuzzer; skipped locally without clang, always run in CI for 120 s).

Two real defects were found by this matrix, which is the reason it is permanent rather than a one-off: a short-string SIMD over-read in the kernel wrapper (caught by ASan, step 12) and an out-of-bounds write when `parse_insitu` was handed a buffer without padding room (also step 12, and the reason that path now checks `capacity()` instead of trusting `size()`).

## License

MIT. The bundled kernel is MIT as well; its license text is in `third_party/yyjson/`.
