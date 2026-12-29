/*
 * worlds-host runs a student's program with Regina, and reports what the
 * program does on the calls pipe.
 *
 * Usage: worlds-host <student file> <program file>
 * For example: worlds-host main.rexx .build/main.rexx
 *
 * The program file is the student's file with the libraries after it, so the
 * student's lines keep their numbers. The host runs it with "trace R" put in
 * front of its first line, and Regina hands every trace line to the RXSIO
 * exit below. Each trace line names the clause's line and shows its depth of
 * calls by its indentation:
 *
 *      3 *-* x = f(2)
 *      7 *-*  f:
 *        *-*  procedure
 *      8 *-*  return arg(1) * 2
 *        >=>   "4"
 *
 * From these the host sends @line_started for each line of the student's
 * file, and @variable_changed for each variable that changed since the last
 * clause, read from Regina's variable pool.
 *
 * The program's world calls go through the WORLDS_CALL function registered
 * here, so the host writes everything on the calls pipe, in order.
 */

#define INCL_RXSHV
#define INCL_RXSYSEXIT
#define INCL_RXFUNC
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <rexxsaa.h>

#define LINE_LIMIT 10000
#define MAX_VALUE (64 * 1024)

static FILE *calls;
static FILE *replies;
static const char *replies_path;

/* The number of lines in the student's file. Higher lines are the libraries. */
static int student_lines;
static char *student_source;
static long student_length;

/* ---------- Writing events ---------- */

static void put_field(const char *text, size_t length) {
  for (size_t i = 0; i < length; i++) {
    char c = text[i];
    switch (c) {
      case '\t': fputs("\\t", calls); break;
      case '\n': fputs("\\n", calls); break;
      case '\r': fputs("\\r", calls); break;
      case '\\': fputs("\\\\", calls); break;
      default: fputc(c, calls);
    }
  }
}

static void put_line_number(int line) {
  fputc('\t', calls);
  if (line > 0) fprintf(calls, "%d", line);
}

/* ---------- The spelling of names ---------- */

/*
 * Regina gives every name in upper case. The host shows each one as the
 * student first wrote it, so "Total" in main.rexx is reported as "Total".
 * A compound name keeps its tail, so "S.1" is reported as "s.1".
 */
typedef struct { char *upper; char *spelling; } spelling;
static spelling *spellings;
static int spelling_count, spelling_capacity;

static int symbol_char(char c) {
  return isalnum((unsigned char)c) || strchr("_!?@#$.", c) != NULL;
}

static void add_spelling(const char *start, size_t length) {
  if (isdigit((unsigned char)start[0]) || start[0] == '.') return;
  const char *dot = memchr(start, '.', length);
  if (dot) length = dot - start + 1;
  char *upper = malloc(length + 1);
  for (size_t i = 0; i < length; i++) upper[i] = toupper((unsigned char)start[i]);
  upper[length] = 0;
  for (int i = 0; i < spelling_count; i++) {
    if (!strcmp(spellings[i].upper, upper)) { free(upper); return; }
  }
  if (spelling_count == spelling_capacity) {
    spelling_capacity = spelling_capacity ? spelling_capacity * 2 : 64;
    spellings = realloc(spellings, spelling_capacity * sizeof *spellings);
  }
  spellings[spelling_count].upper = upper;
  spellings[spelling_count].spelling = strndup(start, length);
  spelling_count++;
}

/* Collects every symbol in the student's file, skipping comments and strings. */
static void read_spellings(void) {
  const char *s = student_source, *end = student_source + student_length;
  while (s < end) {
    if (s[0] == '/' && s + 1 < end && s[1] == '*') {
      int depth = 0;
      while (s < end) {
        if (s[0] == '/' && s + 1 < end && s[1] == '*') { depth++; s += 2; }
        else if (s[0] == '*' && s + 1 < end && s[1] == '/') { s += 2; if (--depth == 0) break; }
        else s++;
      }
    } else if (s[0] == '-' && s + 1 < end && s[1] == '-') {
      while (s < end && *s != '\n') s++;
    } else if (*s == '\'' || *s == '"') {
      char quote = *s++;
      while (s < end && *s != quote && *s != '\n') s++;
      if (s < end) s++;
    } else if (symbol_char(*s)) {
      const char *start = s;
      while (s < end && symbol_char(*s)) s++;
      add_spelling(start, s - start);
    } else {
      s++;
    }
  }
}

