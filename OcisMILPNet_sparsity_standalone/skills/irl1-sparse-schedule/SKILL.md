---
name: irl1-sparse-schedule
description: How the OcisMILPNet sparsity solver turns a flat "every gate open all day" plan into a sparse gate schedule, using IRL1 reweighting plus a hard active-prefix deadline. Use when modifying, debugging, or explaining the sparsity loop in src/ocis_scip_utils.cpp (MILP_ocis_solver_LP_PathwaysPlanning_sparsity), or when a schedule is too flat, too slow, or goes infeasible during compression.
---

# IRL1 sparse scheduling in OcisMILPNet

The standalone sparsity solver takes a canal-delivery LP that reaches its delivery
volumes and then rewrites the objective, round after round, until each gate opens
for as few periods as possible. This skill documents the mechanism, the invariants
it depends on, and the traps that make it fail.

## The problem it solves

Every demand gate has a fixed volume `W_input` (a hard equality `W(i) == W_input`).
Left alone, the LP spreads that volume evenly across the whole horizon, because flat
flow minimises the flow-variation penalty. The result is operationally useless: every
gate open at 10% for 24 hours instead of a few gates open at full flow for a short
window.

## The three mechanisms

All three live inside the `if (input_param.W_based_optimalAllocation == 1)` block of
`src/ocis_scip_utils.cpp`.

### 1. Hard active-prefix deadline (does the real work)

`deadline[i]` is the last period gate `i` may be active in. Everything after it is
pinned to zero:

```cpp
for (int compact_j = gate_deadline(compact_i) + 1; compact_j < time_vars; ++compact_j) {
    SCIPchgVarUb(scip, Q(compact_i, compact_j), 0.0);  // hard zero
    SCIPchgVarObj(scip, Q(compact_i, compact_j), 0.0);
}
```

Because the volume equality still holds, the gate must deliver the same `W_input`
inside a shorter window, so its flow has to rise. The deadline is the compression.

Two modes, selected by `OCIS_PER_GATE_DEADLINE=1`:

- **global** (default): one shared `allowed_max_j_global` for every gate.
- **per-gate**: `allowed_max_j[i]` per gate, so a gate that needs the whole horizon
  does not hold back gates that could finish much earlier.

### 2. IRL1 reweighting (decides *which* periods stay open)

Reweighted every iteration by convex-concave regularisation, not by a fresh model:

```cpp
r_weight = C_scale / (abs_value + epsilon_irl1);   // small flow -> big penalty
r_weight = min(r_weight, max_weight);              // numerical cap
```

First iteration uses a static penalty (`iter == 0`); from `iter >= 1` the weights
come from the previous solution. A hard-thresholding pass then removes what the
weights made small:

```cpp
if (iter >= 1 && abs_value <= zero_tolerance) {
    SCIPchgVarUb(scip, Q(i, j), 0.0);   // prune from the search space
}
```

### 3. Early-delivery bias (moves the window to the front)

```cpp
SCIPchgVarObj(scip, Q(i, j), early_delivery_weight * lateness / flow_scale);
```

`lateness = j / (time_vars - 1)`, so late periods are expensive. Since `W` is fixed,
this advances the same task volume rather than shrinking it.

## The invariant that matters most: `L0_num`

```
L0_num        = W_input / (maxFlow * dt)        // periods needed at full flow
floor_periods = ceil(L0_num)                    // minimum active periods
lower bound   = ceil(L0_num) - 1                // minimum deadline index
```

`W_input` is delivered as `sum_j dt * Q(i,j)` with `0 <= Q(i,j) <= maxFlow`, so:

- **`ceil(L0_num)` is a hard lower bound** on active periods. No schedule can beat it.
- **It is necessary, not sufficient.** Setting `deadline == ceil(L0_num) - 1` forces
  `Q == maxFlow` in *every* period of the window. Any additional constraint on those
  periods (a prescribed initial flow, a pool balance, a level target) then makes the
  model infeasible. This is the single most common cause of "compression made it
  infeasible".

Treat `L0_num` as the target and the floor, never as the answer. See
`references/compression-and-infeasibility.md`.

## Algorithm shape

```
solve full model                     -> reference feasible plan
loop:
    reset model, keeping the solution
    back up Q upper bounds            -> so this round's zeroing can be undone
    pin Q to zero after each gate's deadline
    reweight Q / QGap / fabs_dQ / fabs_dy from the previous solution
    solve
    if infeasible:
        restore the Q bounds, retry once with hard fixing skipped
        if still infeasible: stop
    measure the last active period per gate
    tighten deadlines (never below each gate's floor)
```

## Traps

1. **A deadline is a ceiling, not a target.** `allowed_max_j[i] = last_active_j`
   does not force the gate to shrink; it only permits the solver to do so. Measuring
   a schedule and calling the measurement "the compression" is wrong. Measure the
   produced schedule (`[schedule]` output), not the deadline bookkeeping (`[deadline]`).

2. **The recovery solve proves nothing about the prefix.** After infeasibility the
   retry runs with the hard fixing *skipped*, so the prefix it reports cannot be
   active in that solve was never clamped. Breaking out of the loop on that
   measurement (the `[IRL1] minimum feasible active prefix found` path) terminates
   with the full horizon and no compression. `OCIS_NO_EARLY_PREFIX_STOP=1` ignores it.

3. **Capping demand at exactly 100% of capacity is itself infeasible.** If
   `W_input == maxFlow * dt * time_vars` the only solution is `Q == maxFlow` in every
   period, leaving no slack for the pool balance. A cap must leave a margin; 0.99 is
   what the current `[W_capacity]` pass uses. A side effect: every capped gate then
   needs the *entire* horizon and cannot be compressed at all.

4. **`zero_tolerance` pruning is irreversible within a round.** Once `Q(i,j)` is
   pinned to zero it cannot come back until the model is reset. On a retry, skip it.

5. **Volume conventions change the floor.** `W_input` is assembled from a series;
   if that series is sampled at a different interval than `dt`, the volume — and with
   it `L0_num` and the whole compression budget — is wrong by that ratio. Check the
   sampling interval before believing any compression number.

## Switches

| Env var | Effect |
|---|---|
| `OCIS_PER_GATE_DEADLINE=1` | per-gate deadlines instead of one global scalar |
| `OCIS_NO_EARLY_PREFIX_STOP=1` | keep tightening past the recovery-solve break |
| `OCIS_SKIP_W_CONS=1` | drop all hard `W == W_input` equalities |
| `OCIS_SKIP_PINNED_W_CONS=1` | drop only the equalities sitting at the deliverable limit |
| `OCIS_SKIP_BALANCE_CONS=1` | drop pool mass balances |
| `OCIS_SKIP_YGAP_CONS=1` | drop pool level-gap constraints |

The `OCIS_SKIP_*` family is a bisection tool: dropping one constraint family at a time
and seeing which makes the model solvable localises an infeasibility far faster than
reading the model. Start with `OCIS_SKIP_PINNED_W_CONS` — if that fixes it, the
problem is a deadline or a cap sitting exactly at a physical limit.

## Reference

- `references/compression-and-infeasibility.md` — worked diagnosis: how to tell a
  deadline problem from a cap problem from a balance problem.
