# Architecture and correctness contract

## 1. Component boundaries

`Queue` owns an implementation object (Pimpl), mutex, WAL, primary job map,
idempotency hash map and ordered scheduling indexes. `Wal` knows the binary
frame and replay protocol; `NativeFile` owns the OS resource; `codec` owns
endianness, lengths, checksums and body validation. No external operation is
executed by the engine. The CLI is an adapter, not the queue implementation.

All public queue calls lock the same mutex, including reads. The lock is held
through the durable write. This is conservative: a successful mutation is
visible to subsequent readers only after the file flush succeeds. The system
does not advertise lock-free execution or concurrent disk writes. Clients should
execute the job outside this lock, then acknowledge it.

## 2. Job state machine

```
enqueue -> READY --reserve, attempts += 1--> LEASED
              ^                                |  |
              | fail / expire, attempts < max |  +--ack--> SUCCEEDED
              +--------------------------------+
                                               |
                                               +--fail / expire, exhausted--> DEAD
```

State transitions are validated both on write and on recovery. Terminal states
cannot transition. New job IDs equal the enqueue record sequence; lease tokens
equal the reservation record sequence. Sequence numbers increase by one per
record (IDs therefore need not be consecutive). Each new reservation gets a
different token. `ack` and `fail` reject wrong tokens or expired deadlines.

Invariants:

1. Each job has exactly one primary entry.
2. A ready job appears exactly once in the ready index and never the leased
   index. The analogous invariant holds for leased jobs.
3. Terminal jobs are in neither scheduling index.
4. Nonempty idempotency keys uniquely map to existing jobs and are never removed.
5. The payload, key and maximum attempts never change for an existing job.
6. Attempts increment only on reservation and cannot exceed the configured cap.
7. A ready job has attempts remaining; a dead job has exhausted attempts.
8. Non-leased jobs have no active token, worker or lease deadline.

`reserve` first reaps expired leases (one durable mutation per lease), then
selects the earliest eligible ready job, breaking ties by increasing job ID.
If a crash interrupts reaping, the next owner resumes it lazily. A multi-lease
reap is not an all-or-nothing transaction.

Idempotency is about submission, not execution: a repeated nonempty key with
matching payload and attempt cap returns the original job ID. A different
availability time is ignored. A key reused for different data is rejected.
The key remains reserved even after success/dead-letter.

## 3. WAL framing and storage format

All integers use little-endian byte order, independent of native struct padding.
Each frame is 24 bytes of header followed by a variable-length body.

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 4 | Magic / format version, `0x31474c54` (`TLG1`) |
| 4 | 4 | Body length, bounded to 2 MiB |
| 8 | 8 | Strictly increasing record sequence, starting at 1 |
| 16 | 4 | CRC32 of the body |
| 20 | 4 | CRC32 of the first 20 header bytes |

The body stores a complete job state: ID (u64), state/attempts/max_attempts
(u32 each), availability and lease deadline (signed 64-bit time represented as
bits), token (u64), followed by four length-prefixed byte strings: key, payload,
worker, last_error. Each string starts with a u32 length. Payload max is 1 MiB;
each other string max is 4096 bytes. The decoder checks lengths before accessing
memory, rejects trailing bytes, checks valid state and enforces state invariants.
CRC32 uses the standard reflected polynomial `0xedb88320`.

Why full job snapshots per event? Replay has a simple transition contract and
each entry is self-contained. The cost is write amplification for large payloads.
A later log format can encode compact transitions, but must preserve backward
compatibility and replay validation.

## 4. Commit protocol

Under the queue mutex:

1. Validate the desired transition.
2. Encode the job and next sequence.
3. Append header, then body; handle short writes and interrupted POSIX calls.
4. Flush (`fsync` / `FlushFileBuffers`).
5. Apply the new state and indexes in memory.
6. Return to the client.

A flush is the durability boundary, subject to storage guarantees. In-memory
application after a successful flush can still fail (for example allocation
failure). If append or apply throws, mark the instance poisoned, reject further
reads/writes, and require close/reopen. It would be unsafe to blindly retry an
uncertain write in the same instance. On reopening, replay establishes the
actual durable state; enqueue callers can safely reconcile by idempotency key.

The POSIX path uses `open`, `flock`, `fstat`, `pread`, `lseek`, `write`,
`ftruncate`, `fsync` and `close`; the parent directory is also synced on open.
The Windows path uses `CreateFileW` with no sharing, `GetFileSizeEx`,
`SetFilePointerEx`, `ReadFile`, `WriteFile`, `SetEndOfFile`, `FlushFileBuffers`
and `CloseHandle`. RAII closes descriptors/handles even during exception paths.
POSIX file locking is advisory; arbitrary external tools can ignore it.

## 5. Recovery decision table

| Observed condition | Behavior |
|---|---|
| Clean EOF after valid frames | Replay all, sync, serve |
| Fewer than 24 final bytes | Truncate incomplete header |
| Valid complete header, missing body bytes | Truncate incomplete final frame |
| Invalid magic/header CRC/length/sequence | Throw corruption error; retain file |
| Complete body with mismatched CRC | Throw corruption error; retain file |
| Valid CRC but invalid job or transition | Throw corruption error; retain file |
| Read/truncate/sync error | Refuse to open |

Valid frame replay reconstructs primary and secondary indexes in log order.
A final complete record that survived process termination before flush can be
replayed; the engine flushes the surviving log before serving. Such an
unacknowledged operation has an ambiguous outcome to its original client.
A record fully flushed before process termination must be recovered on storage
that honors flushes. Crash tests terminate a process at known boundaries;
they cannot validate physical power-loss durability.

Tail recovery assumes no external truncation or replacement and a trustworthy
filesystem. A CRC collision or a valid maliciously crafted frame is not ruled out.

## 6. Complexity and resource use

Let J be retained jobs, R ready jobs, L leased jobs, N WAL records and P body
bytes. Primary job and scheduling index lookup/update are O(log J), O(log R)
or O(log L); key lookup is average O(1) with a hash map. Each mutation copies a
job and performs O(P) encoding/checksum and one flush. Reaping k expired leases
requires k committed transitions, each with index work and a flush. `list` is
O(J) plus copying payload bytes. Replay processes N records, validates every
body and builds indexes with O(log J) work per record. Storage grows with the
sum of frame sizes; memory grows with retained jobs and payload sizes.

## 7. Concurrency and delivery semantics

The serialized lock avoids races between claim, expiration, retry and ack.
A lease token prevents an old worker from acknowledging a newer attempt.
It does not stop that worker from performing a late external side effect.
The processing guarantee is at-least-once for jobs retried before their attempt
cap (not guaranteed successful delivery). There is no atomic transaction with
an external service. Use downstream idempotency keys, an outbox pattern or a
resource that enforces fencing for stronger application guarantees.

Caller-supplied timestamps must use a consistent, nondecreasing wall-clock
policy. Clock rollback can delay expiration; clock jumps can expire jobs early.
Production designs commonly combine wall-clock persisted deadlines with
monotonic intervals while a process is alive. This prototype does not do so.

## 8. Next architecture step

Before adding a network API, separate durable mutation batching from request
execution and define the acknowledgement contract. Group commit can improve
throughput but all requests in a batch must wait for successful flush; a failed
batch must be treated as uncertain until replay. A snapshot/compaction protocol
must coordinate atomic replacement, directory sync, format version and a
separate lifetime lock file. These are intentionally not claimed as implemented.
