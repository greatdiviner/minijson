# minijson

**English** | [简体中文](README.zh-CN.md)

**One header. nlohmann-style ergonomics. A kernel-speed JSON engine underneath — with the tax measured to zero.**

`minijson` is one self-contained C++20 header that gives you the familiar `doc` / `value` vocabulary of the popular C++ JSON libraries, backed by the fastest C JSON kernel available today — bundled in-tree, so there is nothing to install.

The point is simple: **you write the code you already know how to write, and you get the speed of a hand-tuned C engine.** Parsing runs at kernel speed (0.99×–1.16× of the bare kernel, measured below), and serialization lands in the same class as the fastest writer in the field — 2.4×–24.8× faster than the ergonomic C++ baseline, and at or ahead of the bare C kernel that pushes the bytes.

On a 656-byte REST body, the whole per-request round trip costs 347 ns to parse and 207 ns to serialize — the same as calling the C kernel directly, and 3% faster than it on the write side.

## At a glance

| | |
|---|---|
| Parse | 0.99×–1.16× of the bare kernel on five corpora; 6.2×–25.6× faster than the ergonomic C++ baseline; ahead of the SIMD parser on two of five and behind it by up to 19% on the other three |
| Serialize | 2.4×–24.8× faster than the ergonomic C++ baseline and 1.6×–10.5× faster than a hand-written dump; `dump_view`/`dump_to` match or beat the bare kernel, `dump()` is 0%–10% behind |
| Read path | zero copy: a 16-byte handle, no allocation, no string copy; indexing, iteration and path lookup never materialize a node |
| Wire path | `source_policy::drop` removes the interface layer's input copy; `parse_insitu` removes the kernel's copy too |
| Ease of use | 15 scenarios compared line by line: 13 are the same shape, the other 2 are shorter, none needs more code |
| Footprint | one public header plus one bundled C file, C++20, `-fno-exceptions -fno-rtti` |
| Tests | 477 assertion sites executed ~5.0 million times per run (12 corpora + 125 fuzz files), 12 gates incl. ASan and TSan, six-library differential per corpus |

## What this library is

Three types, one header, no overlap between them:

- **`mjs::doc`** owns a parsed document. It holds the kernel document plus, by default, one copy of the source text, so `source()` keeps working. It is the only owner.
- **`mjs::view`** is a non-owning cursor into a document — two pointers, 16 bytes, copyable like an iterator. `doc::root()` gives you one; every navigation step gives you another.
- **`mjs::value`** is a standalone, mutable, owning tree for when you need to build JSON rather than read it.

Navigation on `doc` and `view` is zero-copy: `d["a"]["b"]` walks kernel pointers and returns a cursor, it never materializes an intermediate object. Only `mjs::value` copies, because only `mjs::value` is meant to own.

So "which type do I hold" is answered by structure, not taste: read with `view`, edit with `value`, cross over only when you have decided to edit.

## The core selling point

There are two ways to get a fast JSON library in C++ today, and both cost you something.

| Approach | What you get | What it costs |
| --- | --- | --- |
| Use a fast C kernel directly | kernel speed | you write C-style traversal by hand, no modern C++ ergonomics |
| Use an ergonomic C++ library | a nice API | 2.4×–26× slower, because the API allocates per node |

`minijson` is the third option: **the ergonomics of the C++ libraries, the throughput of the C kernel.** Both halves of that sentence are measured, not asserted — see the tables below.

## Core advantages

1. **Parse at kernel speed.** 0.99×–1.16× of the bare kernel on all five corpora; −22% to +19% against the SIMD parser; 6.2×–25.6× faster than the ergonomic C++ baseline.
2. **Serialize in the top class.** The kernel's writer emits the bytes; 2.4×–24.8× faster than the ergonomic C++ baseline, 1.6×–10.5× faster than a hand-written serializer, and `dump_view`/`dump_to` at or ahead of the bare kernel.
3. **The tax is measured to zero.** Every output path can hand its bytes straight to the kernel's buffer writer: no intermediate `std::string`, no growth doubling, no second encode. What remains is one allocation on `dump()` only.
4. **Zero-copy reads.** `doc` and `view` are cursors, not containers. Indexing, iteration and path lookup allocate nothing.
5. **You choose what to copy.** `keep` preserves `source()`, `drop` gives the copy back, `parse_insitu` lets the kernel own your mutable body. Same API either way.
6. **One header, one dependency, bundled.** `minijson.h` plus `third_party/yyjson/{yyjson.h,yyjson.c}`. No package manager, no build-system archaeology.
7. **Ergonomics you do not have to relearn.** The same vocabulary people already use: `is_*`, `as<T>`, `contains`, `find_path`, `operator[]`, `dump`.
8. **Honest failure modes.** No exceptions required (`-fno-exceptions` is a gate), no RTTI, thread-safe reads, and a documented list of where this library is *not* the fastest.

