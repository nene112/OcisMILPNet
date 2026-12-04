"""针对不可行 LP 的单行诊断：解弹性 LP，然后打印指定约束行里每个变量的
   取值、上下界、以及松弛量。用于定位"谁被卡住了"。
   运行：python row_diag.py <lp> <row_name_substring>
"""
import re, sys, collections
import numpy as np
from scipy.sparse import coo_matrix
from scipy.optimize import linprog
import sp_diag

path, needle = sys.argv[1], sys.argv[2]
defs, cons = sp_diag.parse_with_names(path)
varnames = list(defs)
idx = {v: j for j, v in enumerate(varnames)}
n = len(varnames)

rows, cols, vals = [], [], []
for k, (nm, sense, rhs, body) in enumerate(cons):
    for name, coef in sp_diag.lp_lib.terms(body):
        j = idx.get(name)
        if j is None:
            continue
        rows.append(k); cols.append(j); vals.append(coef)
A = coo_matrix((vals, (rows, cols)), shape=(len(cons), n)).tocsr()

# 弹性
M_r, M_c, M_v, slacks, b = [], [], [], [], []
r = 0
for k, (nm, sense, rhs, _) in enumerate(cons):
    row = A.getrow(k)
    if row.nnz == 0:
        continue
    if sense in ('<=', '='):
        M_r.extend([r] * row.nnz); M_c.extend(row.indices); M_v.extend(row.data)
        slacks.append((k, r)); b.append(rhs); r += 1
    if sense in ('>=', '='):
        M_r.extend([r] * row.nnz); M_c.extend(row.indices)
        M_v.extend([-v for v in row.data]); slacks.append((k, r)); b.append(-rhs); r += 1
nrow = r
A_ub = coo_matrix((M_v + [-1.0] * nrow, (M_r + list(range(nrow)), M_c + [n + i for i in range(nrow)])),
                  shape=(nrow, n + nrow)).tocsr()
c = np.concatenate([np.zeros(n), np.ones(nrow)])
bounds = [tuple(defs[v]) for v in varnames] + [(0.0, np.inf)] * nrow
res = linprog(c, A_ub=A_ub, b_ub=np.array(b), bounds=bounds, method='highs')
print(f"弹性 LP status={res.status} 总违反={res.fun:.4f}")
if res.status != 0:
    sys.exit(1)
x = res.x
targets = [k for k, (nm, _, _, _) in enumerate(cons) if needle in nm]
print(f"匹配约束 {len(targets)} 条：{[cons[k][0] for k in targets[:4]]}")
for k in targets[:3]:
    nm, sense, rhs, body = cons[k]
    row = A.getrow(k)
    slack_rows = [sr for (kk, sr) in slacks if kk == k]
    viol = sum(x[n + sr] for sr in slack_rows)
    print(f"\n=== {nm}  ({sense} {rhs:g})  违反={viol:.4f} ===")
    items = []
    for j, coef in zip(row.indices, row.data):
        v = x[j]
        lo, hi = defs[varnames[j]]
        at = []
        if hi < np.inf and abs(v - hi) < 1e-6: at.append("AT_UPPER")
        if lo > -np.inf and abs(v - lo) < 1e-6: at.append("AT_LOWER")
        items.append((abs(coef * v), coef, varnames[j], v, lo, hi, ",".join(at)))
    for _, coef, vn, v, lo, hi, at in sorted(items, reverse=True)[:12]:
        print(f"  {coef:+12.6f} * {vn:12s} = {v:10.4f}   [{lo:g}, {hi:g}]  {at}")
