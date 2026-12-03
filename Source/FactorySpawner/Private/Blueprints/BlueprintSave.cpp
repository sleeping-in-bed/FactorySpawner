#include "BuildPlanGenerator.h"

#include "BlueprintIcon.h"
#include "FGBlueprintSubsystem.h"
#include "FGIconDatabaseSubsystem.h"
#include "Resources/FGItemDescriptor.h"

/// 将测量通过的建筑写入当前存档的蓝图库，并更新蓝图说明和图标。
bool FBuildPlanGenerator::SaveBlueprint(const FString& BlueprintName, const TArray<FPreparedRow>& Rows,
                                        const FBlueprintMeasurement& Measurement, FString& OutError)
{
    AFGBlueprintSubsystem* BlueprintSubsystem = AFGBlueprintSubsystem::Get(World);
    FBlueprintRecord Record;
    UFGBlueprintDescriptor* ExistingDescriptor = BlueprintSubsystem->GetBlueprintDescriptorByNameString(BlueprintName);
    if (ExistingDescriptor)
    {
        BlueprintSubsystem->GetBlueprintRecordForDescriptor(ExistingDescriptor, Record);
        Record.BlueprintName = ExistingDescriptor->GetBlueprintNameAsString();
        Record.Color = ExistingDescriptor->GetColorOnInstance();
        if (const auto* Database = AFGIconDatabaseSubsystem::Get(World); Database && ExistingDescriptor->GetIconID() != INDEX_NONE)
            Record.IconID = Database->ResolveLocalIconId(ExistingDescriptor->GetIconID());
    }
    else
    {
        Record.BlueprintName = BlueprintName;
        Record.Color = FLinearColor::White;
    }

    TSubclassOf<UFGItemDescriptor> SingleProduct;
    Record.BlueprintDescription = DescribeBlueprint(Rows, Record.BlueprintDescription, SingleProduct);
    if (IconOverride)
    {
        Record.IconID = IconOverride->Id;
        Record.Color = IconOverride->Color.Get(Record.Color);
    }
    else if (Record.IconID.IconID == INDEX_NONE)
    {
        FBlueprintIcon Icon;
        if (Production && Production->Storage)
        {
            Icon = GetBlueprintBuildingIcon(World, Cache, Production->Storage.GetValue());
            if (Icon.Id.IconID == INDEX_NONE)
            {
                FString Error;
                FBlueprintIcon Fallback;
                if (ResolveBlueprintIcon(World, Cache, TEXT("IronPlate"), Fallback, Error))
                    Icon.Id = Fallback.Id;
            }
        }
        else if (const auto* Generator = Rows.FindByPredicate([](const FPreparedRow& Row)
        {
            const auto MachineType = Row.Plan.Build.MachineType;
            return MachineType == EBuildable::BiomassGenerator || MachineType == EBuildable::CoalGenerator ||
                MachineType == EBuildable::FuelGenerator || MachineType == EBuildable::NuclearReactor;
        }))
            Icon = GetBlueprintBuildingIcon(World, Cache, Generator->Plan.Build.MachineType);
        else if (SingleProduct)
            Icon.Id = GetBlueprintItemIcon(World, SingleProduct);

        Record.IconID = Icon.Id;
        if (!ExistingDescriptor)
            Record.Color = Icon.Color.Get(Record.Color);
    }

    const FBlueprintHeader Header =
        BlueprintSubsystem->WriteBlueprintToArchive(Record, Measurement.Origin, BuildablesForBlueprint,
                                                    Measurement.Dimensions);
    if (!Header.IsValid())
    {
        OutError = FString::Printf(TEXT("Could not save blueprint '%s'"), *Record.BlueprintName);
        return false;
    }

    if (!RefreshBlueprintAppearance(*BlueprintSubsystem, Record))
    {
        OutError = FString::Printf(TEXT("Blueprint '%s' was saved, but its displayed icon did not update"), *Record.BlueprintName);
        return false;
    }
    return true;
}
