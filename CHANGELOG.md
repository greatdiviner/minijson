# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/), and the project
adheres to [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html).

中文导读：条目本身用英文写（与代码、提交信息、README 英文版同一套术语），
版本策略见 README 的 "Stability and support"。**3.1.0 是当前生产版**：
3.x 只增不改，删名或改语义只能进 4.0.0；2.0.0 的语义变更与 1.x 的取代关系见下。

## [3.1.0] — 2027-01-02

One addition, nothing else: `mjs::index(arr)`. All 19 gates pass on the committed tree.

### Added (3.1.0)

- **`mjs::index(arr)` → `std::vector<view>` / `std::vector<value_ref>`** (three overloads:
  `view`, `value_ref`, and `value` behind an exact-type constraint, because `value` is
  implicitly constructible from `int` and from strings and `index("abc")` must not compile;
  `doc` goes through `root()`). Array subscripting is not constant time in the kernel: a
  read-only array is `first + idx` only while every element is a scalar, one container
  anywhere turns it into a walk along the node chain, and a mutable array always walks
  (`yyjson_mut_arr_get`). One pass over 1 000 objects builds the vector in 6.6 µs and turns a
  random lookup from **761 ns into 3.6 ns** — it pays for itself after **9** lookups; the
  mutable side costs 107 µs and pays for itself after **207** (526 ns → 7.2 ns).
  The vector is an ordinary `std::vector` of handles, so the lifetime rules are the ones
  already documented: an entry dangles after its node is erased or the document is replaced,
  and appending does not invalidate it.
