#!/usr/bin/env bash
# usage: apt-install.sh <package>...
# apt can wait forever on a mirror that accepts a connection and then sends nothing: a job once hung in `apt-get update` for an hour. Everything
# that uses the network is therefore bounded and tried again; the installation itself runs from the downloaded files and is never interrupted.
set -euo pipefail

limit=${APT_STEP_SECONDS:-180}
options=(-o Acquire::Retries=2 -o Acquire::http::Timeout=20 -o Acquire::https::Timeout=20)
for attempt in 1 2 3; do
  if sudo timeout --kill-after=10 "$limit" apt-get "${options[@]}" update &&
     sudo timeout --kill-after=10 "$limit" apt-get "${options[@]}" install -y --download-only "$@"; then
    exec sudo apt-get install -y --no-download "$@"
  fi
  echo "apt-install: attempt $attempt failed or took longer than $limit s"
done
echo "::error::the Ubuntu packages could not be downloaded: $*"
exit 1
