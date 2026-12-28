# Turns Regina's report of a syntax error into one @error_raised event for the calls pipe.
#
#   Error 6 running "/path/main.rexx", line 2: Unmatched "/*" or quote
#   Error 6.3: Unmatched double quote (")
#
# becomes @error_raised, syntax, 2, Error 6.3, Unmatched double quote ("), with tabs between them.
# Errors from Regina's grammar have the line only in the second message:
#
#   Error 64 running "/path/main.rexx": [Syntax error while parsing]
#   Error 64.1: [Syntax error at line 2]

function escape(text) {
  gsub(/\\/, "\\\\", text)
  gsub(/\t/, "\\t", text)
  gsub(/\r/, "\\r", text)
  return text
}

{ raw = raw (NR > 1 ? "\\n" : "") escape($0) }

/^Error [0-9]+ running / && type == "" {
  type = $1 " " $2
  if (match($0, /", line [0-9]+: /)) {
    line = substr($0, RSTART + 8, RLENGTH - 10) + 0
    message = substr($0, RSTART + RLENGTH)
  } else if (match($0, /": /)) {
    message = substr($0, RSTART + 3)
  }
}

/^Error [0-9]+\.[0-9]+: / && detail == "" {
  type = $1 " " substr($2, 1, length($2) - 1)
  detail = substr($0, index($0, ": ") + 2)
  if (detail ~ /^\[Syntax error at line [0-9]+\]$/) {
    line = substr(detail, 23, length(detail) - 23) + 0
    detail = "Syntax error"
  }
}

END {
  if (type == "") exit
  if (detail != "") message = detail
  sub(/^\[/, "", message)
  sub(/\]$/, "", message)
  printf "@error_raised\tsyntax\t%s\t%s\t%s\tfile\tmain.rexx\traw\t%s\n", line, escape(type), escape(message), raw
}
