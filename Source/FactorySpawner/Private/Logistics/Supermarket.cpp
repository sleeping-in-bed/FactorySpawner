#include "Blueprints/BuildPlanGenerator.h"
#include "Production/BuildableCache.h"
#include "Production/ProductionPlan.h"
#include "Buildables/FGBuildableConveyorLift.h"
#include "Buildables/FGBuildableStorage.h"
#include "Buildables/FGBuildableWidgetSign.h"
#include "Engine/Texture2D.h"
#include "FGFactoryConnectionComponent.h"
#include "FGIconDatabaseSubsystem.h"
#include "FGPipeConnectionComponent.h"
#include "Resources/FGItemDescriptor.h"

namespace
{
    constexpr double DistributionSpacing = 460.0;
    constexpr double StorageGap = 15.0;
    constexpr double StorageAisle = 650.0;

    UFGFactoryConnectionComponent* StorageInlet(const AFGBuildableStorage* Box)
    {
        TInlineComponentArray<UFGFactoryConnectionComponent*> Ports;
        Box->GetComponents(Ports);
        UFGFactoryConnectionComponent* Inlet = nullptr;
        for (auto* Port : Ports)
            if (Port->GetDirection() == EFactoryConnectionDirection::FCD_INPUT &&
                (!Inlet || Port->GetComponentLocation().Z > Inlet->GetComponentLocation().Z))
                Inlet = Port;
        return Inlet;
    }
}

bool FBuildPlanGenerator::PrepareSupermarket(FString& OutError)
{
    using FactorySpawner::Layout::FoundationSize;
    using FactorySpawner::Layout::FoundationThickness;
    const auto StorageClass = Cache->GetBuildableClass<AFGBuildableStorage>(Production->Storage.GetValue());
    auto* Probe = StorageClass ? World->SpawnActor<AFGBuildableStorage>(StorageClass, FTransform::Identity) : nullptr;
    if (!Probe)
    {
        OutError = TEXT("Could not load the selected supermarket storage container.");
        return false;
    }
    const auto* Inlet = StorageInlet(Probe);
    if (Inlet)
    {
        StorageYaw = 90.0 - Inlet->GetConnectorNormal().Rotation().Yaw;
        StorageBounds = Probe->GetComponentsBoundingBox(true).TransformBy(FTransform(FRotator(0, StorageYaw, 0)));
    }
    Probe->Destroy();
    if (!StorageBounds.IsValid)
    {
        OutError = TEXT("Could not measure the supermarket container and its inlet.");
        return false;
    }

    for (int32 Index = 0; Index < Production->SupermarketLines.Num(); ++Index)
    {
        const auto& Line = Production->SupermarketLines[Index];
        TArray<FString> Materials;
        Line.Stock.GetKeys(Materials);
        Materials.Sort();
        for (const FString& Material : Materials)
        {
            double Remaining = Line.Stock.FindChecked(Material);
            while (Remaining > 0.0001)
            {
                const double Rate = FMath::Min(Remaining, Production->BeltCapacity);
                StorageSlots.Add({Material, Index, Rate, {}});
                Remaining -= Rate;
            }
        }
    }
    if (StorageSlots.IsEmpty())
    {
        OutError = TEXT("There are no finished items to stock in this supermarket.");
        return false;
    }

    int32 DistributionNodes = 0;
    for (const auto& Import : Production->Imports)
    {
        const auto Item = Production->Items.FindChecked(Import.Key);
        const EResourceForm Form = UFGItemDescriptor::GetForm(Item);
        const double Capacity = Form == EResourceForm::RF_SOLID ? Production->BeltCapacity : Production->PipeCapacity;
        const double Offered = FMath::Min(Import.Value, Production->Supplies.FindRef(Import.Key) > 0 ?
                                          Production->Supplies.FindChecked(Import.Key) : Import.Value);
        int32 Consumers = 0;
        for (const auto& Line : Production->SupermarketLines)
            Consumers += Line.Imports.Contains(Import.Key);
        DistributionNodes += FMath::CeilToInt(Offered / Capacity) * FMath::Max(1, Consumers - 1);
    }

    FBox2D ProductionBounds(ForceInit);
    for (const auto& Floor : Floors)
        ProductionBounds += Floor.Value.Footprint;

    const double Width = FootprintLimit
        ? FMath::FloorToDouble((FootprintLimit->X - 1700.0) / FoundationSize) * FoundationSize
        : FMath::Max(ProductionBounds.GetSize().X, 2800.0);
    const FVector StorageSize = StorageBounds.GetSize();
    const double PitchX = StorageSize.X + StorageGap;
    const double PitchY = StorageSize.Y + StorageAisle;
    const int32 Capacity = FMath::FloorToInt((Width - 100.0) / PitchX);
    if (Capacity < 1 && FootprintLimit)
    {
        OutError = TEXT("maxFootprint leaves no room for a supermarket container and its logistics.");
        return false;
    }
    StorageColumns = FMath::Clamp(Capacity, 1, StorageSlots.Num());
    ServiceColumns = FMath::Clamp(DistributionNodes, 1, FMath::Max(1, FMath::FloorToInt(Width / DistributionSpacing)));
    const double DistributionDepth = FMath::Max(DistributionSpacing,
        FMath::DivideAndRoundUp(DistributionNodes, ServiceColumns) * DistributionSpacing);
    const double StorageFront = DistributionDepth + 550.0;
    const int32 Shelves = FMath::DivideAndRoundUp(StorageSlots.Num(), StorageColumns);
    const FBox2D StockBounds(FVector2D(0, StorageFront - StorageAisle),
        FVector2D(StorageColumns * PitchX + 100.0, StorageFront + Shelves * PitchY));
    const double StorageRise = FMath::CeilToDouble((StorageBounds.Max.Z + 420.0) / FoundationThickness)
                               * FoundationThickness;
    // Keep distribution clear of the warehouse ceiling and of the first production deck.
    constexpr double ServiceRise = 550.0;
    for (auto& Floor : Floors)
        Floor.Value.DeckZ += StorageRise + ServiceRise;

    auto& Storage = Floors.Add(WarehouseFloor);
    Storage.Footprint = StockBounds;
    Storage.Top = StorageBounds.Max.Z;
    Storage.RequiredRise = StorageRise;
    auto& ServiceDeck = Floors.Add(SupermarketServiceFloor);
    ServiceDeck.DeckZ = StorageRise;
    ServiceDeck.Footprint = StockBounds;
    ServiceDeck.Footprint += FBox2D(FVector2D(0, 0), FVector2D(ServiceColumns * DistributionSpacing, DistributionDepth));
    ServiceDeck.Top = ServiceDeck.DeckZ + 320.0;
    ServiceDeck.RequiredRise = ServiceRise;
    return true;
}

