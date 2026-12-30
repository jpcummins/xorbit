#!/usr/bin/env python3
# Thumb-2 constant/symbol propagation over linked xorbit-pi functions
# SPDX-License-Identifier: BSD-3-Clause
#
# A small forward abstract interpreter over `objdump -d` output, used to answer
# "which function pointer reaches this call?" and "can this function return
# success without passing this instruction?" from the linked image itself.
#
# Each register holds a set of possible values ("atoms"), or None for unknown:
#   int                 link-time constant
#   ("sp", off)         address in this function's frame (0 = SP at entry)
#   ("arg", name, off)  incoming argument r0..r3 / s0, s4.. (stack), plus off
#   ("ret", site)       return value of the call at `site`
#   ("load", addr)      32-bit value read from a constant non-flash address
#   ("nz",)             unknown but known to be non-zero
#
# States merge at joins, so results over-approximate every feasible path. An
# instruction the interpreter does not model discards all register knowledge;
# control flow it cannot follow raises FlowError. Neither can turn an unproven
# binding into an accepted one. Two assumptions are made: callees follow the Arm
# procedure call standard (AAPCS), and compiler-private spill slots (stack
# offsets below every address-taken local) are not written through pointers.

import re
import subprocess
from typing import NamedTuple

MAX_ATOMS = 16
MAX_STEPS = 400000
MASK = 0xFFFFFFFF
STOP = object()

GPRS = tuple(f"r{i}" for i in range(13)) + ("sp", "lr")
REG_ALIASES = {"sb": "r9", "sl": "r10", "fp": "r11", "ip": "r12"}
INVERSE = {"eq": "ne", "ne": "eq", "cs": "cc", "cc": "cs", "mi": "pl", "pl": "mi",
           "vs": "vc", "vc": "vs", "hi": "ls", "ls": "hi", "ge": "lt", "lt": "ge",
           "gt": "le", "le": "gt"}
NZ = ("nz",)

ALU = {"add", "sub", "rsb", "and", "orr", "eor", "bic", "lsl", "lsr", "asr", "mul"}
ONE_DEST = ALU | {"adc", "sbc", "orn", "ror", "rrx", "neg", "mla", "mls", "udiv", "sdiv", "ubfx",
                  "sbfx", "uxtb", "uxth", "sxtb", "sxth", "clz", "rev", "rev16", "rbit", "bfi",
                  "bfc", "mrs"}
TWO_DEST = {"umull", "smull", "umlal", "smlal"}
NO_EFFECT = {"nop", "dsb", "isb", "dmb", "sev", "wfe", "wfi", "cpsid", "cpsie", "mcr", "mcr2",
             "mcrr", "mcrr2", "cdp", "cdp2", "vpush", "vpop"}
FLAG_SETTERS = {"adds": "add", "subs": "sub", "rsbs": "rsb", "ands": "and", "orrs": "orr",
                "eors": "eor", "bics": "bic", "lsls": "lsl", "lsrs": "lsr", "asrs": "asr",
                "muls": "mul", "movs": "mov", "mvns": "mvn", "adcs": "adc", "sbcs": "sbc",
                "rors": "ror", "negs": "neg"}
LOADS = {"ldr": 4, "ldrb": 1, "ldrh": 2, "ldrsb": 1, "ldrsh": 2}
STORES = {"str": 4, "strb": 1, "strh": 2}


class FlowError(Exception):
    pass


class Insn(NamedTuple):
    addr: int
    size: int
    mnem: str
    ops: tuple
    cond: str

    @property
    def next(self) -> int:
        return self.addr + self.size


class Function(NamedTuple):
    name: str
    start: int
    end: int


class Call(NamedTuple):
    site: int
    target: object     # atom set of the callee address, or None
    regs: tuple        # r0..r3
    sp: int
    slots: dict

    def arg(self, index: int):
        """AAPCS argument `index` (32-bit arguments only)."""
        if index < 4:
            return self.regs[index]
        return _slot(self.slots, self.sp + 4 * (index - 4))

    @property
    def direct(self):
        """Callee address without the Thumb bit when it is one known constant."""
        value = only(self.target)
        return value & ~1 if isinstance(value, int) else None


