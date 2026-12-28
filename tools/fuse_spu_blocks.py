#!/usr/bin/env python3
"""Fuse the basic blocks of a lifted SPU image into whole host functions.

spu_lifter.py emits one C function per SPU basic block. Every block-to-block
branch stores the target in g_spu_trampoline_fn, returns, and is re-entered by
SPU_DRAIN through two out-of-line hooks; every SPU register lives in memory.
This tool reads such a spu_recomp.c and writes a second source file in which

  * blocks connected by direct branches share one C function and use `goto`;
  * SPU registers are __m128i locals (spu_helpers_simd.h), loaded on entry and
    after calls, and stored before calls and exits, only where data flow needs it.

Entry points are call targets, blocks nothing branches to directly, and block
addresses found as data words in the image (jump tables, --image). They are
registered for indirect branches; every other block address keeps its original
function, so any computed branch still works. The original source is not changed.

  fuse_spu_blocks.py spu_recomp.c -o spu_fused.c [--image job.bin]

Not reproduced: the per-transfer hooks of SPU_DRAIN (lockstep gate, transfer
traces) and SPU interrupts. Images that enable SPU events are refused.
"""
import argparse
import re
import struct
import sys

ALL = (1 << 128) - 1
FUNC = re.compile(r'^void (\w+?)_func_([0-9A-F]{8})\(spu_context\* ctx\) \{$')
GPR = re.compile(r'ctx->gpr\[(\d+)\]')
XFER = r'\{ ctx->pc = (0x[0-9A-F]+); g_spu_trampoline_fn = \w+_func_([0-9A-F]{8}); return; \}'
R_XFER = re.compile(r'^' + XFER + r'$')
R_CXFER = re.compile(r'^if \((.*)\) ' + XFER + r'$')
R_GOTO = re.compile(r'^goto (loc_\w+);$')
R_CGOTO = re.compile(r'^if \((.*)\) goto (loc_\w+);$')
R_LABEL = re.compile(r'^(loc_\w+):;?$')
R_DEF = re.compile(r'^ctx->gpr\[(\d+)\] = (.*);$')
R_LINK = re.compile(r'^(ctx->gpr\[\d+\] = spu_link\(0x[0-9A-F]+\);) (\{.*\}|ctx->status = .*return;)$')
R_CALL = re.compile(r'^\{ int32_t _si = \(int32_t\)ctx->image_id; (ctx->pc = .*?; )?ctx->host_depth\+\+; '
                    r'(?:\w+_func_([0-9A-F]{8})|spu_indirect_branch)\(ctx\); SPU_DRAIN\(ctx\); '
                    r'ctx->host_depth--; spu_img_restore\(ctx, _si\); \}$')
R_CEXIT = re.compile(r'^if \((.*?)\) \{ (.*(?:return;|SPU_RET\(ctx\);)) \}$')
R_LSW = re.compile(r'^spu_ls_write128\(')
R_WRCH = re.compile(r'^spu_wrch\(ctx, (\w+), ctx->gpr\[(\d+)\]\);$')
CHAN = ('spu_rdch(', 'spu_rchcnt(')


def regs(text):
    m = 0
    for r in GPR.findall(text):
        m |= 1 << int(r)
    return m


def bits(m):
    while m:
        low = m & -m
        yield low.bit_length() - 1
        m ^= low


def conv(text):
    """Rewrite a value expression from ctx->gpr[] / spu_* to locals / sv_*."""
    text = re.sub(r'ctx->gpr\[(\d+)\]\._u32\[(\d)\]', r'SV_U32(r\1, \2)', text)
    text = re.sub(r'ctx->gpr\[(\d+)\]\._u16\[(\d)\]', r'SV_U16(r\1, \2)', text)
    if re.search(r'ctx->gpr\[\d+\]\._', text):
        raise ValueError('unhandled lane access: ' + text)
    return re.sub(r'\bspu_(?=[a-z])', 'sv_', GPR.sub(r'r\1', text))


