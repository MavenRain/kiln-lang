/* An HTTP client for the tests that start `langc --record DIR serve 0`. A fault is as in harness.h.
   A wrong server is not a fault: its reply, its output or its exit shows it. */
#ifndef KILN_S12_CLIENT_H
#define KILN_S12_CLIENT_H

#include "harness.h"
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>

enum {
    HTTP_LIMIT_MS = 10000, /* for each read of the client, if the server does not check a real proof */
    HTTP_ALARM_S = 60      /* the life of a server that no test stops */
};

typedef struct {
    pid_t pid;     /* 0 if there is no process to wait for */
    int out, err;  /* the ends of its two streams that the test reads */
    unsigned port; /* 0 if no good URL line came */
    char text[64];
    Blob url;      /* the only correct output, the URL line. Its bytes are in TEXT */
    Outcome end;   /* the exit and the full streams, after server_stop */
} Server;

/* Add the bytes of FD up to its end, or up to a line end if LINE is 1. Each read has the limit.
   The result is 1 if this end came. */
static int stream_read(int fd, int line, int limit_ms, Blob *out)
{
    struct pollfd one = {fd, POLLIN, 0};
    unsigned char part[1024];
    ssize_t n = 1;
    int full = 0;
    while (n > 0 && !full) {
        n = poll(&one, 1, limit_ms) == 1 ? read(fd, part, sizeof(part)) : -1;
        if (n > 0 && !blob_add(out, part, (size_t)n))
            return 0;
        full = line && n > 0 && memchr(part, '\n', (size_t)n);
    }
    return line ? full : !n;
}

/* As command_child, but the streams are pipes. The alarm stays after execve, so the server ends
   also if the test does not stop it. The signals are those of a new process: a test that ignores
   SIGPIPE must not hide that the server does not. */
static void server_child(char **argv, int out, int err, unsigned seconds)
{
    char *env[] = {NULL};
    sigset_t none;
    int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
    setpgid(0, 0);
    signal(SIGALRM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    sigemptyset(&none);
    alarm(seconds);
    if (in < 3 || out < 3 || err < 3 || dup2(in, 0) != 0 || dup2(out, 1) != 1 || dup2(err, 2) != 2
        || sigprocmask(SIG_SETMASK, &none, NULL))
        _exit(126);
    execve(argv[0], argv, env);
    _exit(127);
}

/* Start `COMMAND --record RECORD serve 0` and read its first line. */
static int server_start(Server *s, char *command, char *record, unsigned seconds)
{
    char *argv[] = {command, "--record", record, "serve", "0", NULL};
    int end[4] = {-1, -1, -1, -1}, ok, i;
    memset(s, 0, sizeof(*s));
    ok = !pipe(end) && !pipe(end + 2);
    for (i = 0; ok && i < 4; ++i)
        ok = fcntl(end[i], F_SETFD, FD_CLOEXEC) != -1;
    s->pid = ok ? fork() : -1;
    if (!s->pid)
        server_child(argv, end[1], end[3], seconds);
    if (s->pid < 0) {
        setup_fault("cannot start", "serve");
        for (i = 0; i < 4; ++i)
            close(end[i]);
        s->pid = 0;
        return 0;
    }
    setpgid(s->pid, s->pid);
    close(end[1]);
    close(end[3]);
    s->out = end[0];
    s->err = end[2];
    if (stream_read(s->out, 1, HTTP_LIMIT_MS, &s->end.out))
        snprintf(s->text, sizeof(s->text), "%.*s", (int)s->end.out.n, (const char *)s->end.out.p);
    sscanf(s->text, "http://127.0.0.1:%5u", &s->port);
    snprintf(s->text, sizeof(s->text), "http://127.0.0.1:%u/v1/verify\n", s->port);
    s->url.p = (unsigned char *)s->text;
    s->url.n = strlen(s->text);
    return 1;
}

/* Send all bytes. A server that does not take them ends this, and the reply then shows the result. */
static void bytes_send(int fd, const Blob *b)
{
    struct pollfd one = {fd, POLLOUT, 0};
    void (*previous)(int) = signal(SIGPIPE, SIG_IGN);
    size_t done = 0;
    ssize_t k = 1;
    while (done < b->n && (k > 0 || errno == EAGAIN) && poll(&one, 1, HTTP_LIMIT_MS) == 1) {
        k = write(fd, b->p + done, b->n - done);
        done += k > 0 ? (size_t)k : 0;
    }
    signal(SIGPIPE, previous);
}

/* Send one request with a statement and a proof file, and read the reply up to the end of the
   output. The result is 1 if this end came. */
static int server_ask(const Server *s, const Blob *statement, const Blob *proof, int limit_ms, Blob *reply)
{
    const unsigned long n = (unsigned long)statement->n;
    const unsigned char length[4] = {
        (unsigned char)n, (unsigned char)(n >> 8), (unsigned char)(n >> 16), (unsigned char)(n >> 24)
    };
    struct sockaddr_in to;
    Blob request = {NULL, 0};
    char head[200];
    int ok, fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return setup_fault("cannot make", "a socket");
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)s->port);
    to.sin_addr.s_addr = htonl(0x7f000001);
    snprintf(head, sizeof(head),
             "POST /v1/verify HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n"
             "Content-Type: application/octet-stream\r\nContent-Length: %lu\r\n\r\n",
             s->port, (unsigned long)(sizeof(length) + statement->n + proof->n));
    ok = text_add(&request, head) && blob_add(&request, length, sizeof(length))
        && blob_add(&request, statement->p, statement->n) && blob_add(&request, proof->p, proof->n)
        && !connect(fd, (const struct sockaddr *)&to, sizeof(to)) && fcntl(fd, F_SETFL, O_NONBLOCK) != -1;
    if (ok)
        bytes_send(fd, &request);
    ok = ok && stream_read(fd, 0, limit_ms, reply);
    close(fd);
    blob_free(&request);
    return ok;
}

