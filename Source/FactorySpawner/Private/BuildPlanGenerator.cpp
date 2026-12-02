#include "BuildPlanGenerator.h"
#include "BlueprintIcon.h"
#include "FactorySpawner.h"
#include "BuildableCache.h"
#include "ProductionPlan.h"
#include "Misc/ScopeExit.h"
#include "FGBlueprintSubsystem.h"
#include "FGIconDatabaseSubsystem.h"
#include "FGObjectReference.h"
#include "HAL/IConsoleManager.h"
#include "Buildables/FGBuildableManufacturer.h"
#include "Buildables/FGBuildableGeneratorFuel.h"
#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"
#include "Resources/FGItemDescriptor.h"
#include "Tests/FGTestBlueprintFunctionLibrary.h"
#include "FGPlayerController.h"
#include "FGCharacterPlayer.h"
#include "FGPowerConnectionComponent.h"
#include "Buildables/FGBuildableWire.h"
#include "Buildables/FGBuildablePowerPole.h"
#include "FGFactoryConnectionComponent.h"
#include "FGInventoryComponent.h"
#include "Buildables/FGBuildableConveyorBelt.h"
#include "Buildables/FGBuildableConveyorLift.h"
#include "Buildables/FGBuildablePipeline.h"
#include "FGPipeConnectionComponent.h"
#include "FGRecipe.h"

namespace
{
    constexpr double LiftSectionHeight = 4000.0;
    constexpr double LiftLaneSpacing = 1600.0;
    constexpr double ConveyorApproachMax = 220.0;

    using FConveyorRoute = TArray<FVector, TInlineAllocator<6>>;
    FConveyorRoute MakeConveyorRoute(const FVector& From, const FVector& To, double TrackX, double StartY, double EndY)
    {
        FConveyorRoute Route{From};
        const FVector Waypoints[] = {{From.X, StartY, From.Z}, {TrackX, StartY, From.Z},
            {TrackX, EndY, To.Z}, {To.X, EndY, To.Z}, To};
        for (const FVector& Point : Waypoints)
            if (!Point.Equals(Route.Last(), 1.0))
                Route.Add(Point);
        if (Route.Num() == 1)
            Route.Add(To);
        return Route;
    }

    const FQuat Rot180 = FQuat(FVector::UpVector, PI);

    FTransform MoveTransform(const FVector& Offset, bool bFlip = false)
    {
        FTransform Base = FTransform::Identity;
        const FVector NewLoc = Base.TransformPosition(Offset);
        const FQuat NewRot = bFlip ? Rot180 * Base.GetRotation() : Base.GetRotation();
        return FTransform(NewRot, NewLoc);
    }

    template <typename T> TArray<T*> GetConnections(AFGBuildable* Buildable)
    {
        TArray<T*> Out;
        Buildable->GetComponents<T>(Out);
        return Out;
    }

    /**
     * Calculate the variant index based on port requirements.
     * The variants are ordered by pipe count (descending), then belt count (descending).
     *
     * @param MaxBelt Maximum available belt ports
     * @param MaxPipe Maximum available pipe ports
     * @param NeededBelt Required belt ports for the recipe
     * @param NeededPipe Required pipe ports for the recipe
     * @return The index of the variant in the configuration array
     *
     * Example: MaxBelt=2, MaxPipe=2
     *   Index 0: (2 pipe, 2 belt)
     *   Index 1: (2 pipe, 1 belt)
     *   Index 2: (2 pipe, 0 belt)
     *   Index 3: (1 pipe, 2 belt)
     *   Index 4: (1 pipe, 1 belt)
     *   Index 5: (1 pipe, 0 belt)
     */
    int32 GetPortVariantIndex(int32 MaxBelt, int32 MaxPipe, int32 NeededBelt, int32 NeededPipe)
    {
        const int32 NumBeltVariants = MaxBelt + 1;
        const int32 BeltOffset = MaxBelt - NeededBelt;
        const int32 PipeOffset = MaxPipe - NeededPipe;
        return PipeOffset * NumBeltVariants + BeltOffset;
    }

    // Machine configuration map (use helper factories from header)
    static const TMap<EBuildable, FMachineConfig> MachineConfigList = {
        {EBuildable::Constructor, MakeMachineConfig(8, 10, {MakeMachineConnections(9, {MakeConnector(1, 0)})},
                                                    {MakeMachineConnections(9, {MakeConnector(0, 0)})})},
        {EBuildable::Smelter, MakeMachineConfig(5, 10, {MakeMachineConnections(9, {MakeConnector(0, 0)})},
                                                {MakeMachineConnections(8, {MakeConnector(1, 0)})})},
        {EBuildable::Foundry,
         MakeMachineConfig(10, 10, {MakeMachineConnections(11, {MakeConnector(2, -2), MakeConnector(0, 2, 2)})},
                           {MakeMachineConnections(8, {MakeConnector(1, -2)})})},
        {EBuildable::Assembler,
         MakeMachineConfig(9, 16, {MakeMachineConnections(14, {MakeConnector(1, -2), MakeConnector(2, 2, 2)})},
                           {MakeMachineConnections(11, {MakeConnector(0, 0)})})},
        {EBuildable::OilRefinery,
         MakeMachineConfig(10, 30,
                           {MakeMachineConnections(17, {MakeConnector(0, -2, 4)}, {MakeConnector(1, 2)}),
                            MakeMachineConnections(15, {}, {MakeConnector(1, 2)}),
                            MakeMachineConnections(15, {MakeConnector(0, -2)}, {})},
                           {MakeMachineConnections(17, {MakeConnector(1, -2, 4)}, {MakeConnector(0, 2)}),
                            MakeMachineConnections(15, {}, {MakeConnector(0, 2)}),
                            MakeMachineConnections(15, {MakeConnector(1, -2)}, {})})},
        {EBuildable::Blender,
         MakeMachineConfig(
             18, 16,

             {/*2S,2L*/
              MakeMachineConnections(15, {MakeConnector(1, 2, 6), MakeConnector(2, 6, 8)},
                                     {MakeConnector(2, -6), MakeConnector(0, -2, 2)}),
              /*1S,2L*/
              MakeMachineConnections(15, {MakeConnector(1, 2, 6)}, {MakeConnector(2, -6), MakeConnector(0, -2, 2)}),
              /*0S,2L*/
              MakeMachineConnections(14, {}, {MakeConnector(2, -6), MakeConnector(0, -2, 2)}),
              /*2S,1L*/
              MakeMachineConnections(15, {MakeConnector(1, 2, 4), MakeConnector(2, 6, 6)}, {MakeConnector(2, -6)}),
              /*1S,1L*/
              MakeMachineConnections(15, {MakeConnector(1, 2, 4)}, {MakeConnector(2, -6)}),
              /*0S,1L*/
              MakeMachineConnections(12, {}, {MakeConnector(2, -6)})},

             {MakeMachineConnections(15, {MakeConnector(0, -2, 4)}, {MakeConnector(1, -6)}),
              MakeMachineConnections(12, {}, {MakeConnector(1, -6)}),
              MakeMachineConnections(12, {MakeConnector(0, -2)}, {})})},
        {EBuildable::Manufacturer,
         MakeMachineConfig(
             18, 20,
             {MakeMachineConnections(
                  17, {MakeConnector(4, -6), MakeConnector(2, -2, 2), MakeConnector(1, 2, 4), MakeConnector(0, 6, 6)}),
              MakeMachineConnections(17, {MakeConnector(4, -6), MakeConnector(2, -2, 2), MakeConnector(1, 2, 4)})},
             {MakeMachineConnections(13, {MakeConnector(3, 0)})})},
        {EBuildable::Converter,
         MakeMachineConfig(16, 16,
                           {/*2S*/ MakeMachineConnections(15, {MakeConnector(0, -2), MakeConnector(2, 2, 2)}),
                            /*1S*/ MakeMachineConnections(12, {MakeConnector(0, -2)}), MakeMachineConnections(8)},
                           {MakeMachineConnections(15, {MakeConnector(1, 2, 4)}, {MakeConnector(0, -2)}),
                            MakeMachineConnections(12, {}, {MakeConnector(0, -2)}),
                            MakeMachineConnections(12, {MakeConnector(1, 2)})})},
        {EBuildable::ParticleAccelerator,
         MakeMachineConfig(37, 35,
                           {/*2S,1L*/ MakeMachineConnections(19, {MakeConnector(0, 12, 4), MakeConnector(1, 16, 6)},
                                                             {MakeConnector(0, 8)}),
                            /*1S,1L*/ MakeMachineConnections(19, {MakeConnector(0, 12, 4)}, {MakeConnector(0, 8)}),
                            /*1L*/ MakeMachineConnections(16, {}, {MakeConnector(0, 8)}),
                            /*2S*/ MakeMachineConnections(19, {MakeConnector(0, 12, 0), MakeConnector(1, 16, 2)}),
                            /*1S*/ MakeMachineConnections(17, {MakeConnector(0, 12)})},
                           {MakeMachineConnections(17, {MakeConnector(2, 14)})})},
        {EBuildable::QuantumEncoder,
         MakeMachineConfig(
             22, 50,
             {MakeMachineConnections(33, {MakeConnector(2, -6, 4), MakeConnector(1, -2, 6), MakeConnector(3, 2, 8)},
                                     {MakeConnector(0, 6)})},
             {MakeMachineConnections(29, {MakeConnector(0, -2, 4)}, {MakeConnector(1, 2)})})},
        {EBuildable::BiomassGenerator,
         MakeMachineConfig(9, 10, {MakeMachineConnections(8, {MakeConnector(0, 0)})}, {MakeMachineConnections(5)})},
        {EBuildable::CoalGenerator,
         MakeMachineConfig(10, 26, {MakeMachineConnections(20, {MakeConnector(0, -2, 4)}, {MakeConnector(0, 2)})},
                           {MakeMachineConnections(13)})},
        {EBuildable::FuelGenerator, MakeMachineConfig(20, 20, {MakeMachineConnections(14, {}, {MakeConnector(0, 0)})},
                                                      {MakeMachineConnections(10)})},
        {EBuildable::ResourceSink, MakeMachineConfig(20, 18, {MakeMachineConnections(11, {MakeConnector(0, 0)})},
                                                    {MakeMachineConnections(9)})},
        {EBuildable::NuclearReactor, MakeMachineConfig(36, 43, {MakeMachineConnections(28, {MakeConnector(0, 2, 2)}, {MakeConnector(0, -2)})},
                                                       {MakeMachineConnections(22, {MakeConnector(1, -2, 0)})})},
        {EBuildable::Packager,
         MakeMachineConfig(8, 8,
                           {MakeMachineConnections(9, {MakeConnector(1, 0)}, {MakeConnector(0, 0, 2)}),
                            MakeMachineConnections(9, {}, {MakeConnector(0, 0, 2)}),
                            MakeMachineConnections(9, {MakeConnector(1, 0)})},
                           {MakeMachineConnections(9, {MakeConnector(0, 0)}, {MakeConnector(1, 0, 2)}),
                            MakeMachineConnections(9, {}, {MakeConnector(1, 0, 2)}),
                            MakeMachineConnections(9, {MakeConnector(0, 0)})})}};

} // namespace

FBuildPlanGenerator::FBuildPlanGenerator(UWorld* InWorld, UBuildableCache* InCache, const FBlueprintIcon* InIconOverride)
    : World(InWorld), Cache(InCache), IconOverride(InIconOverride)
{
    AFGPlayerController* PC = Cast<AFGPlayerController>(World->GetFirstPlayerController());
    if (PC)
    {
        Player = Cast<AFGCharacterPlayer>(PC->GetCharacter());
        RCO = PC->GetRemoteCallObjectOfClass<UFGManufacturerClipboardRCO>();
    }
}

