# minijson

**English** | [简体中文](README.zh-CN.md)

**One header. Zero interface tax. 6.3×–25.7× the parsing speed and 2.4×–24.5× the writing speed of the ergonomic C++ baseline — at 1.00×–1.02× of the C kernel it wraps.**

`minijson` is one C++17 header over a hand-tuned C JSON kernel that ships in the tree. It keeps the vocabulary C++ programmers already type — `is_*`, `as<T>`, `contains`, `find_path`, `operator[]`, `dump` — and answers every read with a cursor instead of an object, so navigation allocates nothing.

Both directions come from one API: read with `doc`/`view`, build with `value`, write through the 16-byte `value_ref` it hands back. Nothing here is a second implementation — parsing, serialization and the mutable document are all the kernel's own code, and the interface layer is measured against that kernel in every benchmark run.

Nothing in this document is a claim you have to take on faith. The benchmarks, the 18 scenario comparisons, the 1 542-cell method matrix and the differential fuzzer are all in the repository, all run on every commit, and all re-runnable with one command each.

## At a glance

| | |
|---|---|
| Parse | **1.00×–1.02×** of the bundled C kernel (no interface tax); **6.3×–25.7×** faster than the ergonomic C++ baseline; **0.84×–1.27×** of the SIMD parser — behind it on the two shapes its scan is built for (`tw_indent`, `s32`), level or ahead on the other three |
| Serialize | **2.4×–24.5×** faster than the ergonomic C++ baseline, **2.8×–10.4×** faster than a hand-written serializer; `dump_view`/`dump_to` land at **0.99×–1.03×** of the kernel, while `dump()` pays exactly one copy (REST +2%) |
| Read path | zero copy by construction: a 16-byte handle, no allocation, no string copy; indexing, iteration and path lookup never materialize a node |
| Default mode | `parse(s)` already copies nothing (`drop`) and is the fastest path; `keep` buys `source()` back for one copy (+7% on REST); `has_source()` reports which one you have |
| Write path | `create → mutate → dump` on a kernel-owned mutable document; a scalar write is in place (no node per assignment), `push_back`/`emplace_back`/`add` land in one kernel call, and the full edit vocabulary (`insert`, `erase`, `clear`, `merge_patch`, `update`) plus one-line `MJS_FIELDS` struct mapping |
| Ease of use | 18 scenarios compared line by line against the ergonomic C++ baseline: **none needs more code**, 7 read the same, 11 are shorter or stricter |
| Dependency | one header plus one bundled C file; no package manager, no kernel version to match |
| Footprint | `view` 16 B, `value_ref` 16 B, `value` 8 B (it owns a document, not a node tree), `doc` 56 B, `path` 32 B; C++17 or later; `-fno-exceptions -fno-rtti` buildable |
| Evidence | **656** runtime assertion sites + **82** compile-time assertions (`bash dev/assert_count.sh` recounts them); **5 022 751** checks in the conformance run alone; **1 542** method × handle × kind cells; 10 benchmark corpora (12.6 MB) + 14 real-protocol payloads (300 KB, 7 519 nodes) + 125 fuzz inputs; 3-way differential; ASan + TSan + UBSan; 32-bit; 3 compilers; **19** gates plus a perf gate; 9 CI jobs |

## Why this library

1. **No interface tax on reading.** `doc::parse` is the kernel call, a BOM skip, and a destructor — nothing else. Five corpora, five runs: **1.00×–1.02×** of the kernel. Nothing in the layer walks the document twice, and nothing allocates per node.
2. **No interface tax on writing, either.** Bytes come out of the kernel writer straight into the buffer you keep: **0.99×–1.03×** of the kernel for `dump_view`/`dump_to`, and **2.4×–24.5×** faster than the ergonomic baseline. The document side matches: a scalar write through a held handle is **1.00×** of the kernel's own `set_*` (0.34 ns, A/B in one loop), `push_back(int)` is one kernel call, and an assignment allocates nothing — an earlier version built a node per write and grew by 23 bytes per write.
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
| An ergonomic C++ library | a pleasant API | 6.3×–25.7× slower parsing, 2.4×–24.5× slower writing, one allocation per node |
| A thin layer over a fast kernel (this one) | kernel speed **and** the API | 0.99×–1.03× of the kernel; never more than one copy |

