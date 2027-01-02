TCC ?= tcc
CFLAGS ?= -std=c99 -Wall -Werror
BUILD := build
S6_WORK ?= $(BUILD)
LANGC := $(BUILD)/langc
GATE := $(BUILD)/gate
MATRIX := $(BUILD)/matrix
CORE := src/lex.c src/parse.c src/print.c \
           src/kernel.c src/eval.c src/path.c src/compose.c \
           src/finite.c src/monoid.c src/table.c src/data.c src/count.c src/history.c
CORE += src/sha3.c src/session.c src/resolve.c src/program.c \
        src/database.c src/versions.c src/update.c src/query.c src/command.c src/export.c
CORE += src/graph.c src/build.c src/model.c
RUNTIME := src/fs.c src/proc.c src/stage.c src/keys.c src/cache.c src/runner.c
CORE += $(RUNTIME) src/runcli.c
PROOF := src/field.c src/commit.c src/fri.c src/verify.c
VERIFIER := $(filter-out src/fri.c,$(PROOF)) src/sha3.c
CORE += $(PROOF)
AIR_CHECK := src/air_plan.c src/air_rows.c src/air_constraints.c src/air_protocol.c src/air_verify.c
AIR_BUILD := $(AIR_CHECK) src/air_host.c src/air_trace.c
AIR := $(AIR_BUILD) src/air_prove.c
CORE += $(AIR) src/runproof.c
SOURCES := src/main.c $(CORE)
HEADERS := src/syntax.h src/kernel.h src/finite.h src/store.h src/database.h src/build.h
HEADERS += src/fs.h src/sha3.h src/proc.h src/confine.h src/runtime.h src/native_text.h
HEADERS += src/proof.h src/proof_internal.h
HEADERS += src/air.h src/air_internal.h

.PHONY: build check core-test fixture-test matrix digest store-test model-test \
        act-test run-test graph-test cli-test s6-check worker-test worker-graphs self-test clean

build: $(LANGC)

$(BUILD)/.dir:
	mkdir -p $(BUILD)
	touch $@

$(LANGC): $(SOURCES) $(HEADERS) | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $(LANGC) $(SOURCES) -lsqlite3

$(GATE): test/gate.c | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $<

fixture-test: build $(GATE)
	$(GATE)

$(BUILD)/key-test: test/keys.c test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/keys.c src/keys.c src/model.c src/graph.c src/sha3.c

$(BUILD)/cache-test: test/cache.c test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/cache.c src/cache.c src/keys.c src/stage.c src/proc.c src/fs.c src/graph.c src/sha3.c

$(BUILD)/run-test: test/run.c test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/run.c $(RUNTIME) src/graph.c src/sha3.c

run-test: $(BUILD)/key-test $(BUILD)/cache-test $(BUILD)/test-tool $(BUILD)/test-tool2 $(BUILD)/run-test
	$(BUILD)/key-test
	$(BUILD)/cache-test "$(S6_WORK)"
	$(BUILD)/run-test "$(S6_WORK)"

$(BUILD)/graph-test: test/graphs.c test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/graphs.c $(RUNTIME) src/model.c src/graph.c src/sha3.c

graph-test: $(BUILD)/test-tool $(BUILD)/graph-test
	$(BUILD)/graph-test "$(S6_WORK)"

$(BUILD)/cli-test: test/cli.c test/edits.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/cli.c $(RUNTIME) src/model.c src/graph.c src/sha3.c

cli-test: build $(BUILD)/test-tool $(BUILD)/test-tool2 $(BUILD)/cli-test
	$(BUILD)/cli-test "$(S6_WORK)"

$(BUILD)/model-test: test/model.c $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/model.c $(CORE) -lsqlite3

model-test: $(BUILD)/model-test
	$(BUILD)/model-test

$(BUILD)/act-test: test/act.c test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/act.c src/fs.c src/graph.c src/sha3.c

$(BUILD)/test-tool: test/tool.c | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $<

$(BUILD)/test-tool2: test/tool.c | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -DSECOND_TOOL -o $@ $<

$(BUILD)/proc-test: test/proc.c test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/proc.c src/proc.c src/fs.c src/graph.c src/sha3.c

$(BUILD)/stage-test: test/stage.c test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/stage.c src/stage.c src/proc.c src/fs.c src/graph.c src/sha3.c

$(BUILD)/manifest-test: test/manifest.c test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/manifest.c src/keys.c src/stage.c src/proc.c src/fs.c src/graph.c src/sha3.c

