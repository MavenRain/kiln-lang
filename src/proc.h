#ifndef KILN_PROC_H
#define KILN_PROC_H

#include "fs.h"
#include <signal.h>
#include <sys/types.h>

typedef enum { PROC_EXIT, PROC_SIGNAL, PROC_FAULT, PROC_TIMEOUT, PROC_OVER } ProcTag;
typedef struct {
    unsigned count;
    unsigned char bytes[ACT_BYTES];
} ProcStream;
typedef struct {
    ProcTag tag;
    unsigned detail;
    ProcStream out, err;
} ProcResult;

typedef struct {
    const char *path, *cwd, *inputs, *outputs;
    char *argv[BUILD_ARGS + 2], *env[BUILD_ENV + 1];
    unsigned seconds, cap[2];
    volatile sig_atomic_t *stop;
} ProcSpec;

typedef struct {
    pid_t pid;
    int fd[3], started, interrupted, ended;
    unsigned cap[2];
    uint64_t deadline;
    ProcResult result;
} Proc;

void proc_start(Proc *p, const ProcSpec *cmd);
int proc_service(Proc **batch, unsigned n, volatile sig_atomic_t *stop, int wait);
void proc_collect(Proc **batch, unsigned n, volatile sig_atomic_t *stop);
void proc_finish(Proc *p, volatile sig_atomic_t *stop);

#endif