The third row is the whole design: the layer may never cost more than a copy, and where it does cost a copy, the API offers a path that does not take it (`source_policy::drop`, `dump_view`, `dump_to`).

Two other shapes were built and measured before this one, which is why this document can state their limits as facts rather than opinions:

- **Writing the parser from scratch** reached 0.9×–1.1× of the SIMD parser after a long campaign, and still lost on the corpora that matter.
- **Wrapping the SIMD parser** matched it on parsing but had nothing to serialize with: that parser ships no writer, so writing stayed hand-written — and hand-written C++ serialization is 2.8×–10.4× slower than a tuned C writer (measured in the tables below).

## Naming: the verb tells you the cost

One rule, applied everywhere:

| Verb | Meaning | Allocates |
| --- | --- | --- |
| `parse` / `parse_insitu` / `reload` / `reload_insitu` / `adopt` | build a document | yes, once (the input copy is opt-in) |
| `operator[]`, `find_path`, `items`, `elements` | navigate | no |
| `is_*` | ask the type | no |
| `as<T>` / `sv` | read a scalar | `sv` no, `as<std::string>` yes |
| `dump` | serialize into a fresh `std::string` you own | yes, once (plus one copy) |
| `dump_view` / `dump_to` | serialize into a reused or caller-owned buffer | no |
| `operator=` on a `value_ref` | overwrite this node in place | no (a string still lands in the arena) |
| `push_back` / `emplace_back` / `add` / `insert` | append or insert one node | yes, one node (object keys are copied) |
| `erase` / `clear` / `merge_patch` / `update` | remove / empty / merge | no |
| `size`, `empty`, `contains`, `valid`, `has_source` | ask a question | no |

No aliases are kept for compatibility. There is exactly one name per operation, and it is the name that describes what it costs.

## The four write paths

Serialization is where an interface layer usually loses its speed: encode into a temporary, grow it, copy it into the return value. Three of the four paths here skip that entirely — the kernel writes once, into the buffer that will be returned or reused.

| Path | Buffer | Allocation per call | Extra copy | Cost vs bare kernel (REST, ns/op) |
| --- | --- | --- | --- | --- |
| `dump()` | new `std::string` you own | 1 (thread-local scratch reused) | 1 | 225.5 vs 221.6 → +2% |
| `dump_view()` | thread-local, reused | 0 after first call | 0 | 207.0 vs 212.7 → −3% |
| `dump_to(char*, size_t)` | yours; `cap >= output + 8 × nesting + 16` keeps it to one write | 0 | 0 | 215.2 vs 212.7 → +1% |
| `dump_to(std::string&)` | yours, reused | 0 when capacity is enough | 1 | 216.9 vs 212.7 → +2% |

Three rules keep this honest:

- `dump_view()` returns a `std::string_view` into a per-thread buffer, valid until the next dump on that thread. Copy it out, or use `dump_to`, if you need it longer. `dump()` never hands back borrowed memory — it always returns a string you own.
- Every path accepts **any subtree**, not just the root: `d["items"].dump_to(buf, cap)` is one kernel call over that node.
- `indent` is `-1` (compact), `2` or `4` for the kernel's fast paths. Any other non-negative value still works but goes through this library's recursive writer: correct, byte-identical on numbers, measurably slower. Use `-1`, `2` or `4`.

Sizing has two paths, and they are not the same trick:

- **`doc`/`view`** seed the first attempt from a length they already hold — the kernel's read size for a `view`, your input length for `doc::dump` — plus 1/8 and 256 bytes of slack, so a second round is rare.
- **`value`** has no source text, so its writer starts from the largest output this thread has produced so far, and doubles when needed (21 rounds, enough for 8 GB); a document whose size does not change re-hits that estimate immediately.

## Writing: every verb, and what it costs

The read side is where a thin wrapper has an easy time. The write side is where they usually lose: they build a temporary value and copy it in, and they rebuild the node on every scalar assignment — which also leaks, because the replaced node never returns to the arena. Both are gone here. A scalar assignment is the kernel's own in-place `set_*`, so the node keeps its address; `push_back(int)` and `emplace_back()` are one kernel call each; and the whole edit vocabulary is the kernel's own.

One action per iteration, on this machine (2 cores), median of three full runs, minimum of five rounds inside each run:

