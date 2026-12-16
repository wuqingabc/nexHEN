#!/usr/bin/env python3
"""检查 nexHEN i18n 翻译缺口。

扫描所有用户可见英文串的出处,与 source/shellui/i18n/source/i18n.cpp 的
kTranslations 翻译表按「规范化后的英文 msgid」比对:

  来源:
    1. tr() 字面量调用(CPP + JS,含 NAME_SYM 拼接);
    2. toolbox_items[] 行定义的 title / detail(toolbox_internal.h);
    3. kDebugNoticeText 常量;
    4. tr(<已知常量>) 变量调用(update_confirm_text 等)。

  输出:
    - tr/行定义里出现、但翻译表缺的 msgid(需补翻译)→ 退出码 1;
    - (--stale)翻译表里有、但已无任何来源引用的陈旧条目(仅提示)。

规范化规则(两端同口径):合并相邻字符串字面量(含跨行);
NAME → "nexHEN"、NAME_SYM → "nexHEN◈"、SHELLUI_CLOCK_FAKE_TEXT → "2025/01/01";
SHARE_BUTTON(PS4=Share / PS5=Create)→ 展开成两个变体分别比对。

用法: python3 tools/check-i18n-gaps.py [--stale]
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
I18N_CPP = os.path.join(ROOT, "source/common/source/i18n.cpp")
SHELLUI = os.path.join(ROOT, "source/shellui")
SOURCE = os.path.join(ROOT, "source")
DEFS_H = os.path.join(ROOT, "source/shellui/mono/headers/defs.h")
TOOLBOX_H = os.path.join(ROOT, "source/shellui/toolbox/headers/toolbox_internal.h")

# 单值宏(两端同口径的占位)
MACROS = {
    "NAME": "nexHEN",
    "NAME_SYM": "nexHEN◈",
    "NOTIFY_ACTION": "\x1f",
    "SHELLUI_CLOCK_FAKE_TEXT": "2025/01/01",
    "RNPS_DUMP_DIR": "/data/nexHEN/dumps/",
}
# 多值宏:展开成多个变体分别比对(PS4 / PS5)
MULTI_MACROS = {
    "SHARE_BUTTON": ("Share", "Create"),
}

# 有意不翻译的串(专有名词/技术缩写,中文界面也保持英文,tr() 回退英文即正确)。
# 上游新增同类专有名词时,若确认无需翻译,在此追加以免误报。
IGNORE = {
    "etaHEN", "GoldHEN", "OnionHEN",   # HEN 名称(专有名词)
    "FPS", "CPU", "SoC",               # 技术缩写/单元标签
}


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def _scan_string(text, i):
    """从 i(指向开引号)解析一个字符串字面量,返回 (内容, 下一个位置)。"""
    n = len(text)
    i += 1
    buf = []
    while i < n:
        if text[i] == "\\" and i + 1 < n:
            buf.append(text[i:i + 2])
            i += 2
            continue
        if text[i] == '"':
            return "".join(buf), i + 1
        buf.append(text[i])
        i += 1
    return "".join(buf), i


def canonicalize_all(expr, pos=0):
    """从 pos 解析 C++ 字符串表达式,返回所有可能的规范化串(展开多值宏)。
    消费:字符串字面量、宏标识符、空白;遇其它字符即停。"""
    results = [""]
    i = pos
    n = len(expr)
    while i < n:
        c = expr[i]
        if c in " \t\r\n":
            i += 1
            continue
        if c == '"':
            content, i = _scan_string(expr, i)
            results = [r + content for r in results]
            continue
        if c.isalpha() or c == "_":
            j = i
            while j < n and (expr[j].isalnum() or expr[j] == "_"):
                j += 1
            ident = expr[i:j]
            if ident in MACROS:
                results = [r + MACROS[ident] for r in results]
                i = j
                continue
            if ident in MULTI_MACROS:
                results = [r + v for r in results for v in MULTI_MACROS[ident]]
                i = j
                continue
            break  # 非宏标识符 → 停止
        break
    return [r for r in results if r], i


def find_tr_args(text):
    """找出所有 tr(...) 调用,返回 [(实参原文, 行号)]。"""
    out = []
    for m in re.finditer(r"\btr\s*\(", text):
        i = m.end()
        n = len(text)
        depth = 1
        buf = []
        while i < n and depth > 0:
            c = text[i]
            if c == '"':
                content, i = _scan_string(text, i)
                buf.append('"' + content + '"')
                continue
            if c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0:
                    break
            buf.append(c)
            i += 1
        arg = "".join(buf).strip()
        line = text.count("\n", 0, m.start()) + 1
        out.append((arg, line))
    return out


def find_notify_args(text):
    """找出所有 notify(...)/ui_notify(...) 的第一个字符串实参(格式串),返回 [(实参原文, 行号)]。
    格式串经 notify() 内部自动 tr(),故其英文原文也是需要覆盖的 msgid。"""
    out = []
    for m in re.finditer(r"\b(?:notify|ui_notify)\s*\(", text):
        i = m.end()
        n = len(text)
        depth = 1
        buf = []
        while i < n and depth > 0:
            c = text[i]
            if c == '"':
                content, i = _scan_string(text, i)
                buf.append('"' + content + '"')
                continue
            if c == '(':
                depth += 1
            elif c == ')':
                depth -= 1
                if depth == 0:
                    break
            elif c == ',' and depth == 1:
                break
            buf.append(c)
            i += 1
        arg = "".join(buf).strip()
        line = text.count("\n", 0, m.start()) + 1
        out.append((arg, line))
    return out


def parse_table():
    text = read(I18N_CPP)
    m = re.search(r"constexpr\s+Entry\s+kTranslations\s*\[\]\s*=\s*\{", text)
    if not m:
        sys.exit("找不到 kTranslations 数组")
    start = text.index("{", m.end() - 1)
    i = start + 1
    n = len(text)
    depth = 1
    while i < n and depth > 0:
        c = text[i]
        if c == '"':
            _, i = _scan_string(text, i)
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        i += 1
    body = text[start + 1:i - 1]

    keys = set()
    b = 0
    nb = len(body)
    while b < nb:
        if body[b] == "{":
            variants, end = canonicalize_all(body, b + 1)
            for v in variants:
                keys.add(v)
            b = end
            continue
        if body[b] == '"':
            _, b = _scan_string(body, b)
            continue
        b += 1
    return keys


def split_fields(entry):
    """按顶层逗号切分条目(跳过字符串字面量),返回字段列表。"""
    fields = []
    cur = []
    i = 0
    n = len(entry)
    while i < n:
        c = entry[i]
        if c == '"':
            j = i
            _, i = _scan_string(entry, i)
            cur.append(entry[j:i])
            continue
        if c == ",":
            fields.append("".join(cur).strip())
            cur = []
            i += 1
            continue
        cur.append(c)
        i += 1
    if cur:
        fields.append("".join(cur).strip())
    return fields


def parse_toolbox_rows():
    """解析 toolbox_items[] 的 title(字段2)/detail(字段4)。返回 [(字段值, 行号)]。"""
    text = read(TOOLBOX_H)
    m = re.search(r"toolbox_items\s*\[\s*\]\s*=\s*\{", text)
    if not m:
        return []
    start = text.index("{", m.end() - 1)
    i = start + 1
    n = len(text)
    depth = 1
    while i < n and depth > 0:
        c = text[i]
        if c == '"':
            _, i = _scan_string(text, i)
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        i += 1
    body = text[start + 1:i - 1]

    rows = []
    b = 0
    nb = len(body)
    while b < nb:
        if body[b] == "{":
            # 找到匹配的 }
            j = b + 1
            depth = 1
            while j < nb and depth > 0:
                c = body[j]
                if c == '"':
                    _, j = _scan_string(body, j)
                    continue
                if c == "{":
                    depth += 1
                elif c == "}":
                    depth -= 1
                j += 1
            fields = split_fields(body[b + 1:j - 1])
            if len(fields) >= 5:
                line = text.count("\n", 0, start + b) + 1
                # title=字段2, detail=字段4
                rows.append((fields[2], line))
                rows.append((fields[4], line))
            b = j
            continue
        if body[b] == '"':
            _, b = _scan_string(body, b)
            continue
        b += 1
    return rows


def resolve_constants():
    """解析 tr(<常量>) 里的常量定义值。返回 {标识符: [变体]}。"""
    resolved = {}
    for path in (DEFS_H, TOOLBOX_H):
        text = read(path)
        for var in ("update_confirm_text", "kDebugNoticeText"):
            m = re.search(r"\b" + var + r"\b\s*=\s*", text)
            if m and var not in resolved:
                variants, _ = canonicalize_all(text, m.end())
                resolved[var] = variants
    return resolved


def main():
    stale = "--stale" in sys.argv
    table = parse_table()
    constants = resolve_constants()

    files = []
    for ext in (".cpp", ".js"):
        for root, _, names in os.walk(SOURCE):
            for name in names:
                if name.endswith(ext):
                    files.append(os.path.join(root, name))

    used = {}          # msgid -> [locations]
    unknown = []       # 无法静态判定的 tr(...)

    def add(msg, loc):
        used.setdefault(msg, []).append(loc)

    # 1) tr() 调用点
    for path in files:
        rel = os.path.relpath(path, ROOT)
        text = read(path)
        for arg, line in find_tr_args(text):
            if not arg:
                continue
            loc = f"{rel}:{line}"
            if arg[0] == '"':
                variants, _ = canonicalize_all(arg)
                for v in variants:
                    add(v, loc)
            elif arg in constants:
                for v in constants[arg]:
                    add(v, loc)
            elif "?" in arg:
                # 三元:取出其中所有字符串字面量分别当 msgid
                for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', arg):
                    variants, _ = canonicalize_all('"' + lit + '"')
                    for v in variants:
                        add(v, loc)
            else:
                unknown.append((loc, arg[:60]))

    # 2) toolbox_items[] 行定义
    for field, line in parse_toolbox_rows():
        if not field or field.startswith('"'):
            variants, _ = canonicalize_all(field)
            for v in variants:
                add(v, f"{os.path.basename(TOOLBOX_H)}:{line}")

    # 3) notify()/ui_notify() 格式串(notify 内部自动 tr)
    for path in files:
        rel = os.path.relpath(path, ROOT)
        text = read(path)
        for arg, line in find_notify_args(text):
            if not arg or arg[0] != '"':
                continue
            variants, _ = canonicalize_all(arg)
            for v in variants:
                if v == "%s" or any(ord(ch) > 127 for ch in v):
                    continue  # 纯占位符或已中文化的原文
                add(v, f"{rel}:{line}")

    gaps = sorted(m for m in used if m not in table and m not in IGNORE)
    stale_keys = sorted(k for k in table if k not in used)

    if gaps:
        print(f"❌ {len(gaps)} 个英文串缺翻译(翻译表无对应 msgid):\n")
        for m in gaps:
            print(f"  [{m}]")
            for loc in used[m]:
                print(f"      {loc}")
        print()
    else:
        print(f"✓ 无缺口:{len(used)} 个来源串全部命中翻译表({len(table)} 条)。")

    if unknown:
        print(f"\n⚠ {len(unknown)} 个 tr(...) 非字面量调用未自动判定(动态值,需人工确认):")
        for loc, snippet in unknown:
            print(f"  {loc}: tr({snippet}...)")

    if stale and stale_keys:
        print(f"\n⚠ 陈旧条目({len(stale_keys)} 个,翻译表有但已无来源引用):")
        for k in stale_keys:
            print(f"  {k!r}")

    sys.exit(1 if gaps else 0)


if __name__ == "__main__":
    main()