act-test: $(BUILD)/act-test $(BUILD)/test-tool $(BUILD)/proc-test $(BUILD)/stage-test $(BUILD)/manifest-test
	$(BUILD)/act-test "$(S6_WORK)"
	$(BUILD)/proc-test "$(S6_WORK)"
	$(BUILD)/stage-test "$(S6_WORK)"
	$(BUILD)/manifest-test "$(S6_WORK)"

$(MATRIX): test/matrix.c $(SOURCES) $(HEADERS) | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/matrix.c $(CORE) -lsqlite3

$(BUILD)/digest: test/digest.c src/sha3.c src/sha3.h | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/digest.c src/sha3.c -lsqlite3

digest: $(BUILD)/digest
	$(BUILD)/digest

$(BUILD)/store-test: test/store.c | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< -lsqlite3

store-test: build $(BUILD)/store-test
	$(BUILD)/store-test

matrix: $(MATRIX)
	$(MATRIX)

core-test: build $(GATE) $(MATRIX) digest $(BUILD)/store-test $(BUILD)/model-test
	$(GATE)
	$(MATRIX)
	$(BUILD)/store-test
	$(BUILD)/model-test

s6-check: core-test act-test run-test cli-test graph-test
	$(info s6 gate: ok)

$(BUILD)/package-test: test/package.c test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/package.c $(RUNTIME) src/graph.c src/sha3.c

$(BUILD)/worker-test: test/workers.c test/observe.h test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/workers.c $(RUNTIME) src/graph.c src/sha3.c

$(BUILD)/worker-cli: test/workercli.c test/exec.h test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/workercli.c src/fs.c src/model.c src/graph.c src/sha3.c

$(BUILD)/before: test/before.c $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/before.c $(CORE) -lsqlite3

$(BUILD)/prelaunch: test/prelaunch.c $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/prelaunch.c $(filter-out src/proc.c,$(SOURCES)) -lsqlite3

$(BUILD)/preexec: test/prelaunch.c $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -DS7_AT_EXEC -o $@ test/prelaunch.c $(filter-out src/proc.c,$(SOURCES)) -lsqlite3

$(BUILD)/childsetup: test/prelaunch.c $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -DS7_AT_FORK -o $@ test/prelaunch.c $(filter-out src/proc.c,$(SOURCES)) -lsqlite3

.PHONY: worker-cli
worker-cli: build $(BUILD)/test-tool $(BUILD)/worker-cli $(BUILD)/before $(BUILD)/prelaunch \
            $(BUILD)/childsetup $(BUILD)/preexec
	$(BUILD)/worker-cli "$(S6_WORK)"

$(BUILD)/footprint: test/footprint.c test/observe.h test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/footprint.c $(filter-out src/runner.c,$(RUNTIME)) src/graph.c src/sha3.c

.PHONY: memory-test
memory-test: $(BUILD)/footprint
	$(BUILD)/footprint "$(S6_WORK)"

worker-test: $(BUILD)/package-test $(BUILD)/worker-test
	$(BUILD)/package-test "$(S6_WORK)"
	$(BUILD)/worker-test "$(S6_WORK)"

$(BUILD)/worker-graphs: test/graphs.c test/observe.h test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -DS7_WORKERS -o $@ test/graphs.c $(RUNTIME) src/model.c src/graph.c src/sha3.c

worker-graphs: $(BUILD)/test-tool $(BUILD)/worker-graphs
	$(BUILD)/worker-graphs "$(S6_WORK)"

$(BUILD)/self-test: test/self.c test/exec.h test/domain.h test/files.h $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/self.c src/fs.c src/model.c src/graph.c src/sha3.c

self-test: build $(BUILD)/self-test
	$(BUILD)/self-test . "$(S6_WORK)" "$(TCC)" $(SOURCES) $(HEADERS)

.PHONY: s7-check s8-check s9-check proof-test
s7-check: s6-check worker-test worker-cli memory-test worker-graphs self-test
	$(info s7 gate: ok)

PROOF_DEPS := test/pvector.h src/proof.h src/proof_internal.h src/sha3.h Makefile

$(BUILD)/verify-test: test/verify.c $(PROOF_DEPS) $(VERIFIER) | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(VERIFIER)

