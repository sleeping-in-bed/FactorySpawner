#include "Blueprints/BuildPlanGenerator.h"
#include "Production/BuildableCache.h"
#include "FactorySpawner.h"
#include "Buildables/FGBuildableGeneratorFuel.h"
#include "Buildables/FGBuildablePipeline.h"
#include "FGFactoryConnectionComponent.h"
#include "FGPipeConnectionComponent.h"
#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"
#include "Resources/FGItemDescriptor.h"

bool FBuildPlanGenerator::ConnectCoalInlet(UFGFactoryConnectionComponent* Input, int32 Floor, int32 GeneratorCount,
                                          FString& OutError)
{
    if (!Input || Input->GetDirection() != EFactoryConnectionDirection::FCD_INPUT || Input->GetConnection())
    {
        OutError = TEXT("Could not find the open coal inlet for a generator row.");
        return false;
    }

    const auto Class = Cache->GetBuildableClass<AFGBuildableGeneratorFuel>(EBuildable::CoalGenerator);
    const auto* Generator = Class.GetDefaultObject();
    const auto Fuels = Generator ? Generator->GetDefaultFuelClasses() : TArray<TSoftClassPtr<UFGItemDescriptor>>{};
    const auto* Coal = Fuels.FindByPredicate([](const auto& Fuel) { return Fuel.GetAssetName() == TEXT("Desc_Coal_C"); });
    const auto Descriptor = Coal ? Coal->LoadSynchronous() : nullptr;
    const double Energy = Descriptor ? UFGItemDescriptor::GetEnergyValue(Descriptor) : 0.0;
    const double Capacity = Generator ? Generator->GetDefaultPowerProductionCapacity() : 0.0;
    if (!FMath::IsFinite(Energy) || Energy <= 0.0 || !FMath::IsFinite(Capacity) || Capacity <= 0.0)
    {
        OutError = TEXT("Could not determine coal consumption for a generator row.");
        return false;
    }

    const double Rate = 60.0 * Capacity / Energy * GeneratorCount;
    const bool bChinese = FInternationalization::Get().GetCurrentLanguage()->GetName().StartsWith(TEXT("zh"));
    const int32 Number = ++CoalInletCount;
    const FString Label = bChinese
        ? FString::Printf(TEXT("煤炭输入 %d | %.2f/分钟"), Number, Rate)
        : FString::Printf(TEXT("COAL IN %d | %.2f/min"), Number, Rate);
    const FVector Location = ReserveMaterialPort(true, 100.0);
    const FFlowPort Terminal{SpawnBeltTerminal(Location, true), nullptr, GroundFloor};
    if (!ConnectFlow(Terminal, {Input, nullptr, Floor}, Descriptor, Rate) ||
        !AddPortLabel(Location + FVector(0, 0, 280), Label))
    {
        OutError = FString::Printf(TEXT("Could not connect coal inlet %d."), Number);
        return false;
    }
    return true;
}

