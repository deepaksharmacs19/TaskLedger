# Proposed follow-up contributions

These are open engineering tasks, not completed features or published issues.
Each should be developed and tested as an independently reviewable change.

| ID | Feature | Acceptance criteria |
|---|---|---|
| 1 | Lease renewal | Token-gated extension, expiration boundaries, replay/model tests |
| 2 | Group commit | Bounded batches, all acknowledgments after flush, failed-batch poison policy, real benchmarks |
| 3 | Compact event format | Versioned reader, backward compatibility, malformed-frame tests |
| 4 | Snapshot and compaction | Crash-safe replacement, exclusive lock coordination, interrupted compaction tests |
| 5 | Retention | Explicit terminal-job and key expiry policy, replay and dedupe behavior |
| 6 | Virtual clock | Injected clock, deterministic forward/backward-jump behavior |
| 7 | Streaming worker API | Waitable queue, shutdown/cancellation, no lock held during work |
| 8 | Bounded queue capacity | Backpressure, payload limits, concurrency and rejection tests |
| 9 | Native I/O fault injection | Short reads/writes, flush error, disk-full simulation |
| 10 | Network daemon | Framed protocol, bounds, authentication design, connection lifecycle |
| 11 | Observability | Counters, histograms, replay duration, error types without exposing payload |
| 12 | Fuzz and sanitizer CI | Structured record mutation, ASan/UBSan/TSan as applicable, reproducible seeds |
| 13 | Windows verification | Run native tests on NTFS and investigate storage errors |
| 14 | Power-failure validation | Document supported filesystem assumptions; controlled VM/device test methodology |

Start with lease renewal or I/O fault injection. Do not advertise the other
features until implemented and tested.