# The test includes fri.c to supply fixed tapes and inject IO errors.
$(BUILD)/proof-test: test/proof.c test/field.c $(PROOF_DEPS) src/fri.c $(VERIFIER) | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -DKILN_PROOF_TEST -o $@ $< test/field.c $(VERIFIER)

$(BUILD)/fresh-test: test/fresh.c $(PROOF_DEPS) $(PROOF) src/sha3.c | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(PROOF) src/sha3.c

proof-test: $(BUILD)/verify-test $(BUILD)/proof-test $(BUILD)/fresh-test
	$(BUILD)/verify-test test/s8
	$(BUILD)/proof-test test/s8
	$(BUILD)/fresh-test

.PHONY: air-test air-streams air-rows air-proof air-live
AIR_SUPPORT := $(VERIFIER) src/graph.c
$(BUILD)/air-test: test/air.c test/air_case.h $(AIR) $(HEADERS) $(VERIFIER) src/keys.c src/graph.c Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR) $(VERIFIER) src/keys.c src/graph.c

$(BUILD)/air-limits: test/air_limits.c test/air_case.h $(AIR_CHECK) $(HEADERS) $(AIR_SUPPORT) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< src/air_plan.c $(AIR_SUPPORT)

$(BUILD)/air-oracle: test/air_oracle.c $(AIR_CHECK) $(AIR_SUPPORT) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR_CHECK) $(AIR_SUPPORT)

air-test: $(BUILD)/air-test $(BUILD)/air-limits $(BUILD)/air-oracle
	$(BUILD)/air-test
	$(BUILD)/air-limits
	$(BUILD)/air-oracle

$(BUILD)/air-verify: test/air_verify.c $(AIR_CHECK) $(AIR_SUPPORT) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR_CHECK) $(AIR_SUPPORT)

$(BUILD)/air-prove: test/air_prove.c test/air_case.h $(AIR) $(AIR_SUPPORT) src/keys.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR_BUILD) $(AIR_SUPPORT) src/keys.c

$(BUILD)/air-rows: test/air_rows.c test/air_case.h $(AIR_BUILD) $(AIR_SUPPORT) src/keys.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR_BUILD) $(AIR_SUPPORT) src/keys.c

$(BUILD)/air-cli: test/air_cli.c test/air_case.h test/files.h $(AIR_BUILD) $(AIR_SUPPORT) src/keys.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR_BUILD) $(AIR_SUPPORT) src/keys.c

air-rows: $(BUILD)/air-rows
	$(BUILD)/air-rows

air-proof: $(BUILD)/air-verify $(BUILD)/air-prove
	$(BUILD)/air-verify
	$(BUILD)/air-prove

air-streams: build $(BUILD)/air-verify $(BUILD)/air-cli
	$(BUILD)/air-cli "$(S6_WORK)"

# Check the inputs and directory checks of the session tests without a proof.
S12_HARNESS := test/s12/harness.h test/s12/directory.h
S12_BUILD_DEPS := $(S12_HARNESS) test/s12/entries.h test/s12/edit.h
S12_FIXTURES := test/s12/fixtures.c test/s12/plan.c
S12_FIXTURE_DEPS := $(S12_BUILD_DEPS) test/s12/plan.h test/air_case.h
$(BUILD)/s12-fixture-test: $(S12_FIXTURES) $(S12_FIXTURE_DEPS) $(AIR_CHECK) $(AIR_SUPPORT) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $(S12_FIXTURES) $(AIR_CHECK) $(AIR_SUPPORT)

.PHONY: s12-fixture-test
s12-fixture-test: $(BUILD)/s12-fixture-test
	$(BUILD)/s12-fixture-test "$(BUILD)"

# The refusal cases of the session contract. No older gate runs them.
S12_REFUSE := test/s12/refuse.c test/s12/plan.c
S12_REFUSE_DEPS := $(S12_HARNESS) test/s12/client.h test/s12/edit.h test/s12/cases.h test/s12/plan.h
$(BUILD)/s12-refuse-test: $(S12_REFUSE) $(S12_REFUSE_DEPS) $(AIR_CHECK) $(AIR_SUPPORT) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $(S12_REFUSE) $(AIR_CHECK) $(AIR_SUPPORT)

.PHONY: s12-refuse-test
s12-refuse-test: build $(BUILD)/s12-refuse-test
	$(BUILD)/s12-refuse-test "$(BUILD)"

# The cases of build --session. No older gate runs them.
$(BUILD)/s12-session-test: test/s12/session_build.c test/s12/session_cases.h $(S12_BUILD_DEPS) src/sha3.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/s12/session_build.c src/sha3.c