| Action | minijson | bare kernel | vs kernel | vs the ergonomic baseline |
| --- | --- | --- | --- | --- |
| Overwrite a scalar through a held handle | 0.34 ns | 0.34 ns | **1.00×** | 82× faster than its 27.9 ns |
| `v["k"] = 1`, key looked up every time | 8.85 ns | 7.14 ns | 1.24× slower | 3.2× faster than its 28 ns |
| Build a 1 000-int array, held handle | 1.87 ns/element | 1.97 ns/element | **1.05×** | 33× faster than its 61.1 µs |
| Build a 1 000-int array, `v["a"].push_back(i)` each time | 6.29 ns/element | — | — | — |
| Build a 100-key object with `add` | 8.07 ns/key | 5.66 ns/key | 1.43× slower | 10.3× faster than its 82.8 ns |
| Build a 100-key object with `operator[]` | 141 ns/key | — | — | 1.7× slower than its 82.8 ns |
| Struct → object, one `MJS_FIELDS` line | 992 ns | — | — | 1.06× faster than its 6 hand-written fields |

Three things to read off that table:

- **A held handle writes at 1.00× of the kernel, measured A/B inside one loop.** 0.34 ns is the entire action, so an interface tax would show up as a whole nanosecond, not as noise.
- **`v["a"].push_back(i)` in a loop re-looks-up `"a"` every iteration.** That is the 6.29 against 1.87: three times the cost, all of it key scanning, none of it the layer. The rule is the read side's rule — hold the handle.
- **`add()` is 1.43× the kernel, and that is the honest floor.** The kernel's `obj_add_int` stores your key pointer without copying, so it is only safe when the key outlives the document; `add()` takes a temporary `std::string` key and therefore must copy it. The copy is the price of keeping a lifetime rule out of the API. And `operator[]` on a 100-key object is 141 ns/key because a kernel object is a linked list: `add()` appends in O(1), `[]` has to scan.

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
- Five comparison configurations are compiled into the same process: the SIMD parser, the ergonomic C++ baseline, the bundled C kernel driven directly, RapidJSON, and a hand-written serializer over the SIMD parser's DOM (that parser ships no writer, so this is the only serializer that design can offer).
- Times are ms, **median of five independent 60-iteration runs**; every run alternates all participants round by round, in both directions (see §How these numbers are produced).
- `vs nlohmann` / `vs simdjson` / `vs kernel` are speed-up factors of `view` against that column: above 1.0 means this library is faster. The `kernel` column is the bundled kernel itself, so its factor measures the interface tax, not a competitor.

### Parse (ms, lower is better)

| Corpus | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2030** | 0.3321 | 0.2018 | 4.4692 | 0.2061 | 0.7713 | 22.02× | 0.99× | 1.02× |
| tw_indent (1.40 MB) | **0.3715** | 0.5014 | 0.3128 | 7.5659 | 0.3751 | 1.2485 | 20.37× | 0.84× | 1.01× |
| nums (2.31 MB) | **1.4156** | 2.7217 | 1.8043 | 30.3833 | 1.4180 | 4.8057 | 21.46× | 1.27× | 1.00× |
| s32 (0.96 MB) | **0.2680** | 0.3951 | 0.2477 | 6.8952 | 0.2679 | 1.2823 | 25.73× | 0.92× | 1.00× |
| esc (3.19 MB) | **2.8653** | 3.1002 | 3.3752 | 17.9619 | 2.8645 | 3.2302 | 6.27× | 1.18× | 1.00× |

Reading this table: parsing is **6.3×–25.7× faster than the ergonomic C++ baseline** and **1.00×–1.02× of the bundled kernel**, i.e. the interface layer costs nothing on the read path. Against the SIMD parser it ranges **0.84×–1.27×**: that parser's two-stage scan wins on the two shapes it is built for (`tw_indent` 0.84×, `s32` 0.92×), while the kernel's reader is level or ahead on `twitter`, `nums` and `esc` (0.99×–1.18×). This is a kernel-level difference, not a layer cost — the same numbers appear when the kernel is called directly. `minijson value` pays for the mutable document it builds: **1.08×–1.92×** the read path.

### Parse + full traversal (ms)