bool FBuildPlanGenerator::Generate(const FFactoryCommand& Request, FString& OutError, const FProductionPlan* Plan,
                                   bool bSave)
{
    if (!AFGBlueprintSubsystem::Get(World) || Request.Rows.IsEmpty())
    {
        OutError = TEXT("Blueprint subsystem or machine rows are unavailable");
        return false;
    }

    FFactoryCommand Command = Request;
    TOptional<FProductionPlan> ResizedPlan;
    if (Command.MaxFootprintMeters)
    {
        const FIntPoint Limit = Command.MaxFootprintMeters.GetValue();
        FootprintLimit = FVector2D(Limit.X * 100.0, Limit.Y * 100.0);
        if (Plan)
            ResizedPlan = *Plan;
    }
    Production = ResizedPlan ? &ResizedPlan.GetValue() : Plan;
    bCompact = Command.bCompact || (Production && Production->MaxHeightMeters.IsSet());
    bNoFoundations = Command.bNoFoundations;
    FloorHeight = Command.FloorHeightMeters * 100.0;
    bUseMk2Pump = Cache->HasPipelinePumpMk2(World);
    TArray<FPreparedRow> Rows;
    Rows.SetNum(Command.Rows.Num());
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
        if (!PrepareRow(Command.Rows[Index], Index, Rows[Index], OutError))
            return false;

    TArray<FLayoutCandidate> Candidates;
    if ((Production || FootprintLimit) &&
        !PlanLayout(Command, ResizedPlan ? &ResizedPlan.GetValue() : nullptr, Rows, Candidates, OutError))
        return false;

    // Try a serial layout only as an alternative to a balanced tree, and only when each tap has an exact belt rate.
    const auto& Prepared = Candidates.IsEmpty() ? Rows : Candidates[0].Rows;
    bool bHasMeterableRow = false;
    if (Production)
        for (int32 Index = 0; Index < Prepared.Num() && !bHasMeterableRow; ++Index)
        {
            const int32 Count = Command.Rows[Index].Count;
            if (Count < 4 || Prepared[Index].Input->Belt.IsEmpty())
                continue;
            for (const auto& Input : Production->Rows[Index].Inputs)
            {
                const auto Item = Production->Items.FindRef(Input.Item);
                if (Item && UFGItemDescriptor::GetForm(Item) == EResourceForm::RF_SOLID &&
                    FindMeterBeltTier(Input.PerMinute / Count, Production->BeltTier) > 0)
                {
                    bHasMeterableRow = true;
                    break;
                }
            }
        }
    if (bHasMeterableRow)
    {
        if (Candidates.IsEmpty())
            Candidates.Add({MoveTemp(Rows), MoveTemp(Floors), 0.0, true});
        const int32 GroupedCount = Candidates.Num();
        Candidates.Reserve(GroupedCount * 2);
        for (int32 Index = 0; Index < GroupedCount; ++Index)
        {
            FLayoutCandidate Serial = Candidates[Index];
            Serial.bBaseline = Serial.bBaseline && !Production->bMinimizeMaterials;
            Serial.bMeteredRowFeeds = true;
            Candidates.Add(MoveTemp(Serial));
        }
    }
    if (!Candidates.IsEmpty())
        return GenerateMeasuredBlueprint(Command, Candidates, bSave, OutError);

    FBlueprintMeasurement Measurement;
    return GenerateBlueprint(Command, Rows, bSave, Measurement, OutError);
}

bool FBuildPlanGenerator::GenerateMeasuredBlueprint(const FFactoryCommand& Command, TArray<FLayoutCandidate>& Candidates,
                                                     bool bSave, FString& OutError)
{
    struct FMeasuredCandidate
    {
        int32 Index;
        FBlueprintMeasurement Measurement;
    };

    const bool bMinimizeMaterials = Production && Production->bMinimizeMaterials;
    const auto Preferred = Production ? Production->PreferredMaterial : TSubclassOf<UFGItemDescriptor>();
    TArray<FMeasuredCandidate> Valid;
    double SmallestBaselineArea = TNumericLimits<double>::Max();
    for (int32 Index = 0; Index < Candidates.Num(); ++Index)
    {
        const FLayoutCandidate& Candidate = Candidates[Index];
        FBuildPlanGenerator Trial(World, Cache, nullptr);
        Trial.Production = Production;
        Trial.bCompact = bCompact;
        Trial.bNoFoundations = bNoFoundations;
        Trial.bUseMk2Pump = bUseMk2Pump;
        Trial.FootprintLimit = FootprintLimit;
        Trial.Floors = Candidate.Floors;
        Trial.bMeteredRowFeeds = Candidate.bMeteredRowFeeds;

        FBlueprintMeasurement Measurement;
        FString Error;
        if (!Trial.GenerateBlueprint(Command, Candidate.Rows, false, Measurement, Error))
        {
            OutError = FString::Printf(TEXT("%d floors: %s"), Candidate.Floors.Num(), *Error);
            UE_LOG(LogFactorySpawner, Display, TEXT("Layout candidate rejected: %s"), *OutError);
            continue;
        }
        const FVector Size = Measurement.Size / 100.0;
        UE_LOG(LogFactorySpawner, Display, TEXT("Layout candidate %d floors, %s feed: %.2f x %.2f x %.2f m, %.2f m of belt, %d lifts"),
               Candidate.Floors.Num(), Candidate.bMeteredRowFeeds ? TEXT("metered serial") : TEXT("grouped"),
               Size.X, Size.Y, Size.Z, Measurement.BeltLength / 100.0, Measurement.Lifts);
        if (Candidate.bBaseline)
            SmallestBaselineArea = FMath::Min(SmallestBaselineArea, Measurement.Size.X * Measurement.Size.Y);
        if (bMinimizeMaterials)
            UE_LOG(LogFactorySpawner, Display, TEXT("Material candidate %d: %d floors, %lld total, %lld preferred"),
                   Index + 1, Candidate.Floors.Num(), Measurement.TotalMaterials,
                   Preferred ? Measurement.MaterialCosts.FindRef(Preferred) : 0ll);
        Valid.Add({Index, MoveTemp(Measurement)});
    }
    if (Valid.IsEmpty())
        return false;

    const FMeasuredCandidate* Baseline = nullptr;
    for (const auto& Candidate : Valid)
    {
        const FVector& Size = Candidate.Measurement.Size;
        if (!Candidates[Candidate.Index].bBaseline || Size.X * Size.Y > SmallestBaselineArea * 1.03)
            continue;
        const double LongEdge = FMath::Max(Size.X, Size.Y);
        const double BaselineLongEdge = Baseline ? FMath::Max(Baseline->Measurement.Size.X, Baseline->Measurement.Size.Y) : 0.0;
        if (!Baseline || LongEdge < BaselineLongEdge ||
            (FMath::IsNearlyEqual(LongEdge, BaselineLongEdge) && Candidate.Measurement.BeltLength < Baseline->Measurement.BeltLength))
            Baseline = &Candidate;
    }

    const FMeasuredCandidate* Best = Baseline ? Baseline : &Valid[0];
    if (bMinimizeMaterials)
    {
        const auto IsCheaper = [&](const FBlueprintMeasurement& A, const FBlueprintMeasurement& B)
        {
            if (Preferred)
            {
                const int64 APreferred = A.MaterialCosts.FindRef(Preferred);
                const int64 BPreferred = B.MaterialCosts.FindRef(Preferred);
                if (APreferred != BPreferred)
                    return APreferred < BPreferred;
            }
            if (A.TotalMaterials != B.TotalMaterials)
                return A.TotalMaterials < B.TotalMaterials;
            if (!FMath::IsNearlyEqual(A.BeltLength, B.BeltLength))
                return A.BeltLength < B.BeltLength;
            return A.Size.X * A.Size.Y < B.Size.X * B.Size.Y;
        };
        for (const auto& Candidate : Valid)
            if (!Best || IsCheaper(Candidate.Measurement, Best->Measurement))
                Best = &Candidate;

        const auto& Measurement = Best->Measurement;
        const int32 FloorCount = Measurement.FloorCount;
        TArray<FString> Costs;
        for (const auto& Entry : Measurement.MaterialCosts)
            Costs.Add(FString::Printf(TEXT("%s x%lld"), *UFGItemDescriptor::GetItemName(Entry.Key).ToString(), Entry.Value));
        Costs.Sort();
        MaterialSummary = FString::Printf(TEXT("Minimum materials: %d floors, %d/%d layouts fit, %lld total"),
                                          FloorCount, Valid.Num(), Candidates.Num(), Measurement.TotalMaterials);
        if (Baseline)
        {
            const auto& Original = Baseline->Measurement;
            MaterialSummary += FString::Printf(TEXT(" (original %lld, change %+lld)"), Original.TotalMaterials,
                                                Measurement.TotalMaterials - Original.TotalMaterials);
            if (Preferred)
                MaterialSummary += FString::Printf(TEXT("; %s %lld -> %lld"),
                                                    *UFGItemDescriptor::GetItemName(Preferred).ToString(),
                                                    Original.MaterialCosts.FindRef(Preferred),
                                                    Measurement.MaterialCosts.FindRef(Preferred));
        }
        else if (!FootprintLimit)
            MaterialSummary += TEXT(" (original layout could not be built)");
        MaterialSummary += TEXT("\nBuild materials: ") + FString::Join(Costs, TEXT(", "));
        UE_LOG(LogFactorySpawner, Display, TEXT("Material layout selected: candidate %d\n%s"), Best->Index + 1, *MaterialSummary);
    }
    else if (FootprintLimit)
    {
        const bool bVertical = Production && Production->MaxHeightMeters.IsSet();
        const auto Score = [&](const FMeasuredCandidate& Candidate)
        {
            const auto& Size = Candidate.Measurement.Size;
            const double Area = Size.X * Size.Y;
            const int32 FloorCount = Candidates[Candidate.Index].Floors.Num();
            if (bVertical)
                return TTuple<int32, double, double, double, int64>(0, Area, FloorCount, Candidate.Measurement.BeltLength,
                                                                   Candidate.Measurement.TotalMaterials);
            return TTuple<int32, double, double, double, int64>(Candidates[Candidate.Index].bLocalFuel ? 0 : 1, FloorCount,
                Area, Candidate.Measurement.BeltLength, Candidate.Measurement.TotalMaterials);
        };
        Best = &Valid[0];
        for (const auto& Candidate : Valid)
            if (Score(Candidate) < Score(*Best))
                Best = &Candidate;
    }
    else if (Production && Production->MaxHeightMeters)
    {
        UE_LOG(LogFactorySpawner, Display, TEXT("Vertical layout selected: %d floors, maxHeight %d m"),
               Candidates[Best->Index].Floors.Num(), Production->MaxHeightMeters.GetValue());
    }

    if (FootprintLimit || (Production && Production->Storage))
    {
        const auto Size = Best->Measurement.Size / 100.0;
        const FString Dimensions = FString::Printf(TEXT("Footprint %.2f x %.2f m, height %.2f m, %d floors"),
            Size.X, Size.Y, Size.Z, Best->Measurement.FloorCount);
        if (!MaterialSummary.IsEmpty())
            MaterialSummary += TEXT("\n");
        MaterialSummary += Dimensions;
        UE_LOG(LogFactorySpawner, Display, TEXT("%s"), *Dimensions);
    }
    OutError.Reset();
    if (!bSave)
        return true;

    FLayoutCandidate& Winner = Candidates[Best->Index];
    Floors = MoveTemp(Winner.Floors);
    bMeteredRowFeeds = Winner.bMeteredRowFeeds;
    FBlueprintMeasurement Measurement;
    return GenerateBlueprint(Command, Winner.Rows, true, Measurement, OutError,
                             bMinimizeMaterials ? &Best->Measurement : nullptr);
}

