#ifndef KILN_CONFINE_H
#define KILN_CONFINE_H

/* Linux needs a Landlock ABI with truncate control. Treat the dynamic
   loader and its libraries as part of the host tool. No other input
   directory receives read access. See docs/RUN.md for assumptions. */
#ifdef __linux__
#include <linux/landlock.h>
#include <sys/prctl.h>
#include <sys/syscall.h>

#if defined(LANDLOCK_ACCESS_FS_TRUNCATE) && defined(SYS_landlock_create_ruleset)
static int allow_path(int rules, const char *name, uint64_t access, int optional)
{
    struct landlock_path_beneath_attr path = {0};
    int rc, e;
    path.parent_fd = open(name, O_PATH | O_CLOEXEC);
    if (path.parent_fd < 0)
        return optional && errno == ENOENT;
    path.allowed_access = access;
    rc = syscall(SYS_landlock_add_rule, rules, LANDLOCK_RULE_PATH_BENEATH, &path, 0);
    e = errno;
    close(path.parent_fd);
    errno = e;
    return rc == 0;
}

static int confine(const ProcSpec *cmd)
{
    static const char *const lib[] = {"/lib", "/lib64", "/usr/lib", "/usr/lib64"};
    uint64_t read_set = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR;
    uint64_t write_set = read_set | LANDLOCK_ACCESS_FS_WRITE_FILE |
        LANDLOCK_ACCESS_FS_TRUNCATE | LANDLOCK_ACCESS_FS_REMOVE_DIR |
        LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_DIR |
        LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_REFER;
    struct landlock_ruleset_attr attr = {0};
    unsigned i;
    int rules, ok, e;
    attr.handled_access_fs = write_set | LANDLOCK_ACCESS_FS_EXECUTE |
        LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_BLOCK |
        LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO |
        LANDLOCK_ACCESS_FS_MAKE_SYM;
    rules = syscall(SYS_landlock_create_ruleset, &attr, sizeof(attr), 0);
    if (rules < 0)
        return 0;
    ok = allow_path(rules, cmd->path, LANDLOCK_ACCESS_FS_READ_FILE |
                    LANDLOCK_ACCESS_FS_EXECUTE, 0) &&
         allow_path(rules, cmd->inputs, read_set, 0) &&
         allow_path(rules, cmd->outputs, write_set, 0) &&
         allow_path(rules, cmd->cwd, write_set, 0) &&
         allow_path(rules, "/etc/ld.so.cache", LANDLOCK_ACCESS_FS_READ_FILE, 1);
    for (i = 0; ok && i < sizeof(lib) / sizeof(lib[0]); ++i)
        ok = allow_path(rules, lib[i], read_set | LANDLOCK_ACCESS_FS_EXECUTE, 1);
    ok = ok && !prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) &&
         !syscall(SYS_landlock_restrict_self, rules, 0);
    e = errno;
    close(rules);
    errno = e;
    return ok;
}
#else
static int confine(const ProcSpec *cmd)
{
    (void)cmd;
    errno = ENOTSUP;
    return 0;
}
#endif
#else
/* A1 is an explicit assumption on macOS. */
static int confine(const ProcSpec *cmd)
{
    (void)cmd;
    return 1;
}
#endif

#endif
