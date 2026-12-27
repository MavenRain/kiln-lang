/* The refusal cases R1 to R5. The names and the values are those of the
   hand-written case files. No value comes from the program. A case with
   more than one row has parts, and it passes only if each part passes. */
#ifndef KILN_S12_CASES_H
#define KILN_S12_CASES_H

#include <stddef.h>

typedef enum { OBJ_A, OBJ_B, OBJ_C, OBJ_D, OBJ_RECORD_A, OBJ_RECORD_B, OBJ_COUNT } Object;

/* How a file is in the case directory, or a record in DIR. AS_LINK_ABSENT is a
   symbolic link with an absent target. */
typedef enum {
    AS_FILE, AS_ABSENT, AS_DIR, AS_FIFO, AS_CLOSED, AS_LINK, AS_LINK_DIR, AS_LINK_ABSENT
} FileKind;

/* PLAN_ACCEPTED: the case is correct only if the S9 check accepts the
   edited S9 statement. */
typedef enum { PLAN_ANY, PLAN_ACCEPTED } PlanNeed;

/* The proof file is W(X) for the edited statement, or W(A). */
typedef enum { OF_X, OF_A } ProofOf;

typedef enum { RECORDED, PLAIN, EXCHANGED } Form;

typedef enum {
    ST_ABSENT, ST_D0, ST_DA, ST_DAB, ST_ONLY_B, ST_A_DAMAGED, ST_A_RENAMED, ST_A_MAGIC, ST_A_CLOSED,
    ST_A_SHORT, ST_A_LONG, ST_A_DECISION, ST_A_REPEAT, ST_A_CAPITALS, ST_BY_SLOT, ST_OTHER_TAG,
    ST_DIR_CLOSED, ST_DIR_FILE, ST_A_LINKED, ST_DA_BY_LINK, ST_A_NO_TARGET, ST_A_AS_DIR, ST_A_AS_FIFO
} DirState;

/* The form of a DIR that exists. DIR_LINKED: its one record is a symbolic link
   to a file beside DIR. DIR_BY_LINK: DIR is a symbolic link to a directory. */
typedef enum { DIR_OPEN, DIR_CLOSED, DIR_AS_FILE, DIR_LINKED, DIR_BY_LINK } DirForm;

typedef struct {
    unsigned id; /* the file name is this byte 32 times, in hex */
    Object bytes;
    const char *edit;
    unsigned mode;
    int capitals; /* the hex digits of the name are upper case */
    FileKind kind; /* if it is not AS_FILE, this is the only name in DIR */
} StateFile;

typedef struct {
    int exists;
    unsigned count;
    StateFile file[2];
    DirForm form;
} StateDef;

#define NO_FILE {0, OBJ_RECORD_A, "", 0}
/* The last field of this record is wrong. A link to it in a later slot gives
   SESSION_RECORD only if step 5 accepts each link before it. */
#define DAMAGED_44 {0x44, OBJ_RECORD_A, "SET 8 32 11*32 -> 44*32", 0600}

