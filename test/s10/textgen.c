/* Write the core text of the native runner (docs/NATIVE.md, section 5).
 *
 *   textgen SRC_DIR OUT UNIT.c ...      a C header that holds the text
 *   textgen --c SRC_DIR OUT UNIT.c ...  the text itself
 *
 * The text is a fixed prelude, then each unit in operand order. Units are
 * copied byte for byte, with one rule for a line that starts with
 * #include "NAME". The first such line is replaced by the text of
 * SRC_DIR/NAME, with the same rule applied inside. Each later one is dropped.
 *
 * A usage fault exits 2 and each other fault exits 1, with one line on
 * stderr. OUT is written as OUT.new and then renamed, so a fault never makes
 * or changes OUT. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  TEXT_CAP = 1048576, /* bytes in one input file, and in the whole text */
  PART_CAP = 65535,   /* bytes in one array of the header */
  HEADER_CAP = 64,    /* different project headers */
  NAME_CAP = 64,      /* bytes in one file name, with its NUL */
  PATH_CAP = 4096,    /* bytes in one path, with its NUL */
  ROW = 12            /* bytes on one line of an array */
};

typedef enum { FORM_HEADER, FORM_TEXT } Form;

typedef struct {
  unsigned char *bytes;
  size_t size;
} Text;

/* The files that are open now, from the innermost to the unit. */
typedef struct Open {
  const char *name;
  const struct Open *up;
} Open;

typedef struct {
  const char *dir;
  Text text;
  char seen[HEADER_CAP][NAME_CAP];
  size_t seen_count;
} Gen;

static const char prelude[] = "/* Kiln native runner. Generated C99. */\n"
                              "#define KILN_NATIVE 1\n"
                              "#define _GNU_SOURCE\n"
                              "#define _DARWIN_C_SOURCE\n"
                              "#define _POSIX_C_SOURCE 200809L\n"
                              "#define _XOPEN_SOURCE 700\n";

static const char include_start[] = "#include \"";

static int fault(const char *name, const char *reason) {
  fprintf(stderr, "textgen: %s: %s\n", name, reason);
  return 1;
}

static int append(Gen *gen, const char *name, const void *bytes, size_t size) {
  if (size > TEXT_CAP - gen->text.size)
    return fault(name, "the text is over the size cap");
  memcpy(gen->text.bytes + gen->text.size, bytes, size);
  gen->text.size += size;
  return 0;
}

/* Read SRC_DIR/NAME. The caller frees file->bytes, also after a fault. */
static int load(const char *dir, const char *name, Text *file) {
  char path[PATH_CAP];
  int length = snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *in;
  int failed;
  if (length < 0 || length >= PATH_CAP)
    return fault(name, "the path is over the length cap");
  file->bytes = malloc(TEXT_CAP + 1);
  if (!file->bytes) return fault(name, "out of memory");
  in = fopen(path, "rb");
  if (!in) return fault(name, "cannot open the file");
  file->size = fread(file->bytes, 1, TEXT_CAP + 1, in);
  failed = ferror(in) != 0;
  failed = fclose(in) != 0 || failed;
  if (failed) return fault(name, "cannot read the file");
  if (file->size > TEXT_CAP) return fault(name, "the file is over the size cap");
  if (memchr(file->bytes, 0, file->size)) return fault(name, "a NUL byte");
  if (!file->size || file->bytes[file->size - 1] != '\n')
    return fault(name, "no final LF");
  return 0;
}

static int check_name(const char *name) {
  if (!*name) return fault("(empty)", "a file name is empty");
  if (strchr(name, '/')) return fault(name, "a file name has a slash");
  if (strlen(name) >= NAME_CAP)
    return fault(name, "the file name is over the length cap");
  return 0;
}

static int is_open(const Open *open, const char *name) {
  while (open && strcmp(open->name, name) != 0) open = open->up;
  return open != NULL;
}

static int is_seen(const Gen *gen, const char *name) {
  size_t i = 0;
  while (i < gen->seen_count && strcmp(gen->seen[i], name) != 0) i++;
  return i < gen->seen_count;
}

static int is_include(const unsigned char *line, size_t size) {
  size_t start = sizeof include_start - 1;
  return size > start && memcmp(line, include_start, start) == 0;
}

static int expand(Gen *gen, const char *name, const Open *up);

