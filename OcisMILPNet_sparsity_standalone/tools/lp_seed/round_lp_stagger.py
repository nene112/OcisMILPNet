# -*- coding: utf-8 -*-
"""错峰重排：不改每个分水口的窗口长度和取水流量，只把窗口在需求时段内挪开，
让"全部分水口取水量之和"尽量平（渠首过程平稳），再解一次 LP 做一致性校验。

与 round_lp.py 的区别：round_lp 直接采用 LP 解里的窗口（几乎都从 t=0 开始，
于是所有分水口同时开闸、渠首出现尖峰）；本脚本在窗口固定之后按贪心重新摆放。

用法：
  python tools/lp_seed/round_lp_stagger.py <lp> <out.npz> [--min-len 0] [--report]

  --min-len  L   只重排长度 ≥ L 的窗口（默认 0=全部重排）
  --report       只打印重排后的 Σq 曲线统计，不写 npz
"""
import argparse
import collections
import re
import sys
import time

import numpy as np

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


def schedulable_range(demand_curve, thr=1e-12):
    idx = [t for t, v in enumerate(demand_curve) if v > thr]
    return (idx[0], idx[-1]) if idx else (0, len(demand_curve) - 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("lp")
    ap.add_argument("out", nargs="?", default=None)
    ap.add_argument("--min-len", type=int, default=0)
    ap.add_argument("--steps", type=int, default=0,
                    help="把 0..L 的需求时段分成 K 级台阶，按台阶目标摆放窗口（0=只压峰值，不分段）")
    ap.add_argument("--ratio", type=float, default=1.5,
                    help="dec/inc 的首末台阶比（1.2 = 温和递减，1.5 = 陡）")
    ap.add_argument("--shape", choices=["flat", "dec", "inc"], default="dec",
                    help="台阶形状：flat=等高；dec=逐段递减；inc=逐段递增")
    ap.add_argument("--report", action="store_true")
    args = ap.parse_args()

    t0 = time.time()
    lp = lp_lib.parse(args.lp)
    var, idx = lp["varnames"], lp["idx"]
    zones = sorted({int(m.group(1)) for v in var
                    for m in [re.match(r"^lbbd_alpha_(\d+)$", v)] if m})
    T = 96
    res = lp_lib.solve(lp)
    print("① LP 松弛: status=%s 目标=%.6g 用时 %.1fs" % (res.status, res.fun, time.time() - t0))
    if res.status != 0:
        return 1
    x = res.x
    full = sum(-val for v, val in lp["obj"].items() if re.match(r"^lbbd_alpha_\d+$", v))

    # 每 zone：窗口、取水总量
    info = {}
    for z in zones:
        seq = [x[idx[f"lbbd_x_{z}_{t}"]] if f"lbbd_x_{z}_{t}" in idx else 0.0 for t in range(T)]
        w = kadane_window(seq)
        qs = [x[idx[f"lbbd_master_q_{z}_{t}"]] * 3600.0 if f"lbbd_master_q_{z}_{t}" in idx else 0.0
              for t in range(T)]
        info[z] = dict(win=w, vol=sum(qs),
                       alpha=x[idx[f"lbbd_alpha_{z}"]] if f"lbbd_alpha_{z}" in idx else 0.0)
    have = {z: v for z, v in info.items() if v["win"] is not None}
    print("② 有窗口的 zone：%d/%d" % (len(have), len(zones)))

    # 需求时段范围（用 master_q 的支撑来推：任一 zone 的 x 非零位置）
    sched_lo, sched_hi = 0, T - 1
    for z, v in info.items():
        seq = [x[idx[f"lbbd_x_{z}_{t}"]]
               for t in range(T) if f"lbbd_x_{z}_{t}" in idx]
        nz = [t for t, val in enumerate(seq) if val > 1e-6]
        if nz:
            sched_lo = max(sched_lo, 0)
            sched_hi = min(sched_hi, max(sched_hi, nz[-1]))
    span = (0, max(v["win"][1] for v in have.values()) if have else T - 1)
    print("   可用时段按 LP 解的 x 支撑：0..%d" % span[1])

    # 台阶目标（只覆盖需求时段 0..sched_hi）
    target = None
    if args.steps > 0:
        span_len = sched_hi + 1
        total = sum(v["vol"] for v in have.values()) / 3600.0     # m3 -> m3/s·h 的量纲：Σq·1h
        edges = [int(round(i * span_len / args.steps)) for i in range(args.steps + 1)]
        amp = max(0.0, args.ratio - 1.0)
        shapes = {"flat": [1.0] * args.steps,
                  "dec": [1.0 + amp * (args.steps - 1 - i) / max(1, args.steps - 1) for i in range(args.steps)],
                  "inc": [1.0 + amp * i / max(1, args.steps - 1) for i in range(args.steps)]}[args.shape]
        weights = [shapes[i] * (edges[i + 1] - edges[i]) for i in range(args.steps)]
        scale = total / sum(weights) if sum(weights) > 0 else 0.0
        target = np.zeros(T)
        for i in range(args.steps):
            target[edges[i]:edges[i + 1]] = shapes[i] * scale
        print("   台阶目标 K=%d shape=%s：%s" %
              (args.steps, args.shape, [round(float(target[edges[i]]), 2) for i in range(args.steps)]))

    # 贪心重排：大窗口先放；有台阶目标时按"与目标曲线的偏差最小"选起点，否则压峰值
    order = sorted(have, key=lambda z: -(have[z]["win"][1] - have[z]["win"][0] + 1))
    agg = np.zeros(T)
    placed = {}
    for z in order:
        a, b = have[z]["win"][0], have[z]["win"][1]
        L = b - a + 1
        vol = have[z]["vol"]
        rate = vol / (L * 3600.0) if L > 0 else 0.0
        if L < args.min_len:
            start = a
        else:
            best_s, best_peak, best_ramp, best_cost = a, None, None, None
            for s in range(0, max(1, min(T, sched_hi + 1) - L + 1)):
                trial = agg.copy()
                trial[s:s + L] += rate
                peak = trial.max()
                ramp = np.abs(np.diff(trial)).max()
                if target is not None:
                    cost = float(np.abs(trial[:sched_hi + 1] - target[:sched_hi + 1]).sum())
                else:
                    cost = 0.0
                key = (round(cost, 4), round(peak, 6), round(ramp, 6), abs(s - a))
                if best_peak is None or key < (round(best_cost, 4), round(best_peak, 6),
                                               round(best_ramp, 6), 1e9):
                    best_s, best_peak, best_ramp, best_cost = s, peak, ramp, cost
            start = best_s
        placed[z] = (start, start + L - 1)
        agg[start:start + L] += rate

    ramp0 = np.abs(np.diff(agg)).max()
    print("③ 重排后 Σq：均值 %.2f 峰值 %.2f 最大小时变幅 %.2f" %
          (agg.mean(), agg.max(), ramp0))
    if args.report:
        print("   曲线：", np.round(agg, 1).tolist()[:24], "...")
        return 0

    # 固定重排后的窗口，重解 LP
    bounds = [list(lp["defs"][v]) for v in var]
    for z in zones:
        w = placed.get(z)
        for t in range(T):
            for pref in ("lbbd_x_", "lbbd_start_", "lbbd_end_"):
                nm = f"{pref}{z}_{t}"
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
    print("④ 固定窗口后 LP: status=%s 用时 %.1fs" % (res2.status, time.time() - t0))
    if res2.status != 0:
        print("   不可行（该错峰方案过不了容量/蓄量约束）")
        return 1
    print("   加权服务 = %.0f = 满额 %.2f%%" % (-res2.fun, -res2.fun / full * 100))
    tot = [sum(res2.x[idx[f"lbbd_master_q_{z}_{t}"]] for z in zones
               if f"lbbd_master_q_{z}_{t}" in idx) for t in range(T)]
    print("   解出的 Σq：均值 %.2f 峰值 %.2f 最大小时变幅 %.2f" %
          (float(np.mean(tot)), max(tot), max(abs(tot[t] - tot[t - 1]) for t in range(1, T))))
    np.savez(args.out, varnames=np.array(var, dtype=object), x=res2.x)
    print("   已保存 %s" % args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
