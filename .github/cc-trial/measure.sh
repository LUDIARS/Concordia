#!/bin/bash
# 1行で今の使用量を出す (GitHub の runner だけで使う)
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
cg=/sys/fs/cgroup$(systemctl --user show concordia-try.service -p ControlGroup --value)
pid=$(systemctl --user show concordia-try.service -p MainPID --value)
mb() { echo $(($1 / 1048576)); }
stat() { awk -v k="$1" '$1 == k {print int($2 / 1048576)}' "$cg/memory.stat"; }
proc() { awk -v k="$1:" '$1 == k {print int($2 / 1024)}' "/proc/$pid/status"; }
echo "MEASURE $1 cgroup=$(mb "$(cat "$cg/memory.current")")MB peak=$(mb "$(cat "$cg/memory.peak")")MB anon=$(stat anon)MB file=$(stat file)MB kernel=$(stat kernel)MB rss=$(proc VmRSS)MB rss_max=$(proc VmHWM)MB threads=$(awk '$1 == "Threads:" {print $2}' "/proc/$pid/status") high=$(awk '$1 == "high" {print $2}' "$cg/memory.events") oom=$(awk '$1 == "oom_kill" {print $2}' "$cg/memory.events") cpu_usec=$(awk '$1 == "usage_usec" {print $2}' "$cg/cpu.stat")"
