/* Private input, output and working trees for one checked action. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include "runtime.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define BIT(i) (1u << (i))

/* Private to stage.c. Each package is itself a checked source read.
   Only this encoding can introduce files below the working directory. */

static int pack_bytes(int fd, void *p, unsigned n)
{
    unsigned char *next = p;
    while (n) {
        ssize_t got = read(fd, next, n);
        if (got <= 0)
            return 0;
        next += got;
        n -= (unsigned)got;
    }
    return 1;
}

static int member_name(const SourcePack *pack, const char *name, unsigned n)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    unsigned i;
    if (!n || !*name || !strchr(alphabet, *name))
        return 0;
    for (i = 1; i < n; ++i)
        if (!name[i] || (!strchr(alphabet, name[i]) && !strchr("_.-", name[i])))
            return 0;
    for (i = 0; i < pack->count; ++i)
        if (!strcasecmp(name, pack->name[i]))
            return 0;
    return 1;
}

static FsCode member_data(int input, int wd, const char *path, unsigned n, Digest *digest)
{
    unsigned char block[ACT_BLOCK];
    int out;
    FsCode code = FS_OK;
    Sha3 state = {0};
    if (wd < 0)
        return lseek(input, n, SEEK_CUR) < 0 ? FS_IO : FS_OK;
    out = openat(wd, path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0400);
    if (out < 0)
        return fs_error(errno);
    while (n && code == FS_OK) {
        unsigned part = n < sizeof(block) ? n : sizeof(block);
        if (!pack_bytes(input, block, part)) {
            code = FS_IO;
            break;
        }
        sha3_feed(&state, block, part);
        fs_progress();
        code = fs_bytes(out, block, part);
        n -= part;
    }
    sha3_finish(&state, digest->hex);
    if (close(out) && code == FS_OK)
        code = FS_IO;
    return code;
}

static FsCode read_pack(int fd, int wd, SourcePack *pack)
{
    char header[8], response[PACK_FILES * (BUILD_TEXT + 5)];
    struct stat st;
    unsigned left, used = 0;
    if (fstat(fd, &st) || st.st_size < 8)
        return FS_IO;
    if (st.st_size > ACT_FILE)
        return FS_OVER;
    left = (unsigned)st.st_size - 8;
    if (!pack_bytes(fd, header, sizeof(header)) || memcmp(header, "KILNPK1\n", 8))
        return FS_IO;
    pack->count = 0;
    while (left) {
        char *name, path[BUILD_TEXT + 5];
        unsigned char fields[6];
        unsigned n, size;
        FsCode code;
        if (pack->count >= PACK_FILES)
            return FS_OVER;
        if (left < 6 || !pack_bytes(fd, fields, 6) || fields[0] > 1)
            return FS_IO;
        left -= 6;
        n = fields[1];
        if (n > BUILD_TEXT)
            return FS_OVER;
        name = pack->name[pack->count];
        if (n > left || !pack_bytes(fd, name, n))
            return FS_IO;
        name[n] = 0;
        if (!member_name(pack, name, n))
            return FS_IO;
        left -= n;
        size = (unsigned)fields[2] | ((unsigned)fields[3] << 8) |
               ((unsigned)fields[4] << 16) | ((unsigned)fields[5] << 24);
        if (size > left)
            return FS_IO;
        memcpy(path, "src/", 4);
        memcpy(path + 4, name, n + 1);
        code = member_data(fd, wd, path, size, &pack->file[pack->count]);
        if (code != FS_OK)
            return code;
        if (fields[0]) {
            if (n + 5 > sizeof(response) - used)
                return FS_OVER;
            memcpy(response + used, path, n + 4);
            used += n + 4;
            response[used++] = '\n';
        }
        ++pack->count;
        left -= size;
    }
    if (!used)
        return FS_IO;
    if (wd >= 0) {
        FsCode code;
        int out = openat(wd, "kiln.rsp", O_WRONLY | O_CREAT | O_EXCL |
                         O_NOFOLLOW | O_CLOEXEC, 0400);
        if (out < 0)
            return fs_error(errno);
        code = fs_bytes(out, response, used);
        if (close(out) && code == FS_OK)
            code = FS_IO;
        sha3_256(pack->response.hex, response, used);
        return code;
    }
    return FS_OK;
}

