# ns-3.44 with BBRv2 — TCP BBRv1 vs BBRv2 in ns-3

This repository is a copy of the **ns-allinone-3.44** distribution of the
[ns-3 network simulator](https://www.nsnam.org) with **BBRv2 merged into the
TCP BBR implementation**, so that BBRv1 and BBRv2 can be simulated and compared
within the same ns-3 release.

Stock ns-3.44 ships only **BBRv1**. The BBRv2 logic here was ported from the
reference implementation
[lanigan23/BBRv2-Eval-ns-3](https://github.com/lanigan23/BBRv2-Eval-ns-3)
(which targets ns-3.27) and adapted properly to the ns-3.44 APIs with change in the probeRTT functions (now it goes to hild the BDP)

---

## What was integrated

`src/internet/model/tcp-bbr.{cc,h}` is now a **single merged `TcpBbr` class**
that supports both BBRv1 and BBRv2 (plus a few research variants). The original
ns-3.44 BBRv1 sources are preserved as `tcp-bbr.{cc,h}.bak`.

### Selecting the variant

The variant is chosen through the `BBRVariant` attribute on `ns3::TcpBbr`:

| Attribute value | Variant                       |
|-----------------|-------------------------------|
| `"BBR"`         | BBRv1 (default)               |
| `"BBR V2"`      | BBRv2                         |
| `"BBR Prime"`   | BBR Prime (research variant)  |
| `"BBR Plus"`    | BBR Plus (research variant)   |
| `"BBR+"`        | BBR HSR (research variant)    |
| `"Delay-BBR"`   | Delay-BBR (research variant)  |

```cpp
Config::SetDefault("ns3::TcpBbr::BBRVariant", StringValue("BBR V2"));
```

### BBRv2 mechanisms added

- Conservative/optimistic bounds on bandwidth and inflight
  (`bw_lo`/`bw_hi`, `inflight_lo`/`inflight_hi`)
- Per-round and per-cycle loss/ECN accounting
- ProbeBW sub-phases (DOWN / CRUISE / REFILL / UP) with `inflight_hi` probing
- Loss-responsive inflight capping (the core of BBRv2's behaviour)
- A corrected **BBRv2 ProbeRTT** (see below)

> **ECN note:** ECN-CE accounting (`m_deliveredEce`) is intentionally stubbed,
> because the ns-3.27 fork relied on custom `TcpSocketState`/rate-sample fields
> absent in ns-3.44. This is inert for the included scenarios (ECN disabled,
> DropTail queues do not mark ECN). The import was verified faithful against
> upstream apart from this; all other differences are pure ns-3.27 → ns-3.44 API
> renames.

### Bug fixed during integration

BBRv2 **ProbeRTT was not implemented** in the ported code: `ModulateCwndForProbeRTT`
crashed `cwnd` to `m_minPipeCwnd` (BBRv1 style) for BBRv2, so v2's ProbeRTT dips
were as deep as v1's. Real BBRv2 holds ≈ 0.5·BDP during ProbeRTT
(`probe_rtt_cwnd_gain`). The fix adds BBRv2 branches in `ModulateCwndForProbeRTT`
and in `HandleProbeRTT`'s entry gate (start the 200 ms timer when
`inflight ≤ 0.5·BDP`, not at `minPipeCwnd`, otherwise v2 sticks in ProbeRTT
forever). This is an improvement over upstream, which had the same bug.

---

## Key files

| Path                                         | Purpose                                          |
|----------------------------------------------|--------------------------------------------------|
| `ns-3.44/src/internet/model/tcp-bbr.{cc,h}`  | Merged BBRv1/BBRv2 implementation                |
| `ns-3.44/src/internet/model/tcp-bbr.{cc,h}.bak` | Original ns-3.44 BBRv1 (backup)               |
| `ns-3.44/src/internet/test/tcp-bbr-test.cc`  | BBR unit test                                    |
| `ns-3.44/scratch/bbr-comparison.cc`          | Single-flow BBRv1 vs BBRv2 vs CUBIC comparison   |
| `ns-3.44/scratch/bbr-fairness.cc`            | Dumbbell fairness: 1 BBR flow vs 1 CUBIC flow    |

---

## Building

From the `ns-3.44/` directory:

```bash
cd ns-3.44
./ns3 configure --enable-examples --enable-tests
./ns3 build
```

Build only a single scenario:

```bash
./ns3 build bbr-comparison
./ns3 build bbr-fairness
```

---

## Running the simulations

Both scenarios write CSV output to the current working directory, so run each
version from a **separate directory** to avoid clobbering results.

### Single-flow comparison (`bbr-comparison.cc`)

Topology: sender → router → receiver, bottleneck 10 Mbps / 50 ms, bounded
DropTail queue.

```bash
# BBRv1
./ns3 run "bbr-comparison --tcpVariant=bbr --queueSize=100p"
# BBRv2
./ns3 run "bbr-comparison --tcpVariant=bbrv2 --queueSize=100p"
# CUBIC baseline
./ns3 run "bbr-comparison --tcpVariant=cubic --queueSize=100p"
```

Flags: `--tcpVariant=bbr|bbrv2|cubic`, `--queueSize=<e.g. 100p or 64000B>`.

### Fairness vs CUBIC (`bbr-fairness.cc`)

Dumbbell topology, one BBR flow competing with one CUBIC flow over a shared
10 Mbps / 50 ms bottleneck. Reports per-flow goodput and the Jain fairness index.

```bash
./ns3 run "bbr-fairness --bbrVersion=v1 --queueSize=50p --simTime=60"
./ns3 run "bbr-fairness --bbrVersion=v2 --queueSize=50p --simTime=60"
```

Flags: `--bbrVersion=v1|v2`, `--queueSize=<e.g. 50p>`, `--simTime=<seconds>`.

---

## Results summary

On a **saturated single-flow link**, BBRv2 reaches roughly the same throughput
as BBRv1 (≈ 9.3–9.4 Mbps — the link is the cap) but with **much lower queueing
and far fewer losses**. With a 20-packet bottleneck queue: BBRv1 ≈ 1701
retransmissions vs BBRv2 ≈ 38; v2 RTT ≈ 107 ms (near the 102 ms base) vs v1
≈ 123 ms — confirming `inflight_hi` loss-capping is active.

In the **fairness scenario** (DropTail, no AQM), BBRv2 is consistently *more
deferential* to CUBIC (it cedes bandwidth), as expected from its
loss-responsive / inflight-capped design.

These results match the literature: BBRv2 is intentionally **less aggressive**
than BBRv1 and trades single-flow throughput for **lower loss, lower latency,
and better coexistence** — e.g. Drucker et al., *BBR vs BBRv2* (COMSNETS 2024);
Gomez et al., *Understanding BBRv2 using FABRIC*; ESnet/Dropbox
(arXiv:2008.07699).

---

## Possible extensions

- **Adaptive BBRv2** (Stony Brook): reset `inflight_hi`/`bw_hi` to the max-bw
  estimate each cycle instead of decrementing under persistent loss, to recover
  goodput while keeping fairness. Small change in `AdaptUpperBounds` /
  `UpdateCyclePhase`.
- AQM scenarios (CoDel / RED), N-vs-N flow fairness, and buffer sweeps.

- BBR version 3 addition:
  Sources:
  Aruuni/ns3-bbrv3 (https://github.com/Aruuni/ns3-bbrv3)
  google/bbr (v3 branch) (https://github.com/google/bbr/tree/v3)
  BBRv3 open-source release announcement (IETF 117) (https://groups.google.com/g/bbr-dev/c/X3AHtx3_tG8)
  ns-3 TCP models (BBR support) (https://www.nsnam.org/docs/models/html/tcp.html)


---

## About ns-allinone

This tree also contains the standard ns-allinone components
([NetAnim](https://gitlab.com/nsnam/netanim/) and the
[bake](https://www.gitlab.com/nsnam/bake/) build tool). To build the whole
distribution at once:

```bash
./build.py --enable-examples --enable-tests
```

See the [ns-3 tutorial](https://www.nsnam.org/documentation/) for general ns-3
usage. Build artifacts (`build/`, `cmake-cache/`) and regenerated simulation
outputs (`results/`, `*.csv`) are excluded from version control via `.gitignore`.
