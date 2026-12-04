"""SCIP LP dump 解析 + 稀疏组装（供 solve/round 两个脚本复用）。"""
import re, collections
import numpy as np
from scipy.sparse import coo_matrix

NUMPAT = re.compile(r'^[+-]?\d+\.?\d*(?:[eE][+-]?\d+)?$')


def tonum(t):
    tl = t.strip().lower()
    if 'inf' in tl:
        return -np.inf if tl.startswith('-') else np.inf
    return float(t)


def terms(s):
    out, toks, i = [], s.split(), 0
    while i < len(toks):
        t = toks[i]
        if t in ('+', '-'):
            if i + 1 >= len(toks):
                break
            coef, name, i = (-1.0 if t == '-' else 1.0), toks[i + 1], i + 2
        elif NUMPAT.match(t):
            if i + 1 >= len(toks):
                break
            coef, name, i = float(t), toks[i + 1], i + 2
        elif len(t) > 1 and t[0] in '+-':
            coef, name, i = (-1.0 if t[0] == '-' else 1.0), t[1:], i + 1
        else:
            coef, name, i = 1.0, t, i + 1
        if name in ('<=', '>=', '='):
            break
        out.append((name, coef))
    return out


def is_num(t):
    return bool(NUMPAT.match(t)) or 'inf' in t.lower()


def bound_line(s, defs):
    if s.endswith(' free'):
        defs[s.split()[0]] = [-np.inf, np.inf]
        return True
    parts = [p.strip() for p in s.split('<=')]
    if len(parts) == 2:
        a, b = parts
        if is_num(a) and not is_num(b):
            defs.setdefault(b, [-np.inf, np.inf])[0] = tonum(a)
            return True
        if is_num(b) and not is_num(a):
            defs.setdefault(a, [-np.inf, np.inf])[1] = tonum(b)
            return True
        return False
    if len(parts) == 3:
        lo, v, up = parts
        defs[v] = [tonum(lo), tonum(up)]
        return True
    return False


def parse(path):
    lines = open(path, encoding='utf-8', errors='replace').read().splitlines()
    low = [l.strip().lower() for l in lines]
    i_min = next(i for i, l in enumerate(low) if l.startswith('minimize'))
    i_sub = next(i for i, l in enumerate(low) if l.startswith('subject to'))
    i_bnd = next(i for i, l in enumerate(low) if l == 'bounds')
    i_bin = next((i for i, l in enumerate(low) if l == 'binaries'), i_bnd)
    i_end = next(i for i, l in enumerate(low) if l == 'end')

    defs = {}
    for l in lines[i_bnd:i_end]:
        s = l.strip()
        if s:
            bound_line(s, defs)
    for i in range(i_bin + 1, i_end):
        for v in lines[i].split():
            b = defs.setdefault(v, [-np.inf, np.inf])
            b[0] = max(b[0], 0.0); b[1] = min(b[1], 1.0)

    buf = ' '.join(l.strip() for l in lines[i_min + 1:i_sub])
    if ':' in buf:
        buf = buf.split(':', 1)[1]
    obj = collections.defaultdict(float)
    for name, coef in terms(buf):
        obj[name] += coef
    for v in obj:
        defs.setdefault(v, [0.0, np.inf])

    blocks, cur = [], None
    for l in lines[i_sub + 1:i_bnd]:
        s = l.strip()
        if not s:
            continue
        m = re.match(r'^([A-Za-z_][\w\.]*):(.*)$', s)
        if m:
            if cur is not None:
                blocks.append(cur)
            cur = [m.group(2)]
        elif cur is not None:
            cur.append(s)
    if cur is not None:
        blocks.append(cur)

    cons = []
    for body in blocks:
        text = ' '.join(body)
        m = re.search(r'(<=|>=|=)', text)
        if not m:
            cons.append(('<=', 0.0, text))
            continue
        rhs_txt = text[m.end():].strip().split()
        cons.append((m.group(1), tonum(rhs_txt[0]) if rhs_txt else 0.0, text[:m.start()]))

    for _, _, body in cons:
        for name, _ in terms(body):
            defs.setdefault(name, [0.0, np.inf])

    varnames = list(defs)
    idx = {v: j for j, v in enumerate(varnames)}
    n = len(varnames)
    c = np.zeros(n)
    for v, val in obj.items():
        c[idx[v]] = val

    rows, cols, vals = [], [], []
    ub_r, ub_b, eq_r, eq_b = [], [], [], []
    for k, (sense, rhs, body) in enumerate(cons):
        start = len(rows)
        for name, coef in terms(body):
            j = idx.get(name)
            if j is None:
                continue
            rows.append(k); cols.append(j); vals.append(coef)
        if len(rows) == start:
            continue
        if sense == '<=':
            ub_r.append(k); ub_b.append(rhs)
        elif sense == '>=':
            ub_r.append(k); ub_b.append(-rhs)
            for j in range(start, len(rows)):
                vals[j] = -vals[j]
        else:
            eq_r.append(k); eq_b.append(rhs)
    A = coo_matrix((vals, (rows, cols)), shape=(len(cons), n)).tocsr()
    return dict(c=c, A=A, ub_r=ub_r, ub_b=np.array(ub_b), eq_r=eq_r, eq_b=np.array(eq_b),
                varnames=varnames, idx=idx, defs=defs, obj=dict(obj))


def solve(lp, bounds=None):
    from scipy.optimize import linprog
    kw = dict(c=lp['c'], A_ub=lp['A'][lp['ub_r']] if lp['ub_r'] else None,
              b_ub=lp['ub_b'] if lp['ub_r'] else None,
              A_eq=lp['A'][lp['eq_r']] if lp['eq_r'] else None,
              b_eq=lp['eq_b'] if lp['eq_r'] else None,
              bounds=bounds if bounds is not None else [tuple(lp['defs'][v]) for v in lp['varnames']],
              method='highs')
    return linprog(**kw)
