/* A small program for bin/run-program-tests.sh. */
call move
if can_move() then
  call turn_left
else
  call turn_right
call twice
say 'finished'
exit 3

twice: procedure
  do 2
    call move
  end
  return