bool FBuildPlanGenerator::AddStorageSign(const FVector& Location, const FVector& Facing,
                                          TSubclassOf<UFGItemDescriptor> Item)
{
    if (bNoSigns)
        return true;
    const auto Class = Cache->GetBuildableClass<AFGBuildableWidgetSign>(EBuildable::StorageSign);
    auto* Sign = Class ? World->SpawnActor<AFGBuildableWidgetSign>(Class, FTransform(Facing.Rotation(), Location)) : nullptr;
    if (!Sign)
        return false;
    BuildablesForBlueprint.Add(Sign);
    FPrefabSignData Data;
    Sign->GetSignPrefabData(Data);
    Sign->GetDefaultSignMaps(Data.TextElementData, Data.IconElementData);
    TArray<FString> TextElements;
    if (const auto SignType = Sign->GetSignTypeDescriptor_Implementation())
    {
        for (const auto& Option : SignType.GetDefaultObject()->GetPrefabArray())
        {
            const auto Layout = Option.LoadSynchronous();
            const auto* Prefab = Layout ? Layout->GetDefaultObject<UFGSignPrefabWidget>() : nullptr;
            if (Prefab && Prefab->bContainsIcon && Prefab->GetCachedBoundTextElements().Num() == 1)
            {
                Data.PrefabLayout = Option;
                TextElements = Prefab->GetCachedBoundTextElements();
                break;
            }
        }
    }

    const FString Name = UFGItemDescriptor::GetItemName(Item).ToString();
    for (auto& Text : Data.TextElementData)
        Text.Value = TEXT("");
    if (TextElements.IsEmpty())
        Data.TextElementData.GetKeys(TextElements);
    if (TextElements.IsEmpty())
        TextElements.Add(TEXT("Text"));
    Data.TextElementData.Add(TextElements[0], Name);
    if (const auto* Icons = AFGIconDatabaseSubsystem::Get(World))
    {
        int32 Icon = Icons->GetIconIDForTexture(UFGItemDescriptor::GetSmallIcon(Item));
        if (Icon == INDEX_NONE)
            Icon = Icons->GetIconIDForTexture(UFGItemDescriptor::GetBigIcon(Item));
        if (Icon != INDEX_NONE)
        {
            for (auto& Element : Data.IconElementData)
                Element.Value = Icon;
            if (Data.IconElementData.IsEmpty())
                Data.IconElementData.Add(TEXT("Icon"), Icon);
        }
    }
    Sign->SetPrefabSignData(Data);
    return true;
}

