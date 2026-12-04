"""在已修复的整数方案上，按 SP 的最小开启流量（lbbd_sp_q_lower_*）抬高 q 下界，
   重新解 master LP，输出新的种子解文件。
   运行：python fix_seed_minq.py <master.lp> <sp.lp> <旧seed> <新seed>
"""
import re, sys, collections
import numpy as np
import lp_lib

MASTER, SPLP, OLD, NEW = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]

# 1) 从 SP dump 里取 min_open_q（用 sp_diag 的块解析，兼容内联 sense）
import sp_diag
_sp_defs, _sp_cons = sp_diag.parse_with_names(SPLP)
minq = {}
for _nm, _sense, _rhs, _body in _sp_cons:
    m = re.match(r'^lbbd_sp_q_lower_(\d+)_(\d+)$', _nm)
    if m and _sense == '>=':
        minq[(int(m.group(1)), int(m.group(2)))] = _rhs
print(f"SP 最小流量行: {len(minq)} 条，最大 {max(minq.values()) if minq else 0:.4f}")

# 2) 读旧 seed
seed = {}
for line in open(OLD, encoding='utf-8'):
    n, v = line.split()
    seed[n] = float(v)

# 3) 修 master LP
lp = lp_lib.parse(MASTER)
var, idx = lp['varnames'], lp['idx']
bounds = [list(lp['defs'][v]) for v in var]
# 先把 0/1 变量固定成旧 seed 里的取值（保证整数性）
nfix = 0
for j, v in enumerate(var):
    if v.startswith('lbbd_x_') or v.startswith('lbbd_start_') or v.startswith('lbbd_end_'):
        val = 1.0 if seed.get(v, 0.0) > 0.5 else 0.0
        bounds[j] = [val, val]
        nfix += 1
print(f"固定 0/1 变量: {nfix}")
raised = 0
for (z, t), v in minq.items():
    if v <= 1e-9:
        continue
    xn, qn = f'lbbd_x_{z}_{t}', f'lbbd_master_q_{z}_{t}'
    if xn not in idx or qn not in idx:
        continue
    if seed.get(xn, 0.0) < 0.5:
        continue
    j = idx[qn]
    if bounds[j][0] < v:
        bounds[j][0] = v
        raised += 1
print(f"抬高 q 下界的 (zone,period) 数: {raised}")
res = lp_lib.solve(lp, bounds=[tuple(b) for b in bounds])
print(f"重解 master LP: status={res.status} 加权服务={-res.fun if res.fun is not None else None}")
if res.status != 0:
    sys.exit(1)
with open(NEW, 'w', encoding='utf-8') as f:
    for n, v in zip(var, res.x):
        f.write(f"{n} {v:.12g}\n")
print("写出", NEW, len(var), "个变量")
