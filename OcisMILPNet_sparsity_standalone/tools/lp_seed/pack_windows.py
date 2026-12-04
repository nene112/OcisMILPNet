# -*- coding: utf-8 -*-
"""把"分水口错峰"整理成二维时间窗装箱（cumulative scheduling），目标不是最小化峰值，
而是**减少渠首变化次数 + 全程不中断供水**。

模型（与 LP 解耦的独立模块）
---------------------------
每个分水口 z 是一个矩形：宽 = 连续供水时长 L_z，高 = 平均取水流量 rate_z，
水平位置 = 起点 s_z ∈ [0, S_LEN - L_z]。取水量之和
    A_t = Σ_z rate_z · 1(s_z ≤ t < s_z + L_z)
约束与目标：
    A_t ≤ P                      峰值
    A_t ≥ A_MIN  ∀t ∈ 供水窗口     ← 硬约束：不允许中断供水
    min  P + w1·Σ|A_t − A_{t-1}| + w2·#起停

求解方法：
  greedy   现有贪心（按时长降序、逐口试位置、最小化峰值）
  bfd      按"面积/高度"降序的首次适配（同时看宽度和高度）
  lns      bfd 起步 + 局部搜索（单口移动 / 双口交换 / 局部重排）
  milp     时间索引 MILP：y[z,s] ∈ {0,1}，Σ_s y = 1，A_t ≤ P，A_t ≥ A_MIN，min P + w·Σd

用法：
  python tools/lp_seed/pack_windows.py <lp|npz> [--method bfd|greedy|lns|milp|all]
      [--span 0:48] [--min-flow 0.5] [--w-ramp 0.05] [--emit-seed out.npz]
"""
import argparse
import re
import sys
import time

import numpy as np

import lp_lib


# ---------------------------------------------------------------- 数据提取
def load_plan(path):
    """从 LP 或 npz 里取出每口：窗口长度 L、取水流量 rate、取水总量、原起点。"""
    if path.lower().endswith(".npz"):
        d = np.load(path, allow_pickle=True)
        names, x = d["varnames"], d["x"]
        vals = dict(zip(names, x))
        T = 96
        zones = sorted({int(m.group(1)) for n in names
                        for m in [re.match(r"^lbbd_alpha_(\d+)$", n)] if m})
        out = {}
        for z in zones:
            xs = [float(vals.get("lbbd_x_%d_%d" % (z, t), 0.0)) for t in range(T)]
            qs = [float(vals.get("lbbd_master_q_%d_%d" % (z, t), 0.0)) for t in range(T)]
            on = [t for t in range(T) if xs[t] > 0.5]
            if not on:
                continue
            L = on[-1] - on[0] + 1
            vol = sum(qs) * 3600.0
            out[z] = dict(L=L, start0=on[0], rate=vol / (L * 3600.0), vol=vol)
        return out, T, vals
    raise SystemExit("只支持 npz（先用 round_lp*.py 解一次 LP）")


# ---------------------------------------------------------------- 评价
def evaluate(place, plan, T, span):
    A = np.zeros(T)
    for z, s in place.items():
        p = plan[z]
        A[s:s + p["L"]] += p["rate"]
    seg = A[:span]
    gaps = int(np.sum(seg <= 1e-9))
    starts = int(np.sum((seg[1:] > 1e-9) & (seg[:-1] <= 1e-9)) + (seg[0] > 1e-9))
    stops = int(np.sum((seg[1:] <= 1e-9) & (seg[:-1] > 1e-9)))
    ramp = float(np.abs(np.diff(seg)).max()) if len(seg) > 1 else 0.0
    return dict(peak=float(seg.max()), ramp=ramp, onoff=starts + stops, gaps=gaps,
                cv=float(seg.std() / seg.mean()) if seg.mean() > 0 else 0.0, A=A)


# ---------------------------------------------------------------- 三种启发式
def place_greedy(plan, T, span, target=None):
    order = sorted(plan, key=lambda z: -(plan[z]["L"]))
    agg = np.zeros(T); place = {}
    for z in order:
        p = plan[z]; L, rate = p["L"], p["rate"]
        best = None
        for s in range(0, max(1, span - L + 1)):
            trial = agg.copy(); trial[s:s + L] += rate
            cost = float(np.abs(trial[:span] - target[:span]).sum()) if target is not None else 0.0
            key = (round(cost, 5), round(float(trial[:span].max()), 6),
                   round(float(np.abs(np.diff(trial[:span])).max()), 6), abs(s - p["start0"]))
            if best is None or key < best[0]:
                best = (key, s)
        s = best[1]; place[z] = s; agg[s:s + L] += rate
    return place


