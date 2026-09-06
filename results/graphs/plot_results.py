#!/usr/bin/env python3
"""
SwiftCache Benchmark — Graph Generator
=======================================
Reads results/raw_results.json produced by end_to_end_benchmark.sh and
generates three PNG charts:

  1. shard_scaling.png    — QPS vs shard count (Phase B)
  2. saturation_curve.png — QPS and p99 vs connection count (Phase C)
  3. workload_comparison.png — p50/p95/p99 per workload type (Phase D + E)

All charts are saved to the same directory as this script.
They are then embedded in benchmark_report.md by the shell script.

Dependencies: matplotlib, numpy  (installed into .venv by the shell script)
Python version: 3.8+
"""

import json
import sys
import os
import numpy as np
import matplotlib
matplotlib.use("Agg")          # non-interactive backend — works without a display
import matplotlib.pyplot as plt
import matplotlib.patches as mpatches
from datetime import datetime

# ── Colour palette (consistent across all charts) ──────────────────────────
# Using a purposeful palette: blue for QPS (primary metric), orange for p99
# (danger signal), greens/reds for workload comparison bars.
BLUE   = "#2196F3"   # QPS bars / lines
ORANGE = "#FF9800"   # p99 (warning colour — high p99 is bad)
GREEN  = "#4CAF50"   # p50 (healthy)
YELLOW = "#FFC107"   # p95
RED    = "#F44336"   # p99 in comparison chart

CHART_STYLE = {
    "figure.facecolor": "#1A1A2E",   # dark navy background
    "axes.facecolor":   "#16213E",
    "axes.edgecolor":   "#444466",
    "axes.labelcolor":  "#CCCCEE",
    "axes.titlecolor":  "#EEEEFF",
    "xtick.color":      "#AAAACC",
    "ytick.color":      "#AAAACC",
    "grid.color":       "#2A2A4A",
    "grid.linestyle":   "--",
    "grid.alpha":       0.5,
    "text.color":       "#EEEEFF",
    "legend.facecolor": "#16213E",
    "legend.edgecolor": "#444466",
}


def load_results(path: str) -> dict:
    """Load and parse the raw_results.json file written by the shell script."""
    if not os.path.exists(path):
        print(f"ERROR: {path} not found. Run end_to_end_benchmark.sh first.")
        sys.exit(1)
    with open(path) as f:
        return json.load(f)


def save_chart(fig, path: str):
    """Save a matplotlib figure and print a confirmation message."""
    fig.savefig(path, dpi=150, bbox_inches="tight")
    plt.close(fig)
    print(f"  Saved: {path}")


# ============================================================================
# Chart 1: Shard Scaling (Phase B)
#
# Dual-axis bar + line chart:
#   - Left Y (bars):  QPS at each shard count configuration
#   - Right Y (line): p99 latency at each shard count
#   - Vertical dashed line marks the optimal shard count
#
# Why dual axis? QPS is in units of "requests/second" (thousands), while
# p99 is in milliseconds. Plotting both on the same Y-axis would make one
# unreadably small. Dual axis lets you see the correlation between QPS
# growth and p99 stabilization — the optimal point is where both are best.
# ============================================================================

def plot_shard_scaling(data: dict, out_dir: str):
    phase_b = data.get("phase_b", [])
    if not phase_b:
        print("  Skipping shard_scaling.png — no Phase B data")
        return

    shards  = [r["shards"] for r in phase_b]
    qps     = [r["qps"] / 1000 for r in phase_b]    # convert to K-QPS for readability
    p99     = [r["p99_ms"] for r in phase_b]
    optimal = data.get("optimal_shards", None)

    with plt.rc_context(CHART_STYLE):
        fig, ax1 = plt.subplots(figsize=(9, 5))

        # ── QPS bars (left axis) ──────────────────────────────────────────
        x = np.arange(len(shards))
        bars = ax1.bar(x, qps, color=BLUE, alpha=0.85, label="QPS (K req/s)", zorder=3)
        ax1.set_xlabel("Shard Count", fontsize=12, labelpad=8)
        ax1.set_ylabel("Throughput (K req/s)", color=BLUE, fontsize=11)
        ax1.tick_params(axis="y", labelcolor=BLUE)
        ax1.set_xticks(x)
        ax1.set_xticklabels([str(s) for s in shards])
        ax1.set_ylim(0, max(qps) * 1.35)
        ax1.yaxis.grid(True, zorder=0)

        # Add value labels on top of each bar
        for bar, val in zip(bars, qps):
            ax1.text(bar.get_x() + bar.get_width() / 2,
                     bar.get_height() + max(qps) * 0.02,
                     f"{val:.1f}K", ha="center", va="bottom",
                     color=BLUE, fontsize=10, fontweight="bold")

        # ── p99 line (right axis) ─────────────────────────────────────────
        ax2 = ax1.twinx()
        ax2.plot(x, p99, color=ORANGE, marker="o", linewidth=2,
                 markersize=7, label="p99 latency (ms)", zorder=4)
        ax2.set_ylabel("p99 Latency (ms)", color=ORANGE, fontsize=11)
        ax2.tick_params(axis="y", labelcolor=ORANGE)
        ax2.set_ylim(0, max(p99) * 1.5)

        # ── Optimal shard marker ──────────────────────────────────────────
        if optimal is not None and optimal in shards:
            opt_x = shards.index(optimal)
            ax1.axvline(x=opt_x, color="#66FF66", linestyle="--",
                        linewidth=1.5, alpha=0.8, label=f"Optimal ({optimal} shards)")
            ax1.text(opt_x + 0.12, max(qps) * 1.15,
                     f"Optimal\n({optimal} shards)",
                     color="#66FF66", fontsize=9)

        # ── Legend ────────────────────────────────────────────────────────
        lines1, labels1 = ax1.get_legend_handles_labels()
        lines2, labels2 = ax2.get_legend_handles_labels()
        ax1.legend(lines1 + lines2, labels1 + labels2,
                   loc="upper left", fontsize=9)

        fig.suptitle("Phase B: Shard Scaling — Does More Shards = More QPS?",
                     fontsize=13, fontweight="bold", y=1.01)
        ax1.set_title("Workload: 95% GET, 64 connections. "
                      "QPS grows until lock contention is no longer the bottleneck.",
                      fontsize=9, color="#AAAACC", pad=6)

        save_chart(fig, os.path.join(out_dir, "shard_scaling.png"))