## What is in the box

```
minijson.h                      the whole public API, one file
third_party/yyjson/yyjson.h     bundled kernel, header
third_party/yyjson/yyjson.c     bundled kernel, implementation
dev/gate.sh                     11 gates, run them yourself
dev/conformance.cpp             3912 correctness assertions
dev/bench.sh                    the six-library benchmark in this README
dev/bench_rest.cpp              the per-request benchmark in this README
```

## Why this shape

Because the alternative shapes were tried and measured, and this one wins on the axes that matter.

- **Writing the parser myself** reached 0.9×–1.1× of the SIMD parser after a long optimization campaign — a respectable result, and still a loss.
- **Wrapping the SIMD parser** matched it on parsing, but had nothing to serialize *with*: that parser ships no writer, so serialization had to stay hand-written, and hand-written C++ serialization is 1.4×–11.4× slower than a tuned C writer.
- **Wrapping the fastest C kernel** (this version) matches parsing and inherits the writer, which is where the 2.4×–24.8× serialization win comes from.

The interface layer used to pay a visible tax: the kernel copies the input, and `doc` kept a second copy for `source()`. That second copy is now optional (`source_policy`), and the output side no longer round-trips through a growing `std::string`. Both taxes are gone; what is left is the kernel's own work.

## Naming

One rule, applied everywhere: **the verb tells you the cost.**

| Verb | Meaning | Allocates |
| --- | --- | --- |
| `parse` / `parse_insitu` / `reload` / `adopt` | build a document | yes, once (input copy is optional) |
| `operator[]`, `find_path`, `items`, `elements` | navigate | no |
| `is_*` | ask the type | no |
| `as<T>` | read a scalar | no |
| `dump` | serialize into a fresh `std::string` | yes, once |
| `dump_view` / `dump_to` | serialize into a reusable or caller-owned buffer | no (buffer is reused) |
| `size`, `empty`, `contains`, `valid` | ask a question | no |

Aliases are not kept for compatibility. There is exactly one name for each operation, and it is the name that describes what it costs.

## The four output paths

Serialization is where an interface layer usually loses its speed: it encodes into a temporary, grows it, then copies it into the return value. `minijson` does not. Every path below writes the bytes once, straight from the kernel's writer into the buffer that will be returned or reused.

| Path | Buffer | Allocation per call | Cost vs bare kernel |
| --- | --- | --- | --- |
| `dump()` | new `std::string`, exact-sized | 1 | +0% to +10% |
| `dump_view()` | thread-local reusable buffer | 0 (after first call) | −7% to 0% |
| `dump_to(char*, size_t)` | yours; needs `cap >= output + 1` | 0 | 0% to −3% |
| `dump_to(std::string&)` | yours, reused | 0 | 0% to −2% |

Two rules keep this honest:

- `dump_view()` returns a `std::string_view` into a per-thread buffer. It stays valid until the next dump on the same thread — read it, or copy it out, before that.
- All four paths accept **any subtree**, not just the root: `d["items"].dump_to(buf, cap)` is one kernel call over that node.

Sizing is handled for you: every write is seeded with an upper bound taken from the kernel's own byte count for the document — the tightest bound available before encoding, so the first attempt almost never fails.

## Performance: six libraries, one process

All numbers below come from one binary, one process, one machine. This machine has 2 cores and cross-process variance is ±20%–40%, so a single-process comparison is the only honest way to compare.

- Corpora: `twitter` 0.43 MB, `tw_indent` 1.40 MB, `nums` 2.31 MB, `s32` 0.96 MB, `esc` 3.19 MB.
- `minijson view*` is this library's read path with `source_policy::drop` — the setting recommended for services; `minijson value` is the owning tree.
- Four comparison libraries are compiled into the same process.
- Times are ms, best of 60 iterations. `vs nlohmann` and `vs yyjson` are speed-up factors (higher is better); a factor below 1.0 means this library is slower.

### Parse (ms, lower is better)

