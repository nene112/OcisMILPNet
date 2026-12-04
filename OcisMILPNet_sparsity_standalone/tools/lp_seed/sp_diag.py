"""SP LP 诊断：对不可行的详细 SP 做"弹性 LP"（每条约束加非负松弛、代价 1，最小化总违反），
   松弛量大的行就是冲突源。输出按约束族聚合。
   运行：E:\\Anaconda\\python.exe sp_diag.py <sp.lp> [top_n]
"""
import re, sys, collections
import numpy as np
from scipy.sparse import coo_matrix, hstack, vstack
from scipy.optimize import linprog
import lp_lib

NUMPAT = lp_lib.NUMPAT


def parse_with_names(path):
    lines = open(path, encoding='utf-8', errors='replace').read().splitlines()
    low = [l.strip().lower() for l in lines]
    i_min = next(i for i, l in enumerate(low) if l.startswith('minimize'))
    i_sub = next(i for i, l in enumerate(low) if l.startswith('subject to'))
    i_bnd = next(i for i, l in enumerate(low) if l == 'bounds')
    i_end = next(i for i, l in enumerate(low) if l == 'end')

    defs = {}
    for l in lines[i_bnd:i_end]:
        s = l.strip()
        if s:
            lp_lib.bound_line(s, defs)
    buf = ' '.join(l.strip() for l in lines[i_min + 1:i_sub])
    if ':' in buf:
        buf = buf.split(':', 1)[1]
    obj = collections.defaultdict(float)
    for name, coef in lp_lib.terms(buf):
        obj[name] += coef
    for v in obj:
        defs.setdefault(v, [0.0, np.inf])

    names, senses, rhss, bodies = [], [], [], []
    cur_name, cur_body = None, []
    for l in lines[i_sub + 1:i_bnd]:
        s = l.strip()
        if not s:
            continue
        m = re.match(r'^([A-Za-z_][\w\.]*):(.*)$', s)
        if m:
            if cur_name is not None:
                names.append(cur_name); bodies.append(' '.join(cur_body))
            cur_name, cur_body = m.group(1), [m.group(2)]
        elif cur_name is not None:
            cur_body.append(s)
    if cur_name is not None:
        names.append(cur_name); bodies.append(' '.join(cur_body))

    cons = []
    for nm, text in zip(names, bodies):
        m = re.search(r'(<=|>=|=)', text)
        if not m:
            cons.append((nm, '<=', 0.0, text)); continue
        rhs_txt = text[m.end():].strip().split()
        cons.append((nm, m.group(1), lp_lib.tonum(rhs_txt[0]) if rhs_txt else 0.0,
                     text[:m.start()]))
    for nm, sense, rhs, body in cons:
        for name, _ in lp_lib.terms(body):
            defs.setdefault(name, [0.0, np.inf])
    return defs, cons


def main(path, topn=12):
    defs, cons = parse_with_names(path)
    varnames = list(defs)
    idx = {v: j for j, v in enumerate(varnames)}
    n = len(varnames)
    print(f"SP: 变量 {n} 约束 {len(cons)}")

    rows, cols, vals = [], [], []
    kinds, rhss = [], []
    for k, (nm, sense, rhs, body) in enumerate(cons):
        for name, coef in lp_lib.terms(body):
            j = idx.get(name)
            if j is None:
                continue
            rows.append(k); cols.append(j); vals.append(coef)
        kinds.append(sense); rhss.append(rhs)
    A = coo_matrix((vals, (rows, cols)), shape=(len(cons), n)).tocsr()

    # 弹性：<= 行用 s1；>= 行用 s2；= 行用 s1,s2（两侧）
    M_ub_r, M_ub_c, M_ub_v = [], [], []
    S_ub = []       # 每条 <= 不等式行对应一个 slack 列
    slacks = []     # (row_index, slack_col, sign)
    b_ub = []
    r = 0
    for k, (nm, sense, rhs, _) in enumerate(cons):
        row = A.getrow(k)
        if row.nnz == 0:
            continue
        if sense in ('<=', '='):
            M_ub_r.extend([r] * row.nnz); M_ub_c.extend(row.indices); M_ub_v.extend(row.data)
            slacks.append((k, r)); b_ub.append(rhs); r += 1
        if sense in ('>=', '='):
            M_ub_r.extend([r] * row.nnz); M_ub_c.extend(row.indices)
            M_ub_v.extend([-v for v in row.data])
            slacks.append((k, r)); b_ub.append(-rhs if sense == '>=' else rhs); r += 1
    nrow = r
    nslack = nrow
    A_ub = coo_matrix((M_ub_v + [-1.0] * nrow,
                       (M_ub_r + list(range(nrow)),
                        M_ub_c + [n + i for i in range(nrow)])),
                      shape=(nrow, n + nslack)).tocsr()
    c = np.concatenate([np.zeros(n), np.ones(nslack)])
    bounds = [tuple(defs[v]) for v in varnames] + [(0.0, np.inf)] * nslack
    print(f"弹性 LP: {nrow} 行, {n + nslack} 列 → 求解 ...")
    res = linprog(c, A_ub=A_ub, b_ub=np.array(b_ub), bounds=bounds, method='highs')
    print(f"status={res.status} ({res.message[:60]}) 总违反={res.fun:.6g}")
    if res.status != 0:
        return
    sv = res.x[n:]
    order = np.argsort(-sv)[:400]
    agg = collections.Counter()
    detail = []
    for si in order:
        v = sv[si]
        if v < 1e-6:
            continue
        k = slacks[si][0]
        nm = cons[k][0]
        fam = re.sub(r'\d+', '#', nm)
        agg[fam] += v
        detail.append((v, nm, cons[k][1], cons[k][2]))
    print(f"\n违反总量按约束族（Top 10）:")
    for fam, tot in agg.most_common(10):
        print(f"  {tot:12.3f}  {fam}")
    print(f"\n最严重的 {topn} 条具体约束:")
    for v, nm, sense, rhs in detail[:topn]:
        print(f"  {v:12.3f}  {nm}  ({sense} {rhs:g})")


if __name__ == '__main__':
    main(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 12)