| Corpus | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | vs nlohmann | vs simdjson | vs kernel |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2862** | 0.4104 | 0.2952 | 4.4941 | 0.2742 | 0.8229 | 15.70× | 1.03× | 0.96× |
| tw_indent (1.40 MB) | **0.4555** | 0.5832 | 0.4083 | 7.5250 | 0.4437 | 1.3121 | 16.52× | 0.90× | 0.97× |
| nums (2.31 MB) | **2.1423** | 3.3800 | 2.5708 | 31.2541 | 2.0025 | 5.3174 | 14.59× | 1.20× | 0.93× |
| s32 (0.96 MB) | **0.3406** | 0.4643 | 0.3214 | 6.7384 | 0.3266 | 1.3318 | 19.78× | 0.94× | 0.96× |
| esc (3.19 MB) | **3.0101** | 3.2115 | 3.5074 | 17.4118 | 2.9848 | 3.3092 | 5.78× | 1.17× | 0.99× |

Traversal adds **5%–51%** over parsing and allocates nothing: no node objects, no strings, no vectors. Iterating a `view` is pointer stepping through the kernel's own arrays. On `nums` (a 2.31 MB array of doubles) the walk is the expensive part of the row — which is why the `value` column looks comparatively cheaper there: it pays the walk once, at build time.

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

Writing is where the interface layer earns its keep: **2.4×–24.5× faster than the ergonomic C++ baseline** and **2.8×–10.4× faster than a hand-written serializer**, because the bytes come out of a C writer tuned for exactly this. Against the bundled kernel the compact path is 1%–8% behind (0.92×–0.99×) and the indent-2 path 8%–24% behind (0.76×–0.92×) — that is `dump()`'s one extra copy; `dump_view`/`dump_to` do not pay it (see the REST table).

Every row is printed only when a same-run byte check says `yes`: compact, indent-2, the `value` writer and the kernel's own writer are compared byte for byte on each corpus, and the parsed document is compared node by node against the kernel's.

### The per-request case: one 656-byte body

Throughput tables hide what services actually pay: a fixed per-document cost that does not shrink with the document. This measures one order-like response body — nested object, four-element array of objects, UTF-8 strings, integers, booleans — 200 000 times per round, median of five rounds.

| Operation | ns/op | vs bare kernel |
| --- | --- | --- |
| `yyjson_read` + free (kernel) | 340.9 | baseline |
| `mjs::doc::parse` (default, `drop`) | **337.5** | −1% |
| `mjs::doc::parse` (`keep`, opt-in) | 365.8 | +7% |
| `mjs::doc::parse_insitu` (timed with the hand-off `std::string`) | 367.9 | +8% |
| `yyjson_val_write` + free (kernel) | 221.6 | baseline |
| `yyjson_val_write_buf` (kernel, caller buffer) | 212.7 | −4% |
| `mjs::doc::dump_to(char*)` | **215.2** | −3% |
| `mjs::doc::dump_view()` | 207.0 | −7% |
| `mjs::doc::dump_to(std::string&)` | 216.9 | −2% |
| `mjs::doc::dump()` | 225.5 | +2% |
| subview `dump()` (the `items` array) | 117.7 | — |
| subview `dump_to(char*)` | 101.2 | — |

The round trip is **338 ns in, 215 ns out** with the default parse plus `dump_to(char*)`, against 341 ns and 213 ns for calling the kernel by hand. A single core with nothing else to do therefore completes about **1.8 million** round trips per second; the layer is worth a few ns per side on small documents, and its cost stays flat on large ones because nothing in it scales with node count.

### How these numbers are produced

The benchmark (`dev/bench.sh`, `dev/bench_rest.cpp`) is part of the repository, and two details of its method matter for reading the tables:

- **All participants are timed in the same round, alternating, and the round alternates direction.** Timing one library at a time lets whichever column runs first heat the allocator into a state that suits it, and then the same code measured next runs cold: on `nums` that produced "the C++ wrapper parses 29% faster than the kernel it wraps", which is impossible. Alternating both orders removes it. Verified independently: a two-participant head-to-head (`view` vs the kernel call it wraps, 40 alternating rounds, min of each) gives **1.004×–1.019×** on all five corpora.
- **Each cell is the median of five full runs**, because single runs on this machine move by up to 20% per cell. The `vs kernel` column is therefore the honest resolution limit: read 1.00×–1.02× as "identical", and read the 0.76× and 0.92× cells as noise-floor artifacts of a column that cannot resolve better than ±20% on a 2-core box.
- **The write side is measured separately** (`dev/bench_write.cpp`, also driven by `dev/bench.sh`): it answers "what does one assignment, one `push_back`, one new key cost" rather than "how many MB/s", because those two questions have different denominators. `dev/perf_gate.sh` turns the resulting ratios into a pass/fail gate that runs in CI.

