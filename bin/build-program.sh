#!/usr/bin/env bash

# Synopsis:
# Build a student's program once, so that bin/run-program.sh can run it as
# many times as the caller asks.
# Rexx has no way to include one file in another, so the build puts main.rexx
# and every other .rexx file in the directory into one file, as bin/run.sh
# does with a solution and its test library.
# main.rexx comes first, so each of its lines keeps its number.
# The build then checks that the file parses.

# Arguments:
# $1: path to the directory that holds main.rexx

# Output:
# Writes the file to run to .build/main.rexx in that directory.
# Prints nothing if the program parses.
# Prints Regina's error and exits with its exit code if it doesn't.

# Example:
# ./bin/build-program.sh path/to/program/directory/

set -uo pipefail

if [[ -z "${1:-}" ]]; then
  >&2 echo "usage: ./bin/build-program.sh path/to/program/directory/"
  exit 1
fi

# The image builds worlds-host, which traces the program as it runs.
features=$'tests.results_per_test\ttests.task_ids\tprograms.stdout'
if command -v worlds-host > /dev/null; then
    features+=$'\tprograms.executed_lines\tprograms.stdout_per_line'
fi

if [ -n "${INTEROP_CALLS:-}" ]; then
    printf '@launched\t%s\n' "${features}" > "${INTEROP_CALLS}"
fi

cd "${1}" || exit 1
mkdir -p .build

{
  cat main.rexx || exit 1
  # The program ends where main.rexx ends, and doesn't run on into the libraries.
  printf '\nexit 0\n'
  for library in *.rexx; do
    if [[ "${library}" != "main.rexx" ]]; then
      cat "${library}"
      printf '\n'
    fi
  done
} > .build/main.rexx || exit 1

# Regina's --compile parses a program without running it.
# The tokenised file is thrown away, because it has no source text for Regina to show in an error.
regina --compile .build/main.rexx /dev/null
