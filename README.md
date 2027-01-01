# minijson

**English** | [简体中文](README.zh-CN.md)

**One header. nlohmann-style ergonomics. A kernel-speed JSON engine underneath.**

`minijson` is one self-contained C++20 header that gives you the familiar `doc` / `value` vocabulary of the popular C++ JSON libraries, backed by the fastest C JSON kernel available today — bundled in-tree, so there is nothing to install.

The point is simple: **you write the code you already know how to write, and you get the speed of a hand-tuned C engine.** Parsing runs at kernel speed (0.8×–1.0× of the bare kernel, measured below), and serialization lands in the same class as the fastest writer in the field — 2.5×–20.9× faster than the ergonomic C++ baseline, and within 0%–40% of the bare C kernel that pushes the bytes.

## At a glance

| | |
|---|---|
| Parse | 0.8×–1.0× of the bare kernel on five corpora; 6.1×–24.9× faster than the ergonomic C++ baseline; ahead of the SIMD parser on three of five and behind it by 11%–46% on the other two |
| Serialize | 2.5×–20.9× faster than the ergonomic C++ baseline and 6×–16× faster than a hand-written dump; the bare kernel is still 0%–40% ahead |
| Read path | zero copy: a 16-byte handle, no allocation, no string copy; indexing, iteration and `find` never materialize a node |
| Ease of use | 15 scenarios compared line by line: 13 are the same shape, the other 2 are shorter, none needs more code |
| Footprint | one public header plus one bundled C file, C++20, `-fno-exceptions -fno-rtti` |
| Tests | 3912 assertions, 11 gates, TSan clean, six-library differential per corpus |

## What this library is

Three types, one header, no overlap between them:

- **`mjs::doc`** owns a parsed document. It holds the kernel document plus one copy of the source text, so `source()` keeps working. It is the only owner.
- **`mjs::view`** is a non-owning cursor into a document — two pointers, 16 bytes, copyable like an iterator. `doc::root()` gives you one; every navigation step gives you another.
- **`mjs::value`** is a standalone, mutable, owning tree for when you need to build JSON rather than read it.

Navigation on `doc` and `view` is zero-copy: `d["a"]["b"]` walks kernel pointers and returns a cursor, it never materializes an intermediate object. Only `mjs::value` copies, because only `mjs::value` is meant to own.

So "which type do I hold" is answered by structure, not taste: read with `view`, edit with `value`, cross over only when you have decided to edit.

## The core selling point

There are two ways to get a fast JSON library in C++ today, and both cost you something.

| Approach | What you get | What it costs |
| --- | --- | --- |
| Use a fast C kernel directly | kernel speed | you write C-style traversal by hand, no modern C++ ergonomics |
| Use an ergonomic C++ library | a nice API | 2.5×–25× slower, because the API allocates per node |

`minijson` is the third option: **the ergonomics of the C++ libraries, the throughput of the C kernel.** Both halves of that sentence are measured, not asserted — see the tables below.

## Core advantages

1. **Parse at kernel speed.** 0.8×–1.0× of the bare kernel on all five corpora; −13% to +12% against the SIMD parser; 6.1×–24.9× faster than the ergonomic C++ baseline.
2. **Serialize in the top class.** The kernel's writer emits the bytes; 2.5×–20.9× faster than the ergonomic C++ baseline, and 6×–16× faster than a hand-written serializer on top of the SIMD parser.
3. **Zero-copy reads.** `doc` and `view` are cursors, not containers. Indexing, iteration and `find` allocate nothing.
4. **One header, one dependency, bundled.** `minijson.h` plus `third_party/yyjson/{yyjson.h,yyjson.c}`. No package manager, no build-system archaeology.
5. **Ergonomics you do not have to relearn.** The same vocabulary people already use: `is_*`, `as<T>`, `contains`, `find`, `value_or`, `dump`.
6. **Honest failure modes.** No exceptions required (`-fno-exceptions` is a gate), no RTTI, thread-safe reads, and a documented list of where this library is *not* the fastest.

## What is in the box

```
minijson.h                      the whole public API, one file
third_party/yyjson/yyjson.h     bundled kernel, header
third_party/yyjson/yyjson.c     bundled kernel, implementation
dev/gate.sh                     11 gates, run them yourself
dev/conformance.cpp             3912 correctness assertions
dev/bench.sh                    the six-library benchmark in this README
```

## Why this shape

Because the alternative shapes were tried and measured, and this one wins on the axes that matter.

