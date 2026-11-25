# ns-3.44 with BBRv2 — TCP BBRv1 vs BBRv2 in ns-3

This repository is a copy of the **ns-allinone-3.44** distribution of the
[ns-3 network simulator](https://www.nsnam.org) with **BBRv2 merged into the
TCP BBR implementation**, so that BBRv1 and BBRv2 can be simulated and compared
within the same ns-3 release. It also contains the simulation programs of the
study *Comparative Study of BBR Congestion Control Algorithm Versions Using the
ns-3 Network Simulator*.

Stock ns-3.44 ships only **BBRv1**. The BBRv2 logic was ported from the
reference implementation
[lanigan23/BBRv2-Eval-ns-3](https://github.com/lanigan23/BBRv2-Eval-ns-3)
(which targets ns-3.27), adapted to the ns-3.44 APIs, and then corrected
against the BBRv2 design and the Linux implementation (see below).

---

## What was integrated

`src/internet/model/tcp-bbr.{cc,h}` is a **single merged `TcpBbr` class**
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
// optional: BBRv2 reacts to ECN marks (ECN must also be enabled on the sockets)
Config::SetDefault("ns3::TcpBbr::EnableEcn", BooleanValue(true));
Config::SetDefault("ns3::TcpSocketBase::UseEcn", StringValue("On"));
```

### BBRv2 mechanisms

- Upper and lower bounds on bandwidth and data in flight
  (`bw_lo`/`bw_hi`, `inflight_lo`/`inflight_hi`), with 15% headroom while cruising
- Loss rate per round trip (2% threshold) and ECN mark ratio per round trip (50% threshold)
- Exit from Startup on excessive loss or ECN
- ProbeBW phases DOWN / CRUISE / REFILL / UP, with a randomised 2–3 s wait between probes
- ProbeRTT every 5 s with a window of BDP/2
- A `BbrPhase` trace source that reports every change of state, ProbeBW phase and `inflight_hi`

### Corrections to the model

Validating the ported model against the BBRv2 design and the Linux
implementation exposed several defects, all corrected here:

- constants written as integer divisions (`3/10`, `2/100`, …) evaluated to 0, which disabled
  β, the loss threshold, the headroom and the ECN parameters;
- ECN accounting was stubbed out; it is now implemented;
- `inflight_hi` growth in the UP phase was not accounted per acknowledged packet and could stall;
- the congestion window was not restored at the end of fast recovery and collapsed to 4 packets
  after every loss episode (**this affected BBRv1 too**);
- BBRv2 ProbeRTT fell to 4 packets like BBRv1 (now BDP/2, every 5 s);
- the BBRv2 cwnd gain was never set in ProbeBW (now 2);
- the wait between bandwidth probes was one round trip instead of 2–3 s;
- the 2% loss threshold was applied to the losses of a single ACK instead of a round trip
  (the socket now keeps a running count of lost bytes for this, `TcpSocketState::m_lostBytesTotal`);
- the DOWN phase ended after one round trip even if the queue had not drained.

Known simplifications: the minimum-RTT filter of BBRv2 uses the same 5 s window
as its ProbeRTT timer, Startup uses the BBRv1 cwnd gain of 2.89, and after
excessive loss `inflight_hi` is set from the data in flight when the loss is
detected (Linux uses the data in flight when the lost packet was sent).

---

## Key files

| Path                                                   | Purpose                                                    |
|--------------------------------------------------------|------------------------------------------------------------|
| `ns-3.44/src/internet/model/tcp-bbr.{cc,h}`            | Merged BBRv1/BBRv2 implementation                          |
| `ns-3.44/src/internet/model/tcp-bbr.{cc,h}.bak`        | Original ns-3.44 BBRv1 (backup)                            |
| `ns-3.44/src/internet/model/tcp-socket-state.{h,cc}`, `tcp-socket-base.cc` | Running count of lost bytes (used by BBRv2) |
| `ns-3.44/scratch/bbr-comparison.cc`                    | One flow over a drop-tail bottleneck (BBRv1, BBRv2 or CUBIC) |
| `ns-3.44/scratch/bbr-rtt-fairness.cc`                  | Two flows of one algorithm, RTT 10 ms vs 100 ms            |
| `ns-3.44/scratch/bbr-fairness.cc`                      | One BBR flow against one CUBIC flow                        |
| `ns-3.44/scratch/bbr-multiflow.cc`                     | N flows with their own algorithm, RTT and start time; RED or FIFO bottleneck, optional ECN |
| `ns-3.44/src/internet/test/tcp-bbr-test.cc`            | BBR unit test                                              |

---

## Building

From the `ns-3.44/` directory:

```bash
cd ns-3.44
./ns3 configure --enable-examples --enable-tests
./ns3 build bbr-comparison bbr-fairness bbr-rtt-fairness bbr-multiflow
```

---

## Running the simulations

Every program writes CSV files to the current directory, so run each case from
its own directory.

| Program            | Topology                                                      | Main options |
|--------------------|---------------------------------------------------------------|--------------|
| `bbr-comparison`   | sender → router → receiver; bottleneck 10 Mbps / 50 ms, base RTT 104 ms | `--tcpVariant=bbr\|bbrv2\|cubic`, `--queueSize=<N>p`, `--tpInterval=<s>` |
| `bbr-rtt-fairness` | dumbbell, bottleneck 10 Mbps / 2 ms, RTT 10 ms and 100 ms     | `--tcpVariant`, `--queueSize`, `--simTime` |
| `bbr-fairness`     | dumbbell, bottleneck 10 Mbps / 50 ms, one BBR and one CUBIC flow | `--bbrVersion=v1\|v2`, `--queueSize`, `--simTime` |
| `bbr-multiflow`    | dumbbell, bottleneck 10 Mbps / 2 ms, any number of flows      | `--variant=bbr\|bbrv2`, `--ccas=bbr,cubic,…`, `--rtts=<ms,…>`, `--starts=<s,…>`, `--queue=red\|fifo`, `--qLimit`, `--minTh`, `--maxTh`, `--lInterm`, `--ecn`, `--simTime`, `--interval`, `--RngRun` |

```bash
./ns3 run "bbr-comparison --tcpVariant=bbrv2 --queueSize=20p"
./ns3 run "bbr-rtt-fairness --tcpVariant=bbr --queueSize=200p"
./ns3 run "bbr-fairness --bbrVersion=v2 --queueSize=50p"
./ns3 run "bbr-multiflow --variant=bbrv2 --ccas=bbr,bbr,bbr,bbr,bbr --ecn=1"
```

The three single-flow and two-flow programs remove the default queue discipline
of ns-3 (FQ-CoDel) from the bottleneck, so the bottleneck is a pure drop-tail
queue of the given size. `bbr-multiflow` installs a RED queue (default: limit
330 packets, thresholds 40 and 120 packets, maximum probability 10%) or a FIFO
queue, and writes goodput, link throughput, queue length, drops and marks, and
per-flow cwnd, RTT, retransmissions and BBR phases.

### Simulations of the study

The study consists of 82 runs. Five-flow fairness scenarios are repeated with
five random seeds (`--RngRun=1…5`).

| Experiment | Program and options | Runs |
|------------|---------------------|-----:|
| Queue build-up and ProbeRTT, one flow | `bbr-comparison --tcpVariant={bbr,bbrv2,cubic} --queueSize=200p --tpInterval=0.05` | 3 |
| Shallow buffer, one flow | `bbr-comparison --tcpVariant={bbr,bbrv2,cubic} --queueSize=20p --tpInterval=0.5` | 3 |
| Buffer sweep, one flow | `bbr-comparison --tcpVariant={bbr,bbrv2} --queueSize={10,20,35,50,80,120}p` | 12 |
| RTT fairness, two flows | `bbr-rtt-fairness --tcpVariant={bbr,bbrv2} --queueSize={50p,200p}` | 4 |
| Coexistence with CUBIC, two flows | `bbr-fairness --bbrVersion={v1,v2} --queueSize={5p,50p,200p}` | 6 |
| Five flows, same RTT | `bbr-multiflow --variant={bbr,bbrv2} --ccas=bbr,bbr,bbr,bbr,bbr --starts=1,2,3,4,5 --interval=0.05` | 10 |
| RTT unfairness, five flows | `bbr-multiflow --variant={bbr,bbrv2} --ccas=bbr,bbr,bbr,bbr,bbr --rtts=20,40,60,80,100` | 10 |
| Coexistence, 1 BBR + 4 CUBIC | `bbr-multiflow --variant={bbr,bbrv2} --ccas=bbr,cubic,cubic,cubic,cubic` | 10 |
| Flows joining every 15 s | `bbr-multiflow --variant=bbrv2 --ccas=bbr,bbr,bbr,bbr,bbr --starts=1,16,31,46,61 --simTime=120` | 5 |
| ECN off / on (steep RED) | `bbr-multiflow --variant={bbr,bbrv2} --ccas=bbr,bbr,bbr,bbr,bbr --starts=1,2,3,4,5 --minTh=20 --maxTh=40 --lInterm=1 --ecn={0,1}` | 4 |
| Shallow buffers, five flows | `bbr-multiflow --qLimit={8,16,32,64,160} --minTh=q/4 --maxTh=q/2 --simTime=60`, five BBRv1, five BBRv2 or five CUBIC flows (`--ccas=cubic,cubic,cubic,cubic,cubic`) | 15 |

---

## Graphs

The 24 graphs of the study are in `ns-3.44/results/`:

- `sim-graphs/png/` (single-flow and two-flow experiments): A1/A2 RTT fairness, B1/B2 loss in a
  shallow buffer, C1/C2 coexistence with CUBIC, D1/D2 ProbeRTT, E queue build-up and delay.
- `multiflow/png/` (five-flow experiments, RED queue): N1 standing queue, N2 loss, N3 sharing,
  N4 ProbeRTT, N5 shallow buffers, N6 RTT unfairness, N7 coexistence with CUBIC (BBRv1),
  N8 ECN off/on, N9 five flows v1 vs v2, N10 ProbeRTT v1 vs v2, N11 queue in ProbeBW,
  N12 shallow buffers v1 vs v2, N13 RTT fairness v1 vs v2, N14 coexistence v1 vs v2,
  N15 BBRv2 flows joining one by one.

---

## Results summary

10 Mbps bottleneck. Five-flow results are averages over five random seeds.

| Problem of BBRv1                | Experiment                     | BBRv1                       | BBRv2                          |
|---------------------------------|--------------------------------|-----------------------------|--------------------------------|
| Queue and delay                 | 1 flow, 200-packet buffer      | average RTT 180 ms          | 137 ms (base 104 ms)           |
| ProbeRTT throughput dips        | 5 flows                        | link down to 3.8 Mbps       | link down to 7.2 Mbps          |
| Loss in shallow buffers         | 5 flows, 0.1–1.9 BDP RED queue | 8–14% loss                  | 0.4–2.1% loss                  |
| Standing queue                  | 5 flows, RED                   | 98 packets, 6.4% loss       | 35 packets, 0.6% loss          |
| ECN                             | 5 flows, steep RED             | marks ignored, Jain 0.35    | loss 3.0% → 1.2%, Jain 0.97    |
| Sharing between flows           | 5 flows, same RTT              | Jain 0.93                   | Jain 0.89 (shares can freeze)  |
| RTT unfairness (10 vs 100 ms)   | 50 / 200-packet buffer         | long flow 95% / 93%         | 55% / 88%                      |
| Coexistence with CUBIC          | 1 BBR + 4 CUBIC, RED           | BBR takes 74%               | BBR takes 24% (fair: 20%)      |

BBRv2 removes the problems that come from ignoring congestion signals (loss,
standing queue, ECN, aggressiveness towards CUBIC) and makes ProbeRTT cheaper.
It reduces RTT unfairness only where the path signals congestion, and it does
not divide the link more evenly between BBR flows; a single BBRv2 flow in a
shallow buffer also gets somewhat less throughput than BBRv1 (8.4 vs 9.5 Mbps
with a 20-packet buffer).

---

## Possible extensions

- **BBRv3**: add a BBRv3 model and repeat the experiments (BBRv3 fixes the
  bandwidth-convergence problems seen with BBRv2). Sources:
  - [Aruuni/ns3-bbrv3](https://github.com/Aruuni/ns3-bbrv3)
  - [google/bbr (v3 branch)](https://github.com/google/bbr/tree/v3)
  - [BBRv3 open-source release announcement (IETF 117)](https://groups.google.com/g/bbr-dev/c/X3AHtx3_tG8)
  - [ns-3 TCP models (BBR support)](https://www.nsnam.org/docs/models/html/tcp.html)
- Flow-isolating queues (FQ-CoDel, CAKE), many more flows, short transfers and random loss.
- Validation of the model against the Linux implementation in an emulated network.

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
