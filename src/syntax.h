#ifndef KILN_SYNTAX_H
#define KILN_SYNTAX_H

#include <stddef.h>

enum {
    MAX_BYTES = 1048576,
    MAX_NAME = 255,
    MAX_SLOTS = 65536,
    MAX_DEPTH = 128
};

typedef struct {
    unsigned line, col;
} Position;

/* Text points into the source and lives as long as the file. */
typedef struct {
    const char *data;
    size_t len;
} Text;

typedef enum {
    BAD, END, COMMENT, NAME, QUALIFIED, NUMBER, STRING, HASH,
    LPAREN, RPAREN, LBRACE, RBRACE, COMMA, COLON, ASSIGN, ARROW, FAT_ARROW,
    IMPORT, AS, DEF, LAW, TEST, CONTRACT, RULE, TARGET, TOOL, PROVE,
    FUN, TYPE, FIN, PATH, PATHP, INTERVAL, MEET, JOIN, REFL, QUOT, CELL,
    COCELL, BY, LET, IN, LINE, AT, TRANSPORT, HCOMP, EQUAL,
    PRESENT, MONOID, GEN, SEE, PUSH, OBSERVE, SELECT
} Kind;

typedef struct {
    Kind kind;
    Position at;
    Text text;
    unsigned link;
} Token;

typedef struct Term Term;
typedef struct Arg Arg;
typedef struct Field Field;
typedef struct TableEntry TableEntry;
typedef struct Face Face;
typedef struct Selection Selection;
typedef struct Item Item;
typedef struct Comment Comment;

struct Arg {
    Term *term;
    Arg *next;
};

/* One table index, answer and successor, query step or choice. */
struct TableEntry {
    Token first, second;
    Term *arg;
    TableEntry *next;
};

struct Field {
    Token name;
    Term *type;
    int mapped;
    TableEntry *rows;
    Field *next;
};

struct Face {
    Token dimension, end;
    Term *tube;
    Face *next;
};

typedef enum {
    ATOM, UNIVERSE, FINITE, APPLY, LAMBDA, PI, FUNCTION,
    SIMPLE_PATH, DEPENDENT_PATH, MEET_TERM, JOIN_TERM, QUOTIENT,
    LET_TERM, LINE_TERM, AT_TERM, TRANSPORT_TERM, HCOMP_TERM,
    MONOID_TERM, PRESENT_TERM, PUSH_TERM, OBSERVE_TERM, SELECT_TERM
} Form;

struct Term {
    Form form;
    Position at;
    /* Original spelling for diagnostics after name resolution. */
    Text spelling;
    union {
        Token atom;
        Text number;
        struct { Term *head; Arg *first, *last; } app;
        struct { Text name; Term *domain, *body; } binder;
        struct { Text name; Term *type, *value, *body; } local;
        struct { Term *family, *left, *right; } path;
        struct { Term *path, *index; } use;
        struct { Term *family, *from, *to, *value; } move;
        struct { Term *type, *base; Face *faces; } box;
        struct { Term *left, *right; } interval;
        struct { Kind kind; Field *fields; Term *monoid; } quotient;
        struct { Token size, identity, depth; TableEntry *rows; } table;
        struct { Token name; Term *arg, *target; TableEntry *entries; } operation;
    } as;
};

struct Selection {
    Token name;
    Selection *next;
};

struct Item {
    Token start;
    Text name;
    union {
        struct { Token source; Selection *names; } import;
        struct { Term *type, *body; } decl;
    } as;
    Item *next;
};

struct Comment {
    Token token;
    Comment *next;
};

/* The union gives each arena slot the right size and alignment in C99. */
typedef union {
    Term term;
    Arg arg;
    Field field;
    TableEntry entry;
    Face face;
    Selection selection;
    Item item;
    Comment comment;
} Slot;

typedef struct {
    const char *code, *message, *hint;
    Text name;
    Position at;
} Diagnostic;

typedef struct {
    Text source;
    Slot *arena;
    size_t used, capacity;
    Item *items;
    Comment *comments;
    unsigned parsed, typed, laws, tests, circuit_rows;
    Text current;
    Diagnostic error;
    int external;
    char error_name[MAX_NAME + 1];
    char detail[1024], advice[4096];
    struct PlanRequest *plan;
} File;

typedef struct {
    File *file;
    size_t offset;
    Position at;
} Lexer;

int refuse(File *file, Position at, const char *code,
           const char *message, const char *hint);
Token lex(Lexer *lexer);
int parse(File *file);
int print_file(File *file, char *buffer, size_t *length);
int print_resolved(File *file, const Item *item, char *out, size_t *len, Text *type);
void check_file(File *file);
void keep_diagnostic(File *file);

#endif
