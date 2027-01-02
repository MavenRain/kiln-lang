/* One child process and what the kernel counts for it. */
#ifndef KILN_MEASURE_H
#define KILN_MEASURE_H

typedef enum { MEASURE_EXIT, MEASURE_SIGNAL } MeasureEnd;

typedef struct {
    long long wall_ms, user_ms, system_ms;
    long long peak_bytes;
    MeasureEnd end;
    int code; /* the exit code or the number of the signal */
} Measure;

/* Starts ARGV[0], a path, with standard output on descriptor 2. The guard
   sends SIGALRM after LIMIT seconds (1 to 43200) and SIGKILL one second
   later if needed. Parent death triggers SIGKILL at once. Returns 0 when
   there is no result. */
int measure_child(char **argv, unsigned limit, Measure *out);

#endif