static FsCode unpack(int root, const char *path, const char *dir, SourcePack *pack)
{
    int fd, wd = -1;
    FsCode code = fs_file(root, path, &fd);
    if (code != FS_OK)
        return code;
    if (dir) {
        code = fs_directory(root, dir, 0, &wd);
        if (code == FS_OK && mkdirat(wd, "src", 0700))
            code = fs_error(errno);
    }
    if (code == FS_OK)
        code = read_pack(fd, wd, pack);
    if (wd >= 0)
        close(wd);
    close(fd);
    return code;
}

FsCode check_pack(int root, const char *path)
{
    SourcePack pack;
    return unpack(root, path, NULL, &pack);
}

void tree_close(BuildTree *tree)
{
    if (tree->state >= 0)
        close(tree->state);
    if (tree->root >= 0)
        close(tree->root);
    tree->root = tree->state = -1;
}

FsCode tree_open(BuildTree *tree, const char *dir, TreeMode mode)
{
    FsCode code;
    char *real;
    tree->root = tree->state = -1;
    real = realpath(dir, NULL);
    if (!real)
        return fs_error(errno);
    if (strlen(real) > ROOT_BYTES) {
        free(real);
        return FS_OUTSIDE;
    }
    strcpy(tree->base, real);
    free(real);
    tree->root = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (tree->root < 0)
        return fs_error(errno);
    if (flock(tree->root, (mode != TREE_QUERY ? LOCK_EX : LOCK_SH) | LOCK_NB)) {
        tree_close(tree);
        return FS_IO;
    }
    code = fs_directory(tree->root, "output/.kiln", mode == TREE_BUILD, &tree->state);
    if (mode != TREE_BUILD && code == FS_NOT_FOUND)
        return FS_OK;
    if (code != FS_OK)
        tree_close(tree);
    return code;
}

static int dot(const char *name)
{
    return !strcmp(name, ".") || !strcmp(name, "..");
}

/* Only remove a reserved private work directory. Bound work even
   when a failed tool has left an unexpected tree. */
static FsCode clear_work(int parent, const char *name, unsigned depth, unsigned *left)
{
    struct stat st;
    DIR *stream;
    FsCode code = FS_OK;
    int fd;
    if (!depth || !*left)
        return FS_OVER;
    --*left;
    fs_progress();
    if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW))
        return errno == ENOENT ? FS_OK : fs_error(errno);
    if (!S_ISDIR(st.st_mode))
        return unlinkat(parent, name, 0) ? fs_error(errno) : FS_OK;
    fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return fs_error(errno);
    stream = fdopendir(fd);
    if (!stream) {
        close(fd);
        return FS_IO;
    }
    while (code == FS_OK) {
        struct dirent *p;
        errno = 0;
        p = readdir(stream);
        if (!p) {
            if (errno)
                code = fs_error(errno);
            break;
        }
        if (!dot(p->d_name))
            code = clear_work(fd, p->d_name, depth - 1, left);
    }
    if (closedir(stream))
        code = FS_IO;
    if (code == FS_OK && unlinkat(parent, name, AT_REMOVEDIR))
        code = fs_error(errno);
    return code;
}

FsCode stage_close(BuildTree *tree, ActionJob *job)
{
    unsigned left = 4096;
    if (job->fd >= 0)
        close(job->fd);
    job->fd = -1;
    if (!job->stage[0])
        return FS_OK;
    return clear_work(tree->state, job->stage, FS_DEPTH, &left);
}

static FsCode directory(int fd, const char *path)
{
    int opened;
    FsCode code = fs_directory(fd, path, 1, &opened);
    if (code == FS_OK)
        close(opened);
    return code;
}

static FsCode work_path(const BuildRule *r, char dir[FS_PATH])
{
    char path[FS_PATH];
    FsCode code = fs_location(&r->cmd.cwd, path);
    if (code == FS_OK)
        snprintf(dir, FS_PATH, "wd/%s", path);
    return code;
}

static FsCode staged_path(const Location *loc, int output, char path[FS_PATH])
{
    char name[FS_PATH];
    FsCode code = fs_location(loc, name);
    if (code == FS_OK)
        snprintf(path, FS_PATH, "%s/%s", output ? "out" : "in", name);
    return code;
}

