/* Sends one call with the line of the program that made it, and returns the reply's value. */
/* It stops the program if the engine replies with an error, or says the scenario is complete. */
exec_interop: procedure
  message = arg(1) || '09'x || arg(2)
  do i = 3 to arg()
    message = message || '09'x || arg(i)
  end

  /* The runner's worlds-host registers worlds_call, which writes the call on the calls pipe beside its trace. */
  if rxfuncquery('worlds_call') == 0 then
    reply = worlds_call(message)
  else do
    calls = value('INTEROP_CALLS', , 'SYSTEM')
    replies = value('INTEROP_REPLIES', , 'SYSTEM')
    /* Regina keeps each stream open by its name, so the first call finds the pipe unopened. */
    if stream(calls, 'S') == 'UNKNOWN' then do
      call stream calls, 'C', 'OPEN WRITE'
      call lineout calls, 'program_started' || '09'x || 0
      call linein replies
    end
    call lineout calls, message
    reply = linein(replies)
  end

  parse var reply status '09'x value
  if status == 'done' then exit 0
  if status \== 'ok' then exit 1
  return value

interop_boolean: procedure
  if arg(1) == 1 then return 'true'
  return 'false'
