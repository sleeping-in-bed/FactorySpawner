#pragma once

#include "BuildPlanTypes.h"
#include "FGIconLibrary.h"

class UBuildableCache;
class AFGBlueprintSubsystem;
struct FBlueprintRecord;

struct FBlueprintIcon
{
    FPersistentGlobalIconId Id;
    TOptional<FLinearColor> Color;
};

bool ExtractBlueprintIcon(FString& Command, FString& Icon, FString& Error);
bool ResolveBlueprintIcon(UWorld* World, UBuildableCache* Cache, const FString& Name, FBlueprintIcon& Icon,
                          FString& Error);
FPersistentGlobalIconId GetBlueprintItemIcon(UWorld* World, TSubclassOf<UFGItemDescriptor> Item);
FBlueprintIcon GetBlueprintBuildingIcon(UWorld* World, UBuildableCache* Cache, EBuildable Type);
bool RefreshBlueprintAppearance(AFGBlueprintSubsystem& Blueprints, const FBlueprintRecord& Record);