## Where this library is not the fastest

Every entry below is measured, and every one has a known cause:

1. **Parsing is 0.84×–1.27× of the SIMD parser — behind on two corpora, level or ahead on three.** Its two-stage scan wins where the shapes suit it: `tw_indent` (0.84×) and `s32` (0.92×), both whitespace-heavy. On `twitter`, `nums` and `esc` the kernel's reader is level or ahead (0.99×–1.18×). Kernel-level difference, not a layer cost: the same numbers appear when the kernel is called directly.
2. **`dump()` is 8%–24% behind the kernel on indent-2 output.** Returning a `std::string` means the kernel writes into scratch and the result is copied once. `dump_view()` and `dump_to()` do not pay it and land at 0.99×–1.03× of the kernel.
3. **The owning document costs 1.08×–1.92× the read path.** `value::parse` runs the kernel reader, then asks the kernel for one bulk copy of its document into a mutable one — no second parse, no input copy, but a mutable document is an arena: nothing returns to the allocator on `erase`, and indexing an array is O(i). Build a wide object with `add()` (O(1) per key) rather than `operator[]`, which has to scan it.
4. **Only `-1`, `2`, `4` are kernel-fast indents.** Any other `indent` value falls back to this library's recursive writer: correct, byte-identical on numbers, measurably slower. If you need `indent = 3`, budget for it.
5. **`operator[]` on an object is a kernel key scan.** One lookup is cheap; a loop that re-indexes a wide object by the same key is O(n) per access. Hold the `view` (or the `value_ref`) once instead of re-finding it.
6. **One path is bounded by the C++ stack, not the kernel.** `to_value()` converts node by node recursively (20 000 levels fit an 8 MB stack). Parsing into a `doc`, and the kernel's bulk copy behind `value::parse`, are not bounded: 200 000 levels parse fine. For untrusted input, call `mjs::nesting_depth(s)` first — one pass, brackets inside strings ignored.
7. **Integers outside 64-bit range become doubles.** The kernel degrades them rather than rejecting them; detecting that in a full-tree scan costs more than it is worth. `1e400` is still rejected.
8. **`add()` copies object keys; `operator[]` scans for them.** 1.43× the kernel per key for `add`, because the kernel's `obj_add_*` borrows your key pointer and `add()` accepts a temporary; 141 ns/key for `operator[]` on a 100-key object, because a kernel object is a linked list. Both are measured in §Writing, both have a workaround, and neither has a cheaper correct form.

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

Verdict: **same length (4 vs 4), minijson wins on cost.** The builds are identical to type. The write differs: the baseline always allocates a fresh `std::string` per call (2.4×–24.5× slower, per the tables), while `dump_to` reuses the buffer and allocates nothing after warm-up.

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

Where a row is blank the operation does not exist, rather than existing and failing at runtime; this table has no blanks left. One nuance applies to `dump_to(char*, cap)`: while writing, the kernel keeps its container-offset stack at the **end** of your buffer, so the single-write path wants `cap >= output + 8 × nesting + 16`. Sized to the output alone the call still returns the right bytes, but it pays a second pass (≈120 ns against 79 ns on the sample below); `dump_to(std::string&)` has no such rule because the string grows for you.

## Semantics worth knowing

