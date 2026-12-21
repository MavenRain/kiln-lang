/* kiln-lang S0 stub: the version line and the check --json envelope. */
#include <stdio.h>
#include <string.h>

#define VERSION "kiln-lang 0.0.0 (S0 stub)"
#define HEAD "{\"schema\":\"kiln-check-v1\","
#define COUNTS "\"counts\":{\"parsed\":0,\"typed\":0,\"laws_discharged\":0,\"tests_passed\":0,\"circuit_rows\":0},"

static int is_space(int c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Skips white space. Returns 1 when other content starts at line:col. */
static int has_content(FILE *f, long *line, long *col)
{
    int c = fgetc(f);
    while (c != EOF && is_space(c)) {
        *col = (c == '\n') ? 1 : *col + 1;
        *line += (c == '\n');
        c = fgetc(f);
    }
    return c != EOF;
}

static int fault_io(const char *path)
{
    fputs(HEAD "\"ok\":false," COUNTS "\"diagnostics\":[{\"code\":\"IO\",\"def\":\"\",\"line\":0,\"col\":0,\"message\":\"cannot read the file\",\"hint\":\"give the path of a readable file\"}]}\n", stdout);
    fprintf(stderr, "langc: IO: cannot read %s\n", path);
    return 2;
}

static int accept_empty(void)
{
    fputs(HEAD "\"ok\":true," COUNTS "\"diagnostics\":[]}\n", stdout);
    return 0;
}

static int refuse_not_yet(long line, long col)
{
    printf(HEAD "\"ok\":false," COUNTS "\"diagnostics\":[{\"code\":\"NOT_YET\",\"def\":\"\",\"line\":%ld,\"col\":%ld,\"message\":\"the S0 stub accepts only an empty file\",\"hint\":\"the parser arrives in S1; see docs/PLAN.md\"}]}\n", line, col);
    fprintf(stderr, "langc: NOT_YET: %ld:%ld: the S0 stub accepts only an empty file\n", line, col);
    return 1;
}

static int check_json(const char *path)
{
    long line = 1;
    long col = 1;
    int content;
    int read_error;
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return fault_io(path);
    content = has_content(f, &line, &col);
    read_error = ferror(f);
    if (fclose(f) != 0 || read_error)
        return fault_io(path);
    return content ? refuse_not_yet(line, col) : accept_empty();
}

static int version(void)
{
    puts(VERSION);
    return 0;
}

static int usage(void)
{
    fputs("usage: langc --version | langc check --json FILE\n", stderr);
    return 2;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0)
        return version();
    if (argc == 4 && strcmp(argv[1], "check") == 0 && strcmp(argv[2], "--json") == 0)
        return check_json(argv[3]);
    return usage();
}