bool FBuildPlanGenerator::PlanGeneratorPipes(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows,
                                            FString& OutError)
{
    TArray<int32> Indices;
    bool bHasFuelGenerators = false;
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
    {
        const EBuildable Type = Rows[Index].Plan.Build.MachineType;
        bHasFuelGenerators |= Type == EBuildable::FuelGenerator;
        if (Type == EBuildable::FuelGenerator || Type == EBuildable::CoalGenerator || Type == EBuildable::NuclearReactor)
            Indices.Add(Index);
    }
    if (Command.GeneratorFuel && !bHasFuelGenerators)
    {
        OutError = TEXT("The fuel option requires a FuelGenerator row.");
        return false;
    }
    if (Indices.IsEmpty())
        return true;

    if (bHasFuelGenerators)
    {
        static const TMap<FString, FString> FuelNames = {
            {TEXT("fuel"), TEXT("Desc_LiquidFuel_C")}, {TEXT("turbofuel"), TEXT("Desc_LiquidTurboFuel_C")},
            {TEXT("liquidbiofuel"), TEXT("Desc_LiquidBiofuel_C")}, {TEXT("rocketfuel"), TEXT("Desc_RocketFuel_C")},
            {TEXT("ionizedfuel"), TEXT("Desc_IonizedFuel_C")}};
        const FString* AssetName = FuelNames.Find(Command.GeneratorFuel.Get(TEXT("Fuel")).ToLower());
        const auto Class = Cache->GetBuildableClass<AFGBuildableGeneratorFuel>(EBuildable::FuelGenerator);
        if (AssetName && Class)
        {
            const auto Fuels = Class.GetDefaultObject()->GetDefaultFuelClasses();
            if (const auto* Fuel = Fuels.FindByPredicate([&](const auto& Entry) { return Entry.GetAssetName() == *AssetName; }))
                GeneratorFuel = Fuel->LoadSynchronous();
        }
        if (!GeneratorFuel || UFGItemDescriptor::GetEnergyValue(GeneratorFuel) <= 0.0)
        {
            OutError = TEXT("Unsupported fuel. Use Fuel, Turbofuel, LiquidBiofuel, RocketFuel or IonizedFuel.");
            return false;
        }
    }

    const auto Pipe = Cache->GetBuildableClass<AFGBuildablePipeline>(EBuildable::Pipeline);
    if (!Pipe || Pipe.GetDefaultObject()->GetFlowLimit() <= 0.0)
    {
        OutError = TEXT("The selected pipeline has no valid flow limit.");
        return false;
    }
    const double Capacity = 60.0 * Pipe.GetDefaultObject()->GetFlowLimit();
    TArray<double> ExactFuelLanes;
    if (bHasFuelGenerators && Production && Production->InternalFuelGeneratorsPerGroup > 0)
    {
        const auto Generator = Cache->GetBuildableClass<AFGBuildableGeneratorFuel>(EBuildable::FuelGenerator);
        const double FuelPerUnit = Generator ? 60.0 * Generator.GetDefaultObject()->GetDefaultPowerProductionCapacity() /
            (1000.0 * UFGItemDescriptor::GetEnergyValue(GeneratorFuel)) : 0.0;
        const FString FuelId = GeneratorFuel->GetName();
        int32 TotalGenerators = 0;
        for (const auto& Row : Rows)
            if (Row.Plan.Build.MachineType == EBuildable::FuelGenerator)
                TotalGenerators += Row.Plan.Build.Count;
        if (FuelPerUnit > 0.0 && FMath::IsNearlyEqual(TotalGenerators * FuelPerUnit, Production->InternalFuelRate, 0.001) &&
            Production->Imports.FindRef(FuelId) <= 0.001 &&
            !Production->Rows.ContainsByPredicate([&](const auto& Row)
            {
                return Row.Inputs.ContainsByPredicate([&](const auto& Input) { return Input.Item == FuelId; });
            }))
        {
            const int32 Group = Production->InternalFuelGeneratorsPerGroup;
            if (TotalGenerators % Group == 0 && Group * FuelPerUnit <= Capacity)
                ExactFuelLanes.Init(Group * FuelPerUnit, TotalGenerators / Group);
        }
    }
    Indices.StableSort([&](int32 A, int32 B) { return Rows[A].Floor < Rows[B].Floor; });
    GeneratorRowLanes.SetNum(Rows.Num());
    TMap<UClass*, int32> LastLaneByFluid;
    int32 FuelSupplyLane = INDEX_NONE;
    for (const int32 Index : Indices)
    {
        const auto& Row = Rows[Index].Plan.Build;
        const int32 Floor = Rows[Index].Floor;
        const auto Class = Cache->GetBuildableClass<AFGBuildableGeneratorFuel>(Row.MachineType);
        if (!Class)
        {
            OutError = TEXT("Could not load a generator to calculate its full-load flow.");
            return false;
        }
        const auto* Defaults = Class.GetDefaultObject();
        const bool bFuel = Row.MachineType == EBuildable::FuelGenerator;
        TSubclassOf<UFGItemDescriptor> Item = bFuel ? GeneratorFuel : Defaults->GetSupplementalResourceClass();
        const double Rate = bFuel ? 60.0 * Defaults->GetDefaultPowerProductionCapacity() /
                              (1000.0 * UFGItemDescriptor::GetEnergyValue(GeneratorFuel))
                                  : 60.0 * Defaults->GetSupplementalConsumptionRateMaximum();
        if (!Item || !FMath::IsFinite(Rate) || Rate <= 0.0 || Rate > Capacity + KINDA_SMALL_NUMBER)
        {
            OutError = TEXT("A generator's full-load fluid demand is invalid or exceeds one pipeline.");
            return false;
        }

        const bool bExactFuel = bFuel && !ExactFuelLanes.IsEmpty();
        int32* LastLane = LastLaneByFluid.Find(Item.Get());
        int32 Lane = LastLane ? *LastLane : INDEX_NONE;
        for (int32 Machine = 0; Machine < Row.Count; ++Machine)
        {
            const double LaneCapacity = bExactFuel && ExactFuelLanes.IsValidIndex(FuelSupplyLane)
                ? ExactFuelLanes[FuelSupplyLane] : Capacity;
            if (Lane == INDEX_NONE || GeneratorPipeLanes[Lane].Rate + Rate > LaneCapacity + KINDA_SMALL_NUMBER ||
                (FootprintLimit && !bExactFuel && GeneratorPipeLanes[Lane].Floor != Floor))
            {
                if (bExactFuel && !ExactFuelLanes.IsValidIndex(++FuelSupplyLane))
                {
                    OutError = TEXT("The generator count exceeds the available exact fuel groups.");
                    return false;
                }
                Lane = GeneratorPipeLanes.Add({Item});
                GeneratorPipeLanes[Lane].Floor = Floor;
            }
            GeneratorPipeLanes[Lane].Rate += Rate;
            GeneratorRowLanes[Index].Add(Lane);
        }
        LastLaneByFluid.Add(Item.Get(), Lane);
    }
    return true;
}

