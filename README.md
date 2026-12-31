# minijson

[中文](README.zh-CN.md) | English

A single-header JSON library for C++23 whose parser **is** simdjson.

Read paths run on the simdjson kernel inside this header, so reading costs exactly what simdjson costs — measured, not claimed. Write paths use a built-in mutable tree for construction and edits. One header, two layers, one include.

```cpp
#include "minijson.h"

mjs::doc d = mjs::doc::parse(R"({"user":{"name":"ada","tags":["x","y"]}})");
d.find("user.tags[1]").sv();          // "y"  — zero copy, points into d
d["user"]["name"].str();              // "ada"

mjs::jv v = mjs::to_value(d.root());  // materialize when you need to modify
v["user"]["age"] = 36;
v.dump(2);
```

## Why this shape

A view and a value are different things, and pretending otherwise is where single-semantics libraries become awkward:

- **`mjs::view` is a view.** Strings are `string_view`s pointing into the document buffer. Nothing is copied, nothing is allocated. `doc` must outlive its views.
- **`mjs::jv` is a value.** It owns its data, can be built from nothing, mutated, passed around and freed independently.
- **`mjs::to_value()` is the only bridge**, explicit and one-directional. No hidden copies, no accidental materialization of a 3 GB document because someone wrote `operator[]` on a temporary.

Keeping them apart is what allows the read path to stay at zero cost.

## Install

Drop `minijson.h` into your project, plus the bundled dependency:

```
minijson.h
third_party/simdjson/simdjson.h
third_party/simdjson/simdjson.cpp
```

```bash
g++ -std=c++23 -O3 -march=native -I. -Ithird_party/simdjson your.cpp third_party/simdjson/simdjson.cpp
```

CMake:

```cmake
add_library(simdjson STATIC third_party/simdjson/simdjson.cpp)
target_include_directories(simdjson PUBLIC third_party/simdjson)
target_link_libraries(app PRIVATE simdjson)
```

The header does not throw exceptions and compiles under `-fno-exceptions -fno-rtti`.

## Read layer: zero cost over simdjson

Same process, same translation unit, `-O3 -march=native`, best of N runs. `view` is this library's documented API (parse, entry lookup, array iteration, scalar extraction); `simdjson` is the raw kernel doing the identical work.

### Parse (ms, lower is better)

| Corpus | Size | view | simdjson | delta | view GB/s |
|---|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | 0.196 | 0.197 | −0.6% | 2.19 |
| tw_indent | 1.40 MB | 0.355 | 0.355 | −0.03% | 3.94 |
| nums | 2.31 MB | 1.84 | 1.86 | −1.0% | 1.24 |
| s32 | 0.96 MB | 0.227 | 0.231 | −1.7% | 4.23 |
| esc | 3.19 MB | 3.24 | 3.23 | +0.3% | 0.99 |

Parse + iterate + extract (numbers and strings) stays inside the same band: every measured cell is within ±1.5% of the bare kernel, most within ±0.5%. Values below 1% are inside this machine's measurement noise (2 vCPU, no isolated cores).

The wrapper adds no allocation, no virtual dispatch, no temporary `std::string`, and no second copy of the input: `doc` holds a `padded_string` and hands it straight to `parser::parse`, which is the same path the bare kernel takes.

## Performance against nlohmann/json

Measured in the same process, same flags, same corpora (`dev/bench.cpp` reproduces it).

### Parse

| Corpus | view | nlohmann | speedup |
|---|---:|---:|---:|
| twitter | 0.196 | 2.07 | 10.6× |
| tw_indent | 0.355 | 2.20 | 6.2× |
| nums | 1.84 | 21.4 | 11.6× |
| s32 | 0.227 | 1.64 | 7.2× |
| esc | 3.24 | 8.34 | 2.6× |

Parse + iterate + field extraction shows the same ratio, because the cost is dominated by parsing.

### Serialize

