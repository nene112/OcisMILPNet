"""LP 引导的整数修复：用 LP 解给每个 zone 选一个连续开启窗口，
   把 x/start/end 全部固定成 0/1，再解一次 LP（连续 q、α），看整数方案能到多少服务。
   运行：E:\\Anaconda\\python.exe round_lp.py <lp> [npz]
"""
import re, sys, time, collections
import numpy as np
import lp_lib


def kadane_window(vals, thr=0.02):
    """在 x[z][t] 上找加权和最大的连续窗口。"""
    n = len(vals)
    if max(vals) <= thr:
        return None
    best, best_a, best_b = -1.0, 0, -1
    for a in range(n):
        s = 0.0
        for b in range(a, n):
            s += vals[b]
            if s > best:
                best, best_a, best_b = s, a, b
    return best_a, best_b, best


def main(path):
    t0 = time.time()
    lp = lp_lib.parse(path)
    var = lp['varnames']; idx = lp['idx']
    zones = sorted({int(m.group(1)) for v in var
                    for m in [re.match(r'^lbbd_alpha_(\d+)$', v)] if m})
    print(f"变量 {len(var)}  约束 {lp['A'].shape[0]}  zone {len(zones)}  解析 {time.time()-t0:.1f}s")

    res = lp_lib.solve(lp)
    print(f"① LP 松弛: status={res.status} 加权服务={-res.fun:,.0f} 用时 {time.time()-t0:.1f}s")
    if res.status != 0:
        return
    x = res.x
    wcoef = {int(re.match(r'^lbbd_alpha_(\d+)$', v).group(1)): -val
             for v, val in lp['obj'].items() if re.match(r'^lbbd_alpha_\d+$', v)}
    full = sum(wcoef.values())

    # 每个 zone 的 x 序列
    seq = {}
    for z in zones:
        vals = [x[idx[f'lbbd_x_{z}_{t}']] if f'lbbd_x_{z}_{t}' in idx else 0.0 for t in range(96)]
        seq[z] = vals
    wins = {}
    for z in zones:
        w = kadane_window(seq[z])
        wins[z] = w
    on = {z: w for z, w in wins.items() if w is not None}
    print(f"② 修复：{len(on)}/{len(zones)} 个 zone 分配窗口；"
          f"窗口长度分布 {dict(sorted(collections.Counter(w[1]-w[0]+1 for w in on.values()).items()))}")

    # 固定整数变量
    bounds = [list(lp['defs'][v]) for v in var]
    nfix = 0
    for z in zones:
        w = wins[z]
        for t in range(96):
            for pref in ('lbbd_x_', 'lbbd_start_', 'lbbd_end_'):
                name = f'{pref}{z}_{t}'
                j = idx.get(name)
                if j is None:
                    continue
                if w is None:
                    v = 0.0
                elif pref == 'lbbd_x_':
                    v = 1.0 if w[0] <= t <= w[1] else 0.0
                elif pref == 'lbbd_start_':
                    v = 1.0 if t == w[0] else 0.0
                else:
                    v = 1.0 if t == w[1] else 0.0
                bounds[j] = [v, v]; nfix += 1
    print(f"   固定 {nfix} 个 0/1 变量")
    t1 = time.time()
    res2 = lp_lib.solve(lp, bounds=[tuple(b) for b in bounds])
    print(f"③ 修复后 LP: status={res2.status} ({res2.message[:50]}) 用时 {time.time()-t1:.1f}s")
    if res2.status != 0:
        print("   修复方案不可行 → 需要收缩窗口或放宽约束")
        return
    a2 = {z: res2.x[idx[f'lbbd_alpha_{z}']] for z in zones}
    v2 = np.array(list(a2.values()))
    print(f"   加权服务 = {-res2.fun:,.0f}  = 满额的 {-res2.fun/full*100:.2f}%   （LP 松弛 {-res.fun/full*100:.2f}%）")
    print(f"   α: =1 {int((v2 > 1-1e-6).sum())}  =0 {int((v2 < 1e-6).sum())}  分数 {int(((v2>=1e-6)&(v2<=1-1e-6)).sum())}  均值 {v2.mean():.4f}")
    low = sorted([(z, round(a2[z], 3)) for z in zones if a2[z] < 1-1e-6], key=lambda t: t[1])
    print(f"   α<1 的 zone ({len(low)}): {low[:12]}")
    # 每 zone 实际放水量（用于核对 α 合理性）
    tot_q = 0.0
    for z in zones:
        qs = [res2.x[idx[f'lbbd_master_q_{z}_{t}']] for t in range(96) if f'lbbd_master_q_{z}_{t}' in idx]
        tot_q += sum(qs) * 3600
    print(f"   总放水量（Σq·3600，会重复计数嵌套闸）= {tot_q:,.0f} m3")
    np.savez(sys.argv[2] if len(sys.argv) > 2 else 'round_solution.npz',
             varnames=np.array(var, dtype=object), x=res2.x)


if __name__ == '__main__':
    main(sys.argv[1])