.PHONY: s12-session-test
s12-session-test: build $(BUILD)/test-tool $(BUILD)/test-tool2 $(BUILD)/s12-session-test
	$(BUILD)/s12-session-test "$(BUILD)"

# The domain cases D4 to D7 of the same program, and the largest number of actions:
# L8 and L9 for the slots, L6 and N05 for the rows. D4 has four real proofs, and D5,
# L6 and L8 have one each, so it takes minutes. It is not in `check`.
.PHONY: s12-domain-test
s12-domain-test: build $(BUILD)/test-tool $(BUILD)/test-tool2 $(BUILD)/s12-session-test
	$(BUILD)/s12-session-test "$(BUILD)" D4 D5 D6 D7 L6 L8 L9 N05

# The link tags and the session transcript. No older gate runs them.
$(BUILD)/s12-air-session-test: test/s12/air_session.c test/air_case.h $(AIR_BUILD) $(AIR_SUPPORT) src/keys.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR_BUILD) $(AIR_SUPPORT) src/keys.c

.PHONY: s12-air-session-test
s12-air-session-test: $(BUILD)/s12-air-session-test
	$(BUILD)/s12-air-session-test

# A session proof and its refusals. It takes minutes. No older gate runs it.
$(BUILD)/s12-air-proof-test: test/s12/air_proof.c test/air_case.h $(AIR) $(AIR_SUPPORT) src/keys.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR_BUILD) $(AIR_SUPPORT) src/keys.c

.PHONY: s12-air-proof-test
s12-air-proof-test: $(BUILD)/s12-air-proof-test
	$(BUILD)/s12-air-proof-test

# The command that checks a session, with a real proof. It takes minutes. No older gate runs it.
$(BUILD)/s12-verify-test: test/s12/verify_cli.c $(S12_HARNESS) test/s12/client.h test/air_case.h $(AIR) $(AIR_SUPPORT) src/keys.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR) $(AIR_SUPPORT) src/keys.c

.PHONY: s12-verify-test
s12-verify-test: build $(BUILD)/s12-verify-test
	$(BUILD)/s12-verify-test "$(BUILD)"

# The inventory of a session has the entries that a lookup can find. No older gate runs it.
$(BUILD)/s12-cache-list-test: test/s12/cache_list.c test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< src/cache.c src/keys.c src/stage.c src/proc.c src/fs.c src/graph.c src/sha3.c

.PHONY: s12-cache-list-test
s12-cache-list-test: $(BUILD)/s12-cache-list-test
	$(BUILD)/s12-cache-list-test "$(S6_WORK)"

# The witness and the statement of a run, without a proof. The test has the text of runproof.c.
$(BUILD)/s12-session-witness-test: test/s12/session_witness.c test/s12/directory.h test/files.h test/domain.h test/air_case.h $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -Dmain=kiln_main -o $@ $< src/main.c $(filter-out src/runproof.c,$(CORE)) -lsqlite3

.PHONY: s12-session-witness-test
s12-session-witness-test: $(BUILD)/s12-session-witness-test $(BUILD)/test-tool
	$(BUILD)/s12-session-witness-test "$(S6_WORK)"

# One real proof with the same program. It takes minutes.
.PHONY: s12-session-prove-test
s12-session-prove-test: $(BUILD)/s12-session-witness-test $(BUILD)/test-tool
	$(BUILD)/s12-session-witness-test "$(S6_WORK)" proof

# The exit of a session command and its build reply under an interrupt. No proof is made. The test has the text of runcli.c.
$(BUILD)/s12-session-exit-test: test/s12/session_exit.c test/files.h $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -Dmain=kiln_main -o $@ $< src/main.c $(filter-out src/runcli.c,$(CORE)) -lsqlite3

.PHONY: s12-session-exit-test
s12-session-exit-test: $(BUILD)/s12-session-exit-test
	$(BUILD)/s12-session-exit-test "$(S6_WORK)"

# The MCP command, with no real proof. The test has the text of command.c and runproof.c. The target check runs it.
$(BUILD)/s12-mcp-test: test/s12/mcp.c $(S12_HARNESS) $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -Dmain=kiln_main -o $@ $< src/main.c $(filter-out src/command.c src/runproof.c,$(CORE)) -lsqlite3

.PHONY: s12-mcp-test
s12-mcp-test: build $(BUILD)/s12-mcp-test
	$(BUILD)/s12-mcp-test "$(BUILD)"

