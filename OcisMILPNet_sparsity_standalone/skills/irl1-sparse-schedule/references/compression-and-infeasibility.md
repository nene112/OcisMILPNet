# Diagnosing compression infeasibility

When a compression round turns the model infeasible, it is almost always one of three
things. The `OCIS_SKIP_*` switches separate them in a few runs.

## Step 0 — is the infeasibility pre-existing?

Run with every switch off. If the *first* solve (the one before the IRL1 loop, labelled
`[Solve Label] find optimal solution`) fails, compression is not the culprit at all —
go to "cap or volume problem" below.

If the first solve is fine and a later round reports `[IRL1] iter = N 无可用解，status = 2`,
it is a deadline problem.

## Step 1 — bisect the family

| Observation | Conclusion |
|---|---|
| `OCIS_SKIP_PINNED_W_CONS=1` makes it solvable | a deadline or cap sits exactly at a physical limit |
| Only `OCIS_SKIP_W_CONS=1` makes it solvable | the hard volume equalities are over-constrained |
| `OCIS_SKIP_BALANCE_CONS=1` or `OCIS_SKIP_YGAP_CONS=1` needed | water-level coupling, not delivery |

`OCIS_SKIP_PINNED_W_CONS` is the high-value one: it drops only the `W == W_input`
equalities whose required volume reaches the deliverable limit. Those force
`Q == maxFlow` in every period and leave the gate no slack, which is invisible in the
LP text but fatal in combination with anything else.

## Cap or volume problem

Symptom: the *first* solve is `status=2`.

Check for a required volume above what the gate can physically pass:

```
deliverable = maxFlow * dt * time_vars
```

Find the offending gates by searching the dumped model for `W_*_hard_cons` equalities
and comparing each right-hand side with `maxFlow` for the same gate index
(`0 <= Q_<i>_0 <= maxFlow` in the bounds section).

Two sub-cases with different fixes:

- **`required > deliverable`** — genuinely over capacity. Cap it. The current
  `[W_capacity]` pass does this at 0.99 of the limit and logs every gate it touched.
- **`required == deliverable`** — physically reachable but only by running at exactly
  `maxFlow` for every period. Cap it slightly below, or the pool balance and boundary
  conditions have no room and the model is infeasible even though the arithmetic says
  "fits".

## Deadline problem

Symptom: the first solve is optimal, a later round is infeasible.

The deadline itself is the suspect only when it dips below a gate's floor:

```
floor per gate = ceil(W_input / (maxFlow * dt)) - 1      // index form
```

Clamping every `allowed_max_j[i]` at `max(floor[i], measured_last_active)` makes this
class of infeasibility unreachable by construction. If it still happens with the clamp
in place, the floor is computed from the wrong `W_input` — go back to Step 0 and check
the volume convention.

## Confirming the diagnosis

Do not trust a reported prefix. The recovery solve runs with the hard fixing skipped,
so its measurement is not evidence of a minimal prefix. Confirm with the produced
schedule instead:

```
[schedule] demand_gates=N active_periods=X floor_periods=Y at_floor=Z
```

`active_periods - floor_periods` is the real remaining compression budget. If it is
small, the schedule is already near-optimal and further rounds are wasted work; if it
is large while `at_floor` is small, the deadline is not binding and the tightening step
is not reaching the right gates.

## Reading the numbers

`[deadline]` reports each gate's *allowed* window relative to its floor — bookkeeping.
`[schedule]` reports what the solver actually used. They are different quantities and
can disagree substantially; only `[schedule]` answers "is the plan sparse".
