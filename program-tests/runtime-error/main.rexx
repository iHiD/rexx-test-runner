/* A program for bin/run-program-tests.sh that divides by zero inside a routine. */
call outer 3
exit

outer: procedure
  parse arg n
  return n / 0