# ============================================================================
# Chart 2: Saturation Curve (Phase C)
#
# Dual-axis line chart:
#   - Left Y:  QPS vs connection count
#   - Right Y: p99 latency vs connection count
#   - Vertical dashed line marks the saturation point (p99 > 5×p50)
#   - Another dashed line marks the optimal connection count (just before sat.)
#
# The "cliff" shape is the story: QPS plateaus while p99 shoots up.
# That divergence IS saturation — the server is queueing, not serving.
# ============================================================================

def plot_saturation_curve(data: dict, out_dir: str):
    phase_c = data.get("phase_c", [])
    if not phase_c:
        print("  Skipping saturation_curve.png — no Phase C data")
        return

    conns      = [r["connections"] for r in phase_c]
    qps        = [r["qps"] / 1000 for r in phase_c]
    p50        = [r["p50_ms"] for r in phase_c]
    p99        = [r["p99_ms"] for r in phase_c]
    sat_conn   = data.get("saturation_connections", None)
    opt_conn   = data.get("optimal_connections", None)

    with plt.rc_context(CHART_STYLE):
        fig, ax1 = plt.subplots(figsize=(10, 5))

        # ── QPS line (left axis) ──────────────────────────────────────────
        ax1.plot(conns, qps, color=BLUE, marker="o", linewidth=2.5,
                 markersize=7, label="QPS (K req/s)", zorder=4)
        ax1.fill_between(conns, qps, alpha=0.12, color=BLUE)
        ax1.set_xlabel("Concurrent Connections", fontsize=12, labelpad=8)
        ax1.set_ylabel("Throughput (K req/s)", color=BLUE, fontsize=11)
        ax1.tick_params(axis="y", labelcolor=BLUE)
        ax1.set_ylim(0, max(qps) * 1.4)
        ax1.set_xticks(conns)
        ax1.yaxis.grid(True, alpha=0.3, zorder=0)

        # ── p99 line (right axis) ─────────────────────────────────────────
        ax2 = ax1.twinx()
        ax2.plot(conns, p99, color=ORANGE, marker="s", linewidth=2.5,
                 markersize=7, label="p99 latency (ms)", zorder=4)
        ax2.plot(conns, p50, color=GREEN, marker="^", linewidth=1.5,
                 markersize=6, linestyle="--", label="p50 latency (ms)", zorder=3)
        ax2.set_ylabel("Latency (ms)", color=ORANGE, fontsize=11)
        ax2.tick_params(axis="y", labelcolor=ORANGE)
        ax2.set_ylim(0, max(p99) * 1.4)

        # ── Saturation marker ─────────────────────────────────────────────
        if sat_conn is not None and sat_conn in conns:
            ax1.axvline(x=sat_conn, color=RED, linestyle="--",
                        linewidth=1.5, alpha=0.9)
            ax1.text(sat_conn + (max(conns) * 0.01), max(qps) * 1.25,
                     f"Saturation\n({sat_conn} conn)\np99>5×p50",
                     color=RED, fontsize=8.5)

        # ── Optimal connection count marker ───────────────────────────────
        if opt_conn is not None and opt_conn in conns:
            ax1.axvline(x=opt_conn, color="#66FF66", linestyle=":",
                        linewidth=1.5, alpha=0.9)
            ax1.text(opt_conn + (max(conns) * 0.01), max(qps) * 1.05,
                     f"Optimal\n({opt_conn} conn)",
                     color="#66FF66", fontsize=8.5)

        # ── Legend ────────────────────────────────────────────────────────
        lines1, labels1 = ax1.get_legend_handles_labels()
        lines2, labels2 = ax2.get_legend_handles_labels()
        ax1.legend(lines1 + lines2, labels1 + labels2,
                   loc="upper left", fontsize=9)

        fig.suptitle("Phase C: Saturation Curve — When Does Adding Connections Stop Helping?",
                     fontsize=13, fontweight="bold", y=1.01)
        ax1.set_title("Workload: 50% GET / 50% SET at optimal shard count. "
                      "Saturation = QPS plateaus while p99 diverges.",
                      fontsize=9, color="#AAAACC", pad=6)

        save_chart(fig, os.path.join(out_dir, "saturation_curve.png"))