/* Writes a variable's name as the student spelled it. */
static void put_name(const char *name) {
  const char *dot = strchr(name, '.');
  size_t stem = dot ? (size_t)(dot - name + 1) : strlen(name);
  for (int i = 0; i < spelling_count; i++) {
    if (strlen(spellings[i].upper) == stem && !strncmp(spellings[i].upper, name, stem)) {
      fputs(spellings[i].spelling, calls);
      put_field(name + stem, strlen(name + stem));
      return;
    }
  }
  put_field(name, strlen(name));
}

/* ---------- Tables of variables ---------- */

/* A hash table from each variable's name to the value it had at the last clause. */
typedef struct { char *name; char *value; size_t length; unsigned seen; } entry;
typedef struct { entry *entries; size_t capacity, count; } table;

static unsigned long hash(const char *s) {
  unsigned long h = 1469598103934665603UL;
  while (*s) { h ^= (unsigned char)*s++; h *= 1099511628211UL; }
  return h;
}

static entry *find(table *t, const char *name, int create);

static void grow(table *t) {
  table bigger = { calloc(t->capacity ? t->capacity * 2 : 64, sizeof(entry)), t->capacity ? t->capacity * 2 : 64, 0 };
  for (size_t i = 0; i < t->capacity; i++) {
    if (t->entries[i].name) {
      entry *e = find(&bigger, t->entries[i].name, 1);
      free(e->name);
      *e = t->entries[i];
    }
  }
  free(t->entries);
  *t = bigger;
}

static entry *find(table *t, const char *name, int create) {
  if (create && (t->count + 1) * 2 > t->capacity) grow(t);
  if (!t->capacity) return NULL;
  size_t i = hash(name) & (t->capacity - 1);
  while (t->entries[i].name) {
    if (!strcmp(t->entries[i].name, name)) return &t->entries[i];
    i = (i + 1) & (t->capacity - 1);
  }
  if (!create) return NULL;
  t->entries[i].name = strdup(name);
  t->entries[i].value = NULL;
  t->count++;
  return &t->entries[i];
}

static void set_value(entry *e, const char *value, size_t length) {
  free(e->value);
  e->value = malloc(length + 1);
  memcpy(e->value, value, length);
  e->value[length] = 0;
  e->length = length;
}

static void clear(table *t) {
  for (size_t i = 0; i < t->capacity; i++) { free(t->entries[i].name); free(t->entries[i].value); }
  free(t->entries);
  t->entries = NULL; t->capacity = t->count = 0;
}

static void copy_into(table *to, table *from) {
  for (size_t i = 0; i < from->capacity; i++) {
    entry *e = &from->entries[i];
    if (e->name) set_value(find(to, e->name, 1), e->value, e->length);
  }
}

/* ---------- Frames ---------- */

/*
 * One frame for each routine that is running, at the depth Regina's trace
 * shows. A routine without "procedure" shares its caller's variables, so its
 * frame starts with a copy of the caller's table, and hands its table back
 * when it returns. A routine with "procedure" has its own variables, and hands
 * back only the ones it exposes.
 */
typedef struct {
  int line;          /* the line this frame is running, or 0 before its first */
  int is_procedure;
  int seed;          /* read the next table without reporting it */
  char **exposed;
  int exposed_count;
  table variables;
} frame;

static frame *frames;
static int depth, frame_capacity;
static int lines_sent;
static int tracing = 1;
static unsigned generation;

static int is_student_line(int line) { return line > 0 && line <= student_lines; }

static void push_frame(int line) {
  if (depth + 1 >= frame_capacity) {
    frame_capacity *= 2;
    frames = realloc(frames, frame_capacity * sizeof *frames);
  }
  frame *caller = &frames[depth];
  frame *f = &frames[++depth];
  memset(f, 0, sizeof *f);
  f->line = line;
  copy_into(&f->variables, &caller->variables);
}

static int exposes(frame *f, const char *name) {
  for (int i = 0; i < f->exposed_count; i++) {
    const char *x = f->exposed[i];
    size_t n = strlen(x);
    if (x[n - 1] == '.' ? !strncmp(x, name, n) : !strcmp(x, name)) return 1;
  }
  return 0;
}

