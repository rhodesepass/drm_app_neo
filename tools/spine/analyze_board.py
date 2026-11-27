#!/usr/bin/env python3
import argparse
import csv
import json
from pathlib import Path
import re
import statistics


def main():
    p = argparse.ArgumentParser()
    p.add_argument("csv",type=Path)
    p.add_argument("--skip",type=float,default=15)
    p.add_argument("--log",type=Path)
    a = p.parse_args()
    rows = [{k:float(v) for k,v in row.items()} for row in csv.DictReader(a.csv.open())]
    if not rows:
        raise ValueError("empty monitor capture")
    steady = [r for r in rows if r["uptime"]-rows[0]["uptime"] >= a.skip]
    if len(steady)<2:
        raise ValueError("not enough steady-state samples")
    first,last = steady[0],steady[-1]
    total = last["total_ticks"]-first["total_ticks"]
    result = {
        "samples":len(rows),"capture_seconds":rows[-1]["uptime"]-rows[0]["uptime"],
        "steady_seconds":last["uptime"]-first["uptime"],
        "app_cpu_percent":100*(last["process_ticks"]-first["process_ticks"])/total,
        "system_busy_percent":100*(1-(last["idle_ticks"]-first["idle_ticks"])/total),
        "swapin_pages_steady":last["swapin_pages"]-first["swapin_pages"],
        "swapout_pages_steady":last["swapout_pages"]-first["swapout_pages"],
        "rss_peak_sampled_kib":max(r["rss_kib"] for r in rows),
        "process_hwm_kib":max(r["hwm_kib"] for r in rows),
    }
    for key in ("rss_kib","available_kib","cma_free_kib","process_swap_kib"):
        result[key+"_steady"] = {"min":min(r[key] for r in steady),
                                     "max":max(r[key] for r in steady),"last":last[key]}
    if a.log:
        text = a.log.read_text(errors="replace")
        fps = [float(n) for n in re.findall(r"spine: fps=([\d.]+)",text)]
        if fps:
            result["spine_fps_windows"] = {"count":len(fps),"min":min(fps),"max":max(fps),
                                              "mean":statistics.mean(fps),"median":statistics.median(fps)}
        result["spine_load_ms"] = [float(n) for n in re.findall(r"loaded \S+ in ([\d.]+)ms",text)]
    print(json.dumps(result,indent=2))


if __name__ == "__main__":
    main()
