"""Inspect BO1's loaded UI menus through the test pipe (bo1zm, front end loaded).

  py -I menu_probe.py list <any menuDef address>      walk the menu array both ways, print index/address/name/items
  py -I menu_probe.py items <menu name>               print the menu's items (name, type, dvar, text)

Layout (360 TU11, see docs/menus-research.md): menuDef 424 bytes in a static array, name +0, itemCount +188,
items +416; itemDef 280 bytes: name +0, type +176, dvar +188, typeData +204 (textDef*), parent +208.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bo1ctl import Ctl  # noqa: E402

MENU_SIZE = 0x1A8


class Mem:
    def __init__(self):
        self.c = Ctl(pads=1)

    def read(self, addr, n):
        out = bytearray()
        while n > 0:
            k = min(n, 1024)
            r = self.c.cmd(f"peek {addr:X} {k}")
            if r.startswith("error"):
                raise ValueError(r)
            hexes = "".join(part.split(":", 1)[1] for part in r.split("|") if ":" in part).replace(" ", "")
            out += bytes.fromhex(hexes)
            addr += k
            n -= k
        return bytes(out)

    def u32(self, addr):
        return int.from_bytes(self.read(addr, 4), "big")

    def cstr(self, addr, n=64):
        if not addr:
            return ""
        try:
            b = self.read(addr, n)
        except ValueError:
            return "?"
        b = b.split(b"\0", 1)[0]
        return b.decode("latin-1") if all(32 <= x < 127 for x in b) else "?"


def menu_name(m, addr):
    try:
        p = m.u32(addr)
    except ValueError:
        return None
    if not (0x80000000 <= p < 0xC0000000):
        return None
    s = m.cstr(p)
    return s if s and s != "?" else None


def cmd_list(m, start):
    first = start
    while menu_name(m, first - MENU_SIZE):
        first -= MENU_SIZE
    addr, i = first, 0
    while True:
        name = menu_name(m, addr)
        if not name:
            break
        print(f"{i:3} {addr:08X} items={m.u32(addr + 188):3} {name}")
        addr += MENU_SIZE
        i += 1
    print(f"array {first:08X}, {i} menus, next slot {addr:08X}: {m.read(addr, 16).hex()}")


def find_menu(m, name):
    if all(ch in "0123456789ABCDEFabcdef" for ch in name) and len(name) == 8:
        return int(name, 16)  # an address
    hits = [h for h in m.c.cmd("find " + name).split() if h != "none"]
    for h in hits:
        a = int(h, 16)
        if m.cstr(a) != name:
            continue
        for p in m.c.cmd(f"findptr {a:X}").split():
            if p == "none":
                continue
            pa = int(p, 16)
            if 0x82000000 <= pa < 0x84000000 and m.u32(pa + 12) == 0x44200000:  # rect.w = 640
                return pa
    return None


def cmd_items(m, name):
    menu = find_menu(m, name)
    if not menu:
        print("not found")
        return
    count, items = m.u32(menu + 188), m.u32(menu + 416)
    print(f"menu {name} at {menu:08X}, {count} items at {items:08X}")
    for i in range(count):
        it = m.u32(items + 4 * i)
        typ, dvar, td = m.u32(it + 176), m.u32(it + 188), m.u32(it + 204)
        text = ""
        if td:
            # textDef (360): text +128, textExp +132 (ExpressionStatement: rpn entries {type, dataType, value})
            t = m.u32(td + 128)
            if t:
                text = m.cstr(t, 80)
            te = m.u32(td + 132)
            if te:
                n, rpn = m.u32(te + 8), m.u32(te + 12)
                for k in range(min(n, 8)):
                    ty, dt, v = m.u32(rpn + 12 * k), m.u32(rpn + 12 * k + 4), m.u32(rpn + 12 * k + 8)
                    if ty == 0 and dt == 2:
                        text += f" exp:{m.cstr(v, 80)!r}@{rpn + 12 * k + 8:08X}"
        print(f"{i:2} {it:08X} type={typ:2} dvar={m.cstr(dvar, 40) if dvar else '-':24} name={m.cstr(m.u32(it)):20} {text}")


def dump_expr(m, addr, label):
    fn, line, n, rpn = (m.u32(addr + 4 * k) for k in range(4))
    if not n:
        return
    print(f"    {label}: {m.cstr(fn)}:{line} rpn x{n} at {rpn:08X}: {m.read(rpn, min(n * 12, 96)).hex(' ', 4)}")


def dump_handlers(m, head, label):
    # GenericEventHandler {name, eventScript, next}; GenericEventScript {prereq, condition[16], type, fireOnTrue, action, ...}
    h = head
    while h:
        name, script, nxt = m.u32(h), m.u32(h + 4), m.u32(h + 8)
        print(f"    {label} handler {m.cstr(name)!r} at {h:08X}")
        s = script
        while s:
            raw = m.read(s, 48)
            words = [int.from_bytes(raw[i:i + 4], "big") for i in range(0, 48, 4)]
            action = m.cstr(words[7], 400) if words[7] else ""
            print(f"      script {s:08X}: {' '.join(f'{w:08X}' for w in words)}")
            if words[3]:
                dump_expr(m, s + 4, "condition")
            if action:
                print(f"        action: {action}")
            s = words[10]  # next (PC offset 40)
            if s and not (0xA0000000 <= s < 0xC0000000):
                break
        h = nxt


def cmd_item(m, addr):
    it = addr
    print(f"item {it:08X} name={m.cstr(m.u32(it))!r} rect={m.read(it + 4, 24).hex(' ', 4)}")
    print(f"  type={m.u32(it + 176)} dataType={m.u32(it + 180)} dvar={m.cstr(m.u32(it + 188))!r} "
          f"dvarTest={m.cstr(m.u32(it + 192))!r} enableDvar={m.cstr(m.u32(it + 196))!r} parent={m.u32(it + 208):08X}")
    dump_expr(m, it + 216, "visibleExp")
    dump_handlers(m, m.u32(it + 268), "onEvent")
    td = m.u32(it + 204)
    if td:
        raw = m.read(td, 140)
        print(f"  textDef {td:08X}: {raw.hex(' ', 4)}")
        print(f"    text={m.cstr(m.u32(td + 128))!r} textExp={m.u32(td + 132):08X} typeData={m.u32(td + 136):08X}")
        if m.u32(td + 132):
            dump_expr(m, m.u32(td + 132), "textExp")
        fd = m.u32(td + 136)
        if fd and m.u32(it + 176) in (10, 3, 11):
            f = m.read(fd, 24)
            print(f"  focusDef {fd:08X}: {f.hex(' ', 4)}")
            for k, nm in enumerate(("mouseEnterText", "mouseExitText", "mouseEnter", "mouseExit")):
                p = int.from_bytes(f[k * 4:k * 4 + 4], "big")
                if p:
                    print(f"    {nm}: {m.cstr(p, 300)!r}")
            onkey = int.from_bytes(f[16:20], "big")
            k = onkey
            while k:
                key, script, nxt = m.u32(k), m.u32(k + 4), m.u32(k + 8)
                print(f"    onKey {key}:")
                dump_handlers_script(m, script)
                k = nxt
            md = int.from_bytes(f[20:24], "big")
            if md and m.u32(it + 176) == 10:
                count, strdef = m.u32(md + 384), m.u32(md + 392)
                print(f"  multiDef {md:08X}: count={count} actionOnEnter={m.u32(md + 388)} strDef={strdef}")
                for i in range(count):
                    lst = m.cstr(m.u32(md + 4 * i))
                    st = m.cstr(m.u32(md + 128 + 4 * i))
                    val = m.read(md + 256 + 4 * i, 4).hex()
                    print(f"    [{i}] list={lst!r} str={st!r} value={val}")


def dump_handlers_script(m, s):
    while s:
        raw = m.read(s, 48)
        words = [int.from_bytes(raw[i:i + 4], "big") for i in range(0, 48, 4)]
        print(f"      script {s:08X}: {' '.join(f'{w:08X}' for w in words)}")
        for w in words:
            if 0xA0000000 <= w < 0xC0000000:
                t = m.cstr(w, 300)
                if t and t != "?":
                    print(f"        text: {t}")
        s = words[10]
        if s and not (0xA0000000 <= s < 0xC0000000):
            break


def cmd_scan(m, name):
    # every pool slot (TU11 anchor 8288CF68, stride 0x1A8) whose menu name is `name`
    anchor = 0x8288CF68
    for k in range(-600, 601):
        a = anchor + k * MENU_SIZE
        try:
            raw = m.read(a, 4)
        except ValueError:
            continue
        p = int.from_bytes(raw, "big")
        if 0x80000000 <= p < 0xC0000000 and (name == "*" or m.cstr(p) == name):
            n = m.cstr(p)
            if n and n != "?":
                print(f"slot {k:4} {a:08X} items={m.u32(a + 188)} at {m.u32(a + 416):08X} {n}")


def main(argv):
    m = Mem()
    if argv[0] == "scan":
        cmd_scan(m, argv[1])
        return
    if argv[0] == "list":
        cmd_list(m, int(argv[1], 16))
    elif argv[0] == "items":
        cmd_items(m, argv[1])
    elif argv[0] == "item":
        cmd_item(m, int(argv[1], 16))
    elif argv[0] == "menu":  # a menu's own event handlers (onOpen, onClose, onESC, ...) and key handlers
        a = int(argv[1], 16)
        dump_handlers(m, m.u32(a + 292), "menu")
        k = m.u32(a + 296)
        while k:
            print(f"  onKey {m.u32(k)}:")
            dump_handlers_script(m, m.u32(k + 4))
            k = m.u32(k + 8)


if __name__ == "__main__":
    main(sys.argv[1:])
