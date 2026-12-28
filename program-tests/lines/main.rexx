/* A program for bin/run-program-tests.sh that tests the line trace. */
steps = walk(2)
call move; call move
say 'walked' steps
exit

walk: procedure
  parse arg count
  moved = 0
  do count
    call move
    moved = moved + 1
  end
  return moved