class Stmt:
    __slots__ = ('kind', 'text', 'use', 'defs', 'cond', 'target', 'succ', 'dirty', 'live', 'store', 'pre', 'fn')

    def __init__(self, kind, text='', use=0, defs=0, cond=None, target=None):
        self.kind, self.text, self.use, self.defs = kind, text, use, defs
        self.cond, self.target = cond, target
        self.succ, self.pre = [], []
        self.dirty = self.live = self.store = 0
        self.fn = 0


def parse_stmt(line, fn, known):
    if line.startswith('/*') or line == ';' or not line:
        return [Stmt('nop', line if line.startswith('/* TODO') else '')]
    m = R_LABEL.match(line)
    if m:
        return [Stmt('label', target=(fn, m[1]))]
    m = R_LINK.match(line)
    if m:
        return parse_stmt(m[1], fn, known) + parse_stmt(m[2], fn, known)
    m = R_XFER.match(line)
    if m:
        return [Stmt('goto', target=int(m[2], 16))]
    m = R_CXFER.match(line)
    if m:
        return [Stmt('cgoto', cond=conv(m[1]), use=regs(m[1]), target=int(m[3], 16))]
    m = R_GOTO.match(line)
    if m:
        return [Stmt('goto', target=(fn, m[1]))]
    m = R_CGOTO.match(line)
    if m:
        return [Stmt('cgoto', cond=conv(m[1]), use=regs(m[1]), target=(fn, m[2]))]
    m = R_CALL.match(line)
    if m:
        return [Stmt('call', text=m[1] or '', use=regs(m[1] or ''), target=int(m[2], 16) if m[2] else None)]
    m = R_WRCH.match(line)
    if m:
        return [Stmt('plain', f'spu_wrch(ctx, {m[1]}, sv_to(r{m[2]}));', use=1 << int(m[2]))]
    if line == 'spu_arch_fence();':
        return [Stmt('plain', line)]
    if R_LSW.match(line):
        return [Stmt('plain', conv(line), use=regs(line))]
    m = R_CEXIT.match(line)
    if m:
        return [Stmt('exit', m[2], use=regs(line), cond=conv(m[1]))]
    if line.endswith('return;') or line == 'SPU_RET(ctx);':
        return [Stmt('exit', line, use=regs(line))]
    m = R_DEF.match(line)
    if m:
        d, e = int(m[1]), m[2]
        if e.startswith('spu_rdch('):
            text = f'r{d} = sv_from({e});'
        elif e.startswith('spu_pref_u32(spu_rchcnt('):
            text = f'r{d} = sv_pref_u32({e[len("spu_pref_u32("):]};'
        elif any(c in e for c in CHAN):
            raise ValueError('unhandled channel read: ' + line)
        else:
            text = f'r{d} = {conv(e)};'
        return [Stmt('plain', text, use=regs(e), defs=1 << d)]
    raise ValueError('unhandled statement: ' + line)


