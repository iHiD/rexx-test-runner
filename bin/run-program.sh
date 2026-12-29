#!/usr/bin/env bash

# Synopsis:
# Run a student's program once, as built by bin/build-program.sh.
# The caller sets INTEROP_CALLS and INTEROP_REPLIES to the paths of two named
# pipes, and the program's library uses them.

# Arguments:
# $1: path to the directory that holds main.rexx and its .build directory

# Output:
# The program's own output, error output and exit code.

# Example:
# ./bin/run-program.sh path/to/program/directory/

set -euo pipefail

if [[ -z "${1:-}" ]]; then
  >&2 echo "usage: ./bin/run-program.sh path/to/program/directory/"
  exit 1
fi

# The image builds worlds-host, which traces the program as it runs.
features=$'tests.results_per_test\ttests.task_ids\tprograms.stdout'
if command -v worlds-host > /dev/null; then
    features+=$'\tprograms.executed_lines\tprograms.stdout_per_line\tprograms.structured_errors'
fi

# The program inherits this open end of the calls pipe, so a caller that reads
# the pipe until it closes also reads the program's calls.
if [ -n "${INTEROP_CALLS:-}" ]; then
    exec 9> "${INTEROP_CALLS}"
    printf '@launched\t%s\n' "${features}" >&9
fi

cd "${1}"

if [[ ! -f .build/main.rexx ]]; then
  >&2 echo "The program hasn't been built. Run bin/build-program.sh first."
  exit 1
fi

# worlds-host writes the program's calls and its trace on the calls pipe, in order.
if command -v worlds-host > /dev/null; then
  exec worlds-host main.rexx .build/main.rexx
fi
exec regina .build/main.rexx