bool FBuildPlanGenerator::GenerateBlueprint(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows,
                                            bool bSave, FBlueprintMeasurement& Measurement, FString& OutError,
                                            const FBlueprintMeasurement* Expected)
{
    bNoSigns = Command.bNoSigns;
    PortSide = Command.PortSide.Get(EPortSide::Right);
    IConsoleVariable* Lightweight = nullptr;
    int32 PreviousLightweightMode = 0;
    ON_SCOPE_EXIT
    {
        if (Lightweight)
            Lightweight->SetWithCurrentPriority(PreviousLightweightMode);
    };

    ON_SCOPE_EXIT
    {
        for (AFGBuildable* Buildable : BuildablesForBlueprint)
        {
            if (IsValid(Buildable))
                Buildable->Destroy();
        }
    };

    if (Production && Production->Storage && !PrepareSupermarket(OutError))
        return false;
    if (!Production && !PlanBiomassSupply(Command, Rows, OutError))
        return false;
    if ((!Production || Production->InternalFuelRate > 0.0) && !PlanGeneratorPipes(Command, Rows, OutError))
        return false;
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
        if (!ProcessRow(Command.Rows[Index], Rows[Index], BiomassOffsets.IsValidIndex(Index) ? BiomassOffsets[Index] : INDEX_NONE, OutError))
            return false;

    if (!bNoFoundations)
    {
        Lightweight = IConsoleManager::Get().FindConsoleVariable(TEXT("FG.AllowLightweightManagement"));
        if (!Lightweight)
        {
            OutError = TEXT("Cannot retain foundation actors for blueprint serialization");
            return false;
        }
        // A foundation converted to a lightweight instance loses the actor path required by the blueprint archive.
        // EndPlay also reads this setting to decide whether to remove the actor from the buildable octree.
        PreviousLightweightMode = Lightweight->GetInt();
        Lightweight->SetWithCurrentPriority(0);
    }
    if (!BuildFloorPlatforms(!bNoFoundations, bSave, OutError) || !BuildExternalPower(OutError))
        return false;
    if (Production && Production->Storage &&
        (!BuildSupermarketStorage(OutError) || (!bNoFoundations && !AddSupermarketFoundations(OutError))))
        return false;
    if (Production ? !BuildProductionLogistics(*Production, OutError) : !ConnectRows(Command, Rows, OutError))
        return false;
    if (!bNoFoundations && (!BuildPortPlatform(OutError) || !BuildRoof(OutError)))
        return false;

    FTransform Origin = FTransform::Identity;
    FBox Bounds(ForceInit);
    const AFGBuildable* Widest = nullptr;
    const AFGBuildable* Longest = nullptr;
    for (AFGBuildable* Buildable : BuildablesForBlueprint)
    {
        FBox ActorBounds = Buildable->GetComponentsBoundingBox(true);
        ActorBounds += Buildable->GetActorLocation();
        if (!Bounds.IsValid || ActorBounds.Min.X < Bounds.Min.X || ActorBounds.Max.X > Bounds.Max.X)
            Widest = Buildable;
        if (!Bounds.IsValid || ActorBounds.Min.Y < Bounds.Min.Y || ActorBounds.Max.Y > Bounds.Max.Y)
            Longest = Buildable;
        Bounds += ActorBounds;
    }
    const FVector Center = Bounds.GetCenter();
    const double OriginZ = bNoFoundations ? 0.0 : -FoundationThickness;
    Origin.SetTranslation(FVector(Center.X, Center.Y, OriginZ));
    const FVector Size = Bounds.GetSize();
    if (FootprintLimit && (Size.X > FootprintLimit->X || Size.Y > FootprintLimit->Y))
    {
        const auto* OuterBuildable = Size.X - FootprintLimit->X >= Size.Y - FootprintLimit->Y ? Widest : Longest;
        OutError = FString::Printf(TEXT("Routed layout is %.2f x %.2f m; maxFootprint is %.0f x %.0f m (outer buildable: %s)."),
            Size.X / 100.0, Size.Y / 100.0, FootprintLimit->X / 100.0, FootprintLimit->Y / 100.0,
            *OuterBuildable->GetClass()->GetName());
        return false;
    }
    if (Production && Production->MaxHeightMeters.IsSet() &&
        Size.Z > Production->MaxHeightMeters.GetValue() * 100.0)
    {
        OutError = FString::Printf(TEXT("Completed layout needs %.2f m including logistics (maxHeight %d m)."),
                                   Size.Z / 100.0, Production->MaxHeightMeters.GetValue());
        return false;
    }
    const FIntVector Dimensions(FMath::Max(1, FMath::CeilToInt(Size.X / FoundationSize)),
                               FMath::Max(1, FMath::CeilToInt(Size.Y / FoundationSize)),
                               FMath::Max(1, FMath::CeilToInt((Bounds.Max.Z - OriginZ) / FoundationSize)));
    Measurement.Size = Size;
    Measurement.FloorCount = Floors.Num();
    if (Production && Production->Storage && !FootprintLimit && !Production->bMinimizeMaterials &&
        !Production->MaxHeightMeters)
    {
        MaterialSummary = FString::Printf(TEXT("Supermarket: %d storage containers, %d floors, %.2f x %.2f x %.2f m"),
            StorageSlots.Num(), Floors.Num(), Size.X / 100, Size.Y / 100, Size.Z / 100);
    }
    for (const AFGBuildable* Buildable : BuildablesForBlueprint)
    {
        if (const auto* Belt = Cast<AFGBuildableConveyorBelt>(Buildable))
            Measurement.BeltLength += Belt->GetLength();
        Measurement.Lifts += Buildable->IsA<AFGBuildableConveyorLift>();
    }
    if (bSave)
        UE_LOG(LogFactorySpawner, Display,
            TEXT("Blueprint layout compact=%d noFoundations=%d: %.2f x %.2f x %.2f m, %.2f m of belt, %d lifts, %d buildables"),
            bCompact, bNoFoundations, Size.X / 100, Size.Y / 100, Size.Z / 100, Measurement.BeltLength / 100,
            Measurement.Lifts, BuildablesForBlueprint.Num());

    AFGBlueprintSubsystem* BlueprintSubsystem = AFGBlueprintSubsystem::Get(World);
    if (Production && Production->bMinimizeMaterials)
    {
        TArray<FBlueprintItemAmount> Cost;
        BlueprintSubsystem->CalculateBlueprintCost(BuildablesForBlueprint, Cost);
        for (const FBlueprintItemAmount& Item : Cost)
        {
            Measurement.MaterialCosts.FindOrAdd(Item.ItemClass) += Item.Amount;
            Measurement.TotalMaterials += Item.Amount;
        }
        if (Expected && !Measurement.MaterialCosts.OrderIndependentCompareEqual(Expected->MaterialCosts))
        {
            OutError = TEXT("Rebuilt layout has a different material cost than the measured candidate");
            return false;
        }
    }
    if (!bSave)
        return true;

    FBlueprintRecord Record;
    UFGBlueprintDescriptor* ExistingDescriptor = BlueprintSubsystem->GetBlueprintDescriptorByNameString(Command.BlueprintName);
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
        Record.BlueprintName = Command.BlueprintName;
        Record.Color = FLinearColor::White;
    }

    TSubclassOf<UFGItemDescriptor> SingleProduct;
    Record.BlueprintDescription = DescribeBlueprint(Command, Rows, Record.BlueprintDescription, SingleProduct);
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
        else if (const auto* Generator = Command.Rows.FindByPredicate([](const FFactoryCommandToken& Row)
        {
            return Row.MachineType == EBuildable::BiomassGenerator || Row.MachineType == EBuildable::CoalGenerator ||
                Row.MachineType == EBuildable::FuelGenerator || Row.MachineType == EBuildable::NuclearReactor;
        }))
            Icon = GetBlueprintBuildingIcon(World, Cache, Generator->MachineType);
        else if (SingleProduct)
            Icon.Id = GetBlueprintItemIcon(World, SingleProduct);

        Record.IconID = Icon.Id;
        if (!ExistingDescriptor)
            Record.Color = Icon.Color.Get(Record.Color);
    }

    const FBlueprintHeader Header =
        BlueprintSubsystem->WriteBlueprintToArchive(Record, Origin, BuildablesForBlueprint, Dimensions);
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

bool FBuildPlanGenerator::PrepareRow(const FFactoryCommandToken& RowConfig, int32 RowIndex, FPreparedRow& Row,
                                     FString& OutError)
{
    const FMachineConfig& Config = MachineConfigList[RowConfig.MachineType];
    int32 InputVariant = 0, OutputVariant = 0;
    TSubclassOf<UFGRecipe> RecipeClass;

    if (Production)
        RecipeClass = Production->Rows[RowIndex].Recipe;
    else if (RowConfig.Recipe.IsSet() && RowConfig.MachineType != EBuildable::BiomassGenerator &&
        RowConfig.MachineType != EBuildable::CoalGenerator &&
        RowConfig.MachineType != EBuildable::FuelGenerator && RowConfig.MachineType != EBuildable::NuclearReactor)
    {
        TSubclassOf<AFGBuildableManufacturer> MachineClass =
            Cache->GetBuildableClass<AFGBuildableManufacturer>(RowConfig.MachineType);
        RecipeClass = Cache->GetRecipeClass(RowConfig.Recipe.GetValue(), MachineClass, World);
        if (!RecipeClass)
        {
            OutError = FString::Printf(TEXT("Recipe '%s' is not available on row %d"), **RowConfig.Recipe,
                                       RowIndex + 1);
            return false;
        }

    }

    if (RecipeClass)
    {
        const UFGRecipe* Recipe = RecipeClass.GetDefaultObject();
        int32 SolidIn = 0, LiquidIn = 0, SolidOut = 0, LiquidOut = 0;
        for (const FItemAmount& Item : Recipe->GetIngredients())
            UFGItemDescriptor::GetForm(Item.ItemClass) == EResourceForm::RF_SOLID ? ++SolidIn : ++LiquidIn;
        for (const FItemAmount& Item : Recipe->GetProducts())
            UFGItemDescriptor::GetForm(Item.ItemClass) == EResourceForm::RF_SOLID ? ++SolidOut : ++LiquidOut;

        const FMachineConnections& DefaultInput = Config.InputConnections[0];
        const FMachineConnections& DefaultOutput = Config.OutputConnections[0];
        InputVariant = GetPortVariantIndex(DefaultInput.Belt.Num(), DefaultInput.Pipe.Num(), SolidIn, LiquidIn);
        OutputVariant = GetPortVariantIndex(DefaultOutput.Belt.Num(), DefaultOutput.Pipe.Num(), SolidOut, LiquidOut);
        if (Production)
        {
            const auto SelectVariant = [](const TArray<FMachineConnections>& Variants, int32 Solid, int32 Fluid)
            {
                const int32 Exact = Variants.IndexOfByPredicate([=](const FMachineConnections& Variant)
                {
                    return Variant.Belt.Num() == Solid && Variant.Pipe.Num() == Fluid;
                });
                if (Exact != INDEX_NONE)
                    return Exact;
                return Variants.IndexOfByPredicate([=](const FMachineConnections& Variant)
                {
                    return Variant.Belt.Num() >= Solid && Variant.Pipe.Num() >= Fluid;
                });
            };
            InputVariant = SelectVariant(Config.InputConnections, SolidIn, LiquidIn);
            OutputVariant = SelectVariant(Config.OutputConnections, SolidOut, LiquidOut);
            if (InputVariant == INDEX_NONE || OutputVariant == INDEX_NONE)
            {
                OutError = FString::Printf(TEXT("No layout supports all ports on %s"), *RecipeClass->GetName());
                return false;
            }
        }
        else
        {
            if (!Config.InputConnections.IsValidIndex(InputVariant))
                InputVariant = 0;
            if (!Config.OutputConnections.IsValidIndex(OutputVariant))
                OutputVariant = 0;
        }
    }

    Row = {&Config, &Config.InputConnections[InputVariant], &Config.OutputConnections[OutputVariant],
           RecipeClass, FVector2D::ZeroVector, RowConfig.Floor};
    return true;
}

