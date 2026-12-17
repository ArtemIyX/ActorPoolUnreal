# ActorPoolNet

Experimental UE 5.7 runtime module implementing authoritative actor pool lifetimes with awake and opt-in dormant profiles. Enable ActorPool and add `ActorPoolNet` as a C++ module dependency when using its API.

## Register a class

1. Derive a gameplay class from `APooledReplicatedActor`. Keep construction and BeginPlay inert. Treat replicated clients as presentation-only and keep replicated movement disabled.
2. On the authoritative world, call `ActorPool::Net::RegisterAwakeAdapter(Subsystem)`. Register a profile with **Managed** lifecycle, **ReplicatedAuthoritative** mode, and adapter **ActorPoolNet.Awake**.
3. Set per-use ownership, transform, and optional integer payload ID during acquisition. Use `SetPreparedPoolPayload` from the class initializer. The adapter publishes the transform and payload in one versioned snapshot before interaction is enabled.
4. Implement `OnPresentPoolLifetime` and `OnQuiescePoolLifetime` for client presentation. If readiness depends on external data, override `CanPresentPoolLifetime` and call `RetryPoolPresentation` when the dependency is ready. Scope delayed client effects to `IsCurrentPoolPresentation(Incarnation)`.
5. On the server, validate lease-targeting actions with `IsCurrentPoolAction` using the controller obtained from authenticated server context. Check action-specific permissions separately.
6. Drain pools and unregister the adapter before unloading the integration. Live reload of the runtime module is disabled.

The default adapter keeps the actor awake between leases. It qualifies classes that can present from a lifetime snapshot and keep built-in replicated movement and attachment disabled.

Opt in to versioned motion in the actor class defaults. On the authoritative game thread, call `SetVersionedPoolTransform(Incarnation, Transform)` with the incarnation captured for that work. The method validates the token before moving the actor, then publishes the resulting pose. The snapshot carries one transform and an increasing sequence within the incarnation. A proxy applies only matching active motion, keeps at most the newest pending snapshot, and ignores stale or duplicate snapshots. Update frequency follows the game’s publishing policy. The adapter applies discrete poses and leaves prediction, interpolation, physics synchronization, and CharacterMovement to specialized integrations.

For generic UE 5.7 networking, opt in with `ActorPool::Net::RegisterDormantAdapter(Subsystem)` and profile adapter `ActorPoolNet.DormantIdle`. Registration requires an authoritative net driver with neither Iris nor a separate replication driver such as Replication Graph. Use a stable, always-relevant class with owner-only relevancy, owner-inherited relevancy, independently replicated movement, attachment, dynamic component resets, and replicated subobjects disabled for the pool. Publish inactive state while awake, finish resetting owner and instigator, and request dormancy. Generic actor channels perform their acknowledgment work before closing as dormant. On the next lease the adapter wakes before owner, instigator, or transform changes. The generic dormant profile has no fixed-time wait for acknowledgment.

The `ActorPool.Net` headless group covers snapshot serialization, lifetime ordering and server-side adapter integration. These tests run without a network connection.

Build the Development Editor target of a project with ActorPool enabled. From the ActorPool repository root, exercise replication over localhost with a separate server and three remote clients. The default backend is Generic. The fixture verifies reuse of one server actor, remote incarnation and transform, and late join during both active and inactive lifetimes. After a release clears the original owner and instigator, the original and new owners verify replicated instigator replacement, owner-specific state, and authorization through RPCs on their own controllers. A concurrent ServerOnly lease stays active on the server while clients check for an unintended replica. The new owner then disconnects, the server verifies its lease remains active, and a remaining client confirms its replica is removed after pool drain. With `-Relevancy`, it additionally waits for the first client replica to disappear, reuses the server actor while that client is irrelevant, then checks the recreated replica.

```powershell
& ./Documentation/Modules/ActorPoolNet/Tests/Run-ActorPoolNetProcesses.ps1 -EngineRoot 'C:/UE/UE_5.7' `
    -Project '<project.uproject>' `
    -VersionedMotion -Relevancy -PacketLagMs 60 -PacketLagVarianceMs 20 -PacketLossPercent 5
```

The runner uses the default awake adapter and both listen and dedicated modes. Add `-DormantIdle` to qualify the generic dormant path. That run requires per-connection server dormancy and both existing clients to observe the retained inactive replica before testing wake. It also checks rapid release/reacquire before a client can observe the intermediate inactive state. Add `-VersionedMotion` to verify ordered remote movement snapshots, rejected old-incarnation publication after reuse, and placement for a late observer of the reused actor. Use `-Mode Listen` or `-Mode Dedicated` for one mode. For the Awake backend matrix, use `-Backend Iris` or `-Backend ReplicationGraph` without `-DormantIdle` or `-Relevancy`. Replication Graph here means UE 5.7's `BasicReplicationGraph` on the server with Generic replication on its clients. The Iris run uses UE's generated default descriptors for the lifetime and pose structs. The runner checks actual backend identity in every process. It uses the supplied project, applies backend settings per process, verifies requested packet settings in each peer log, and retains logs under the reported output directory.