# ============================================================================
# Chart 3: Workload Comparison (Phases A, D, E)
#
# Grouped bar chart: for each workload type, show p50 / p95 / p99 side-by-side.
# The height of each bar group tells you how "stable" the latency is:
#   - Tall p99 bar relative to p50 = high tail latency = contention
#   - Uniform bar heights = predictable, healthy system
#
# QPS is shown as a secondary number on top of each group (text annotation),
# not as bars, to keep the chart focused on the latency story.
# ============================================================================

def plot_workload_comparison(data: dict, out_dir: str):
    workloads = []
    # Collect from phase_a (baseline), phase_d (write-heavy, TTL storm), phase_e (best-config)
    for phase_key in ["phase_a", "phase_d_write_heavy", "phase_d_ttl_storm", "phase_e"]:
        if phase_key in data and data[phase_key]:
            r = data[phase_key]
            label_map = {
                "phase_a":            "Baseline\n(95% GET)",
                "phase_d_write_heavy": "Write-Heavy\n(20% GET)",
                "phase_d_ttl_storm":   "TTL Storm\n(50% GET, TTL=2s)",
                "phase_e":            "Best-Config\n(95% GET, opt.)",
            }
            workloads.append({
                "label": label_map[phase_key],
                "p50":   r["p50_ms"],
                "p95":   r["p95_ms"],
                "p99":   r["p99_ms"],
                "qps":   r["qps"],
            })

    if not workloads:
        print("  Skipping workload_comparison.png — no workload data")
        return

    labels = [w["label"] for w in workloads]
    p50s   = [w["p50"]   for w in workloads]
    p95s   = [w["p95"]   for w in workloads]
    p99s   = [w["p99"]   for w in workloads]
    qpss   = [w["qps"]   for w in workloads]

    x       = np.arange(len(labels))
    width   = 0.25   # width of each individual bar in a group

    with plt.rc_context(CHART_STYLE):
        fig, ax = plt.subplots(figsize=(10, 5.5))

        # Three bars per workload type: p50, p95, p99
        bars_p50 = ax.bar(x - width,     p50s, width, color=GREEN,  alpha=0.85, label="p50")
        bars_p95 = ax.bar(x,             p95s, width, color=YELLOW, alpha=0.85, label="p95")
        bars_p99 = ax.bar(x + width,     p99s, width, color=RED,    alpha=0.85, label="p99")

        # Annotate each bar with its exact value (ms)
        def annotate_bars(bars, values):
            for bar, val in zip(bars, values):
                ax.text(bar.get_x() + bar.get_width() / 2,
                        bar.get_height() + max(p99s) * 0.01,
                        f"{val:.2f}", ha="center", va="bottom",
                        fontsize=8, color="white")

        annotate_bars(bars_p50, p50s)
        annotate_bars(bars_p95, p95s)
        annotate_bars(bars_p99, p99s)

        # Show QPS above each workload group
        for i, qps in enumerate(qpss):
            ax.text(x[i], max(p99s) * 1.22,
                    f"{qps/1000:.1f}K\nQPS",
                    ha="center", va="bottom",
                    fontsize=8.5, color="#AADDFF", fontweight="bold")

        ax.set_xlabel("Workload Type", fontsize=12, labelpad=8)
        ax.set_ylabel("Latency (ms)", fontsize=11)
        ax.set_xticks(x)
        ax.set_xticklabels(labels, fontsize=10)
        ax.set_ylim(0, max(p99s) * 1.5)
        ax.yaxis.grid(True, alpha=0.3)
        ax.legend(fontsize=10)

        fig.suptitle("Phase D + E: Workload Comparison — How Does Access Pattern Affect Latency?",
                     fontsize=13, fontweight="bold", y=1.01)
        ax.set_title("All tests at optimal shard count and connection count. "
                     "Write-heavy and TTL storm show elevated p99 due to lock contention.",
                     fontsize=9, color="#AAAACC", pad=6)

        save_chart(fig, os.path.join(out_dir, "workload_comparison.png"))


# ============================================================================
# Main
# ============================================================================

def main():
    if len(sys.argv) < 2:
        print("Usage: plot_results.py <path/to/raw_results.json>")
        sys.exit(1)

    json_path = sys.argv[1]
    out_dir   = os.path.dirname(os.path.abspath(__file__))

    print(f"\n[plot] Reading: {json_path}")
    data = load_results(json_path)

    print("[plot] Generating charts...")
    plot_shard_scaling(data, out_dir)
    plot_saturation_curve(data, out_dir)
    plot_workload_comparison(data, out_dir)

    print(f"[plot] All charts saved to: {out_dir}")
    print("[plot] Done.\n")


if __name__ == "__main__":
    main()