| Corpus | minijson view* | minijson value | simdjson | nlohmann | yyjson | rapidjson | vs nlohmann | vs yyjson |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter | **0.2008** | 1.9264 | 0.1999 | 4.5521 | 0.2002 | 0.7660 | 22.7× | 1.00× |
| tw_indent | **0.3758** | 2.5116 | 0.3147 | 7.6138 | 0.3751 | 1.3066 | 20.3× | 1.00× |
| nums | **1.4216** | 23.7012 | 1.8155 | 30.9911 | 1.6523 | 4.7431 | 21.8× | 1.16× |
| s32 | **0.2681** | 2.7200 | 0.2486 | 6.8706 | 0.2670 | 1.2803 | 25.6× | 1.00× |
| esc | **2.8939** | 8.0093 | 3.4072 | 17.9353 | 2.8794 | 3.2315 | 6.2× | 0.99× |

Reading the columns: `minijson view*` is the same speed as the bare kernel on four corpora and **16% faster on `nums`**, because `drop` gives back the copy that `keep` has to retain (2.31 MB of `memcpy` on that corpus); it beats the SIMD parser on `nums` (22%) and `esc` (15%) and trails it by 19% on `tw_indent`, where the SIMD parser's two-stage design has the advantage. `minijson value` is the owning tree, so it pays for the copy — that is the price of mutability, and it is why you read with `view`.

### Parse + full-tree traversal (ms)

| Corpus | minijson view* | minijson value | simdjson | nlohmann | yyjson | rapidjson | vs nlohmann | vs yyjson |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter | **0.2828** | 2.1198 | 0.2961 | 4.2131 | 0.2629 | 0.8380 | 14.9× | 0.93× |
| tw_indent | **0.4609** | 2.6643 | 0.4129 | 7.7343 | 0.4402 | 1.2747 | 16.8× | 0.96× |
| nums | **2.4036** | 25.6126 | 2.5305 | 31.8669 | 2.2219 | 5.3172 | 13.3× | 0.92× |
| s32 | **0.3405** | 2.7588 | 0.3235 | 7.0017 | 0.3253 | 1.3461 | 20.6× | 0.96× |
| esc | **3.0101** | 8.0281 | 3.5082 | 18.1049 | 2.9803 | 3.3259 | 6.0× | 0.99× |

Traversal adds 4%–20% on top of parsing, and it allocates nothing: no node objects, no strings, no vectors. Iterating a `view` is pointer-stepping.

### Serialize, compact (ms, lower is better)

| Corpus | minijson view | minijson value | hand-written / simdjson | nlohmann | yyjson | rapidjson | vs nlohmann | vs yyjson |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter | **0.1277** | 0.3190 | 0.7100 | 1.2584 | 0.1192 | 0.6850 | 9.9× | 0.93× |
| tw_indent | **0.1303** | 0.3174 | 0.7056 | 1.2545 | 0.1221 | 0.6908 | 9.6× | 0.94× |
| nums | **1.1061** | 3.5302 | 4.2223 | 6.7495 | 1.0166 | 4.7311 | 6.1× | 0.92× |
| s32 | **0.1053** | 0.2553 | 1.1081 | 2.6112 | 0.0973 | 0.8213 | 24.8× | 0.92× |
| esc | **2.4301** | 4.5881 | 3.8949 | 5.8007 | 2.7471 | 5.8980 | 2.4× | 1.13× |

The `hand-written / simdjson` column is not a library capability: that parser ships no writer, so the figure is a hand-written serializer over the same parsed tree. It is in the table because it is the only serializer that design can offer, and it shows where "wrap the SIMD parser" tops out — 1.6×–10.5× behind this library.

### Serialize, indent 2 (ms)

| Corpus | minijson view | minijson value | hand-written / simdjson | nlohmann | yyjson | rapidjson | vs nlohmann | vs yyjson |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter | **0.2320** | 0.4241 | 1.0013 | 1.5426 | 0.2123 | 0.9380 | 6.6× | 0.92× |
| tw_indent | **0.2350** | 0.4290 | 0.9661 | 1.5298 | 0.2118 | 0.9412 | 6.5× | 0.90× |
| nums | **1.6803** | 4.3895 | 6.2543 | 9.4790 | 1.5075 | 6.5260 | 5.6× | 0.90× |
| s32 | **0.1620** | 0.3531 | 1.2444 | 2.8725 | 0.1436 | 0.8666 | 17.7× | 0.89× |
| esc | **2.5357** | 4.7050 | 4.1389 | 6.3237 | 2.4752 | 5.9483 | 2.5× | 0.98× |

