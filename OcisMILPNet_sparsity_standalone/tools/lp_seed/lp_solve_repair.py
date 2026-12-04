"""把 SCIP dump 的 master LP 当纯 LP 解（二进制变量松弛为 [0,1]）。
   v3：修正内联 sense（`name: +1 a <= 20` 单行式）与带指数的界（1e+20 / infinity）。
   运行：E:\\Anaconda\\python.exe solve_lp3.py <lp 路径>
"""
import re, sys, time, collections
import numpy as np
from scipy.sparse import coo_matrix
from scipy.optimize import linprog

INFPAT = re.compile(r'^[+-]?(?:\d+\.?\d*(?:[eE][+-]?\d+)?|[iI]nf(?:inity)?|\+1e\+20)$')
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
    """解析 Bounds 区一行，写进 defs。支持 `0 <= x`、`x <= 5`、`0 <= x <= 1e+20`、`x free`。"""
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


def main(path):
    t0 = time.time()
    lines = open(path, encoding='utf-8', errors='replace').read().splitlines()
    low = [l.strip().lower() for l in lines]
    i_min = next(i for i, l in enumerate(low) if l.startswith('minimize'))
    i_sub = next(i for i, l in enumerate(low) if l.startswith('subject to'))
    i_bnd = next(i for i, l in enumerate(low) if l == 'bounds')
    i_bin = next((i for i, l in enumerate(low) if l == 'binaries'), i_bnd)
    i_end = next(i for i, l in enumerate(low) if l == 'end')

    defs = {}
    nbad = 0
    for l in lines[i_bnd:i_end]:
        s = l.strip()
        if s and not bound_line(s, defs):
            nbad += 1
    nb = 0
    for i in range(i_bin + 1, i_end):
        for v in lines[i].split():
            b = defs.setdefault(v, [-np.inf, np.inf])
            b[0] = max(b[0], 0.0); b[1] = min(b[1], 1.0); nb += 1
    print(f"Bounds: 变量 {len(defs)}  binary {nb}  未识别界行 {nbad}")

    buf = ' '.join(l.strip() for l in lines[i_min + 1:i_sub])
    if ':' in buf:
        buf = buf.split(':', 1)[1]
    obj = collections.defaultdict(float)
    for name, coef in terms(buf):
        obj[name] += coef
    for v in obj:
        defs.setdefault(v, [0.0, np.inf])

    # 约束块：名字行开始，直到下一个名字行
    blocks = []
    cur = None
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
        sense, rhs_txt = m.group(1), text[m.end():].strip().split()
        rhs = tonum(rhs_txt[0]) if rhs_txt else 0.0
        cons.append((sense, rhs, text[:m.start()]))
    print(f"约束 {len(cons)}  解析 {time.time()-t0:.1f}s")

    varnames = list(defs)
    idx = {v: j for j, v in enumerate(varnames)}
    n = len(varnames)
    unknown = collections.Counter()
    for _, _, body in cons:
        for name, _ in terms(body):
            if name not in idx:
                unknown[name] += 1
    if unknown:
        # SCIP 会省略默认界 [0, +inf) 的变量，这里补上默认界
        print(f"[信息] {len(unknown)} 个变量无显式界，按默认 [0, +inf) 处理：{list(unknown)[:4]}")
        for name in unknown:
            if name not in idx:
                idx[name] = len(varnames); varnames.append(name); defs[name] = [0.0, np.inf]
        n = len(varnames)
    else:
        print("所有变量都有显式界")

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
    A_ub = A[ub_r] if ub_r else None
    A_eq = A[eq_r] if eq_r else None
    bounds = [tuple(defs[v]) for v in varnames]
    print(f"A_ub={None if A_ub is None else A_ub.shape} A_eq={None if A_eq is None else A_eq.shape} nnz={A.nnz}")
    sys.stdout.flush()

    t1 = time.time()
    res = linprog(c, A_ub=A_ub, b_ub=np.array(ub_b) if ub_b else None,
                  A_eq=A_eq, b_eq=np.array(eq_b) if eq_b else None,
                  bounds=bounds, method='highs')
    print(f"HiGHS status={res.status} msg={res.message[:70]} 用时={time.time()-t1:.1f}s")
    if res.status != 0:
        return
    print(f"LP 目标 = {res.fun:,.6g}   → 加权服务 = {-res.fun:,.6g}")
    x = res.x
    alpha = {int(v.rsplit('_', 1)[1]): x[idx[v]] for v in varnames
             if v.startswith('lbbd_alpha_') and v.rsplit('_', 1)[1].isdigit()}
    q = collections.defaultdict(dict)
    xx = collections.defaultdict(dict)
    for v in varnames:
        m = re.match(r'^lbbd_master_q_(\d+)_(\d+)$', v)
        if m:
            q[int(m.group(1))][int(m.group(2))] = x[idx[v]]
        m = re.match(r'^lbbd_x_(\d+)_(\d+)$', v)
        if m:
            xx[int(m.group(1))][int(m.group(2))] = x[idx[v]]
    a = np.array(list(alpha.values()))
    wcoef = {int(v.rsplit('_', 1)[1]): -val for v, val in obj.items()
             if v.startswith('lbbd_alpha_') and v.rsplit('_', 1)[1].isdigit()}
    print(f"\n=== LP 解 ===")
    print(f"  α {len(a)} 个：=1 {int((a > 1-1e-6).sum())}  =0 {int((a < 1e-6).sum())}  分数 {int(((a >= 1e-6) & (a <= 1-1e-6)).sum())}")
    print(f"  α 均值 {a.mean():.4f} 中位 {np.median(a):.4f} 最小 {a.min():.4f}")
    print(f"  加权服务 / 满额 = {-res.fun/sum(wcoef.values()):.4f}")
    hours = max((max(d) for d in q.values() if d), default=95) + 1
    tot = [sum(q[z].get(t, 0.0) for z in q) for t in range(hours)]
    print(f"  每小时 Σq 前 12 = {[round(v,1) for v in tot[:12]]}")
    print(f"  Σq>1 的时段 {sum(1 for v in tot if v > 1)} / {hours}")
    nzs = [sum(1 for t in xx[z] if xx[z][t] > 1e-6) for z in xx]
    print(f"  每 zone 非零 x 步数：中位 {int(np.median(nzs))} 最大 {max(nzs)}")
    print(f"  Σx 合计 = {sum(xx[z][t] for z in xx for t in xx[z]):.1f}（zone 数 {len(xx)}）")
    top = sorted(wcoef, key=lambda k: -wcoef[k])[:6]
    print(f"  权重最大 6 个 zone α: {[(z, round(alpha.get(z,-1),3)) for z in top]}")
    low = sorted([(z, a) for z, a in alpha.items() if a < 1 - 1e-6], key=lambda t: t[1])
    print(f"  α<1 的 zone（{len(low)} 个）: {[(z, round(v,3)) for z, v in low]}")
    np.savez(sys.argv[2] if len(sys.argv) > 2 else 'lp_solution.npz',
             varnames=np.array(varnames, dtype=object), x=x)
    print(f"  解已保存到 {sys.argv[2] if len(sys.argv) > 2 else 'lp_solution.npz'}")


if __name__ == '__main__':
    main(sys.argv[1])