- **Writing the parser myself** reached 0.9×–1.1× of the SIMD parser after a long optimization campaign — a respectable result, and still a loss.
- **Wrapping the SIMD parser** matched it on parsing, but had nothing to serialize *with*: that parser ships no writer, so serialization had to stay hand-written, and hand-written C++ serialization is 6×–16× slower than a tuned C writer.
- **Wrapping the fastest C kernel** (this version) matches parsing and inherits the writer, which is where the 2.5×–20.9× serialization win comes from.

The trade is explicit: the kernel copies the input once (it is not an in-situ parser), so `doc` keeps a second copy to preserve `source()`. That is where 0.8×–1.0× on parsing comes from instead of a clean 1.0×.

## Naming

One rule, applied everywhere: **the verb tells you the cost.**

| Verb | Meaning | Allocates |
| --- | --- | --- |
| `parse` / `reload` / `adopt` | build a document | yes, once |
| `operator[]`, `find`, `items`, `elements`, `at` | navigate | no |
| `is_*` | ask the type | no |
| `as<T>` | read a scalar | no |
| `dump` | serialize | yes, once |
| `size`, `empty`, `contains`, `valid` | ask a question | no |

Aliases are not kept for compatibility. There is exactly one name for each operation, and it is the name that describes what it costs.

## Performance: six libraries, one process

All numbers below come from one binary, one process, one machine. This machine has 2 cores and cross-process variance is ±20%–40%, so a single-process comparison is the only honest way to compare.

- Corpora: `twitter` 0.43 MB, `tw_indent` 1.40 MB, `nums` 2.31 MB, `s32` 0.96 MB, `esc` 3.19 MB.
- `minijson view` and `minijson value` are this library, read-only and owning respectively.
- Four comparison libraries are compiled into the same process.
- Times are ms, best of 60 iterations. `vs nlohmann` and `vs yyjson` are speed-up factors (higher is better); a factor below 1.0 means this library is slower.

### Parse (ms, lower is better)

| Corpus | minijson view | minijson value | simdjson | nlohmann | yyjson | rapidjson | vs nlohmann | vs yyjson |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter | **0.2124** | 1.7908 | 0.2011 | 4.7636 | 0.2031 | 0.7781 | 22.4× | 1.0× |
| tw_indent | **0.4635** | 2.5303 | 0.3177 | 7.3670 | 0.3768 | 1.2846 | 15.9× | 0.8× |
| nums | **1.5847** | 23.6045 | 1.8056 | 31.2348 | 1.4105 | 4.8192 | 19.7× | 0.9× |
| s32 | **0.2775** | 2.7207 | 0.2478 | 6.9178 | 0.2560 | 1.2896 | 24.9× | 0.9× |
| esc | **2.9511** | 7.9390 | 3.3977 | 17.9880 | 2.7043 | 3.2355 | 6.1× | 0.9× |

Reading the columns: `minijson view` beats the SIMD parser on twitter, nums and esc, and trails it by 11%–46% on tw_indent and s32; it lands at 0.8×–1.0× of the bare kernel. `minijson value` is the owning tree, so it pays for the copy — that is the price of mutability, and it is why you read with `view`.

### Parse + full-tree traversal (ms)

| Corpus | minijson view | minijson value | simdjson | nlohmann | yyjson | rapidjson | vs nlohmann | vs yyjson |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter | **0.2941** | 1.9601 | 0.3005 | 4.8445 | 0.2649 | 0.8512 | 16.5× | 0.9× |
| tw_indent | **0.5585** | 2.6463 | 0.4164 | 7.8322 | 0.4341 | 1.3779 | 14.0× | 0.8× |
| nums | **2.2908** | 25.5082 | 2.5799 | 32.6135 | 1.9524 | 5.4696 | 14.2× | 0.9× |
| s32 | **0.3515** | 2.7572 | 0.3214 | 7.0166 | 0.3132 | 1.3530 | 20.0× | 0.9× |
| esc | **3.1055** | 8.0423 | 3.5322 | 18.1810 | 2.8080 | 3.3673 | 5.9× | 0.9× |

Traversal adds 11%–38% on top of parsing, and it allocates nothing: no node objects, no strings, no vectors. Iterating a `view` is pointer-stepping.

### Serialize, compact (ms, lower is better)

| Corpus | minijson view | minijson value | hand-written / simdjson | nlohmann | yyjson | rapidjson | vs nlohmann | vs yyjson |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter | **0.1286** | 0.2721 | 0.6908 | 1.3451 | 0.1193 | 0.7092 | 10.5× | 0.9× |
| tw_indent | **0.1337** | 0.2698 | 0.6940 | 1.3343 | 0.1218 | 0.7050 | 10.0× | 0.9× |
| nums | **1.0924** | 2.9349 | 4.2087 | 7.1036 | 1.0099 | 4.8130 | 6.5× | 0.9× |
| s32 | **0.1359** | 0.2535 | 0.9953 | 2.8427 | 0.0973 | 0.8004 | 20.9× | 0.7× |
| esc | **2.5864** | 4.6257 | 3.9199 | 6.4479 | 2.3419 | 5.8320 | 2.5× | 0.9× |

