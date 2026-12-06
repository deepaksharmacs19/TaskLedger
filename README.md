# TaskLedger

A C++20 embedded durable job-processing engine. TaskLedger is a systems
engineering project, not a web CRUD demo. It implements a persistent state
machine, indexed scheduling, concurrent clients, lease fencing, bounded retries,
idempotent submission and crash recovery using a checksummed write-ahead log
(WAL). It uses only the C++ standard library and native operating-system file APIs.

**Status:** working v0.1 prototype. Linux/GCC build, 12 C++ contract cases, six
subprocess tests and a local benchmark have been executed successfully. Windows
support is implemented but was not executed in the development environment.
See `docs/verification.md` for the recorded evidence and limitations.

## Quick start (Windows PowerShell)

Install Git, CMake 3.20+, Python 3 (for subprocess tests), and Visual Studio 2022
Build Tools with the Desktop development with C++ workload and Windows SDK.
Run from the extracted project directory:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

For the Visual Studio multi-configuration generator:

```powershell
$exe = ".\build\Release\tl.exe"
$wal = ".\demo.wal"
& $exe $wal enqueue "generate monthly report" report-001 0 3
$job = (& $exe $wal reserve worker-A 1000 5000 | ConvertFrom-Json)
$job
& $exe $wal ack $job.id $job.token 1001
& $exe $wal list
& $exe $wal recovery
.\build\Release\tl_bench.exe 1000
```

These times are controlled demonstration timestamps in Unix milliseconds.
Use a fresh `demo.wal` to repeat the example. Do not delete or modify a live WAL.

For Linux (GCC/Clang with C++20 support):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/tl demo.wal enqueue "generate report" report-001 0 3
./build/tl demo.wal reserve worker-A 1000 5000
./build/tl demo.wal list
./build/tl_bench 1000
```

The reserve response contains `id` and `token`; pass both to `ack` or `fail`.
Python is optional for building the library, but required for the process-crash
test suite. Ensure CMake finds it and reports both CTest suites.

## What is implemented

| Subsystem | Implementation |
|---|---|
| Storage | Versioned binary WAL, bounded little-endian records, CRC32 header and body |
| Durability | POSIX fsync / Windows FlushFileBuffers before exposing a mutation |
| Process ownership | POSIX flock; exclusive Windows file sharing |
| Scheduler | Ordered ready index `(available_at, id)` and leased index `(lease_until, id)` |
| Concurrency | Thread-safe API with a serialized mutation/commit path |
| Delivery | At-least-once processing; increasing fencing tokens for reservations |
| Reliability | Retry delay, attempt cap, dead-letter state, lazy expiry/reaping |
| Submission | Persistent idempotency keys; conflicting payload reuse rejected |
| Recovery | Replay valid records; discard only incomplete final frames; fail closed on detected corruption |
| Fault handling | Poison engine on uncertain storage/publication failure; reopen and replay |
| Observability | JSON CLI, replay statistics, CSV throughput/latency/replay benchmark |
| Testing | Lifecycle, boundary validation, codec, concurrency, reference model, real child-process termination |
| Build | CMake, standard library only, proposed Linux and Windows CI matrix |

## CLI contract

`tl WAL COMMAND [arguments]`

| Command | Arguments |
|---|---|
| enqueue | PAYLOAD KEY-or-`-` AVAILABLE_MS-or-`now` MAX_ATTEMPTS |
| reserve | WORKER NOW_MS-or-`now` LEASE_MS |
| ack | ID TOKEN NOW_MS-or-`now` |
| fail | ID TOKEN NOW_MS-or-`now` RETRY_DELAY_MS REASON |
| reap | NOW_MS-or-`now` |
| get | ID |
| list | none |
| recovery | none |

Successful commands emit JSON. Exit codes: 0 success (including no ready job),
1 storage/validation/runtime error, 2 incorrect command shape, 3 state conflict.
CLI is intended for UTF-8 text on POSIX and ASCII text/paths for the initial
Windows CLI; the library can store binary payloads. `now` uses the system clock.
A process owns the WAL for the duration of the command. An embedded application
can maintain a long-lived Queue instance and share it across its worker threads.

## C++ client

```cpp
#include <taskledger/queue.hpp>

int main() {
    tl::Queue queue("jobs.wal");
    auto id = queue.enqueue("report:2026-12", "report-dec", 0, 3);
    if (auto job = queue.reserve("worker-1", 1000, 5000)) {
        // Perform work outside the queue's internal lock.
        queue.ack(job->id, job->token, 1001);
    }
    return queue.get(id)->state == tl::State::succeeded ? 0 : 1;
}
```

Do not treat this sample as exactly-once processing. If a worker performs an
external side effect and dies before acknowledgement, the job may be delivered
again. External effects must be independently idempotent.

## Repository map

```
include/taskledger/queue.hpp    public C++ API
src/native_file.*              native durable file I/O, exclusive ownership
src/codec.*                    binary encoding, validation, CRC32
src/wal.*                      framed log append and recovery
src/queue.cpp                  indexes, job state machine, commit boundary
src/cli.cpp                    JSON command-line client
tests/queue_tests.cpp          C++ contracts and deterministic reference oracle
tests/crash_child.cpp          child-process fault injection
tests/process_tests.py         independent subprocess/CLI recovery tests
benchmarks/queue_bench.cpp      measured durable workload
docs/architecture.md           invariants, storage format, failure analysis
docs/verification.md           actual test and benchmark evidence
docs/interview-study.md        code-tracing exercises and design questions
docs/roadmap.md                further engineering tasks
.github/workflows/ci.yml       CI configuration (not yet run on GitHub)
```

## Scope and limitations

- Use a fresh WAL when starting this version. Logs with a different format magic
  are rejected; no legacy-log migration utility is included.

- Embedded engine with one owning process, not a distributed service or network
  broker. Concurrent worker threads share one instance.
- No exactly-once guarantee, lease renewal, authentication, replication, remote
  API, snapshots, compaction, retention or encryption. WAL and terminal jobs grow.
- Each mutation synchronously flushes one record; throughput is limited by
  storage latency and the single writer lock.
- Expiration is lazy, using caller-supplied time. Clock jumps and incorrect
  caller timestamps can affect leases; use a consistent clock policy.
- Crash tests are process termination tests, not physical power-loss tests.
  Durability depends on the filesystem/device honoring flushes. Do not use a
  network filesystem or externally rename/truncate a live WAL.
- Complete invalid records are rejected rather than silently repaired. CRC is
  not cryptographic authentication. Untrusted WAL contents must not be accepted
  as an integrity guarantee.
- No log compaction: startup replay cost increases with the log. The original
  full job payload is repeated in each mutation.
- Windows CI and physical storage failure tests are still pending.

Read the architecture notes and reproduce the tests before presenting any claims
about performance or ownership. The project is a basis for real engineering work;
the interview study guide includes changes you can implement and verify yourself.