def parse(path):
    funcs, prefix, cur, depth = {}, None, None, 0
    for raw in open(path):
        line = raw.strip()
        if cur is None:
            m = FUNC.match(raw.rstrip('\n'))
            if m:
                prefix, cur = m[1], int(m[2], 16)
                funcs[cur] = []
        elif raw.startswith('}'):
            cur = None
        elif line:
            funcs[cur].append(line)
    return prefix, funcs


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('source')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('--image', help='raw image: block addresses stored in it become entry points')
    a = ap.parse_args()
    src = open(a.source).read()
    if 'SPU_WrEventMask' in src or 'WrSRR0' in src:
        sys.exit(f'{a.source}: enables SPU events; interrupts are checked per transfer, not fused')
    prefix, funcs = parse(a.source)

    code = {fn: [] for fn in funcs}
    for fn, lines in funcs.items():
        for ln in lines:
            code[fn] += parse_stmt(ln, fn, funcs)
        last = code[fn][-1] if code[fn] else None
        # The lifted C function would simply return here, with no transfer pending.
        if last is None or last.kind not in ('goto', 'exit') or last.cond is not None:
            code[fn].append(Stmt('exit', 'return;'))
        for s in code[fn]:
            s.fn = fn

    head = {fn: ss[0] for fn, ss in code.items()}
    labels = {s.target: s for ss in code.values() for s in ss if s.kind == 'label'}
    resolve = lambda t: labels[t] if isinstance(t, tuple) else head[t]
    for ss in code.values():
        for i, s in enumerate(ss):
            if s.kind in ('goto', 'cgoto'):
                s.succ.append(resolve(s.target))
            if s.kind != 'goto' and not (s.kind == 'exit' and s.cond is None):
                s.succ.append(ss[i + 1])
            for t in s.succ:
                t.pre.append(s)

    # Entry points.
    called = {s.target for ss in code.values() for s in ss if s.kind == 'call' and s.target is not None}
    entries = {fn for fn in funcs if fn in called or not head[fn].pre} | {min(funcs)}
    if a.image:
        blob = open(a.image, 'rb').read()
        blob = blob[:len(blob) & ~3]
        entries |= {w for w, in struct.iter_unpack('>I', blob) if w in funcs and w}

    # Groups: weakly connected components of the branch graph.
    parent = {fn: fn for fn in funcs}

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    for ss in code.values():
        for s in ss:
            for t in s.succ:
                parent[find(s.fn)] = find(t.fn)
    groups = {}
    for fn in sorted(funcs):
        groups.setdefault(find(fn), []).append(fn)

    # What a call may read or write in ctx->gpr, transitively.
    reach = {}
    for e in entries:
        seen, work, rw, calls = set(), [head[e]], [0, 0], set()
        while work:
            s = work.pop()
            if id(s) in seen:
                continue
            seen.add(id(s))
            rw[0] |= s.use | s.defs
            rw[1] |= s.defs
            if s.kind == 'call':
                calls.add(s.target)
            if s.kind == 'exit':
                rw[0] |= 1                       # SPU_RET reads the link register
                if 'spu_indirect_branch' in s.text:
                    calls.add(None)
            work += s.succ
        reach[e] = (rw, calls)
    changed = True
    while changed:
        changed = False
        for rw, calls in reach.values():
            for c in calls:
                o = reach[c][0] if c is not None else (ALL, ALL)
                n = [rw[0] | o[0], rw[1] | o[1]]
                if n != rw:
                    rw[:] = n
                    changed = True

    def callee(s):
        return reach[s.target][0] if s.target is not None else (ALL, ALL)

    # Forward: registers whose newest value is only in the local.
    order = [s for fn in sorted(funcs) for s in code[fn]]
    work = list(order)
    while work:
        nxt = []
        for s in work:
            d = s.dirty | s.defs
            if s.kind == 'call':
                rd, wr = callee(s)
                d &= ~(rd | wr)
            for t in s.succ:
                if d & ~t.dirty:
                    t.dirty |= d
                    nxt.append(t)
        work = nxt
    for s in order:
        if s.kind == 'call':
            rd, wr = callee(s)
            s.store = s.dirty & (rd | wr)
        elif s.kind == 'exit':
            s.store = s.dirty
            if 'SPU_RET' in s.text:
                s.use |= 1
    # Backward: liveness (s.live = live before s).
    def after(s):
        m = 0
        for t in s.succ:
            m |= t.live
        return m

    work = list(reversed(order))
    while work:
        nxt = []
        for s in work:
            out = after(s)
            kill = callee(s)[1] if s.kind == 'call' else s.defs
            live = (out & ~kill) | s.use | s.store
            if live != s.live:
                s.live = live
                nxt += s.pre
        work = nxt

    st = lambda m: ''.join(f'S({r}) ' for r in bits(m))
    ld = lambda m: ''.join(f'L({r}) ' for r in bits(m))
    lab = lambda t: f'B{t[0]:X}_{t[1]}' if isinstance(t, tuple) else f'B{t:X}'
    used = {resolve(s.target) for s in order if s.kind in ('goto', 'cgoto')}
    out = [f'/* Generated by fuse_spu_blocks.py from {prefix}. Do not edit. */',
           '#include "spu_recomp.h"', '#include "spu_helpers_simd.h"', '',
           '#define L(n) r##n = _mm_load_si128((const __m128i*)&ctx->gpr[n]);',
           '#define S(n) _mm_store_si128((__m128i*)&ctx->gpr[n], r##n);',
           '#define RESTORE(si) ctx->image_id = ctx->module_img_a00 ? ctx->module_img_a00 : (si)', '']
    glist = sorted(groups.values())
    ent = [sorted(set(g) & entries) for g in glist]
    for e in sorted(entries):
        out.append(f'void {prefix}_fused_{e:08X}(spu_context* ctx);')
    out.append('')
    for gi, g in enumerate(glist):
        if not ent[gi]:
            continue
        ss = [s for fn in g for s in code[fn]]
        mask = 0
        for s in ss:
            mask |= s.use | s.defs | s.live | s.store
        out.append(f'static void {prefix}_group{gi}(spu_context* ctx, unsigned entry)\n{{')
        if mask:
            out.append('    sv ' + ', '.join(f'r{r}' for r in bits(mask)) + ';')
        out.append('    switch (entry) {')
        for k, e in enumerate(ent[gi]):
            out.append(f'    {"default" if k == 0 else f"case {k}"}: {ld(head[e].live)}goto B{e:X};')
        out.append('    }')
        for fn in g:
            for s in code[fn]:
                if s is head[fn] and (s in used or fn in entries):
                    out.append(f'B{fn:X}:;')
                if s.kind == 'label' and s in used:
                    out.append(f'{lab(s.target)}:;')
                elif s.kind in ('plain', 'nop') and s.text:
                    out.append('    ' + s.text)
                elif s.kind == 'goto':
                    out.append(f'    goto {lab(s.target)};')
                elif s.kind == 'cgoto':
                    out.append(f'    if ({s.cond}) goto {lab(s.target)};')
                elif s.kind == 'call':
                    fnm = f'{prefix}_fused_{s.target:08X}' if s.target is not None else 'SPU_IB_DISPATCH'
                    out.append(f'    {st(s.store)}{{ const int32_t si = (int32_t)ctx->image_id; {conv(s.text)}'
                               f'ctx->host_depth++; {fnm}(ctx); SPU_DRAIN(ctx); ctx->host_depth--; RESTORE(si); }} '
                               f'{ld(callee(s)[1] & after(s))}')
                elif s.kind == 'exit':
                    body = s.text.replace('SPU_RET(ctx);',
                                          '{ ctx->pc = SV_U32(r0, 0); if (ctx->host_depth == 0) '
                                          'g_spu_trampoline_fn = SPU_IB_DISPATCH; return; }')
                    body = re.sub(r'\bspu_indirect_branch\b', 'SPU_IB_DISPATCH', body)
                    body = re.sub(r'ctx->gpr\[(\d+)\]\._u32\[(\d)\]', r'SV_U32(r\1, \2)', body)
                    if GPR.search(body):
                        raise ValueError('unhandled exit: ' + s.text)
                    out.append(f'    {f"if ({s.cond}) " if s.cond else ""}{{ {st(s.store)}{body} }}')
        out.append('}')
        for k, e in enumerate(ent[gi]):
            out.append(f'void {prefix}_fused_{e:08X}(spu_context* ctx) {{ {prefix}_group{gi}(ctx, {k}); }}')
        out.append('')
    # First registration wins in spu_lookup, so call this before *_recomp_register.
    out.append(f'void {prefix}_fused_register(void)\n{{')
    out += [f'    spu_register_function(0x{e:X}u, {prefix}_fused_{e:08X});' for e in sorted(entries)]
    out.append('}\n')
    open(a.output, 'w').write('\n'.join(out))
    big = max(glist, key=len)
    print(f'{prefix}: {len(funcs)} blocks, {len(entries)} entries, {sum(map(bool, ent))} functions, largest {len(big)} blocks')


if __name__ == '__main__':
    main()
