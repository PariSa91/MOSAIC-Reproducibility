# Prefetcher card spec (one JSON file per prefetcher)

You are reading machine-generated C++ L1D data prefetchers. Interface (`pf_api.h`):
`pf_init()`, `pf_operate(addr, ip, cache_hit, useful_prefetch, type)` called on every load that reaches the L1D (addr = physical byte address, ip = load PC,
useful_prefetch = first demand hit on a prefetched line), `pf_fill(addr, set, way, prefetch, evicted_addr)` called when any line is written into the L1D,
and `prefetch_line(pf_addr, fill_l1)` which requests a line (fill_l1 = 1: into L1D, 0: into L2 only; returns 0 when refused; at most 8 accepted per pf_operate call).
L1D: 64 sets x 12 ways, 64-byte lines; a 4 KiB page holds 64 lines.
For each prefetcher in your batch file, read the WHOLE source and write `/home/user/workspace/repro/pf/cat/spec/<id>.json`.

Ground rules
- Describe ONLY what the code does. Names and comments in the source are claims made by the generator and are often wrong. Trust the statements, not the comments.
- If a structure is written but never influences which lines are requested, when, or to which level (or its influence is nullified, e.g. a term multiplied by 0,
  a threshold that can never be crossed, a table that is never read), list it under `inert` and set `"read_at_decision": false` for it.
- If you find an outright coding error that changes behaviour (e.g. the prefetch address is computed from the wrong variable, a confidence counter that can never
  rise, requests that always leave the page check false), put it in `bugs`.
- No praise, no adjectives of quality. Plain, exact, present tense. ASCII only in every string (no unicode arrows, no LaTeX, no backslashes, no curly braces, no dollar signs).
- Do not run experiments. Do not edit any file other than your spec files. Do not look at other people's spec files.

JSON schema (all keys required; use [] or null when empty)
{
 "id": "F017",
 "title": "<= 6 words, descriptive of the mechanism as it actually works (not the generated name if that name is misleading)",
 "family": "one of: next-line/stream | PC stride | delta correlation | offset scoring | spatial footprint | temporal/address correlation | learned selector | hybrid/classifier | feedback control only | other:<3 words>",
 "summary": "2 to 3 sentences, <= 60 words: what state it keeps, what trains it, how the lines to prefetch are chosen.",
 "novel_element": "<= 30 words: the one element furthest from the panel's nearest prior work (given in the batch file), stated as a fact about the code. If nothing differs beyond parameters, say so.",
 "inputs": ["PC", "line address", "page offset", "hit/miss", "useful-prefetch flag", "fill events", "evicted address", "prefetch_line result"]  // only those the decision logic actually uses,
 "structures": [   // 1 to 4, the state that matters, left to right in the order data flows
   {"name": "<= 3 words", "kind": "table" | "history" | "global",   // table = indexed table; history = FIFO / ring / list of past events; global = registers / counters / small fixed arrays
    "size": "e.g. 1,024 entries x 31 bits  |  64-entry ring  |  two 10-bit counters  (exact numbers from the code)",
    "index": "for kind=table: what indexes it, e.g. hash(PC), page number ; else null",
    "fields": ["<= 3 short items, e.g. 'last line', 'stride (7b)', 'conf (2b)'"],
    "update": ["1 to 3 items '<event>: <action>' each <= 12 words; events from: every load, load miss, load hit, first use of prefetched line, fill, prefetch fill, eviction, every N loads"],
    "novel": true|false,            // true for at most ONE structure: the one carrying novel_element
    "read_at_decision": true|false  // false if it cannot change what is requested
   } ],
 "decision": ["1 to 4 ordered steps, each <= 16 words: which lines are requested on a load, e.g. 'if stride repeats twice, request line + stride x 1..3', 'stop at the page boundary'"],
 "throttle": null | "<= 14 words: condition under which the prefetcher stays silent or reduces its degree",
 "degree": "<= 8 words: most requests per load and target level, e.g. 'up to 4 lines, L1D' or '2 to L1D, 2 to L2'",
 "timing_aware": true|false,   // fill latency, lateness or arrival time changes what is requested
 "uses_fill": true|false,      // pf_fill changes later decisions
 "level_choice": true|false,   // chooses between L1D and L2 fills at run time
 "pseudocode": {
    "state":   "one line, e.g. 'tab[1024]: tag, last, stride, conf (2b); int degree'",
    "operate": ["<= 18 lines: body of pf_operate"],
    "fill":    ["<= 8 lines: body of pf_fill; use ['no action'] when it is empty"]
 },
 "storage_bits": <integer total bits of prefetcher state as declared in the code, counting each field at the width the code needs, or null if not derivable>,
 "storage_note": "<= 20 words on how you counted",
 "inert": ["<= 25 words each"],
 "bugs": ["<= 25 words each"],
 "confidence": "high" | "medium" | "low"
}

Pseudocode line format (plain ASCII; a script typesets it)
- Each line is a string. Leading two-space units give indentation ("  " = one level).
- Use `<-` for assignment, `++` / `--`, `==`, `!=`, `<=`, `>=`, `and`, `or`, `not`.
- Start control lines with `if ... then`, `else if ... then`, `else`, `for ... do`, `return ...`. Do NOT write `end if` / `end for`; indentation closes blocks.
- Write a prefetch request as `prefetch(line, L1)` or `prefetch(line, L2)`.
- A trailing comment is written after ` // ` (<= 6 words).
- Identifiers: letters, digits, underscore, and [ ] ( ) . , only. Keep each line <= 78 characters.
- The pseudocode must be faithful to the code's actual behaviour (including saturation limits and constants), but abstract away C++ boilerplate.

When all files of your batch are written, validate each with `python3 /home/user/workspace/repro/pf/cat/validate_pf.py <id>` (must print OK), then send /root ONE short
message: batch number, ids done, and a list of ids for which `inert` or `bugs` is non-empty (one line each). Nothing else.

Thoroughness note (added after the first 42 cards; applies to every card): check every clamp, cap, guard, counter and array. If a clamp or cap can never bind,
a guard is always true, or a variable is written but never read, list it under `inert` in one short item. Cards with an empty `inert` list are spot-checked.
