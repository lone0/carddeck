# TUI AI agent evaluation on Loongson 2F

This is the initial evaluation for `carddeck/tui-agent-evaluation`.

## Test basis

The target is a Malta guest running QEMU with `-cpu Loongson-2F`. The CPU
model is strict MIPS III plus the Loongson 2F extensions; it is not a generic
MIPS64 target. The CardDeck target also contains `mips64r1-emu`, a kernel
module that traps and emulates a limited set of missing MIPS64r1 user
instructions (`mul`, `madd*`, `msub*`, `clz*`, `pref`, and `prefx`).

The reference agent image used for this evaluation is the host-local
Loongson 2F lab at `/mnt/storage/loongson-zero/loongson2f`. It is separate
from CardDeck and is used only as an external runner/reference guest.

Evaluation levels:

1. **Process compatibility:** the candidate starts and prints help/version.
2. **LLM protocol:** it can talk to an OpenAI-compatible endpoint and stream a
   response.
3. **Agent loop:** it can execute a read or shell tool and return the result to
   the model.
4. **TUI:** it renders, accepts input, and exposes the required mouse and
   clipboard behavior.

The mock endpoint validates protocol and tool-loop behavior; it does not
measure the quality of answers from a real model.

## Results

| Candidate | 2F result | LLM/tool result | TUI/input result | Decision |
| --- | --- | --- | --- | --- |
| **Zero 0.16.0** | Pass. Static MIPS-III Go ELF; no source changes. | Pass. Streaming response, `read_file`, `bash`, approval flow, and bubblewrap sandbox were exercised. | Pass in the TUI log. Bubble Tea application mouse reporting and OSC 52 clipboard support are present; physical mouse and terminal OSC 52 still need a real terminal test. | **Primary candidate** |
| **zot 0.5.16** | Pass. Static MIPS-III Go ELF; no source changes. | Pass. `-p`, JSON, and stream modes completed; `read` and `bash` returned tool results to the model. | Pass for TUI rendering and streaming. Mouse reporting is intentionally disabled so the terminal owns selection and scrolling; clipboard read needs `wl-paste`, `xclip`, or `xsel`, while OSC 52 is available for writes. | **Fallback / automation candidate** |
| **pi** | Fail before application evaluation. Node.js >= 22.19 is required, and the available Node toolchain has no supported MIPS target. | Not reachable. | Not reachable. | Reject |
| **OpenCode / Codex / Zerostack Rust path** | Fail at the runtime/toolchain boundary. MIPS `std` is not available as a normal prebuilt target; the tested nightly `build-std` and static paths were not reliable on 2F. | Not reachable. | Not reachable. | Reject |
| **aider** | Python can be supplied separately, but the candidate does not satisfy the required interaction model. Its claimed mouse option was not present in the inspected source. | Model/tool behavior was not the blocker. | No application mouse support; it would depend on terminal-native selection and therefore does not meet the requirement. | Reject |
| **Ante** | Not evaluated as a runnable open-source target: its core is not open source. | Not applicable. | Not applicable. | Reject |
| **fx** | Not evaluated as a portable 2F target. The embedded UI is outside the intended text-card model. | Not applicable. | Not applicable. | Reject |
| **Grok Build** | Not evaluated as a portable 2F target. Its size and stale dependency/UI assumptions are unsuitable for this image. | Not applicable. | Not applicable. | Reject |
| **hax** | Kept as a C-language reserve option. No complete 2F build and LLM-loop result is available yet. | Not evaluated. | Not evaluated. | Reserve only |

## What MIPS64r1 emulation changes

The emulator is useful for a candidate or helper compiled for MIPS64r1 that
uses the small instruction set listed above. It does not make an unsupported
runtime portable: it cannot supply Node.js, Rust's missing MIPS standard
library, or arbitrary MIPS64r2/r6 instructions. It also adds a trap-and-emulate
cost to every emulated instruction.

Zero and zot are the better fit partly because their static Go binaries are
already compiled for the Loongson 2F/MIPS-III level. They run without relying
on the emulator for their main execution path. The emulator remains useful for
compatibility probes and for separately compiled MIPS64r1 helper programs.

## LLM suitability

**Zero** is the best interactive CardDeck agent: it has the most complete
approval, tool, and sandbox loop, and its application-level mouse handling
matches the original CardDeck requirement. Its non-interactive shell tools
need the explicit high-auto setting; otherwise approval is correctly required.

**zot** is the best constrained/automation agent: its JSON and streaming
interfaces are clean, its single static binary is smaller, and it avoids
capturing mouse events. It is preferable when terminal-native selection is
more important than in-app mouse gestures.

Neither result demonstrates model intelligence by itself. A real LLM
evaluation still needs a reachable OpenAI-compatible endpoint and a fixed
task suite measuring tool-call correctness, recovery from command failures,
latency, token usage, and behavior under approval/sandbox denial.

## Next test gate

Before integrating an agent as a CardDeck card, run the same task suite on a
CardDeck image with the emulator module enabled:

- launch and resume as a persisted card;
- stream a response through the real network path;
- perform `read`, a denied shell command, and an approved shell command;
- verify clipboard copy/paste and mouse behavior on a physical terminal;
- record emulator counters from `/proc/mips64r1_emu` and compare wall time.