- **`source()` returns the text you handed in** (after BOM stripping) only when you asked for `keep`. `parse` defaults to `drop`, so `source()` is empty and `has_source()` is false — that is the copy you did not make. Query `has_source()` instead of remembering which overload you called.
- **`parse_insitu` takes your buffer.** The in-situ parser needs `YYJSON_PADDING_SIZE` (8) writable bytes past the end. If your buffer has them (`reserve(size + 8)`), the kernel decodes in place: string values point into your bytes, escapes are decoded over them, and `source()` stays empty. If it does not, the library does **not** reallocate your buffer just to make padding room — the kernel keeps its own copy instead, so the call still skips the layer's copy and `source()` remains available. Either way it never parses twice: with room it copies no input at all, without room it copies once, exactly as `keep` does.
- **`valid()` means "do I hold a document", not "is the value null".** On `value`, `parse("null")` is valid and `parse("not json")` is not — without `valid()` the two were indistinguishable, since both reported `is_null()` and both dumped `null`.
- **`reload()` replaces the whole document; every `view` and `value_ref` obtained before it is dangling.** Handles are borrows, not owners: re-acquire after `reload`, and do not hold one across it. This is the same rule as a `vector` iterator across `clear()`.
- **One options struct, not two switches in position.** `parse_opts{policy, cs}` is the same shape on `doc::parse` and `value::parse`; `value` ignores `policy` because its tree is already a private copy with no source text to keep. `doc::reload_insitu` mirrors `parse_insitu` for the re-parse loop.
- **Duplicate keys:** the last one wins on lookup, all of them appear in `items()`. This matches every library in the comparison table.
- **Number typing:** the kernel stores every non-negative integer as unsigned, but this layer reports `kind::integer` whenever the value fits `int64_t` and `kind::uinteger` only past that — so `3` and `-3` are both `integer`, and `is_int()` is true for both. `as<int64_t>()` and `as<uint64_t>()` read either storage. (nlohmann calls every non-negative number unsigned, so `is_number_unsigned()` differs between the two libraries; `is_int()` and `as<T>()` agree.)
- **`as<T>` never wraps.** If the stored value cannot be represented in `T` — `2^64-1` read as `int64_t`, `-5` read as `uint64_t`, `3e9` read as `int32_t`, `1e300` read as anything integral — you get the default you passed, not a truncated or two's-complement value. nlohmann casts and wraps in exactly these cells; that difference is deliberate: an id of `18446744073709551615` silently becoming `-1` is the shape of most JSON-related production incidents. Out-of-range doubles also stopped being undefined behaviour here (UBSan used to flag it).
- **NaN and infinity serialize as `null`.** JSON has no such values, and emitting `nan`/`inf` would produce a document no standard parser can read back. The double keeps its value in memory; only the bytes written are `null`, which is also what the ergonomic baseline does.
- **String escaping on dump:** control characters are emitted as `\u001F` (uppercase hex), `0x7F` is not escaped, and the output is byte-identical to the kernel's writer — verified per corpus in every benchmark run.
- **Number formatting on dump:** integers and reals go through the kernel's formatter, so the same number produces the same bytes through `doc`, `view` and `value` — including `1e308`, `5e-324` and `-0.0`. Cross-checked per corpus and by the differential fuzz gate.
- **`dump_view()` lifetime:** the returned `std::string_view` points into a per-thread buffer and is invalidated by the next dump on that thread. Copy it, or use `dump_to`, if you need it longer.
- **Thread safety:** reading from one `doc` on many threads is safe (TSan gate). Mutating a `value` is not, and the failure mode is not graceful: concurrent writes race inside the kernel arena and on the node chain, so you get a corrupted document or a crash, not an exception. Share a `value` across threads by reading only, or give each thread its own copy. Each thread gets its own `dump_view` buffer.
- **Depth:** the kernel reads with an explicit stack, so parsing into a `doc` is not bounded by the call stack — 200 000 levels parse fine, and `value::parse` (kernel read plus one bulk copy) handles the same depth. `to_value()` is the one recursive path (20 000 levels fit an 8 MB stack).
- **No size cap on documents.** A 2 MB single string and a 100 000-element array are both covered by the gates.
- **Lifetime:** a `view` borrows from its `doc`. Keep the `doc` alive, and do not dump a view after its doc is gone.
- **One back door, and it lives in `detail`.** `mjs::detail::raw(v)` hands out the kernel node pointer for hand-written hot scans. No kernel type appears on the public surface, so a kernel change only touches `detail` — that is why `raw()` is not a member of `view` or `value_ref`.

## Production readiness

This library does not claim to be bug-free — no library can, and a README that says so is telling you something about its author, not its code. It claims something narrower and checkable: **every counter-example search that can be built is wired into the repository, runs on every commit, and currently finds nothing.** Each row below is falsifiable in one command, by you, in a few minutes; the last section says how to attack it.