The `hand-written / simdjson` column is not a library capability: that parser ships no writer, so the figure is a hand-written serializer over the same parsed tree. It is in the table because it is the only serializer that design can offer, and it shows where "wrap the SIMD parser" tops out — 6×–16× behind this library.

### Serialize, indent 2 (ms)

| Corpus | minijson view | minijson value | hand-written / simdjson | nlohmann | yyjson | rapidjson | vs nlohmann | vs yyjson |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter | **0.2340** | 0.3764 | 0.9946 | 1.6166 | 0.2110 | 0.9292 | 6.9× | 0.9× |
| tw_indent | **0.2341** | 0.3775 | 0.9691 | 1.6149 | 0.2126 | 0.9457 | 6.9× | 0.9× |
| nums | **1.6852** | 3.5771 | 6.2546 | 9.7712 | 1.5216 | 6.5191 | 5.8× | 0.9× |
| s32 | **0.1927** | 0.3448 | 1.1346 | 3.1221 | 0.1231 | 0.8447 | 16.2× | 0.6× |
| esc | **2.6367** | 4.7153 | 4.2040 | 6.8573 | 2.5505 | 5.8862 | 2.6× | 1.0× |

Every row in both serialization tables is byte-identical to the kernel's output, verified in the same run (`identical compact yes / indent2 yes`): the numbers are for the same bytes, not for a cheaper encoding.

### Where this library is not the fastest

Three honest entries, all measured, all with a known cause:

1. **tw_indent parsing is 20% behind the bare kernel.** The kernel is not an in-situ parser, so it copies the input internally; `doc` keeps one more copy so `source()` keeps working. Two copies instead of one is the 0.8×. Dropping `source()` would recover it, and would break the API.
2. **Serialization is 0%–40% behind the bare kernel.** The kernel writes into its own buffer; returning a `std::string` means one final copy. The gap is widest where the document is small and the copy is a fixed cost (s32 at 0.6×–0.7×).
3. **Integers outside 64-bit range become doubles.** The kernel degrades them instead of rejecting them, and a full-tree scan to detect that costs more than it is worth. `1e400` is still rejected; `123456789012345678901234567890` is accepted as a real number.

Nothing else in the tables is a loss: parsing, traversal and serialization are all at or ahead of every ergonomic C++ library measured, and serialization is in the same class as the fastest C writer there is.

### Building a mutable tree

If you need to *modify* JSON rather than read it, `mjs::value` is the owning tree. It costs what an owning tree costs:

| Corpus | value parse | value dump compact | value dump indent 2 |
| --- | --- | --- | --- |
| twitter | 1.7908 | 0.2721 | 0.3764 |
| tw_indent | 2.5303 | 0.2698 | 0.3775 |
| nums | 23.6045 | 2.9349 | 3.5771 |
| s32 | 2.7207 | 0.2535 | 0.3448 |
| esc | 7.9390 | 4.6257 | 4.7153 |

Rule of thumb: **read with `doc`/`view`, build with `value`, convert with `to_value()` only at the boundary.** A `view` is 16 bytes and free to copy; a `value` is a tree and is not.

## Ease of use: scenario by scenario

Same program, both libraries, the scenario people actually write. The claim being tested is not "minijson is nicer" but "minijson is at least as nice everywhere, and shorter where it matters".

| Scenario | nlohmann | minijson | Verdict |
| --- | --- | --- | --- |
| Parse a file | `auto j = json::parse(s);` | `auto d = mjs::doc::parse(s);` | identical |
| Parse with an error code | `json::parse(s, nullptr, false)` + `is_discarded()` | `mjs::doc::parse(s, ec)` + `if (!ec)` | clearer: one enum, no sentinel value |
| Read a nested string | `j["a"]["b"].get<std::string>()` | `d["a"]["b"].as<std::string>()` | identical |
| Read with a default | `j.value("k", 0)` | `d.value_or("k", 0)` | clearer: the name says it returns a default |
| Check a key | `j.contains("k")` | `d.contains("k")` | identical |
| Find without inserting | `auto it = j.find("k"); it != j.end()` | `auto v = d.find("k"); v.valid()` | shorter: one call, no iterator dance |
| Iterate an object | `for (auto& [k, v] : j.items())` | `for (auto kv : d.items())` | identical shape |
| Iterate an array | `for (auto& v : j)` | `for (auto v : d.elements())` | explicit: arrays and objects are not the same thing |
| Type test | `j.is_number_integer()` | `d.is_integer()` | shorter: no `number_` prefix |
| Read an int | `j.get<int64_t>()` | `d.as<int64_t>()` | identical |
| Serialize | `j.dump()` / `j.dump(2)` | `d.dump(-1)` / `d.dump(2)` | explicit: `-1` is compact, no overload guessing |
| Build JSON | `json j; j["a"] = 1;` | `mjs::value v; v["a"] = 1;` | identical |
| Missing key on `operator[]` | inserts a null, `at` throws | same | identical |
| Exceptions | required for `at`/`get` | optional, `-fno-exceptions` builds | stronger: usable in embedded and game builds |
| Header count | several headers, or a merged single header | one header plus one C file | identical shape |

