import pandas as pd
import matplotlib.pyplot as plt
import matplotlib.gridspec as gridspec
import matplotlib.ticker as ticker
import numpy as np

BBR   = "#2196F3"
CUBIC = "#F44336"
BLINE = "#333333"


def load(path):
    try:
        df = pd.read_csv(path)
        if df.empty or len(df.columns) < 2:
            return None
        return df
    except Exception:
        return None


def cumulative_retx(df):
    if df is None or df.empty:
        return None
    df = df.copy().sort_values("time")
    df["cumulative"] = range(1, len(df) + 1)
    return df


# ── Load all data ─────────────────────────────────────────────────────────────

tp_bbr   = load("throughput-bbr.csv")
tp_cub   = load("throughput-cubic.csv")

cwnd_bbr = load("cwnd-bbr.csv")
cwnd_cub = load("cwnd-cubic.csv")

rtt_bbr  = load("rtt-bbr.csv")
rtt_cub  = load("rtt-cubic.csv")

lrtt_bbr = load("last-rtt-bbr.csv")
lrtt_cub = load("last-rtt-cubic.csv")

bif_bbr  = load("bytes-flight-bbr.csv")
bif_cub  = load("bytes-flight-cubic.csv")

pr_bbr   = load("pacing-rate-bbr.csv")
pr_cub   = load("pacing-rate-cubic.csv")   # header-only for CUBIC

sst_bbr  = load("ssthresh-bbr.csv")
sst_cub  = load("ssthresh-cubic.csv")

rto_bbr  = load("rto-bbr.csv")
rto_cub  = load("rto-cubic.csv")

rwnd_bbr = load("rwnd-bbr.csv")
rwnd_cub = load("rwnd-cubic.csv")

retx_bbr = cumulative_retx(load("retransmissions-bbr.csv"))
retx_cub = cumulative_retx(load("retransmissions-cubic.csv"))

# ── Figure layout: 5 rows × 2 cols ───────────────────────────────────────────

fig = plt.figure(figsize=(16, 26))
fig.suptitle(
    "BBR vs CUBIC — Full Parameter Comparison\nBottleneck: 10 Mbps  |  RTT: ~102 ms  |  Duration: 60 s",
    fontsize=15, fontweight="bold", y=0.995
)

gs = gridspec.GridSpec(5, 2, figure=fig, hspace=0.52, wspace=0.32)
axes = [fig.add_subplot(gs[r, c]) for r in range(5) for c in range(2)]

XLIM  = (1, 60)
ALPHA = 0.85
LW    = 1.0


def style(ax, title, xlabel, ylabel, ylim=None):
    ax.set_title(title, fontsize=11, fontweight="bold", pad=6)
    ax.set_xlabel(xlabel, fontsize=9)
    ax.set_ylabel(ylabel, fontsize=9)
    ax.set_xlim(XLIM)
    if ylim:
        ax.set_ylim(ylim)
    ax.grid(True, alpha=0.25)
    ax.tick_params(labelsize=8)


def legend(ax):
    ax.legend(fontsize=8, loc="upper right", framealpha=0.8)


# ── 0 · Throughput ────────────────────────────────────────────────────────────
ax = axes[0]
if tp_bbr is not None:
    ax.plot(tp_bbr["time"], tp_bbr["throughput_mbps"], color=BBR,   lw=LW, alpha=ALPHA, label="BBR")
if tp_cub is not None:
    ax.plot(tp_cub["time"], tp_cub["throughput_mbps"], color=CUBIC, lw=LW, alpha=ALPHA, label="CUBIC")
ax.axhline(10, color=BLINE, lw=0.8, ls=":", label="Bottleneck 10 Mbps")
style(ax, "Throughput", "Time (s)", "Mbps", ylim=(0, 16))
legend(ax)

# ── 1 · Congestion Window ────────────────────────────────────────────────────
ax = axes[1]
if cwnd_bbr is not None:
    ax.plot(cwnd_bbr["time"], cwnd_bbr["cwnd_bytes"] / 1024,
            color=BBR,   lw=LW, alpha=ALPHA, label="BBR")
if cwnd_cub is not None:
    ax.plot(cwnd_cub["time"], cwnd_cub["cwnd_bytes"] / 1024,
            color=CUBIC, lw=LW, alpha=ALPHA, label="CUBIC")
style(ax, "Congestion Window (cwnd)", "Time (s)", "KB")
legend(ax)

# ── 2 · Smoothed RTT ─────────────────────────────────────────────────────────
ax = axes[2]
if rtt_bbr is not None:
    ax.plot(rtt_bbr["time"], rtt_bbr["rtt_ms"], color=BBR,   lw=LW, alpha=ALPHA, label="BBR")
if rtt_cub is not None:
    ax.plot(rtt_cub["time"], rtt_cub["rtt_ms"], color=CUBIC, lw=LW, alpha=ALPHA, label="CUBIC")
style(ax, "Smoothed RTT", "Time (s)", "ms")
legend(ax)