bool FBuildPlanGenerator::PlanBiomassSupply(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows,
                                           FString& OutError)
{
    TArray<int32> BiomassRows;
    for (int32 Index = 0; Index < Command.Rows.Num(); ++Index)
        if (Command.Rows[Index].MachineType == EBuildable::BiomassGenerator)
            BiomassRows.Add(Index);
    if (BiomassRows.IsEmpty())
        return true;

    const auto Generator = Cache->GetBuildableClass<AFGBuildableGeneratorFuel>(EBuildable::BiomassGenerator);
    if (!Generator)
    {
        OutError = TEXT("Could not load the biomass generator.");
        return false;
    }
    const auto* Defaults = Generator.GetDefaultObject();
    const auto Fuels = Defaults->GetDefaultFuelClasses();
    const auto* SolidBiofuel = Fuels.FindByPredicate([](const auto& Fuel)
    {
        return Fuel.GetAssetName() == TEXT("Desc_Biofuel_C");
    });
    const TSubclassOf<UFGItemDescriptor> Fuel = SolidBiofuel ? SolidBiofuel->LoadSynchronous() : nullptr;
    const double Energy = Fuel ? UFGItemDescriptor::GetEnergyValue(Fuel) : 0.0;
    const double Capacity = Defaults->GetDefaultPowerProductionCapacity();
    if (Energy <= 0.0 || Capacity <= 0.0)
    {
        OutError = TEXT("Could not determine the biomass generator's solid biofuel consumption.");
        return false;
    }
    BiomassFuelRate = 60.0 * Capacity / Energy;
    BiomassLaneSize = FMath::FloorToInt(BeltItemsPerMinute(Command.BeltTier.Get(1)) / BiomassFuelRate + KINDA_SMALL_NUMBER);
    if (BiomassLaneSize < 1)
    {
        OutError = TEXT("The selected belt cannot feed even one biomass generator at full load.");
        return false;
    }

    BiomassRows.StableSort([&](int32 A, int32 B) { return Rows[A].Floor < Rows[B].Floor; });
    BiomassOffsets.Init(INDEX_NONE, Command.Rows.Num());
    int64 Offset = 0;
    for (const int32 Index : BiomassRows)
    {
        if (Offset + Command.Rows[Index].Count > MAX_int32)
        {
            OutError = TEXT("Too many biomass generators.");
            return false;
        }
        BiomassOffsets[Index] = Offset;
        Offset += Command.Rows[Index].Count;
    }
    return true;
}

bool FBuildPlanGenerator::ProcessRow(const FFactoryCommandToken& RowConfig, const FPreparedRow& Row, int64 BiomassOffset,
                                    FString& OutError)
{
    const FMachineConfig& Config = *Row.Machine;
    const FMachineConnections& InputConn = *Row.Input;
    const FMachineConnections& OutputConn = *Row.Output;
    FFloorLayout& Floor = Floors.FindOrAdd(Row.Floor);
    if (Production || FootprintLimit)
    {
        XCursor = Row.Position.X;
        YCursor = Row.Position.Y;
    }
    else
    {
        Floor.DeckZ = (Row.Floor - 1) * FloorHeight;
        YCursor = Floor.Footprint.bIsValid ? Floor.YCursor + InputConn.Length * 100.0 : 0;
        XCursor = Config.Width * 50.0;
        const double LeftEdge = RowConfig.MachineType == EBuildable::BiomassGenerator ? 0.0 : -100.0;
        Floor.Footprint += FVector2D(LeftEdge, YCursor - FMath::Max(double(InputConn.Length), Config.Length / 2.0) * 100.0);
        Floor.Footprint += FVector2D(Config.Width * 100.0 * RowConfig.Count + 100,
                                    YCursor + FMath::Max(double(OutputConn.Length), Config.Length / 2.0) * 100.0);
        Floor.YCursor = YCursor + OutputConn.Length * 100.0;
    }
    RowZ = Floor.DeckZ;
    bRowTurned = Row.bTurned;

    RowConveyors.Add({Row.Floor, Row.InputAisleY, Row.OutputAisleY});
    const int32 FirstBuildable = BuildablesForBlueprint.Num();
    const double Pitch = Row.MachinePitch > 0 ? Row.MachinePitch : Config.Width * 100.0;
    const int32 RowIndex = RowConveyors.Num() - 1;
    PlaceMachines(RowConfig, Row.Recipe, Pitch, Config.Length * 100, InputConn, OutputConn, BiomassOffset,
                  GeneratorRowLanes.IsValidIndex(RowIndex) ? &GeneratorRowLanes[RowIndex] : nullptr);
    bRowTurned = false;
    CachedPowerConnections.LastMachine = CachedPowerConnections.LastPole = nullptr;
    if (bBuildFailed)
    {
        OutError = FString::Printf(TEXT("Could not build machine row %d on floor %d"), RowConveyors.Num(), Row.Floor);
        return false;
    }
    for (int32 Index = FirstBuildable; Index < BuildablesForBlueprint.Num(); ++Index)
    {
        const AFGBuildable* Buildable = BuildablesForBlueprint[Index];
        if (Buildable->GetActorLocation().Z == RowZ && Buildable->IsA<AFGBuildableFactory>())
        {
            const FBox Bounds = Buildable->GetComponentsBoundingBox(true);
            if (Bounds.IsValid)
            {
                Floor.Top = FMath::Max(Floor.Top, Bounds.Max.Z);
                if (Production || FootprintLimit)
                    MachineClearances.Add(Bounds.ExpandBy(FVector(65.0, 65.0, 60.0)));
            }
        }
    }
    return true;
}

void FBuildPlanGenerator::PlaceMachines(const FFactoryCommandToken& RowConfig, TSubclassOf<UFGRecipe> Recipe,
                                        double Width, int32 Length, const FMachineConnections& InputConnections,
                                        const FMachineConnections& OutputConnections, int64 BiomassOffset,
                                        const TArray<int32>* PipeLanes)
{
    ConnectionQueue.Input.Empty();
    ConnectionQueue.Output.Empty();
    ConnectionQueue.PipeInput.Empty();
    ConnectionQueue.PipeOutput.Empty();

    TArray<TArray<FMachineBeltInlet>> ProductionInlets;
    if (Recipe && RowConfig.MachineType != EBuildable::ResourceSink)
        ProductionInlets.SetNum(InputConnections.Belt.Num());
    for (int32 i = 0; i < RowConfig.Count && !bBuildFailed; ++i)
    {
        const int32 BiomassLane = BiomassOffset == INDEX_NONE ? INDEX_NONE
            : static_cast<int32>((BiomassOffset + i) / BiomassLaneSize);
        const int32 Lane = PipeLanes && PipeLanes->IsValidIndex(i) ? (*PipeLanes)[i] : INDEX_NONE;
        const bool bNewSection = Lane != INDEX_NONE && (i == 0 || Lane != (*PipeLanes)[i - 1]);
        CalculateMachineSetup(RowConfig.MachineType, Recipe, RowConfig.ClockPercent, Width, Length,
                              InputConnections, OutputConnections, i == 0, i % 2 == 0, i == RowConfig.Count - 1,
                              BiomassLane, Lane, bNewSection, ProductionInlets);
        XCursor += bRowTurned ? -Width : Width;
    }

    if (bBuildFailed)
        return;
    auto& RowInputs = RowConveyors.Last().Inputs;
    for (auto& Inlets : ProductionInlets)
    {
        auto* MachinePort = Inlets[0].Port;
        const int32 PreviousCount = RowInputs.Num();
        RecordRowPort(MachinePort, {MachinePort}, EFactoryConnectionDirection::FCD_INPUT,
                      Recipe.GetDefaultObject()->GetIngredients(), RowInputs);
        if (RowInputs.Num() == PreviousCount)
            continue;
        Inlets.Sort([](const FMachineBeltInlet& A, const FMachineBeltInlet& B)
        {
            return A.SplitterPosition.X < B.SplitterPosition.X;
        });
        double RatePerMachine = 0.0;
        if (Production)
        {
            const auto& Demands = Production->Rows[RowConveyors.Num() - 1].Inputs;
            const FString ItemName = RowInputs.Last().Item->GetName();
            if (const auto* Demand = Demands.FindByPredicate([&](const FProductionAmount& Amount) { return Amount.Item == ItemName; }))
                RatePerMachine = Demand->PerMinute / Inlets.Num();
        }
        const int32 ManifoldTier = bMeteredRowFeeds && Inlets.Num() >= 4
            ? FindMeterBeltTier(RatePerMachine, Production->BeltTier) : 0;
        RowInputs.Last().Connection = BuildRowBeltInlet(Inlets, RatePerMachine, ManifoldTier);
        if (!RowInputs.Last().Connection)
        {
            bBuildFailed = true;
            return;
        }
    }
}

