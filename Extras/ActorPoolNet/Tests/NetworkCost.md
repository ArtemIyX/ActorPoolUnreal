# Generic replication network cost

Build a temporary ActorPoolNet fixture, then point the runner at its generated project. The test game mode belongs to the uncooked test module. The runner launches a dedicated-mode Editor server and one real loopback client for each case.

```powershell
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot $EngineRoot `
    -Companion ActorPoolNet -OutputRoot (Join-Path $env:TEMP 'APCost') `
    -SkipAutomation -KeepFixture

.\Extras\ActorPoolNet\Tests\Run-ActorPoolNetCost.ps1 -EngineRoot $EngineRoot `
    -Project $FixtureProject -Repetitions 3 -BasePort 19215
```

Set `$FixtureProject` to the generated `.uproject` reported by the verification script. Choose unused loopback ports. Keep the runner's evidence directory and remove the generated host once all peers have stopped.

Each case runs 16 actor lifetimes with the same transforms, one visible phase and one inactive phase per lifetime, and a minimum 125 ms between phase changes. The observer verifies each step before acknowledging it. Measurement starts after connection setup and warm pool creation and ends after the final inactive acknowledgement and its send window. The fixture accepts one stable connection and fails on reconnect, disconnect, unexpected presentation, incomplete acknowledgement, or missing counter deltas.

- **Native** spawns and destroys an always-relevant, root-only actor. The remote observer verifies the spawn transform and eventual actor destruction.
- **Pooled** warms one always-relevant replicated actor under the awake Generic adapter. The remote observer checks the transform, presentation and incarnation, then verifies a retained hidden replica after release.
- **Server-only** warms one root-only non-replicated actor. The remote observer verifies zero fixture replicas and instantiates a local proxy from the shared control schedule during each active interval. The local proxy is a synthetic visibility control. It does not consume any independent gameplay payload or spawn message.

`summary.csv` contains per-case server-side connection byte and packet deltas, elapsed time, maximum acknowledgement latency and summed observer counts. Each `cost.steps.csv` records server game-thread lifecycle operation time in microseconds. The connection totals include identical one-request/one-ack observation RPC counts, background connection traffic, and engine packet accounting. They do not measure transport headers outside the engine counters or isolate actor-channel bytes. The lifecycle timer excludes replication dispatch and client work.

Generic replication, NullRHI, loopback and no packet simulation keep the experiment narrow and repeatable. Production bandwidth, network impairment, and packaged dedicated-server behavior require separate measurements.

## Win64 reference

UE 5.7.4 changelist 51494982, Win64 Development Editor, Ryzen 9 9950X3D, Windows 11 build 26300.9974. Nine dedicated-mode server and client pairs completed 144 lifetimes and acknowledged all 288 transitions. The server measured 4.129–4.306 seconds per case. Connection ranges cover three independent cases per mode. Lifecycle percentiles use nearest rank over 96 acquire/spawn and release/destroy operations per mode.

| Mode | Outbound bytes per case | Outbound packets per case | Lifecycle p50 | Lifecycle p95 |
| --- | ---: | ---: | ---: | ---: |
| Native spawn/destroy | 7,583–7,784 | 162–167 | 94.1 µs | 129.1 µs |
| Warm awake pooled | 9,102 | 166 | 21.3 µs | 31.0 µs |
| Server-only with local fixture proxy | 7,148–7,262 | 163–166 | 12.9 µs | 18.2 µs |

Warm awake pooling lowered lifecycle time and used more outbound bytes in this fixture. Each pooled case verified 16 retained inactive replicas. The server-only cases verified zero actor replicas and 16 local fixture proxy observations. [Per-case reference data](NetworkCost-Win64.csv)
