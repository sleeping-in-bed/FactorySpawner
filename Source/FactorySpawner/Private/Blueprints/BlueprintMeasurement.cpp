#include "BuildPlanGenerator.h"

#include "Production/BuildableCache.h"
#include "Buildables/FGBuildable.h"
#include "Buildables/FGBuildableConveyorBelt.h"
#include "Buildables/FGBuildableConveyorLift.h"
#include "FactorySpawner.h"
#include "FGBlueprintSubsystem.h"
#include "Resources/FGItemDescriptor.h"
#include "Engine/World.h"

/// 临时生成每种机器以测量模型和净空，测量后销毁样件。
bool FBuildPlanGenerator::MeasureMachines(TConstArrayView<FPreparedRow> Rows,
    TMap<EBuildable, FactorySpawner::Layout::FMachineGeometry>& Geometry, FString& OutError)
{
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
    {
        const EBuildable Type = Rows[Index].Plan.Build.MachineType;
        if (Geometry.Contains(Type))
            continue;

        const auto Class = Cache->GetBuildableClass<AFGBuildable>(Type);
        FActorSpawnParameters Spawn;
        Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        auto* Probe = Class ? World->SpawnActor<AFGBuildable>(Class, FTransform::Identity, Spawn) : nullptr;
        if (!IsValid(Probe))
        {
            OutError = FString::Printf(TEXT("Cannot measure machine size for row %d"), Index + 1);
            return false;
        }
        FBox Bounds = Probe->GetComponentsBoundingBox(true);
        const double MeshTop = Bounds.Max.Z;
        if (bCompact)
        {
            TArray<FFGClearanceData> Clearances;
            IFGClearanceInterface::Execute_GetClearanceData(Probe, Clearances);
            for (const auto& Clearance : Clearances)
                if (Clearance.IsValid() && Clearance.Type != EClearanceType::CT_Soft)
                    Bounds += Clearance.GetTransformedClearanceBox();
        }
        Probe->Destroy();
        if (!Bounds.IsValid || !FMath::IsFinite(Bounds.Max.Z) || Bounds.Max.Z <= 0)
        {
            OutError = FString::Printf(TEXT("No valid machine height for row %d"), Index + 1);
            return false;
        }
        Geometry.Add(Type, {Bounds, MeshTop});
    }
    return true;
}

/// 测量实际搭建的建筑和物流，并检查尺寸限制及重建后的建材成本。
bool FBuildPlanGenerator::MeasureBlueprint(bool bSave, FBlueprintMeasurement& Measurement, FString& OutError,
                                           const FBlueprintMeasurement* Expected)
{
    using FactorySpawner::Layout::FoundationSize;
    using FactorySpawner::Layout::FoundationThickness;
    FBox Bounds(ForceInit);
    FBox LimitedBounds(ForceInit);
    const AFGBuildable* Widest = nullptr;
    const AFGBuildable* Longest = nullptr;
    for (const AFGBuildable* Buildable : BuildablesForBlueprint)
    {
        FBox ActorBounds = Buildable->GetComponentsBoundingBox(true);
        ActorBounds += Buildable->GetActorLocation();
        Bounds += ActorBounds;
        if (!FootprintLimit || CrossFloorPipeBuildables.Contains(Buildable))
            continue;
        if (!LimitedBounds.IsValid || ActorBounds.Min.X < LimitedBounds.Min.X || ActorBounds.Max.X > LimitedBounds.Max.X)
            Widest = Buildable;
        if (!LimitedBounds.IsValid || ActorBounds.Min.Y < LimitedBounds.Min.Y || ActorBounds.Max.Y > LimitedBounds.Max.Y)
            Longest = Buildable;
        LimitedBounds += ActorBounds;
    }
    const FVector Center = Bounds.GetCenter();
    const double OriginZ = bNoFoundations ? 0.0 : -FoundationThickness;
    Measurement.Origin.SetTranslation(FVector(Center.X, Center.Y, OriginZ));
    const FVector Size = Bounds.GetSize();
    if (FootprintLimit && LimitedBounds.IsValid)
    {
        const FVector LimitedSize = LimitedBounds.GetSize();
        if (LimitedSize.X > FootprintLimit->X || LimitedSize.Y > FootprintLimit->Y)
        {
            const auto* OuterBuildable = LimitedSize.X - FootprintLimit->X >= LimitedSize.Y - FootprintLimit->Y ? Widest : Longest;
            OutError = FString::Printf(TEXT("Routed layout excluding cross-floor pipe routes is %.2f x %.2f m; maxFootprint is %.0f x %.0f m (outer buildable: %s)."),
                LimitedSize.X / 100.0, LimitedSize.Y / 100.0, FootprintLimit->X / 100.0, FootprintLimit->Y / 100.0,
                *OuterBuildable->GetClass()->GetName());
            return false;
        }
        Measurement.LimitedFootprint = FVector2D(LimitedSize.X, LimitedSize.Y);
        UE_LOG(LogFactorySpawner, Display, TEXT("Footprint excluding cross-floor pipe routes: %.2f x %.2f m; total: %.2f x %.2f x %.2f m"),
            LimitedSize.X / 100.0, LimitedSize.Y / 100.0, Size.X / 100.0, Size.Y / 100.0, Size.Z / 100.0);
    }
    if (Production && Production->MaxHeightMeters.IsSet() &&
        Size.Z > Production->MaxHeightMeters.GetValue() * 100.0)
    {
        OutError = FString::Printf(TEXT("Completed layout needs %.2f m including logistics (maxHeight %d m)."),
                                   Size.Z / 100.0, Production->MaxHeightMeters.GetValue());
        return false;
    }
    Measurement.Dimensions = FIntVector(
        FMath::Max(1, FMath::CeilToInt(Size.X / FoundationSize)),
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
    return true;
}

/// 在已通过试搭的候选中按占地、材料和物流成本选出方案，生成比较摘要。
const FBuildPlanGenerator::FMeasuredCandidate& FBuildPlanGenerator::SelectMeasuredCandidate(
    TConstArrayView<FLayoutCandidate> Candidates, TConstArrayView<FMeasuredCandidate> Valid)
{
    const bool bMinimizeMaterials = Production && Production->bMinimizeMaterials;
    const auto Preferred = Production ? Production->PreferredMaterial : TSubclassOf<UFGItemDescriptor>();
    double SmallestBaselineArea = TNumericLimits<double>::Max();
    for (const auto& Candidate : Valid)
        if (Candidates[Candidate.Index].bBaseline)
        {
            const auto& Size = Candidate.Measurement.Size;
            SmallestBaselineArea = FMath::Min(SmallestBaselineArea, Size.X * Size.Y);
        }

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

    if (FootprintLimit || bMinimizeMaterials || (Production && Production->Storage))
    {
        const auto& Measurement = Best->Measurement;
        const auto Size = Measurement.Size / 100.0;
        FString Dimensions = FString::Printf(TEXT("Footprint %.2f x %.2f m, height %.2f m, %d floors"),
            Size.X, Size.Y, Size.Z, Measurement.FloorCount);
        if (Measurement.LimitedFootprint)
        {
            const auto Footprint = Measurement.LimitedFootprint.GetValue() / 100.0;
            Dimensions += FString::Printf(TEXT("\nFootprint excluding cross-floor pipe routes: %.2f x %.2f m"),
                Footprint.X, Footprint.Y);
        }
        if (!MaterialSummary.IsEmpty())
            MaterialSummary += TEXT("\n");
        MaterialSummary += Dimensions;
        UE_LOG(LogFactorySpawner, Display, TEXT("%s"), *Dimensions);
    }
    return *Best;
}
