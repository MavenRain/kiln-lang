#include "syntax.h"

#include <string.h>

static const struct {
    const char *word;
    Kind kind;
} keywords[] = {
    {"import", IMPORT}, {"as", AS}, {"def", DEF}, {"law", LAW},
    {"test", TEST}, {"contract", CONTRACT}, {"rule", RULE},
    {"target", TARGET}, {"tool", TOOL}, {"prove", PROVE},
    {"fun", FUN}, {"Type", TYPE}, {"Fin", FIN}, {"Path", PATH},
    {"PathP", PATHP}, {"I", INTERVAL}, {"meet", MEET}, {"join", JOIN},
    {"refl", REFL}, {"quot", QUOT}, {"cell", CELL}, {"cocell", COCELL},
    {"by", BY}, {"let", LET}, {"in", IN}, {"line", LINE}, {"at", AT},
    {"transport", TRANSPORT}, {"hcomp", HCOMP}, {"present", PRESENT},
    {"monoid", MONOID}, {"gen", GEN}, {"see", SEE}, {"push", PUSH},
    {"observe", OBSERVE}, {"select", SELECT}
};

static Kind keyword(Text text)
{
    size_t i;
    for (i = 0; i < sizeof(keywords) / sizeof(keywords[0]); ++i) {
        const char *word = keywords[i].word;
        if (text.len == strlen(word) && !memcmp(text.data, word, text.len))
            return keywords[i].kind;
    }
    return NAME;
}

static int byte(const Lexer *l)
{
    Text src = l->file->source;
    return l->offset == src.len ? -1 : (unsigned char)src.data[l->offset];
}

/* Consume one non-line-break byte. The end marker is never consumed. */
static void step(Lexer *l)
{
    ++l->offset;
    ++l->at.col;
}

static int take(Lexer *l, int c)
{
    if (byte(l) != c)
        return 0;
    step(l);
    return 1;
}

static void spaces(Lexer *l)
{
    for (;;) {
        int c = byte(l);
        if (c == ' ' || c == '\t') {
            step(l);
        } else if (c == '\r' || c == '\n') {
            step(l);
            if (c == '\r')
                take(l, '\n');
            ++l->at.line;
            l->at.col = 1;
        } else {
            return;
        }
    }
}

static int digit(int c)
{
    return c >= '0' && c <= '9';
}

static int hex(int c)
{
    return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int initial(int c)
{
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static int part(int c)
{
    return initial(c) || digit(c) || c == '\'';
}

static Kind bad_char(Lexer *l, Position at)
{
    refuse(l->file, at, "LEX_CHAR", "invalid character",
           "use an ASCII token from docs/SYNTAX.md");
    return BAD;
}

static Kind name(Lexer *l, size_t start, Position at)
{
    Kind kind = NAME;
    for (;;) {
        Position dot;
        while (part(byte(l)))
            step(l);
        dot = l->at;
        if (!take(l, '.'))
            break;
        if (!initial(byte(l)))
            return bad_char(l, dot);
        kind = QUALIFIED;
    }
    if (l->offset - start > MAX_NAME) {
        refuse(l->file, at, "LIMIT_SIZE", "name exceeds 255 bytes",
               "use a shorter name");
        return BAD;
    }
    return kind;
}

static Kind hash(Lexer *l, Position at)
{
    unsigned i;
    for (i = 0; i < 64 && hex(byte(l)); ++i)
        step(l);
    if (i != 64 || part(byte(l))) {
        refuse(l->file, at, "LEX_HASH", "invalid hash literal",
               "write # followed by exactly 64 hex digits");
        return BAD;
    }
    return HASH;
}

static Kind string_literal(Lexer *l, Position at)
{
    for (;;) {
        int c = byte(l);
        if (c < ' ' || c > '~')
            break;
        step(l);
        if (c == '"')
            return STRING;
        if (c == '\\') {
            c = byte(l);
            if (c != '"' && c != '\\' && c != 'n' && c != 'r' && c != 't')
                break;
            step(l);
        }
    }
    refuse(l->file, at, "LEX_STRING", "invalid string literal",
           "use double quotes and valid escapes on one line");
    return BAD;
}

static Kind comment(Lexer *l)
{
    int c;
    while ((c = byte(l)) != -1 && c != '\n' && c != '\r') {
        if (c != '\t' && (c < ' ' || c > '~'))
            return bad_char(l, l->at);
        step(l);
    }
    return COMMENT;
}

static Kind scan(Lexer *l, size_t start, Position at)
{
    int c = byte(l);
    if (c == -1)
        return END;
    step(l);
    if (initial(c))
        return name(l, start, at);
    if (digit(c)) {
        while (digit(byte(l)))
            step(l);
        if (part(byte(l)))
            return bad_char(l, l->at);
        return NUMBER;
    }
    switch (c) {
    case '(': return LPAREN;
    case ')': return RPAREN;
    case '{': return LBRACE;
    case '}': return RBRACE;
    case ',': return COMMA;
    case ':': return take(l, '=') ? ASSIGN : COLON;
    case '"': return string_literal(l, at);
    case '#': return hash(l, at);
    case '=': return take(l, '>') ? FAT_ARROW : EQUAL;
    case '-':
        if (take(l, '>'))
            return ARROW;
        if (take(l, '-'))
            return comment(l);
        break;
    }
    return bad_char(l, at);
}

Token lex(Lexer *l)
{
    Token t = {0};
    size_t start;
    spaces(l);
    t.at = l->at;
    start = l->offset;
    t.kind = scan(l, start, t.at);
    t.text.data = l->file->source.data + start;
    t.text.len = l->offset - start;
    if (t.kind == NAME)
        t.kind = keyword(t.text);
    if (t.kind == IMPORT || t.kind == HASH || t.kind == QUALIFIED)
        l->file->external = 1;
    return t;
}