static FsCode prepare_files(BuildTree *tree, ActionJob *job, const BuildRule *r,
                            const ActionRecord *row, const char *cwd)
{
    FsCode code;
    unsigned i;
    if (mkdirat(tree->state, job->stage, 0700))
        return fs_error(errno);
    code = fs_directory(tree->state, job->stage, 0, &job->fd);
    if (code == FS_OK)
        code = directory(job->fd, "in");
    if (code == FS_OK)
        code = directory(job->fd, "out");
    if (code == FS_OK)
        code = directory(job->fd, cwd);
    for (i = 0; i < row->inputs && code == FS_OK; ++i) {
        char input[FS_PATH], copy[FS_PATH];
        const Artifact *a = &row->reads[i];
        if (!(row->available & BIT(i)))
            continue;
        if (!build_permits(r, ACT_READ, &a->loc))
            return FS_PERMISSION;
        code = fs_location(&a->loc, input);
        if (code == FS_OK)
            code = staged_path(&a->loc, 0, copy);
        if (code == FS_OK)
            code = fs_copy(tree->root, input, job->fd, copy, 0400, &a->digest);
    }
    for (i = 0; i < r->count && code == FS_OK; ++i) {
        char path[FS_PATH];
        code = staged_path(&r->outputs[i], 1, path);
        if (code == FS_OK) {
            *strrchr(path, '/') = 0;
            code = directory(job->fd, path);
        }
    }
    return code;
}

/* Use relative arguments. Host root paths and job numbers must not
   make the same command look different to a repeatable tool. */
ActionStatus stage_launch(BuildTree *tree, ActionJob *job, unsigned slot,
                          const BuildRule *r, const ActionRecord *row,
                          const RunOptions *options)
{
    const BuildCmd *c = &r->cmd;
    ProcSpec spec = {0};
    char env[BUILD_ENV][BUILD_NAME + BUILD_TEXT + 2];
    char args[BUILD_ARGS][FS_PATH], prefix[FS_DEPTH * 3 + 1] = "";
    char wd[FS_PATH], program[FS_PATH], base[HOST_BYTES], executable[HOST_BYTES];
    char inputs[HOST_BYTES], outputs[HOST_BYTES], cwd[HOST_BYTES];
    Digest actual;
    unsigned i;
    const char *p;
    memset(job, 0, sizeof(*job));
    job->fd = -1;
    if (slot >= 2 * BUILD_SLOTS || tree->state < 0)
        return RUN_FILE;
    snprintf(job->stage, sizeof(job->stage), "work.%u", slot);
    job->error = stage_close(tree, job);
    if (job->error == FS_OK)
        job->error = work_path(r, wd);
    if (job->error == FS_OK)
        job->error = prepare_files(tree, job, r, row, wd);
    if (job->error != FS_OK)
        return RUN_FILE;
    snprintf(program, sizeof(program), "bin%s", c->tool.path);
    job->error = fs_digest(tree->root, program, &actual);
    if (job->error != FS_OK || strcmp(actual.hex, c->tool.digest.hex) ||
        strcmp(actual.hex, row->tool.hex))
        return RUN_TOOL;
    snprintf(executable, sizeof(executable), "%s/%s", tree->base, program);
    snprintf(base, sizeof(base), "%s/output/.kiln/%s", tree->base, job->stage);
    snprintf(cwd, sizeof(cwd), "%s/%s", base, wd);
    snprintf(inputs, sizeof(inputs), "%s/in", base);
    snprintf(outputs, sizeof(outputs), "%s/out", base);
    spec.path = executable;
    spec.cwd = cwd;
    spec.inputs = inputs;
    spec.outputs = outputs;
    spec.seconds = c->seconds;
    spec.cap[0] = c->stdout_cap;
    spec.cap[1] = c->stderr_cap;
    spec.argv[0] = (char *)c->tool.path;
    for (p = wd; p; p = strchr(p, '/')) {
        strcat(prefix, "../");
        if (*p == '/')
            ++p;
    }
    for (i = 0; i < c->argc; ++i) {
        const BuildArg *a = &c->args[i];
        if (a->kind == ARG_PACK) {
            char input[FS_PATH];
            if (job->pack.count || !a->loc.source)
                return RUN_FILE;
            job->error = staged_path(&a->loc, 0, input);
            if (job->error == FS_OK)
                job->error = unpack(job->fd, input, wd, &job->pack);
            if (job->error != FS_OK)
                return RUN_FILE;
            spec.argv[i+1] = "@kiln.rsp";
        } else if (a->kind == ARG_LITERAL) {
            spec.argv[i+1] = (char *)a->loc.path;
        } else {
            char path[FS_PATH];
            job->error = staged_path(&a->loc, a->kind == ARG_WRITE, path);
            if (job->error != FS_OK)
                return RUN_FILE;
            snprintf(args[i], sizeof(args[i]), "%s%s", prefix, path);
            spec.argv[i+1] = args[i];
        }
    }
    for (i = 0; i < c->envc; ++i) {
        snprintf(env[i], sizeof(env[i]), "%s=%s", c->env[i].name, c->env[i].value);
        spec.env[i] = env[i];
    }
    if (options) {
        spec.stop = options->stop;
        if (options->phase)
            options->phase(PH_LAUNCH, slot % BUILD_SLOTS);
        if (*options->stop)
            return RUN_INTERRUPT;
    }
    proc_start(&job->proc, &spec);
    return job->proc.interrupted ? RUN_INTERRUPT : RUN_OK;
}

