/* A real child. The parent receives only the two streams and staged files. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

/* Strip text after # within each input line. In the graph sweep,
   concatenate the entire ordered inputs after the literal node name. */
static int copy_source(FILE *out, const char *name)
{
    FILE *in = fopen(name, "rb");
    int c, comment = 0, ok;
    if (!in)
        return 0;
    while ((c = fgetc(in)) != EOF) {
        if (c == '#')
            comment = 1;
        if (c == '\n')
            comment = 0;
        if (!comment)
            fputc(c, out);
    }
    ok = !ferror(in);
    return !fclose(in) && ok;
}

static unsigned long long tick(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (unsigned long long)now.tv_sec * 1000000000 + now.tv_nsec;
}

static int deps(FILE *file, int n, char **args)
{
    char line[128] = {0};
    FILE *choice, *manifest;
    int i;
    if (!n || !(choice = fopen(args[0], "rb")))
        return 0;
    if (!fgets(line, sizeof(line), choice))
        line[0] = 0;
    fclose(choice);
    manifest = fopen("kiln.deps", "wb");
    if (!manifest)
        return 0;
    if (*line)
        fputs(line, manifest);
    if (fclose(manifest))
        return 0;
    line[strcspn(line, "\n")] = 0;
    for (i = 1; i < n; ++i) {
        const char *p = strstr(args[i], "/source/");
        if (p && !strcmp(p + 8, line))
            return access(args[i], F_OK) || copy_source(file, args[i]);
    }
    return 1;
}

static int contract(int argc, char **argv, char **env)
{
    const char *suffix = "/wd/output/obj/work";
    char cwd[1024], byte;
    return argc == 5 && !strcmp(argv[0], "/tools/cc") && !strcmp(argv[1], "a b") &&
        !strcmp(argv[2], "../../../../in/source/src/data") &&
        !strcmp(argv[3], "../../../../out/output/obj/out") && !strcmp(argv[4], "contract") &&
        env[0] && env[1] && !env[2] && !strcmp(env[0], "ONLY=one two") &&
        !strcmp(env[1], "TZ=UTC") && getcwd(cwd, sizeof(cwd)) &&
        strlen(cwd) > strlen(suffix) && !strcmp(cwd + strlen(cwd) - strlen(suffix), suffix) &&
        read(0, &byte, 1) == 0;
}

static int build_files(int argc, char **argv, char **env)
{
    unsigned long long start = tick();
    char *inputs[16], *outputs[16];
    const char *mode = "";
    int n = 0, w = 0, i, j;
    for (i = 1; i < argc; ++i) {
        if (strstr(argv[i], "/in/"))
            inputs[n++] = argv[i];
        else if (strstr(argv[i], "/out/"))
            outputs[w++] = argv[i];
        else
            mode = argv[i];
    }
    if (!strcmp(mode, "leak")) {
        FILE *f = fopen("unlisted", "wb");
        if (!f || fclose(f))
            return 97;
    }
    if (!strcmp(mode, "omit"))
        --w;
    /* Keep the forced termination case. Ignore the grace signal
       before the output tells the test it can send SIGINT. */
    if (!strcmp(mode, "wait") && signal(SIGTERM, SIG_IGN) == SIG_ERR)
        return 103;
    for (i = 0; i < w; ++i) {
        FILE *f = fopen(outputs[i], "wb");
        if (!f)
            return 98;
        if (!strcmp(mode, "headers")) {
            if (!deps(f, n, inputs))
                return 99;
        } else {
            if (!strcmp(mode, "contract") && contract(argc, argv, env))
                fputs("OK", f);
            if (!strncmp(mode, "node", 4))
                fputs(mode + 4, f);
            if (!strcmp(mode, "vary"))
                fprintf(f, "%ld", (long)getpid());
            for (j = 0; j < n; ++j)
                if (!copy_source(f, inputs[j]))
                    return 100;
        }
        if (ferror(f) || fclose(f))
            return 101;
    }
    if (!strcmp(mode, "signal")) {
        if (write(1, "out", 3) != 3 || write(2, "oops", 4) != 4)
            return 102;
        raise(SIGTERM);
    }
    if (!strcmp(mode, "pause")) {
        fputs("running", stdout);
        fflush(stdout);
        sleep(30);
    }
    if (!strcmp(mode, "wait")) {
        struct timespec delay = {0, 300000000};
        nanosleep(&delay, NULL);
    }
    if (!strcmp(mode, "overlap")) {
        struct timespec delay = {0, 150000000};
        nanosleep(&delay, NULL);
        printf("%llu %llu\n", start, tick());
    }
    if (!strcmp(mode, "fail"))
        return 7;
    return 0;
}

static void emit(int stream, unsigned count)
{
    unsigned char chunk[4096];
    memset(chunk, stream == 1 ? 'x' : 'y', sizeof(chunk));
    while (count) {
        size_t n = count < sizeof(chunk) ? count : sizeof(chunk);
        ssize_t done = write(stream, chunk, n);
        if (done <= 0)
            _exit(91);
        count -= (unsigned)done;
    }
}

int main(int argc, char **argv, char **env)
{
#ifdef SECOND_TOOL
    if (argc == 2 && !strcmp(argv[1], "edition"))
        return 2;
#endif
    if (argc == 3 && !strcmp(argv[1], "process")) {
        char byte;
        const char *mode = argv[2];
        if (strcmp(argv[0], "/tools/probe") || read(0, &byte, 1) != 0)
            return 92;
        if (!strcmp(mode, "empty"))
            return env[0] ? 93 : 0;
        if (!env[0] || !env[1] || env[2] || strcmp(env[0], "EMPTY=") ||
            strcmp(env[1], "LIMIT=a b") || access("here", F_OK))
            return 94;
        if (!strcmp(mode, "stdout") || !strcmp(mode, "stderr")) {
            emit(!strcmp(mode, "stdout") ? 1 : 2, 65536);
            return 0;
        }
        if (!strcmp(mode, "full")) {
            emit(2, 65535);
            emit(1, 65535);
            return 0;
        }
        if (!strncmp(mode, "group", 5)) {
            int fd = open("here", O_RDONLY);
            pid_t child;
            if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) || (child = fork()) < 0)
                return 96;
            if (!child) {
                close(0);
                close(1);
                close(2);
                sleep(3);
                _exit(0);
            }
            close(fd);
        }
        emit(1, 3);
        emit(2, 4);
        if (!strcmp(mode, "signal") || !strcmp(mode, "groupSignal"))
            raise(SIGTERM);
        if (!strcmp(mode, "timeout") || !strcmp(mode, "groupTimeout")) {
            sleep(30);
            return 95;
        }
        return !strcmp(mode, "code") ? 37 : 0;
    }
    return build_files(argc, argv, env);
}