static void pop_frame(void) {
  frame *f = &frames[depth], *caller = &frames[depth - 1];
  if (!f->is_procedure) {
    clear(&caller->variables);
    caller->variables = f->variables;
    memset(&f->variables, 0, sizeof f->variables);
  } else {
    for (size_t i = 0; i < f->variables.capacity; i++) {
      entry *e = &f->variables.entries[i];
      if (e->name && exposes(f, e->name)) set_value(find(&caller->variables, e->name, 1), e->value, e->length);
    }
  }
  clear(&f->variables);
  for (int i = 0; i < f->exposed_count; i++) free(f->exposed[i]);
  free(f->exposed);
  depth--;
}

/* Reads "procedure expose a b. c" into the frame's list of exposed names. */
static void read_procedure(frame *f, const char *clause) {
  f->is_procedure = 1;
  /* The procedure's own pool starts with only the exposed variables, which the host reads without reporting. */
  f->seed = 1;
  clear(&f->variables);
  const char *s = clause + strlen("procedure");
  while (*s == ' ') s++;
  if (strncasecmp(s, "expose", 6)) return;
  s += 6;
  for (;;) {
    while (*s == ' ' || *s == '(' || *s == ')') s++;
    if (!*s || *s == ';') break;
    const char *start = s;
    while (*s && *s != ' ' && *s != '(' && *s != ')' && *s != ';') s++;
    char *name = strndup(start, s - start);
    for (char *c = name; *c; c++) *c = toupper((unsigned char)*c);
    f->exposed = realloc(f->exposed, (f->exposed_count + 1) * sizeof *f->exposed);
    f->exposed[f->exposed_count++] = name;
  }
}

static int hidden(const char *name) {
  return !strcmp(name, "SIGL") || !strcmp(name, "RESULT");
}

/*
 * Compares the variables in Regina's pool with the frame's table, and sends
 * @variable_changed for each one that is new or has changed, naming the
 * frame's line. It only runs while the pool belongs to the frame.
 */
static void report_changes(frame *f) {
  if (!tracing || !calls || (!is_student_line(f->line) && !f->seed)) return;
  static char name[1024], value[MAX_VALUE];
  generation++;
  for (;;) {
    SHVBLOCK b;
    memset(&b, 0, sizeof b);
    b.shvcode = RXSHV_NEXTV;
    b.shvname.strptr = name; b.shvnamelen = sizeof name - 1;
    b.shvvalue.strptr = value; b.shvvaluelen = sizeof value - 1;
    ULONG rc = RexxVariablePool(&b);
    if (rc & RXSHV_LVAR) break;
    if (rc & ~(RXSHV_NEWV | RXSHV_TRUNC)) break;
    name[b.shvname.strlength] = 0;
    if (hidden(name)) continue;
    entry *e = find(&f->variables, name, 1);
    e->seen = generation;
    size_t length = b.shvvalue.strlength;
    if (e->value && e->length == length && !memcmp(e->value, value, length)) continue;
    set_value(e, value, length);
    if (f->seed || !is_student_line(f->line)) continue;
    fputs("@variable_changed", calls);
    put_line_number(f->line);
    fputc('\t', calls);
    put_name(name);
    fputc('\t', calls);
    put_field(value, length);
    fputc('\n', calls);
  }
  f->seed = 0;
  /* A dropped variable leaves the table, so setting it again reports it. */
  for (size_t i = 0; i < f->variables.capacity; i++) {
    entry *e = &f->variables.entries[i];
    if (e->name && e->seen != generation) { free(e->value); e->value = NULL; e->length = 0; }
  }
}

static void start_line(int line) {
  if (!tracing || !calls || !is_student_line(line)) return;
  if (lines_sent == LINE_LIMIT) {
    fputs("@lines_stopped", calls);
    put_line_number(line);
    fputc('\n', calls);
    tracing = 0;
    return;
  }
  lines_sent++;
  fprintf(calls, "@line_started\t%d\n", line);
}

/* ---------- The trace ---------- */

