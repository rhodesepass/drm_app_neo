#!/bin/sh
set -eu
pid=$1
output=$2
seconds=${3:-60}
printf 'uptime,total_ticks,idle_ticks,iowait_ticks,process_ticks,rss_kib,hwm_kib,process_swap_kib,available_kib,free_kib,cma_free_kib,swap_free_kib,swapin_pages,swapout_pages\n' > "$output"
count=0
while [ "$count" -le "$seconds" ] && [ -r "/proc/$pid/stat" ]; do
    awk '
        FILENAME == "/proc/uptime" { uptime=$1 }
        FILENAME == "/proc/stat" && $1 == "cpu" {
            for(i=2;i<=9;i++) total+=$i;
            idle=$5; iowait=$6
        }
        FILENAME ~ /\/[0-9]+\/stat$/ { process=$14+$15 }
        $1 == "VmRSS:" { rss=$2 }
        $1 == "VmHWM:" { hwm=$2 }
        $1 == "VmSwap:" { process_swap=$2 }
        $1 == "MemAvailable:" { available=$2 }
        $1 == "MemFree:" { free_mem=$2 }
        $1 == "CmaFree:" { cma=$2 }
        $1 == "SwapFree:" { swap_free=$2 }
        $1 == "pswpin" { swapin=$2 }
        $1 == "pswpout" { swapout=$2 }
        END { printf "%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n",uptime,total,idle,iowait,process,rss,hwm,process_swap,available,free_mem,cma,swap_free,swapin,swapout }
    ' /proc/uptime /proc/stat "/proc/$pid/stat" "/proc/$pid/status" /proc/meminfo /proc/vmstat >> "$output"
    count=$((count+1))
    sleep 1
done