static const StateDef *state_of(DirState s)
{
    static const StateDef absent = {0, 0, {NO_FILE, NO_FILE}};
    static const StateDef d0 = {1, 0, {NO_FILE, NO_FILE}};
    static const StateDef da = {1, 1, {{0x11, OBJ_RECORD_A, "", 0600}, NO_FILE}};
    static const StateDef dab = {1, 2, {{0x11, OBJ_RECORD_A, "", 0600}, {0x22, OBJ_RECORD_B, "", 0600}}};
    static const StateDef only_b = {1, 1, {{0x22, OBJ_RECORD_B, "", 0600}, NO_FILE}};
    static const StateDef damaged = {1, 1, {{0x11, OBJ_RECORD_A, "XOR 104 01", 0600}, NO_FILE}};
    static const StateDef renamed = {1, 1, {{0x66, OBJ_RECORD_A, "", 0600}, NO_FILE}};
    static const StateDef magic = {1, 1, {{0x11, OBJ_RECORD_A, "SET 7 1 31 -> 32 ; SEAL", 0600}, NO_FILE}};
    static const StateDef closed = {1, 1, {{0x11, OBJ_RECORD_A, "", 0}, NO_FILE}};
    static const StateDef cut = {1, 1, {{0x11, OBJ_RECORD_A, "CUT 359 1 ; SEAL", 0600}, NO_FILE}};
    static const StateDef extended = {1, 1, {{0x11, OBJ_RECORD_A, "ADD 00", 0600}, NO_FILE}};
    static const StateDef decision = {1, 1, {
        {0x11, OBJ_RECORD_A, "SET 72 4 02000000 -> 04000000 ; SEAL", 0600}, NO_FILE}};
    static const StateDef repeat = {1, 2, {
        {0x11, OBJ_RECORD_A, "SET 72 4 02000000 -> 03000000 ; SEAL", 0600}, DAMAGED_44}};
    /* A good record, but its name is not one of a record. */
    static const StateDef capitals = {1, 1, {
        {0xab, OBJ_RECORD_A, "SET 8 32 11*32 -> ab*32 ; SEAL", 0600, 1}, NO_FILE}};
    /* The maker has the action of slot 0 again in slot 1, as statement D. */
    static const StateDef by_slot = {1, 2, {
        {0x11, OBJ_RECORD_A,
         "SET 76 4 02000000 -> 00000000 ; SET 80 4 00000000 -> 02000000 ; SWAP 136 168 32 ; SEAL", 0600},
        DAMAGED_44}};
    /* The maker has three actions. The tag that D wants is in slot 1. */
    static const StateDef other_tag = {1, 2, {
        {0x11, OBJ_RECORD_A, "SET 80 4 00000000 -> 02000000 ; SET 168 32 00*32 -> 77*32 ; SEAL", 0600},
        DAMAGED_44}};
    static const StateDef dir_closed = {1, 0, {NO_FILE, NO_FILE}, DIR_CLOSED};
    static const StateDef dir_file = {1, 0, {NO_FILE, NO_FILE}, DIR_AS_FILE};
    static const StateDef linked = {1, 1, {{0x11, OBJ_RECORD_A, "", 0600}, NO_FILE}, DIR_LINKED};
    static const StateDef da_by_link = {1, 1, {{0x11, OBJ_RECORD_A, "", 0600}, NO_FILE}, DIR_BY_LINK};
    /* The name of the record is not a file. The bytes are not used, and a link has no mode here. */
    static const StateDef no_target = {1, 1, {{0x11, OBJ_RECORD_A, "", 0, 0, AS_LINK_ABSENT}, NO_FILE}};
    static const StateDef as_dir = {1, 1, {{0x11, OBJ_RECORD_A, "", 0700, 0, AS_DIR}, NO_FILE}};
    static const StateDef as_fifo = {1, 1, {{0x11, OBJ_RECORD_A, "", 0600, 0, AS_FIFO}, NO_FILE}};
    switch (s) {
    case ST_ABSENT: return &absent;
    case ST_D0: return &d0;
    case ST_DA: return &da;
    case ST_DAB: return &dab;
    case ST_ONLY_B: return &only_b;
    case ST_A_DAMAGED: return &damaged;
    case ST_A_RENAMED: return &renamed;
    case ST_A_MAGIC: return &magic;
    case ST_A_CLOSED: return &closed;
    case ST_A_SHORT: return &cut;
    case ST_A_LONG: return &extended;
    case ST_A_DECISION: return &decision;
    case ST_A_REPEAT: return &repeat;
    case ST_A_CAPITALS: return &capitals;
    case ST_BY_SLOT: return &by_slot;
    case ST_OTHER_TAG: return &other_tag;
    case ST_DIR_CLOSED: return &dir_closed;
    case ST_DIR_FILE: return &dir_file;
    case ST_A_LINKED: return &linked;
    case ST_DA_BY_LINK: return &da_by_link;
    case ST_A_NO_TARGET: return &no_target;
    case ST_A_AS_DIR: return &as_dir;
    case ST_A_AS_FIFO: return &as_fifo;
    }
    return NULL;
}

typedef struct {
    const char *name;
    const char *part;
    Object base;
    const char *edit;
    size_t length; /* of the edited statement */
    FileKind statement;
    PlanNeed plan;
    ProofOf proof_of;
    const char *proof_edit;
    size_t proof_length;
    FileKind proof;
    DirState state;
    Form form;
    const char *code; /* the detail is always null here */
} Case;

/* A case with only an edited statement, and one with only an edited proof. */
#define ROW_X(name, part, base, edit, length, state, code) \
    {name, part, base, edit, length, AS_FILE, PLAN_ANY, OF_X, "", 49, AS_FILE, state, RECORDED, code}
