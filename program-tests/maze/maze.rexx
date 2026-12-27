/* The test runner adds this file after your code, so your program can call these routines with no import. */
/* Rexx sets SIGL to the line of a call, and each routine passes it on. */

/* Moves the character one cell forward. */
move: procedure expose sigl; interop_line = sigl
  return exec_interop('move', interop_line)

/* Turns the character 90 degrees to its left. */
turn_left: procedure expose sigl; interop_line = sigl
  return exec_interop('turn_left', interop_line)

/* Turns the character 90 degrees to its right. */
turn_right: procedure expose sigl; interop_line = sigl
  return exec_interop('turn_right', interop_line)

/* Says whether the cell ahead of the character is free. */
can_move: procedure expose sigl; interop_line = sigl
  return exec_interop('can_move', interop_line) == 'true'

/* Says whether the cell to the character's left is free. */
can_turn_left: procedure expose sigl; interop_line = sigl
  return exec_interop('can_turn_left', interop_line) == 'true'

/* Says whether the cell to the character's right is free. */
can_turn_right: procedure expose sigl; interop_line = sigl
  return exec_interop('can_turn_right', interop_line) == 'true'

