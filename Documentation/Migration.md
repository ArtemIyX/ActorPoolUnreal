# Migrate from ActorPool 1.x

ActorPool 2.0 changes the ownership model and the Blueprint API. Migrate on a project branch with access to the 1.x implementation and the original assets. Open and resave the migrated assets in the target UE 5.7 project.

| 1.x API or asset | 2.0 migration |
| --- | --- |
| Placed or spawned `AAbstractActorPool` (`/Script/ActorPool.AbstractActorPool`) | Register a pool definition or profile on `UActorPoolSubsystem` for the owning world. Store its pool ID. |
| `GetActorFromPool()` | Use `Acquire(Id, Params)` or **Acquire Pooled Actor**. Handle errors and store the returned lease. |
| `ReturnActor(AActor*)` or `IPoolable::RequestReturn()` | Carry the acquired handle through the caller and any delayed work. Return using `Release(Handle, Reason)`. |
| `MakeActor()` | Declare the actor class on the profile. Move one-time callback work into **On Pool Created** or an appropriate native adapter. |
| `InitializePool()`, `bInitializePool`, `PoolSize` | Register explicitly, set prewarm and retention in the profile, and prewarm at a controlled loading or gameplay point. |
| `ActivatePoolActor(AAbstractActorPool*)` | Use **Prepare for Acquire** for gated per-use initialization and **On Pool Acquired** for post-activation notification. |
| `DeActivePoolActor()` | Use **Reset for Release** to remove state owned by the lease. |
| `GetPoolNum()` and `GetActiveNum()` | Read `GetStats(Id).Free` and `GetStats(Id).Active`, or **Get Pool Stats**. |
| `bSpawnOnClient`, replicated `Pool` and `Active` | Choose independent Local pools or authoritative ServerOnly actors. Migrate replicated gameplay actors through a qualified replication integration. |

1. Inventory Blueprint subclasses, placed manager instances, overrides and references to `/Script/ActorPool.Poolable`. Include latent actions and interfaces that forward pointers for later return.
2. Replace manager instances and convert pool data to profiles. Move lease-specific logic out of `BeginPlay` and into the new acquisition path.
3. Rewire acquire nodes and handle failures, especially when prewarm is still filling or the pool reaches capacity. Compile and resave the affected Blueprints and maps after replacing incompatible nodes.
4. Replace delayed raw actor references with handles. A reused physical pointer can identify a newer logical lifetime. Resolving a lease or rejecting a stale release preserves that distinction.
5. Verify behavior during streaming removal, travel, teardown, repeated reuse, and exhaustion. Compare pooled and native workloads with equivalent initialization, interaction and cleanup.

## Rockbelt checkout inventory

The local Rockbelt checkout at `7d682336` contains the ActorPool submodule and no project content packages. The inventory searched the project target, source and configuration, and 553 sibling-plugin source, configuration, descriptor, and script files. It found no legacy class, interface, acquire call, or module-dependency references. No `Content` tree appears in the parent repository's local refs.

The three materialized ActorPool packages in the checkout are the 2.0 examples. Their package data references the current poolable interface and profile. The checkout contains no generated asset registry for the parent project. The 1.x baseline at `f74efd1` has no plugin content tree. No local 1.x assets required conversion or resaving. The inventory covers materialized files and local history. Assets in unavailable LFS objects, ignored paths, or remote-only history still need inspection if they are used by a consuming project.

For Blueprint and C++ call sequences, see the [quick start](QuickStart.md). For cancellation and callback rules, use the [lifecycle contract](Lifecycle.md).
