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
    Indices.StableSort([&](int32 A, int32 B) { return Rows[A].Floor < Rows[B].Floor; });
    GeneratorRowLanes.SetNum(Rows.Num());
    TMap<UClass*, int32> LastLaneByFluid;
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

        int32* LastLane = LastLaneByFluid.Find(Item.Get());
        int32 Lane = LastLane ? *LastLane : INDEX_NONE;
        for (int32 Machine = 0; Machine < Row.Count; ++Machine)
        {
            if (Lane == INDEX_NONE || GeneratorPipeLanes[Lane].Rate + Rate > Capacity + KINDA_SMALL_NUMBER ||
                (FootprintLimit && GeneratorPipeLanes[Lane].Floor != Floor))
            {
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
    TMap<int32, int32> FloorLanes;
    for (int32 Index = 0; Index < GeneratorPipeLanes.Num(); ++Index)
    {
        auto& Lane = GeneratorPipeLanes[Index];
        if (Lane.Sections.IsEmpty())
        {
            OutError = TEXT("A generator inlet has no pipe sections.");
            return false;
        }
        const int32 InletFloor = FootprintLimit ? Lane.Floor : GroundFloor;
        const int32 LocalLane = FootprintLimit ? FloorLanes.FindOrAdd(InletFloor)++ : Index;
        Lane.Sections.StableSort([&](const UFGPipeConnectionComponent& A, const UFGPipeConnectionComponent& B)
        {
            const FVector Left = A.GetComponentLocation();
            const FVector Right = B.GetComponentLocation();
            return FootprintLimit ? Left.Y < Right.Y : Left.Z < Right.Z;
        });
        const double ShaftX = PlatformBounds.Min.X - (FootprintLimit ? 1000.0 : 1600.0) - 650.0 * LocalLane;
        const double InletZ = FootprintLimit ? Floors.FindChecked(InletFloor).DeckZ : GroundZ;
        const FVector Entry(ShaftX, PlatformBounds.Min.Y - (FootprintLimit ? 500.0 : 1150.0), InletZ + 175.0);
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
        double LastBranchY = Entry.Y;
        for (int32 SectionIndex = 0; SectionIndex < Lane.Sections.Num(); ++SectionIndex)
        {
            auto* Section = Lane.Sections[SectionIndex];
            const FVector Target = Section->GetComponentLocation();
            const double BranchY = Target.Y - 350.0 - 270.0 * LocalLane;
            const FVector Junction(ShaftX, FootprintLimit ? FMath::Max(BranchY, LastBranchY + 420.0) : BranchY, Target.Z);
            LastBranchY = Junction.Y;
            const FVector Approach = Previous->GetComponentLocation() - Junction;
            const bool bVertical = FMath::Abs(Approach.Z) > FMath::Abs(Approach.Y) ||
                (Lane.Sections.IsValidIndex(SectionIndex + 1) &&
                 Lane.Sections[SectionIndex + 1]->GetComponentLocation().Z > Target.Z + 500.0);
            const FRotator Rotation = bVertical
                ? FRotationMatrix::MakeFromXY(FVector::UpVector, FVector::ForwardVector).Rotator() : FRotator::ZeroRotator;
            Ports = SpawnPipeCross(Junction, Rotation);
            if (Ports.Num() != 4)
            {
                OutError = TEXT("Could not build a generator fluid junction.");
                return false;
            }
            auto* Branch = TakePort(Ports, FVector::ForwardVector);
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
                const FVector Next = Lane.Sections[SectionIndex + 1]->GetComponentLocation();
                Previous = TakePort(Ports, FVector(0.0, Next.Y - Target.Y, Next.Z - Target.Z));
            }
        }
        UE_LOG(LogFactorySpawner, Display, TEXT("Generator fluid inlet %d: %s, %.2f m3/min, %d sections"),
            Index + 1, *Lane.Item->GetName(), Lane.Rate, Lane.Sections.Num());
    }
    return true;
}
