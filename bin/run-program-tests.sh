#!/usr/bin/env bash

# Synopsis:
# Test bin/build-program.sh and bin/run-program.sh by running the program in
# program-tests/maze with a stand-in for the caller on the other end of the
# two named pipes.

# Output:
# One line per test, and the differences for each test that fails.

# Example:
# ./bin/run-program-tests.sh

set -uo pipefail

# bin/run-program.sh sends this line before the program starts.
launched=$'@launched\ttests.results_per_test\ttests.task_ids\tprograms.stdout\n'
exit_code=0

function report {
  local name="${1}" label="${2}" expected="${3}" actual="${4}"
  if [[ "${expected}" != "${actual}" ]]; then
    echo "${name}: failed"
    echo "${label}: expected $(printf '%q' "${expected}"), got $(printf '%q' "${actual}")"
    exit_code=1
    return 1
  fi
}

# The image's root is read-only when the tests run, so each program is built in a copy.
function copy_program {
  local work_dir
  work_dir="$(mktemp -d)"
  cp -r "program-tests/${1}/." "${work_dir}"
  echo "${work_dir}"
}

# Runs the built program, answers each call with the next argument (or "ok"
# once they run out), and compares the calls, the output and the exit code.
function check {
  local name="${1}" expected_calls="${2}" expected_output="${3}" expected_exit_code="${4}"
  shift 4
  local pipe_dir line calls="" output actual_exit_code
  pipe_dir="$(mktemp -d)"
  mkfifo "${pipe_dir}/calls" "${pipe_dir}/replies"

  INTEROP_CALLS="${pipe_dir}/calls" INTEROP_REPLIES="${pipe_dir}/replies" \
    bin/run-program.sh "${program_dir}" > "${pipe_dir}/output" 2>&1 &
  local pid=$!

  exec 3< "${pipe_dir}/calls" 4> "${pipe_dir}/replies"
  while IFS= read -r line <&3; do
    calls+="${line}"$'\n'
    [[ "${line}" == @* ]] && continue
    printf '%b\n' "${1:-ok}" >&4
    shift || true
  done
  exec 3<&- 4>&-

  wait "${pid}"
  actual_exit_code=$?
  output="$(cat "${pipe_dir}/output")"

  report "${name}" "calls" "${expected_calls}" "${calls}" &&
    report "${name}" "output" "${expected_output}" "${output}" &&
    report "${name}" "exit code" "${expected_exit_code}" "${actual_exit_code}" &&
    echo "${name}: passed"
}

program_dir="$(copy_program maze)"
build_output="$(bin/build-program.sh "${program_dir}" 2>&1)"
build_exit_code=$?
name="a program that parses builds and prints nothing"
report "${name}" "output" "" "${build_output}" &&
  report "${name}" "exit code" 0 "${build_exit_code}" &&
  echo "${name}: passed"

check "calls carry their lines and replies reach the program" \
  "${launched}"$'program_started\t0\nmove\t2\ncan_move\t3\nturn_left\t4\nmove\t13\nmove\t13\n' "finished" 3 \
  'ok' 'ok' 'ok\ttrue'

check "a false reply takes the other branch" \
  "${launched}"$'program_started\t0\nmove\t2\ncan_move\t3\nturn_right\t6\nmove\t13\nmove\t13\n' "finished" 3 \
  'ok' 'ok' 'ok\tfalse'

check "an error reply stops the program with exit code 1" \
  "${launched}"$'program_started\t0\nmove\t2\n' "" 1 \
  'ok' 'error\tYou walked into a wall'

check "a done reply stops the program with exit code 0" \
  "${launched}"$'program_started\t0\nmove\t2\n' "" 0 \
  'ok' 'done'

program_dir="$(copy_program syntax-error)"
build_output="$(bin/build-program.sh "${program_dir}" 2>&1)"
build_exit_code=$?
name="a syntax error fails the build and names its line"
if [[ "${build_exit_code}" -ne 0 && "${build_output}" == *"Syntax error at line 2"* ]]; then
  echo "${name}: passed"
else
  echo "${name}: failed"
  echo "exit code ${build_exit_code}, output: ${build_output}"
  exit_code=1
fi

program_dir="$(copy_program maze)"
name="a program that hasn't been built doesn't run"
run_output="$(bin/run-program.sh "${program_dir}" 2>&1)"
report "${name}" "exit code" 1 "$?" &&
  report "${name}" "output" "The program hasn't been built. Run bin/build-program.sh first." "${run_output}" &&
  echo "${name}: passed"

exit ${exit_code}
