# -*- coding: utf-8 -*-
"""把某个窗口布局（npz 里的 x/start/end）钉死后重解 master LP，检查可行性与满额服务。

这是"装箱 → LP 固定布局回解"那一步；不改任何约束，只做校验。
用法：python tools/lp_seed/verify_lp_windows.py <lp> <placement.npz>
"""
import sys
import numpy as np
import lp_lib


def main():
    lp_path, npz_path = sys.argv[1], sys.argv[2]
    lp = lp_lib.parse(lp_path)
    var, idx = lp["varnames"], lp["idx"]
    d = np.load(npz_path, allow_pickle=True)
    vals = dict(zip(d["varnames"], d["x"]))
    bounds = [list(lp["defs"][v]) for v in var]
    fixed = 0
    for v, val in vals.items():
        j = idx.get(v)
        if j is None:
            continue
        if v.startswith(("lbbd_x_", "lbbd_start_", "lbbd_end_")):
            bounds[j] = [float(val), float(val)]
            fixed += 1
    print("钉死 %d 个 0/1 变量" % fixed)
    res = lp_lib.solve(lp, bounds=[tuple(b) for b in bounds])
    print("LP status=%s" % res.status)
    if res.status != 0:
        print("该布局在 master 里不可行 → 需要收缩窗口或放宽其它约束")
        return 1
    full = sum(-v for k, v in lp["obj"].items()
               if k.startswith("lbbd_alpha_") and k.rsplit("_", 1)[-1].isdigit())
    print("加权服务 = %.0f = 满额 %.2f%%" % (-res.fun, -res.fun / full * 100))
    zero = [k for k in lp["obj"] if k.startswith("lbbd_alpha_")]
    al = {k: res.x[idx[k]] for k in zero}
    z0 = [k for k, v in al.items() if v < 1e-9]
    print("alpha=0 的 zone：%d 个 %s" % (len(z0), sorted(x.rsplit('_', 1)[-1] for x in z0)[:12]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