/* Add the exact reply for a STATUS and the LINE of the command. Its Date is that of GOT, if this
   is in 60 s of the clock. */
static int reply_add(Blob *out, const Blob *got, int status, const Blob *line)
{
    static const struct { int status; const char *text; } known[] = {
        {200, "200 OK"}, {409, "409 Conflict"}, {422, "422 Unprocessable Content"},
        {500, "500 Internal Server Error"}
    };
    const time_t now = time(NULL);
    const size_t count = sizeof(known)/sizeof(*known), size = 29;
    char date[30], rest[128];
    struct tm parts;
    time_t t;
    size_t i = 0;
    int same = 0;
    while (i < count && known[i].status != status)
        ++i;
    if (i == count)
        return setup_fault("unknown status", "reply");
    if (!text_add(out, "HTTP/1.1 ") || !text_add(out, known[i].text) || !text_add(out, "\r\nDate: "))
        return 0;
    for (t = now - 60; !same && t <= now + 60; ++t) {
        if (!gmtime_r(&t, &parts)
            || strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S GMT", &parts) != size)
            return setup_fault("cannot write", "a date");
        same = got->n >= out->n + size && !memcmp(got->p + out->n, date, size);
    }
    snprintf(rest, sizeof(rest),
             "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: %lu\r\n\r\n",
             (unsigned long)line->n);
    return text_add(out, date) && text_add(out, rest) && blob_add(out, line->p, line->n);
}

/* Stop the server with SIGINT, then read what is left of both streams. */
static int server_stop(Server *s, int limit_ms)
{
    const struct timespec nap = {0, 2000000};
    struct timespec from;
    int status = 0, ok;
    pid_t got;
    clock_gettime(CLOCK_MONOTONIC, &from);
    kill(s->pid, SIGINT);
    while (!(got = waitpid(s->pid, &status, WNOHANG)) && elapsed_ms(&from) < limit_ms)
        nanosleep(&nap, NULL);
    if (!got) {
        s->end.late = 1;
        kill(-s->pid, SIGKILL);
        kill(s->pid, SIGKILL);
        got = waitpid(s->pid, &status, 0);
    }
    ok = got == s->pid ? 1 : setup_fault("cannot wait", "serve");
    s->pid = 0;
    s->end.code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    s->end.signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    ok = s->end.code == 126 || s->end.code == 127 ? setup_fault("the command did not start", "serve") : ok;
    ok = (stream_read(s->out, 0, limit_ms, &s->end.out) && stream_read(s->err, 0, limit_ms, &s->end.err)
          ? 1 : setup_fault("cannot read the output", "serve")) && ok;
    close(s->out);
    close(s->err);
    return ok;
}

#endif