bool FBuildPlanGenerator::BuildSupermarketStorage(FString& OutError)
{
    const auto Class = Cache->GetBuildableClass<AFGBuildableStorage>(Production->Storage.GetValue());
    const double ShelfFront = Floors.FindChecked(WarehouseFloor).Footprint.Min.Y + StorageAisle;
    const double ServiceZ = Floors.FindChecked(SupermarketServiceFloor).DeckZ;
    const FVector Size = StorageBounds.GetSize();
    for (int32 Index = 0; Index < StorageSlots.Num(); ++Index)
    {
        auto& Slot = StorageSlots[Index];
        const FVector Position((Index % StorageColumns) * (Size.X + StorageGap) - StorageBounds.Min.X + 50.0,
                               ShelfFront + (Index / StorageColumns) * (Size.Y + StorageAisle) - StorageBounds.Min.Y, 0);
        auto* Box = World->SpawnActor<AFGBuildableStorage>(Class, FTransform(FRotator(0, StorageYaw, 0), Position));
        if (!Box)
        {
            OutError = TEXT("Could not place a supermarket storage container.");
            return false;
        }
        BuildablesForBlueprint.Add(Box);
        auto* Inlet = StorageInlet(Box);
        if (!Inlet)
        {
            OutError = TEXT("Supermarket storage container has no conveyor inlet.");
            return false;
        }
        const FVector Socket = Inlet->GetComponentLocation();
        const FVector Facing = -Inlet->GetConnectorNormal();
        const FVector LiftStart(Socket.X, Socket.Y, ServiceZ + 140.0);
        const double Yaw = Facing.Rotation().Yaw;
        auto* Lift = SpawnLift(LiftStart, Socket.Z, Yaw + 180.0, Yaw);
        if (!Lift)
        {
            OutError = TEXT("Could not create the supermarket storage lift.");
            return false;
        }
        const FVector Correction = Socket - Lift->GetConnection1()->GetComponentLocation();
        const double CorrectionYaw = FMath::FindDeltaAngleDegrees(Lift->GetConnection1()->GetConnectorNormal().Rotation().Yaw, Yaw);
        if (!Correction.IsNearlyZero(0.5) || !FMath::IsNearlyZero(CorrectionYaw, 0.5))
        {
            const FVector OutletOffset = Lift->GetConnection1()->GetComponentLocation() - FVector(Socket.X, Socket.Y, Socket.Z);
            const FVector RotatedOffset = FRotator(0, CorrectionYaw, 0).RotateVector(OutletOffset);
            BuildablesForBlueprint.Pop()->Destroy();
            Lift = SpawnLift(LiftStart - RotatedOffset, Socket.Z - RotatedOffset.Z, Yaw + 180.0, Yaw + CorrectionYaw);
        }
        if (!Lift || !Lift->GetConnection1()->GetComponentLocation().Equals(Socket, 4.0) ||
            FVector::DotProduct(Facing, Lift->GetConnection1()->GetConnectorNormal()) < 0.99)
        {
            OutError = TEXT("Could not align a supermarket lift with the storage inlet.");
            return false;
        }
        Lift->GetConnection1()->SetConnection(Inlet);
        if (Inlet->GetConnection() != Lift->GetConnection1())
        {
            OutError = TEXT("Could not connect a supermarket lift to the storage container.");
            return false;
        }

        Slot.Intake = {Lift->GetConnection0(), nullptr, SupermarketServiceFloor};
        const FVector Shaft = Lift->GetActorLocation();
        const auto Opening = FoundationTiles(FBox2D(FVector2D(Shaft.X - 90.0, Shaft.Y - 90.0),
                                                     FVector2D(Shaft.X + 90.0, Shaft.Y + 90.0)));
        for (int32 X = Opening.Min.X; X < Opening.Max.X; ++X)
            for (int32 Y = Opening.Min.Y; Y < Opening.Max.Y; ++Y)
                WarehouseLiftTiles.Add(FIntPoint(X, Y));
        const double SignHeight = StorageBounds.Max.Z - 112.0;
        const double SignX = Position.X + StorageBounds.GetCenter().X + Size.X * 0.16;
        const auto Item = Production->Items.FindChecked(Slot.Material);
        if (!AddStorageSign(FVector(SignX, Position.Y + StorageBounds.Min.Y - 9.0, SignHeight), -FVector::RightVector, Item) ||
            !AddStorageSign(FVector(SignX, Position.Y + StorageBounds.Max.Y + 9.0, SignHeight), FVector::RightVector, Item))
        {
            OutError = TEXT("Could not place the supermarket container signs.");
            return false;
        }
    }
    return true;
}