ActionStatus stage_start(BuildTree *tree, ActionJob *job, unsigned slot,
                         const BuildRule *r, const ActionRecord *row)
{
    return stage_launch(tree, job, slot, r, row, NULL);
}

typedef struct {
    ActionJob *job;
    ActionRecord *row;
    char cwd[FS_PATH], manifest[FS_PATH];
    unsigned left, reads, writes, members;
} Inspection;

static int prefix(const char *path, const char *file, int directory)
{
    size_t n = strlen(path);
    return directory ? !strncmp(path, file, n) && file[n] == '/' : !strcmp(path, file);
}

static ActionStatus inspect_file(Inspection *scan, const char *path, const struct stat *st)
{
    ActionRecord *row = scan->row;
    int dir = S_ISDIR(st->st_mode);
    unsigned i, input = 0;
    char expected[FS_PATH];
    if (dir && (!strcmp(path, "in") || !strcmp(path, "out") ||
                !strcmp(scan->cwd, path) || prefix(path, scan->cwd, 1)))
        return RUN_OK;
    if (!dir && (!S_ISREG(st->st_mode) || st->st_nlink != 1))
        return RUN_UNDECLARED;
    if (!dir && row->candidates && !strcmp(path, scan->manifest))
        return RUN_OK;
    if (scan->job->pack.count && prefix(scan->cwd, path, 1)) {
        const char *name = path + strlen(scan->cwd) + 1;
        const SourcePack *pack = &scan->job->pack;
        const Digest *expected_hash;
        Digest actual;
        if (dir)
            return !strcmp(name, "src") ? RUN_OK : RUN_UNDECLARED;
        if (!strcmp(name, "kiln.rsp")) {
            expected_hash = &pack->response;
        } else {
            if (strncmp(name, "src/", 4))
                return RUN_UNDECLARED;
            for (i = 0; i < pack->count && strcmp(name + 4, pack->name[i]); ++i)
                ;
            if (i == pack->count)
                return RUN_UNDECLARED;
            expected_hash = &pack->file[i];
        }
        if ((st->st_mode & 0777) != 0400 ||
            fs_digest(scan->job->fd, path, &actual) != FS_OK ||
            strcmp(actual.hex, expected_hash->hex))
            return RUN_CHANGED;
        ++scan->members;
        return RUN_OK;
    }
    for (i = 0; i < row->inputs; ++i) {
        Digest hash;
        if (!(row->available & BIT(i)))
            continue;
        if (staged_path(&row->reads[i].loc, 0, expected) != FS_OK)
            return RUN_FILE;
        if (!prefix(path, expected, dir))
            continue;
        if (dir)
            return RUN_OK;
        if ((st->st_mode & 0222) || fs_digest(scan->job->fd, path, &hash) != FS_OK ||
            strcmp(hash.hex, row->reads[i].digest.hex))
            return RUN_CHANGED;
        scan->reads |= BIT(i);
        input = 1;
    }
    if (input)
        return RUN_OK;
    for (i = 0; i < row->count; ++i) {
        Artifact *a = &row->outputs[i];
        if (staged_path(&a->loc, 1, expected) != FS_OK)
            return RUN_FILE;
        if (!prefix(path, expected, dir))
            continue;
        if (dir)
            return RUN_OK;
        scan->job->error = fs_digest(scan->job->fd, path, &a->digest);
        if (scan->job->error != FS_OK)
            return RUN_FILE;
        scan->writes |= BIT(i);
        return RUN_OK;
    }
    return RUN_UNDECLARED;
}

