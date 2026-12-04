# LP 引导种子（LP-guided MIP start）

把"解 LP → 修成整数时刻表 → 校正最小开启流量 → 作为 MIP start"这条链路工具化。
它解决的问题：SCIP 自带的 SoPlex 在 96 时段主问题上根 LP 解不动（22 s 内不收敛），
求解 30–300 s 只拿到 16 % 的劣质可行点；同一份 LP 给 HiGHS 只需约 10 s，
修成整数后能到 93 %（水力校验通过后实际交付 91.7 %）。

## 前置

- Python 3 + `numpy` / `scipy`（本机用 `E:\Anaconda\python.exe`）
- 求解版 exe（`src/test.cpp` 的宏为 `OCIS_PathwaysPlanning_EXPORTX_TEST`）
- 一个 case 目录，含 `OCIS_dataConfig.json`（`dirpath` 指向 case）

## 三步

```bash
# 0) 目录
cd <repo>
WORK=tmp/lp_seed_case
mkdir -p $WORK

# 1) dump 主问题 LP（dump 完自动退出，约 2 秒；不需要手动杀进程）
cd <run_dir>   # 内含 exe 与 ../../data/<case>/OCIS_dataConfig.json
OCIS_LBBD_WRITE_MASTER_PREFIX="<repo>/$WORK/master" OCIS_LBBD_DUMP_MASTER_ONLY=1 ./OcisMILPNet.exe
#   → $WORK/master-1-service.lp

# 2) LP 松弛 + 整数修复 → 种子
python tools/lp_seed/lp_solve_repair.py "$WORK/master-1-service.lp" "$WORK/seed_v1.txt"

# 3) 送进 SP 校验；若 SP 判不可行，用 q_lower 校正后重解
OCIS_LBBD_SEED_SOLUTION="$WORK/seed_v1.txt" OCIS_LBBD_SEED_AS_ANSWER=1 \
  OCIS_LBBD_WRITE_SP_PREFIX="$WORK/sp" timeout 90 ./OcisMILPNet.exe > "$WORK/sp_probe.log" 2>&1
#   若日志出现 [LBBD][Precheck] retained hydraulic incumbent → 直接可用

# 3b) SP 否决时：抬高 q 下界到 SP 的 min_open_q，再解一次
python tools/lp_seed/fix_minq.py "$WORK/master-1-service.lp" "$WORK/sp-sp.lp" \
        "$WORK/seed_v1.txt" "$WORK/seed_final.txt"
#   用 seed_final.txt 重跑第 3 步，应出现 retained hydraulic incumbent

# 诊断（可选）：SP 为什么不可行 —— 弹性 LP 定位冲突约束
python tools/lp_seed/sp_diag.py "$WORK/sp-sp.lp"
```

## 接进正式跑（不需要环境变量）

`input/input.json` 的 `CalculationParams` 里加：

```json
{
  "lp_seed_file": "D:/path/to/seed_final.txt",
  "lp_seed_as_answer": 0,          // 0 = 仅作 MIP start；1 = 直接作为本轮 master 答案
  "strict_min_open_flow": 1        // 让 master 与 SP 用同一条"最小开启流量"规则
}
```

- `lp_seed_file`：程序启动时读入，作为 master 的部分 MIP start（`[LBBD][Seed] ... stored=1`）。
- `lp_seed_as_answer=1`：跳过 master 搜索，直接把种子交给详细 SP 校验。
- `strict_min_open_flow=1`：master 侧直接加 `q >= zone_min_open_q(z,t) * x[z,t]`
  （与 SP 的 `lbbd_sp_q_lower` 一致），消除"master 说可行、SP 判不可行"。

## 实测（data/202611021652591764，96 时段）

| 配置 | 交付率 |
|---|---:|
| 原流程 | 16.09 % |
| 种子仅作 MIP start | 84.95 % |
| 种子作答案（q 未校正） | 91.96 %（需放宽 min_open） |
| 种子作答案 + q 校正 | 91.70 %（严格规则下直接通过） |

## 注意

- `sp_diag.py` 走"弹性 LP"：给每条约束加非负松弛、代价 1，最小化总违反；
  违反量大的约束族就是冲突源。变量界（bounds）不在惩罚范围内，必要时结合 master LP 一起看。
- 种子文件格式为每行 `变量名 值`，名字必须与 SCIP 变量名一致
  （`lbbd_alpha_<z>`、`lbbd_x_<z>_<t>`、`lbbd_master_q_<z>_<t>` 等）。
- 全量种子约 7.4 万个变量、1.9 MB；缺变量时按"未设置"处理（SCIP 会补全）。

---

## 方案 B：进程内自动生成（`lp_seed_auto`，不需要 Python）

HiGHS 已经以**动态库**形式接进工程（`third_party/highs/`，MIT 许可，v1.15.1），
在 `src/lp_seed_highs.cpp` 里用**C 接口**调用（避免 MSVC 工具集差异的 ABI 问题）。

配置：

```json
"lp_seed_auto": 1,
"lp_seed_as_answer": 1,
"smooth_control_flows": 1
```

运行时就地完成：dump 主问题 LP → HiGHS 解 LP 松弛（清掉整数标记）→ 每 zone 取
"最大连续窗口"把 x/start/end 固定 → 按 `zone_min_open_q` 收紧 q 下界 → 重解 →
把解当 master 答案 → SP 校验 → 平滑 → 导出。**没有外部脚本、没有种子文件。**

实测（`data/202611021652591764`，`strict_min_open_flow=1`）：

| 指标 | 进程内自动 | 文件种子（方案 A） |
|---|---:|---:|
| 交付率 | **92.93 %** | 91.70 % |
| 墙钟 | 229 s | 54 s |
| 孤立供水段 | 9 | 1 |
| 段长中位 | 6 h | 9 h |
| 峰值 | 54.6 m³/s | 50.7 m³/s |

慢是因为第 1、2 轮 attempt（`min_open_delivery_ratio=0.5` 的 α 下界）固定窗口后
不可行，白跑了。要最快仍然用方案 A（把种子落盘成 `input/lp_seed.txt`）。

构建依赖（一次性）：

```bash
# 解压官方 Windows 包到 third_party/highs（需要 include/ + lib/highs.lib + bin/highs.dll）
# CMake 自动检测：有 lib/highs.lib 就定义 OCIS_HAVE_HIGHS=1 并复制 highs.dll 到 exe 旁
/e/Cmake/bin/cmake -S . -B build_manual_no_waga -A x64
bash tmp/build_lbbd.sh
```

坑：

1. **不要用 static-mit 包**：它是 VS2022 构建，VS2019 链接会报
   `unresolved external std::_Min_element_unchecked...`。用动态包 + C 接口 + `highs.dll`。
2. `SCIPwriteOrigProblem(..., "lp")` 导出的文件**带整数标记**（29,376 个 0/1），
   不 `Highs_clearIntegrality()` 就会变成解 MIP，几十分钟不返回。
3. `kHighsInf` 是 C++ 头里的常量，C 接口下用 `1.0e30`。
