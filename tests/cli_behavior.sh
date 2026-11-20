#!/bin/sh
set -eu

daemon=$1
scratch=$(mktemp -d "${TMPDIR:-/tmp}/plainroot-wallpaperd-cli.XXXXXX")
trap 'rm -rf "$scratch"' EXIT HUP INT TERM

if "$daemon" --run --config "$scratch/legacy.lua" >"$scratch/config.log" 2>&1; then
  echo "wallpaperd unexpectedly accepted --config" >&2
  exit 1
fi
grep -q 'has been retired' "$scratch/config.log"

for option in --reload --check-config; do
  if "$daemon" "$option" >"$scratch/option.log" 2>&1; then
    echo "wallpaperd unexpectedly accepted $option" >&2
    exit 1
  fi
  grep -q '^usage: plainroot-wallpaperd' "$scratch/option.log"
done
