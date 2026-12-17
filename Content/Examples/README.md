# Actor Pool examples

Enable the plugin and turn on **Show Plugin Content** in the Content Browser. Open **ActorPool Content / Examples**.

- `BP_PooledTrigger` is a Blueprint-only actor with a sphere that overlaps pawns. Open its interface graphs to see it clear `ActiveForLease` during preparation and release, and set it after acquisition.
- `DA_PooledTrigger_Local` configures the actor for local interactions.
- `DA_PooledTrigger_ServerOnly` configures the same Blueprint for nonreplicated server-side interactions.

In a world Blueprint, call **Preload Pool Profile** with the chosen profile. On success, use **Prewarm Pool** to schedule free capacity. Once capacity is ready, call **Acquire Pooled Actor** with the profile and a transform. On success, store the handle and call **Release Pooled Actor** when the interaction ends. For delayed work, resolve the captured handle immediately before touching the actor.

Both profiles use a soft actor class reference and cap the pool at eight actors. Reference the intended profile from your project content or include it explicitly in your project's cook. The example has a collision shape and no assigned mesh or material.

## Reproduce the assets in an isolated host

Use a temporary source copy with the three example packages omitted. Run the verifier there.

```powershell
$env:ACTORPOOL_WRITE_EXAMPLES = '1'
try {
    .\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot '<UE 5.7 root>' -Filter ActorPool.Engine.Examples -KeepFixture
} finally {
    Remove-Item Env:ACTORPOOL_WRITE_EXAMPLES
}
```

Copy the generated packages from the printed fixture's `ActorPoolHost/Plugins/ActorPool/Content/Examples` directory. The generator refuses to overwrite an existing package. A normal verifier run loads and exercises the saved packages.