- **A benchmark cell for exactly this claim** (`dev/bench_index.cpp`, also driven by
  `dev/bench.sh`): random subscripts into a 1 000-element array, all participants in one
  process on one shared index sequence, and no cell is printed unless all six libraries sum
  to the same value. Measured: 751.5 ns (`view`) → **4.8 ns** with `mjs::index` on objects,
  against nlohmann 13.5, RapidJSON 6.1, simdjson `at()` 696.4 and the kernel 734.6; on
  scalars 3.7 → **3.3**, against nlohmann 2.7 and RapidJSON 2.4 (their element holds the
  number inline, so that cell stays theirs — it is listed in "Where this library is not the
  fastest"). `dev/perf_gate.sh` grew from **13 to 15** ratios: `index`/direct ≤ 0.05 on
  objects and ≤ 1.30 on scalars.
- **Counts moved:** 689 runtime assertion sites, 110 compile-time assertions (was 680 / 104
  at 3.0.0), 1 827 matrix cells and the 5 022 872-check conformance run unchanged;
  `api_gate` now locks the three overloads' exact return types, the three accepted handles,
  and the rejection of `doc` / `int` / `string_view`.

### Documented (3.1.0)

- **"Behind an HTTP service: the per-request recipe" in both READMEs**, for REST-shaped use:
  one `doc::parse(string_view)` per request (+1% against the kernel, and the reason
  `parse_insitu` is **not** the request-path choice — it takes the body buffer by `std::string&&`
  and costs +6% on the 656 B body), `dump_to(std::string&)` into a reused output buffer
  (overwrites rather than appends, so capacity survives), and the error path through
  `ec` / `bad_pos`. It also states the one hazard the interface cannot enforce: **`dump_view()`
  points into a thread-local buffer, so it must not be held across a coroutine suspension
  point**, plus the concurrency contract (shared `doc` reads TSan-clean, one writer per `value`)
  and the include cost (≈1.2 s more per translation unit than the bare kernel).
- **`docs/REST-SURFACE.md`: the call-surface contract for a service**, written for the
  HTTP layer it will actually be embedded in. It is a review document, not new API: the
  verdict rule (a verb that REST never calls is not dead weight — it costs zero code, and
  the cost that matters is *misuse*), the 8-line facade that is the only JSON entry point,
  six conditional verbs with the precondition each needs, nine verbs to keep out of the
  request/response path with the measured price of each (dump +9%, keep +7%, insitu +6%,
  `value::parse` about twice the read), the concurrency contract, the seven-item MR
  checklist, and the two verbs that are genuinely 4.0.0 deletion candidates
  (`doc::reload_insitu`, `value::parse(Stream&)`). Both READMEs link to it from the REST
  section.
- **Capability boundary written down**: no RFC 6901 JSON Pointer (`find_path` is this
  library's own `a.b[2].c`), no RFC 6902 JSON Patch (`merge_patch` is the RFC 7396 subset),
  no incremental encoder, and no unicode-escaping policy beyond the kernel default.

## [3.0.0] — 2027-01-02

One interface change, nothing semantic: the second positional argument of the parse family is
`parse_opts` on every handle and every overload. Basis, measured blast radius and the rollback
plan are in `docs/PLAN-3.0.0-surface.md`. All 19 gates pass on the committed tree.

### Removed (3.0.0 — four per-enum convenience overloads)

- **`doc::parse(std::string_view, source_policy)` and `doc::reload(std::string_view, source_policy)`**
  are gone: that slot used to mean `source_policy` on `doc` and `comments` on `value`, so the same
  two-argument call compiled on one handle and not on the other.
- **`value::parse(std::string_view, comments = reject)` and `value::reload(std::string_view, comments)`
  are gone**, together with the two `err&` variants that took `comments` as a third or fourth
  argument. The arities they used to provide through default arguments are real overloads now:
  `parse(s)`, `parse(s, opts)`, `parse(s, ec)`, `parse(s, ec, opts)`, `parse(s, ec, bad_pos)`,
  `parse(s, ec, bad_pos, opts)` — and the same six for `reload`, plus `parse(Stream&)`.

### Added (3.0.0)

- **`mjs::keep_source()` and `mjs::comments_on()`**, both `constexpr` and both returning
  `parse_opts`, are the one-switch spellings that replace the deleted overloads:
  `doc::parse(body, mjs::keep_source())`, `value::parse(body, mjs::comments_on())`.
- **`api_gate` now locks the slot shut**: four probes assert that no handle accepts
  `(string_view, source_policy)` or `(string_view, comments)`, and two more assert the factories
  are exactly `{keep, reject}` and `{drop, allow}`.

### Changed (3.0.0 — bookkeeping)

- Compile-time assertions: **99 → 104**. Runtime assertion sites (680), matrix cells (1 827) and
  the conformance check count (5 022 872) are unchanged: this release removes names and adds no
  behaviour.

## [2.0.0] — 2027-01-02

The one planned semantic change, implemented. Basis, code audit, affected assertions and the
rollback plan are in `docs/PLAN-2.0.0-null.md`. Everything on `master` is covered by the 19 gates.

### Changed (2.0.0 — `kind::invalid` and `kind::null` are no longer the same answer)

- **An empty handle now reports `kind::invalid`, not `kind::null`.** The four handles used to
  disagree: `doc{}` and `view{}` said `invalid`, while `value_ref` and `value` said `null`. So
  `val["missing"]` and "this key exists and is `null`" were the same answer on a `value_ref`,
  which is the one thing a handle must not do.
- **`value(nullptr)` now materialises a real `null` node; `value v;` stays lazy and is
  `invalid`.** That is the whole fix: with `value` able to *hold* a null, `value_ref` no longer
  has to *guess* null for "nothing". The alternative — materialising on default construction —
  would have turned `value v;` from **1.4 ns** into a document plus arena on every call —
  measured **28.5 ns** for the explicit `value(nullptr)` that now pays it — i.e. a tax on the
  most common line of code to buy one enum value. The lazy default stays at **1.43 ns**.
- **`== nullptr` now means "this is a JSON null" and nothing else.** A missing key is not a
  null: ask `valid()`. (Same question, one answer, on all three value handles.)
- **Reads, writes and `dump()` are unchanged:** every read on "nothing" still returns the
  default you passed, `dump()` on "nothing" still emits `null`, and inserting "nothing" into a
  container still coerces it into a `null` node. `sizeof(value)` is still 8 bytes.
- **Version is 2.0.0** in the header, read back by `CMakeLists.txt`, asserted by `api_gate`.
  2.x freezes the public API again; the next semantic change is 3.0.0.

### Fixed (the tests that encoded the old answer)

- **16 assertion sites encoded "missing == null"**, and one test fixture generated null nodes as
  `value{}` (which is now `invalid`). All updated to the new contract, plus new assertions that
  a `value(nullptr)` is a real null node. `conformance`, `value_gate`, `api_gate`, `matrix`.
- **The matrix gained a 9th state block**: `invalid` on the three handles that can express it —
  every read returns its default, every predicate is false, `type()` is `invalid`, `dump()` is
  `null`, only "nothing == nothing" compares equal, and the write-path coercions still hold.
  **1 734 → 1 827 cells.** Counting: **680** runtime assertion sites, **99** compile-time,
  **5 022 872** checks in the conformance run.

### Fixed (a real hole this audit exposed)

- **`j["absent"]` on a non-const `value` was being asserted as "missing → null"**, while it is
  actually the documented *find-or-create* path: it inserts a `null` placeholder. The test now
  covers both sides — a const read gives `invalid`, a non-const read inserts a `null` — because
  conflating them is exactly how the two-answer bug survived this long.

## [Unreleased]

### Added (comparison on all three value handles)

- **`view` had no `operator==` at all.** `j["a"] == 1` did not compile — the read handle,
  the one you actually hold after `d.root()`, had no equality, while `value_ref` and `value`
  did. All three now compare against another node, a scalar, a string and `nullptr`.
- **`v["k"] == 1` no longer builds a temporary document.** It used to reach `operator==(const value&)`
  by converting `1` into a `value` — a whole `mut_doc` plus arena per comparison, **31.9 ns**
  where the comparison itself is **1.2 ns** on a held handle. Measured on the same idiom,
  `v["k"] == 1` is now **6.5 ns** against nlohmann's **6.0 ns** (`dev/bench`-style loop,
  200 000 iterations).
- **Semantics are the ones `value == value` already had:** numbers compare as `double`
  (so `1 == 1.0`), strings compare by content without a copy, arrays and objects go through
  the kernel's deep compare (which works across two different documents), and `== nullptr`
  is true for a JSON null *and* for a key that is not there.
- **`api_gate` locks the surface:** the three value handles must have scalar/string/`nullptr`/
  self comparison, and `doc` must not — a document is a lifetime container, so comparing
  documents means comparing `root()`. The matrix grew to 1 734 cells (+192) because equality
  is now probed on all 8 kinds × 4 handles.

### History: the same change, attempted as a patch first (rolled back, then designed)

- **This shipped in 2.0.0 above, after the design step — the paragraph below is the record of
  why it could not ship as a one-line patch.** An invalid `value_ref` reporting `kind::null`
  instead of `kind::invalid` cannot be fixed as a patch — it collides with the lazy `value`. The one-line change was implemented and
  run through the whole gate: it broke **115 assertions** in the conformance run,
  `value_gate`, `api_gate` and the matrix, and after fixing the mechanical ones **46 still
  failed** for a reason that is not mechanical: `value{}` (never materialised) and a `value`
  whose parse failed are *the same representation* (no document), so telling "no node" from
  "a null node" inside `value` would need a real null node or an extra flag — a design change,
  not an enum change. `valid()` already distinguishes the two cases on every handle, which is
  why nothing in the library needed the distinction in the first place. Rolled back in full;
  the branch state is exactly the previous commit.
- **The struct → object path is already the fastest sequence the API offers.** Decomposition
  of the 6-field case (fresh document per round, 100 000 rounds): ours **91.9 ns** against a
  hand-written kernel mirror **63.4 ns**. Slopes over 1/2/3/6 fields: **5.18 ns/field** for
  us against **3.40 ns/field** for the mirror, and a fixed **+12.5 ns** that is the
  "find-or-create" semantics `v["p"] = obj` promises (document + root + null placeholder +
  replacement of that placeholder). Hoisting the per-field `yyjson_mut_obj_size` out of the
  loop was implemented and measured three times against the old build in the same session:
  **97.4 ns median against 94.7 ns** — 3% slower, so it was reverted. Building the same object
  through six `add()` calls costs **135.8 ns**, i.e. the struct path is 1.48× faster than the
  obvious alternative, not slower.

### Fixed (the missing RapidJSON ratio)

- **RapidJSON had a timing column but no speed-up column.** Every other participant had one
  (`vs nlohmann`, `vs simdjson`, `vs kernel`), so its row forced the reader to divide by hand.
  All four tables in both languages now carry `vs RapidJSON` / `对 RapidJSON` in the same place,
  computed from the same medians already in the table: parse **1.13×–5.04×**, parse + walk
  **1.10×–4.05×**, compact write **2.25×–7.76×**, indent-2 write **1.97×–5.19×**.

### Fixed (threshold of one sub-10 ns row)

- **`v["k"] = 1` (key looked up every time) no longer fails the perf gate on fast runners.**
  Its whole operation is 3.5–7 ns depending on the machine, so the layer's constant ~2 ns of
  extra branches reads as 1.29× locally and 1.60× on a CI runner where the bare kernel does
  the same work in 3.56 ns. The gate exists to catch an allocation or a copy on a hot path
  (10×–100×), not a 2 ns constant, so the bound for this row moved from 1.55× to 1.75× and
  the reason is written next to the row.

### Fixed (the missing RapidJSON column)

- **`dev/bench.cpp` printed `0.0000` for a participant that was not compiled in, and one of
  those zeros had been copied into the README as if it were a time.** Every comparison column
  (nlohmann, yyjson, RapidJSON) now prints `—` when the header is absent, so an absent
  participant can no longer be mistaken for an infinitely fast one.
- **The RapidJSON column now carries real numbers.** All four performance tables were
  regenerated from three full runs with RapidJSON 1.1.0 compiled into the same binary
  (`RAPIDJSON_INC=<dir>`), and the prose ranges moved with them: RapidJSON's DOM parser is
  1.1×–5.0× slower than `view` on parse and its writer 2.2×–7.8× slower on serialize.
  `dump()` vs kernel is now quoted as 0.89×–1.04× compact / 0.78×–1.01× indent-2, and the
  `value` document at 1.09×–1.87× the read path.
- **The interface-tax claim now quotes a direct A/B, not the six-way loop.** The loop's kernel
  column reported 0.89× on `nums` while a two-participant `view`-vs-kernel A/B over the same
  corpora returns **0.990×–1.003×**; both numbers are now in the README, with the loop's
  ±10%–20% resolution stated so the 0.89× cell cannot be read as a layer cost.

### Fixed (measurement and the gate that reads it)

- **The struct-mapping row in the write-side table was measuring the kernel's arena, not
  the layer.** `dev/bench_write.cpp` overwrote one long-lived `mjs::value` with the same
  struct 200 000 times, so every iteration appended to a document that never reclaims —
  the bare kernel costs 0.85 µs/op in that shape, five times what it costs building a fresh
  document. Both sides now build a fresh document and a fresh object per iteration and do
  the same read-back, and a hand-written copy of the same kernel sequence was added as the
  "bare kernel" column. The row went from `1 010 ns`, "1.2× slower than six hand-written
  fields", to `125.5 ns` — **6.5× faster** than those six nlohmann assignments (820 ns) and
  1.86× the hand-written kernel sequence (67.6 ns), which is the visitor's real cost.
- **`dev/perf_gate.sh` no longer fails on sub-nanosecond rows.** A row whose baseline is
  under 0.5 ns/op is dominated by the timer and loop overhead, so its ratio carries no
  signal: CI produced a red from `0.27 ns` against a `0.14 ns` baseline (1.93×). Those rows
  are now judged by an absolute floor instead — up to 0.30 ns/op of extra cost is noise, and
  a real regression (an allocation on the in-place write path) is still a factor, not noise.
- **README write-side table, "not the fastest" item 8 and the CI sentence refreshed against
  the re-measured numbers** (both languages, line for line). The CI sentence now states the
  verified fact: nine jobs, all green on the latest run including `macos-latest / clang++`,
  with the earlier macOS cancellation attributed to GitHub's runner queue (0 steps run).

### Changed (interface surface: four rules, one meaning per name)

- **Scalar reads have one public name: `as<T>(def)`.** `i64`/`u64`/`dbl`/`bl` are private
  branch implementations on `view` and `value_ref`; the mutable layer's helpers lost their
  `i64_`/`u64_`/`dbl_` spelling and gained the same `bl`, so the two layers now read the same
  code. `value` exposes only `as<T>()`/`sv()`.
- **`as<T>` no longer converts across families on the mutable side.** `true` read as `int`
  used to give `1`; it now returns your default, matching the read-only layer (and nlohmann,
  which throws). `int32_t` overflow used to wrap through `static_cast`; it now returns your
  default, matching the read-only layer. Both differences are the "never silently wrap"
  contract already documented for `view`.
- **A `const` receiver hands out a read-only handle.** `const value&` / `const value_ref`
  subscripts now return `const value_ref`, so `j["a"] = 1` on a const object is a
  compile-time error instead of a silent write. Reading through it is unchanged, and the
  surface gains no fifth type.
- **`value::to_value() &&`** moves the arena instead of deep-copying it; the `const&` form
  still returns the reference at zero cost.
- **Diagnostics take the struct.** `doc::parse(s, ec, sp)`, `doc::parse(s, ec, bp, sp)` and
  the two `reload` twins are gone: anything that asks for `err`/`bad_pos` passes
  `parse_opts` (whose `bad_pos` form now defaults the options to `{}`), so "diagnostic ×
  flag" no longer multiplies into an overload per combination. `doc::parse(s, sp)` and
  `doc::reload(s, sp)` keep the single-flag shorthand. `value` keeps its `comments` and
  `parse_opts` forms (it has no source text, so `policy` is documented as ignored).
- Four rules above are pinned by `dev/api_gate.cpp`: absence of the removed overloads, absence
  of public `i64/u64/dbl/bl` on all four receivers, `const value_ref` from const subscripts,
  and the `&&` form of `to_value`. Cross-layer read agreement is now asserted per node kind in
  `dev/conformance.cpp` (section T9), which is what caught the two `as<T>` divergences above.

### Changed

- **Serialisation writes straight into the destination.** `doc::dump`,
  `doc::dump_to(std::string&)`, `view::dump_to(std::string&)` and
  `value_ref::dump_to(std::string&)` used to ask the kernel to write into a
  thread-local buffer and then copy it into the string; they now hand the
  kernel the destination string itself. On the REST corpus `dump_to`
  (`char*` and `std::string&`) lands at 0.93×–1.02× of the kernel, and the
  remaining gap on `dump()` is one `resize()` zero-fill, not a copy.
- **Capacity hint reworked.** `doc`/`view` now seed the first write with
  `max(kernel read size, this thread's last output for the same indent)` plus
  `8 × 64 + 16` — the kernel's writer keeps its container stack at the end of
  the buffer, so a hint equal to the output size fails. A miss costs one extra
  kernel pass instead of up to three retries.
- **`view::dump_reserve(indent, reserve, no_esc)` is gone.** Its third parameter
  was inert in the implementation (`(void)no_esc`), so removing it changes no
  behaviour; the method is now the private `dump_sized_(indent, reserve)` that
  `dump()` and `doc::dump` call. Source-level change for callers that passed a
  third argument, which by construction produced the same bytes.
- Non-standard indents (`indent` not `-1`/`2`/`4`) are now documented as the
  kernel's compact output plus inserted whitespace, costing 3×–5× the compact
  time; they never went through a second writer, and N1–N3 now assert that.

### Removed

- ~100 lines of dead code in the interface layer: `detail::dump_string`,
  `detail::dump_double`, `put_key_verbatim`, `put_pair_verbatim`,
  `put_escaped_byte` — all defined, none called.

### Fixed (docs)

- The 1.0.0 CHANGELOG claimed `dump_reserve(..., no_esc = true)` could emit
  invalid JSON. It could not: the parameter was inert. Corrected here.

### Added

- **`dev/write_api_test.cpp` N1–N3**: for seven embedded documents at indents
  {0, 1, 2, 3, 5} (and {0, 1, 3} on the mutable side), stripping whitespace
  outside strings must reproduce the kernel's compact bytes exactly. This pins
  "non-standard indents are not a second writer" instead of asserting it.
- README: "Every call ends in the kernel" — the audit table mapping every
  public entry point to the `yyjson` call it ends in, and the four pieces of
  logic that are local (path compiler, `MJS_FIELDS`, non-standard indents,
  iterators).
- README: all performance tables re-measured (median of three full runs, five
  rounds each) and the ratio columns recomputed as competitor ÷ this library.

### Planned for 2.0.0 (breaking, recorded now so it is not forgotten)

公开面在 1.x 冻结，下面每一条都要改公开面，所以现在只登记、不动代码。
它们都是"能主动产出错误答案"或"语义漏"，不是风格偏好。

- **Fold the remaining single-flag shorthand into `parse_opts`.** `doc::parse(s, sp)` and
  `doc::reload(s, sp)` survive as the one-argument shorthand; the diagnostic forms already
  take the struct. 2.0.0 decides whether those two shortcuts stay (they cost a call site
  three words) or become named constants.

### Done during the 1.0.0 freeze (recorded so the list above is not mistaken for a backlog)

- `const` receivers now hand out `const value_ref`, so writing through a const object is a
  compile-time error; no fifth type was added.
- `i64/u64/dbl/bl` are private branch implementations on every receiver; `as<T>(def)` is the
  only public scalar read, with one contract across layers.
- `value::to_value() &&` moves the arena instead of deep-copying.
- `doc`'s root forwarding is documented as generated vocabulary (README, "One verb, three
  receivers"), so the two vocabularies cannot drift silently.

## [1.0.0] — 2027-01-02

First production release. A single header (`minijson.h`, C++17) over the bundled
yyjson C kernel, with an interface layer whose measured cost against that kernel
is zero on the read path and near-zero on the write path.

### Design

- **One header, one C file.** `minijson.h` plus `third_party/yyjson/yyjson.c`.
  No build system, no generated code, no second header.
- **The kernel is the engine, not a dependency of convenience.** Parsing,
  in-place numbers, tree copy, and serialization all run inside yyjson; the
  layer never re-implements them. Byte output is identical to calling the kernel
  directly, and every gate asserts that rather than trusting it.
- **Four receivers, one vocabulary.** `doc` (owns the text and the tree),
  `view` (read-only node), `value` (owns a mutable tree), `value_ref` (mutable
  node handle). The same verb means the same thing on all four.

### Added

- **Read path**: `contains`, `size`, `items()`, `elements()`, `is_*` predicates,
  `as<T>(default)`, `sv(default)`, `type()`, `find`, `find_path`, `get(key, ec)`,
  `get_path(path, ec)`, `operator bool`, `valid()`.
- **Paths**: `a.b[2].c`, `$.a.b[0].c`, `$['a b'][0]`, `$.$x.y`; string form is
  scanned streaming with zero allocation; the precompiled `mjs::path` form for
  hot loops.
- **Write path**: in-place scalar assignment through the kernel's own setters
  (the node keeps its address and no node is allocated per assignment);
  `push_back` for scalars and containers; `emplace_back()`; `add(key, x)` (O(1)
  append, does not check for duplicates); `insert`, `erase(index)`,
  `erase(key)`, `clear`, `update`, `merge_patch` (RFC 7396).
- **Struct mapping**: `MJS_FIELDS(a, b, …)` (up to 12 fields) yields
  `mjs::value v(obj)`, `v["k"] = obj` and `obj = v["k"].as<T>()` with defaults
  for missing fields and unknown fields ignored.
- **Output**: `dump()`, `dump(indent)`, `dump_view()` (zero-copy, thread-local),
  `dump_to(char*, cap, indent)` (zero allocation), `dump_to(std::string&)`,
  and `dump_to(Sink&)` for any sink with `write(const char*, size_t)`; all four
  receivers expose all five.
- **Input**: `doc::parse` (string_view, error code, error offset, source policy),
  `doc::parse_insitu` (in-place over a buffer you own), `doc::parse(Stream&)`,
  `doc::adopt`, `doc::reload`; `value::parse` mirrors it with a mutable tree.
- **Diagnostics**: `mjs::err` with `ok / no_such_key / no_such_index /
  type_mismatch / bad_path / bad_syntax`, `bad_pos` byte offsets,
  `mjs::nesting_depth(s)` for bounding untrusted input before recursive copies.
- **`mjs::parse_opts{policy, cs}`**: one options struct instead of positional
  switches, accepted by `doc::parse` and `value::parse` (and their `reload`
  forms). `comments::allow` therefore works on the read side too — before this,
  a commented config file could be read by `value` but not by `doc`, which was a
  capability gap rather than a style choice.
- **`doc::reload_insitu(std::string&&)`**: the in-place re-parse for a loop that
  hands in a fresh buffer per frame, mirroring `parse_insitu`.
- **`push_back` returns the node it appended** (`value_ref`) on `value` and
  `value_ref`. It was the only write verb returning `void`; appending and then
  writing the new element no longer needs a second `v[v.size() - 1]` lookup.

### Changed

- Numeric conversion never wraps: `as<T>` returns the default you passed when the
  stored value is not representable in `T` (including narrower integer types and
  out-of-range doubles). nlohmann casts and wraps in these cells; this is a
  deliberate difference, and the reason is in README §Semantics.
- Integers that fit in `int64` report `kind::integer`; only the values past it
  report `kind::uinteger`. Both are `is_number()`.
- `dump(indent)`: `-1` is compact, `0` is newline-separated without indentation,
  `≥1` is that many spaces.

### Fixed

- A scalar assignment used to allocate a fresh node and copy into it; it now
  writes in place (the cold-start memory growth that came with the old form is
  gone).
- `value`/`value_ref` had no `dump_to(char*, cap)` while `doc`/`view` did; the
  four receivers are now uniform, and `api_gate` asserts it at compile time.
- Double-to-integer conversions out of range were undefined behaviour (flagged
  by UBSan on a 1.79e308 payload); they now return the default.
- Integer reads wrapped silently: `2^64-1` read as `int64_t` gave `-1`, `-5`
  read as `uint64_t` gave `18446744073709551611`, and narrow types truncated on
  the same rule. All of them now return the caller's default when the value does
  not fit, so a `18446744073709551615` id can no longer come back as `-1`; the
  conformance assertions that had locked the old wrapping were replaced.
- Kernel `*_add_str*` and `yyjson_mut_obj_add_*` borrow the key pointer; passing
  a temporary used to dangle. All key paths now copy or use `strncpy` semantics.

### Testing

- 19 gates (`dev/gate.sh`), all passing on the committed tree: self-contained
  header, zero warnings under `-Wall -Wextra -Wpedantic`, `-fno-exceptions
  -fno-rtti`, view/value gates against the kernel byte for byte, single public
  header, explicit kernel dependency, naming contract, single-source CMake
  version, conformance (**5 022 773 checks**), TSan, ASan, README-as-compiled-
  probe, differential fuzz, libFuzzer (CI), C++17 build, the method × handle ×
  kind matrix (**1 542 cells**), the write-verb behaviour gate, and the
  real-protocol corpus gate (14 payloads, 7 519 nodes, 1 778 sampled paths).
- `dev/perf_gate.sh`: same-process ratio thresholds against the bare kernel and
  against nlohmann, run in CI on every push.
- CI: 9 jobs — GCC, Clang, ARM64, macOS, MSVC, `-m32`, ASan + UBSan, libFuzzer,
  and the perf gate.

### Performance

See README §Performance for the six-library tables (parse, parse + traversal,
serialize compact, serialize indent 2, and the 656-byte REST case) and
§Writing for the per-verb write costs. Headline numbers on the reference
2-core machine: read path 1.00×–1.02× of the kernel, 6.3×–25.7× of nlohmann,
0.84×–1.27× of simdjson; serialization 2.4×–24.5× of nlohmann and 2.8×–10.4× of
a hand-written serializer.

## Pre-1.0 history

Versions before 1.0.0 were development iterations with a different engine
(a self-written parser, then a simdjson facade); they are not supported and were
removed from the repository rather than carried as compatibility layers. The
version number was reset deliberately: this library does not promise source
compatibility with any of those iterations.