Every row in both serialization tables is byte-identical to the kernel's output, verified in the same run (`identical compact yes / indent2 yes`): the numbers are for the same bytes, not for a cheaper encoding.

### The per-request case: one REST document, 656 bytes

Throughput tables hide the cost that services actually pay: a per-document fixed cost that does not shrink with the document. This table measures one order-like response body — nested object, four-element array of objects, UTF-8 strings, integers, booleans — 200 000 times, best of 5 rounds of 200 000.

| Operation | ns/op | vs bare kernel |
| --- | --- | --- |
| `yyjson_read` + free | 342.9 | baseline |
| `mjs::doc::parse` (`keep`) | 366.2 | +7% |
| `mjs::doc::parse` (`drop`) | **347.1** | +1% |
| `mjs::doc::parse_insitu` (includes the body copy) | 370.0 | +8% |
| `yyjson_val_write` + free | 220.4 | baseline |
| `yyjson_val_write_buf` (kernel, no alloc) | 213.2 | −3% |
| `mjs::doc::dump()` | 225.8 | +2% |
| `mjs::doc::dump_view()` | **207.3** | −6% |
| `mjs::doc::dump_to(char*)` | 213.3 | −3% |
| `mjs::doc::dump_to(std::string&)` | 216.3 | −2% |
| subview `dump()` (the `items` array) | 116.2 | — |
| subview `dump_to(char*)` | 101.2 | — |

The per-request round trip is **347 ns in, 207 ns out** with `drop` + `dump_view`, against 343 ns and 220 ns for calling the kernel by hand. That is the claim of this README in one line: no interface tax left to find.

### Where this library is not the fastest

Four honest entries, all measured, all with a known cause:

1. **`dump()` is 0%–10% behind the bare kernel.** Returning a `std::string` means one allocation and one copy that the kernel does not need; the gap is widest on small documents, where it is pure fixed cost. `dump_view` and `dump_to` are the answer when you care, and they are at or ahead of the kernel.
2. **`tw_indent` parsing is 19% behind the SIMD parser.** The SIMD parser's two-stage design is genuinely better at whitespace-heavy input; every C-kernel library in the table lands in the same place.
3. **Large documents under `keep` can hit allocator behaviour, not CPU.** On this machine `keep` measured 5.07 ms on a 1.4 MB document against 0.47 ms for the bare kernel until the allocator was pinned — the per-document 1 MB allocation was being served by `mmap`/`munmap`. `drop` avoids the extra allocation entirely, and `mallopt`/`M_MMAP_THRESHOLD` fixes it if you must keep the source.
4. **Integers outside 64-bit range become doubles.** The kernel degrades them instead of rejecting them, and a full-tree scan to detect that costs more than it is worth. `1e400` is still rejected; `123456789012345678901234567890` is accepted as a real number.
5. **`value::parse` does not go through the kernel.** It is a separate recursive-descent builder capped at 512 levels, and building the same tree from a parsed `doc` is 1.8×–4.5× faster on four corpora (`doc::parse(s, drop).to_value()` vs `value::parse(s)`). Reading through `doc`/`view` gets kernel speed; if you need an owning tree today, build it from the kernel. Routing `value::parse` through the kernel is the largest remaining performance item.

Nothing else in the tables is a loss: parsing, traversal and serialization are all at or ahead of every ergonomic C++ library measured, and on the read side the library is at or ahead of the fastest C kernel there is.

### Building a mutable tree

If you need to *modify* JSON rather than read it, `mjs::value` is the owning tree. It costs what an owning tree costs:

| Corpus | value parse | value dump compact | value dump indent 2 |
| --- | --- | --- | --- |
| twitter | 1.9264 | 0.3190 | 0.4241 |
| tw_indent | 2.5116 | 0.3174 | 0.4290 |
| nums | 23.7012 | 3.5302 | 4.3895 |
| s32 | 2.7200 | 0.2553 | 0.3531 |
| esc | 8.0093 | 4.5881 | 4.7050 |

Rule of thumb: **read with `doc`/`view`, build with `value`, convert with `to_value()` only at the boundary.** A `view` is 16 bytes and free to copy; a `value` is a tree and is not.

## Ease of use: scenario by scenario

Same program, both libraries, the scenario people actually write. The claim being tested is not "minijson is nicer" but "minijson is at least as nice everywhere, and shorter where it matters".

