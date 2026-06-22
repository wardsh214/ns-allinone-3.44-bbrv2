import pandas as pd
import matplotlib.pyplot as plt
import matplotlib.ticker as ticker

bbr   = pd.read_csv("throughput-bbr.csv")
cubic = pd.read_csv("throughput-cubic.csv")

bbr_avg   = 9.06635
cubic_avg = 9.43075
bottleneck = 10.0

fig, ax = plt.subplots(figsize=(11, 5))

ax.plot(bbr["time"],   bbr["throughput_mbps"],   color="#2196F3", linewidth=1.4, label="BBR")
ax.plot(cubic["time"], cubic["throughput_mbps"],  color="#F44336", linewidth=1.4, label="CUBIC")

ax.axhline(bbr_avg,    color="#2196F3", linewidth=1.2, linestyle="--", alpha=0.7, label=f"BBR avg ({bbr_avg:.2f} Mbps)")
ax.axhline(cubic_avg,  color="#F44336", linewidth=1.2, linestyle="--", alpha=0.7, label=f"CUBIC avg ({cubic_avg:.2f} Mbps)")
ax.axhline(bottleneck, color="black",   linewidth=1.0, linestyle=":",  alpha=0.5, label="Bottleneck (10 Mbps)")

ax.set_xlabel("Time (s)", fontsize=12)
ax.set_ylabel("Throughput (Mbps)", fontsize=12)
ax.set_title("BBR vs CUBIC — Throughput over Time\nBottleneck: 10 Mbps / 50 ms RTT", fontsize=13)
ax.legend(fontsize=10)
ax.set_xlim(2, 60)
ax.set_ylim(0, 16)
ax.yaxis.set_major_locator(ticker.MultipleLocator(2))
ax.grid(True, alpha=0.3)

plt.tight_layout()
plt.savefig("throughput-comparison.png", dpi=150)
print("Saved throughput-comparison.png")
