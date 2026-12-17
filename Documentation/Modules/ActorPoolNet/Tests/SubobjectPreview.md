# Generic awake registered subobject example

`APooledReplicatedSubobjectActor` owns one registered UObject for each physical actor. Select the existing `ActorPoolNet.Awake` adapter with a Managed, ReplicatedAuthoritative profile. The example requires the generic UE net driver in multiplayer and permits Standalone for local automation.

1. Acquire the actor and check the returned lease.
2. On authority, call `PublishPoolSubobject(Lease, Value)` once. The existing active lease and its committed network incarnation identify the value. The client waits for the matching child snapshot before displaying the actor.
3. On the rendered replica, use `TryGetPresentedSubobjectValue(Incarnation, OutValue)`. A child tombstone immediately blocks value reads for that incarnation. If the tombstone arrives first, the parent stays visible until its lifetime update arrives. A rejected read leaves the output untouched.
4. Release through the subsystem. The child publishes a tombstone with cleared data and stays registered for the next lease. Physical actor teardown unregisters the child.

One immutable scalar is the scope of this example. Application-specific subobjects need their own snapshot rules, readiness, reset, delivery and ownership tests. This profile covers awake generic replication. Dormancy, prediction, Iris, Replication Graph, and dynamic removal of individual child objects require separate qualification.

Build the Development Editor target of a project with ActorPool enabled and run the deterministic snapshot and registration tests headlessly.

```powershell
& 'C:/Path/To/UE_5.7/Engine/Binaries/Win64/UnrealEditor-Cmd.exe' '<project.uproject>' -NullRHI -Unattended '-ExecCmds=Automation RunTests ActorPool.Net.Subobject' '-TestExit=Automation Test Queue Empty'
```

Run the localhost fixture from this directory or pass its full path. The default checks both dedicated and listen servers with 60 ms simulated latency and 5% loss. The second parent lifetime must reach the initial client before the server publishes the new child payload. The test verifies presentation stays gated, the same physical actor and child are reused, the remote sees the reset payload, a late client sees current state, and physical drain removes the replicas.

```powershell
.\Run-ActorPoolSubobjectProcesses.ps1 -EngineRoot 'C:\Path\To\UE_5.7' -Project '<project.uproject>'
```

The runner retains its process logs in temporary storage.
