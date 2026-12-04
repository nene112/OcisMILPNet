# -*- coding: utf-8 -*-
"""把渠首（干渠 reach 的过流）约束成 K 级阶梯，再修复分水口窗口，生成种子。

为什么可以这么做：`master_integral_balance_<r>_<t>` 这一族水量平衡行把
`lbbd_master_reach_q_<r>_<t>` 与渠池蓄量、分水、弃水连在一起，所以 reach 流量本身就是
决策变量——对 reach R 追加 `q_R(t) = level_k` 的等式行，渠首过程就被钉成阶梯。

用法：
  python tools/lp_seed/round_lp_head.py <lp> <out.npz> --reach 0 --steps 3 --ratio 1.2 [--span 0:48]
"""
import argparse
import re
import sys
import time

import numpy as np
from scipy.sparse import coo_matrix, vstack

import lp_lib


def kadane_window(vals, thr=0.02):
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("lp")
    ap.add_argument("out")
    ap.add_argument("--reach", type=int, default=0)
    ap.add_argument("--steps", type=int, default=3)
    ap.add_argument("--ratio", type=float, default=1.2)
    ap.add_argument("--span", default="0:48", help="阶梯覆盖的时段 a:b（含 a，不含 b）")
    args = ap.parse_args()
    a_span, b_span = [int(v) for v in args.span.split(":")]

    t0 = time.time()
    lp = lp_lib.parse(args.lp)
    var, idx, n = lp["varnames"], lp["idx"], len(lp["varnames"])
    zones = sorted({int(m.group(1)) for v in var
                    for m in [re.match(r"^lbbd_alpha_(\d+)$", v)] if m})
    T = 96

    res0 = lp_lib.solve(lp)
    print("① 原始 LP: status=%s 目标=%.6g 用时 %.1fs" % (res0.status, res0.fun, time.time() - t0))
    if res0.status != 0:
        return 1
    qv = {t: idx.get("lbbd_master_reach_q_%d_%d" % (args.reach, t)) for t in range(T)}
    have = [t for t in range(T) if qv[t] is not None]
    if not have:
        print("找不到 reach %d 的流量变量" % args.reach); return 1
    series0 = [res0.x[qv[t]] for t in have]
    total = sum(series0)                                  # m3/s * h
    print("   reach %d：峰值 %.2f 均值 %.2f 总量 %.0f m3" %
          (args.reach, max(series0), sum(series0) / len(series0), total * 3600))

    # 阶梯目标
    K = max(1, args.steps)
    L = b_span - a_span
    edges = [a_span + int(round(i * L / K)) for i in range(K + 1)]
    amp = max(0.0, args.ratio - 1.0)
    shapes = [1.0 + amp * (K - 1 - i) / max(1, K - 1) for i in range(K)]
    weights = [shapes[i] * (edges[i + 1] - edges[i]) for i in range(K)]
    scale = total / sum(weights)
    level = [shapes[i] * scale for i in range(K)]
    print("   阶梯目标 K=%d：%s（单位 m³/s）" % (K, [round(v, 2) for v in level]))

    # 追加等式行 q_R(t) = level_k
    extra, rhs = [], []
    for i in range(K):
        for t in range(edges[i], edges[i + 1]):
            if qv[t] is None:
                continue
            r = np.zeros(n); r[qv[t]] = 1.0
            extra.append(r); rhs.append(level[i])
    if extra:
        E = coo_matrix(np.vstack(extra)).tocsr()
        lp["A"] = vstack([lp["A"], E]).tocsr()
        start = lp["A"].shape[0] - len(extra)
        lp["eq_r"] = list(lp["eq_r"]) + list(range(start, start + len(extra)))
        lp["eq_b"] = np.concatenate([lp["eq_b"], np.array(rhs)])
        print("   追加 %d 条渠首等式行" % len(extra))

    res1 = lp_lib.solve(lp)
    print("② 加渠首阶梯后 LP: status=%s 目标=%.6g 用时 %.1fs" % (res1.status, res1.fun, time.time() - t0))
    if res1.status != 0:
        print("   不可行：该阶梯与其它约束冲突，放宽 ratio 或减少台阶")
        return 1
    full = sum(-v for k, v in lp["obj"].items() if re.match(r"^lbbd_alpha_\d+$", k))
    print("   加权服务 = %.0f = 满额 %.2f%%" % (-res1.fun, -res1.fun / full * 100))

    x = res1.x
    wins = {}
    for z in zones:
        seq = [x[idx["lbbd_x_%d_%d" % (z, t)]] if "lbbd_x_%d_%d" % (z, t) in idx else 0.0
               for t in range(T)]
        wins[z] = kadane_window(seq)

    bounds = [list(lp["defs"][v]) for v in var]
    for z in zones:
        w = wins[z]
        for t in range(T):
            for pref in ("lbbd_x_", "lbbd_start_", "lbbd_end_"):
                nm = "%s%d_%d" % (pref, z, t)
                j = idx.get(nm)
                if j is None:
                    continue
                val = 0.0
                if w is not None:
                    if pref == "lbbd_x_":
                        val = 1.0 if w[0] <= t <= w[1] else 0.0
                    elif pref == "lbbd_start_":
                        val = 1.0 if t == w[0] else 0.0
                    else:
                        val = 1.0 if t == w[1] else 0.0
                bounds[j] = [val, val]
    res2 = lp_lib.solve(lp, bounds=[tuple(b) for b in bounds])
    print("③ 固定窗口后 LP: status=%s 用时 %.1fs" % (res2.status, time.time() - t0))
    if res2.status != 0:
        print("   不可行")
        return 1
    ser = [res2.x[qv[t]] for t in have]
    print("   解出 reach %d：峰值 %.2f 最大小时变幅 %.2f（目标 %s）" %
          (args.reach, max(ser), max(abs(ser[i] - ser[i - 1]) for i in range(1, len(ser))),
           [round(v, 1) for v in level]))
    np.savez(args.out, varnames=np.array(var, dtype=object), x=res2.x)
    print("   已保存 %s" % args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