bool FBuildPlanGenerator::AddSupermarketFoundations(FString& OutError)
{
    const auto& ServiceDeck = Floors.FindChecked(SupermarketServiceFloor);
    const FIntRect Tiles = FoundationTiles(ServiceDeck.Footprint);
    for (int32 Y = Tiles.Min.Y; Y < Tiles.Max.Y; ++Y)
    {
        int32 Start = Tiles.Min.X;
        for (int32 X = Start; X <= Tiles.Max.X; ++X)
        {
            if (X < Tiles.Max.X && !WarehouseLiftTiles.Contains(FIntPoint(X, Y)))
                continue;
            if (Start < X && !SpawnFoundationGrid(FIntRect(Start, Y, X, Y + 1), ServiceDeck.DeckZ, OutError))
                return false;
            Start = X + 1;
        }
    }
    return true;
}

TArray<FBuildPlanGenerator::FFlowPort> FBuildPlanGenerator::SplitSupermarketInput(
    FFlowPort From, int32 Consumers, int32 InletTier, TSubclassOf<UFGItemDescriptor> Item)
{
    if (Consumers == 1 && InletTier == 0)
        return {From};

    const int32 Position = ServiceJunction++;
    const bool bPipe = From.Pipe != nullptr;
    const double Z = Floors.FindChecked(SupermarketServiceFloor).DeckZ + (bPipe ? 175.0 : 100.0);
    const FVector Centre(((Position % ServiceColumns) + 0.5) * DistributionSpacing,
                         ((Position / ServiceColumns) + 0.5) * DistributionSpacing, Z);
    FFlowPort Inlet;
    TArray<FFlowPort> Branches;
    if (bPipe)
    {
        const auto Ports = SpawnPipeCross(Centre);
        for (auto* Port : Ports)
        {
            if (!Inlet)
                Inlet = {nullptr, Port, SupermarketServiceFloor};
            else
                Branches.Add({nullptr, Port, SupermarketServiceFloor});
        }
    }
    else
    {
        for (auto* Port : SpawnSplitterOrMerger(Centre, EBuildable::Splitter))
        {
            if (Port->GetDirection() == EFactoryConnectionDirection::FCD_INPUT)
                Inlet = {Port, nullptr, SupermarketServiceFloor};
            else if (Port->GetDirection() == EFactoryConnectionDirection::FCD_OUTPUT)
                Branches.Add({Port, nullptr, SupermarketServiceFloor});
        }
    }
    if (!Inlet || Branches.Num() < 3)
        return {};
    const bool bConnected = bPipe ? ConnectFlow(From, Inlet, Item, 0.0)
        : SpawnBeltAndConnect(From.Belt, Inlet.Belt, {}, {}, {}, true, InletTier);
    if (!bConnected)
        return {};
    if (Consumers == 1)
        return {Branches[0]};

    const auto Counts = SupermarketSplitCounts(Consumers);
    TArray<FFlowPort> Leaves;
    for (int32 Index = 0; Index < 3; ++Index)
    {
        if (Counts[Index] == 0)
            continue;
        auto Branch = SplitSupermarketInput(Branches[Index], Counts[Index], 0, Item);
        if (Branch.Num() != Counts[Index])
            return {};
        Leaves.Append(MoveTemp(Branch));
    }
    return Leaves;
}
