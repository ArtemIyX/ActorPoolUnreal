# Actor Pool Inspector

Enable ActorPool and restart the editor. Its `ActorPoolEditor` module loads automatically in the editor. Open **Actor Pool Inspector** from the Window menu’s developer tools.

1. Start Play In Editor and select a world by PIE instance, net mode, and map.
2. Select a pool. Filter by class, profile, scope, or pool network mode. Use the sort button to cycle through pool ID, misses, active utilization, and estimated metadata size.
3. Validate pool invariants, schedule a target free count, trim up to the requested idle count, or drain a pool. Drain stops new acquisitions and retires outstanding actors when their leases end.
4. Export the currently filtered snapshots to CSV in the project’s `Saved/ActorPool` directory.

Use **Validate Assets** on an Actor Pool Profile in the Content Browser to check class compatibility, settings, and adapter requirements. The validator surfaces lifecycle behaviors that still need manual auditing.

The inspector refreshes snapshots on the game thread while visible. Metadata size is an estimate of native pool storage. Each snapshot uses the selected PIE world. Closing that world clears its selection and disables maintenance actions.

Build the Development Editor target of a project with ActorPool enabled, then run the inspector automation.

```powershell
& '<UE 5.7 root>/Engine/Binaries/Win64/UnrealEditor-Cmd.exe' '<project.uproject>' -NullRHI -Unattended '-ExecCmds=Automation RunTests ActorPool.Editor' '-TestExit=Automation Test Queue Empty'
```

Run `InspectorSlate.PIEWorldSelection` in a rendering-capable editor with an open map and no existing PIE session. The test starts and ends PIE itself.

```powershell
& '<UE 5.7 root>/Engine/Binaries/Win64/UnrealEditor-Cmd.exe' '<project.uproject>' -d3d11 -Unattended -culture=en '-ExecCmds=Automation RunTests InspectorSlate.PIEWorldSelection' '-TestExit=Automation Test Queue Empty'
```