#define ROW_P(name, part, edit, length, code) \
    {name, part, OBJ_A, "", 662, AS_FILE, PLAN_ANY, OF_X, edit, length, AS_FILE, ST_D0, RECORDED, code}
/* A case with A and W(A), and a special form of the two files. */
#define ROW_F(name, part, statement, proof, state, form, code) \
    {name, part, OBJ_A, "", 662, statement, PLAN_ANY, OF_X, "", 49, proof, state, form, code}

static const Case case_table[] = {
    /* R1, statement file */
    ROW_F("F01", "", AS_ABSENT, AS_FILE, ST_D0, RECORDED, "SESSION_FILE"),
    ROW_F("F02", "", AS_DIR, AS_FILE, ST_D0, RECORDED, "SESSION_FILE"),
    ROW_F("F03", "", AS_FILE, AS_ABSENT, ST_D0, RECORDED, "SESSION_FILE"),
    ROW_F("F04", "", AS_FIFO, AS_FILE, ST_D0, RECORDED, "SESSION_FILE"),
    ROW_F("F05", "", AS_FILE, AS_FILE, ST_D0, EXCHANGED, "SESSION_FORMAT"),
    ROW_F("F06", "", AS_CLOSED, AS_FILE, ST_D0, RECORDED, "SESSION_FILE"),
    ROW_F("F07", "a", AS_LINK, AS_FILE, ST_DA, RECORDED, "SESSION_REPLAY"),
    ROW_F("F07", "b", AS_FILE, AS_LINK, ST_DA, RECORDED, "SESSION_REPLAY"),
    ROW_F("F08", "", AS_LINK_DIR, AS_FILE, ST_D0, RECORDED, "SESSION_FILE"),
    ROW_X("S01", "", OBJ_A, "SET 7 1 31 -> 32", 662, ST_D0, "SESSION_FORMAT"),
    ROW_X("S02", "", OBJ_A, "SET 8 4 01000000 -> 00000000", 662, ST_D0, "SESSION_FORMAT"),
    ROW_X("S03", "", OBJ_A, "SET 8 4 01000000 -> 02000000", 662, ST_D0, "SESSION_FORMAT"),
    ROW_X("S04", "a", OBJ_A, "SET 44 4 fe010000 -> 01800000", 662, ST_D0, "SESSION_LENGTH"),
    ROW_X("S04", "b", OBJ_A, "SET 44 4 fe010000 -> ffffffff", 662, ST_D0, "SESSION_LENGTH"),
    ROW_X("S05", "", OBJ_A, "SET 44 4 fe010000 -> 00800000", 662, ST_D0, "SESSION_LENGTH"),
    ROW_X("S10", "", OBJ_A, "SET 558 4 02000000 -> 00000000", 662, ST_D0, "SESSION_FORMAT"),
    ROW_X("S11", "", OBJ_A, "SET 558 4 02000000 -> 09000000", 662, ST_D0, "SESSION_FORMAT"),
    ROW_X("S12", "", OBJ_A, "SET 558 4 02000000 -> 01000000 ; CUT 594 32", 630, ST_D0, "SESSION_FORMAT"),
    ROW_X("S13", "", OBJ_A, "SET 558 4 02000000 -> 03000000 ; INS 626 99*32", 694, ST_D0, "SESSION_FORMAT"),
    ROW_X("S14", "", OBJ_A, "SET 626 4 00000000 -> 09000000", 662, ST_D0, "SESSION_LENGTH"),
    ROW_X("S15", "", OBJ_B, "SWAP 630 702 72", 806, ST_DA, "SESSION_FORMAT"),
    ROW_X("S16", "", OBJ_B, "SET 702 4 01000000 -> 00000000", 806, ST_DA, "SESSION_FORMAT"),
    ROW_X("S17", "", OBJ_B, "SET 702 4 01000000 -> 08000000", 806, ST_DA, "SESSION_FORMAT"),
    ROW_X("S18", "", OBJ_B, "SET 770 4 01000000 -> 08000000", 806, ST_DA, "SESSION_FORMAT"),
    ROW_X("S19", "a", OBJ_A, "END 0", 0, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "b", OBJ_A, "END 7", 7, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "c", OBJ_A, "END 11", 11, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "d", OBJ_A, "END 43", 43, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "e", OBJ_A, "END 47", 47, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "f", OBJ_A, "END 557", 557, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "g", OBJ_A, "END 561", 561, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "h", OBJ_A, "END 625", 625, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "i", OBJ_A, "END 629", 629, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "j", OBJ_A, "END 661", 661, ST_D0, "SESSION_LENGTH"),
    ROW_X("S19", "k", OBJ_B, "END 773", 773, ST_DA, "SESSION_LENGTH"),
    ROW_X("S19", "l", OBJ_B, "END 805", 805, ST_DA, "SESSION_LENGTH"),
    ROW_X("S20", "", OBJ_A, "ADD 00", 663, ST_D0, "SESSION_LENGTH"),
    ROW_X("S21", "", OBJ_A, "ADD 00*33027", 33689, ST_D0, "SESSION_LENGTH"),
    {"S22", "", OBJ_A, "SET 354 4 00000000 -> 01000000", 662, AS_FILE, PLAN_ACCEPTED,
     OF_X, "", 49, AS_FILE, ST_D0, RECORDED, "SESSION_FORMAT"},

    /* R2, proof file */
    ROW_P("P01", "", "SET 7 1 31 -> 32", 49, "SESSION_FORMAT"),
    ROW_P("P02", "", "SET 8 4 01000000 -> 00000000", 49, "SESSION_FORMAT"),
    ROW_P("P03", "", "SET 8 4 01000000 -> 02000000", 49, "SESSION_FORMAT"),
    ROW_P("P04", "", "SET 44 4 01000000 -> d1496e00", 49, "SESSION_LENGTH"),
    ROW_P("P05", "", "SET 44 4 01000000 -> 02000000", 49, "SESSION_LENGTH"),
    ROW_P("P06", "a", "END 0", 0, "SESSION_LENGTH"),
    ROW_P("P06", "b", "END 7", 7, "SESSION_LENGTH"),
    ROW_P("P06", "c", "END 11", 11, "SESSION_LENGTH"),
    ROW_P("P06", "d", "END 43", 43, "SESSION_LENGTH"),
    ROW_P("P06", "e", "END 47", 47, "SESSION_LENGTH"),
    ROW_P("P06", "f", "END 48", 48, "SESSION_LENGTH"),
    ROW_P("P07", "", "ADD 00", 50, "SESSION_LENGTH"),
    ROW_P("P08", "", "ADD 00*7227856", 7227905, "SESSION_LENGTH"),
    ROW_P("P09", "a", "SET 12 32 @H(A) -> @H(B)", 49, "SESSION_STATEMENT"),
    ROW_P("P09", "b", "XOR 12 01", 49, "SESSION_STATEMENT"),

    /* R3, two faults */
    {"O01", "", OBJ_A, "SET 7 1 31 -> 32", 662, AS_FILE, PLAN_ANY,
     OF_X, "", 49, AS_ABSENT, ST_D0, RECORDED, "SESSION_FILE"},
    ROW_X("O02", "", OBJ_A, "SET 8 1 01 -> 02 ; END 11", 11, ST_D0, "SESSION_LENGTH"),
    ROW_X("O03", "", OBJ_A, "SET 8 4 01000000 -> 02000000 ; ADD 00", 663, ST_D0, "SESSION_FORMAT"),
    ROW_X("O04", "", OBJ_A, "SET 8 4 01000000 -> 02000000 ; SET 44 4 fe010000 -> 01800000", 662, ST_D0,
          "SESSION_FORMAT"),
    ROW_X("O06", "", OBJ_A, "SET 44 4 fe010000 -> 01800000 ; SET 55 1 31 -> 32", 662, ST_D0,
          "SESSION_LENGTH"),
    ROW_X("O07", "", OBJ_B, "SWAP 630 702 72 ; ADD 00", 807, ST_DA, "SESSION_FORMAT"),
    {"O08", "", OBJ_A, "ADD 00", 663, AS_FILE, PLAN_ANY,
     OF_X, "SET 7 1 31 -> 32", 49, AS_FILE, ST_D0, RECORDED, "SESSION_LENGTH"},
    ROW_P("O09", "", "SET 7 1 31 -> 32 ; SET 12 32 @H(A) -> 99*32", 49, "SESSION_FORMAT"),
    {"O10", "", OBJ_B, "SET 626 4 02000000 -> 01000000 ; CUT 702 72", 734, AS_FILE, PLAN_ANY,
     OF_A, "", 49, AS_FILE, ST_DA, RECORDED, "SESSION_STATEMENT"},
    ROW_X("O11", "", OBJ_B,
          "SET 366 4 01000000 -> 02000000 ; SET 626 4 02000000 -> 01000000 ; CUT 702 72", 734, ST_DA,
          "SESSION_LINK_WRONG"),
    ROW_X("O12", "", OBJ_B,
          "SET 374 4 01000000 -> 02000000 ; SET 626 4 02000000 -> 01000000 ; CUT 630 72", 734, ST_DA,
          "SESSION_LINK_MISSING"),
    ROW_X("O13", "", OBJ_B,
          "SET 634 32 11*32 -> 99*32 ; SET 626 4 02000000 -> 01000000 ; CUT 702 72", 734, ST_DA,
          "SESSION_LINK_MISSING"),
    ROW_X("O14", "", OBJ_B, "SET 562 32 @T(44*32,b0*32) -> 99*32 ; SET 706 32 11*32 -> 98*32", 806, ST_DA,
          "SESSION_LINK_WRONG"),
    ROW_X("O15", "", OBJ_B, "", 806, ST_ONLY_B, "SESSION_LINK_UNKNOWN"),
    ROW_X("O16", "", OBJ_A, "", 662, ST_DA, "SESSION_REPLAY"),
    ROW_X("O17", "", OBJ_B, "", 806, ST_D0, "SESSION_LINK_UNKNOWN"),
    {"O18", "", OBJ_B, "SET 374 4 01000000 -> 02000000", 806, AS_FILE, PLAN_ANY,
     OF_X, "", 49, AS_FILE, ST_ABSENT, PLAIN, "SESSION_LINK_WRONG"},
    ROW_X("O19", "", OBJ_A, "SET 7 1 31 -> 32 ; ADD 00*33027", 33689, ST_D0, "SESSION_LENGTH"),
    ROW_X("O20", "", OBJ_B, "SET 630 4 00000000 -> 08000000 ; END 773", 773, ST_DA, "SESSION_LENGTH"),
    {"O21", "", OBJ_A, "SET 7 1 31 -> 32", 662, AS_FILE, PLAN_ANY,
     OF_X, "ADD 00*7227856", 7227905, AS_FILE, ST_D0, RECORDED, "SESSION_FORMAT"},
    {"O22", "", OBJ_A, "SET 354 4 00000000 -> 01000000 ; END 561", 561, AS_FILE, PLAN_ACCEPTED,
     OF_X, "", 49, AS_FILE, ST_D0, RECORDED, "SESSION_FORMAT"},

    /* R4, links */
    ROW_X("L01", "", OBJ_B, "SET 626 4 02000000 -> 01000000 ; CUT 702 72", 734, ST_DA, "SESSION_LINK_MISSING"),
    ROW_X("L02", "", OBJ_B, "SET 626 4 02000000 -> 00000000 ; CUT 630 144", 662, ST_DA, "SESSION_LINK_MISSING"),
    ROW_X("L03", "", OBJ_B, "SET 374 4 01000000 -> 02000000", 806, ST_DA, "SESSION_LINK_WRONG"),
    ROW_X("L04", "", OBJ_B,
          "SET 626 4 02000000 -> 03000000 ; INS 774 02000000 11*32 @H(A) 00000000", 878, ST_DA,
          "SESSION_LINK_WRONG"),
    ROW_X("L05", "", OBJ_B, "", 806, ST_D0, "SESSION_LINK_UNKNOWN"),
    /* The name in DIR is AB 32 times. Some volumes ignore case, but step 5 does not. */
    ROW_X("L05", "b", OBJ_B, "SET 634 32 11*32 -> ab*32 ; SET 706 32 11*32 -> ab*32", 806, ST_A_CAPITALS,
          "SESSION_LINK_UNKNOWN"),
    ROW_X("L06", "", OBJ_B, "SET 634 32 11*32 -> 99*32", 806, ST_DA, "SESSION_LINK_UNKNOWN"),
    {"L07", "", OBJ_B, "", 806, AS_FILE, PLAN_ANY,
     OF_X, "", 49, AS_FILE, ST_ABSENT, PLAIN, "SESSION_LINK_UNKNOWN"},
    ROW_X("L08", "", OBJ_B, "SET 666 32 @H(A) -> 99*32", 806, ST_DA, "SESSION_LINK_WRONG"),
    ROW_X("L09", "", OBJ_C,
          "SET 634 32 11*32 -> 22*32 ; SET 666 32 @H(A) -> @H(B) ; "
          "SET 706 32 11*32 -> 22*32 ; SET 738 32 @H(A) -> @H(B)", 806, ST_DAB, "SESSION_LINK_WRONG"),
    ROW_X("L10", "", OBJ_B, "SET 770 4 01000000 -> 02000000", 806, ST_DA, "SESSION_LINK_WRONG"),
    ROW_X("L10", "b", OBJ_B, "", 806, ST_A_DECISION, "SESSION_LINK_WRONG"),
    ROW_X("L10", "c", OBJ_B, "SET 706 32 11*32 -> 44*32", 806, ST_A_REPEAT, "SESSION_RECORD"),
    ROW_X("L11", "", OBJ_B, "SET 562 32 @T(44*32,b0*32) -> 99*32", 806, ST_DA, "SESSION_LINK_WRONG"),
    ROW_X("L12", "", OBJ_B, "SET 698 4 00000000 -> 01000000 ; SET 770 4 01000000 -> 00000000", 806, ST_DA,
          "SESSION_LINK_WRONG"),
    ROW_X("L13", "", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_DA, "SESSION_LINK_WRONG"),
    /* Slot 2 of D is representative 1. The tags of a statement are by
       representative and those of a record are by slot. */
    ROW_X("L13", "b", OBJ_D, "", 1184, ST_BY_SLOT, "SESSION_RECORD"),
    ROW_X("L13", "c", OBJ_D, "SWAP 868 900 32", 1184, ST_BY_SLOT, "SESSION_LINK_WRONG"),
    ROW_X("L13", "d", OBJ_D, "", 1184, ST_OTHER_TAG, "SESSION_LINK_WRONG"),
    ROW_X("L14", "", OBJ_B, "", 806, ST_A_DAMAGED, "SESSION_RECORD"),
    /* The link of slot 1 is wrong in b to g. It shows a test that is absent. */
    ROW_X("L14", "b", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_A_MAGIC, "SESSION_RECORD"),
    ROW_X("L14", "c", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_A_CLOSED, "SESSION_RECORD"),
    ROW_X("L14", "d", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_A_SHORT, "SESSION_RECORD"),
    ROW_X("L14", "e", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_A_LONG, "SESSION_RECORD"),
    ROW_X("L14", "f", OBJ_B,
          "SET 634 32 11*32 -> 66*32 ; SET 706 32 11*32 -> 66*32 ; SET 770 4 01000000 -> 00000000", 806,
          ST_A_RENAMED, "SESSION_RECORD"),
    ROW_X("L14", "g", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_A_LINKED, "SESSION_RECORD"),
    ROW_X("L15", "", OBJ_B, "SET 634 32 11*32 -> 22*32 ; SET 706 32 11*32 -> 22*32", 806, ST_DA,
          "SESSION_LINK_UNKNOWN"),
    ROW_X("L16", "", OBJ_B,
          "SET 634 32 11*32 -> 22*32 ; SET 666 32 @H(A) -> @H(B) ; "
          "SET 706 32 11*32 -> 22*32 ; SET 738 32 @H(A) -> @H(B)", 806, ST_DAB, "SESSION_LINK_WRONG"),
    ROW_X("L17", "", OBJ_B, "SET 12 32 22*32 -> 11*32", 806, ST_DA, "SESSION_REPLAY"),

    /* R5, identifier and record */
    ROW_X("U02", "", OBJ_A, "SET 630 32 ee*32 -> ef*32", 662, ST_DA, "SESSION_REPLAY"),
    ROW_X("U07", "", OBJ_A, "SET 12 32 11*32 -> 66*32", 662, ST_A_RENAMED, "SESSION_RECORD"),
    ROW_X("U12", "", OBJ_B, "", 806, ST_ABSENT, "SESSION_RECORD"),
    ROW_X("U12", "b", OBJ_B, "", 806, ST_DIR_CLOSED, "SESSION_RECORD"),
    ROW_X("U12", "c", OBJ_B, "", 806, ST_DIR_FILE, "SESSION_RECORD"),
    /* Step 5 opens DIR for a statement with no link too. If a DIR that does not
       open counts as empty, the false proof gives SESSION_PROOF. */
    ROW_X("U12", "d", OBJ_A, "", 662, ST_ABSENT, "SESSION_RECORD"),
    ROW_X("U12", "e", OBJ_A, "", 662, ST_DIR_CLOSED, "SESSION_RECORD"),
    ROW_X("U12", "f", OBJ_A, "", 662, ST_DIR_FILE, "SESSION_RECORD"),
    ROW_X("U14", "", OBJ_A, "", 662, ST_A_MAGIC, "SESSION_RECORD"),
    ROW_X("U15", "", OBJ_A, "", 662, ST_A_CLOSED, "SESSION_RECORD"),
    /* U16 and U17 are not in the case files. In U16 step 6 reads the record. A name
       that is there does not make a replay, and a link with an absent target is not
       an absent record. */
    ROW_X("U16", "a", OBJ_A, "", 662, ST_A_SHORT, "SESSION_RECORD"),
    ROW_X("U16", "b", OBJ_A, "", 662, ST_A_LONG, "SESSION_RECORD"),
    ROW_X("U16", "c", OBJ_A, "", 662, ST_A_DAMAGED, "SESSION_RECORD"),
    ROW_X("U16", "d", OBJ_A, "", 662, ST_DA_BY_LINK, "SESSION_REPLAY"),
    ROW_X("U16", "e", OBJ_A, "", 662, ST_A_LINKED, "SESSION_RECORD"),
    ROW_X("U16", "f", OBJ_A, "", 662, ST_A_NO_TARGET, "SESSION_RECORD"),
    ROW_X("U16", "g", OBJ_A, "", 662, ST_A_AS_DIR, "SESSION_RECORD"),
    ROW_X("U16", "h", OBJ_A, "", 662, ST_A_AS_FIFO, "SESSION_RECORD"),
    /* Step 5 reads the record of a maker. The link of slot 1 is wrong, as in L14 g. */
    ROW_X("U17", "a", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_A_NO_TARGET, "SESSION_RECORD"),
    ROW_X("U17", "b", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_A_AS_DIR, "SESSION_RECORD"),
    ROW_X("U17", "c", OBJ_B, "SET 770 4 01000000 -> 00000000", 806, ST_A_AS_FIFO, "SESSION_RECORD"),
};

