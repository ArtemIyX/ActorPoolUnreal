# ActorPoolNet

Experimental UE 5.7 companion plugin implementing an authoritative awake lifetime for managed replicated actors. Install this directory beside `ActorPool` under the host project's `Plugins` directory and explicitly enable `ActorPoolNet`.

## Register a class

1. Derive a gameplay class from `APooledReplicatedActor`. Keep construction and BeginPlay inert. Treat replicated clients as presentation-only and keep replicated movement disabled.
2. On the authoritative world, call `ActorPool::Net::RegisterAwakeAdapter(Subsystem)`. Register a profile with **Managed** lifecycle, **ReplicatedAuthoritative** mode, and adapter **ActorPoolNet.Awake**.
3. Set per-use ownership, transform, and optional integer payload ID during acquisition. Use `SetPreparedPoolPayload` from the class initializer. The adapter publishes the transform and payload in one versioned snapshot before interaction is enabled.
4. Implement `OnPresentPoolLifetime` and `OnQuiescePoolLifetime` for client presentation. If readiness depends on external data, override `CanPresentPoolLifetime` and call `RetryPoolPresentation` when the dependency is ready. Scope delayed client effects to `IsCurrentPoolPresentation(Incarnation)`.
5. On the server, validate lease-targeting actions with `IsCurrentPoolAction` using the controller obtained from authenticated server context. Check action-specific permissions separately.
6. Drain pools and unregister the adapter before unloading the integration. Live reload of the runtime module is disabled.

The conservative protocol keeps the actor awake between leases. It qualifies only classes that can present from a single lifetime snapshot, without independently replicated movement or attachment. Backend support, dedicated/listen sessions, client convergence, dormancy, relevancy, late joins, and network load remain subject to the design's release matrix.

The `ActorPool.Net` headless group covers snapshot serialization, lifetime ordering and server-side adapter integration. These tests run without a network connection.

From the ActorPool repository root, exercise generic replication over localhost with a separate server and three remote clients. The fixture verifies reuse of one server actor, remote incarnation and transform, and late join during both active and inactive lifetimes. After a release clears the original owner and instigator, the original and new owners verify replicated instigator replacement, owner-specific state, and authorization through RPCs on their own controllers. A concurrent ServerOnly lease stays active on the server while clients check for an unintended replica. The new owner then disconnects, the server verifies its lease remains active, and a remaining client confirms its replica is removed after pool drain. With `-Relevancy`, it additionally waits for the first client replica to disappear, reuses the server actor while that client is irrelevant, then checks the recreated replica.

```powershell
& ./Extras/ActorPoolNet/Tests/Run-ActorPoolNetProcesses.ps1 -EngineRoot 'C:/UE/UE_5.7' `
    -Relevancy -PacketLagMs 60 -PacketLossPercent 5
```

The runner uses both listen and dedicated modes by default. Use `-Mode Listen` or `-Mode Dedicated` for one mode. It synthesizes the build project in temporary storage, verifies any requested packet settings in each peer log, and retains logs under the printed output path.
