# Session proofs

CONTRACT for S12, accepted by the owner on 2026-12-24 in three points: the
relation for link tags, the two MCP forms and the need of `--record` for a
statement with a link. Only a part of it has code now: see [the state of the
code](#state-of-the-code). See also [the relation](AIR.md), [the file builds](RUN.md) and [the polynomial component](PROOF.md).
The S9 statement, the S9 proof bytes, `langc prove FILE NAME` and
`langc verify ROOT` stay unchanged.

A session is one run of `build` with the option `--session`. A complete
successful session gives a statement file and a proof file. Each other
session gives a typed result with no proof. A command that stops before
the run, for example at a refused graph, makes no session.

## Sources

| Subject | Pin | State of the check |
| --- | --- | --- |
| MCP | 2026-07-28, older 2025-11-25 and 2025-06-18 | Read 2026-12-27 by a tool (schema: branch main), but not 2025-06-18. |
| HTTP/1.1 | RFC 9112, June 2022 | Read 2026-12-28 as a summary by a tool: sections 2, 3, 5, 6, 7.1, 8 and 9. |
| HTTP fields and status | RFC 9110 and RFC 6585 | Read 2026-12-28 as a summary by a tool. |
| JSON-RPC | 2.0 | Read 2026-12-27 as excerpts of jsonrpc.org/specification. |

## Run identifier

* The host makes 32 bytes from the system random source at the start of
  the session, before the first launch. It never makes one from a
  time, a path or a counter. If the source gives fewer than 32 bytes,
  start nothing, write nothing to standard output, write one error line
  and exit 1.
* The text form is 64 lower case hex digits.
* The identifier is a field of the session statement. The digest of
  that statement goes into the first transcript hash. Thus a proof
  for one identifier must fail for each other identifier.
* A verifier accepts one identifier one time. This needs the record
  below. The proof alone cannot give this property.
* The host selects the identifier. Thus it is unique, but it does not
  show that a run is recent. A host with the witness can prove the same
  traversal again under a new identifier. A verifier that needs a
  recent run must select the identifier. S12 has no option for that.

## Encodings

Use the rules of [AIR.md](AIR.md#encodings): unsigned little-endian
32-bit words, raw 32-byte digests, SHA3-256 as H, and literal ASCII
tags with no terminator. Use exactly the given length. Refuse a suffix.

### Session statement

| Order | Field | Bytes |
| ---: | --- | ---: |
| 1 | Magic KILNSES1 | 8 |
| 2 | Version, 1 | 4 |
| 3 | Run identifier | 32 |
| 4 | Length n of the S9 statement, at most 32768 | 4 |
| 5 | S9 statement (KILNAIR1, see AIR.md) | n |
| 6 | Number c of representatives, 1 to 8 | 4 |
| 7 | Link tag of each representative, in slot order | 32c |
| 8 | Number L of links, 0 to 8 | 4 |
| 9 | Links, in strictly increasing slot order | 72L |
| 10 | Initial main root | 32 |

One link is: slot (word), run identifier of the maker (32), session
digest of the maker (32), slot in the maker (word). The length is
88 + n + 32c + 72L. The cap is 33688 bytes. The session digest is H of
all bytes of the statement. The number c must be the number of
representatives in the S9 statement. The mode of the S9 statement must
be 0.

### Proof file

| Order | Field | Bytes |
| ---: | --- | ---: |
| 1 | Magic KILNPRF1 | 8 |
| 2 | Version, 1 | 4 |
| 3 | Session digest | 32 |
| 4 | Length b of the proof, at most 7227856 | 4 |
| 5 | Proof | b |

The length is 48 + b. The cap is 7227904 bytes. The file has no
checksum, because the proof check covers each byte of field 5.

### Accepted record, at the verifier

The file name is the run identifier in hex. The length is 392 bytes.

| Order | Field | Bytes |
| ---: | --- | ---: |
| 1 | Magic KILNUSE1 | 8 |
| 2 | Run identifier | 32 |
| 3 | Session digest | 32 |
| 4 | Decision of each of the eight slots | 32 |
| 5 | Link tag of each of the eight slots, zero if not a representative | 256 |
| 6 | H of all preceding bytes | 32 |

### Link entry, private to the builder

The file is output/.kiln/links/KEY. KEY is the action key as 64 lower
case hex digits. The length is 204 bytes. The mode is 0600.

| Order | Field | Bytes |
| ---: | --- | ---: |
| 1 | Magic KILNLNK1 | 8 |
| 2 | Action key | 32 |
| 3 | Output binding B | 32 |
| 4 | Run identifier of the maker | 32 |
| 5 | Session digest of the maker | 32 |
| 6 | Slot in the maker | 4 |
| 7 | Link blinder | 32 |
| 8 | H of all preceding bytes | 32 |

## Links

A hit must refer to a session that ran the same action and got the same
outputs. The verifier must see that both sessions have the same key and
the same outputs.

The S9 statement hides B, the cache records and the keys behind
blinded commitments. A verifier cannot compare two of them. There
are two ways:

* Open D of both sessions. This needs no new relation. It discloses the
  blinder of D and each B. B is a hash with no blinder. A reader who
  knows all other inputs can then test guesses of a secret argument.
  This breaks the hidden set of DESIGN section 8. Do not use it.
* Add a blinded tag for each representative. THIS NEEDS A NEW RELATION
  IN THE AIR. This contract uses it.

For each representative i the tag is T_i = H(K12T, l_i, B_i). K12T is
four ASCII bytes. The blinder l_i has 32 bytes.

* On a run (decision 2 or 3) take a fresh l_i. After the proof is
  complete, write the link entry with l_i.
* On a hit (decision 1) read l_i from the link entry of the key. The
  entry must have the B of this hit. The tag is then equal to the tag
  of the maker.
* The circuit shows that T_i holds the B_i that the S9 relation binds to
  the key and the outputs. Equal tags give an equal B if H has no
  collision.
* The use of one l_i in two sessions is intended. It opens the same
  commitment, as AIR.md permits. It is not a mask or a leaf salt.

The verifier refuses a statement unless all of these are true:

1. Each hit has one link, and each link has a slot with a hit.
2. The record has the maker, with the same session digest.
3. The slot of the maker has decision 2 or 3.
4. The two tags are equal.

A link always goes to a session that ran the action, and not to a
later hit. Thus one lookup is sufficient for each link. The maker must
be accepted first. Thus a link to the run identifier of the statement
itself is always refused, in step 5 or 6.

A cache entry can come from a run with no session, from a session with
no proof, or from a store that is older than S12. Such a run writes no
link entry. If no link entry has the B of the hit, the run is good, but
it has no proof. The reason is LinkMissing. Use `--force --session` to
make the link entry.

But an old link entry can still have the right B. An earlier session made
it. Then a run with no session, or with no proof, ran the same action
again and got the same outputs. That run can write the cache entry again,
but it does not change the link entry. A hit uses such a link entry. The
link shows that the named session ran the same action with the same
outputs. It does not show that this session made the present cache entry.

A link entry counts as missing if it cannot be read, has a wrong length,
magic or H, or has a slot above 7. Its name must match its key in lower
case hex, even on a volume that ignores case. A different name counts
as missing too. Do not test its mode. The reason is LinkMissing. A hit
does not repair or remove it. A later session replaces it when it runs the
action and gives a proof. But if the name is a symbolic link, a
directory or a FIFO, this write is a fault and the name stays. Such a
name also counts as missing, and `build` does not wait for a writer of
the FIFO. Then `--force --session` can give Proof, but it makes no link
entry for this action. A person must remove the name and then use
`--force --session` again. The removal alone is not sufficient, because a
hit writes no link entry. Until that session gives a proof, each hit
gives LinkMissing. This is a limit.
`build` does not compare the entry with the maker: a wrong maker or
blinder can give Proof, and `verify` then refuses the statement.

The links directory is not one of the four indexes of RUN.md. The
journal does not name it. A missing or damaged entry never changes a
build decision, a reply or a recovery. It can only prevent a proof.
Without `--session` no such directory is made. With a file in this
directory, `cache_list` and `cache_recover` give the same result as with
no such directory, and the file keeps its bytes and its mode. This is also
true for a link entry whose key has no cache entry. The test
`s12-cache-list-test` shows this for an inventory of two entries, for a
recovery that completes a commit and for a recovery that puts the old
outputs back.

## Circuit and transcript

The session circuit is a second recipe. The S9 recipe and its vectors
stay equal. Append these rows after the S9 rows and before the padding:

* ceil(c / 4) rows that supply the link blinders;
* one hash of one block for each tag, 26 rows. Its message has 68 bytes.
  Take the bytes of B_i from the digest row of B_i by LogUp. Require the
  public tag in the digest row.

This adds ceil(c / 4) + 26c rows. For the diamond it gives
1127 + 105 = 1232 used rows and 2048 padded rows. The tests of U3 give the
same rows. The widths do not change, so the proof length stays a function of
the padded rows only: 7055760 bytes for one action, as in S9, and 7227856 for the diamond.

The proof starts with the magic KILNSTK2 in place of KILNSTK1. Start the
transcript with the frame tag 8, which S9 does not use. Its payload is
the session digest, the 32-byte header and the main root. All later
steps are those of AIR.md. An S9 proof then fails as a session proof,
and a session proof fails as an S9 proof.

## The command that makes a session

```text
langc [--db DB] --root DIR build --session [--force] [--check-det] [--keep-going] [--events] FILE TARGET
```

Use mode 0 of the S9 relation. Recover once under the writer lock. On a
recovery fault, start nothing and report the usual `Cache` build status
followed by `RunFailed`. After recovery take the inventory of eligible
entries before the first launch. If it cannot be read, start nothing.
Write only `{"schema":"kiln-host-v1","error":"Io"}`
to stdout, with no session line, and exit 1. Keep the writer lock until
the end of the command. The reply of `build` does not change. After it,
write one more line. Without `--session` no byte of any old reply
changes.

```text
{"schema":"kiln-session-v1","run":"RUN","result":"Proof","session":"DIGEST"}
{"schema":"kiln-session-v1","run":"RUN","result":"NoProof","reason":"REASON","detail":DETAIL}
```

| Reason | Condition | Detail | Exit |
| --- | --- | --- | ---: |
| RunFailed | The build status is not Ok and not Interrupted | The build status | 1 |
| RunInterrupted | The build status is Interrupted | null | 130 |
| SourceLimit | More than eight distinct sources | null | 1 |
| EntryLimit | More than eight eligible entries | null | 1 |
| RowLimit | More than 2048 rows | null | 1 |
| CandidateAbsent | A requested candidate is absent | null | 1 |
| LinkMissing | A hit has no link entry with the same B | null | 1 |
| ProverFault | The prover refused | The AIR code | 1 |
| ProofInterrupted | An interrupt after a good run, before the proof file | null | 130 |
| StoreFault | A session file cannot be written | null | 1 |
| StoreFault | The build reply cannot be written | null | 2 |

DETAIL is null or a JSON string. Test the reasons in the order of the
table. Never remove an eligible entry to get below a bound. A refused
graph (`CYCLE`, `DUP_OUTPUT`) has no run, no identifier and no session
line. The separate native runners and the exports make no session.

Write the reply of `build` to stdout before the proof starts. If this
write fails, make no proof. The reason is StoreFault.

The command verifies its own proof before it writes a file. A refusal is
ProverFault with the AIR code.

Before writing to output/.kiln/sessions, check that both RUN.statement
and RUN.proof are absent. If either name is in use, keep the files as
they are and report StoreFault. Write RUN.statement first, then RUN.proof.
Write each to a temporary name, then rename it. Write the link entries
last. A proof file thus always has its statement.

The rename of RUN.proof decides the result. Before it, a failure or an
interrupt leaves no proof file, no statement file and no temporary file.
After it, the result is Proof and the exit is 0. A fault in a link entry
does not change this. Write the link entries before the session line.

Hold an interrupt while the reply of `build` is written, while the two
files and the link entries are written and while the session line is
written. Thus it cuts none of them. Test for an interrupt for the last
time when all bytes of the proof file are on the disk. A later interrupt
counts as one after the rename. It does not stop the link entries.

While the two files and the link entries are written, hold also each
other signal that can wait. A signal from a fault of the program, for
example SIGSEGV, does not wait. A write above the file size limit of the
process does not end the command. For one of the two files it is a
StoreFault. For a link entry it does not change the result. A kill that
the process cannot catch can leave a statement or a temporary file with
no proof. A file that cannot be removed after a fault stays too. None of
these is a proof.

A kill while the link entries are written leaves the proof, but link
entries can be absent. It can also leave a temporary file in
output/.kiln/links. This file has the mode 0600 and can hold a link
blinder. `cache_recover` does not remove it, because a fault of that
removal would end each run, also with no `--session`. This is a limit.
Never publish this file.

The command flushes each file, but not its directory after the rename.
Thus after a loss of power RUN.proof can be there with no link entry, or a
link entry with no RUN.proof. In the first case a later hit gives
LinkMissing. In the second case a later hit can have a link to a session
with no proof file. This is a limit too.

If stdout cannot be written, the exit is 2, as for each command. This can
occur after the rename. Then the two files stay. Exit 130 has priority
over the exits 1 and 2, as for each command, and the session line does
not change. But an interrupt after the rename does not count. If SIGINT
was blocked before the command started, an interrupt never counts.

Each other signal ends the command in the same way as each command.
Examples are SIGTERM, SIGPIPE when the reader of stdout is gone, and
SIGXFSZ when stdout is a file at its size limit. Before the rename, such
an end leaves no proof. After it, the two files and the link entries
stay. The two files are a proof, but the session line can be absent.

## The command that checks a session

```text
langc [--record DIR] verify PROOF STATEMENT
```

DIR holds the accepted records. Without `--record` the command cannot
find a replay. The reply then says Unchecked, and a statement with a
link is refused. The old form with one argument stays.

```text
{"schema":"kiln-verify-v1","result":"Accepted","run":"RUN","session":"DIGEST","record":"FirstUse","links":L}
{"schema":"kiln-verify-v1","result":"Accepted","run":"RUN","session":"DIGEST","record":"Unchecked","links":0}
{"schema":"kiln-verify-v1","result":"Refused","code":"CODE","detail":DETAIL}
```

Accepted exits 0 and Refused exits 1, with empty standard error. A usage
error exits 2. Stop at the first error, in this order:

| Step | Code | Condition | Detail |
| ---: | --- | --- | --- |
| 1 | SESSION_FILE | A file is absent, unreadable or not a regular file. Statement first. | null |
| 2 | SESSION_LENGTH | A file over its cap, n, b or L over its cap, a truncated field or a suffix | null |
| 2 | SESSION_FORMAT | Magic, version, an S9 mode other than 0, a c that is not the number of representatives, link order or a slot above 7 | null |
| 2 | SESSION_PLAN | The S9 statement is refused | The AIR code |
| 3 | SESSION_STATEMENT | The proof file has the digest of a different statement | null |
| 4 | SESSION_LINK_MISSING | A hit has no link | null |
| 4 | SESSION_LINK_WRONG | A link is on a slot with no hit | null |
| 5 | SESSION_LINK_UNKNOWN | No accepted record for the maker, or no `--record` | null |
| 5 | SESSION_LINK_WRONG | Digest, decision or tag of the maker differs | null |
| 6 | SESSION_REPLAY | The record has this run identifier | null |
| 7 | SESSION_PROOF | The proof is refused | The AIR code |
| 8 | SESSION_REPLAY | A different process recorded the identifier first | null |
| any | SESSION_RECORD | A record is damaged, or it cannot be read or written | null |

In step 1 follow a symbolic link. Its target must be a regular file.

In step 2 take the statement first. Test the size of the file, then its
fields in order. Then do the same for the proof file. At each field test
the length first and then the value. Fields 7 and 9 of the statement are
one field each. Test the full length before the first value. Test the
S9 mode immediately after the S9 statement is accepted. In steps 4 and 5
go through the slots in increasing order. Finish step 4 before step 5.

The AIR code in DETAIL is the text that `langc verify ROOT` writes after
`langc: ` for the same fault. S12 adds no AIR code. A fault in the link tag
relation gives the code that a fault in an S9 relation gives.

An altered statement that passes step 2 gives SESSION_STATEMENT. If the
attacker also changes the digest in the proof file, steps 4 to 6 can
refuse it. If they do not, the proof fails and gives SESSION_PROOF.

## Use of an identifier

With `--record` open DIR at the start of step 5. If this fails, give
SESSION_RECORD. Never make DIR. DIR can be a symbolic link to a directory.
In steps 5 and 6 read the full record. A wrong length, magic or H, or a
field 2 that differs from the file name, gives SESSION_RECORD. No other
content does: a decision above 3 is a wrong decision in step 5. A record is
a regular file. If its name is a symbolic link, a directory or a FIFO, give
SESSION_RECORD. Do not follow the link, also if its target is a good record
or is absent. Ignore each name that is not 64 lower case hex digits. An
interrupt gives no output and exits 130.

1. After step 7, write the full record to a temporary file in DIR. Flush
   it to storage.
2. Make the final name with link(2). This fails if the name exists. That
   is step 8. It gives SESSION_REPLAY with no read of the file. Never use a plain rename here, because it replaces a file.
3. Remove the temporary name. Flush the directory. Then print the reply.

A fault after item 2 gives SESSION_RECORD, and the identifier is used.
After a fault or an interrupt remove the temporary file. It stays if this removal fails. A kill that the
process cannot catch can leave it. It is never a record, because its name
is not 64 hex digits.

An interrupt before item 2 leaves no record. No reply was given, so a
second try can be accepted. An interrupt after item 2 leaves a record
with no reply. A second try is refused. Thus each identifier has at most
one accepted reply, and it can have none. A refused proof never makes a
record. Otherwise a false proof could use up an identifier.

## MCP

```text
langc --record DIR mcp
```

* Use stdio. One JSON-RPC message is one line. Standard output has only
  messages. `--record` is necessary. Without it the command is a usage
  error.
* Version 2026-07-28 has no `initialize`. Each request has its version in
  `_meta`, with the name io.modelcontextprotocol/protocolVersion. The
  server must have `server/discover`. A request with a version that the
  server does not have gets an UnsupportedProtocolVersionError.
* Older clients start with `initialize`. The specification permits a server
  for both forms, and this contract has both. `initialize` selects the
  older form for the life of the process. The older versions are 2025-06-18
  and 2025-11-25. `initialize` with one of them gets this version back. Each
  other version string gets 2025-11-25. That is a reply and not an error.
* Methods: `server/discover`, `initialize`, `tools/list`, `tools/call`.
  After an accepted `initialize` there is also `ping`, with the result `{}`.
  In version 2026-07-28 `ping` is a different method and gets -32601.
  A request object with a method and no id is a notification. It gets no
  reply and has no effect. An object with an id that is null, or not a string
  or a number, is not a request object. If the server cannot read a line as a
  request, or the line is over its cap, the id of the error is null.
* Test a request in this order. A line that is not JSON gets -32700. JSON
  that is not one request object gets -32600, also an array. Then test the
  version. A different method gets -32601. Then test the arguments. The
  version test does not apply to `initialize`, or to a request after an
  accepted `initialize`.
* One tool, `verify`. Its input has two strings, `statement` and `proof`,
  with the bytes of the two files in base64. It has no path and no
  other field. A different tool name gives -32602. An argument that is
  missing, extra or not a string gives a result with isError true. This
  result is no verdict. It has no `kiln-verify-v1` object and no structured
  content, only one text item with a fixed text that repeats no input.
  Decode the statement and then the proof.
  Bad base64 in one of them gives SESSION_FORMAT before step 2. Use the
  standard alphabet with padding. White space, absent padding and unused
  bits that are not zero are bad.
* The result has the `kiln-verify-v1` object as structured content and as
  one text item. Set isError to true for Refused. A client that reads only
  that flag then does not take a refusal for a pass.
* A line has at most 9747664 bytes. This is 9637208 for the proof,
  44920 for the statement and 65536 for the rest. Discard a longer line
  up to its LF and reply with -32600.
* U6 adds no source file. The request loop goes into `src/runproof.c`. The
  code for JSON, base64 and lines goes into `src/command.c`.
* S17 adds tools to the same table and command.

The pages of the pinned version settle these points:

* The version error has the code -32022. Its data has the list `supported`
  and the string `requested`.
* The result of `server/discover` has `resultType`, `ttlMs`, `cacheScope`,
  `supportedVersions` and `capabilities`. The name and the version of the
  server go into its `_meta`, with the name io.modelcontextprotocol/serverInfo.
* The result of `tools/list` has `tools`, `resultType`, `ttlMs` and
  `cacheScope`. The result of `tools/call` has `content` and `resultType`.
* Each request must have io.modelcontextprotocol/protocolVersion and
  io.modelcontextprotocol/clientCapabilities in `_meta`.

The pages do not settle the reply to a request with no version and no earlier
`initialize`. Rule 16 [below](#rules-made-clear-after-the-acceptance) gives it.

## HTTP

```text
langc --record DIR serve PORT
```

* Bind to 127.0.0.1 only. Serve one connection at a time and one request
  for each connection. Always send `Connection: close`. No TLS.
* One route: `POST /v1/verify`, with type application/octet-stream.
  The body is the statement length (word), the statement and the proof
  file. It has at most 7261596 bytes. A body of less than 4 bytes, or a
  statement length over 33688 or over the rest of the body, gives
  SESSION_LENGTH before step 2.
* The reply body is the `kiln-verify-v1` line with its LF, with type
  application/json. Errors of the HTTP layer have an empty body.
* `--record` is necessary. Without it the command is a usage error.
* Test in this order: 431, 400, 505, 403, 404, 405, 411, 413, 415, 408.
* The request line and the fields together have at most 8192 bytes, with each CR LF and the empty line. The
  full request must arrive in 30 s from the accept of the connection. Reply to a fault of the line or the fields before the body arrives. After an error reply send no more, then discard input until the client closes, for at most 1 s.

Rules 31 to 46 [below](#rules-made-clear-after-the-acceptance) give the
start of the command, the strict form of a head and the end of a connection.

| Status | Condition |
| ---: | --- |
| 200 | Accepted |
| 400 | Bad syntax, no Host or two, bad Content-Length, or Content-Length with Transfer-Encoding |
| 403 | An Origin field, or a Host other than 127.0.0.1:PORT and localhost:PORT |
| 404 | A different path |
| 405 | A different method, with `Allow: POST` |
| 408 | The time limit |
| 409 | SESSION_REPLAY |
| 411 | No Content-Length, also with Transfer-Encoding alone |
| 413 | Content-Length over the cap. Do not read the body. |
| 415 | No Content-Type or two, a type other than application/octet-stream, or a parameter. Ignore the case of the type. |
| 422 | Each other refusal |
| 431 | Request line and fields over the cap |
| 500 | SESSION_RECORD |
| 505 | A major version other than 1 |

The 403 rule prevents requests from a web page on the same host. A
connection that closes before the end of the body gets no reply and
makes no record. If it closes after step 8 of the check, the
identifier is used.

MCP and HTTP only verify. They start no action and open no file that a
request names. A record name comes from 32 decoded bytes in hex.

## What is disclosed

| Item | A reader learns |
| --- | --- |
| Run identifier | A random name for the run |
| S9 statement | All that AIR.md lists: paths, tools, lengths, graph, k, options, hits, starts, repeats and discovery masks |
| Link tag | The goal: nothing about B while its blinder is secret. See the open claims below. |
| Link | A given session ran the action of this hit at a given slot and got the same outputs |
| Two equal tags | The same link entry, thus the same action and outputs, also with no link between the sessions |
| Accepted record | Which sessions this verifier accepted, their decisions and tags |
| Link entry (private) | The blinder, the key and B. With them a reader can test guesses. Never publish this file. |

Never put a seed, a mask, a private file, a visit word, a blinder, a key
or B into a statement, a proof file, the session line, the reply of
`verify` or a log. The reply of `build` shows action keys and output
digests, so a reader of it can calculate B. Do not publish that reply
with a proof.

## Claims that stay open

* The exact BCS transfer in the QROM, the hiding of the full
  transcript and the 128-bit goal (DECIDE-6). Zero knowledge is a goal.
* That nobody can change a proof for one identifier into a proof for
  another one without the witness. The transcript binds the identifier,
  but there is no proof of this property for the full protocol.
* The host supplies the inventory, the start and file facts and the
  publication. A proof does not cover the tools (DECIDE-5).
* A link shows the order of acceptance and not a time.
* A link shows that the named session ran the same action with the same
  outputs. It does not show which run made the present cache entry. See
  [Links](#links).
* The Linux arm64 run in a container with TinyCC 0.9.28rc covers only
  `s12-size-test`: child measurements, output files and circuit sizes.
  The session builds and real proofs still lack Linux evidence.

## Size table and aggregation

The number of actions is the number in the session statement: the executed
actions and the hits together. The table has one family of graphs. In this
family each action reads the one source that all actions share, and writes one
file. No action has an environment, and the encoded command of each action has
at most 135 bytes.

| Actions | Used rows | Padded rows | Proof bytes | Runs | Prover time | Prover peak memory | Verifier time |
| ---: | ---: | ---: | ---: | --- | --- | --- | --- |
| 1 | 459 | 512 | 7055760 | not measured | not measured | not measured | not measured |
| 2 | 624 | 1024 | 7139760 | not measured | not measured | not measured | not measured |
| 3 | 839 | 1024 | 7139760 | not measured | not measured | not measured | not measured |
| 4 | 1004 | 1024 | 7139760 | not measured | not measured | not measured | not measured |
| 5 | 1170 | 2048 | 7227856 | not measured | not measured | not measured | not measured |
| 6 | 1335 | 2048 | 7227856 | not measured | not measured | not measured | not measured |
| 7 | 1550 | 2048 | 7227856 | not measured | not measured | not measured | not measured |
| 8 | 1715 | 2048 | 7227856 | not measured | not measured | not measured | not measured |

Host of the measurement: not measured. The first four columns come from
`build/size-prove table`. It compiles the circuit of each case and makes no
proof. The proof file has 48 bytes more than the proof.

A graph uses more rows in these cases: a command has more than 135 bytes, for
example with long names or an environment, an action reads or writes more
files, or the graph has more sources. A hash message takes 25 rows for each of
its blocks, and 1 row more. A second read of an action adds 25 rows to the
hash of its key. It also adds 12 bytes and its path to the command, and each
new block of the command adds 25 rows too. In the graphs of
`build/size-prove table` a command has 128 bytes. There a second read, of the
output of another action, makes the command longer than 135 bytes, and it adds
50 rows in total. A hit uses the same rows as an executed action. A link uses
no row. It adds 72 bytes to the statement.

### Largest number of actions

A graph has at most 8 rule slots, and a circuit has at most 2048 rows. The
sources of the graph decide which bound comes first:

| Graph | Actions | Used rows | Result of `build --session` | Row of the test |
| --- | ---: | ---: | --- | --- |
| One source for all actions | 8 | 1715 | Proof | L8 |
| One source for all actions | 9 | no circuit | CAP_EXCEEDED: the build refuses the graph. No session line | L9 |
| One source for each action | 6 | 1829 | Proof | L6 |
| One source for each action | 7 | more than 2048 | NoProof with the reason RowLimit | N05 |

`verify` accepts the proofs of L8 and L6. In the first family the slots are
the bound, and not the rows. By the rows alone 10 actions fit, with 2046 rows,
and 11 do not, with 2261 rows. These two numbers are calculated, because no
graph has more than 8 slots. In the second family the rows are the bound.

### What the times will cover

The times and the peak memory have no value yet, because no run was made on a
free host. `test/s12/size.lang` makes these runs. It starts one process at a
time with `build/measure`, at least 3 times for each case, and it records the
load of the host before and after each run. The table will then give the
number of runs, the median, the least and the largest value, and the name of
the host.

Give each case a name and an absolute command path. On restart the runner
uses the first success for each name and round. Keep the same commands for
that results file. The guard sends SIGALRM at the time limit and SIGKILL
one second later if the command is still running.

* Prover time: one process of `size-prove prove`. It makes the graph and the
  witness in memory, calls the session prover one time and writes the two
  files for `verify`. These parts of `build --session` are out: the tools,
  the store, the cache, the writer lock, the link entries and the check of
  its own proof. So this is not the time of `build --session`.
* Verifier time: one process of `langc verify PROOF STATEMENT`, from its start
  to its reply. With `--record DIR` the command also searches DIR and writes a
  record. That is a different case with its own values.
* Peak memory: the largest resident memory of the process. Memory that the
  host compressed or moved to the disk is out.

Give `size-prove prove` two distinct output names in directories that
support hard links. Keep one writer per pair. It writes both files before
publishing either one. If the second publication fails, it tries to restore
the first file. A kill between the two can leave a mixed pair. Rerun the
prover before using the files after an interruption.

### Aggregation

S12 has no recursive prover. The rows and the costs of an aggregate circuit
are calculated, not measured. The case is the diamond of `test/air_case.h`: 4
actions, 2 sources, `LANG=C`, 1232 used rows and 2048 padded rows, no link and
no `--record`. It is not the row for 4 actions of the table above.

`size-prove prove diamond` made a real proof of this case. A build of `verify`
with counters accepted it. One check costs:

* 71163 SHA3-256 permutations for 24418 messages: 71040 for the 64 queries,
  94 for the transcript and 29 for the statement. The count before the run
  gave the same numbers. Rejected coins can add 225 permutations, and
  `--record` adds 3.
* 11343592 multiplications and 15056050 additions or subtractions in the base
  field. They change a little with the positions of the queries and with the
  statement and its tags: a zero byte in a digest or a tag saves 128 of each.

In the circuit of this package a permutation has 25 rows and each message has
1 more. The hashes of one check need 25 * 71163 + 24418 = 1803493 rows. No row
of this circuit multiplies two field elements, so the other rows are
assumptions. These rows are calculated, not measured:

| Assumption for the field steps | Rows | Padded rows |
| --- | ---: | ---: |
| No rows, a lower bound | 1803493 | 2097152 |
| 5 multiplications in a row, free additions | 4072212 | 4194304 |
| 1 multiplication or addition in a row | 28203135 | 33554432 |

Range tests and the selection of values are not in these rows. The limit of
the code is 2048 rows. Thus this package cannot make such a proof.

The comparison assumes that an aggregate has the widths, the 64 queries and
the domain of a session proof. For 2 sessions, with 2 times the counts above
and with those 3 rows, calculated, not measured:

| Cost | 2 linked proofs | 1 aggregate |
| --- | ---: | ---: |
| Permutations | 142326 | 107822 to 124982 |
| Proof bytes | 14455712 | 8467248 to 9040816 |
| Multiplications | 22687184 | at least 2308471040 |

The second column does not include the 3 permutations for each `--record`. It
also does not include the cost of a link: 3 permutations for the record of its
maker, and 72 bytes more in the hash of the statement. From 2 sessions an
aggregate has fewer hashes and bytes. It has more field steps for each number
of sessions, because the verifier reads each public row at 128 points. A
verifier with a commitment to these rows is a different protocol. It is not in
S12, and no security claim is made for an aggregate.

## Work limits for the code

The package has 64 members, which is the limit. A new source file needs a
free place first. The new relation changes the AIR sources. The 44 S9
mutations, the 35 command replies and the four S9 proof lengths must
stay equal.

## State of the code

This is the state at the end of U8. A unit that changes a part also changes
this section.

| Part | State |
| --- | --- |
| Statement, proof file, link tags and transcript | Built |
| `verify PROOF STATEMENT` for a statement with no link | Built |
| `build --session` | Built, also for a run with hits |
| Link entries (U4) | Built. `build --session` writes one for each action that it ran, and reads one for each hit. |
| Links in the statement (U4) | Built. Each hit has one link. A hit with no good link entry gives LinkMissing. |
| Step 5 of `verify` (U4) | Built. With `--record` it reads the record of each maker. |
| Steps 6 and 8, the write of a record (U5) | Built. With `--record` it finds a replay and writes a record after a good proof. |
| SESSION_REPLAY, and Accepted with FirstUse (U5) | Built. `verify` gives these replies only with `--record`. |
| MCP tool `verify` (U6) | Built. `langc --record DIR mcp` serves it on stdio, in version 2026-07-28 and in the older form. |
| HTTP route (U7) | Built. `langc --record DIR serve PORT` serves `POST /v1/verify` on 127.0.0.1. |
| Size table and aggregation (U8) | Built. The times and the peak memory are not measured. |
| The MCP tools of S17 | Not built |

With `--record DIR`, `verify` accepts a statement with links if DIR has the
record of each maker and no step refuses the files. Without `--record` such
a statement gives SESSION_LINK_UNKNOWN if it passes step 4.

The MCP tool `verify` and the HTTP route do the same check as `verify` with
`--record DIR`. For the same bytes they give the same `kiln-verify-v1` object
and write the same record. The HTTP status comes only from the result and its
code. Two cases are different, and they give an error and no verdict. The
first is a failed allocation (rules 23 and 43
[below](#rules-made-clear-after-the-acceptance)). The second is an input over
its cap: a line of MCP (rule 30), or a body of HTTP, which gives 413. Accepted
from the tool or from the route is not a claim of zero knowledge, which is a
goal. See [Claims that stay open](#claims-that-stay-open).

Each row of `s12-refuse-test` passes, but the exit of this test is not 0
while names in it need a real proof. It sends each refusal to the MCP tool
and to the HTTP route too, but not SESSION_FILE, because these two open no
proof file. `s12-session-witness-test` does steps 6 and 8 with no real proof,
and it passes. `s12-mcp-test` tests the MCP command and `s12-http-test` tests
the HTTP command, with a fake check in place of step 7. Some rows of
`s12-http-test` start the built `langc`, and none of these rows comes to
step 7. Both tests are in `make check`. `s12-verify-test` and
`s12-session-test` have the rows with real proofs. With the code of U5
`s12-verify-test` passed. In U6 it got the rows M01, M02, M03 and X24, which
send a real proof to the MCP command. In U7 it got the rows Z1, Z2 and Z3.
They send a real proof to the HTTP route, and they test a replay between the
command line, HTTP and MCP. It passed with these rows. The rows D1, D2, D3
and N20 of `s12-session-test`, which verify their proofs with `--record`,
passed with the code of U5 too.

U8 changes no code of the package. In U8 all 43 rows of `s12-session-test`
passed, in three calls of its program. They store 29 session proofs. `verify`
with `--record` accepted each one, and then it refused the same files as a
replay. U8 added 8 of these rows:

| Row | Case | Result |
| --- | --- | --- |
| D4 | A diamond: first run, a new comment in one source, new file times, a new tool digest | Proof in each of the 4 runs |
| D5 | Two rules with one key | Proof with 1 action |
| D6 | An action writes a file that its rule does not name | NoProof with RunFailed |
| D7 | An action does not write its output | NoProof with RunFailed |
| L6 | 6 actions with one source each | Proof |
| L8 | 8 actions with one shared source | Proof |
| L9 | 9 rules with one shared source | Refused graph, no session line |
| N05 | 7 actions with one source each | NoProof with RowLimit |

`s12-domain-test` runs only these 8 rows. It needs minutes, so it is not in
`make check`. The sweep over all graphs of up to four rules makes no session
proof.

`s12-size-test` tests `build/measure`, checks the two output files with
small samples and compares the calculated numbers of the
[size table](#size-table-and-aggregation). It makes no proof,
it passed, and it is in `make check`. `size-prove prove 1` made a real proof.
`verify` accepted it, and with `--record` it then gave FirstUse.

Seven cases have no row in `s12-session-test`: a fault in the prover (N09), a
short random read (N17), an interrupt at an exact time (N19), and four cases
that need the proof file of a real session (Z06 to Z09). Also no row makes a
session in the run after an interrupt.

Open claim: `verify` flushes the record and DIR with fsync, as `build` does
for its files. On macOS fsync does not make the drive write its cache, and
no test covers a loss of power. After one, a record can be gone, and then
its identifier can be accepted again. This limits the sentence "each
identifier has at most one accepted reply" in the section
[Use of an identifier](#use-of-an-identifier).

## Rules made clear after the acceptance

The owner accepted the contract on 2026-12-24 in three points. The late test
cases and the preparation of U4 then showed gaps. These rules fill them. They change none of the three
points, no format and no size. The owner did not see them before the
acceptance.

1. A link entry with a slot above 7 counts as missing.
2. `build` does not compare a link entry with the maker. `verify` refuses
   the statement of a wrong entry.
3. A record with a decision above 3 and a right H is not damaged. It is a
   wrong decision in step 5.
4. If the removal of a temporary record file fails, the file stays. The
   reply is SESSION_RECORD.
5. A JSON-RPC id that is null, or not a string or a number, gives -32600.
6. The 8192 bytes of the HTTP head include each CR LF and the empty line.
7. A fault in the HTTP head gets its reply before the body arrives. After an
   error reply the server discards input for at most 1 s.
8. The 30 s of an HTTP request start when the connection is accepted.
9. The file name of a link entry has lower case hex digits.
10. An old link entry can have the right B after a run with no session or
    with no proof. An earlier text said that this cannot occur. See
    [Links](#links) for what the link then shows.
11. An interrupt after the rename does not stop the link entries. A kill can
    leave a temporary file with a blinder in the links directory.
12. The write of a link entry does not replace a symbolic link, a directory
    or a FIFO. A hit counts such a name as missing.
13. After a loss of power a link entry can be there with no RUN.proof, and
    RUN.proof with no link entry.
14. A record that is a symbolic link gives SESSION_RECORD. DIR can be a
    symbolic link.

Rules 15 to 30 are defaults of 2026-12-27 for the MCP command. They fill gaps
in the section [MCP](#mcp). The owner has not yet seen them.

15. The version test of a request has this order. A protocolVersion that is
    absent or not a string gives -32602. A version that the server does not
    have gives -32022. A clientCapabilities that is absent or not an object
    gives -32602. The server cannot know the necessary fields of a version
    that it does not have.
16. A request with no version and no accepted `initialize` gives -32602.
17. These also give -32602: a tool name that is absent or not a string, and
    `arguments` that is present and not an object. The same is true for
    `params` that is absent or an array, if the method needs fields in it. If
    `arguments` is absent, the two arguments of `verify` are missing.
18. An object with `params` that is a number, a string, true, false or null is
    not a request object of JSON-RPC. It gives -32600 with the id null.
19. `initialize` must have protocolVersion (a string), capabilities (an
    object) and clientInfo (an object). Without one of them it gives -32602
    and does not select the older form. A second good `initialize` gets its
    reply as the first one.
20. In version 2026-07-28 resultType is "complete", ttlMs is 0 and cacheScope
    is "private". The older form has none of the three. The tool has no
    outputSchema, because the result for a wrong argument would break it. Its
    annotations are destructiveHint false and openWorldHint false.
21. A reply repeats the id as the exact bytes of its JSON token. The same is
    true for `requested` in the version error.
22. A line is strict JSON (RFC 8259) in strict UTF-8, with no lone surrogate.
    Arrays and objects can have a depth of 64. A line that breaks one of these
    rules gives -32700. Two equal names in one object give -32600 with the id
    null, because two readers could see different requests.
23. A failed allocation gives -32603 and no verdict, also in the check of the
    statement and of the proof. There the command line gives its Refused reply
    with the detail AIR_MEMORY. A fault while DIR is read or written stays
    SESSION_RECORD, for each cause. If a write to standard output returns an
    error, the process exits 2. By default, SIGPIPE ends the process when
    it writes to a pipe with no reader. If SIGPIPE is ignored, the write returns
    an error instead. A read fault on standard input gives exit 2 and no
    message. The end of the input gives exit 0. A last line with no LF is a
    line. An empty line is not JSON.
24. The server does one request at a time. It reads a cancellation after the
    reply, so a cancellation has no effect. An interrupt while the server
    waits for input gives no output and exits 130, also after an earlier
    `verify`. An interrupt while the server writes a reply does not cut it:
    the full reply comes first, and then the exit is 130. So the exit waits
    for a client that does not read.
25. `tools/call` with no id does no check and makes no record.
26. `supportedVersions` and `supported` have only 2026-07-28. These are the
    versions that a request can have in `_meta`.
27. The text for a wrong argument names the two arguments. It says that each
    is a string with the base64 of a file, and that no other argument is
    permitted.
28. After an accepted `initialize` the method `server/discover` gives -32601,
    because the older versions do not have it.
29. `tools/list` has one page and gives no cursor. A request with a `cursor`
    gives -32602.
30. The cap of a line does not count its LF. It counts each byte of a JSON
    escape. So a client that writes `/` as `\/` or `+` as `\u002b` can be over
    the cap with a good proof. Send the base64 with no escapes.

Rules 31 to 46 are defaults of 2026-12-28 for the HTTP command. They fill
gaps in the section [HTTP](#http). The owner has not yet seen them.

31. PORT is 0 to 65535 in decimal, with no sign and no leading zero. Each
    other text is a usage error. With 0 the system selects a free port. When
    the socket listens, the command writes one line to standard output, and
    nothing more: `http://127.0.0.1:PORT/v1/verify` with the bound port. If
    the socket cannot listen, it writes one line to standard error. This and
    a fault of the output give exit 2. The start does not open DIR.
32. The server judges a head when its empty line is there, or when it has more
    than 8192 bytes. The head ends at the first CR LF CR LF. A head that is
    not complete at the time limit gives 408, also with a bad line in it.
33. These give 400: a bare CR or LF, a control byte other than a tab in a
    value, a folded line, a blank before a colon or before the first field,
    an empty name, a name that is not a token, a line with no colon, a target
    with a byte that is not visible ASCII, and a request line that is not
    METHOD, TARGET and HTTP/D.D with one space between them. One CR LF before
    the request line is ignored, but its 2 bytes count for the 8192.
34. HTTP/1.0 to HTTP/1.9 are good, and Host is necessary in each. Each reply
    says HTTP/1.1.
35. PORT in the 403 rule is the bound port. `localhost` is compared with no
    case. A Host with no port gives 403. So does an Origin field with any
    value, also an empty one. With PORT 80 a client that leaves out the
    default port gets 403.
36. The path is compared byte for byte, with no query and no decoding. A
    target `http://AUTHORITY/v1/verify` is good if AUTHORITY and Host both
    pass the 403 rule. A target with a different scheme gives 404.
37. The case of a method counts. HEAD gives 405 as each other method does.
38. Content-Length is one or more digits, and leading zeros are good. Two
    fields give 400, also if they are equal. A number of any length over the
    cap gives 413.
39. These are the known differences from RFC 9112 and RFC 9110. A target that
    is too long gives 431 and not 414. The server does not read a chunked
    body: it gives 411. Transfer-Encoding with no Content-Length gives 411
    and not 400 also for a different coding and in HTTP/1.0. A method that the
    server does not know gives 405 and not 501. A Host value with a bad form
    gives 403 and not 400. With a target `http://AUTHORITY/v1/verify` the
    server does not ignore Host. HTTP/1.0 with no Host gives 400. A 505 reply
    has no text that gives the cause.
40. `Expect: 100-continue` in HTTP/1.1 and later gets `100 Continue` before
    the body is read, after all tests of the head pass. The server does not
    send it if the length is 0 or if a byte of the body came with the head.
    It ignores each other expectation.
41. A final reply has Date, Connection, Content-Type (only with a body),
    Content-Length and, with 405, Allow, in this order.
42. SESSION_LENGTH from the form of the body is a refusal of the check. Its
    status is 422, also for a body of 0 to 3 bytes.
43. A failed allocation gives 500 with an empty body and no verdict, and the
    server goes on. The 500 of SESSION_RECORD has the reply line.
44. The check has no time limit. The write of a reply has 1 s. The server
    discards input for at most 1 s after each final reply, not only after an
    error. It never reads the bytes after a body as a second request.
45. An interrupt gives no reply if it comes in a check, or while the server
    waits for a connection, a head or a body. A check that it stops late can
    leave a record. An interrupt during the write of a reply does not cut it.
    An interrupt during the discard ends the discard. In each case the exit
    is 130, and no more connections are served. SIGTERM has its default
    action, as for `mcp`.
46. A client that goes away does not end the server. A fault of accept for one
    connection does not end it. Another fault of accept gives exit 2.