class Flow(NamedTuple):
    calls: dict        # site -> Call
    loads: dict        # (site, index) -> (address atoms, width)
    stores: dict       # (site, index) -> (address atoms, value atoms, width)
    returns: dict      # site -> r0 atoms
    reached: frozenset


class _State:
    __slots__ = ("regs", "slots", "flags")

    def __init__(self, regs, slots, flags):
        self.regs, self.slots, self.flags = regs, slots, flags

    def copy(self):
        return _State(dict(self.regs), dict(self.slots), self.flags)

    def __eq__(self, other):
        return (self.regs, self.slots, self.flags) == (other.regs, other.slots, other.flags)

    def join(self, other):
        regs = {r: _union(v, other.regs[r]) for r, v in self.regs.items()}
        slots = {k: _union(_slot(self.slots, k), _slot(other.slots, k))
                 for k in self.slots.keys() | other.slots.keys()}
        return _State(regs, slots, self.flags if self.flags == other.flags else None)


def only(value):
    """The single atom of `value`, or None when unknown or ambiguous."""
    return next(iter(value)) if value is not None and len(value) == 1 else None


def maybe_zero(value) -> bool:
    if value is None:
        return True
    return any(a == 0 if isinstance(a, int) else a[0] not in ("nz", "sp") for a in value)


def describe(value) -> str:
    if value is None:
        return "<unknown>"
    return "{" + ", ".join(sorted(f"0x{a:08x}" if isinstance(a, int) else ":".join(map(str, a))
                                  for a in value)) + "}"


def _const(value: int):
    return frozenset((value & MASK,))


def _union(a, b):
    if a is None or b is None:
        return None
    merged = a | b
    return merged if len(merged) <= MAX_ATOMS else None


def _slot(slots, off):
    if off in slots:
        return slots[off]
    return frozenset((("arg", f"s{off}", 0),)) if off >= 0 else None


def _shift_atom(atom, delta):
    if isinstance(atom, int):
        return (atom + delta) & MASK
    if atom[0] == "sp":
        return ("sp", atom[1] + delta)
    if atom[0] == "arg":
        return ("arg", atom[1], atom[2] + delta)
    return None


def _signed(value: int) -> int:
    return value - (1 << 32) if value >> 31 else value


def _alu(op, a, b):
    if a is None or b is None or len(a) * len(b) > MAX_ATOMS * 4:
        return None
    out = set()
    for x in a:
        for y in b:
            if op == "add" and isinstance(y, int):
                r = _shift_atom(x, _signed(y))
            elif op == "add" and isinstance(x, int):
                r = _shift_atom(y, _signed(x))
            elif op == "sub" and isinstance(y, int):
                r = _shift_atom(x, -_signed(y))
            elif isinstance(x, int) and isinstance(y, int):
                shift = y & 0xFF
                r = {"rsb": lambda: y - x, "and": lambda: x & y, "orr": lambda: x | y,
                     "eor": lambda: x ^ y, "bic": lambda: x & ~y, "mul": lambda: x * y,
                     "lsl": lambda: x << shift, "lsr": lambda: x >> shift,
                     "asr": lambda: _signed(x) >> shift}[op]() & MASK
            else:
                return None
            if r is None:
                return None
            out.add(r)
    return frozenset(out) if len(out) <= MAX_ATOMS else None


def _compare(cond: str, a: int, b: int) -> bool:
    sa, sb = _signed(a), _signed(b)
    diff = (a - b) & MASK
    overflow = (sa - sb) != _signed(diff)
    return {"eq": a == b, "ne": a != b, "cs": a >= b, "cc": a < b, "hi": a > b, "ls": a <= b,
            "ge": sa >= sb, "lt": sa < sb, "gt": sa > sb, "le": sa <= sb,
            "mi": bool(diff >> 31), "pl": not diff >> 31,
            "vs": overflow, "vc": not overflow}[cond]