void FBuildPlanGenerator::CalculateMachineSetup(EBuildable MachineType, TSubclassOf<UFGRecipe> Recipe,
                                                const TOptional<float>& Underclock, double Width, int32 Length,
                                                const FMachineConnections& InputConnections,
                                                const FMachineConnections& OutputConnections, bool bFirstUnitInRow,
                                                bool bEvenIndex, bool bLastIndex, int32 BiomassLane,
                                                int32 GeneratorPipeLane, bool bNewPipeSection,
                                                TArray<TArray<FMachineBeltInlet>>& ProductionInlets)
{
    UFGPowerConnectionComponent* MachinePowerConn;
    TArray<UFGFactoryConnectionComponent*> MachineBeltConn;
    TArray<UFGPipeConnectionComponent*> MachinePipeConn;
    const FVector MachineLocation(XCursor, YCursor, RowZ);
    const auto Relative = [&](double X, double Y, double Z)
    {
        return MachineLocation + (bRowTurned ? FVector(-X, -Y, Z) : FVector(X, Y, Z));
    };
    const bool bUseMachinePorts = bCompact && Recipe && bFirstUnitInRow && bLastIndex;
    if (!SpawnMachine(MachineLocation, MachineType, Recipe, Underclock, MachinePowerConn, MachineBeltConn,
                      MachinePipeConn) || !MachinePowerConn)
    {
        bBuildFailed = true;
        return;
    }

    if (!bEvenIndex)
    {
        if (bLastIndex && CachedPowerConnections.LastPole)
            SpawnWireAndConnect(CachedPowerConnections.LastPole, MachinePowerConn);
        else
            CachedPowerConnections.LastMachine = MachinePowerConn;
    }
    else
    {
        FVector PoleLocation = Relative(-Width / 2.0, -Length / 2.0, 0);
        UFGPowerConnectionComponent* Pole = SpawnPowerPole(PoleLocation);
        SpawnWireAndConnect(Pole, MachinePowerConn);

        if (bFirstUnitInRow)
        {
            if (!FirstMachinePole)
                FirstMachinePole = Pole;
            if (CachedPowerConnections.FirstPole)
                WirePowerRoute(CachedPowerConnections.FirstPole, Pole);
            CachedPowerConnections.FirstPole = Pole;
        }
        else
        {
            if (CachedPowerConnections.LastMachine)
                SpawnWireAndConnect(Pole, CachedPowerConnections.LastMachine);
            if (CachedPowerConnections.LastPole)
                SpawnWireAndConnect(Pole, CachedPowerConnections.LastPole);
        }
        CachedPowerConnections.LastPole = Pole;
    }

    if (MachineType == EBuildable::ResourceSink)
    {
        auto** Inlet = MachineBeltConn.FindByPredicate([](const auto* Port)
        {
            return Port->GetDirection() == EFactoryConnectionDirection::FCD_INPUT;
        });
        if (!Inlet)
            bBuildFailed = true;
        else
            for (const auto& Input : Production->Rows[RowConveyors.Num() - 1].Inputs)
                RowConveyors.Last().Inputs.Add({Production->Items.FindChecked(Input.Item), *Inlet});
        return;
    }

    for (int32 PortIndex = 0; PortIndex < InputConnections.Belt.Num(); ++PortIndex)
    {
        const FConnector& Conn = InputConnections.Belt[PortIndex];
        const FVector Loc = Relative(Conn.LocationX * 100, -InputConnections.Length * 100 + 200, 100 + Conn.LocationY * 100);
        if (ProductionInlets.IsValidIndex(PortIndex))
        {
            if (!MachineBeltConn.IsValidIndex(Conn.Index))
            {
                bBuildFailed = true;
                return;
            }
            ProductionInlets[PortIndex].Add({MachineBeltConn[Conn.Index], Loc});
            continue;
        }
        if (bUseMachinePorts && MachineBeltConn.IsValidIndex(Conn.Index))
        {
            RecordRowPort(MachineBeltConn[Conn.Index], {MachineBeltConn[Conn.Index]}, EFactoryConnectionDirection::FCD_INPUT,
                          Recipe.GetDefaultObject()->GetIngredients(), RowConveyors.Last().Inputs);
            continue;
        }
        TArray<UFGFactoryConnectionComponent*> Splitter = SpawnSplitterOrMerger(Loc, EBuildable::Splitter, bRowTurned);
        if (Splitter.Num() < 4 || !MachineBeltConn.IsValidIndex(Conn.Index))
        {
            bBuildFailed = true;
            return;
        }

        const bool bNewBiomassSection = BiomassLane != INDEX_NONE &&
            (bFirstUnitInRow || BiomassSections.Last().Lane != BiomassLane);
        if (bNewBiomassSection)
            ConnectionQueue.Input.Empty();
        else if (!bFirstUnitInRow)
        {
            UFGFactoryConnectionComponent* Prev;
            if (ConnectionQueue.Input.Dequeue(Prev))
                SpawnLiftOrBeltAndConnect(Prev, Splitter[1]);
        }
        ConnectionQueue.Input.Enqueue(Splitter[0]);
        SpawnLiftOrBeltAndConnect(Splitter[3], MachineBeltConn[Conn.Index]);
        if (bNewBiomassSection)
            BiomassSections.Add({BiomassLane, 1, Splitter[1], Splitter[2]});
        else if (BiomassLane != INDEX_NONE)
            ++BiomassSections.Last().GeneratorCount;
        if (bFirstUnitInRow && (MachineType == EBuildable::CoalGenerator || MachineType == EBuildable::NuclearReactor))
            RowConveyors.Last().GeneratorSolidPort = Splitter[1];
        if (bFirstUnitInRow && Recipe)
        {
            RecordRowPort(MachineBeltConn[Conn.Index], Splitter, EFactoryConnectionDirection::FCD_INPUT,
                          Recipe->GetDefaultObject<UFGRecipe>()->GetIngredients(), RowConveyors.Last().Inputs);
        }
    }

    // NuclearReactor outputs are at the input side
    for (const FConnector& Conn : OutputConnections.Belt)
    {
        int32 YOffset = MachineType == EBuildable::NuclearReactor ? -InputConnections.Length * 100 + 200
                                                                  : OutputConnections.Length * 100 - 200;
        if (bUseMachinePorts && MachineBeltConn.IsValidIndex(Conn.Index))
        {
            RecordRowPort(MachineBeltConn[Conn.Index], {MachineBeltConn[Conn.Index]}, EFactoryConnectionDirection::FCD_OUTPUT,
                          Recipe.GetDefaultObject()->GetProducts(), RowConveyors.Last().Outputs);
            continue;
        }
        FVector Loc = Relative(Conn.LocationX * 100, YOffset, 100 + Conn.LocationY * 100);
        TArray<UFGFactoryConnectionComponent*> Merger = SpawnSplitterOrMerger(Loc, EBuildable::Merger, bRowTurned);
        if (Merger.Num() < 4 || !MachineBeltConn.IsValidIndex(Conn.Index))
        {
            bBuildFailed = true;
            return;
        }

        if (!bFirstUnitInRow)
        {
            UFGFactoryConnectionComponent* Prev;
            if (ConnectionQueue.Output.Dequeue(Prev))
                SpawnLiftOrBeltAndConnect(Merger[1], Prev);
        }
        ConnectionQueue.Output.Enqueue(Merger[0]);
        if (bFirstUnitInRow && MachineType == EBuildable::NuclearReactor)
        {
            for (auto* Port : Merger)
                if (Port->GetDirection() == EFactoryConnectionDirection::FCD_OUTPUT)
                    RowConveyors.Last().NuclearWaste = Port;
        }
        SpawnLiftOrBeltAndConnect(MachineBeltConn[Conn.Index],
                                  MachineType == EBuildable::NuclearReactor ? Merger[3] : Merger[2]);
        if (bFirstUnitInRow && Recipe)
        {
            RecordRowPort(MachineBeltConn[Conn.Index], Merger, EFactoryConnectionDirection::FCD_OUTPUT,
                          Recipe->GetDefaultObject<UFGRecipe>()->GetProducts(), RowConveyors.Last().Outputs);
        }
    }

    for (const FConnector& Conn : InputConnections.Pipe)
    {
        if (bUseMachinePorts && MachinePipeConn.IsValidIndex(Conn.Index))
        {
            auto* Port = MachinePipeConn[Conn.Index];
            RecordPipePort(Port, Port, Recipe.GetDefaultObject()->GetIngredients(), RowConveyors.Last().PipeInputs);
            continue;
        }
        FVector Loc = Relative(Conn.LocationX * 100, -InputConnections.Length * 100 + 200, 175 + Conn.LocationY * 100);
        TArray<UFGPipeConnectionComponent*> Cross = SpawnPipeCross(Loc, FRotator(0, bRowTurned ? 180 : 0, 0));
        if (Cross.Num() < 4 || !MachinePipeConn.IsValidIndex(Conn.Index))
        {
            bBuildFailed = true;
            return;
        }

        if (bNewPipeSection)
        {
            ConnectionQueue.PipeInput.Empty();
            GeneratorPipeLanes[GeneratorPipeLane].Sections.Add(Cross[3]);
        }
        else if (!bFirstUnitInRow)
        {
            UFGPipeConnectionComponent* Prev;
            if (ConnectionQueue.PipeInput.Dequeue(Prev))
                SpawnPipeAndConnect(Prev, Cross[3]);
        }
        ConnectionQueue.PipeInput.Enqueue(Cross[0]);
        SpawnPipeAndConnect(Cross[1], MachinePipeConn[Conn.Index]);
        if (bFirstUnitInRow && Recipe)
            RecordPipePort(MachinePipeConn[Conn.Index], Cross[3], Recipe.GetDefaultObject()->GetIngredients(),
                           RowConveyors.Last().PipeInputs);
    }

    for (const FConnector& Conn : OutputConnections.Pipe)
    {
        if (bUseMachinePorts && MachinePipeConn.IsValidIndex(Conn.Index))
        {
            auto* Port = MachinePipeConn[Conn.Index];
            RecordPipePort(Port, Port, Recipe.GetDefaultObject()->GetProducts(), RowConveyors.Last().PipeOutputs);
            continue;
        }
        FVector Loc = Relative(Conn.LocationX * 100, OutputConnections.Length * 100 - 200, 175 + Conn.LocationY * 100);
        TArray<UFGPipeConnectionComponent*> Cross = SpawnPipeCross(Loc, FRotator(0, bRowTurned ? 180 : 0, 0));
        if (Cross.Num() < 4 || !MachinePipeConn.IsValidIndex(Conn.Index))
        {
            bBuildFailed = true;
            return;
        }

        if (!bFirstUnitInRow)
        {
            UFGPipeConnectionComponent* Prev;
            if (ConnectionQueue.PipeOutput.Dequeue(Prev))
                SpawnPipeAndConnect(Prev, Cross[3]);
        }
        ConnectionQueue.PipeOutput.Enqueue(Cross[0]);
        SpawnPipeAndConnect(MachinePipeConn[Conn.Index], Cross[2]);
        if (bFirstUnitInRow && Recipe)
            RecordPipePort(MachinePipeConn[Conn.Index], Cross[3], Recipe.GetDefaultObject()->GetProducts(),
                           RowConveyors.Last().PipeOutputs);
    }
}

void FBuildPlanGenerator::SpawnWireAndConnect(UFGPowerConnectionComponent* A, UFGPowerConnectionComponent* B)
{
    TSubclassOf<AFGBuildableWire> PowerLineClass = Cache->GetBuildableClass<AFGBuildableWire>(EBuildable::PowerLine);
    AFGBuildableWire* Wire = A && B ? World->SpawnActor<AFGBuildableWire>(PowerLineClass, FTransform::Identity) : nullptr;
    if (!Wire)
    {
        bBuildFailed = true;
        return;
    }
    BuildablesForBlueprint.Add(Wire);
    if (A->GetNumFreeConnections() <= 0 || B->GetNumFreeConnections() <= 0 || !Wire->Connect(A, B))
        bBuildFailed = true;
}

UFGPowerConnectionComponent* FBuildPlanGenerator::SpawnPowerPole(const FVector& Location)
{
    const FTransform UnitTransform = MoveTransform(Location);
    TSubclassOf<AFGBuildablePowerPole> PowerPoleClass =
        Cache->GetBuildableClass<AFGBuildablePowerPole>(EBuildable::PowerPole);
    AFGBuildablePowerPole* SpawnedPowerPole = World->SpawnActor<AFGBuildablePowerPole>(PowerPoleClass, UnitTransform);
    if (!SpawnedPowerPole)
        return nullptr;
    BuildablesForBlueprint.Add(SpawnedPowerPole);
    UFGPowerConnectionComponent* PolePowerConnection = SpawnedPowerPole->GetPowerConnection(0);
    return PolePowerConnection;
}

