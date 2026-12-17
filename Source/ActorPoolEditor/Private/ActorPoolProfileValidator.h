#pragma once

#include "EditorValidatorBase.h"
#include "ActorPoolProfileValidator.generated.h"

UCLASS()
class UActorPoolProfileValidator final : public UEditorValidatorBase
{
	GENERATED_BODY()

public:
	bool CanValidateAsset_Implementation(const FAssetData& Data, UObject* Asset, FDataValidationContext& Context) const override;
	EDataValidationResult ValidateLoadedAsset_Implementation(const FAssetData& Data, UObject* Asset, FDataValidationContext& Context) override;
};
