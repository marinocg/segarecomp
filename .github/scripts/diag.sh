#!/usr/bin/env bash
# Temporary: runs the test job in the background and samples the machine, so that the state survives a lost runner.
mkdir -p build/diag
if [ "$1" = start ]; then
  nohup bash -c "bash .github/scripts/run-ci-shard.sh 2/4 > build/diag/ctest.log 2>&1; echo exit=\$? > build/diag/finished" > /dev/null 2>&1 &
  nohup bash .github/scripts/diag.sh sample > /dev/null 2>&1 &
elif [ "$1" = sample ]; then
  while [ ! -e build/diag/finished ]; do
    { date -u; uptime; sysctl vm.swapusage; memory_pressure | tail -1; df -m / | tail -1; echo "processes: $(ps ax | wc -l)"
      ps axo pid,ppid,etime,rss,command | sort -k4 -rn | head -12 | cut -c1-230; echo; } >> build/diag/samples.log 2>&1
    sleep 5
  done
else
  for _ in $(seq 24); do [ -e build/diag/finished ] && exit 0; sleep 5; done
fi
