# Interview study guide: demonstrate real understanding

The purpose of this repository is to study and extend a real systems project.
Describe your actual contribution accurately. Do not claim authorship of code
you did not write, incidents that did not occur or performance data you did not
measure. Rebuild the project, trace execution, add features and keep evidence of
your work. Generated starting code is not a substitute for understanding.

## Trace these paths in the source

| Exercise | Files and symbols | Evidence to collect |
|---|---|---|
| Enqueue a new job and reopen | `queue.cpp` Queue::enqueue, Impl::commit; `wal.cpp` Wal::append/replay | CLI IDs and recovery JSON |
| Reserve a delayed job | `queue.cpp` ready index, Queue::reserve | Before/after timestamps, stable ordering |
| Reject stale worker | Queue::ack, checked_lease | Conflict exit code 3 after lease reassignment |
| Crash after writing header | Wal::append, tests/crash_child.cpp | Exact 24 discarded bytes and unchanged earlier jobs |
| Crash after durable flush | Wal::append, Wal::replay | Existing job recovered before client response |
| Detect disk corruption | `codec.cpp` crc32, `wal.cpp` | Error and original file bytes preserved |
| Handle uncertain commit | Impl::commit and healthy | Poisoned access rejected, reopen resolves state |
| Concurrent consumers | `queue.cpp`, concurrent_workers test | No duplicate claim for a non-expired job |
| Verify an independent oracle | `tests/queue_tests.cpp` model_based | 600 seeded actions, repeated reopen comparisons |

## Questions you should be able to answer without memorizing a script

1. Why did you choose a WAL instead of rewriting a JSON database every time?
2. Where is the durability boundary? What can happen between fsync and response?
3. Why checksum the header separately from the body? What does CRC not protect?
4. How do you distinguish an incomplete record from detected corruption?
5. What would go wrong if the queue published memory state before file flush?
6. How do the primary map and scheduling indexes stay consistent?
7. Why can a sequence-based token reject an old worker but not make external
   side effects exactly once?
8. What is the failure policy when appending or applying a record throws?
9. Why does the design use both an OS-level file lock and a thread mutex?
10. Why can several workers be slower than one in this benchmark?
11. How is the reference model independent of the engine's scheduling data
    structures? What classes of bugs could the oracle miss?
12. What changes would be necessary to support compaction, a new log format,
    more than one process, and lease renewal?
13. Why are process crashes not equivalent to sudden loss of power?
14. How would you test disk-full errors or timestamp jumps without production data?

## Make the project your own

Pick one substantial extension. Write a short design note before coding, implement
the change on a branch, add positive and failure tests, measure results, then
review your own diff. Suggested first extension: lease renewal with fencing
and maximum lease horizon. It touches the state machine, transition validation,
index maintenance, CLI, replay behavior, and the independent reference model.

For a more advanced extension, design group commit with a failure-injection
harness and compare 1/2/4/8 producer threads on the same physical disk.
Document the exact environment, baseline, repetitions and observed results.
A slower result is useful engineering evidence when the cause is understood.

In an interview, explain the original design, the problem you investigated,
the change you actually implemented, its trade-offs, the failing scenario,
the tests you wrote, and what remains unverified.