# The HTTP command, with no real proof. The test has the text of command.c and runproof.c. The target check runs it.
$(BUILD)/s12-http-test: test/s12/http.c $(S12_HARNESS) $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -Dmain=kiln_main -o $@ $< src/main.c $(filter-out src/command.c src/runproof.c,$(CORE)) -lsqlite3

.PHONY: s12-http-test
s12-http-test: build $(BUILD)/s12-http-test
	$(BUILD)/s12-http-test "$(BUILD)"

# Peak memory, wall time and CPU time of one child, against children with a known cost. No proof is made. The target check
# runs it. `measure` has a lock on its own file, so do not run s12-size-test or check while a measurement uses the same program.
$(BUILD)/measure: test/s12/measure.c test/s12/measure.h Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $<

$(BUILD)/measure-test: test/s12/measure_test.c test/s12/measure.c test/s12/measure.h Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -DMEASURE_TEST -o $@ test/s12/measure_test.c test/s12/measure.c

# Test the file writer and check the session circuit sizes for 1 to 8 actions
# and the diamond of test/air_case.h. Only `prove` makes a real proof.
$(BUILD)/size-prove: test/s12/size_prove.c test/air_case.h $(AIR) $(AIR_SUPPORT) src/keys.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $< $(AIR) $(AIR_SUPPORT) src/keys.c

.PHONY: s12-size-test
s12-size-test: $(BUILD)/measure $(BUILD)/measure-test $(BUILD)/size-prove
	$(BUILD)/measure-test "$(BUILD)/measure"
	$(BUILD)/size-prove files-test "$(BUILD)"
	$(BUILD)/size-prove table

$(BUILD)/air-live: test/air_live.c test/files.h test/domain.h test/observe.h $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/air_live.c $(CORE) -lsqlite3

air-live: $(BUILD)/air-live $(BUILD)/air-verify $(BUILD)/test-tool $(BUILD)/test-tool2
	$(BUILD)/air-live "$(S6_WORK)"

# The units of the native runner, in the order of its core text.
NATIVE := sha3.c graph.c fs.c proc.c stage.c keys.c cache.c runner.c runcli.c
# emit-test starts the compiler from other folders, so it needs an absolute path.
NATIVE_TCC = $(if $(findstring /,$(TCC)),$(abspath $(TCC)),$$(command -v "$(TCC)"))

$(BUILD)/textgen: test/s10/textgen.c | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $<

$(BUILD)/native_text.h: $(BUILD)/textgen $(CORE) $(HEADERS) Makefile
	$(BUILD)/textgen src $@ $(NATIVE)

$(BUILD)/core-text.c: $(BUILD)/textgen $(CORE) $(HEADERS) Makefile
	$(BUILD)/textgen --c src $@ $(NATIVE)

$(BUILD)/native-runner-test: test/s10/runner.c test/s10/table.h $(BUILD)/core-text.c Makefile
	$(TCC) $(CFLAGS) -I $(BUILD) -o $@ $<

$(BUILD)/emit-test: test/s10/emit.c test/s10/table.h $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $<

.PHONY: native-test
native-test: build $(BUILD)/native_text.h $(BUILD)/native-runner-test $(BUILD)/emit-test
	cmp $(BUILD)/native_text.h src/native_text.h
	$(BUILD)/native-runner-test "$(S6_WORK)"
	$(BUILD)/emit-test "$(abspath $(LANGC))" "$(NATIVE_TCC)" \
	    "$(abspath $(BUILD)/core-text.c)" "$(abspath $(S6_WORK))"

.PHONY: encode-test pair-test native-runners cli-native worker-native
$(BUILD)/encode-test: test/s10/encode.c test/s10/table.h test/domain.h test/files.h $(SOURCES) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/s10/encode.c $(CORE) -lsqlite3

encode-test: $(BUILD)/encode-test
	$(BUILD)/encode-test

# The same steps in langc and in its runners, with a comparison of the trees.
$(BUILD)/pair-test: test/s10/pair.c src/fs.c src/graph.c src/sha3.c $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/s10/pair.c src/fs.c src/graph.c src/sha3.c

pair-test: build $(BUILD)/pair-test
	$(BUILD)/pair-test "$(abspath $(LANGC))" "$(NATIVE_TCC)" "$(abspath $(S6_WORK))"

