#!/usr/bin/env bash
# Starts an installed copy and checks that it answers. Usage: try.sh path/to/program
set -euo pipefail
data=$(mktemp -d)
"$1" --version
"$1" --headless --port 7790 --data "$data" &
program=$!
trap 'kill $program 2>/dev/null || true' EXIT
for _ in $(seq 50); do
  if curl -sf http://127.0.0.1:7790/api/state; then
    curl -sf http://127.0.0.1:7790/ | grep -q "Lazy Player"
    echo && echo "It works."
    exit 0
  fi
  sleep 0.2
done
echo "The program did not answer." && exit 1