/* State NEEDS-REAL. These cases do not run, and they are never passed. The
   test gives a nonzero exit while this table has a row. */
typedef struct {
    const char *name;
    const char *need;
} OpenCase;

static const OpenCase needs_real[] = {
    {"S06", "@AIR(empty S9 statement)"},
    {"S07", "@AIR(S9 statement of X)"},
    {"S08", "@AIR(S9 statement of X)"},
    {"S09", "@AIR(S9 statement of X)"},
    {"P10", "@AIR(empty proof)"},
    {"P11", "A-R, @PROOF(A-R), @AIR"},
    {"P12", "A-R, the S9 proof for its S9 statement, @AIR"},
    {"P13", "A-R, @PROOF(A-R), @AIR"},
    {"P14", "A-R, @PROOF(A-R), @AIR"},
    {"P15", "A-R, @PROOF(A-R), @AIR"},
    {"O05", "@AIR(S9 statement of X)"},
    {"U01", "A-R, @PROOF(A-R), record of A-R: row C2 of s12-verify-test"},
    {"U03", "A-R, @PROOF(A-R), record of A-R: row C6 of s12-verify-test"},
    {"U04", "A-R, @PROOF(A-R), record of A-R, @AIR"},
    {"U05", "A-R, @PROOF(A-R), a stop between steps 6 and 8: "
            "row C5 of s12-verify-test starts two processes with no such stop"},
    {"U06", "A-R, @PROOF(A-R), record of A-R: row C2 of s12-verify-test"},
    {"U08", "A-R, @PROOF(A-R), an interrupt before item 2: row C8 of s12-verify-test"},
    {"U09", "A-R, @PROOF(A-R), an interrupt after item 2: "
            "rows V7 c and V7 d of s12-session-witness-test, with no real proof"},
    {"U10", "A-R, @PROOF(A-R), @AIR"},
    {"U11", "A-R, @PROOF(A-R): row C1 of s12-verify-test"},
    {"U13", "A-R, @PROOF(A-R): row C4 of s12-verify-test"},
};

enum {
    CASE_ROWS = sizeof(case_table)/sizeof(case_table[0]),
    OPEN_ROWS = sizeof(needs_real)/sizeof(needs_real[0])
};

#endif