static int is_label(const char *clause) {
  size_t n = strlen(clause);
  if (n < 2 || clause[n - 1] != ':') return 0;
  for (size_t i = 0; i < n - 1; i++) if (!symbol_char(clause[i])) return 0;
  return 1;
}

/*
 * Error messages and the traceback come through the trace exit too. The host
 * keeps them, to send as @error_raised once the program has stopped:
 *
 *      9 +++    return m / 0
 *      2 +++ call outer 3
 *   Error 42 running ".build/main.rexx", line 9: Arithmetic overflow/underflow
 *   Error 42.3: Arithmetic overflow; divisor must not be zero
 */
static char **error_text;
static int error_text_count;

static void other_trace_text(const char *text) {
  fprintf(stderr, "%s\n", text);
  error_text = realloc(error_text, (error_text_count + 1) * sizeof *error_text);
  error_text[error_text_count++] = strdup(text);
}

/*
 * Regina indents each trace line by the number of routines and repeating DO
 * loops that are running. The host keeps one level for each, so it knows
 * which routine a clause belongs to. Regina traces a routine's label only
 * when the routine is called. The label of a function shows at its caller's
 * indent, and the label of a "call" at the routine's own.
 */
typedef struct { int indent; int routine; int returning; int return_indent; } level;
static level *levels;
static int level_count, level_capacity;
/* The line of a function's label, until its first clause shows. */
static int label_line;

static void push_level(int indent, int routine) {
  if (level_count == level_capacity) {
    level_capacity = level_capacity ? level_capacity * 2 : 64;
    levels = realloc(levels, level_capacity * sizeof *levels);
  }
  memset(&levels[level_count], 0, sizeof *levels);
  levels[level_count].indent = indent;
  levels[level_count].routine = routine;
  level_count++;
}

static void pop_level(void) {
  if (levels[level_count - 1].routine) pop_frame();
  level_count--;
}

static int innermost_routine(void) {
  for (int i = level_count - 1; i > 0; i--) if (levels[i].routine) return i;
  return 0;
}

/*
 * Once a routine's return has run, the next clause is its caller's, unless
 * it belongs to a function called by the return's own expression. That
 * function's label shows at the return's indent.
 */
static void finish_returns(int indent, int label) {
  for (;;) {
    int r = innermost_routine();
    if (!r || !levels[r].returning) return;
    if (label && indent == levels[r].return_indent) return;
    if (label_line && indent > levels[r].return_indent) return;
    while (level_count > r) pop_level();
  }
}

/*
 * The student's line that is running. While a library routine runs, it is the
 * caller's line. Once a routine's return has run, its caller's line is
 * running, so "say f(2)" names its own line after f's lines.
 */
static int current_line(void) {
  int d = depth;
  for (int i = level_count - 1; i > 0; i--) {
    if (!levels[i].routine) continue;
    if (!levels[i].returning) break;
    d--;
  }
  for (int i = d; i >= 0; i--) {
    if (is_student_line(frames[i].line)) return frames[i].line;
  }
  return 0;
}

static int starts_with_word(const char *clause, const char *word) {
  size_t n = strlen(word);
  return !strncasecmp(clause, word, n) && (clause[n] == 0 || clause[n] == ' ');
}

static void trace_clause(int line, int indent, const char *clause) {
  int label = is_label(clause);
  finish_returns(indent, label);
  while (level_count > 1 && indent < levels[level_count - 1].indent) pop_level();
  if (indent > levels[level_count - 1].indent) {
    if (label || label_line) {
      /* A routine has started. The pool is still the caller's here, so the caller's changes go first. */
      report_changes(&frames[depth]);
      push_frame(label_line ? label_line : line);
      push_level(indent, 1);
    } else {
      push_level(indent, 0);
    }
  }
  label_line = 0;
  /* The changes name the line the frame was running, and a caller's changes after a return name the caller's line. */
  report_changes(&frames[depth]);
  frame *f = &frames[depth];
  if (starts_with_word(clause, "procedure")) read_procedure(f, clause);
  int r = innermost_routine();
  if (starts_with_word(clause, "return") && r) {
    levels[r].returning = 1;
    levels[r].return_indent = indent;
  }
  if (line < 0) return;
  start_line(line);
  if (label && f->line > 0 && f->line != line) {
    /* This is a function's label, so the caller keeps its line until the function's first clause shows. */
    label_line = line;
    return;
  }
  f->line = line;
}

