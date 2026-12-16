import unreal


for name in ("APTravelOrigin", "APTravelDestination", "APTravelSublevel"):
    path = "/Game/" + name
    world = unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
    if world is None or not unreal.EditorLoadingAndSavingUtils.save_map(world, path):
        raise RuntimeError(f"Could not author transition fixture map {path}")

unreal.log("ActorPool transition maps generated")
