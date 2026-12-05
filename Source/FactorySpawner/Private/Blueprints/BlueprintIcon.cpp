#include "BlueprintIcon.h"

#include "Production/BuildableCache.h"
#include "FGBlueprintSubsystem.h"
#include "FGIconDatabaseSubsystem.h"
#include "Resources/FGBuildingDescriptor.h"

namespace
{
    constexpr EBuildable IconBuildings[] = {
        EBuildable::StorageIndustrial, EBuildable::StorageStandard, EBuildable::BiomassGenerator,
        EBuildable::CoalGenerator, EBuildable::FuelGenerator, EBuildable::NuclearReactor
    };

    FString NormalizeIconName(FString Name)
    {
        Name.RemoveFromStart(TEXT("Desc_"));
        Name.RemoveFromEnd(TEXT("_C"));
        FString Normalized;
        for (const TCHAR Character : Name)
            if (FChar::IsAlnum(Character) || Character >= 128)
                Normalized.AppendChar(FChar::ToLower(Character));
        return Normalized;
    }
}

bool ExtractBlueprintIcon(FString& Command, FString& Icon, FString& Error)
{
    TArray<FString> Groups;
    Command.ParseIntoArray(Groups, TEXT(","), false);
    for (int32 Index = Groups.Num() - 1; Index >= 1; --Index)
    {
        const FString Group = Groups[Index].TrimStartAndEnd();
        if (!Group.Equals(TEXT("icon"), ESearchCase::IgnoreCase) &&
            !Group.StartsWith(TEXT("icon "), ESearchCase::IgnoreCase))
            continue;

        const FString Value = Group.Mid(4).TrimStartAndEnd();
        if (Value.IsEmpty() || !Icon.IsEmpty())
        {
            Error = TEXT("Specify icon once, e.g. icon IronPlate or icon StorageIndustrial.");
            return false;
        }
        Icon = Value;
        // Appearance is independent of the name derived from the layout command.
        Groups.RemoveAt(Index);
    }
    if (!Icon.IsEmpty())
        Command = FString::Join(Groups, TEXT(",")).TrimStartAndEnd();
    return true;
}

FPersistentGlobalIconId GetBlueprintItemIcon(UWorld* World, TSubclassOf<UFGItemDescriptor> Item)
{
    const auto* Database = AFGIconDatabaseSubsystem::Get(World);
    if (!Database || !Item)
        return {};

    int32 Id = Database->GetIconIDForTexture(UFGItemDescriptor::GetSmallIcon(Item));
    if (Id == INDEX_NONE)
        Id = Database->GetIconIDForTexture(UFGItemDescriptor::GetBigIcon(Item));
    return Id == INDEX_NONE ? FPersistentGlobalIconId{} : Database->ResolveLocalIconId(Id);
}

FBlueprintIcon GetBlueprintBuildingIcon(UWorld* World, UBuildableCache* Cache, EBuildable Type)
{
    FBlueprintIcon Icon;
    if (Type == EBuildable::StorageIndustrial || Type == EBuildable::StorageStandard)
        Icon.Color = FLinearColor::FromSRGBColor(FColor::FromHex(TEXT("2E7D69")));

    const auto* Database = AFGIconDatabaseSubsystem::Get(World);
    const auto Building = Cache->GetBuildableClass<AFGBuildable>(Type);
    if (!Database || !Building)
        return Icon;

    TArray<FIconData> Icons;
    Database->GetAllIconDataForType(EIconType::ESIT_Building, false, Icons);
    const FString DescriptorName = TEXT("Desc_") + Building->GetName().RightChop(6);
    const auto* Match = Icons.FindByPredicate([&](const FIconData& Entry)
    {
        return Entry.ItemDescriptor.GetAssetName() == DescriptorName;
    });
    if (!Match)
    {
        Match = Icons.FindByPredicate([&](const FIconData& Entry)
        {
            const auto Descriptor = Entry.ItemDescriptor.LoadSynchronous();
            return Descriptor && Descriptor->IsChildOf<UFGBuildingDescriptor>() &&
                UFGBuildingDescriptor::GetBuildableClass(Descriptor) == Building;
        });
    }
    if (Match)
        Icon.Id = Database->ResolveLocalIconId(Match->ID);
    return Icon;
}

bool ResolveBlueprintIcon(UWorld* World, UBuildableCache* Cache, const FString& Name, FBlueprintIcon& Icon,
                          FString& Error)
{
    const auto* Database = AFGIconDatabaseSubsystem::Get(World);
    if (!Database || !Database->IsInitialized())
    {
        Error = TEXT("The game icon library is not initialized.");
        return false;
    }

    const FString Key = NormalizeIconName(Name);
    for (const EBuildable Type : IconBuildings)
    {
        if (Name.Equals(StaticEnum<EBuildable>()->GetNameStringByValue(static_cast<int64>(Type)), ESearchCase::IgnoreCase))
        {
            Icon = GetBlueprintBuildingIcon(World, Cache, Type);
            break;
        }
    }
    if (Icon.Id.IconID != INDEX_NONE)
        return true;

    const FIconData* Match = nullptr;
    for (const FIconData& Entry : Database->GetAllIconData())
    {
        if (Entry.ID == INDEX_NONE || Entry.Hidden || Key.IsEmpty() ||
            (NormalizeIconName(Entry.ItemDescriptor.GetAssetName()) != Key && NormalizeIconName(Entry.IconName.ToString()) != Key))
            continue;
        if (Match && Match->ID != Entry.ID)
        {
            Error = FString::Printf(TEXT("Multiple game icons match '%s'. Use an item or building class ID."), *Name);
            return false;
        }
        Match = &Entry;
    }
    if (Match)
        Icon.Id = Database->ResolveLocalIconId(Match->ID);
    if (Icon.Id.IconID != INDEX_NONE)
        return true;

    Error = FString::Printf(TEXT("Game icon '%s' was not found. Try an item ID such as IronPlate."), *Name);
    return false;
}

bool RefreshBlueprintAppearance(AFGBlueprintSubsystem& Blueprints, const FBlueprintRecord& Record)
{
    Blueprints.RefreshBlueprintsAndDescriptors();
    auto* Descriptor = Blueprints.GetBlueprintDescriptorByNameString(Record.BlueprintName);
    if (!Descriptor)
        return false;

    const auto* Database = AFGIconDatabaseSubsystem::Get(Blueprints.GetWorld());
    const int32 ExpectedIcon = Database ? Database->ResolvePersistentGlobalIconId(Record.IconID) : INDEX_NONE;
    if (Descriptor->GetIconID() != ExpectedIcon || Descriptor->GetColorOnInstance() != Record.Color)
    {
        // A same-name descriptor can be reused after the config has already been written.
        Descriptor->UpdateData(Record);
        Blueprints.NotifyBlueprintDescriptorUpdated(Descriptor);
    }
    return Descriptor->GetIconID() == ExpectedIcon && Descriptor->GetColorOnInstance() == Record.Color;
}