# ── 3 · Bytes in Flight ───────────────────────────────────────────────────────
ax = axes[3]
if bif_bbr is not None:
    ax.plot(bif_bbr["time"], bif_bbr["bytes_in_flight"] / 1024,
            color=BBR,   lw=LW, alpha=ALPHA, label="BBR")
if bif_cub is not None:
    ax.plot(bif_cub["time"], bif_cub["bytes_in_flight"] / 1024,
            color=CUBIC, lw=LW, alpha=ALPHA, label="CUBIC")
style(ax, "Bytes in Flight", "Time (s)", "KB")
legend(ax)

# ── 4 · Last RTT (raw sample) ─────────────────────────────────────────────────
ax = axes[4]
if lrtt_bbr is not None:
    ax.plot(lrtt_bbr["time"], lrtt_bbr["last_rtt_ms"], color=BBR,   lw=LW, alpha=ALPHA, label="BBR")
if lrtt_cub is not None:
    ax.plot(lrtt_cub["time"], lrtt_cub["last_rtt_ms"], color=CUBIC, lw=LW, alpha=ALPHA, label="CUBIC")
style(ax, "Last RTT (raw sample)", "Time (s)", "ms")
legend(ax)

# ── 5 · Pacing Rate ───────────────────────────────────────────────────────────
ax = axes[5]
if pr_bbr is not None and len(pr_bbr) > 0:
    ax.step(pr_bbr["time"], pr_bbr["pacing_rate_mbps"],
            color=BBR,   lw=LW, alpha=ALPHA, where="post", label="BBR")
# CUBIC has no pacing — draw a flat zero line for reference
ax.axhline(0, color=CUBIC, lw=1.2, ls="--", alpha=0.6, label="CUBIC (no pacing)")
ax.axhline(10, color=BLINE, lw=0.8, ls=":", label="Bottleneck 10 Mbps")
style(ax, "Pacing Rate", "Time (s)", "Mbps", ylim=(-0.5, 14))
legend(ax)

# ── 6 · Slow-Start Threshold (ssthresh) ──────────────────────────────────────
ax = axes[6]
if sst_bbr is not None:
    # BBR ssthresh is often a huge sentinel value; cap display at 500 KB
    sst_bbr_plot = sst_bbr.copy()
    sst_bbr_plot["ssthresh_bytes"] = sst_bbr_plot["ssthresh_bytes"].clip(upper=500 * 1024)
    ax.step(sst_bbr_plot["time"], sst_bbr_plot["ssthresh_bytes"] / 1024,
            color=BBR,   lw=LW, alpha=ALPHA, where="post", label="BBR")
if sst_cub is not None:
    sst_cub_plot = sst_cub.copy()
    sst_cub_plot["ssthresh_bytes"] = sst_cub_plot["ssthresh_bytes"].clip(upper=500 * 1024)
    ax.step(sst_cub_plot["time"], sst_cub_plot["ssthresh_bytes"] / 1024,
            color=CUBIC, lw=LW, alpha=ALPHA, where="post", label="CUBIC")
style(ax, "Slow-Start Threshold (ssthresh)", "Time (s)", "KB")
legend(ax)

# ── 7 · RTO ───────────────────────────────────────────────────────────────────
ax = axes[7]
if rto_bbr is not None:
    ax.step(rto_bbr["time"], rto_bbr["rto_ms"],
            color=BBR,   lw=LW, alpha=ALPHA, where="post", label="BBR")
if rto_cub is not None:
    ax.step(rto_cub["time"], rto_cub["rto_ms"],
            color=CUBIC, lw=LW, alpha=ALPHA, where="post", label="CUBIC")
style(ax, "Retransmission Timeout (RTO)", "Time (s)", "ms")
legend(ax)

# ── 8 · Receiver Window (rwnd) ───────────────────────────────────────────────
ax = axes[8]
if rwnd_bbr is not None:
    ax.step(rwnd_bbr["time"], rwnd_bbr["rwnd_bytes"] / 1024,
            color=BBR,   lw=LW, alpha=ALPHA, where="post", label="BBR")
if rwnd_cub is not None:
    ax.step(rwnd_cub["time"], rwnd_cub["rwnd_bytes"] / 1024,
            color=CUBIC, lw=LW, alpha=ALPHA, where="post", label="CUBIC")
style(ax, "Receiver Window (rwnd)", "Time (s)", "KB")
legend(ax)

# ── 9 · Cumulative Retransmissions ───────────────────────────────────────────
ax = axes[9]
if retx_bbr is not None:
    ax.step(retx_bbr["time"], retx_bbr["cumulative"],
            color=BBR,   lw=1.4, alpha=ALPHA, where="post", label="BBR")
if retx_cub is not None:
    ax.step(retx_cub["time"], retx_cub["cumulative"],
            color=CUBIC, lw=1.4, alpha=ALPHA, where="post", label="CUBIC")
style(ax, "Cumulative Retransmissions", "Time (s)", "Count")
legend(ax)

plt.savefig("all-parameters.png", dpi=150, bbox_inches="tight")
print("Saved all-parameters.png")