AFGBuildable* FBuildPlanGenerator::SpawnMachine(const FVector& Location, EBuildable MachineType,
                                                  TSubclassOf<UFGRecipe> Recipe, const TOptional<float>& Underclock,
                                       UFGPowerConnectionComponent*& outPowerConn,
                                       TArray<UFGFactoryConnectionComponent*>& outBeltConn,
                                       TArray<UFGPipeConnectionComponent*>& outPipeConn)
{
    const bool bReverseMachine = MachineType == EBuildable::OilRefinery || MachineType == EBuildable::CoalGenerator ||
                                MachineType == EBuildable::NuclearReactor || MachineType == EBuildable::BiomassGenerator;
    const FTransform Transform = MoveTransform(Location, bReverseMachine != bRowTurned);

    AFGBuildable* Spawned = nullptr;

    if (MachineType == EBuildable::BiomassGenerator || MachineType == EBuildable::CoalGenerator ||
        MachineType == EBuildable::FuelGenerator || MachineType == EBuildable::NuclearReactor ||
        MachineType == EBuildable::ResourceSink)
    {
        TSubclassOf<AFGBuildableFactory> Class = Cache->GetBuildableClass<AFGBuildableFactory>(MachineType);
        Spawned = World->SpawnActor<AFGBuildableFactory>(Class, Transform);
    }
    else
    {
        TSubclassOf<AFGBuildableManufacturer> ManClass =
            Cache->GetBuildableClass<AFGBuildableManufacturer>(MachineType);
        AFGBuildableManufacturer* Man = World->SpawnActor<AFGBuildableManufacturer>(ManClass, Transform);
        if (Man && Recipe)
        {
            Man->SetRecipe(Recipe);
            if (Man->GetCurrentRecipe() != Recipe)
            {
                UE_LOG(LogFactorySpawner, Error, TEXT("%s rejected recipe %s"), *GetNameSafe(Man), *GetNameSafe(Recipe.Get()));
                BuildablesForBlueprint.Add(Man);
                return nullptr;
            }
            if (Production)
            {
                const FItemAmount& Stock = Production->Rows[RowConveyors.Num() - 1].StartupStock;
                auto* Inventory = Man->GetInputInventory();
                if (Stock.Amount > 0 &&
                    (!Inventory || Inventory->AddStack(FInventoryStack(Stock.Amount, Stock.ItemClass)) != Stock.Amount))
                {
                    UE_LOG(LogFactorySpawner, Error, TEXT("Could not add %d %s to %s"),
                        Stock.Amount, *GetNameSafe(Stock.ItemClass.Get()), *GetNameSafe(Man));
                    BuildablesForBlueprint.Add(Man);
                    return nullptr;
                }
            }
            if (Underclock.IsSet() && Production)
                Man->SetPendingPotential(Underclock.GetValue() / 100.0f);
            else if (Underclock.IsSet() && RCO && Player)
                RCO->Server_PasteSettings(Man, Player, Recipe, Underclock.GetValue() / 100.0f, 1.0f, nullptr, nullptr);
        }
        Spawned = Man;
    }

    if (!Spawned)
        return nullptr;

    BuildablesForBlueprint.Add(Spawned);

    TArray<UFGPowerConnectionComponent*> PowerConns = GetConnections<UFGPowerConnectionComponent>(Spawned);
    outPowerConn = PowerConns.IsEmpty() ? nullptr : PowerConns[0];
    outBeltConn = GetConnections<UFGFactoryConnectionComponent>(Spawned);
    outPipeConn = GetConnections<UFGPipeConnectionComponent>(Spawned);
    return Spawned;
}

TArray<UFGFactoryConnectionComponent*> FBuildPlanGenerator::SpawnSplitterOrMerger(const FVector& Location,
    EBuildable SplitterOrMerger, bool bTurned, TOptional<double> Yaw)
{
    const bool bFlip = (SplitterOrMerger == EBuildable::Merger) != bTurned;
    TSubclassOf<AFGBuildable> Class = Cache->GetBuildableClass<AFGBuildable>(SplitterOrMerger);
    const FTransform UnitTransform = Yaw.IsSet() ? FTransform(FRotator(0, Yaw.GetValue(), 0), Location)
                                                  : MoveTransform(Location, bFlip);
    AFGBuildable* Spawned = World->SpawnActor<AFGBuildable>(Class, UnitTransform);
    if (!Spawned)
        return {};
    BuildablesForBlueprint.Add(Spawned);
    return GetConnections<UFGFactoryConnectionComponent>(Spawned);
}

void FBuildPlanGenerator::SpawnLiftOrBeltAndConnect(UFGFactoryConnectionComponent* From,
                                                    UFGFactoryConnectionComponent* To)
{
    FVector FromLoc = From->GetComponentLocation();
    FVector ToLoc = To->GetComponentLocation();
    FVector ConnDistance = FromLoc - ToLoc;

    // Calculate absolute component distances
    const float DZ = FMath::Abs(ConnDistance.Z);
    const float DX = FMath::Abs(ConnDistance.X);
    const float DY = FMath::Abs(ConnDistance.Y);

    // Quantum encoder has an input port that is further away and we need a belt instead of a lift
    // Lift needs some height difference and not too far apart horizontally
    const float MinVerticalForLift = 400.0f;
    const float MaxHorizontalForLift = 600.0f;

    const bool bUseLift = (DZ >= MinVerticalForLift) && (DX <= MaxHorizontalForLift) && (DY <= MaxHorizontalForLift);

    if (bUseLift)
    {
        SpawnLiftAndConnect(From, To);
    }
    else
    {
        SpawnBeltAndConnect(From, To);
    }
}

bool FBuildPlanGenerator::CanRunBeltDirectly(const UFGFactoryConnectionComponent* From,
                                             const UFGFactoryConnectionComponent* To) const
{
    const FVector Start = From->GetComponentLocation();
    const FVector End = To->GetComponentLocation();
    const double Distance = FVector::Distance(Start, End);
    if (Distance > 12000.0)
        return false;

    FBox Span(Start, Start);
    Span += End;
    Span = Span.ExpandBy(ConveyorApproachMax);
    TArray<const FBox*, TInlineAllocator<32>> Obstacles;
    for (const FBox& Box : MachineClearances)
        if (Box.Intersect(Span))
            Obstacles.Add(&Box);
    if (Obstacles.IsEmpty())
        return true;

    const double Approach = FMath::Min(Distance * 0.65, ConveyorApproachMax);
    const FVector StartTangent = From->GetConnectorNormal() * Approach;
    const FVector EndTangent = -To->GetConnectorNormal() * Approach;
    const int32 Steps = FMath::Max(3, FMath::CeilToInt(Distance / 200.0));
    FVector Previous = Start;
    for (int32 Step = 1; Step <= Steps; ++Step)
    {
        const FVector Point = FMath::CubicInterp(Start, StartTangent, End, EndTangent, double(Step) / Steps);
        const FVector Direction = Point - Previous;
        if (Obstacles.ContainsByPredicate([&](const FBox* Box)
        {
            return FMath::LineBoxIntersection(*Box, Previous, Point, Direction);
        }))
            return false;
        Previous = Point;
    }
    return true;
}

bool FBuildPlanGenerator::CanRunBeltViaAisle(const FVector& Start, const FVector& End, double TrackX,
                                                double StartY, double EndY) const
{
    const auto Route = MakeConveyorRoute(Start, End, TrackX, StartY, EndY);
    for (int32 Index = 1; Index < Route.Num(); ++Index)
    {
        if (MachineClearances.ContainsByPredicate([&](const FBox& Box)
        {
            return FMath::LineBoxIntersection(Box, Route[Index - 1], Route[Index], Route[Index] - Route[Index - 1]);
        }))
            return false;
    }
    return true;
}

bool FBuildPlanGenerator::SpawnBeltAndConnect(UFGFactoryConnectionComponent* From, UFGFactoryConnectionComponent* To,
                                                 TOptional<double> BypassX, TOptional<double> FromAisleY,
                                                 TOptional<double> ToAisleY, bool bShortApproach, int32 BeltTier)
{
    if (!From || !To || From->GetConnection() || To->GetConnection())
    {
        bBuildFailed = true;
        return false;
    }

    const auto BeltClass = BeltTier > 0 ? Cache->GetBeltClassForTier(BeltTier)
                                        : Cache->GetBuildableClass<AFGBuildableConveyorBelt>(EBuildable::Belt);
    const FVector FromLoc = From->GetComponentLocation();
    const FVector ToLoc = To->GetComponentLocation();
    const FTransform BeltTransform(From->GetConnectorNormal().Rotation(), FromLoc);
    auto* Belt = BeltClass ? World->SpawnActorDeferred<AFGBuildableConveyorBelt>(BeltClass, BeltTransform,
        nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn) : nullptr;
    if (!Belt)
    {
        bBuildFailed = true;
        return false;
    }

    // Set the final shape before BeginPlay registers the belt with the buildable subsystem.
    TArray<FSplinePointData>& SplinePoints = *Belt->GetMutableSplinePointData();
    SplinePoints.Reset(4);
    const auto AddPoint = [&](const FVector& Location, const FVector& Tangent)
    {
        SplinePoints.Emplace(BeltTransform.InverseTransformPosition(Location),
                             BeltTransform.InverseTransformVectorNoScale(Tangent));
    };

    if (BypassX && (FromAisleY || ToAisleY || FMath::Abs(FromLoc.Y - ToLoc.Y) >= 300.0))
    {
        const double StartY = FromAisleY.Get(FromLoc.Y);
        const double EndY = ToAisleY.Get(ToLoc.Y);
        const auto Route = MakeConveyorRoute(FromLoc, ToLoc, *BypassX, StartY, EndY);
        AddPoint(FromLoc, From->GetConnectorNormal() * FMath::Min(220.0, FVector::Dist(Route[0], Route[1]) * 0.65));
        for (int32 Index = 1; Index + 1 < Route.Num(); ++Index)
        {
            const FVector Before = Route[Index] - Route[Index - 1];
            const FVector After = Route[Index + 1] - Route[Index];
            const double Radius = FMath::Min(220.0, 0.5 * FMath::Min(Before.Size(), After.Size()));
            AddPoint(Route[Index], (Before.GetSafeNormal() + After.GetSafeNormal()).GetSafeNormal() * Radius);
        }
        AddPoint(ToLoc, -To->GetConnectorNormal() * FMath::Min(220.0, FVector::Dist(Route.Last(), Route[Route.Num() - 2]) * 0.65));
    }
    else
    {
        const double TangentLength = Production || bShortApproach
            ? FMath::Min(FVector::Distance(FromLoc, ToLoc) * 0.65, ConveyorApproachMax)
            : FMath::Min(FVector::Distance(FromLoc, ToLoc) * 1.5, 1600.0);
        AddPoint(FromLoc, From->GetConnectorNormal() * TangentLength);
        AddPoint(ToLoc, -To->GetConnectorNormal() * TangentLength);
    }

    Belt->FinishSpawning(BeltTransform);
    if (!IsValid(Belt))
    {
        bBuildFailed = true;
        return false;
    }
    BuildablesForBlueprint.Add(Belt);
    auto* Input = Belt->GetConnection0();
    auto* Output = Belt->GetConnection1();
    if (!Input || !Output || Input->GetConnection() || Output->GetConnection())
    {
        bBuildFailed = true;
        return false;
    }
    From->SetConnection(Input);
    Output->SetConnection(To);
    const bool bConnected = From->GetConnection() == Input && To->GetConnection() == Output;
    bBuildFailed |= !bConnected;
    return bConnected;
}

void FBuildPlanGenerator::SpawnLiftAndConnect(UFGFactoryConnectionComponent* From, UFGFactoryConnectionComponent* To)
{
    // Get the connection locations.
    const FVector FromLoc = From->GetComponentLocation();
    const FVector ToLoc = To->GetComponentLocation();
    AFGBuildableConveyorLift* Lift = SpawnLift(FromLoc + FVector(0, 300, 0), ToLoc.Z, 270.0, 90.0);
    if (!Lift || From->GetConnection() || To->GetConnection())
    {
        bBuildFailed = true;
        return;
    }
    From->SetConnection(Lift->GetConnection0());
    Lift->GetConnection1()->SetConnection(To);
    Lift->SetupConnections();
}

