# Lifecycle and eligibility

## Select a lifecycle tier

| Tier | Contract |
| --- | --- |
| `SafeBasic` | Start with audited simple actors. The pool caches actor and supported component tick, visibility, collision and overlap state. A pawn or an unsupported component state requires a different tier and an explicit integration. |
| `ExplicitOnly` | The actor's lifecycle hooks or selected adapter own specialized activation and cleanup. The pool still owns identity and admission. |
| `Managed` | Combine the basic plan with an explicit lifecycle contract and a registered adapter where the component state requires it. |
| `StrictCustom` | A named native adapter owns specialized behavior and validation. Registration and plan creation require an eligible provider. |

Audit movement, physics, audio, particles, animation, attachments, input, timers, delegates and async tasks before enabling reuse. Gameplay created by the construction script or `BeginPlay` can run during physical spawn. Design those paths to start inert and put per-use side effects after successful lease activation. An unsupported component or failed reset can cause retirement.

## Physical and logical lifetime

1. **Physical creation** runs once for that actor and builds the activation plan before the actor becomes available. **On Pool Created** is an optional Blueprint notification.
2. **Prepare for Acquire** runs while interactions are gated. Set per-use state and return `false` on failure. C++ callers can add an `AcquireInitialized<T>` initializer. Prepare code must keep the actor private, preserve gating and avoid immediate recursive pool mutation.
3. **On Pool Acquired** runs after activation. Engine setters and callbacks can invalidate the actor. The acquire succeeds only while the same lease remains active.
4. **Reset for Release** runs with the old lease invalid. Cancel lease-owned timers and tasks, unbind lease-owned delegates, clear per-use references, reset movement/effects and restore required baseline state. Return `false` to prevent reuse.
5. **On Pool Retired** is a Blueprint notification during intentional physical retirement while the actor still supports callbacks. External destruction and world shutdown can bypass that notification.

The prepare and reset hooks support C++ implementations. Use a native adapter for specialized C++ lifecycle work. An adapter may return `DeferredFence` from reset, leaving the actor quarantined until the adapter reports completion. Keep provider code available for every live plan that references it.

## Placement, context and lifetime

- The acquire transform applies before interaction is enabled. `TeleportAlways` defines teleport behavior. `ValidateThenTeleport` requires a supported collision shape or adapter. `AdjustOrReject` delegates placement to the adapter. Use `bPreserveBaselineScale` when the actor's baseline scale must override per-use scale.
- Owner and instigator are per-acquisition and must come from the same world. Audit any gameplay attachments and specialized component references your actor creates.
- A lease belongs to one pool in one world. Resolve it on the game thread and treat the result as a temporary borrow. Delayed callbacks should carry the lease that started them. Copying a handle does not extend its lifetime.
- A lifetime of `-1` uses the profile value, `0` disables expiration, and a positive value sets a deadline. The profile selects the default clock domain. Expiration is processed under a scheduler budget. Gameplay with a strict deadline should gate its interaction explicitly.
- World teardown and streaming invalidation end affected leases. Normal drain preserves outstanding leases until return, while explicit force removal may revoke them. Retirement frees physical admission only when removal is confirmed.

A reset failure restores allocator consistency through quarantine or retirement. Gameplay effects already emitted by callbacks require class-specific cleanup.