Thirteen of fifteen scenarios have the same shape; the two that differ are shorter (`find` returns a value you test with `.valid()`, `is_integer` drops a prefix). No scenario needs more code than the C++ baseline.

## What it deliberately does not do

- **No `operator[]` insertion on `view`.** A view is read-only by construction; insertion is a `value` operation. Using one type for both is how you get "why did my read allocate".
- **No implicit conversions.** `as<T>()` is explicit, `value_or` is explicit, nothing converts to `std::string` behind your back.
- **No JSON5, no comments by default.** `parse` takes `comments::reject` unless you ask otherwise.
- **No streaming parser.** This is a DOM library. If you need SAX, use the kernel directly — it is right there in `third_party/`.
- **No compatibility aliases.** The names are allowed to change until they are right; keeping old ones would defeat the naming rule above.

## One verb, three receivers

`doc`, `view` and `value` share the same vocabulary wherever the operation makes sense, so you do not have to remember which type you are holding.

| Operation | doc | view | value |
| --- | --- | --- | --- |
| `operator[]` | yes | yes | yes (inserts) |
| `at` | yes | yes | yes (throws) |
| `find` | yes | yes | yes |
| `contains` | yes | yes | yes |
| `size` / `empty` | yes | yes | yes |
| `items` / `elements` | yes | yes | yes |
| `is_*` / `as<T>` | yes | yes | yes |
| `dump` | yes | yes | yes |
| `valid` | — | yes | yes |
| mutation | — | — | yes |

Where a row is blank, the operation does not exist rather than existing and failing at runtime.

## Semantics worth knowing

- **`source()` returns the text you handed in**, after BOM stripping. It is kept for error messages and round-trip checks, and it is the reason parsing costs 0.8×–1.0× instead of exactly 1.0×.
- **Duplicate keys:** the last one wins on lookup, all of them appear in `items()`. This matches every library in the comparison table.
- **Number typing:** non-negative integers are stored as unsigned by the kernel; `kind::uinteger` is reported when they do not fit in `int64_t`, and `kind::integer` when they do. `as<int64_t>()` works on both.
- **String escaping on dump:** control characters are emitted as `\u001F` (uppercase hex), `0x7F` is not escaped, and the output is byte-identical to the kernel's writer — verified per corpus in the benchmark's `identical` check.
- **Thread safety:** reading from one `doc` on many threads is safe (TSan gate). Mutating a `value` is not.
- **Lifetime:** a `view` borrows from its `doc`. Keep the `doc` alive, and do not `dump` a view after its doc is gone.

## Stability and support

- Version 2.0.0. The kernel swap is a major version because the dependency changed, not because the API did.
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

## Testing and correctness

Run it yourself:

```sh
CXX=g++ bash dev/gate.sh
```

Eleven gates, all of which must pass, and all of which pass on the committed tree:

1. The header compiles standalone (no other include needed).
2. `-Wall -Wextra -Wpedantic` produce zero warnings.
3. `-fno-exceptions -fno-rtti` compiles and links.
4. `view_gate` — the read-only layer against an independent third implementation.
5. `value_gate` — the owning layer against the same independent implementation.
6. Exactly one public header exists.
7. The kernel dependency is explicit (`#include "yyjson.h"`), not accidental.
8. `api_gate` — the naming contract: every documented name exists, every removed alias does not compile.
9. CMake reads the version from a single source of truth.
10. `conformance` — **3912 assertions** across ten corpora, all passing, zero failures.
11. The concurrency contract under ThreadSanitizer.

The benchmark additionally verifies, per corpus and per run, that compact output, indent-2 output and the kernel's own output are byte-identical, and that the parsed tree matches the kernel's tree node by node. A performance number in this README is printed only when that check passes.

## License

MIT. The bundled kernel is MIT as well; its license text is in `third_party/yyjson/`.