AFGBuildableConveyorLift* FBuildPlanGenerator::SpawnLift(const FVector& Location, double OutputZ,
                                                          double InputYaw, double OutputYaw)
{
    const TSubclassOf<AFGBuildableConveyorLift> LiftClass =
        Cache->GetBuildableClass<AFGBuildableConveyorLift>(EBuildable::Lift);
    if (!LiftClass)
        return nullptr;

    // Use Unreal's reflection system to set the private mTopTransform property.
    const FStructProperty* TopProperty = FindFProperty<FStructProperty>(LiftClass, TEXT("mTopTransform"));
    if (!TopProperty || TopProperty->Struct != TBaseStructure<FTransform>::Get())
        return nullptr;

    const FTransform InputTransform(FRotator(0, InputYaw, 0), Location);
    AFGBuildableConveyorLift* Lift = World->SpawnActorDeferred<AFGBuildableConveyorLift>(LiftClass, InputTransform);
    if (!Lift)
        return nullptr;

    // Calculate the output transform relative to the lift's base.
    const FTransform TopTransform(FRotator(0, OutputYaw - InputYaw, 0), FVector(0, 0, OutputZ - Location.Z));
    TopProperty->CopyCompleteValue(TopProperty->ContainerPtrToValuePtr<void>(Lift), &TopTransform);
    Lift->FinishSpawning(InputTransform);
    Lift->SetupConnections();
    BuildablesForBlueprint.Add(Lift);
    return Lift->GetConnection0() && Lift->GetConnection1() ? Lift : nullptr;
}

FIntRect FBuildPlanGenerator::FoundationTiles(const FBox2D& Footprint)
{
    return FIntRect(FMath::FloorToInt(Footprint.Min.X / FoundationSize),
                    FMath::FloorToInt(Footprint.Min.Y / FoundationSize),
                    FMath::CeilToInt(Footprint.Max.X / FoundationSize),
                    FMath::CeilToInt(Footprint.Max.Y / FoundationSize));
}

double FBuildPlanGenerator::RoofSurfaceZ(double ObstructionZ)
{
    constexpr double RoofHeadroom = 150.0;
    return FMath::CeilToDouble((ObstructionZ + RoofHeadroom + FoundationThickness) / FoundationThickness)
           * FoundationThickness;
}

bool FBuildPlanGenerator::SpawnFoundationGrid(const FIntRect& Tiles, double SurfaceZ, FString& OutError)
{
    const auto FoundationClass = Cache->GetBuildableClass<AFGBuildable>(EBuildable::Foundation);
    if (!FoundationClass)
    {
        OutError = TEXT("The 8m x 1m foundation class could not be loaded");
        return false;
    }

    FActorSpawnParameters Spawn;
    Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    for (int32 X = Tiles.Min.X; X < Tiles.Max.X; ++X)
    {
        for (int32 Y = Tiles.Min.Y; Y < Tiles.Max.Y; ++Y)
        {
            const FVector Location((X + 0.5) * FoundationSize, (Y + 0.5) * FoundationSize,
                                   SurfaceZ - FoundationThickness / 2.0);
            AFGBuildable* Foundation = World->SpawnActor<AFGBuildable>(FoundationClass, MoveTransform(Location), Spawn);
            if (!IsValid(Foundation) || !FObjectReferenceDisc(Foundation).IsInLevel())
            {
                OutError = FString::Printf(TEXT("Could not build %s at %s"),
                                           *FoundationClass->GetName(), *Location.ToCompactString());
                return false;
            }
            BuildablesForBlueprint.Add(Foundation);
        }
    }
    return true;
}

bool FBuildPlanGenerator::BuildFloorPlatforms(bool bSpawnFoundations, bool bReportFloors, FString& OutError)
{
    const double Thickness = bSpawnFoundations ? FoundationThickness : 0.0;
    TArray<int32> FloorNumbers;
    Floors.GetKeys(FloorNumbers);
    FloorNumbers.Sort();
    GroundFloor = Production && Production->Storage ? SupermarketServiceFloor : FloorNumbers[0];
    for (int32 Index = 0; Index < FloorNumbers.Num(); ++Index)
    {
        const int32 FloorNumber = FloorNumbers[Index];
        const FFloorLayout& Floor = Floors.FindChecked(FloorNumber);
        const double DeckZ = Floor.DeckZ;
        if (Index + 1 < FloorNumbers.Num() &&
            Floor.Top > Floors.FindChecked(FloorNumbers[Index + 1]).DeckZ - Thickness + KINDA_SMALL_NUMBER)
        {
            OutError = FString::Printf(TEXT("Machines on floor %d reach the next floor. Increase floorHeight."),
                                       FloorNumber);
            return false;
        }

        const FIntRect Tiles = FoundationTiles(Floor.Footprint);
        if (Production && bReportFloors)
            UE_LOG(LogFactorySpawner, Display,
                TEXT("Layout floor %d (%s): %dx%d tiles, deck %.1f m, machine top %.1f m from deck, spacing %.1f m"),
                Index + 1, Floor.bEquipment ? TEXT("equipment") : TEXT("production"), Tiles.Width(), Tiles.Height(),
                DeckZ / 100.0, (Floor.Top - DeckZ) / 100.0, Floor.RequiredRise / 100.0);
        if (bNoFoundations && bCompact)
            PlatformBounds += Floor.Footprint;
        else
        {
            PlatformBounds += FVector2D(Tiles.Min.X * FoundationSize, Tiles.Min.Y * FoundationSize);
            PlatformBounds += FVector2D(Tiles.Max.X * FoundationSize, Tiles.Max.Y * FoundationSize);
        }
        if (bSpawnFoundations && FloorNumber != SupermarketServiceFloor && !SpawnFoundationGrid(Tiles, DeckZ, OutError))
            return false;
    }
    return true;
}

bool FBuildPlanGenerator::BuildPortPlatform(FString& OutError)
{
    const FFloorLayout& Ground = Floors.FindChecked(GroundFloor);
    const FIntRect Deck = FoundationTiles(Ground.Footprint);
    FIntRect Ports = FoundationTiles(ExternalPortBounds);
    if (PortSide == EPortSide::Left)
        Ports.Max.X = Deck.Min.X;
    else
        Ports.Min.X = Deck.Max.X;

    // Keep the outboard platform attached to the ground deck even if terminals extend beyond its end.
    Ports.Min.Y = FMath::Min(Ports.Min.Y, Deck.Max.Y - 1);
    Ports.Max.Y = FMath::Max(Ports.Max.Y, Deck.Min.Y + 1);
    return SpawnFoundationGrid(Ports, Ground.DeckZ, OutError);
}

bool FBuildPlanGenerator::BuildRoof(FString& OutError)
{
    const FFloorLayout* TopFloor = nullptr;
    for (const auto& Entry : Floors)
        if (!TopFloor || Entry.Value.DeckZ > TopFloor->DeckZ)
            TopFloor = &Entry.Value;

    const FIntRect Tiles = FoundationTiles(TopFloor->Footprint);
    const FBox2D RoofBounds(FVector2D(Tiles.Min.X * FoundationSize, Tiles.Min.Y * FoundationSize),
                            FVector2D(Tiles.Max.X * FoundationSize, Tiles.Max.Y * FoundationSize));
    double ObstructionZ = TopFloor->Top;
    // Finished logistics and power can reach above the machines inside the roof footprint.
    for (const AFGBuildable* Buildable : BuildablesForBlueprint)
    {
        const FBox Bounds = Buildable->GetComponentsBoundingBox(true);
        if (Bounds.IsValid && Bounds.Max.Z > ObstructionZ &&
            RoofBounds.Intersect(FBox2D(FVector2D(Bounds.Min), FVector2D(Bounds.Max))))
            ObstructionZ = Bounds.Max.Z;
    }

    return SpawnFoundationGrid(Tiles, RoofSurfaceZ(ObstructionZ), OutError);
}

void FBuildPlanGenerator::RecordRowPort(UFGFactoryConnectionComponent* MachinePort,
                                         const TArray<UFGFactoryConnectionComponent*>& ManifoldPorts,
                                         EFactoryConnectionDirection Direction, const TArray<FItemAmount>& RecipeItems,
                                         TArray<FItemPort>& RowPorts)
{
    TArray<TSubclassOf<UFGItemDescriptor>, TInlineAllocator<4>> SolidItems;
    for (const FItemAmount& Item : RecipeItems)
    {
        if (UFGItemDescriptor::GetForm(Item.ItemClass) == EResourceForm::RF_SOLID)
            SolidItems.AddUnique(Item.ItemClass);
    }

    TSubclassOf<UFGItemDescriptor> Item;
    if (const int32 Slot = MachinePort->GetInventoryAccessIndex(); Slot >= 0)
    {
        UFGInventoryComponent* Inventory = MachinePort->GetInventory();
        if (Inventory && Slot < Inventory->GetSizeLinear())
            Item = Inventory->GetAllowedItemOnIndex(Slot);
    }
    const auto AlreadyUsed = [&](TSubclassOf<UFGItemDescriptor> Candidate)
    {
        return RowPorts.ContainsByPredicate([&](const FItemPort& Port) { return Port.Item == Candidate; });
    };
    if (MachinePort->GetDirection() != Direction)
        return;
    if (!SolidItems.Contains(Item) || AlreadyUsed(Item))
    {
        if (const auto* Unassigned = SolidItems.FindByPredicate([&](const auto& Candidate) { return !AlreadyUsed(Candidate); }))
            Item = *Unassigned;
    }
    if (!Item || !SolidItems.Contains(Item) || AlreadyUsed(Item))
        return;

    for (UFGFactoryConnectionComponent* Port : ManifoldPorts)
    {
        if (Port->GetDirection() == Direction && !Port->GetConnection())
        {
            RowPorts.Add({Item, Port});
            return;
        }
    }
}

bool FBuildPlanGenerator::BuildBiomassSupply(FString& OutError)
{
    if (BiomassSections.IsEmpty())
        return true;

    BiomassSections.StableSort([](const FBiomassSection& A, const FBiomassSection& B)
    {
        return A.Lane == B.Lane ? A.Input->GetComponentLocation().Z < B.Input->GetComponentLocation().Z
                                : A.Lane < B.Lane;
    });
    const bool bChinese = FInternationalization::Get().GetCurrentLanguage()->GetName().StartsWith(TEXT("zh"));
    for (int32 Start = 0; Start < BiomassSections.Num();)
    {
        const int32 Lane = BiomassSections[Start].Lane;
        int32 End = Start;
        int32 Count = 0;
        while (End < BiomassSections.Num() && BiomassSections[End].Lane == Lane)
            Count += BiomassSections[End++].GeneratorCount;

        const FVector Location = ReserveMaterialPort(true, 100.0);
        auto* From = SpawnBeltTerminal(Location, true);
        if (!From)
        {
            OutError = TEXT("Could not create an external biomass fuel inlet.");
            return false;
        }

        for (int32 Index = Start; Index < End; ++Index)
        {
            const auto& Section = BiomassSections[Index];
            auto* To = Section.Input;
            const FVector A = From->GetComponentLocation();
            const FVector B = To->GetComponentLocation();
            const bool bCrossFloor = !FMath::IsNearlyEqual(A.Z, B.Z, 10.0);
            const double Offset = 450.0 + ((Index - Start) % 2) * 800.0;
            const double ShaftX = PortSide == EPortSide::Left ? Location.X - Offset : Location.X + Offset;
            const bool bConnected = bCrossFloor
                ? ConnectRowConveyors(From, To, ShaftX, true, Location.Y, {}, Location.Y, true)
                : SpawnBeltAndConnect(From, To, {}, {}, {}, true);
            if (!bConnected)
            {
                OutError = FString::Printf(TEXT("Could not connect biomass fuel inlet %d."), Lane + 1);
                return false;
            }
            From = Section.RiserOutput;
        }

        const double Rate = Count * BiomassFuelRate;
        const FString Label = bChinese
            ? FString::Printf(TEXT("燃料入口 %d | 固态生物燃料 %.2f/分钟"), Lane + 1, Rate)
            : FString::Printf(TEXT("FUEL IN %d | Solid Biofuel %.2f/min"), Lane + 1, Rate);
        if (!AddPortLabel(Location + FVector(0.0, 0.0, 280.0), Label))
        {
            OutError = FString::Printf(TEXT("Could not label biomass fuel inlet %d."), Lane + 1);
            return false;
        }
        UE_LOG(LogFactorySpawner, Display, TEXT("Biomass fuel inlet %d: %d generators, %.2f solid biofuel/min"),
               Lane + 1, Count, Rate);
        Start = End;
    }
    return true;
}

