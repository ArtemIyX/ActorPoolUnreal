# ActorPool for Unreal Engine

ActorPool 2.0 is a lease-based pooling runtime for Unreal Engine 5.7 and C++20. Each Game or PIE world owns its pools through `UActorPoolSubsystem`. A physical actor can serve many logical lifetimes. An acquire returns a borrowed actor and a handle that identifies exactly one of those lifetimes.

- [Quick start](Documentation/QuickStart.md) for C++ and Blueprint
- [Lifecycle and eligibility](Documentation/Lifecycle.md) for reusable actors and custom adapters
- [Migration from 1.x](Documentation/Migration.md) for existing C++ and Blueprint content
- [Verification and benchmark results](Documentation/Verification.md)
- [Changelog](CHANGELOG.md)

## 2.0 development status

The core targets local and server-only pools of non-replicated actors. Pool state and leases are world-local. Replicated actor pooling requires a separately qualified companion integration.

The preview passed UE 5.7.4 Win64 Development Editor automation, cooked Development and Shipping builds, and a packaged Development startup smoke. The optional Awake networking fixture passed separate-process listen and dedicated runs with Generic replication, Iris default descriptors, and UE 5.7 Basic Replication Graph. Dormant Idle was exercised with Generic replication. The verification report records the exact configurations and open gates.

## Build and test

Install Unreal Engine 5.7 and its supported Win64 C++ toolchain. Run the headless verifier in PowerShell from the plugin root.

```powershell
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Path\To\UE_5.7'
```

The verifier creates a temporary host project, builds its Development Editor target, runs ActorPool automation and writes logs and a structured report beneath the output folder it prints. Pass `-Project` and `-EditorTarget` to use an existing host. Pass `-Package` to exercise packaging with the temporary fixture. The test module is uncooked-only.

Report issues with the engine version, platform, actor class and lifecycle tier, relevant profile settings, and enough detail to reproduce a lease or capacity problem. [Project repository](https://github.com/ArtemIyX/ActorPoolUnreal)

## License

[MIT](LICENSE)