def _assume(state, cond):
    """State refined by `cond` holding, or None when it cannot hold."""
    if state.flags is None:
        return state
    exact, a, b, reg = state.flags
    rhs = only(b)
    if not isinstance(rhs, int) or (not exact and cond not in ("eq", "ne")):
        return state
    if a is None:
        limit = rhs if cond == "ls" else rhs - 1 if cond == "cc" else None
        if cond == "eq":
            refined = _const(rhs)
        elif cond == "ne" and rhs == 0:
            refined = frozenset((NZ,))
        elif limit is not None and 0 <= limit < MAX_ATOMS:
            refined = frozenset(range(limit + 1))
        else:
            return state
    else:
        kept = set()
        for atom in a:
            if isinstance(atom, int):
                if _compare(cond, atom, rhs):
                    kept.add(atom)
            elif cond == "eq":
                if rhs != 0 or maybe_zero(frozenset((atom,))):
                    kept.add(rhs)
            elif cond == "ne" and rhs == 0 and atom[0] in ("ret", "load"):
                kept.add(NZ)
            else:
                kept.add(atom)
        if not kept:
            return None
        refined = frozenset(kept)
    out = state.copy()
    if reg is not None:
        out.regs[reg] = refined
    atom = only(a)
    if isinstance(atom, tuple) and atom[0] == "ret":
        out.regs = {r: refined if v == a else v for r, v in out.regs.items()}
        out.slots = {k: refined if v == a else v for k, v in out.slots.items()}
    out.flags = (exact, refined, b, reg)
    return out


def _split_ops(text: str) -> tuple:
    ops, depth, cur = [], 0, ""
    for ch in text:
        depth += (ch in "[{") - (ch in "]}")
        if ch == "," and depth == 0:
            ops.append(cur.strip())
            cur = ""
        else:
            cur += ch
    return tuple(ops + [cur.strip()]) if cur.strip() else tuple(ops)


def _reg(text: str) -> str:
    return REG_ALIASES.get(text, text)


def _reg_list(text: str) -> list:
    regs = []
    for part in text.strip("{} ").split(","):
        lo, _, hi = part.strip().partition("-")
        if hi:
            regs += [f"{lo[0]}{i}" for i in range(int(lo[1:]), int(hi[1:]) + 1)]
        else:
            regs.append(_reg(lo))
    return regs


class Program:
    _LINE = re.compile(r"^\s*([0-9a-f]+):\t([0-9a-f ]+?)\s*\t(\S+)(?:\t(.*))?$")

    def __init__(self, elf, disasm: str):
        self.elf = elf
        self.insns = {}
        pending = []
        for line in disasm.splitlines():
            m = self._LINE.match(line)
            if not m or m.group(3).startswith("."):
                continue
            mnem = re.sub(r"\.[nw]$", "", m.group(3))
            ops = re.sub(r"\s*[@;<].*$", "", m.group(4) or "")
            cond = pending.pop(0) if pending else ""
            if cond:
                if not mnem.endswith(cond):
                    raise FlowError(f"0x{m.group(1)}: '{mnem}' does not match its IT condition '{cond}'")
                mnem = mnem[:-len(cond)]
            elif re.fullmatch(r"it[te]{0,3}", mnem):
                pending = [ops if c == "t" else INVERSE[ops] for c in mnem[1:]]
            addr = int(m.group(1), 16)
            self.insns[addr] = Insn(addr, len(m.group(2).replace(" ", "")) // 2, mnem,
                                    _split_ops(ops), cond)

        funcs = {}
        for sym in elf.symbols:
            if sym.is_func and sym.defined:
                best = funcs.get(sym.addr)
                if best is None or (sym.size, sym.name) > (best.size, best.name):
                    funcs[sym.addr] = sym
        starts = sorted(funcs) + [MASK]
        self.functions = {
            a: Function(funcs[a].name, a, a + funcs[a].size if funcs[a].size else starts[i + 1])
            for i, a in enumerate(starts[:-1])}

    @classmethod
    def from_file(cls, elf, path: str, objdump: str = "arm-none-eabi-objdump"):
        return cls(elf, subprocess.check_output([objdump, "-d", path], text=True))

    def function_at(self, addr: int):
        fn = self.functions.get(addr & ~1)
        if fn is None:
            raise FlowError(f"no function symbol at 0x{addr:08x}")
        return fn

    def containing(self, addr: int):
        for fn in self.functions.values():
            if fn.start <= addr < fn.end:
                return fn
        return None

    def direct_branches(self):
        """Every (site, target) of a direct call or branch leaving its function."""
        for insn in self.insns.values():
            if insn.mnem in ("bl", "blx", "b") or (insn.mnem[:1] == "b" and insn.mnem[1:] in INVERSE):
                if re.fullmatch(r"[0-9a-f]+", insn.ops[0]) and insn.ops[0] not in REG_ALIASES:
                    target = int(insn.ops[0], 16)
                    if target in self.functions:
                        yield insn.addr, target

    def analyze(self, fn: Function, on_call=None, stop_sites=frozenset()) -> Flow:
        """Run `fn` to a fixpoint.

        on_call(Call) may return STOP (path ends), an atom set for r0, or None.
        Paths also end on reaching any address in stop_sites.
        """
        run = _Run(self, fn, on_call, stop_sites)
        while True:
            escape = run.escape
            flow = run.execute()
            if run.escape == escape:
                return flow