bool FBuildPlanGenerator::ConnectRows(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows,
                                     FString& OutError)
{
    if (!BuildBiomassSupply(OutError) || !BuildGeneratorPipes(OutError))
        return false;

    // Only previous rows are eligible suppliers, so no connection creates a production loop.
    TMap<TSubclassOf<UFGItemDescriptor>, TArray<int32>> SupplierRows;
    int32 RouteCount = 0;
    for (int32 RowIndex = 0; RowIndex < RowConveyors.Num(); ++RowIndex)
    {
        const FRowConveyors& Row = RowConveyors[RowIndex];
        for (const FItemPort& Input : Row.Inputs)
        {
            TArray<int32>* Suppliers = SupplierRows.Find(Input.Item);
            if (!Suppliers || Suppliers->IsEmpty())
                continue;

            const int32 SourceIndex = Suppliers->Pop(EAllowShrinking::No);
            const FRowConveyors& Source = RowConveyors[SourceIndex];
            const FItemPort* Output = Source.Outputs.FindByPredicate([&](const FItemPort& Port)
            {
                return Port.Item == Input.Item && !Port.Connection->GetConnection();
            });
            const double ShaftX = PlatformBounds.Min.X - 1000.0 - RouteCount * LiftLaneSpacing;
            const bool bConnected = Output && (FootprintLimit
                ? ConnectFlow({Output->Connection, nullptr, Source.Floor, Source.OutputAisleY},
                              {Input.Connection, nullptr, Row.Floor, Row.InputAisleY}, Input.Item, 0)
                : ConnectRowConveyors(Output->Connection, Input.Connection, ShaftX, Source.Floor != Row.Floor));
            if (!bConnected)
            {
                OutError = FString::Printf(TEXT("Could not connect the conveyor from row %d to row %d"),
                                           SourceIndex + 1, RowIndex + 1);
                return false;
            }
            ++RouteCount;
        }

        for (const FItemPort& Output : Row.Outputs)
            SupplierRows.FindOrAdd(Output.Item).Add(RowIndex);
    }
    for (int32 Index = 0; Index < RowConveyors.Num(); ++Index)
    {
        const auto& Row = RowConveyors[Index];
        const auto ConnectTerminal = [&](FFlowPort Port, TSubclassOf<UFGItemDescriptor> Item, bool bImport)
        {
            const FFlowPort Terminal = SpawnFlowTerminal(bImport, Item, 0, 1);
            return bImport ? ConnectFlow(Terminal, Port, Item, 0) : ConnectFlow(Port, Terminal, Item, 0);
        };
        const auto ConnectRecipePorts = [&](bool bImport, const TArray<FItemAmount>& Items)
        {
            for (const FItemPort& Belt : bImport ? Row.Inputs : Row.Outputs)
                if (!Belt.Connection->GetConnection() &&
                    !ConnectTerminal({Belt.Connection, nullptr, Row.Floor}, Belt.Item, bImport))
                    return false;

            const auto& Pipes = bImport ? Row.PipeInputs : Row.PipeOutputs;
            for (const auto& Item : Items)
                if (auto* Pipe = Pipes.FindRef(Item.ItemClass->GetName()); Pipe && !Pipe->GetConnection())
                    if (!ConnectTerminal({nullptr, Pipe, Row.Floor}, Item.ItemClass, bImport))
                        return false;
            return true;
        };
        const auto& Config = Command.Rows[Index];
        if (const UFGRecipe* Recipe = Rows[Index].Recipe.GetDefaultObject())
        {
            if (!ConnectRecipePorts(true, Recipe->GetIngredients()) || !ConnectRecipePorts(false, Recipe->GetProducts()))
            {
                OutError = FString::Printf(TEXT("Could not connect external material ports for row %d"), Index + 1);
                return false;
            }
        }
        else if (Config.MachineType == EBuildable::CoalGenerator)
        {
            if (!ConnectCoalInlet(Row.GeneratorSolidPort, Row.Floor, Config.Count, OutError))
                return false;
        }
        else if (Config.MachineType == EBuildable::NuclearReactor)
        {
            const auto ConnectNuclearPort = [&](UFGFactoryConnectionComponent* Port, bool bImport, const TCHAR* Label)
            {
                const FVector Location = ReserveMaterialPort(bImport, 100.0);
                const FFlowPort Terminal{SpawnBeltTerminal(Location, bImport), nullptr, GroundFloor};
                const FFlowPort Manifold{Port, nullptr, Row.Floor};
                return AddPortLabel(Location + FVector(0, 0, 280), Label) &&
                    (bImport ? ConnectFlow(Terminal, Manifold, {}, 0) : ConnectFlow(Manifold, Terminal, {}, 0));
            };
            if (!ConnectNuclearPort(Row.GeneratorSolidPort, true, TEXT("IN FUEL RODS")) ||
                !ConnectNuclearPort(Row.NuclearWaste, false, TEXT("OUT NUCLEAR WASTE")))
            {
                OutError = TEXT("Could not connect the external nuclear fuel or waste port");
                return false;
            }
        }
    }
    return true;
}

bool FBuildPlanGenerator::ConnectRowConveyors(UFGFactoryConnectionComponent* From,
                                               UFGFactoryConnectionComponent* To, double ShaftX, bool bCrossFloor,
                                               TOptional<double> FromAisleY, TOptional<double> ToAisleY,
                                               TOptional<double> InteriorShaftY, bool bShortApproach, int32 InletBeltTier)
{
    if (!bCrossFloor)
        return SpawnBeltAndConnect(From, To, ShaftX, FromAisleY, ToAisleY, bShortApproach, InletBeltTier);

    const FVector FromLocation = From->GetComponentLocation();
    const FVector ToLocation = To->GetComponentLocation();
    const double ShaftY = InteriorShaftY.Get((FromAisleY.Get(FromLocation.Y) + ToAisleY.Get(ToLocation.Y)) / 2.0);
    const int32 Sections = FMath::Max(1, FMath::CeilToInt(FMath::Abs(ToLocation.Z - FromLocation.Z) / LiftSectionHeight));
    const double SectionHeight = (ToLocation.Z - FromLocation.Z) / Sections;

    // Alternate the shafts to give the intermediate belts room to connect consecutive lifts.
    UFGFactoryConnectionComponent* Previous = From;
    double LastShaftX = ShaftX;
    for (int32 Section = 0; Section < Sections; ++Section)
    {
        const bool bFirstPosition = Section % 2 == 0;
        const bool bLeft = ShaftX < PlatformBounds.Min.X;
        const bool bStaggerAlongLane = Production || FootprintLimit;
        const double X = ShaftX + (!bFirstPosition && !bStaggerAlongLane ? (bLeft ? -800.0 : 800.0) : 0.0);
        const double Y = ShaftY + (!bFirstPosition && bStaggerAlongLane ? ProductionLiftStagger : 0.0);
        const double InputZ = FromLocation.Z + Section * SectionHeight;
        const double Facing = bLeft ? 0.0 : 180.0;
        const double BetweenLifts = bStaggerAlongLane ? (bFirstPosition ? 90.0 : -90.0)
                                                     : Facing + (bFirstPosition ? 180.0 : 0.0);
        const double SourceFacing = InteriorShaftY ? (FromLocation.X < ShaftX ? 180.0 : 0.0) : Facing;
        const double SinkFacing = InteriorShaftY ? (ToLocation.X < ShaftX ? 180.0 : 0.0) : Facing;
        const double InputYaw = Section == 0 ? SourceFacing : BetweenLifts;
        const double OutputYaw = Section == Sections - 1 ? SinkFacing : BetweenLifts;
        AFGBuildableConveyorLift* Lift = SpawnLift(FVector(X, Y, InputZ), InputZ + SectionHeight, InputYaw, OutputYaw);
        if (!Lift)
            return false;
        const bool bLeaveAisle = Section == 0 && FromAisleY && !CanRunBeltDirectly(Previous, Lift->GetConnection0());
        if (!SpawnBeltAndConnect(Previous, Lift->GetConnection0(),
            bLeaveAisle ? TOptional<double>(X) : TOptional<double>(), bLeaveAisle ? FromAisleY : TOptional<double>(),
            {}, bShortApproach, Section == 0 ? InletBeltTier : 0))
            return false;
        LastShaftX = X;
        Previous = Lift->GetConnection1();
    }
    const bool bEnterAisle = ToAisleY && !CanRunBeltDirectly(Previous, To);
    return bEnterAisle ? SpawnBeltAndConnect(Previous, To, LastShaftX, {}, ToAisleY, bShortApproach)
                       : SpawnBeltAndConnect(Previous, To, {}, {}, {}, bShortApproach);
}

TArray<UFGPipeConnectionComponent*> FBuildPlanGenerator::SpawnPipeCross(const FVector& Location, const FRotator& Rotation)
{
    TSubclassOf<AFGBuildable> Class = Cache->GetBuildableClass<AFGBuildable>(EBuildable::PipeCross);
    const FTransform UnitTransform(Rotation, Location);
    AFGBuildable* Spawned = World->SpawnActor<AFGBuildable>(Class, UnitTransform);
    if (!Spawned)
        return {};
    BuildablesForBlueprint.Add(Spawned);
    return GetConnections<UFGPipeConnectionComponent>(Spawned);
}

bool FBuildPlanGenerator::SpawnPipeAndConnect(UFGPipeConnectionComponent* From, UFGPipeConnectionComponent* To)
{
    if (From && To && !From->GetConnection() && !To->GetConnection())
    {
        const auto PipeClass = Cache->GetBuildableClass<AFGBuildablePipeline>(EBuildable::Pipeline);
        auto* Pipe = PipeClass ? Cast<AFGBuildablePipeline>(
            UFGTestBlueprintFunctionLibrary::SpawnSplineBuildable(PipeClass, From, To)) : nullptr;
        if (Pipe)
        {
            BuildablesForBlueprint.Add(Pipe);
            if (From->GetConnection() && To->GetConnection() && Pipe->GetSplinePointData().Num() >= 2)
                return true;
        }
    }
    UE_LOG(LogFactorySpawner, Warning, TEXT("Pipe connection failed: %s (%s) to %s (%s)"),
        *GetNameSafe(From), *GetNameSafe(From ? From->GetOwner() : nullptr),
        *GetNameSafe(To), *GetNameSafe(To ? To->GetOwner() : nullptr));
    bBuildFailed = true;
    return false;
}