def place_bfd(plan, T, span):
    """Best/First-Fit Decreasing：按"高度×时长"（面积）降序，选让峰值最小的第一个可放位置。"""
    order = sorted(plan, key=lambda z: -(plan[z]["rate"] * plan[z]["L"]))
    agg = np.zeros(T); place = {}
    for z in order:
        p = plan[z]; L, rate = p["L"], p["rate"]
        best = None
        for s in range(0, max(1, span - L + 1)):
            trial = agg.copy(); trial[s:s + L] += rate
            key = (round(float(trial[:span].max()), 6),
                   round(float(np.abs(np.diff(trial[:span])).max()), 6), abs(s - p["start0"]))
            if best is None or key < best[0]:
                best = (key, s)
        s = best[1]; place[z] = s; agg[s:s + L] += rate
    return place


def improve_lns(place, plan, T, span, min_flow, iters=4000, seed=0):
    """局部搜索：单口移动 / 双口交换，目标 (空隙, 启停, 峰值, 变幅) 字典序。"""
    rng = np.random.default_rng(seed)

    def score(pl):
        ev = evaluate(pl, plan, T, span)
        pen = max(0.0, min_flow - float(ev["A"][:span].min()))
        return (ev["gaps"], ev["onoff"], round(ev["peak"], 4), round(ev["ramp"], 4), pen)

    cur = dict(place); cur_score = score(cur)
    keys = list(plan)
    for _ in range(iters):
        cand = dict(cur)
        if rng.random() < 0.5:
            z = keys[rng.integers(len(keys))]
            L = plan[z]["L"]
            cand[z] = int(rng.integers(0, max(1, span - L + 1)))
        else:
            a, b = rng.choice(keys, 2, replace=False)
            cand[a], cand[b] = cand[b], cand[a]
            for z in (a, b):
                # 夹到 [0, span-L]：L 可能等于 span，此时只能放 0，绝不能出现负起点
                cand[z] = int(max(0, min(cand[z], span - plan[z]["L"])))
        sc = score(cand)
        if sc < cur_score:
            cur, cur_score = cand, sc
    return cur


# ---------------------------------------------------------------- MILP
def place_milp(plan, T, span, min_flow, w_ramp=0.05, time_limit=120.0):
    from scipy.optimize import milp, LinearConstraint, Bounds
    from scipy.sparse import lil_matrix

    zones = list(plan)
    idx_pairs = []
    for z in zones:
        L = plan[z]["L"]
        for s in range(0, max(1, span - L + 1)):
            idx_pairs.append((z, s))
    nY = len(idx_pairs)
    nP = 1
    nD = max(0, span - 1)
    n = nY + nP + nD
    iP = nY
    iD = nY + 1

    c = np.zeros(n)
    c[iP] = 1.0
    c[iD:iD + nD] = w_ramp

    rows, cols, data = [], [], []
    lb, ub = [], []
    r = 0
    # Σ_s y[z,s] = 1
    per_zone = {}
    for k, (z, s) in enumerate(idx_pairs):
        per_zone.setdefault(z, []).append(k)
    for z, ks in per_zone.items():
        for k in ks:
            rows.append(r); cols.append(k); data.append(1.0)
        lb.append(1.0); ub.append(1.0); r += 1
    # A_t - P <= 0
    for t in range(span):
        for k, (z, s) in enumerate(idx_pairs):
            if s <= t < s + plan[z]["L"]:
                rows.append(r); cols.append(k); data.append(plan[z]["rate"])
        rows.append(r); cols.append(iP); data.append(-1.0)
        lb.append(-np.inf); ub.append(0.0); r += 1
    # -A_t <= -min_flow   （A_t >= min_flow）
    for t in range(span):
        for k, (z, s) in enumerate(idx_pairs):
            if s <= t < s + plan[z]["L"]:
                rows.append(r); cols.append(k); data.append(-plan[z]["rate"])
        lb.append(-np.inf); ub.append(-min_flow); r += 1
    # d_t >= |A_t - A_{t-1}|
    for t in range(1, span):
        # d_t - A_t + A_{t-1} >= 0
        rows.append(r); cols.append(iD + t - 1); data.append(1.0)
        for k, (z, s) in enumerate(idx_pairs):
            if s <= t < s + plan[z]["L"]:
                rows.append(r); cols.append(k); data.append(-plan[z]["rate"])
            if s <= t - 1 < s + plan[z]["L"]:
                rows.append(r); cols.append(k); data.append(plan[z]["rate"])
        lb.append(0.0); ub.append(np.inf); r += 1
        # d_t + A_t - A_{t-1} >= 0
        rows.append(r); cols.append(iD + t - 1); data.append(1.0)
        for k, (z, s) in enumerate(idx_pairs):
            if s <= t < s + plan[z]["L"]:
                rows.append(r); cols.append(k); data.append(plan[z]["rate"])
            if s <= t - 1 < s + plan[z]["L"]:
                rows.append(r); cols.append(k); data.append(-plan[z]["rate"])
        lb.append(0.0); ub.append(np.inf); r += 1

    A = lil_matrix((r, n))
    for i, j, v in zip(rows, cols, data):
        A[i, j] += v
    lc = LinearConstraint(A.tocsr(), np.array(lb), np.array(ub))
    integrality = np.zeros(n)
    integrality[:nY] = 1
    bounds = Bounds(np.zeros(n), np.concatenate([np.ones(nY), [np.inf], np.full(nD, np.inf)]))
    res = milp(c=c, constraints=lc, integrality=integrality, bounds=bounds,
               options=dict(time_limit=time_limit))
    print("   MILP: status=%s 目标=%s" % (res.status, res.fun))
    if res.x is None:
        return None
    place = {}
    per_zone_best = {}
    for k, (z, s) in enumerate(idx_pairs):
        if res.x[k] > 0.5:
            per_zone_best[z] = s
    for z in zones:
        place[z] = per_zone_best.get(z, plan[z]["start0"])
    return place


