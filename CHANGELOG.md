# Changelog

## Unreleased — 2.0

- Replace manager-actor pooling with a world subsystem and registered pool definitions. Lease handles include a world epoch and acquisition generation.
- Configure retention, admission, placement, and lifecycle through profiles. Add bounded prewarm, batch operations, lifetime expiration, and idle retirement.
- Expose Blueprint acquire, resolve, release, preload, prewarm, and stats. Acquire returns a structured outcome and an opaque lease.
- Include versioned network lifetimes, AI and Niagara adapters, an editor inspector, and cooked benchmarks as modules of the ActorPool plugin.
- Add uncooked automation and a Win64 verifier that creates a temporary host. Verify cooked editor and test-module exclusion and record the exact UE 5.7.4 runtime and backend configurations.

### Breaking changes

- Replace pointer-only return with lease release and migrate Blueprint assets using the [1.x migration procedure](Documentation/Migration.md).
- Replace replicated pool membership lists with world-local bookkeeping. The core accepts non-replicated Local and ServerOnly actors.
- Target Unreal Engine 5.7 and C++20. The verified build and networking matrix is a release deliverable.

## 1.x

The original runtime used Blueprintable `AAbstractActorPool` actors and the `IPoolable` lifecycle interface. The migration guide records their replacement APIs.