bool FBuildPlanGenerator::BuildGeneratorPipes(FString& OutError)
{
    if (GeneratorPipeLanes.IsEmpty())
        return true;

    const double GroundZ = Floors.FindChecked(GroundFloor).DeckZ;

    const auto TakePort = [](TArray<UFGPipeConnectionComponent*>& Ports, const FVector& Direction)
    {
        Ports.Sort([&](const UFGPipeConnectionComponent& A, const UFGPipeConnectionComponent& B)
        {
            return FVector::DotProduct(A.GetConnectorNormal(), Direction) < FVector::DotProduct(B.GetConnectorNormal(), Direction);
        });
        return Ports.Pop();
    };
    for (int32 Index = 0; Index < GeneratorPipeLanes.Num(); ++Index)
    {
        auto& Lane = GeneratorPipeLanes[Index];
        if (Lane.Sections.IsEmpty())
        {
            OutError = TEXT("A generator inlet has no pipe sections.");
            return false;
        }
        const bool bSharedRiser = FootprintLimit && Production && Production->InternalFuelGeneratorsPerGroup > 0 &&
            Lane.Item == GeneratorFuel;
        const int32 InletFloor = FootprintLimit ? Lane.Floor : GroundFloor;
        Lane.Sections.StableSort([&](const UFGPipeConnectionComponent& A, const UFGPipeConnectionComponent& B)
        {
            const FVector Left = A.GetComponentLocation();
            const FVector Right = B.GetComponentLocation();
            if (FootprintLimit && !bSharedRiser)
                return Left.Y < Right.Y;
            return Left.Z == Right.Z ? Left.Y < Right.Y : Left.Z < Right.Z;
        });
        TArray<double, TInlineAllocator<16>> SectionX;
        for (const auto* Section : Lane.Sections)
            SectionX.Add(Section->GetComponentLocation().X);
        SectionX.Sort();
        // Keep the manifold near the middle of its own generator group.
        const double TargetX = SectionX[SectionX.Num() / 2];
        const double ShaftX = FMath::Clamp(TargetX - 520.0, PlatformBounds.Min.X + 200.0,
                                          PlatformBounds.Max.X - 200.0);
        const double InletZ = FootprintLimit ? Floors.FindChecked(InletFloor).DeckZ : GroundZ;
        const double FirstY = Lane.Sections[0]->GetComponentLocation().Y;
        const double MinY = PlatformBounds.Min.Y + 200.0;
        const double MaxY = PlatformBounds.Max.Y - 450.0;
        const double InletY = FootprintLimit ? FMath::Clamp(FirstY - 950.0, MinY, MaxY) : FirstY - 950.0;
        const FVector Entry(ShaftX, InletY, InletZ + 175.0);
        auto Ports = SpawnPipeCross(Entry);
        if (Ports.Num() != 4)
        {
            OutError = TEXT("Could not build a generator fluid inlet.");
            return false;
        }
        auto* Previous = TakePort(Ports, FVector::RightVector);
        auto* Inlet = TakePort(Ports, -FVector::ForwardVector);
        double HeadCeiling = Previous->GetComponentLocation().Z + 650.0;
        if (Production)
            Lane.InternalInlet = Inlet;
        else
        {
            const FFlowPort Terminal = SpawnFlowTerminal(true, Lane.Item, Lane.Rate, Index + 1);
            if (!ConnectFlow(Terminal, {nullptr, Inlet, InletFloor}, Lane.Item, 0.0))
            {
                OutError = FString::Printf(TEXT("Could not connect generator fluid inlet %d."), Index + 1);
                return false;
            }
        }
        TArray<FVector, TInlineAllocator<16>> Junctions;
        double LastBranchY = Entry.Y;
        double LastBranchZ = Entry.Z;

        for (const auto* Section : Lane.Sections)
        {
            const FVector Target = Section->GetComponentLocation();
            double BranchY = Target.Y - 350.0;
            // Junctions need separation within a deck. Reset the offset on the next
            // deck so a tall trunk does not drift outside the building sideways.
            if (FootprintLimit)
            {
                // Keep openings distinct along the same deck while placing takeoffs inside the footprint.
                const double PreferredY = FMath::Clamp(BranchY, MinY, MaxY);
                double BestDistance = TNumericLimits<double>::Max();
                for (double Y = MinY; Y <= MaxY; Y += 420.0)
                {
                    const double Distance = FMath::Abs(Y - PreferredY);
                    if (Distance >= BestDistance ||
                        (FMath::IsNearlyEqual(Entry.Z, Target.Z, 20.0) && FMath::Abs(Entry.Y - Y) < 419.0) ||
                        Junctions.ContainsByPredicate([&](const FVector& Other)
                        {
                            return FMath::IsNearlyEqual(Other.Z, Target.Z, 20.0) && FMath::Abs(Other.Y - Y) < 419.0;
                        }))
                        continue;
                    BranchY = Y;
                    BestDistance = Distance;
                }
                if (BestDistance == TNumericLimits<double>::Max())
                {
                    OutError = TEXT("The generator group needs more room for distinct pipe junctions.");
                    return false;
                }
            }
            else if (FMath::IsNearlyEqual(LastBranchZ, Target.Z, 20.0))
                BranchY = FMath::Max(BranchY, LastBranchY + 420.0);
            Junctions.Emplace(ShaftX, BranchY, Target.Z);
            LastBranchY = BranchY;
            LastBranchZ = Target.Z;
        }
        for (int32 SectionIndex = 0; SectionIndex < Lane.Sections.Num(); ++SectionIndex)
        {
            auto* Section = Lane.Sections[SectionIndex];
            const FVector Target = Section->GetComponentLocation();
            const FVector Junction = Junctions[SectionIndex];
            const FVector Approach = Previous->GetComponentLocation() - Junction;
            const double NextZ = Lane.Sections.IsValidIndex(SectionIndex + 1)
                ? Lane.Sections[SectionIndex + 1]->GetComponentLocation().Z - Target.Z : 0.0;
            const bool bVertical = FMath::Abs(Approach.Z) > FMath::Abs(Approach.Y) ||
                NextZ > 500.0;
            const FRotator Rotation = bVertical
                ? FRotationMatrix::MakeFromXY(FVector::UpVector, FVector::ForwardVector).Rotator() : FRotator::ZeroRotator;
            Ports = SpawnPipeCross(Junction, Rotation);
            if (Ports.Num() != 4)
            {
                OutError = TEXT("Could not build a generator fluid junction.");
                return false;
            }
            const FVector Facing = Target.X >= Junction.X ? FVector::ForwardVector : -FVector::ForwardVector;
            auto* Branch = TakePort(Ports, Facing);
            auto* In = TakePort(Ports, Approach);
            const bool bTrunkConnected = ConnectPipeRoute(Previous, In, Lane.Item, 0.0, HeadCeiling);
            double BranchHead = HeadCeiling;
            if (!bTrunkConnected || !ConnectPipeRoute(Branch, Section, Lane.Item, 0.0, BranchHead))
            {
                OutError = FString::Printf(TEXT("Could not route generator fluid inlet %d, section %d."), Index + 1, SectionIndex + 1);
                return false;
            }
            if (Lane.Sections.IsValidIndex(SectionIndex + 1))
            {
                Previous = TakePort(Ports, Junctions[SectionIndex + 1] - Junction);
            }
        }
        UE_LOG(LogFactorySpawner, Display, TEXT("Generator fluid inlet %d: %s, %.2f m3/min, %d sections"),
            Index + 1, *Lane.Item->GetName(), Lane.Rate, Lane.Sections.Num());
    }
    return true;
}