# ---------------------------------------------------------------- 生成种子
def emit_seed(place, vals, out):
    v = dict(vals)
    for z, s in place.items():
        L = 0
        for t in range(96):
            if v.get("lbbd_x_%d_%d" % (z, t), 0.0) > 0.5:
                L += 1
        # 用原窗口长度重铺
        old = [t for t in range(96) if v.get("lbbd_x_%d_%d" % (z, t), 0.0) > 0.5]
        if not old:
            continue
        L = old[-1] - old[0] + 1
        for t in range(96):
            v["lbbd_x_%d_%d" % (z, t)] = 1.0 if s <= t < s + L else 0.0
            v["lbbd_start_%d_%d" % (z, t)] = 1.0 if t == s else 0.0
            v["lbbd_end_%d_%d" % (z, t)] = 1.0 if t == s + L - 1 else 0.0
    names = np.array(list(v.keys()), dtype=object)
    x = np.array([v[k] for k in names], dtype=float)
    np.savez(out, varnames=names, x=x)
    print("   种子已写出 %s" % out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("plan")
    ap.add_argument("--method", default="all", choices=["greedy", "bfd", "lns", "milp", "all"])
    ap.add_argument("--span", default="0:48")
    ap.add_argument("--min-flow", type=float, default=0.5)
    ap.add_argument("--w-ramp", type=float, default=0.05)
    ap.add_argument("--emit-seed", default=None, help="把最优方案写成种子 npz")
    args = ap.parse_args()
    a, b = [int(x) for x in args.span.split(":")]
    span = b - a
    plan, T, vals = load_plan(args.plan)
    print("分水口 %d 个；窗口长度分布 %s" %
          (len(plan), dict(sorted(__import__("collections").Counter(p["L"] for p in plan.values()).items()))))

    cand = {}
    if args.method in ("greedy", "all"):
        t0 = time.time(); cand["greedy"] = place_greedy(plan, T, span)
        print("greedy 完成 %.1fs" % (time.time() - t0))
    if args.method in ("bfd", "all"):
        t0 = time.time(); cand["bfd"] = place_bfd(plan, T, span)
        print("bfd 完成 %.1fs" % (time.time() - t0))
    if args.method in ("lns", "all"):
        base = cand.get("bfd") or place_bfd(plan, T, span)
        t0 = time.time(); cand["lns"] = improve_lns(base, plan, T, span, args.min_flow)
        print("lns 完成 %.1fs" % (time.time() - t0))
    if args.method in ("milp", "all"):
        t0 = time.time()
        m = place_milp(plan, T, span, args.min_flow, args.w_ramp)
        if m:
            cand["milp"] = m
        print("milp 完成 %.1fs" % (time.time() - t0))

    print("\n%-8s %8s %8s %8s %8s %8s" % ("方法", "峰值", "最大变幅", "启停", "空档", "CV"))
    best, best_key = None, None
    for name, place in cand.items():
        ev = evaluate(place, plan, T, span)
        print("%-8s %8.2f %8.2f %8d %8d %8.3f" %
              (name, ev["peak"], ev["ramp"], ev["onoff"], ev["gaps"], ev["cv"]))
        key = (ev["gaps"], ev["onoff"], round(ev["peak"], 2))
        if best_key is None or key < best_key:
            best_key, best = key, name
    if best and args.emit_seed:
        print("\n最优=%s → 生成种子" % best)
        emit_seed(cand[best], vals, args.emit_seed)
    if best:
        print("最优方法：%s（判据：空档 → 启停 → 峰值）" % best)


if __name__ == "__main__":
    main()