class _Run:
    def __init__(self, program, fn, on_call, stop_sites):
        self.p, self.fn, self.on_call, self.stop_sites = program, fn, on_call, stop_sites
        self.escape = 0  # lowest frame offset whose address has been taken

    def execute(self) -> Flow:
        self.calls, self.loads, self.stores, self.returns = {}, {}, {}, {}
        regs = {r: None for r in GPRS}
        for i in range(4):
            regs[f"r{i}"] = frozenset((("arg", f"r{i}", 0),))
        regs["sp"] = frozenset((("sp", 0),))
        states = {self.fn.start: _State(regs, {}, None)}
        work = [self.fn.start]
        steps = 0
        while work:
            addr = work.pop()
            steps += 1
            if steps > MAX_STEPS:
                raise FlowError(f"{self.fn.name}: analysis did not converge")
            if addr in self.stop_sites:
                continue
            for succ, state in self._flow(addr, states[addr].copy()):
                old = states.get(succ)
                new = state if old is None else old.join(state)
                if old is None or new != old:
                    states[succ] = new
                    if succ not in work:
                        work.append(succ)
        return Flow(self.calls, self.loads, self.stores, self.returns, frozenset(states))

    def _leaves(self, addr) -> bool:
        """True when addr is another function's entry (a tail call)."""
        return addr != self.fn.start and addr in self.p.functions

    def _fetch(self, addr):
        insn = self.p.insns.get(addr)
        if insn is None:
            raise FlowError(f"{self.fn.name}: control flow reaches non-code at 0x{addr:08x}")
        return insn

    def _flow(self, addr, state):
        if self._leaves(addr):
            yield from self._tail_call(addr, _const(addr | 1), state)
            return
        insn = self._fetch(addr)
        if insn.cond:
            raise FlowError(f"{self.fn.name}: branch into IT block at 0x{addr:08x}")
        if insn.mnem[:2] != "it":
            yield from self._step(insn, state)
            return
        block, pos = [], insn.next
        for _ in insn.mnem[1:]:
            block.append(self._fetch(pos))
            pos = block[-1].next
        for holds in (insn.ops[0], INVERSE[insn.ops[0]]):
            current = _assume(state.copy(), holds)
            for i, sub in enumerate(block):
                if current is None:
                    break
                if sub.cond != holds:
                    continue
                flags, fallthrough = current.flags, None
                for succ, nxt in self._step(sub, current):
                    if succ == sub.next:
                        fallthrough = nxt
                    else:
                        yield succ, nxt
                current = fallthrough
                if current is not None and current.flags != flags and any(
                        b.cond for b in block[i + 1:]) and sub.mnem in ("cmp", "cmn", "tst", "teq"):
                    raise FlowError(f"{self.fn.name}: flags change inside IT block at 0x{sub.addr:08x}")
            if current is not None:
                yield pos, current

    # -- operand helpers ----------------------------------------------------

    def _get(self, st, text, insn):
        if text.startswith("#"):
            return _const(int(text[1:], 0))
        if text == "pc":
            return _const((insn.addr + 4) & ~3)
        return st.regs.get(_reg(text))

    def _set(self, st, reg, value):
        reg = _reg(reg)
        if reg not in GPRS:
            raise FlowError(f"{self.fn.name}: unsupported destination register '{reg}'")
        st.regs[reg] = value
        if reg != "sp" and value is not None:
            for atom in value:
                if isinstance(atom, tuple) and atom[0] == "sp":
                    self.escape = min(self.escape, atom[1])
        if st.flags is not None and st.flags[3] == reg:
            st.flags = st.flags[:3] + (None,)

    def _sp(self, st) -> int:
        atom = only(st.regs["sp"])
        if not isinstance(atom, tuple) or atom[0] != "sp":
            raise FlowError(f"{self.fn.name}: stack pointer is not statically known")
        return atom[1]

    def _operand2(self, st, ops, insn):
        value = self._get(st, ops[0], insn)
        if len(ops) > 1:
            shift = ops[1].split()
            if len(shift) != 2 or shift[0] not in ALU:
                return None
            value = _alu(shift[0], value, self._get(st, shift[1], insn))
        return value

    def _clobber_escaped(self, st):
        for off in list(st.slots):
            if self.escape <= off < 0:
                st.slots[off] = None

    def _address(self, st, ops, insn):
        """Effective address for [base, offset] forms, applying write-back."""
        m = re.fullmatch(r"\[([^\]]*)\](!?)", ops[0])
        if not m:
            raise FlowError(f"{self.fn.name}: unsupported address '{ops[0]}' at 0x{insn.addr:08x}")
        inner = _split_ops(m.group(1))
        base = self._get(st, inner[0], insn)
        addr = base
        if len(inner) > 1:
            addr = _alu("add", base, self._operand2(st, inner[1:], insn))
        if m.group(2):
            self._set(st, inner[0], addr)
        if len(ops) > 1:
            self._set(st, inner[0], _alu("add", base, self._get(st, ops[1], insn)))
        return addr

    def _load(self, st, insn, index, addr, width, signed=False):
        self.loads[(insn.addr, index)] = (addr, width)
        if addr is None:
            return None
        out = set()
        for atom in addr:
            value = None
            if isinstance(atom, int):
                raw = self.p.elf.read_const(atom, width)
                if raw is not None and not signed:
                    value = {int.from_bytes(raw, "little")}
                elif raw is None and width == 4:
                    value = {("load", atom)}
            elif atom[0] == "sp" and width == 4:
                value = _slot(st.slots, atom[1])
            if value is None:
                return None
            out |= value
        return frozenset(out) if len(out) <= MAX_ATOMS else None

    def _store(self, st, insn, index, addr, value, width):
        self.stores[(insn.addr, index)] = (addr, value, width)
        atom = only(addr)
        if isinstance(atom, tuple) and atom[0] == "sp":
            base = atom[1] & ~3
            exact = width == 4 and base == atom[1]
            st.slots[base] = value if exact else None
            if not exact and width == 4:
                st.slots[base + 4] = None
        elif addr is None or any(isinstance(a, tuple) and a[0] in ("sp", "nz", "ret", "load")
                                 for a in addr):
            self._clobber_escaped(st)

    # -- calls --------------------------------------------------------------

    def _call(self, st, insn_addr, target):
        call = Call(insn_addr, target, tuple(st.regs[f"r{i}"] for i in range(4)),
                    self._sp(st), dict(st.slots))
        self.calls[insn_addr] = call
        result = self.on_call(call) if self.on_call else None
        if result is STOP:
            return False
        stale = ("ret", insn_addr)
        for table in (st.regs, st.slots):
            for key, value in table.items():
                if value is not None and stale in value:
                    table[key] = None
        for reg in ("r1", "r2", "r3", "r12", "lr"):
            st.regs[reg] = None
        st.regs["r0"] = result if result is not None else frozenset((stale,))
        st.flags = None
        self._clobber_escaped(st)
        return True

    def _tail_call(self, site, target, st):
        if self._call(st, site, target):
            self.returns[site] = st.regs["r0"]
        return ()

    # -- instruction semantics ----------------------------------------------

    def _step(self, insn, st):
        mnem, ops = insn.mnem, insn.ops

        if mnem == "bl" or (mnem == "blx" and _reg(ops[0]) in GPRS):
            target = (st.regs[_reg(ops[0])] if mnem == "blx" else _const(int(ops[0], 16) | 1))
            return [(insn.next, st)] if self._call(st, insn.addr, target) else []
        if mnem == "b":
            return self._goto(insn, int(ops[0], 16), st)
        if mnem[:1] == "b" and mnem[1:] in INVERSE:
            out = []
            taken = _assume(st.copy(), mnem[1:])
            if taken is not None:
                out += self._goto(insn, int(ops[0], 16), taken)
            fallthrough = _assume(st.copy(), INVERSE[mnem[1:]])
            if fallthrough is not None:
                out.append((insn.next, fallthrough))
            return out
        if mnem in ("cbz", "cbnz"):
            reg, saved, out = _reg(ops[0]), st.flags, []
            for cond, dest in ((("eq", "ne")[mnem == "cbnz"], int(ops[1], 16)),
                               (("ne", "eq")[mnem == "cbnz"], insn.next)):
                probe = st.copy()
                probe.flags = (True, st.regs[reg], _const(0), reg)
                probe = _assume(probe, cond)
                if probe is not None:
                    probe.flags = saved
                    out.append((dest, probe))
            return out
        if mnem == "bx":
            if _reg(ops[0]) == "lr":
                self.returns[insn.addr] = st.regs["r0"]
                return []
            return list(self._tail_call(insn.addr, st.regs[_reg(ops[0])], st))
        if mnem in ("tbb", "tbh"):
            return self._table_branch(insn, st)
        if mnem in ("bkpt", "udf") or (mnem == "cdp" and ops[0] in ("7", "p7")):
            return []  # breakpoint, undefined instruction, or rcp_panic()

        if mnem in ("push", "pop", "stmdb", "ldmia", "stmia", "ldmdb"):
            return self._multiple(insn, st)
        if mnem in ("vpush", "vpop"):
            regs = _reg_list(ops[0])
            size = sum(8 if r[0] == "d" else 4 for r in regs)
            st.regs["sp"] = frozenset((("sp", self._sp(st) + (size if mnem == "vpop" else -size)),))
            return [(insn.next, st)]

        if mnem in LOADS:
            addr = self._address(st, ops[1:], insn)
            value = self._load(st, insn, 0, addr, LOADS[mnem], signed="s" in mnem)
            if ops[0] == "pc":
                self.returns[insn.addr] = st.regs["r0"]
                if not ops[1].startswith("[sp"):
                    raise FlowError(f"{self.fn.name}: computed jump at 0x{insn.addr:08x}")
                return []
            self._set(st, ops[0], value)
        elif mnem == "ldrd":
            addr = self._address(st, ops[2:], insn)
            pair = [self._load(st, insn, i, _alu("add", addr, _const(4 * i)), 4) for i in range(2)]
            self._set(st, ops[0], pair[0])
            self._set(st, ops[1], pair[1])
        elif mnem in STORES:
            value = self._get(st, ops[0], insn)
            self._store(st, insn, 0, self._address(st, ops[1:], insn), value, STORES[mnem])
        elif mnem == "strd":
            values = [self._get(st, ops[i], insn) for i in range(2)]
            addr = self._address(st, ops[2:], insn)
            for i in range(2):
                self._store(st, insn, i, _alu("add", addr, _const(4 * i)), values[i], 4)
        elif mnem in ("cmp", "cmn", "tst", "teq"):
            a, b = self._get(st, ops[0], insn), self._operand2(st, ops[1:], insn)
            reg = _reg(ops[0])
            if mnem == "cmp":
                st.flags = (True, a, b, reg)
            elif mnem == "cmn":
                st.flags = (False, a, _alu("rsb", b, _const(0)), reg)
            else:
                st.flags = (False, _alu("and" if mnem == "tst" else "eor", a, b), _const(0), None)
        elif mnem in NO_EFFECT:
            pass
        elif mnem in ("mrc", "mrc2"):
            if _reg(ops[2]) in GPRS:
                self._set(st, ops[2], None)
            else:
                st.flags = None
        elif mnem in ("mrrc", "mrrc2"):
            self._set(st, ops[2], None)
            self._set(st, ops[3], None)
        else:
            self._data(insn, st)
        return [(insn.next, st)]

    def _data(self, insn, st):
        ops = insn.ops
        base = FLAG_SETTERS.get(insn.mnem, insn.mnem)
        base = {"movw": "mov", "addw": "add", "subw": "sub"}.get(base, base)
        if base == "mov":
            value = self._operand2(st, ops[1:], insn)
        elif base == "mvn":
            value = _alu("eor", self._operand2(st, ops[1:], insn), _const(MASK))
        elif base == "movt":
            low = _alu("and", self._get(st, ops[0], insn), _const(0xFFFF))
            value = _alu("orr", low, _const(int(ops[1][1:], 0) << 16))
        elif base in ALU:
            if len(ops) == 2 or (len(ops) == 3 and " " in ops[2]):
                ops = (ops[0],) + ops
            value = _alu(base, self._get(st, ops[1], insn), self._operand2(st, ops[2:], insn))
        elif base in ONE_DEST:
            value = None
        elif base in TWO_DEST:
            self._set(st, ops[1], None)
            value = None
        else:
            if any("sp" in re.split(r"\W+", op) and "!" in op for op in ops):
                raise FlowError(f"{self.fn.name}: unmodelled stack update '{insn.mnem}' at 0x{insn.addr:08x}")
            for reg in GPRS:
                if reg != "sp":
                    st.regs[reg] = None
            st.flags = None
            self._clobber_escaped(st)
            return
        self._set(st, ops[0], value)
        if insn.mnem in FLAG_SETTERS:
            st.flags = (False, value, _const(0), _reg(ops[0]))

    def _goto(self, insn, target, st):
        if self._leaves(target):
            return list(self._tail_call(insn.addr, _const(target | 1), st))
        return [(target, st)]

    def _table_branch(self, insn, st):
        m = re.fullmatch(r"\[pc, (\w+)(?:, lsl #1)?\]", insn.ops[0])
        index = st.regs[_reg(m.group(1))] if m else None
        if index is None or not all(isinstance(i, int) for i in index):
            raise FlowError(f"{self.fn.name}: unbounded jump table at 0x{insn.addr:08x}")
        width = 1 if insn.mnem == "tbb" else 2
        out = []
        for i in sorted(index):
            raw = self.p.elf.read_const(insn.next + i * width, width)
            if raw is None:
                raise FlowError(f"{self.fn.name}: jump table index {i} out of range at 0x{insn.addr:08x}")
            branch = st.copy()
            self._set(branch, m.group(1), _const(i))
            out.append((insn.next + 2 * int.from_bytes(raw, "little"), branch))
        return out

    def _multiple(self, insn, st):
        mnem, ops = insn.mnem, insn.ops
        if mnem in ("push", "pop"):
            mnem, ops = {"push": "stmdb", "pop": "ldmia"}[mnem], ("sp!", ops[0])
        base, writeback = _reg(ops[0].rstrip("!")), ops[0].endswith("!")
        regs = _reg_list(ops[1])
        size = 4 * len(regs)
        start = st.regs[base]
        if mnem.endswith("db"):
            start = _alu("sub", start, _const(size))
        end = start if mnem.endswith("db") else _alu("add", start, _const(size))
        returns = False
        if mnem.startswith("st"):
            for i, reg in enumerate(regs):
                self._store(st, insn, i, _alu("add", start, _const(4 * i)), st.regs[reg], 4)
        else:
            values = [self._load(st, insn, i, _alu("add", start, _const(4 * i)), 4)
                      for i in range(len(regs))]
            for reg, value in zip(regs, values):
                if reg == "pc":
                    returns = True
                else:
                    self._set(st, reg, value)
        if writeback and (mnem.startswith("st") or base not in regs):
            self._set(st, base, end)
        if returns:
            if base != "sp":
                raise FlowError(f"{self.fn.name}: computed jump at 0x{insn.addr:08x}")
            self.returns[insn.addr] = st.regs["r0"]
            return []
        return [(insn.next, st)]