static void trace_text(const char *text) {
  const char *s = text;
  while (*s == ' ') s++;
  int line = -1;
  if (isdigit((unsigned char)*s)) {
    line = atoi(s);
    while (isdigit((unsigned char)*s)) s++;
    if (*s == ' ') s++;
  }
  if (strncmp(s, "*-*", 3)) {
    if (s[0] == '>' && s[1] && s[2] == '>') return;
    other_trace_text(text);
    return;
  }
  s += 3;
  int spaces = 0;
  while (s[spaces] == ' ') spaces++;
  trace_clause(line, spaces > 0 ? spaces - 1 : 0, s + spaces);
}

/* ---------- Exits and functions ---------- */

static LONG APIENTRY say_text(const char *text, size_t length);

static LONG APIENTRY io_exit(LONG function, LONG subfunction, PEXIT parameters) {
  if (subfunction == RXSIOTRC) {
    RXSIOTRC_PARM *p = (RXSIOTRC_PARM *)parameters;
    char *text = strndup(p->rxsio_string.strptr, p->rxsio_string.strlength);
    trace_text(text);
    free(text);
    return RXEXIT_HANDLED;
  }
  if (subfunction == RXSIOSAY) {
    RXSIOSAY_PARM *p = (RXSIOSAY_PARM *)parameters;
    return say_text(p->rxsio_string.strptr, p->rxsio_string.strlength);
  }
  return RXEXIT_NOT_HANDLED;
}

/* Each say is sent as @stdout_written with the student's line that is running, and doesn't reach standard output. */
static LONG APIENTRY say_text(const char *text, size_t length) {
  if (!calls) return RXEXIT_NOT_HANDLED;
  fputs("@stdout_written", calls);
  put_line_number(current_line());
  fputc('\t', calls);
  put_field(text, length);
  put_field("\n", 1);
  fputc('\n', calls);
  return RXEXIT_HANDLED;
}

static char *read_reply(void) {
  static char *reply;
  static size_t capacity;
  if (!replies) replies = fopen(replies_path, "r");
  if (!replies) return NULL;
  ssize_t n = getline(&reply, &capacity, replies);
  if (n < 0) return NULL;
  if (n > 0 && reply[n - 1] == '\n') reply[--n] = 0;
  return reply;
}

/* WORLDS_CALL(message) sends one world call and returns the engine's reply. */
static APIRET APIENTRY worlds_call(PCSZ name, ULONG argc, PRXSTRING argv, PCSZ queue, PRXSTRING result) {
  if (argc != 1 || !calls) return 40;
  fwrite(argv[0].strptr, 1, argv[0].strlength, calls);
  fputc('\n', calls);
  fflush(calls);
  char *reply = read_reply();
  if (!reply) reply = "error\tThe engine didn't reply.";
  size_t n = strlen(reply);
  if (n > RXAUTOBUFLEN) result->strptr = RexxAllocateMemory(n);
  memcpy(result->strptr, reply, n);
  result->strlength = n;
  return 0;
}

/* The name of the routine that holds a line of the student's file, or "" for the main program. */
static void put_routine(int line) {
  const char *s = student_source, *end = student_source + student_length;
  const char *name = NULL;
  size_t length = 0;
  for (int n = 1; s < end && n <= line; n++) {
    const char *eol = memchr(s, '\n', end - s);
    if (!eol) eol = end;
    const char *t = s;
    while (t < eol && (*t == ' ' || *t == '\t')) t++;
    const char *start = t;
    while (t < eol && symbol_char(*t)) t++;
    if (t > start && t < eol && *t == ':') { name = start; length = t - start; }
    s = eol + 1;
  }
  if (name) put_field(name, length);
}

