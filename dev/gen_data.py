#!/usr/bin/env python3
"""生成基准/门禁语料到 data/ 下（不再依赖 /tmp，避免被清理后门禁全红）。

规模与形状对齐历史语料：
  nums.json    ~2.4MB  30000 元素  键 statuses（对象元素，含嵌套数组）
  esc.json     ~2.8MB  50000 元素  键 items    （转义密集字符串）
  twitter.json ~620KB  100  元素  键 statuses（嵌套对象）
  tw_indent.json      100  元素   同上 indent=4
  s32.json     ~1.0MB  30000 元素  键 arr     （30 字符字符串）
  fuzz/        125 份随机小文档（给 sdiff 用）
"""
import json, os, random, string, sys

# Windows 控制台默认 cp1252：脚本里的中文提示会在 print 时抛 UnicodeEncodeError，
# CI 的 windows runner 就是这么红掉的。统一把 stdout 改成 UTF-8。
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data")
os.makedirs(OUT, exist_ok=True)
rnd = random.Random(20261231)


def dump(name, obj, indent=None):
    p = os.path.join(OUT, name)
    with open(p, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, indent=indent, separators=None if indent else (",", ":"))
    return p, os.path.getsize(p)


# 1) nums：对象元素，元素内部有嵌套数组 -> 元素内部逗号必须逐位过
nums = {"statuses": [
    {"id": 100000000 + i, "user": "user_%05d" % i, "score": i % 9973,
     "tags": ["a", "b"], "ok": True}
    for i in range(30000)
]}
print("nums.json       ", dump("nums.json", nums))

# 2) esc：转义密集字符串元素
esc_items = []
for i in range(50000):
    s = ('a\\"b%d\\\\c\\/d\\u00e9e\\"f\\\\g\\/h\\"i\\\\j\\/k\\u00fc' % (i % 1000))
    esc_items.append(s)
print("esc.json        ", dump("esc.json", {"items": esc_items}))

# 3) twitter / tw_indent：嵌套对象
tw = {"statuses": [
    {"id": 900000000 + i,
     "text": ("hello world #%d \"quoted\" text " % i) + "with a long realistic sentence. " * 18,
     "user": {"id": 700000 + i, "screen_name": "screen_%03d" % i, "name": "Name %d" % i,
              "followers_count": 1000 + i, "verified": i % 3 == 0,
              "description": ("a fairly long user description for realism, number %d. " % i) * 10},
     "entities": {"hashtags": [{"text": "tag%d" % ((i + j) % 5), "indices": [j, j + 8]} for j in range(16)],
                  "urls": [{"url": "https://t.co/%d%d" % (i, j), "expanded_url": "https://example.com/%d/%d" % (i, j),
                            "indices": [j, j + 20]} for j in range(16)],
                  "user_mentions": [{"screen_name": "mention_%d_%d" % (i, j), "id": i + j,
                                     "indices": [j, j + 12]} for j in range(16)]},
     "retweet_count": i % 100, "favorite_count": i % 50, "lang": "en",
     "created_at": "Thu Dec 31 00:%02d:%02d +0000 2026" % (i % 60, (i * 7) % 60)}
    for i in range(100)
]}
print("twitter.json    ", dump("twitter.json", tw))
print("tw_indent.json  ", dump("tw_indent.json", tw, indent=4))

# 4) s32：30 字符字符串数组
s32 = {"arr": [("s%02d" % (i % 100)) + "x" * 26 for i in range(30000)]}
print("s32.json        ", dump("s32.json", s32))

# 5) fuzz：125 份随机文档
fz = os.path.join(OUT, "fuzz")
os.makedirs(fz, exist_ok=True)


def rand_val(depth=0):
    r = rnd.random()
    if depth > 3 or r < 0.30:
        k = rnd.random()
        if k < 0.4:
            return rnd.randint(-10**6, 10**6)
        if k < 0.5:
            return round(rnd.uniform(-1e3, 1e3), 3)
        if k < 0.6:
            return rnd.choice([True, False, None])
        n = rnd.randint(0, 24)
        alphabet = string.ascii_letters + " \\\"\\\\/,\t\n[]{}:" + "éü漢"
        return "".join(rnd.choice(alphabet) for _ in range(n))
    if r < 0.65:
        return [rand_val(depth + 1) for _ in range(rnd.randint(0, 5))]
    return {"".join(rnd.choice(string.ascii_letters) for _ in range(rnd.randint(1, 6))): rand_val(depth + 1)
            for _ in range(rnd.randint(0, 5))}


for i in range(125):
    with open(os.path.join(fz, "f%03d.json" % i), "w", encoding="utf-8") as f:
        json.dump(rand_val(), f, ensure_ascii=False)
print("fuzz/            125 份")

# 6) utf8：多字节密集（4000 项，中文 text + 嵌套 user）
zh = ("状态性能时间评论微博中文测试用户转发", "转发评论状态微博性能时间测试中文用户状态",
      "性能时间状态评论转发微博用户中文测试状态", "微博用户转发评论状态性能时间中文测试用户")
utf8 = {"items": [
    {"id": i, "text": (zh[i % 4] * (1 + i % 3))[:64], "user": {"name": "测试%d" % i}, "n": i}
    for i in range(4000)
]}
print("utf8.json       ", dump("utf8.json", utf8))

# 7) floats：30000 个六位小数（浮点往返与 kind 判定）
floats = {"vals": [round((rnd.random() - 0.5) * 2e6, 6) for _ in range(30000)]}
print("floats.json     ", dump("floats.json", floats))

# 8) deep：200 层嵌套对象，最内层是 1（给 depth / 递归路径用）
deep = 1
for _ in range(200):
    deep = {"a": deep}
print("deep.json       ", dump("deep.json", deep))

# 9) longstr：一个 2MB 的单字符串（长串拷贝、转义扫描、长度边界）
print("longstr.json    ", dump("longstr.json", {"s": "x" * 2000000, "n": 1}))

# 10) stream：20000 行 NDJSON（逐行解析，不拼成数组）
with open(os.path.join(OUT, "stream.json"), "w", encoding="utf-8") as f:
    for i in range(20000):
        f.write('{"id": %d, "v": %r, "t": "abc%d"}\n' % (i, round(rnd.random(), 17), i))
print("stream.json     20000 行 NDJSON")