| Corpus | view | jv | nlohmann | view vs nlohmann |
|---|---:|---:|---:|---:|
| twitter | 0.425 | 0.520 | 0.271 | 1.57× slower |
| tw_indent | 0.566 | 0.524 | 0.263 | 2.15× slower |
| nums | 3.39 | 4.48 | 2.29 | 1.48× slower |
| s32 | 0.495 | 0.619 | 0.207 | 2.39× slower |
| esc | 5.32 | 7.34 | 5.45 | 1.02× faster |

**Serialization is the one place this library is slower**, by 1.5–2.4× on ordinary documents. It is honest to say so: the dump path walks the simdjson DOM through `error_code`-checked accessors and keeps member order as written, while nlohmann writes from a tree it already shaped for output. If you serialize more than you parse, that gap matters; if you parse more than you serialize, it does not.

## Ease of use against nlohmann/json

| Need | nlohmann | minijson |
|---|---|---|
| Nested read | `j["a"]["b"]` | `d["a"]["b"]` — same shape |
| Read a missing key | throws / undefined on const | returns an invalid view; reading it yields the default |
| Distinguish missing vs null | `contains` + manual | `contains()`, `opt()`, `get(key, ec)` |
| Deep path | chain every level | `d.find("a.b[2].c")`, or compile once into `mjs::path` and reuse |
| Key order | alphabetically reordered by default (`ordered_json` to keep order) | always preserved as written |
| Iterate an object | `for (auto& [k, v] : j.items())` | `for (auto [k, v] : o.entries())` |
| Iterate an array | `for (auto& v : j)` | `for (auto v : d.items())` |
| Typed extraction | `j["n"].get<int>()` | `v.as<int>()`, `v.get<int>("n", def)` |
| Convert to STL | `get<std::vector<T>>()` | `jv::get<std::vector<T>>()` |
| Build from initializer list | `json j = {{"a", 1}, {"b", 2}}` | `mjs::jv j = {{"a", 1}, {"b", 2}}` — same deduction rule (all pairs → object, else array) |
| Mutate in place | `j["k"] = 1` | `to_value()` then `jv["k"] = 1` |
| Serialize | `j.dump(2)` | `v.dump(2)` |
| Stream I/O | `operator<<` / `>>` | same, on `jv` |
| Throw on error | yes, by default | never; errors are `err` codes and defaults |
| Zero-copy read | no (owns a tree) | yes — `view::sv()` points into the source buffer |
| Iterate while parsing a 2 GB file | no | yes, with no materialization at all |
| Header size | ~1 MB single header, slow to compile | ~52 KB header + the simdjson amalgamation |

### What it deliberately does not do

- **A view cannot be modified.** That is the price of zero cost. Call `to_value()` first.
- **No `flatten` / `unflatten` / `merge_patch` / JSON Pointer string API.** Paths use `a.b[2].c`, compiled once into `mjs::path`.
- **No CBOR / UBJSON / MessagePack / SAX adapters.**
- **Duplicate keys:** last one wins on lookup; both remain in the iterated order (nlohmann silently drops the earlier one).

## Semantics worth knowing

- **`doc` owns the buffer.** A `view` obtained from it is only valid while that `doc` is alive and not reloaded. This is the same contract as any zero-copy parser, and the reason `to_value()` exists.
- **Number fidelity.** Integers are kept as `int64`/`uint64` (no round-trip through `double`), and floats always serialize with a decimal point or exponent so `1.0` stays a float and `-0.0` keeps its sign after a round trip.
- **Key order is preserved** everywhere: parsing, dumping, and iteration.
- **Missing keys are not errors.** `d["missing"]` is an invalid view; `as_int(7)` returns 7. Writing `for (auto v : d["missing"].items())` runs zero times rather than crashing.

## Verify

```bash
bash dev/gate.sh          # 7 gates: self-contained header, -Wall -Wextra -Wpedantic clean,
                          # -fno-exceptions build, read-layer golden comparison against the raw
                          # kernel over 5 corpora, write-layer round trip, single-header check
./dev/bench.cpp           # the numbers above; add -I<path to nlohmann> for the third column
```

Corpora are regenerated by `dev/gen_data.py` (they are 13 MB and not committed).

## License

The header is MIT. `third_party/simdjson` is Apache-2.0, Copyright the simdjson authors, bundled unmodified.