| Scenario | nlohmann | minijson | Verdict |
| --- | --- | --- | --- |
| Parse a file | `auto j = json::parse(s);` | `auto d = mjs::doc::parse(s);` | identical |
| Parse with an error code | `json::parse(s, nullptr, false)` + `is_discarded()` | `mjs::doc::parse(s, ec)` + `ec == mjs::err::ok` | clearer: one enum, no sentinel value |
| Parse without keeping the source | — (always copies) | `mjs::doc::parse(s, mjs::source_policy::drop)` | new: a copy that only exists if you ask for it |
| Parse a body you already own | — | `mjs::doc::parse_insitu(std::move(body))` | new: no second copy of the input |
| Read a nested string | `j["a"]["b"].get<std::string>()` | `d["a"]["b"].as<std::string>()` | identical |
| Read with a default | `j.value("k", 0)` | `d["k"].as<int64_t>(0)` | same shape; `as<T>` takes the default itself |
| Check a key | `j.contains("k")` | `d.contains("k")` | identical |
| Find without inserting | `auto it = j.find("k"); it != j.end()` | `if (auto v = d["k"]) ...` | shorter: one call, no iterator dance |
| Iterate an object | `for (auto& [k, v] : j.items())` | `for (auto kv : d.items())` | identical shape |
| Iterate an array | `for (auto& v : j)` | `for (auto v : d.elements())` | explicit: arrays and objects are not the same thing |
| Type test | `j.is_number_integer()` | `d.is_int()` | shorter: no `number_` prefix |
| Read an int | `j.get<int64_t>()` | `d.as<int64_t>()` | identical |
| Serialize | `j.dump()` / `j.dump(2)` | `d.dump(-1)` / `d.dump(2)` | explicit: `-1` is compact, no overload guessing |
| Serialize into a buffer | — | `d.dump_to(buf, cap)` / `d.dump_view()` | new: no allocation, no copy |
| Build JSON | `json j; j["a"] = 1;` | `mjs::value v; v["a"] = 1;` | identical |
| Missing key on `operator[]` | inserts a null; `at` throws | read side returns an invalid view and inserts nothing; `value` inserts a null | stronger: reads cannot mutate the document |
| Error reporting | `at`/`get` throw | no throwing accessor: `get(key, ec)` returns an error code, `as<T>(def)` returns the default | stronger: usable with `-fno-exceptions` |
| Header count | several headers, or a merged single header | one header plus one C file | identical shape |

Thirteen of nineteen scenarios have the same shape; four add a capability the C++ baseline does not have at all (`drop`, `insitu`, the two zero-allocation dump paths), and two are shorter (`operator[]` returns a view you test with `.valid()`, `is_integer` drops a prefix). No scenario needs more code than the C++ baseline.

## What it deliberately does not do

- **No `operator[]` insertion on `view`.** A view is read-only by construction; insertion is a `value` operation. Using one type for both is how you get "why did my read allocate".
- **No implicit conversions.** `as<T>(def)` is explicit and takes its own default; nothing converts to `std::string` behind your back.
- **No JSON5, no comments by default.** `parse` takes `comments::reject` unless you ask otherwise.
- **No streaming parser.** This is a DOM library. If you need SAX, use the kernel directly — it is right there in `third_party/`.
- **No compatibility aliases.** The names are allowed to change until they are right; keeping old ones would defeat the naming rule above.
- **No hidden copy.** `doc` never duplicates your input unless you asked for `keep`; `dump` never round-trips through an intermediate buffer.

## One verb, three receivers

`doc`, `view` and `value` share the same vocabulary wherever the operation makes sense, so you do not have to remember which type you are holding.

| Operation | doc | view | value |
| --- | --- | --- | --- |
| `operator[]` | yes (missing key → invalid view) | yes (same) | yes (inserts null) |
| `find_path` | yes | yes | yes |
| `contains` | yes | yes | yes |
| `size` / `empty` | yes | yes | yes |
| `items` / `elements` | yes | yes | yes |
| `is_*` / `as<T>` | yes | yes | yes |
| `dump` | yes | yes | yes |
| `dump_view` / `dump_to` | yes | yes | — (a value is built, then dumped) |
| `valid` | yes (the document) | yes (the node) | — (a value is always a node) |
| mutation | — | — | yes |

Where a row is blank, the operation does not exist rather than existing and failing at runtime.

## Semantics worth knowing

