# The Sender to Composer bus

Code: `core/include/cuboid/Bus.h` (interface), `core/src/bus/Region*` (shared memory object; `RegionWin.cpp` on Windows), `core/src/bus/Bus.cpp` (audio).

## Memory layout (version 1)

One region per session, 194 MB of address space, sparse. A slot in use costs 1.5 MB; an unused one nothing.

- Header, 16 KB (8 KB on Windows): magic and version, random region id, `closing`, 256 member processes. These fields never change
  between versions, so that any build can judge and retire any region. Then the `mirror` flag.
- 128 slots. Each has an owner word (pid, hash of the process start time, generation), source info (seqlock),
  4096 records of 128 bytes and a ring of 2^18 float samples (5.4 s at 48 kHz, 2.7 s at 96 kHz).

All-zero memory is the valid initial state, so nobody has to be "the creator". Change the layout: raise `kVersion`.

## Backends

On Windows there is one backend, a named section `Local\cuboid-<hash of session>`. It disappears with its last user, so
`closing` and the clean-up below do not apply. Its whole size counts towards the commit limit, but not as used memory.
The rest of this section is about macOS and Linux.

POSIX shm `/cuboid-<hash of uid and session>`, and a sparse file with the same content in
`~/Library/Caches/cuboid-<uid>/`, on Linux `~/.cache/cuboid-<uid>/` (or the temp directory). A process opens both if it can.

- Audio goes through shm. The file stays practically empty.
- A process that may not use shm sets `mirror` in the file, and all writers then publish to both.
- A reader looks in shm first, then in the file. Slot numbers are the same in both.
- A process limited to shm and another limited to the file cannot meet. Neither can detect that.

Everything is mode 0600. The last one out removes both. After a crash they stay until the session is opened and
closed again. `CUBOID_BUS_BACKEND=shm` or `=file` restricts a process to one, for support.

## Timing model

A writer appends to its own stream. Each `publish()` adds a record: stream position, timeline position, object state at
the start and the end. Records whose timeline is unbroken form a run. A reader asks for a timeline range and the
bus finds it in the runs:

- Each reader takes a stream sample at most once and never goes back in the stream. This is what separates
  passes: after a loop, a seek or a second render, only audio published after what was already read counts.
- At the end of a run the next run is preferred (loops shorter than the lead stay in order), otherwise the newest
  one with that position (seek).
- When a reader sees the transport stop, everything rendered ahead before that is void.
- Positions up to 2 samples off the expected one count as continuous, because some hosts round them.
- A range is all or nothing: `Missing` means the whole block is silence.
- `begin` is the state at the first sample, `end` the state one past the last, which is `begin` of the next block.

Stopped (`playing=false`): a FIFO that starts max(reader block, writer block) behind the newest sample. If threads run
unevenly it gains one block of delay; if it holds more than 4 blocks it jumps to the newest.

Payloads are relaxed atomics inside a seqlock (reserve, fence, write, publish head). The reader checks the reservation
after copying, so overwritten audio is reported as `Missing`, never returned.

## Known limits

- The bus does not hold a fast writer back. More than 5.4 s (48 kHz) ahead of the reader, audio is lost.
- If the host runs the Composer before a Sender in the same cycle, every block is `Missing`. The cure is in the Composer:
  read at `timeline - L` and report L as latency.
- If the host renders a track again ahead of the play position (after an edit), the reader finishes the old run first.
- A sender that is alive but no longer processed costs the full `wait` for each block. Callers should give up on such a slot.
- `isLive()` does no system calls, so a crashed sender looks live until someone calls `source()` or joins.
- Where the sandbox hides start times, a recycled pid can keep a slot until that process ends.
- One reader object serves one audio thread at a time.
- Windows: programs run as administrator and normal ones may not be able to share a session.