static void send_error(void) {
  int line = 0;
  char type[64] = "", *message = NULL, *detail = NULL;
  for (int i = 0; i < error_text_count; i++) {
    const char *t = error_text[i];
    int number, sub;
    char *colon;
    if (sscanf(t, "Error %d.%d: ", &number, &sub) == 2 && (colon = strstr(t, ": "))) {
      snprintf(type, sizeof type, "Error %d.%d", number, sub);
      detail = colon + 2;
    } else if (sscanf(t, "Error %d running ", &number) == 1) {
      snprintf(type, sizeof type, "Error %d", number);
      const char *at = strstr(t, "\", line ");
      if (at) line = atoi(at + 8);
      colon = strstr(at ? at : t, ": ");
      if (colon) message = colon + 2;
    }
  }
  if (!type[0]) return;
  /* The innermost frame in the student's file gives the line, if the error is inside a library. */
  if (!is_student_line(line)) {
    line = 0;
    for (int i = 0; i < error_text_count && !line; i++) {
      int l;
      if (sscanf(error_text[i], " %d +++", &l) == 1 && is_student_line(l)) line = l;
    }
  }
  fputs("@error_raised\truntime", calls);
  put_line_number(line);
  fputc('\t', calls);
  put_field(type, strlen(type));
  fputc('\t', calls);
  const char *text = detail ? detail : message ? message : "";
  put_field(text, strlen(text));
  fputs("\tfile\tmain.rexx\traw\t", calls);
  for (int i = 0; i < error_text_count; i++) {
    if (i) put_field("\n", 1);
    put_field(error_text[i], strlen(error_text[i]));
  }
  fputc('\n', calls);
  /* Regina writes the traceback innermost first, which is the order the frames go in. */
  for (int i = 0; i < error_text_count; i++) {
    int l;
    if (sscanf(error_text[i], " %d +++", &l) != 1 || !is_student_line(l)) continue;
    fprintf(calls, "@error_frame_added\t%d\tmain.rexx\t", l);
    put_routine(l);
    fputc('\n', calls);
  }
}

/* RexxStart gives a negative code when the program stopped with an error. */
static void at_end(LONG rc) {
  if (rc < 0 && calls) send_error();
}

/* ---------- Main ---------- */

static char *read_file(const char *path, long *length) {
  FILE *f = fopen(path, "rb");
  if (!f) { perror(path); exit(1); }
  fseek(f, 0, SEEK_END);
  *length = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *text = malloc(*length + 1);
  if (fread(text, 1, *length, f) != (size_t)*length) { perror(path); exit(1); }
  text[*length] = 0;
  fclose(f);
  return text;
}

int main(int argc, char **argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: worlds-host main.rexx .build/main.rexx\n");
    return 1;
  }
  student_source = read_file(argv[1], &student_length);
  for (long i = 0; i < student_length; i++) if (student_source[i] == '\n') student_lines++;
  if (student_length > 0 && student_source[student_length - 1] != '\n') student_lines++;
  read_spellings();

  long program_length;
  char *program = read_file(argv[2], &program_length);
  /* "trace R" goes in front of the first line, so no line moves. */
  const char *prefix = "trace R; ";
  char *traced = malloc(strlen(prefix) + program_length + 1);
  strcpy(traced, prefix);
  memcpy(traced + strlen(prefix), program, program_length + 1);

  const char *calls_path = getenv("INTEROP_CALLS");
  replies_path = getenv("INTEROP_REPLIES");
  if (calls_path && replies_path) {
    calls = fopen(calls_path, "w");
    if (!calls) { perror(calls_path); return 1; }
    setvbuf(calls, NULL, _IOFBF, 64 * 1024);
    fputs("program_started\t0\n", calls);
    fflush(calls);
    read_reply();
  }

  frame_capacity = 64;
  frames = calloc(frame_capacity, sizeof *frames);
  push_level(0, 1);

  RexxRegisterExitExe("WORLDS_IO", io_exit, NULL);
  RexxRegisterFunctionExe("WORLDS_CALL", worlds_call);
  RXSYSEXIT exits[] = { { "WORLDS_IO", RXSIO }, { NULL, RXENDLST } };
  RXSTRING instore[2] = { { strlen(traced), traced }, { 0, NULL } };
  RXSTRING result = { 0, NULL };
  SHORT return_code = 0;
  fflush(stdout);
  LONG rc = RexxStart(0, NULL, argv[2], instore, "SYSTEM", RXCOMMAND, exits, &return_code, &result);
  fflush(stdout);
  at_end(rc);
  if (calls) fflush(calls);
  if (rc < 0) return (256 + rc) & 0xff;
  if (rc > 0) return 1;
  return return_code & 0xff;
}