# One compiled runner for each accepted graph with n <= 3 and k = 1, 2, 3.
$(BUILD)/native-runners: test/s10/graphs90.c test/graphs.c test/observe.h test/exec.h test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/s10/graphs90.c $(RUNTIME) src/model.c src/graph.c src/sha3.c

native-runners: build $(BUILD)/test-tool $(BUILD)/native-runners
	$(BUILD)/native-runners "$(abspath $(LANGC))" "$(NATIVE_TCC)" "$(abspath $(S6_WORK))"

# With S10_NATIVE, the S6 and S7 command tests start native runners.
$(BUILD)/cli-native: test/cli.c test/edits.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -DS10_NATIVE -o $@ test/cli.c $(RUNTIME) src/model.c src/graph.c src/sha3.c

cli-native: build $(BUILD)/test-tool $(BUILD)/test-tool2 $(BUILD)/cli-native
	$(BUILD)/cli-native "$(S6_WORK)" "$(TCC)"

$(BUILD)/worker-native: test/workercli.c test/exec.h test/domain.h test/files.h $(CORE) $(HEADERS) Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -DS10_NATIVE -o $@ test/workercli.c src/fs.c src/model.c src/graph.c src/sha3.c

worker-native: build $(BUILD)/test-tool $(BUILD)/worker-native $(BUILD)/before $(BUILD)/prelaunch \
               $(BUILD)/childsetup $(BUILD)/preexec
	$(BUILD)/worker-native "$(S6_WORK)" "$(NATIVE_TCC)"

$(BUILD)/native-graphs: test/graphs.c test/s10/table.h test/domain.h test/files.h $(BUILD)/core-text.c src/model.c $(HEADERS) Makefile
	$(TCC) $(CFLAGS) -DS10_NATIVE -I $(BUILD) -o $@ test/graphs.c src/model.c

s8-check: s7-check proof-test
	$(info s8 gate: ok)

s9-check: s8-check air-test air-rows air-proof air-streams air-live
	$(info s9 gate: ok)

.PHONY: s10-check s10-sweep
s10-check: s9-check native-test encode-test pair-test cli-native worker-native
	$(info s10 gate: ok)

# The 90 compiled runners take about 3 minutes and the full native table sweep
# takes about 38 minutes. The default gate does not run them.
s10-sweep: native-runners $(BUILD)/test-tool $(BUILD)/native-graphs
	$(BUILD)/native-graphs "$(S6_WORK)"

# Bytes, replies and refusals of the exports. This test starts only langc.
# A failed run leaves its folder in S6_WORK.
$(BUILD)/export-test: test/s11/export.c test/s11/strict.h Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ $<

.PHONY: export-test compdb-test s11-check s11-tools
export-test: build $(BUILD)/export-test
	work=$$(mktemp -d "$(abspath $(S6_WORK))/export.XXXXXX") && \
	    $(BUILD)/export-test "$(abspath $(LANGC))" "$(abspath test/s11)" "$$work" && \
	    rm -rf "$$work"

# One start of each entry of a compile database. No other tool is necessary.
compdb-test: build $(BUILD)/real-test
	work=$$(mktemp -d "$(abspath $(S6_WORK))/compdb.XXXXXX") && \
	    "$(abspath $(BUILD)/real-test)" "$(abspath $(LANGC))" - - - - "$$work/run" && \
	    rm -rf "$$work"

s11-check: s10-check export-test compdb-test
	$(info s11 gate: ok)

# The exports in their real build tools, against the native runner. Not each
# host has these tools, so the default gate does not run them. Give absolute
# paths. A `-` leaves a tool out. Each run leaves its folder in S6_WORK.
S11_NINJA ?= -
S11_GMAKE ?= -
S11_MAKE ?= -
S11_NIX ?= -

$(BUILD)/real-test: test/s11/real.c src/sha3.c src/sha3.h Makefile | $(BUILD)/.dir
	$(TCC) $(CFLAGS) -o $@ test/s11/real.c src/sha3.c

s11-tools: build $(BUILD)/real-test
	work=$$(mktemp -d "$(abspath $(S6_WORK))/tools.XXXXXX") && \
	    "$(abspath $(BUILD)/real-test)" "$(abspath $(LANGC))" "$(S11_NINJA)" "$(S11_GMAKE)" \
	    "$(S11_MAKE)" "$(S11_NIX)" "$$work/run"

check: s11-check s12-mcp-test s12-http-test s12-size-test

clean:
	rm -rf $(BUILD)
