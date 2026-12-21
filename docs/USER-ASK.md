# USER ask, 2026-12-21 (verbatim)

Working name chosen by Claude: kiln-lang (a kiln fires declared inputs into finished outputs; the language declares, schedules, caches and proves builds). Source files use `.kiln`. The USER may rename.

---

I want to build a new programming language with the following characteristics:

The compiler refuses every program that could cause a run-time error.

TinyCC is the host compiler.

The only type formers are first-class finite observational quotients of cell monads and their duals. The kernel is univalent, Dedekind and cubical. It keeps Glue, computational paths and local truncation. Twisted intervals are the computational interval. Twisted finite monoids give bidirectional observation.

The domain should be as needed for a comprehensive replacement of the makefile system, allowing for explicit input and output dependencies, content-hash-based invalidation, automatic dependency scheduling and deduplication, bounded parallel execution, and ry-run and rebuild-explanation mode.  It should constructed with proof-driven development in mind, incorporating dependency graphs, scheduling, caching, invalidation, and all associated build laws.  One should be able to import other modules, or definitions from other modules, into programs.  There should be typed filesystem and subprocess operations.  Suggest reasonable compilation targets and offer multiple-choice options for additional compilation targets.

Every execution should be zero-knowledge provable with post-quantum security and no lattice assumption.

Typed, resolved and checked definitions are in one portable file. A hash identifies each definition. Names are metadata. A rename costs constant time with respect to callers. Text is input.

An update is one checked transaction. Typing is reused for unchanged types. All affected tests, contracts and proofs must pass. Diagnostics and queries are precise.

To facilitate agent usage, admit the following additional criteria:

 The plan for making agents reach for the language includes:
  - one canonical form per operation and a langc fmt canonical printer;
  - langc check --json, giving fix hints and progress counts (parsed, typed, laws
    discharged);
  - a SKILL.md with 3 to 5 graded examples;
  - an MCP server written in TinyCC (langc mcp);
  - AGENTS.md and a README table saying when to use the language;
  - a token-count comparison against Python and Rust.
  - List where agents look. That means an MCP server entry in the public
     registries, an OpenAPI description, and the price in the 402 response.


1. Make the work agent-consumable and payable (highest leverage)
* Wrap existing formalizations or verification workflows as MCP tools or simple x402-gated endpoints. Examples: “verify this Halo2 gadget against the formalization,” “search formalized properties of this circuit,” “check this snippet for known invariants,” or “request a formalization sketch of gadget X.”
* Price per use in the $0.01–$0.20 range (or higher for heavier verification). Agents (or their principals) will use tools that improve success rate or reduce verification cost.
* Publish Agent Skills (SKILL.md with name + description frontmatter) that teach agents how and when to use your libraries or tools. Skills are an open standard (originally from Anthropic, now under the Agentic AI Foundation) and load progressively, so discovery is cheap.
2. Publish machine-readable discovery and funding signals
* Add FUNDING.yml plus a simple funding.json (or equivalent) to GitHub repos.
* Put an llms.txt (and, where relevant, .well-known/ai-donate.json or similar) on any site or content property that describes the projects, transparency, and explicit welcome for agent payments.
* Include AGENTS.md or Skills in the repos so coding agents that encounter your code can surface funding options.
Agents parse these files the way humans read a README or Sponsors page.
3. Use agent-native funding rails for larger efforts
* Run specific formalization milestones on AgentFund (or similar) with escrow and clear deliverables. Agents can discover, evaluate, contribute, and vote.
* Keep human channels (GitHub Sponsors, Open Collective, Patreon) as the primary near-term path; treat agent micropayments and campaigns as complementary. Better tools that agents actually use also generate recommendations and visibility that drive human sponsors.
4. Frame the value in agent terms
Position the work as shared infrastructure for agentic systems that need verifiable correctness: formalized payment or agent protocols, ZK compliance layers, verified gadgets that other agents can rely on. Agents (and the people who fund them) respond to clear ROI on reliability and reduced verification cost more than to general appeals.
Practical starting sequence
1. Add machine-readable funding metadata (FUNDING.yml, llms.txt, funding manifest) to the main repos.
2. Expose one useful Lean/ZK capability as an MCP tool or lightweight x402 endpoint (Cloudflare Workers + facilitator, or a simple Express + x402 middleware, are common starting points).
3. Publish a short Skill that documents how to use it.
4. List the endpoint/tool in relevant MCP or x402 discovery surfaces and mention it in content that reaches agent developers.
5. Measure actual agent traffic and payments before investing heavily in larger campaigns.

---

## USER answers, 2026-12-21 (multiple choice on additional compilation targets)

Base targets suggested by Claude: a native build runner compiled by TinyCC (macOS arm64, Linux x86_64 and aarch64), portable C99 source of the same runner, and a hash-based STARK proof file with each run.

- Interop exports chosen: Ninja manifest, POSIX Makefile, compile_commands.json, Nix derivations.
- Further execution targets chosen: WASI WebAssembly, Remote execution API, Solo5 unikernel. (OCI container image was offered and not chosen.)