static ActionStatus inspect_tree(Inspection *scan, int fd, const char *at, unsigned depth)
{
    DIR *dir = fdopendir(fd);
    ActionStatus status = RUN_OK;
    if (!dir) {
        close(fd);
        return RUN_FILE;
    }
    while (status == RUN_OK) {
        struct dirent *p;
        struct stat st;
        char path[FS_PATH];
        int n;
        errno = 0;
        p = readdir(dir);
        if (!p) {
            if (errno)
                status = RUN_FILE;
            break;
        }
        if (dot(p->d_name))
            continue;
        n = snprintf(path, sizeof(path), "%s%s%s", at, *at ? "/" : "", p->d_name);
        if (n < 0 || (size_t)n >= sizeof(path) || !depth || !scan->left) {
            status = RUN_UNDECLARED;
            break;
        }
        --scan->left;
        fs_progress();
        if (fstatat(fd, p->d_name, &st, AT_SYMLINK_NOFOLLOW)) {
            status = RUN_FILE;
            break;
        }
        status = inspect_file(scan, path, &st);
        if (status == RUN_OK && S_ISDIR(st.st_mode)) {
            int child = openat(fd, p->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            status = child < 0 ? RUN_FILE : inspect_tree(scan, child, path, depth - 1);
        }
    }
    if (closedir(dir) && status == RUN_OK)
        status = RUN_FILE;
    return status;
}

static ActionStatus discovery(Inspection *scan)
{
    ActionRecord *row = scan->row;
    char data[MANIFEST_BYTES];
    unsigned n, pos = 0, count = 0;
    row->found = 0;
    if (!row->candidates)
        return RUN_OK;
    if (fs_read(scan->job->fd, scan->manifest, data, sizeof(data), &n) != FS_OK)
        return RUN_DISCOVERY;
    while (pos < n) {
        char *end = memchr(data + pos, '\n', n - pos);
        size_t size;
        unsigned i;
        if (!end || ++count > BUILD_ARGS)
            return RUN_DISCOVERY;
        size = (size_t)(end - data - pos);
        for (i = 0; i < row->inputs; ++i) {
            const char *name = row->reads[i].loc.path;
            if ((row->candidates & row->available & BIT(i)) && strlen(name) == size &&
                !memcmp(name, data + pos, size))
                break;
        }
        if (i == row->inputs || (row->found & BIT(i)))
            return RUN_DISCOVERY;
        row->found |= BIT(i);
        pos += size + 1;
    }
    return RUN_OK;
}

ActionStatus stage_validate(ActionJob *job, const BuildRule *rule, ActionRecord *row,
                            const RunOptions *options, unsigned key)
{
    Inspection scan = {0};
    ActionStatus status;
    int fd;
    if (job->proc.interrupted)
        return RUN_INTERRUPT;
    switch (job->proc.result.tag) {
    case PROC_EXIT:
        if (job->proc.result.detail)
            return RUN_EXIT;
        break;
    case PROC_SIGNAL: return RUN_SIGNAL;
    case PROC_FAULT: return RUN_SPAWN;
    case PROC_TIMEOUT: return RUN_TIMEOUT;
    case PROC_OVER: return RUN_OVER;
    }
    scan.job = job;
    scan.row = row;
    scan.left = STAGE_ENTRIES;
    if (work_path(rule, scan.cwd) != FS_OK)
        return RUN_FILE;
    snprintf(scan.manifest, sizeof(scan.manifest), "%s/kiln.deps", scan.cwd);
    fd = openat(job->fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return RUN_FILE;
    if (options && options->phase)
        options->phase(PH_VALIDATE, key);
    if (options && *options->stop) {
        close(fd);
        return RUN_INTERRUPT;
    }
    status = inspect_tree(&scan, fd, "", FS_DEPTH);
    if (status != RUN_OK)
        return status;
    if (scan.reads != row->available ||
        (job->pack.count && scan.members != job->pack.count + 1))
        return RUN_CHANGED;
    if (scan.writes != BIT(row->count) - 1)
        return RUN_MISSING;
    return discovery(&scan);
}

ActionStatus stage_result(ActionJob *job, const BuildRule *rule, ActionRecord *row)
{
    return stage_validate(job, rule, row, NULL, 0);
}
