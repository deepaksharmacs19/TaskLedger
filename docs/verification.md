# Verification record

## Build

Executed in the development container using GNU C++ 14.2.0, CMake, Ninja,
C++20, Release build, Python 3.13.5. Environment: `Linux-6.18.64-x86_64-with-glibc2.41`.
Configuration and compilation completed successfully (13 Ninja build steps).

Commands:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure -V
./build/tl_bench 1000
```

## Actual test results

Both CTest suites passed. Twelve C++ contract cases and six Python subprocess
cases passed (18 named cases). The C++ reference-model test executes 600
deterministically seeded actions, comparing state and reopening periodically.

Selected actual output:

```
1: PASS lifecycle
1: PASS expiration_dead_letter
1: PASS ordering
1: PASS replay
1: PASS validation
1: PASS codec_contract
1: PASS torn_header
1: PASS corruption_fails_closed
1: PASS poison_and_reopen
1: PASS concurrent_workers
1: PASS model_based_600_actions
1: PASS exclusive_owner
1: 12/12 test cases passed
2: test_complete_unsynced_process_crash (__main__.ProcessRecovery.test_complete_unsynced_process_crash) ... ok
2: test_corrupt_header_preserved (__main__.ProcessRecovery.test_corrupt_header_preserved) ... ok
2: test_lease_after_process_exit (__main__.ProcessRecovery.test_lease_after_process_exit) ... ok
2: test_process_lock_and_release (__main__.ProcessRecovery.test_process_lock_and_release) ... ok
2: test_synced_record_survives_before_ack (__main__.ProcessRecovery.test_synced_record_survives_before_ack) ... ok
2: test_torn_record_after_header (__main__.ProcessRecovery.test_torn_record_after_header) ... ok
2: Ran 6 tests in 0.089s
[0;32m100% tests passed[0;0m, 0 tests failed[0;0m out of 2
```

CTest total time: 4.24 seconds. A Python environment startup hook emitted an
unrelated spreadsheet-runtime warning; the six unittest cases and both CTest
suites still completed successfully.

## Actual benchmark results

The benchmark enqueued 1,000 jobs sequentially for each worker count and then
timed concurrent reserve/ack pairs on the same owning queue instance. Every
mutation flushed the WAL. A fresh temporary WAL was created per configuration.
No external job work, networking or simulated sleep is included.

```csv
workers,jobs,enqueue_ms,process_ms,jobs_per_second,p95_claim_ack_ms,replay_ms,wal_bytes
1,1000,248.059,452.763,2208.660,0.625,4.739,311000
2,1000,231.740,629.475,1588.626,1.717,9.351,311000
4,1000,662.647,497.837,2008.690,0.678,4.798,311000
8,1000,190.447,474.279,2108.465,3.257,4.877,311000
```

Full output: `benchmarks/results-linux.csv`.

This is one run per worker count on the container filesystem; do not generalize
to real SSD/HDD performance or another machine. The lower multi-worker throughput
is consistent with serialization and lock contention, not proof of a single
root cause. The benchmark does not measure group commit, distributed processing,
or application workload speedup. Repeat on your target filesystem and compare
multiple independent runs before drawing performance conclusions.

## Pending validation

- Native Windows build/test run and GitHub CI execution.
- Filesystem/device power-loss durability and actual disk-full behavior.
- Long-running fuzzing, sanitizers, production-scale performance and security review.
- Human review of the implementation and user-authored follow-up contributions.

No physical power-loss, production deployment or production throughput claims
are made.