/* Apply the include rule to one line of open->name. */
static int include(Gen *gen, const unsigned char *line, size_t size,
                   const Open *open) {
  const unsigned char *start = line + sizeof include_start - 1;
  size_t room = size - (sizeof include_start - 1);
  const unsigned char *quote = memchr(start, '"', room);
  size_t length = quote ? (size_t)(quote - start) : 0;
  char name[NAME_CAP];
  if (!quote) return fault(open->name, "an include line has no closing quote");
  if (length >= NAME_CAP)
    return fault(open->name, "an included name is over the length cap");
  memcpy(name, start, length);
  name[length] = 0;
  if (check_name(name)) return 1;
  if (is_open(open, name)) return fault(name, "a recursive include");
  if (is_seen(gen, name)) return 0;
  if (gen->seen_count == HEADER_CAP)
    return fault(name, "the header count is over the cap");
  memcpy(gen->seen[gen->seen_count++], name, length + 1);
  return expand(gen, name, open);
}

/* Append the expanded text of one unit or header. */
static int expand(Gen *gen, const char *name, const Open *up) {
  Open open = {name, up};
  Text file = {NULL, 0};
  int bad = load(gen->dir, name, &file);
  size_t at = 0;
  while (!bad && at < file.size) {
    /* load() checked the final LF, so each line has one. */
    const unsigned char *line = file.bytes + at;
    const unsigned char *lf = memchr(line, '\n', file.size - at);
    size_t size = (size_t)(lf - line) + 1;
    bad = is_include(line, size) ? include(gen, line, size, &open)
                                 : append(gen, name, line, size);
    at += size;
  }
  free(file.bytes);
  return bad;
}

static size_t part_size(const Text *text, size_t part) {
  size_t rest = text->size - part * PART_CAP;
  return rest < PART_CAP ? rest : PART_CAP;
}

static void write_part(FILE *out, const Text *text, size_t part) {
  const unsigned char *bytes = text->bytes + part * PART_CAP;
  size_t size = part_size(text, part);
  size_t i;
  fprintf(out, "static const unsigned char kiln_text_%lu[%lu] = {\n",
          (unsigned long)part, (unsigned long)size);
  for (i = 0; i < size; i++)
    fprintf(out, "%u,%s", (unsigned)bytes[i],
            i % ROW == ROW - 1 || i + 1 == size ? "\n" : "");
  fputs("};\n", out);
}

static void write_header(FILE *out, const Text *text) {
  size_t parts = (text->size + PART_CAP - 1) / PART_CAP;
  size_t i;
  fprintf(out,
          "/* Generated by test/s10/textgen.c. Do not edit. */\n"
          "#ifndef KILN_NATIVE_TEXT_H\n"
          "#define KILN_NATIVE_TEXT_H\n"
          "#define KILN_TEXT_PARTS %lu\n",
          (unsigned long)parts);
  for (i = 0; i < parts; i++) write_part(out, text, i);
  fputs("static const unsigned kiln_text_size[KILN_TEXT_PARTS] = {", out);
  for (i = 0; i < parts; i++)
    fprintf(out, "%s%lu", i ? "," : "", (unsigned long)part_size(text, i));
  fputs("};\nstatic const unsigned char *const kiln_text[KILN_TEXT_PARTS] = {",
        out);
  for (i = 0; i < parts; i++)
    fprintf(out, "%skiln_text_%lu", i ? "," : "", (unsigned long)i);
  fputs("};\n#endif\n", out);
}

static int save(const char *name, const Text *text, Form form) {
  char temp[PATH_CAP];
  int length = snprintf(temp, sizeof temp, "%s.new", name);
  FILE *out;
  int failed;
  if (length < 0 || length >= PATH_CAP)
    return fault(name, "the path is over the length cap");
  out = fopen(temp, "wb");
  if (!out) return fault(temp, "cannot create the file");
  if (form == FORM_TEXT) fwrite(text->bytes, 1, text->size, out);
  else write_header(out, text);
  failed = ferror(out) != 0;
  failed = fclose(out) != 0 || failed;
  failed = failed || rename(temp, name) != 0;
  if (failed) {
    remove(temp);
    return fault(name, "cannot write the file");
  }
  return 0;
}

int main(int argc, char **argv) {
  static Gen gen;
  Form form = argc > 1 && strcmp(argv[1], "--c") == 0 ? FORM_TEXT : FORM_HEADER;
  int first = form == FORM_TEXT ? 2 : 1;
  int bad;
  int i;
  if (argc < first + 3 || argv[first][0] == '-') {
    fputs("usage: textgen [--c] SRC_DIR OUT UNIT.c ...\n", stderr);
    return 2;
  }
  gen.dir = argv[first];
  gen.text.bytes = malloc(TEXT_CAP);
  if (!gen.text.bytes) return fault(argv[first + 1], "out of memory");
  bad = append(&gen, "prelude", prelude, sizeof prelude - 1);
  for (i = first + 2; !bad && i < argc; i++)
    bad = check_name(argv[i]) || expand(&gen, argv[i], NULL);
  bad = bad || save(argv[first + 1], &gen.text, form);
  free(gen.text.bytes);
  return bad;
}