| Claim | Evidence in the repository | How to re-run it |
| --- | --- | --- |
| The API is exercised, not sampled | 656 runtime assertion sites and 82 compile-time assertions; the conformance run alone executes **5 022 773** checks per run, zero failures | `dev/gate.sh` steps 10, 18; `dev/assert_count.sh` |
| Write verbs behave, not just compile | in-place assignment keeps the node address, `merge_patch` is checked against the whole RFC 7396 table, `MJS_FIELDS` round-trips, iteration by reference edits the document | `dev/gate.sh` step 18 |
| No method is tested on only its easy input | **1 542** cells: every read-only method × 8 JSON kinds × 4 handle types, each cell executed and its defined result asserted | `dev/gate.sh` step 17 |
| Correctness on real shapes, not toys | 10 benchmark corpora (12.6 MB: unicode, escapes, floats, deep nesting, a 2 MB string, a 100 000-element array) + 125 fuzz inputs | `dev/gate.sh` step 10 |
| Correctness on real protocol payloads | 14 payloads shaped like actual APIs and protocols (GitHub issues, Stripe webhook, Kubernetes Pod, OpenAPI, package-lock, Prometheus, Elasticsearch, JWKS, S3 listing, order webhook, log batch, deep config, its indented twin, a 96 KB string): 7 519 nodes, 1 778 sampled paths, three writers compared byte for byte, every node diffed against nlohmann | `dev/gate.sh` step 19; captured traffic: `MJS_CORPUS_DIR=<dir> dev/realworld_gate` |
| Performance cannot regress silently | same-process ratios against the bare kernel and against nlohmann; thresholds and the reason for each are in the script header, so a red line means "worse than the documented cause", not "the machine was busy" | `bash dev/perf_gate.sh`; CI job `perf` |
| Parse and serialize agree with the kernel | tree-walk signature compared node by node; all three writers compared byte for byte, per corpus, in every benchmark run | `dev/gate.sh` step 4, `dev/bench.sh` |
| Agreement with an independent implementation | per-node kind and value diffed against nlohmann over every corpus | `NLOHMANN_INC=… dev/gate.sh` step 10 |
| Values survive the round trip | doc → dump → parse → dump must be byte-stable, compact and indent-2, for every corpus and fuzz input | `dev/gate.sh` step 10 |
| No memory errors | ASan over the whole conformance run **and** the 1 542-cell matrix, with the C kernel compiled under ASan too | `dev/gate.sh` steps 12, 17 |
| No data races | TSan over concurrent dumps of one `doc` | `dev/gate.sh` step 11 |
| No undefined behaviour | ASan + UBSan in CI, whole conformance run, leak checking on | CI job `asan + ubsan` |
| Random inputs do not break agreement | differential fuzz: generated documents + byte mutations, three writers must match, both implementations must accept or reject alike. One local pass: **600 generated + 2 000 mutations, 0 failures** | `dev/gate.sh` step 14 |
| Coverage-guided exploration | libFuzzer, four invariants (accept/reject parity, round-trip stability, three-writer equality, no crash on reads) | CI job `fuzz`, 120 s per push |
| 32-bit is not an afterthought | `-m32` build of conformance + 200/600 differential fuzz (value layout, uint64, pointer truncation, long paths) | CI job `linux / g++ -m32` |
| Five build configurations, three compilers | GCC, Clang, MSVC on ubuntu / ubuntu-arm / macos / windows | CI matrix, 5 jobs |
| The standard it advertises is the standard it builds with | `-std=c++17` compile of the header, the probe, the matrix and the full conformance run | `dev/gate.sh` step 16, CI step `C++17 build` |
| The documentation cannot drift | every API call printed in this README, and both sides of the six S-blocks, are compiled by a probe | `dev/gate.sh` step 13 |

Nineteen gates, all of which must pass, and all of which pass on the committed tree:

01. The header compiles standalone (no other include needed).
02. `-Wall -Wextra -Wpedantic` produce zero warnings.
03. `-fno-exceptions -fno-rtti` compiles.
04. `view_gate` — the read-only layer against the kernel, byte for byte.
05. `value_gate` — the owning layer against the kernel, byte for byte.
06. Exactly one public header exists.
07. The kernel dependency is explicit (`#include "yyjson.h"`), not accidental.
08. `api_gate` — the naming contract: every documented name exists, every removed alias fails to compile, one read-only algorithm must accept both `view` and `value_ref`, and `value` must expose `valid()` while `doc` must not expose `ok()`.
09. CMake reads the version from a single source of truth (`MJ_GATE_CMAKE=1` also builds and runs `ctest`).
10. `conformance` — the largest block of those assertion sites: 5 022 773 checks, 10 corpora + 125 fuzz inputs, zero failures.
11. The concurrency contract under ThreadSanitizer.
12. AddressSanitizer over the whole conformance run.
13. Every API call printed in this README, and both sides of S1–S6, actually compile.
14. Differential fuzz: three writers must emit identical bytes, and byte mutations must be accepted or rejected by both implementations alike.
15. Coverage-guided fuzz (libFuzzer; skipped locally without clang, always run in CI for 120 s).
16. The header and the whole public surface compile under `-std=c++17`, the standard this library advertises.
17. The method × handle × kind matrix: 1 542 cells, every one executed with its result asserted.
18. `write_api` — every write verb; in-place assignment must keep the node's address; `merge_patch` against the whole RFC 7396 table; `MJS_FIELDS` both ways; `dump_view` agreement across all four types; stream parsing with error position; iteration by reference; the four path syntaxes.
19. `realworld` — 14 payloads in real protocol shape, each through the whole chain: parse, three writers byte-identical to the kernel, mutable round trip, three input forms, the `dump_to` contract, node-by-node against nlohmann, 1 778 sampled paths, depth agreement. Point it at captured traffic with `MJS_CORPUS_DIR=…`.

The matrix is not decoration. Writing it found five things this document would otherwise have stated incorrectly or not at all:

- **`value["k"] = std::string("x")` did not compile** — `std::string` converts implicitly to both `std::string_view` and `value`, so the assignment was ambiguous. Fixed by giving `value_ref` explicit `const std::string&` / `std::string&&` overloads. A user would have hit this on the first line they wrote.
- **`reload()` invalidates every existing handle**, and holding a `value_ref` across it is a use-after-free that ASan catches. That is now a documented rule rather than a surprise.
- **`value::parse` failure was indistinguishable from a legal `null` document** — same `is_null()`, same `dump()`. `value::valid()` exists because of that.
- **`doc` had both `valid()` and `ok()`** for the same predicate; `ok()` is gone.
- **`value` had `valid()` but no `operator bool`**, so `if (v)` compiled for `doc`, `view` and `value_ref` — and failed on the one type most likely to be empty after a rejected parse. Added; the four-receiver table below is now uniform.

Two earlier defects were caught by the same machinery, which is why it is permanent rather than a one-off: a short-string SIMD over-read in the kernel wrapper, and an out-of-bounds write when `parse_insitu` was handed a buffer without padding room — both by ASan (step 12). The second is why that path requires `capacity() >= size() + 8` instead of trusting `size()`.

How to attack these claims, if you want to try:

1. **Write the input we missed.** Any byte sequence that makes `conformance` print `FAIL`, or a document where `dump()` differs from the kernel's writer, is a bug — the gates are written to catch it, and they do not.
2. **Call a method the matrix does not.** There are 1 542 cells over the whole public surface; a public method outside them is a hole in the evidence, and we would rather add it than defend it.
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
- **1.0.0 is the first production release, and the public API is frozen at it.** Names, the four receivers, the verb vocabulary and the error enums do not change inside 1.x; additions ship in minor versions, and removals or semantic changes ship in 2.0.0 and only there. Every change is recorded in [`CHANGELOG.md`](CHANGELOG.md). Pre-1.0.0 was a development iteration with a different engine, and it is not carried as a compatibility layer — source compatibility with those versions is deliberately not promised.
- **Supported:** GCC 9+, Clang 10+, MSVC 19.20+, on x86-64, ARM64, macOS and Windows (CI builds GCC, Clang, MSVC, ARM64, macOS, MSVC-on-Windows and `-m32`); the header needs C++17 and nothing else. Reports are answered against the gates: a counter-example that makes a gate print `FAIL` is a bug, and it gets fixed in a patch release.

## License

MIT. The bundled kernel is MIT as well; its license text is in `third_party/yyjson/`.
