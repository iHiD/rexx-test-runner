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
features=$'tests.results_per_test\ttests.task_ids\tprograms.stdout'
if command -v worlds-host > /dev/null; then
  features+=$'\tprograms.executed_lines\tprograms.stdout_per_line\tprograms.structured_errors'
fi
launched=$'@launched\t'"${features}"$'\n'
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
# The line trace's events are left out of the calls, unless TRACED is set.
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
    if [[ -n "${TRACED:-}" || ! "${line}" =~ ^@(line_started|variable_changed|lines_stopped) ]]; then
      calls+="${line}"$'\n'
    fi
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
  "${launched}"$'program_started\t0\nmove\t2\ncan_move\t3\nturn_left\t4\nmove\t13\nmove\t13\n@stdout_written\t8\tfinished\\n\n' "" 3 \
  'ok' 'ok' 'ok\ttrue'

check "a false reply takes the other branch" \
  "${launched}"$'program_started\t0\nmove\t2\ncan_move\t3\nturn_right\t6\nmove\t13\nmove\t13\n@stdout_written\t8\tfinished\\n\n' "" 3 \
  'ok' 'ok' 'ok\tfalse'

check "an error reply stops the program with exit code 1" \
  "${launched}"$'program_started\t0\nmove\t2\n' "" 1 \
  'ok' 'error\tYou walked into a wall'

check "a done reply stops the program with exit code 0" \
  "${launched}"$'program_started\t0\nmove\t2\n' "" 0 \
  'ok' 'done'

if command -v worlds-host > /dev/null; then
  program_dir="$(copy_program lines)"
  bin/build-program.sh "${program_dir}" > /dev/null 2>&1
  TRACED=1 check "the trace reports each line and the variables it changes" \
    "${launched}"$'program_started\t0\n@line_started\t2\n@line_started\t7\n@line_started\t8\n@variable_changed\t8\tcount\t2\n@line_started\t9\n@variable_changed\t9\tmoved\t0\n@line_started\t10\n@line_started\t11\nmove\t11\n@line_started\t12\n@variable_changed\t12\tmoved\t1\n@line_started\t13\n@line_started\t10\n@line_started\t11\nmove\t11\n@line_started\t12\n@variable_changed\t12\tmoved\t2\n@line_started\t13\n@line_started\t10\n@line_started\t14\n@variable_changed\t2\tsteps\t2\n@line_started\t3\nmove\t3\n@line_started\t3\nmove\t3\n@line_started\t4\n@stdout_written\t4\twalked 2\\n\n@line_started\t5\n' \
    "" 0

  program_dir="$(copy_program limit)"
  bin/build-program.sh "${program_dir}" > /dev/null 2>&1
  name="the trace stops after 10,000 lines and the program carries on"
  pipe_dir="$(mktemp -d)"
  mkfifo "${pipe_dir}/calls" "${pipe_dir}/replies"
  INTEROP_CALLS="${pipe_dir}/calls" INTEROP_REPLIES="${pipe_dir}/replies" \
    bin/run-program.sh "${program_dir}" > "${pipe_dir}/output" 2>&1 &
  exec 3< "${pipe_dir}/calls" 4> "${pipe_dir}/replies"
  events="$(while IFS= read -r line <&3; do echo "${line}"; [[ "${line}" == @* ]] || printf 'ok\n' >&4; done)"
  exec 3<&- 4>&-
  wait
  report "${name}" "lines started" 10000 "$(grep -c '^@line_started' <<< "${events}")" &&
    report "${name}" "last event" $'@lines_stopped\t3' "$(grep '^@lines' <<< "${events}")" &&
    report "${name}" "print" $'@stdout_written\t6\t50005000\\n' "$(grep '^@stdout' <<< "${events}")" &&
    echo "${name}: passed"
fi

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

# Builds a program with a stand-in caller, and prints the events the build sends.
function build_events {
  local pipe_dir
  pipe_dir="$(mktemp -d)"
  mkfifo "${pipe_dir}/calls"
  cat "${pipe_dir}/calls" > "${pipe_dir}/events" &
  local reader=$!
  exec 5> "${pipe_dir}/calls"
  INTEROP_CALLS="${pipe_dir}/calls" bin/build-program.sh "${1}" > /dev/null 2>&1
  exec 5>&-
  wait "${reader}"
  cat "${pipe_dir}/events"
}

if command -v worlds-host > /dev/null; then
  program_dir="$(copy_program syntax-error)"
  name="a syntax error is sent as an event"
  report "${name}" "event" $'@error_raised\tsyntax\t2\tError 64.1\tSyntax error\tfile\tmain.rexx' \
    "$(build_events "${program_dir}" | grep '^@error_raised' | cut -f 1-7)" &&
    echo "${name}: passed"

  program_dir="$(copy_program missing-end)"
  name="a missing END names the last line of main.rexx"
  report "${name}" "event" $'@error_raised\tsyntax\t3\tError 14\tIncomplete DO/SELECT/IF\tfile\tmain.rexx' \
    "$(build_events "${program_dir}" | grep '^@error_raised' | cut -f 1-7)" &&
    echo "${name}: passed"

  program_dir="$(copy_program runtime-error)"
  bin/build-program.sh "${program_dir}" > /dev/null 2>&1
  name="a runtime error is sent with a frame for each routine"
  pipe_dir="$(mktemp -d)"
  mkfifo "${pipe_dir}/calls" "${pipe_dir}/replies"
  INTEROP_CALLS="${pipe_dir}/calls" INTEROP_REPLIES="${pipe_dir}/replies" \
    bin/run-program.sh "${program_dir}" > "${pipe_dir}/output" 2>&1 &
  exec 3< "${pipe_dir}/calls" 4> "${pipe_dir}/replies"
  events="$(while IFS= read -r line <&3; do echo "${line}"; [[ "${line}" == @* ]] || printf 'ok\n' >&4; done)"
  exec 3<&- 4>&-
  wait $!
  run_exit_code=$?
  report "${name}" "error" $'@error_raised\truntime\t7\tError 42.3\tArithmetic overflow; divisor must not be zero\tfile\tmain.rexx' \
    "$(grep '^@error_raised' <<< "${events}" | cut -f 1-7)" &&
    report "${name}" "frames" $'@error_frame_added\t7\tmain.rexx\touter\n@error_frame_added\t2\tmain.rexx\t' \
      "$(grep '^@error_frame_added' <<< "${events}")" &&
    report "${name}" "exit code" 214 "${run_exit_code}" &&
    echo "${name}: passed"
fi

program_dir="$(copy_program maze)"
name="a program that hasn't been built doesn't run"
run_output="$(bin/run-program.sh "${program_dir}" 2>&1)"
report "${name}" "exit code" 1 "$?" &&
  report "${name}" "output" "The program hasn't been built. Run bin/build-program.sh first." "${run_output}" &&
  echo "${name}: passed"

exit ${exit_code}