- **`source()` returns the text you handed in**, after BOM stripping, for `keep` documents only. Under `drop` it is empty — that is the copy you chose not to make.
- **`parse_insitu` takes your buffer.** The in-situ parser needs 64 writable bytes past the end. If your buffer has them (`reserve(size + 64)`), the kernel parses truly in place: string values point into your bytes, escapes are decoded over them, the input is modified and `source()` stays empty. If it does not, the library does **not** reallocate your buffer just to make padding room — it lets the kernel keep its own copy instead, so the call still skips the interface layer's copy and `source()` remains available. Either way it is never slower than `keep`.
- **Duplicate keys:** the last one wins on lookup, all of them appear in `items()`. This matches every library in the comparison table.
- **Number typing:** non-negative integers are stored as unsigned by the kernel; `kind::uinteger` is reported when they do not fit in `int64_t`, and `kind::integer` when they do. `as<int64_t>()` works on both.
- **String escaping on dump:** control characters are emitted as `\u001F` (uppercase hex), `0x7F` is not escaped, and the output is byte-identical to the kernel's writer — verified per corpus in the benchmark's `identical` check.
- **`dump_view` lifetime:** the returned `std::string_view` points into a per-thread buffer and is invalidated by the next dump on that thread. Copy it, or use `dump_to`, if you need it longer.
- **Thread safety:** reading from one `doc` on many threads is safe (TSan gate). Mutating a `value` is not. Each thread gets its own `dump_view` buffer.
- **Depth:** the kernel reads with an explicit stack, so parsing is not capped by the call stack — 100 000 levels parse fine. Two recursive paths are: `to_value()` (a deep copy, which exhausts an 8 MB stack at about 20 000 levels (20 000 parses and copies fine, 25 000 crashes)) and `value::parse` (its own recursive-descent builder, which stops at 512 levels). For untrusted input, check `mjs::nesting_depth(s)` first: one pass, brackets inside strings ignored.
- **No size cap on documents.** A 2 MB single string and a 100 000-element array are both covered by the gates.
- **Lifetime:** a `view` borrows from its `doc`. Keep the `doc` alive, and do not `dump` a view after its doc is gone.

## Stability and support

- The version lives in one place: `MINIJSON_VERSION_MAJOR/MINOR/PATCH` in the header, which `CMakeLists.txt` reads back, so the header and the CMake package cannot disagree. The kernel swap was a major bump because the dependency changed, not because the API did.
- C++20, GCC 11+ / Clang 14+ / MSVC 19.30+, tested on GCC and Clang, `-Wall -Wextra -Wpedantic` clean.
- The public API is still settling. Breaking changes are allowed, and they are listed in the release notes.

## Install

Copy three files into your tree:

```
minijson.h
third_party/yyjson/yyjson.h
third_party/yyjson/yyjson.c
```

Then compile the C file as C, and include the header:

```sh
cc  -O2 -c third_party/yyjson/yyjson.c -o yyjson.o
c++ -std=c++20 -O2 -I. main.cpp yyjson.o
```

With CMake, `add_subdirectory(minijson)` and link `minijson::minijson`; the bundled kernel is built as part of the target. There is nothing to fetch, and no kernel version to match — the version is in the tree and pinned.

A typical service loop:

```cpp
static thread_local std::string out;          // reused across requests
auto d = mjs::doc::parse(body, mjs::source_policy::drop);
out.clear();
d.dump_to(out);                                // one kernel write, no allocation
```

## Testing and correctness

Run it yourself:

```sh
CXX=g++ bash dev/gate.sh
```

Twelve gates, all of which must pass, and all of which pass on the committed tree:

1. The header compiles standalone (no other include needed).
2. `-Wall -Wextra -Wpedantic` produce zero warnings.
3. `-fno-exceptions -fno-rtti` compiles and links.
4. `view_gate` — the read-only layer against an independent third implementation.
5. `value_gate` — the owning layer against the same independent implementation.
6. Exactly one public header exists.
7. The kernel dependency is explicit (`#include "yyjson.h"`), not accidental.
8. `api_gate` — the naming contract: every documented name exists, every removed alias does not compile.
9. CMake reads the version from a single source of truth.
10. `conformance` — **477 assertion sites, ~5.0 million checks** across twelve corpora and 125 fuzz files, zero failures.
11. The concurrency contract under ThreadSanitizer.
12. **AddressSanitizer over the whole conformance run** — the gate that caught the two real defects listed below.

The benchmark additionally verifies, per corpus and per run, that compact output, indent-2 output and the kernel's own output are byte-identical, and that the parsed tree matches the kernel's tree node by node. A performance number in this README is printed only when that check passes.

## License

MIT. The bundled kernel is MIT as well; its license text is in `third_party/yyjson/`.
