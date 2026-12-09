#!/bin/bash
# Pure local search (no goc phase) over CNF files.
# usage: run_pure_ls.sh file1.cnf [file2.cnf ...]
# env:   BIN=./build/3sat  STEPS=200000  RESTARTS=100  SEED=(unset = solver default seed 0x9e3779b97f4a7c15)  INIT=   (INIT empty = solver default, i.e. no goc)
# run from knowledge/c_3sat after `make build`.  Example:  scripts/run_pure_ls.sh ../../cnf/random_n400/*.cnf
BIN=${BIN:-./build/3sat}; STEPS=${STEPS:-200000}; RESTARTS=${RESTARTS:-100} 
for f in "$@"; do
  printf '%s: ' "$(basename "$f")"
  $BIN "$f" --steps "$STEPS" --restarts "$RESTARTS" ${SEED:+--seed "$SEED"} ${INIT:+--init "$INIT"} --out /tmp/pure_ls.json | head -1
done
