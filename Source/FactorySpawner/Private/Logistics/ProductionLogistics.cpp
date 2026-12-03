#include "Blueprints/BuildPlanGenerator.h"
#include "LogisticsPlan.h"
#include "FactorySpawner.h"
#include "Algo/Accumulate.h"
#include "Algo/Count.h"
#include "Production/BuildableCache.h"
#include "Production/ProductionPlan.h"
#include "Buildables/FGBuildablePipelinePump.h"
#include "Buildables/FGBuildableSplitterSmart.h"
#include "Buildables/FGBuildableWidgetSign.h"
#include "FGFactoryConnectionComponent.h"
#include "FGInventoryComponent.h"
#include "FGPipeConnectionComponent.h"
#include "FGPowerConnectionComponent.h"
#include "FGRecipe.h"
#include "Resources/FGItemDescriptor.h"

namespace
{
    using FactorySpawner::Logistics::MinRate;

    bool IsPipeItem(TSubclassOf<UFGItemDescriptor> Item)
    {
        const EResourceForm Form = UFGItemDescriptor::GetForm(Item);
        return Form == EResourceForm::RF_LIQUID || Form == EResourceForm::RF_GAS;
    }

    UFGFactoryConnectionComponent* FindBeltPort(const TArray<UFGFactoryConnectionComponent*>& Ports,
                                                EFactoryConnectionDirection Direction)
    {
        for (UFGFactoryConnectionComponent* Port : Ports)
            if (Port->GetDirection() == Direction && !Port->GetConnection())
                return Port;
        return nullptr;
    }

    FIntVector SplitBeltRates(TConstArrayView<double> Rates)
    {
        TArray<double, TInlineAllocator<8>> Prefix;
        Prefix.Add(0.0);
        for (double Rate : Rates)
            Prefix.Add(Prefix.Last() + Rate);

        FIntVector BestCounts(0);
        double BestImbalance = TNumericLimits<double>::Max();
        int32 BestJunctions = MAX_int32;
        for (int32 Branches = 2; Branches <= FMath::Min(Rates.Num(), 3); ++Branches)
        {
            FIntVector Counts(0);
            const double Share = Prefix.Last() / Branches;
            int32 Start = 0;
            double Imbalance = 0.0;
            int32 Junctions = 1;
            for (int32 Branch = 0; Branch < Branches; ++Branch)
            {
                const int32 LastCut = Rates.Num() - (Branches - Branch - 1);
                int32 Cut = Branch == Branches - 1 ? LastCut : Start + 1;
                if (Branch != Branches - 1)
                {
                    const double Target = (Branch + 1) * Share;
                    while (Cut < LastCut &&
                           FMath::Abs(Prefix[Cut + 1] - Target) < FMath::Abs(Prefix[Cut] - Target))
                        ++Cut;
                }
                Counts[Branch] = Cut - Start;
                Junctions += Counts[Branch] / 2;
                Imbalance += FMath::Square((Prefix[Cut] - Prefix[Start] - Share) / Prefix.Last());
                Start = Cut;
            }
            if (Imbalance + UE_DOUBLE_SMALL_NUMBER < BestImbalance ||
                (FMath::IsNearlyEqual(Imbalance, BestImbalance, UE_DOUBLE_SMALL_NUMBER) && Junctions < BestJunctions))
            {
                BestCounts = Counts;
                BestImbalance = Imbalance;
                BestJunctions = Junctions;
            }
        }
        return BestCounts;
    }

    FIntVector ChooseBeltShares(double HighRate, double LowRate, double BeltCapacity)
    {
        const double Rate = HighRate + LowRate;
        FIntVector ClosestDirectShares(0);
        double BestError = (Rate / 2.0 - LowRate) / 2.0;
        // A short eight-share tree cannot supply a smaller nonzero fraction. Finer trees stay direct.
        const bool bNeedsFineSplit = LowRate * 8.0 < Rate;
        const int32 MaxDirectShares = bNeedsFineSplit ? 24 : 8;
        // Two- and three-way splitters can realize these totals. A small unused share can return upstream.
        for (const int32 Slots : {3, 4, 6, 8, 9, 12, 16, 18, 24})
        {
            if (Slots > 12 && !bNeedsFineSplit)
                break;
            const int32 ReturnShares = Slots <= 12 ? 2 : 0;
            for (int32 Used = Slots; Used >= FMath::Max(3, Slots - ReturnShares); --Used)
            {
                const int32 Low = FMath::RoundToInt(LowRate * Used / Rate);
                if (Low < 1 || Low * 2 >= Used || Rate * Slots / Used > BeltCapacity + MinRate)
                    continue;
                if (FMath::IsNearlyEqual(LowRate * Used, Rate * Low, MinRate))
                    return FIntVector(Used - Low, Low, Slots - Used);

                // Approximate only with a short tree and no return belt. A new tree must at least halve the error of an even split.
                const double Error = FMath::Abs(LowRate - Rate * Low / Used);
                if (Used == Slots && Slots <= MaxDirectShares && Error + MinRate < BestError)
                {
                    ClosestDirectShares = FIntVector(Used - Low, Low, 0);
                    BestError = Error;
                }
            }
        }
        return ClosestDirectShares;
    }
}

int32 FBuildPlanGenerator::FindMeterBeltTier(double Rate, int32 SelectedTier)
{
    // A branch exactly matching a slower belt leaves the remaining supply available immediately.
    for (int32 Tier = 1; Tier < SelectedTier; ++Tier)
        if (FMath::IsNearlyEqual(BeltItemsPerMinute(Tier), Rate, MinRate))
            return Tier;
    return 0;
}

FVector FBuildPlanGenerator::FFlowPort::Location() const
{
    return Belt ? Belt->GetComponentLocation() : Pipe->GetComponentLocation();
}

UFGFactoryConnectionComponent* FBuildPlanGenerator::BuildRowBeltInlet(TConstArrayView<FMachineBeltInlet> Inlets,
                                                                       double RatePerMachine, int32 ManifoldTier)
{
    if (Inlets.Num() == 1)
        return Inlets[0].Port;

    const FVector Position = ManifoldTier > 0 ? Inlets[0].SplitterPosition
        : (Inlets[0].SplitterPosition + Inlets.Last().SplitterPosition) * 0.5;
    if (Production && Inlets.Num() == 5 && ManifoldTier == 0 && RatePerMachine > MinRate &&
        6.0 * RatePerMachine <= Production->BeltCapacity + MinRate &&
        FindMeterBeltTier(2.0 * RatePerMachine, Production->BeltTier) == 0)
    {
        // Split into six equal streams and return one upstream. The trunk carries six shares and the machines get five.
        const FVector MergerPosition = Position + FVector(0.0, bRowTurned ? 450.0 : -450.0, 0.0);
        const auto MergerPorts = SpawnSplitterOrMerger(MergerPosition, EBuildable::Merger, bRowTurned);
        auto* Output = FindBeltPort(MergerPorts, EFactoryConnectionDirection::FCD_OUTPUT);
        auto* Return = FindBeltPort(MergerPorts, EFactoryConnectionDirection::FCD_INPUT);
        if (!Output || !Return)
            return nullptr;

        TArray<FMachineBeltInlet, TInlineAllocator<6>> EqualBranches(Inlets.GetData(), Inlets.Num());
        EqualBranches.Add({Return, Inlets.Last().SplitterPosition});
        auto* SplitterInput = BuildRowBeltInlet(EqualBranches, 0.0, 0);
        if (!SplitterInput || !SpawnBeltAndConnect(Output, SplitterInput, {}, {}, {}, true))
            return nullptr;
        return FindBeltPort(MergerPorts, EFactoryConnectionDirection::FCD_INPUT);
    }

    const auto Ports = SpawnSplitterOrMerger(Position, EBuildable::Splitter, bRowTurned);
    UFGFactoryConnectionComponent* Input = nullptr;
    TArray<UFGFactoryConnectionComponent*, TInlineAllocator<3>> Outputs;
    for (auto* Port : Ports)
        if (Port->GetDirection() == EFactoryConnectionDirection::FCD_INPUT)
            Input = Port;
        else if (Port->GetDirection() == EFactoryConnectionDirection::FCD_OUTPUT)
            Outputs.Add(Port);
    if (!Input || Outputs.Num() != 3)
        return nullptr;

    Outputs.Sort([](const UFGFactoryConnectionComponent& A, const UFGFactoryConnectionComponent& B)
    {
        return A.GetComponentLocation().X < B.GetComponentLocation().X;
    });
    // In a serial row each short tap is capped at the machine's exact rate, leaving the balance for the rest of the row.
    FIntVector Counts(1, Inlets.Num() - 1, 0);
    if (ManifoldTier == 0)
    {
        TArray<double, TInlineAllocator<8>> EqualRates;
        EqualRates.Init(1.0, Inlets.Num());
        Counts = SplitBeltRates(EqualRates);
    }
    const int32 LargestGroup = FMath::Max3(Counts.X, Counts.Y, Counts.Z);
    int32 Start = 0;
    for (int32 Branch = 0; Branch < 3 && Counts[Branch] > 0; ++Branch)
    {
        auto* Receiver = BuildRowBeltInlet(Inlets.Slice(Start, Counts[Branch]), RatePerMachine, ManifoldTier);
        if (!Receiver)
            return nullptr;
        // Use both side ports for a two-way split so routes lead toward their corresponding machines.
        auto* Output = Outputs[Counts.Z > 0 ? Branch : Branch * 2];
        int32 MeterTier = 0;
        if (ManifoldTier > 0 && Counts[Branch] == 1)
            MeterTier = ManifoldTier;
        else if (Production && Counts[Branch] < LargestGroup)
            MeterTier = FindMeterBeltTier(Counts[Branch] * RatePerMachine, Production->BeltTier);
        if (MeterTier > 0)
            SpawnBeltAndConnect(Output, Receiver, {}, {}, {}, true, MeterTier);
        else
            SpawnLiftOrBeltAndConnect(Output, Receiver);
        if (bBuildFailed)
            return nullptr;
        Start += Counts[Branch];
    }
    return Input;
}

void FBuildPlanGenerator::WirePowerRoute(UFGPowerConnectionComponent* From, UFGPowerConnectionComponent* To)
{
    if (!From || !To)
    {
        bBuildFailed = true;
        return;
    }
    constexpr double RelayDistance = 7500;
    const FVector Start = From->GetComponentLocation();
    const FVector End = To->GetComponentLocation();
    const int32 Sections = FMath::Max(1, FMath::CeilToInt(FVector::Distance(Start, End) / RelayDistance));
    for (int32 Section = 1; Section < Sections && !bBuildFailed; ++Section)
    {
        UFGPowerConnectionComponent* Relay = SpawnPowerPole(FMath::Lerp(Start, End, double(Section) / Sections));
        SpawnWireAndConnect(From, Relay);
        From = Relay;
    }
    if (!bBuildFailed)
        SpawnWireAndConnect(From, To);
}

void FBuildPlanGenerator::RecordPipePort(UFGPipeConnectionComponent* MachinePort,
                                            UFGPipeConnectionComponent* RowPort,
                                            const TArray<FItemAmount>& RecipeItems,
                                            TMap<FString, UFGPipeConnectionComponent*>& Ports)
{
    TArray<TSubclassOf<UFGItemDescriptor>, TInlineAllocator<4>> Items;
    for (const FItemAmount& Amount : RecipeItems)
        if (IsPipeItem(Amount.ItemClass))
            Items.AddUnique(Amount.ItemClass);

    TSubclassOf<UFGItemDescriptor> Item = MachinePort->GetFluidDescriptor();
    if (!Item)
    {
        const int32 Slot = MachinePort->GetInventoryAccessIndex();
        if (Items.Num() == 1)
            Item = Items[0];
        else if (Items.IsValidIndex(Slot))
            Item = Items[Slot];
    }
    if (!Items.Contains(Item) || Ports.Contains(Item->GetName()))
    {
        if (const auto* Unassigned = Items.FindByPredicate([&](const auto& Candidate) { return !Ports.Contains(Candidate->GetName()); }))
            Item = *Unassigned;
    }
    if (Item && Items.Contains(Item) && !Ports.Contains(Item->GetName()) && !RowPort->GetConnection())
        Ports.Add(Item->GetName(), RowPort);
}

bool FBuildPlanGenerator::AddPortLabel(const FVector& Location, const FString& Text)
{
    if (bNoSigns)
        return true;
    const auto SignClass = Cache->GetBuildableClass<AFGBuildableWidgetSign>(EBuildable::PortSign);
    if (!SignClass)
        return false;
    const FRotator Rotation(0, PortSide == EPortSide::Left ? 180.0 : 0.0, 0);
    if (auto* Sign = World->SpawnActor<AFGBuildableWidgetSign>(SignClass, FTransform(Rotation, Location)))
    {
        BuildablesForBlueprint.Add(Sign);
        FPrefabSignData Data;
        Sign->GetSignPrefabData(Data);
        for (auto& Element : Data.TextElementData)
            Element.Value = Text;
        if (Data.TextElementData.IsEmpty())
            Data.TextElementData.Add(TEXT("Text"), Text);
        Sign->SetPrefabSignData(Data);
        return true;
    }
    return false;
}

FVector FBuildPlanGenerator::ReservePortPosition(int32 Slot, double Height)
{
    constexpr double PortClearance = 600.0;
    const bool bSharedFuel = Production && Production->InternalFuelGeneratorsPerGroup > 0;
    const double PortSpacing = FootprintLimit && bCompact && bSharedFuel ? 375.0 : 500.0;
    constexpr double FootprintPadding = 180.0;
    const double X = PortSide == EPortSide::Left ? PlatformBounds.Min.X - PortClearance
                                                  : PlatformBounds.Max.X + PortClearance;
    const auto& Ground = Floors.FindChecked(GroundFloor);
    const FVector2D Position(X, Ground.Footprint.GetCenter().Y + Slot * PortSpacing);
    const FVector2D Padding(FootprintPadding, FootprintPadding);
    ExternalPortBounds += Position - Padding;
    ExternalPortBounds += Position + Padding;
    return FVector(Position, Ground.DeckZ + Height);
}

FVector FBuildPlanGenerator::ReserveMaterialPort(bool bImport, double Height)
{
    return ReservePortPosition(bImport ? ++InputPortCount : -++OutputPortCount, Height);
}

UFGFactoryConnectionComponent* FBuildPlanGenerator::SpawnBeltTerminal(const FVector& Location, bool bImport)
{
    const FVector Outward = PortSide == EPortSide::Left ? -FVector::ForwardVector : FVector::ForwardVector;
    const EBuildable Type = bImport ? EBuildable::Splitter : EBuildable::Merger;
    const auto OutDirection = bImport ? EFactoryConnectionDirection::FCD_INPUT : EFactoryConnectionDirection::FCD_OUTPUT;
    const auto InDirection = bImport ? EFactoryConnectionDirection::FCD_OUTPUT : EFactoryConnectionDirection::FCD_INPUT;
    auto& LocalYaw = bImport ? SplitterInputYaw : MergerOutputYaw;
    if (!LocalYaw.IsSet())
    {
        // The buildable's root is static. Find the connector orientation before spawning at the final yaw.
        const auto Probe = SpawnSplitterOrMerger(Location, Type, false, 0.0);
        auto* Port = FindBeltPort(Probe, OutDirection);
        if (!Port)
            return nullptr;
        LocalYaw = Port->GetConnectorNormal().Rotation().Yaw;
        BuildablesForBlueprint.Pop()->Destroy();
    }
    auto Ports = SpawnSplitterOrMerger(Location, Type, false, Outward.Rotation().Yaw - LocalYaw.GetValue());
    const auto* External = FindBeltPort(Ports, OutDirection);
    if (!External || FVector::DotProduct(External->GetConnectorNormal(), Outward) < 0.99)
        return nullptr;

    Ports.Sort([&](const auto& A, const auto& B)
    {
        return FVector::DotProduct(A.GetConnectorNormal(), Outward) <
               FVector::DotProduct(B.GetConnectorNormal(), Outward);
    });
    return FindBeltPort(Ports, InDirection);
}

FBuildPlanGenerator::FFlowPort FBuildPlanGenerator::SpawnFlowTerminal(bool bImport,
    TSubclassOf<UFGItemDescriptor> Item, double Rate, int32 Lane)
{
    const bool bPipe = IsPipeItem(Item);
    const FVector Location = ReserveMaterialPort(bImport, bPipe ? 175.0 : 100.0);
    const FString ItemName = UFGItemDescriptor::GetItemName(Item).ToString();
    const TCHAR* Direction = bImport ? TEXT("IN") : TEXT("OUT");
    const FString Label = Rate > MinRate
        ? FString::Printf(TEXT("%s %s %.2f%s [%d]"), Direction, *ItemName, Rate,
                          bPipe ? TEXT(" m3/min") : TEXT("/min"), Lane)
        : FString::Printf(TEXT("%s %s"), Direction, *ItemName);
    if (!AddPortLabel(Location + FVector(0, 0, 280), Label))
        return {};
    if (bPipe)
    {
        const FVector Inward = PortSide == EPortSide::Left ? FVector::ForwardVector : -FVector::ForwardVector;
        auto Ports = SpawnPipeCross(Location);
        Ports.Sort([&](const auto& A, const auto& B)
        {
            return FVector::DotProduct(A.GetConnectorNormal(), Inward) >
                   FVector::DotProduct(B.GetConnectorNormal(), Inward);
        });
        return Ports.Num() == 4 ? FFlowPort{nullptr, Ports[0], GroundFloor} : FFlowPort{};
    }
    return {SpawnBeltTerminal(Location, bImport), nullptr, GroundFloor};
}

bool FBuildPlanGenerator::BuildExternalPower(FString& OutError)
{
    const FVector Entry = ReservePortPosition(0, 0);
    auto* PowerEntry = SpawnPowerPole(Entry);
    WirePowerRoute(PowerEntry, FirstMachinePole);
    if (bBuildFailed || !AddPortLabel(Entry + FVector(0, 0, 450), TEXT("FACTORY POWER")))
    {
        OutError = TEXT("Could not connect the factory to its external power pole");
        return false;
    }

    // Use a chain of dedicated poles for logistics equipment so the row poles retain their connection slots.
    CachedPowerConnections.FirstPole = PowerEntry;
    return true;
}

bool FBuildPlanGenerator::ConnectFlow(FFlowPort From, FFlowPort To, TSubclassOf<UFGItemDescriptor> Item, double Rate, int32 BeltTier)
{
    if (!From || !To || bool(From.Pipe) != bool(To.Pipe))
        return false;
    const FVector Start = From.Location();
    const FVector End = To.Location();
    if (From.Belt)
    {
        const bool bCrossFloor = From.Floor != To.Floor;
        if (!bCrossFloor && CanRunBeltDirectly(From.Belt, To.Belt))
            return SpawnBeltAndConnect(From.Belt, To.Belt, {}, {}, {}, false, BeltTier);

        const double StartY = From.AisleY.Get(Start.Y);
        const double EndY = To.AisleY.Get(End.Y);
        const double ShaftY = (StartY + EndY) / 2.0;
        if (!bCrossFloor && (From.AisleY || To.AisleY))
        {
            for (const double TrackX : {(Start.X + End.X) / 2.0, Start.X, End.X})
                if (CanRunBeltViaAisle(Start, End, TrackX, StartY, EndY))
                    return SpawnBeltAndConnect(From.Belt, To.Belt, TrackX, From.AisleY, To.AisleY, false, BeltTier);
            if (bCompact)
            {
                const double MinX = FMath::Min(Start.X, End.X);
                const double MaxX = FMath::Max(Start.X, End.X);
                // Look beside the connected rows before committing to a route around the whole floor.
                for (const double Offset : {250.0, 500.0, 750.0})
                    for (const double TrackX : {MinX - Offset, MaxX + Offset})
                        if (CanRunBeltViaAisle(Start, End, TrackX, StartY, EndY))
                            return SpawnBeltAndConnect(From.Belt, To.Belt, TrackX, From.AisleY, To.AisleY, false, BeltTier);
            }
        }

        if (bCrossFloor && bCompact && bNoFoundations)
        {
            const double Bottom = FMath::Min(Start.Z, End.Z);
            const double Top = FMath::Max(Start.Z, End.Z);
            const double Stagger = Top - Bottom > 4000.0 ? ProductionLiftStagger : 0.0;
            const double MiddleX = (Start.X + End.X) / 2.0;
            for (const double X : {MiddleX, Start.X, End.X, MiddleX - 250.0, MiddleX + 250.0})
            {
                if (X <= PlatformBounds.Min.X + 170.0 || X >= PlatformBounds.Max.X - 170.0)
                    continue;
                for (const double Y : {ShaftY, StartY, EndY})
                {
                    if (Y <= PlatformBounds.Min.Y || Y >= PlatformBounds.Max.Y)
                        continue;
                    // Reserve the full shaft and the stagger used to join consecutive lift sections.
                    const FBox Shaft(FVector(X - 150.0, Y - 150.0, Bottom - 100.0),
                                     FVector(X + 150.0, Y + Stagger + 150.0, Top + 100.0));
                    const auto Overlaps = [&](const FBox& Box) { return Box.Intersect(Shaft); };
                    if (MachineClearances.ContainsByPredicate(Overlaps) ||
                        InteriorLiftClearances.ContainsByPredicate(Overlaps) ||
                        !CanRunBeltViaAisle(Start, FVector(X, Y, Start.Z), X, StartY, Y) ||
                        !CanRunBeltViaAisle(FVector(X, Y, End.Z), End, X, Y, EndY))
                        continue;
                    InteriorLiftClearances.Add(Shaft);
                    return ConnectRowConveyors(From.Belt, To.Belt, X, true, From.AisleY, To.AisleY, Y, false, BeltTier);
                }
            }
        }

        if (FootprintLimit && bCrossFloor)
        {
            // Use several positions along each side before growing the corridor outward.
            TArray<FBox2D>* BestLane = nullptr;
            double BestCost = TNumericLimits<double>::Max();
            FVector2D BestPosition;
            FBox2D BestSpan(ForceInit);
            for (const bool bLeft : {true, false})
            {
                auto& Lanes = bLeft ? LeftConveyorLanes : RightConveyorLanes;
                Lanes.SetNum(FMath::Max(Lanes.Num(), 3));
                for (int32 Lane = 0; Lane < 3; ++Lane)
                {
                    const double Offset = 520.0 + Lane * 300.0;
                    const double X = bLeft ? PlatformBounds.Min.X - Offset : PlatformBounds.Max.X + Offset;
                    for (double Y = PlatformBounds.Min.Y + 280.0; Y + 380 <= PlatformBounds.Max.Y; Y += 580.0)
                    {
                        const FBox2D Span(FVector2D(Y - 130.0, FMath::Min(Start.Z, End.Z) - 130.0),
                                          FVector2D(Y + 380.0, FMath::Max(Start.Z, End.Z) + 130.0));
                        if (Lanes[Lane].ContainsByPredicate([&](const FBox2D& Used) { return Used.Intersect(Span); }))
                            continue;
                        const double Cost = FMath::Abs(Start.X - X) + FMath::Abs(End.X - X) +
                                            FMath::Abs(StartY - Y) + FMath::Abs(EndY - Y) + Lane * 450.0;
                        if (Cost < BestCost)
                        {
                            BestCost = Cost;
                            BestPosition = FVector2D(X, Y);
                            BestSpan = Span;
                            BestLane = &Lanes[Lane];
                        }
                    }
                }
            }
            if (BestLane)
            {
                BestLane->Add(BestSpan);
                return ConnectRowConveyors(From.Belt, To.Belt, BestPosition.X, true,
                                           From.AisleY, To.AisleY, BestPosition.Y, false, BeltTier);
            }
        }

        const double SideClearance = bCrossFloor ? 130.0 : 100.0;
        const double LowY = bCrossFloor ? ShaftY : FMath::Min(StartY, EndY);
        const double HighY = bCrossFloor ? ShaftY + ProductionLiftStagger : FMath::Max(StartY, EndY);
        // Consecutive lifts share one side corridor and stagger along it.
        const FBox2D RouteSpan(FVector2D(LowY - SideClearance, FMath::Min(Start.Z, End.Z) - 130.0),
                              FVector2D(HighY + SideClearance, FMath::Max(Start.Z, End.Z) + 130.0));
        const auto FindLane = [&](const TArray<TArray<FBox2D>>& Lanes)
        {
            const int32 Reusable = Lanes.IndexOfByPredicate([&](const TArray<FBox2D>& Spans)
            {
                return !Spans.ContainsByPredicate([&](const FBox2D& Span) { return Span.Intersect(RouteSpan); });
            });
            return Reusable == INDEX_NONE ? Lanes.Num() : Reusable;
        };
        const int32 LeftLane = FindLane(LeftConveyorLanes);
        const int32 RightLane = FindLane(RightConveyorLanes);
        const double LeftX = PlatformBounds.Min.X - 520.0 - LeftLane * 300.0;
        const double RightX = PlatformBounds.Max.X + 520.0 + RightLane * 300.0;
        const bool bUseLeft = FMath::Abs(Start.X - LeftX) + FMath::Abs(End.X - LeftX) <=
                              FMath::Abs(Start.X - RightX) + FMath::Abs(End.X - RightX);
        auto& Lanes = bUseLeft ? LeftConveyorLanes : RightConveyorLanes;
        const int32 Lane = bUseLeft ? LeftLane : RightLane;
        if (Lane == Lanes.Num())
            Lanes.AddDefaulted();
        Lanes[Lane].Add(RouteSpan);
        return ConnectRowConveyors(From.Belt, To.Belt, bUseLeft ? LeftX : RightX, bCrossFloor,
                                   From.AisleY, To.AisleY, {}, false, BeltTier);
    }

    // Short producer-to-manifold links inherit head lift from their supply. A rising edge starts
    // its first pump close enough to the source to be fed without climbing a whole floor first.
    double HeadCeiling = Start.Z + 650.0;
    if (From.Floor == To.Floor)
        return ConnectPipeRoute(From.Pipe, To.Pipe, Item, Rate, HeadCeiling);

    const double PreferredY = (Start.Y + End.Y) / 2.0;
    const double MinY = FootprintLimit ? PlatformBounds.Min.Y : PreferredY;
    const double MaxY = FootprintLimit ? MinY + FMath::Max(0.0, FootprintLimit->Y - 2000.0) : PreferredY;
    FVector2D BestShaft;
    double BestDistance = TNumericLimits<double>::Max();
    FBox BestSpace(ForceInit);
    // Keep both horizontal legs short while leaving clearance for the riser and its pump poles.
    for (const double Side : {-1.0, 1.0})
    {
        // A capped layout reserves its riser corridor on the left.
        if (FootprintLimit && Side > 0.0)
            break;
        const double EdgeX = Side < 0.0 ? PlatformBounds.Min.X : PlatformBounds.Max.X;
        for (int32 Lane = 0; ; ++Lane)
        {
            const double X = EdgeX + Side * (1400.0 + 450.0 * Lane);
            const double HorizontalDistance = FMath::Abs(X - Start.X) + FMath::Abs(X - End.X);
            const bool bBeyondEndpoints = Side * (X - Start.X) >= 0.0 && Side * (X - End.X) >= 0.0;
            if (bBeyondEndpoints && HorizontalDistance >= BestDistance)
                break;
            for (double Y = MinY; Y <= MaxY; Y += 650.0)
            {
                const FBox Space(FVector(X - 160.0, Y - 140.0, FMath::Min(Start.Z, End.Z) - 150.0),
                                 FVector(X + 160.0, Y + 450.0, FMath::Max(Start.Z, End.Z) + 150.0));
                if (PipeShaftClearances.ContainsByPredicate([&](const FBox& Used) { return Used.Intersect(Space); }))
                    continue;
                const FVector2D Shaft(X, Y);
                const double Distance = FVector2D::Distance(Shaft, FVector2D(Start)) +
                                        FVector2D::Distance(Shaft, FVector2D(End));
                if (Distance < BestDistance)
                {
                    BestDistance = Distance;
                    BestShaft = FVector2D(X, Y);
                    BestSpace = Space;
                }
                if (FootprintLimit)
                    break;
            }
            if (FootprintLimit && BestSpace.IsValid)
                break;
        }
    }
    PipeShaftClearances.Add(BestSpace);
    const FVector TowardFactory = BestShaft.X < PlatformBounds.Min.X ? FVector::ForwardVector : -FVector::ForwardVector;
    const FRotator CrossRotation = FRotationMatrix::MakeFromXY(FVector::UpVector, FVector::ForwardVector).Rotator();
    const auto TakePort = [](TArray<UFGPipeConnectionComponent*>& Ports, const FVector& Facing)
    {
        Ports.Sort([&](const UFGPipeConnectionComponent& A, const UFGPipeConnectionComponent& B)
        {
            return FVector::DotProduct(A.GetConnectorNormal(), Facing) < FVector::DotProduct(B.GetConnectorNormal(), Facing);
        });
        return Ports.Pop();
    };
    const int32 FirstRouteBuildable = BuildablesForBlueprint.Num();
    auto Entry = SpawnPipeCross(FVector(BestShaft, Start.Z), CrossRotation);
    auto Exit = SpawnPipeCross(FVector(BestShaft, End.Z), CrossRotation);
    if (Entry.Num() != 4 || Exit.Num() != 4)
        return false;
    const FVector AlongShaft = End.Z > Start.Z ? FVector::UpVector : FVector::DownVector;
    auto* RiseIn = TakePort(Entry, AlongShaft);
    auto* RiseOut = TakePort(Exit, -AlongShaft);
    if (!ConnectPipeRoute(From.Pipe, TakePort(Entry, TowardFactory), Item, 0.0, HeadCeiling) ||
        !ConnectPipeRoute(RiseIn, RiseOut, Item, 0.0, HeadCeiling) ||
        !ConnectPipeRoute(TakePort(Exit, TowardFactory), To.Pipe, Item, Rate, HeadCeiling))
        return false;

    // The route owns the pipes, junctions, and pump power hardware built by these calls.
    if (FootprintLimit)
        for (int32 Index = FirstRouteBuildable; Index < BuildablesForBlueprint.Num(); ++Index)
            CrossFloorPipeBuildables.Add(BuildablesForBlueprint[Index]);
    return true;
}

bool FBuildPlanGenerator::ConnectPipeRoute(UFGPipeConnectionComponent* From, UFGPipeConnectionComponent* To,
    TSubclassOf<UFGItemDescriptor> Item, double Rate, double& HeadCeiling)
{
    UFGPipeConnectionComponent* Previous = From;
    const FVector Start = From->GetComponentLocation();
    const FVector End = To->GetComponentLocation();
    const FVector Delta = End - Start;
    const auto ConnectLeg = [&](UFGPipeConnectionComponent* Destination)
    {
        // Leave room for the bends at each end within the vanilla 56 m pipe length.
        constexpr double PipeSectionLength = 4500.0;
        const FVector LegStart = Previous->GetComponentLocation();
        const FVector LegEnd = Destination->GetComponentLocation();
        const FVector Direction = (LegEnd - LegStart).GetSafeNormal();
        const int32 Sections = FMath::CeilToInt(FVector::Distance(LegStart, LegEnd) / PipeSectionLength);
        for (int32 Section = 1; Section < Sections; ++Section)
        {
            auto Ports = SpawnPipeCross(FMath::Lerp(LegStart, LegEnd, double(Section) / Sections), Direction.Rotation());
            if (Ports.Num() < 2)
                return false;
            Ports.Sort([&](const UFGPipeConnectionComponent& A, const UFGPipeConnectionComponent& B)
            {
                return FVector::DotProduct(A.GetConnectorNormal(), Direction) <
                       FVector::DotProduct(B.GetConnectorNormal(), Direction);
            });
            if (!SpawnPipeAndConnect(Previous, Ports[0]))
                return false;
            Previous = Ports.Last();
        }
        return SpawnPipeAndConnect(Previous, Destination);
    };
    const auto InsertDevice = [&](EBuildable Type, double At, double Limit)
    {
        const auto Class = Cache->GetBuildableClass<AFGBuildablePipelinePump>(Type);
        const FTransform Transform((End - Start).Rotation(), FMath::Lerp(Start, End, At));
        auto* Device = Class ? World->SpawnActor<AFGBuildablePipelinePump>(Class, Transform) : nullptr;
        if (!Device)
            return false;
        BuildablesForBlueprint.Add(Device);
        auto Ports = Device->GetPipeConnections();
        if (Ports.Num() != 2)
            return false;
        if (Ports[0]->GetPipeConnectionType() == EPipeConnectionType::PCT_PRODUCER ||
            Ports[1]->GetPipeConnectionType() == EPipeConnectionType::PCT_CONSUMER)
            Swap(Ports[0], Ports[1]);
        if (Limit > MinRate)
            Device->SetUserFlowLimit(Limit / 60.0);
        if (!ConnectLeg(Ports[0]))
            return false;
        Previous = Ports[1];
        if (Device->RunsOnPower())
        {
            auto* DevicePower = Device->FindComponentByClass<UFGPowerConnectionComponent>();
            auto* Pole = SpawnPowerPole(Device->GetActorLocation() + FVector(0, 300, -150));
            WirePowerRoute(CachedPowerConnections.FirstPole, Pole);
            WirePowerRoute(Pole, DevicePower);
            CachedPowerConnections.FirstPole = Pole;
        }
        return !bBuildFailed;
    };

    if (UFGItemDescriptor::GetForm(Item) == EResourceForm::RF_LIQUID && Delta.Z > 1.0)
    {
        // Head lift resets at each powered pump. Keep clearance for connector offsets and bends.
        const EBuildable Pump = bUseMk2Pump ? EBuildable::PipePump2 : EBuildable::PipePump;
        const double SafeHead = bUseMk2Pump ? 4500.0 : 1700.0;
        const double MinSpacingZ = 350.0 * Delta.Z / Delta.Size();
        double LastDeviceZ = Start.Z;
        while (End.Z > HeadCeiling)
        {
            const double PumpZ = FMath::Min(HeadCeiling - 100.0, End.Z - MinSpacingZ);
            if (PumpZ < LastDeviceZ + MinSpacingZ || !InsertDevice(Pump, (PumpZ - Start.Z) / Delta.Z, 0.0))
                return false;
            HeadCeiling = PumpZ + SafeHead;
            LastDeviceZ = PumpZ;
        }
    }
    if (Rate > MinRate)
    {
        const FVector DeviceLocation = FMath::Lerp(Previous->GetComponentLocation(), End, 0.65);
        const double At = Delta.IsNearlyZero() ? 0.0 : FVector::DotProduct(DeviceLocation - Start, Delta) / Delta.SizeSquared();
        if (!InsertDevice(EBuildable::PipeValve, At, Rate))
            return false;
    }

    return ConnectLeg(To) && !bBuildFailed;
}

TArray<FBuildPlanGenerator::FFlowPort> FBuildPlanGenerator::ExpandWeightedBelt(FFlowPort Root,
    TSubclassOf<UFGItemDescriptor> Item, FIntVector Shares)
{
    const auto Wrap = [&](UFGFactoryConnectionComponent* Port)
    {
        return FFlowPort{Port, nullptr, Root.Floor, Root.AisleY};
    };
    TArray<UFGFactoryConnectionComponent*> ReturnPorts;
    if (Shares.Z > 0)
    {
        ReturnPorts = SpawnSplitterOrMerger(Root.Location() - FVector(400.0, 0.0, 0.0), EBuildable::Merger);
        auto* In = FindBeltPort(ReturnPorts, EFactoryConnectionDirection::FCD_INPUT);
        auto* Out = FindBeltPort(ReturnPorts, EFactoryConnectionDirection::FCD_OUTPUT);
        if (!Out || !ConnectFlow(Root, Wrap(In), Item, 0.0))
            return {};
        Root = Wrap(Out);
    }

    TArray<FFlowPort> Groups[3];
    const auto GroupAt = [&](int32 Slot)
    {
        return Slot < Shares.X ? 0 : Slot < Shares.X + Shares.Y ? 1 : 2;
    };
    const auto Split = [&](const auto& Self, FFlowPort Port, int32 First, int32 Count) -> bool
    {
        if (GroupAt(First) == GroupAt(First + Count - 1))
        {
            Groups[GroupAt(First)].Add(Port);
            return true;
        }
        int32 BestBranches = 0;
        int32 BestMixed = MAX_int32;
        for (int32 Branches = 2; Branches <= 3; ++Branches)
        {
            if (Count % Branches != 0)
                continue;
            const int32 Width = Count / Branches;
            int32 Mixed = 0;
            for (int32 Offset = 0; Offset < Count; Offset += Width)
                Mixed += GroupAt(First + Offset) != GroupAt(First + Offset + Width - 1) ? 1 : 0;
            if (Mixed < BestMixed)
            {
                BestBranches = Branches;
                BestMixed = Mixed;
            }
        }
        if (!BestBranches)
            return false;
        const double EqualRates[] = {1.0, 1.0, 1.0};
        const auto Ports = ExpandFlow(Port, true, BestBranches, 0, Item, MakeArrayView(EqualRates, BestBranches));
        if (Ports.Num() != BestBranches)
            return false;
        const int32 Width = Count / BestBranches;
        for (int32 Branch = 0; Branch < BestBranches; ++Branch)
            if (!Self(Self, Ports[Branch], First + Branch * Width, Width))
                return false;
        return true;
    };
    if (!Split(Split, Root, 0, Shares.X + Shares.Y + Shares.Z))
        return {};

    for (const FFlowPort& Port : Groups[2])
        if (!ConnectFlow(Port, Wrap(FindBeltPort(ReturnPorts, EFactoryConnectionDirection::FCD_INPUT)), Item, 0.0))
            return {};

    TArray<FFlowPort> Result;
    for (int32 Group = 0; Group < 2; ++Group)
    {
        const auto& Ports = Groups[Group];
        if (Ports.Num() == 1)
        {
            Result.Add(Ports[0]);
            continue;
        }
        FVector Position = (Ports[0].Location() + Ports.Last().Location()) * 0.5;
        Position.X -= 450.0;
        Position.Y = Root.AisleY.Get(Position.Y) + Group * 260.0;
        const auto MergePorts = SpawnSplitterOrMerger(Position, EBuildable::Merger);
        const auto Out = Wrap(FindBeltPort(MergePorts, EFactoryConnectionDirection::FCD_OUTPUT));
        if (!Out)
            return {};
        const int32 DirectFeeds = Ports.Num() <= 3 ? Ports.Num() : 2;
        for (int32 Index = 0; Index < DirectFeeds; ++Index)
            if (!ConnectFlow(Ports[Index], Wrap(FindBeltPort(MergePorts, EFactoryConnectionDirection::FCD_INPUT)), Item, 0.0))
                return {};
        if (DirectFeeds < Ports.Num())
        {
            // The remaining streams merge into the last inlet, leaving the main outlet free for the receiver.
            const auto In = Wrap(FindBeltPort(MergePorts, EFactoryConnectionDirection::FCD_INPUT));
            const int32 Remaining = Ports.Num() - DirectFeeds;
            const auto Targets = ExpandFlow(In, false, Remaining, 0, Item);
            if (Targets.Num() != Remaining)
                return {};
            for (int32 Index = 0; Index < Remaining; ++Index)
                if (!ConnectFlow(Ports[DirectFeeds + Index], Targets[Index], Item, 0.0))
                    return {};
        }
        Result.Add(Out);
    }
    return Result;
}

TArray<FBuildPlanGenerator::FFlowPort> FBuildPlanGenerator::ExpandFlow(FFlowPort Root, bool bSource, int32 Links,
    int32 OverflowLinks, TSubclassOf<UFGItemDescriptor> Item, TConstArrayView<double> Rates)
{
    if (Links == 0)
        return {};
    if (Links == 1)
        return {Root};

    const bool bRateSplit = bSource && Root.Belt && Rates.Num() == Links;
    const FIntVector Counts = bRateSplit ? SplitBeltRates(Rates) : FIntVector(0);
    if (Production && bRateSplit && OverflowLinks == 0 && Counts.Z == 0)
    {
        const TConstArrayView<double> GroupRates[] = {Rates.Left(Counts.X), Rates.RightChop(Counts.X)};
        const double Totals[] = {Algo::Accumulate(GroupRates[0], 0.0), Algo::Accumulate(GroupRates[1], 0.0)};
        const int32 High = Totals[0] >= Totals[1] ? 0 : 1;
        const double LowRate = Totals[1 - High];
        const bool bLowIsMetered = GroupRates[1 - High].Num() == 1 && FindMeterBeltTier(LowRate, Production->BeltTier) > 0;
        if (!bLowIsMetered && !FMath::IsNearlyEqual(Totals[High], LowRate, MinRate))
        {
            // Match the demand of whole groups before dividing either group among its destinations.
            const FIntVector Shares = ChooseBeltShares(Totals[High], LowRate, Production->BeltCapacity);
            if (Shares.X > 0)
            {
                auto Groups = ExpandWeightedBelt(Root, Item, Shares);
                if (Groups.Num() != 2)
                    return {};
                if (High == 1)
                    Groups.Swap(0, 1);
                auto Ports = ExpandFlow(Groups[0], true, Counts.X, 0, Item, GroupRates[0]);
                if (Ports.Num() != Counts.X)
                    return {};
                Ports.Append(ExpandFlow(Groups[1], true, Counts.Y, 0, Item, GroupRates[1]));
                return Ports;
            }
        }
    }

    TArray<FFlowPort> Ports;
    for (int32 Index = 0; Index < Links - 1; ++Index)
    {
        // Extend each branch toward a separate junction before routing to the other rows.
        FVector Position = Root.Location();
        if (Root.Belt)
        {
            // Keep splitters and mergers beside their port instead of sending the trunk to the outer corridor.
            Position.X -= 250.0;
            Position.Y = Root.AisleY.Get(Position.Y) + 100.0 * ((LogisticsJunction++ % 3) - 1);
        }
        else if (FootprintLimit)
        {
            // Branches use the side corridors without extending the footprint past either end of the factory.
            double BestCost = TNumericLimits<double>::Max();
            FBox Best(ForceInit);
            for (const double X : {PlatformBounds.Min.X - 450.0, PlatformBounds.Max.X + 400.0,
                                   PlatformBounds.Min.X - 750.0, PlatformBounds.Max.X + 1000.0})
            {
                for (double Y = PlatformBounds.Min.Y + 220.0; Y + 220.0 <= PlatformBounds.Max.Y; Y += 400.0)
                {
                    const FBox Space(FVector(X - 145.0, Y - 145.0, Position.Z - 140.0),
                                     FVector(X + 145.0, Y + 145.0, Position.Z + 140.0));
                    if (PipeJunctionClearances.ContainsByPredicate([&](const FBox& Used) { return Used.Intersect(Space); }))
                        continue;
                    if (FMath::IsNearlyEqual(Position.Z, Floors.FindChecked(GroundFloor).DeckZ + 175.0, 175.0) &&
                        ExternalPortBounds.Intersect(FBox2D(FVector2D(Space.Min), FVector2D(Space.Max))))
                        continue;
                    const double Cost = FMath::Abs(X - Position.X) + FMath::Abs(Y - Position.Y);
                    if (Cost < BestCost)
                    {
                        BestCost = Cost;
                        Best = Space;
                    }
                }
            }
            if (!Best.IsValid)
                return {};
            Position = Best.GetCenter();
            PipeJunctionClearances.Add(Best);
        }
        else
        {
            // Keep a riser's manifold on its side of the factory.
            if (Position.X > PlatformBounds.GetCenter().X)
                Position.X = FMath::Max(Position.X + 500.0, PlatformBounds.Max.X + 600.0);
            else
                Position.X = FMath::Min(Position.X - 500.0, PlatformBounds.Min.X - 600.0);
            Position.Y += 400.0 * ((LogisticsJunction++ % 5) + 1);
        }
        FFlowPort Trunk;
        FFlowPort First;
        FFlowPort Next;
        FFlowPort Third;
        if (Root.Pipe)
        {
            auto Cross = SpawnPipeCross(Position);
            if (Cross.Num() < 3)
                return {};
            Trunk.Pipe = Cross[0];
            First.Pipe = Cross[1];
            Next.Pipe = Cross[2];
        }
        else
        {
            const bool bPriority = bSource && OverflowLinks > 0 && Index == 0;
            TArray<UFGFactoryConnectionComponent*> Connectors;
            AFGBuildableSplitterSmart* Smart = nullptr;
            if (bPriority)
            {
                const auto Class = Cache->GetBuildableClass<AFGBuildableSplitterSmart>(EBuildable::SmartSplitter);
                Smart = Class ? World->SpawnActor<AFGBuildableSplitterSmart>(Class, FTransform(Position)) : nullptr;
                if (!Smart)
                    return {};
                BuildablesForBlueprint.Add(Smart);
                Smart->GetComponents<UFGFactoryConnectionComponent>(Connectors);
            }
            else
                Connectors = SpawnSplitterOrMerger(Position, bSource ? EBuildable::Splitter : EBuildable::Merger);

            const auto BranchDirection = bSource ? EFactoryConnectionDirection::FCD_OUTPUT : EFactoryConnectionDirection::FCD_INPUT;
            const auto TrunkDirection = bSource ? EFactoryConnectionDirection::FCD_INPUT : EFactoryConnectionDirection::FCD_OUTPUT;
            Trunk.Belt = FindBeltPort(Connectors, TrunkDirection);
            TInlineComponentArray<UFGFactoryConnectionComponent*> Branches;
            for (auto* Connector : Connectors)
                if (Connector->GetDirection() == BranchDirection)
                    Branches.Add(Connector);
            if (Branches.Num() < 2)
                return {};
            UFGFactoryConnectionComponent::SortComponentList(Branches);
            First.Belt = Branches[0];
            Next.Belt = Branches[1];
            if (Branches.Num() > 2)
                Third.Belt = Branches[2];
            if (Smart)
            {
                const auto Overflow = TSoftClassPtr<UFGItemDescriptor>(
                    FSoftObjectPath(TEXT("/Game/FactoryGame/Resource/FilteringRules/Desc_Overflow.Desc_Overflow_C"))).LoadSynchronous();
                if (!Overflow)
                    return {};
                Smart->SetSortRules({FSplitterSortRule(Overflow, 0), FSplitterSortRule(Item, 1)});
            }
        }

        Trunk.Floor = First.Floor = Next.Floor = Root.Floor;
        Trunk.AisleY = First.AisleY = Next.AisleY = Root.AisleY;
        Third.Floor = Root.Floor;
        Third.AisleY = Root.AisleY;
        const bool bConnected = bSource ? ConnectFlow(Root, Trunk, Item, 0) : ConnectFlow(Trunk, Root, Item, 0);
        if (!bConnected)
            return {};
        if (OverflowLinks > 0 && Index == 0)
        {
            const auto Overflows = Rates.IsEmpty() ? Rates : Rates.Left(OverflowLinks);
            const auto Primary = Rates.IsEmpty() ? Rates : Rates.RightChop(OverflowLinks);
            Ports = ExpandFlow(First, true, OverflowLinks, 0, Item, Overflows);
            Ports.Append(ExpandFlow(Next, true, Links - OverflowLinks, 0, Item, Primary));
            return Ports;
        }
        if (bRateSplit)
        {
            const FFlowPort Branches[] = {First, Next, Third};
            int32 Start = 0;
            for (int32 Branch = 0; Branch < 3 && Counts[Branch] > 0; ++Branch)
            {
                if (!Branches[Branch])
                    return {};
                Ports.Append(ExpandFlow(Branches[Branch], true, Counts[Branch], 0, Item,
                                        Rates.Slice(Start, Counts[Branch])));
                Start += Counts[Branch];
            }
            return Ports;
        }
        Ports.Add(First);
        Root = Next;
    }
    Ports.Add(Root);
    return Ports;
}

/// 读取实际接口，按规划的流量搭建支路和回收线路。
bool FBuildPlanGenerator::BuildProductionLogistics(const FProductionPlan& Plan, TConstArrayView<FPreparedRow> Rows,
                                                   FString& OutError)
{
    if (!BuildGeneratorPipes(OutError))
        return false;
    struct FEndpoint
    {
        FFlowPort Port;
        int32 Row = INDEX_NONE;
        double Remaining = 0;
        bool bExportOnly = false;
        bool bExternal = false;
        TArray<int32> Edges;
        int32 Line = INDEX_NONE;
        bool bResourceSink = false;
    };
    struct FEdge
    {
        int32 Source;
        int32 Sink;
        double Rate;
        FFlowPort From;
        FFlowPort To;
    };

    TMap<int32, TArray<FFlowPort>> ResourceSinkFeeds;
    TSet<FString> MaterialSet;
    for (const auto& Prepared : Rows)
    {
        const auto& Row = Prepared.Plan;
        for (const auto& Input : Row.Inputs)
            MaterialSet.Add(Input.Item);
        for (const auto& Output : Row.Outputs)
            MaterialSet.Add(Output.Item);
    }
    for (const auto& Import : Plan.Imports)
        MaterialSet.Add(Import.Key);
    for (const auto& Export : Plan.Exports)
        MaterialSet.Add(Export.Key);
    auto Materials = MaterialSet.Array();
    Materials.Sort();
    for (const FString& Material : Materials)
    {
        const auto Item = Plan.Items.FindChecked(Material);
        const FString ItemName = UFGItemDescriptor::GetItemName(Item).ToString();
        const bool bPipe = IsPipeItem(Item);
        const bool bInternalFuel = Plan.InternalFuelRate > 0.0 && Item == GeneratorFuel;
        TArray<FEndpoint> Sources;
        TArray<FEndpoint> Sinks;
        if (bInternalFuel)
        {
            // A lane can accept more fuel than its scheduled share. Its generators consume whatever arrives.
            double Remaining = Plan.InternalFuelRate;
            for (const auto& Lane : GeneratorPipeLanes)
            {
                const double Rate = FMath::Min(Remaining, Lane.Rate);
                if (Rate <= MinRate)
                    break;
                Sinks.Add({{nullptr, Lane.InternalInlet, FootprintLimit ? Lane.Floor : GroundFloor}, INDEX_NONE, Rate});
                Remaining -= Rate;
            }
            if (Remaining > MinRate || Sinks.IsEmpty())
            {
                OutError = TEXT("The generator pipe network cannot consume all of the internal fuel.");
                return false;
            }
        }
        for (int32 RowIndex = 0; RowIndex < Rows.Num(); ++RowIndex)
        {
            const auto& Row = Rows[RowIndex].Plan;
            const auto& RowPorts = RowConveyors[RowIndex];
            const auto Append = [&](const TArray<FProductionAmount>& Amounts, bool bInput)
            {
                for (const FProductionAmount& Amount : Amounts)
                {
                    if (Amount.Item != Material)
                        continue;
                    FFlowPort Port;
                    Port.Floor = RowPorts.Floor;
                    Port.AisleY = bInput ? RowPorts.InputAisleY : RowPorts.OutputAisleY;
                    if (bPipe)
                        Port.Pipe = (bInput ? RowPorts.PipeInputs : RowPorts.PipeOutputs).FindRef(Material);
                    else
                    {
                        const auto& Belts = bInput ? RowPorts.Inputs : RowPorts.Outputs;
                        if (const FItemPort* Match = Belts.FindByPredicate([&](const FItemPort& Belt) { return Belt.Item == Item; }))
                            Port.Belt = Match->Connection;
                    }
                    if (!Port)
                        return false;
                    const bool bExportOnly = !bInput && Plan.ExportByproducts.Contains(Material) &&
                        Row.Recipe.GetDefaultObject()->GetProducts()[0].ItemClass != Item;
                    auto& Endpoint = (bInput ? Sinks : Sources).Add_GetRef({Port, RowIndex, Amount.PerMinute, bExportOnly});
                    Endpoint.Line = Row.Line;
                    Endpoint.bResourceSink = Row.bResourceSink;
                }
                return true;
            };
            if (!Append(Row.Inputs, true) || !Append(Row.Outputs, false))
            {
                OutError = FString::Printf(TEXT("Cannot identify %s port on %s (row %d)"), *ItemName,
                                           *Row.Recipe->GetName(), RowIndex + 1);
                return false;
            }
        }

        const auto Terminals = [&](double Remaining, bool bImport, int32 Line = INDEX_NONE)
        {
            int32 Lane = 0;
            const double Capacity = bPipe ? Plan.PipeCapacity : Plan.BeltCapacity;
            // Split high-volume fluid demand evenly so one line does not have to run at its rated maximum.
            const double LaneRate = FootprintLimit && bPipe && Remaining > Capacity
                ? Remaining / FMath::CeilToInt(Remaining / Capacity) : Capacity;
            while (Remaining > MinRate)
            {
                const double Rate = FMath::Min(Remaining, LaneRate);
                const FFlowPort Port = SpawnFlowTerminal(bImport, Item, Rate, ++Lane);
                if (!Port)
                    return false;
                auto& Endpoint = (bImport ? Sources : Sinks).Add_GetRef({Port, INDEX_NONE, Rate, false, true});
                Endpoint.Line = Line;
                Remaining -= Rate;
            }
            return true;
        };
        const bool bSharedFuel = Plan.InternalFuelGeneratorsPerGroup > 0;
        const auto ImportOrdinaryMaterial = [&]()
        {
            const double Demand = Plan.Imports.FindRef(Material);
            const bool bWater = Material == TEXT("Desc_Water_C");
            const bool bCrude = Material == TEXT("Desc_LiquidOil_C");
            const bool bSeparateWaterByDeck = FootprintLimit.IsSet() && bWater;
            const double LiquidLaneCapacity = (bCrude ? 0.50 : (bSeparateWaterByDeck ? 0.80 : 0.87)) * Plan.PipeCapacity;
            if (!bSharedFuel || !bPipe || (!bWater && !bCrude) ||
                Demand <= Plan.PipeCapacity || !Sources.IsEmpty() || Sinks.IsEmpty() ||
                Plan.Exports.FindRef(Material) > MinRate ||
                Sinks.ContainsByPredicate([&](const auto& Sink)
                {
                    return Sink.bExternal || Sink.Line != INDEX_NONE || Sink.Remaining > LiquidLaneCapacity;
                }))
                return Terminals(Demand, true);

            double AssignedDemand = 0.0;
            for (const auto& Sink : Sinks)
                AssignedDemand += Sink.Remaining;
            if (!FMath::IsNearlyEqual(AssignedDemand, Demand, MinRate))
                return Terminals(Demand, true);

            // A consumer row belongs to only one inlet. Keep flow available under the
            // nominal pipe limit without reconnecting separate inlets through split rows.
            Sinks.StableSort([](const FEndpoint& A, const FEndpoint& B)
            {
                if (A.Port.Floor != B.Port.Floor)
                    return A.Port.Floor < B.Port.Floor;
                return A.Remaining > B.Remaining;
            });
            // Reduce loading on the highest water risers while keeping the total requested inlet flow.
            const int32 UpperWaterFloor = Sinks[0].Port.Floor + FMath::DivideAndRoundUp(
                3 * (Sinks.Last().Port.Floor - Sinks[0].Port.Floor), 4);
            bool bStartedUpperWaterBand = false;
            TArray<double> Rates;
            for (auto& Sink : Sinks)
            {
                const bool bUpperWater = bSeparateWaterByDeck && Sink.Port.Floor >= UpperWaterFloor;
                const bool bFirstUpperRow = bUpperWater && !bStartedUpperWaterBand;
                bStartedUpperWaterBand |= bUpperWater;
                const double ReducedCapacity = FMath::Max(Sink.Remaining, Plan.PipeCapacity * 0.54);
                const double LaneCapacity = bUpperWater ? FMath::Min(LiquidLaneCapacity, ReducedCapacity) : LiquidLaneCapacity;
                int32 Selected = INDEX_NONE;
                double Remaining = LaneCapacity;
                // A bounded water inlet feeds a continuous range of decks. Keep lower completed
                // lanes closed so a distant row cannot share a pipe with the lower consumers.
                const int32 FirstEligibleLane = bSeparateWaterByDeck ? FMath::Max(0, Rates.Num() - 1) : 0;
                for (int32 Index = Rates.Num() - 1; !bFirstUpperRow && Index >= FirstEligibleLane; --Index)
                {
                    const double Space = LaneCapacity - Rates[Index] - Sink.Remaining;
                    if (Space >= -MinRate && Space < Remaining)
                    {
                        Selected = Index;
                        Remaining = Space;
                    }
                }
                if (Selected == INDEX_NONE)
                    Selected = Rates.Add(0.0);
                Rates[Selected] += Sink.Remaining;
                Sink.Line = Selected;
            }
            for (int32 Index = 0; Index < Rates.Num(); ++Index)
            {
                const auto Inlet = SpawnFlowTerminal(true, Item, Rates[Index], Index + 1);
                if (!Inlet)
                    return false;
                auto& Source = Sources.Add_GetRef({Inlet, INDEX_NONE, Rates[Index], false, true});
                Source.Line = Index;
                int32 FirstDeck = MAX_int32, LastDeck = INDEX_NONE, Consumers = 0;
                for (const auto& Sink : Sinks)
                    if (Sink.Line == Index)
                    {
                        FirstDeck = FMath::Min(FirstDeck, Sink.Port.Floor);
                        LastDeck = FMath::Max(LastDeck, Sink.Port.Floor);
                        ++Consumers;
                    }
                UE_LOG(LogFactorySpawner, Display, TEXT("Independent %s inlet %d planned %.2f m3/min, capacity %.2f, decks %d–%d, rows %d."),
                    *ItemName, Index + 1, Rates[Index], Plan.PipeCapacity, FirstDeck, LastDeck, Consumers);
            }
            return true;
        };
        if (Plan.Storage)
        {
            TArray<int32> Consumers;
            for (int32 Index = 0; Index < Plan.SupermarketLines.Num(); ++Index)
            {
                const auto& Line = Plan.SupermarketLines[Index];
                if (Line.Imports.Contains(Material))
                    Consumers.Add(Index);
                if (!Terminals(Line.Exports.FindRef(Material), false, Index))
                {
                    OutError = FString::Printf(TEXT("Cannot create a supermarket byproduct export for %s"), *ItemName);
                    return false;
                }
            }
            for (const auto& Slot : StorageSlots)
                if (Slot.Material == Material)
                {
                    auto& Sink = Sinks.Add_GetRef({Slot.Intake, INDEX_NONE, Slot.Rate, false, true});
                    Sink.Line = Slot.Line;
                }
            if (!Consumers.IsEmpty())
            {
                const double FullDemand = Plan.Imports.FindChecked(Material);
                const double* SpecifiedSupply = Plan.Supplies.Find(Material);
                const double Supply = SpecifiedSupply ? FMath::Min(*SpecifiedSupply, FullDemand) : FullDemand;
                const double Capacity = bPipe ? Plan.PipeCapacity : Plan.BeltCapacity;
                const int32 Lanes = FMath::Max(1, FMath::CeilToInt(Supply / Capacity));
                const double LaneRate = SpecifiedSupply ? FMath::Min(*SpecifiedSupply / Lanes, Capacity)
                                                        : Supply / Lanes;
                int32 InletTier = 0;
                if (!bPipe && SpecifiedSupply)
                    for (int32 Tier = 1; Tier <= Plan.BeltTier; ++Tier)
                        if (FMath::IsNearlyEqual(BeltItemsPerMinute(Tier), LaneRate, MinRate))
                        {
                            InletTier = Tier;
                            break;
                        }
                for (int32 Lane = 0; Lane < Lanes; ++Lane)
                {
                    const FFlowPort Input = SpawnFlowTerminal(true, Item, LaneRate, Lane + 1);
                    const auto Branches = Input ? SplitSupermarketInput(Input, Consumers.Num(), InletTier, Item)
                                                : TArray<FFlowPort>();
                    if (Branches.Num() != Consumers.Num())
                    {
                        OutError = FString::Printf(TEXT("Cannot distribute the supermarket supply of %s"), *ItemName);
                        return false;
                    }
                    for (int32 Index = 0; Index < Consumers.Num(); ++Index)
                    {
                        const int32 Line = Consumers[Index];
                        const double Demand = Plan.SupermarketLines[Line].Imports.FindChecked(Material);
                        auto& Source = Sources.Add_GetRef({Branches[Index], INDEX_NONE, Demand / Lanes, false, true});
                        Source.Line = Line;
                    }
                }
            }
        }
        else if (!ImportOrdinaryMaterial() || !Terminals(Plan.Exports.FindRef(Material), false))
        {
            OutError = FString::Printf(TEXT("Cannot create an external port for %s"), *ItemName);
            return false;
        }


        // Feed rows from a shared belt when the intermediate product has several producers and consumers.
        const bool bSharedSolidManifold = bSharedFuel && !bPipe && Sources.Num() > 1 && Sinks.Num() > 1 &&
            !Sources.ContainsByPredicate([](const FEndpoint& Source)
                { return Source.bExternal || Source.bExportOnly || Source.Line != INDEX_NONE; }) &&
            !Sinks.ContainsByPredicate([&](const FEndpoint& Sink)
                { return Sink.bExternal || Sink.bResourceSink || Sink.Line != INDEX_NONE ||
                    Sources.ContainsByPredicate([&](const FEndpoint& Source) { return Source.Row == Sink.Row; }); });
        const bool bOneToOneSolidRows = bSharedSolidManifold && Plan.InternalFuelRate > 0.0 &&
            Sources.Num() == Sinks.Num() &&
            !Sources.ContainsByPredicate([&](const FEndpoint& Source)
                { return !FMath::IsNearlyEqual(Source.Remaining, Sources[0].Remaining, MinRate); }) &&
            !Sinks.ContainsByPredicate([&](const FEndpoint& Sink)
                { return !FMath::IsNearlyEqual(Sink.Remaining, Sources[0].Remaining, MinRate); });
        if (bOneToOneSolidRows)
            UE_LOG(LogFactorySpawner, Display, TEXT("Dedicated %s belts: %d matched rows at %.2f/min."),
                *ItemName, Sources.Num(), Sources[0].Remaining);
        if (bSharedSolidManifold && !bOneToOneSolidRows)
        {
            const TArray<FEndpoint> ConsumerRows = MoveTemp(Sinks);
            double Remaining = 0.0;
            for (const auto& Sink : ConsumerRows)
                Remaining += Sink.Remaining;

            for (int32 First = 0; First < ConsumerRows.Num();)
            {
                const int32 Lanes = FMath::Max(1, FMath::CeilToInt((Remaining - MinRate) / Plan.BeltCapacity));
                const double Target = Remaining / Lanes;
                int32 End = First + 1;
                double LaneRate = ConsumerRows[First].Remaining;
                while (End < ConsumerRows.Num())
                {
                    const double Next = LaneRate + ConsumerRows[End].Remaining;
                    if (Next > Plan.BeltCapacity + MinRate ||
                        FMath::Abs(Next - Target) > FMath::Abs(LaneRate - Target))
                        break;
                    LaneRate = Next;
                    ++End;
                }
                if (End - First == 1)
                    Sinks.Add(ConsumerRows[First]);
                else
                {
                    const auto& Anchor = ConsumerRows[First].Port;
                    FVector Position = Anchor.Location() - FVector(625.0, 0.0, 0.0);
                    Position.Y = Anchor.AisleY.Get(Position.Y);
                    const auto Ports = SpawnSplitterOrMerger(Position, EBuildable::Splitter);
                    auto* Input = FindBeltPort(Ports, EFactoryConnectionDirection::FCD_INPUT);
                    auto* Output = FindBeltPort(Ports, EFactoryConnectionDirection::FCD_OUTPUT);
                    if (!Input || !Output)
                    {
                        OutError = TEXT("Cannot create an internal conveyor manifold.");
                        return false;
                    }
                    TArray<double, TInlineAllocator<8>> Rates;
                    for (int32 Index = First; Index < End; ++Index)
                        Rates.Add(ConsumerRows[Index].Remaining);
                    const auto Branches = ExpandFlow({Output, nullptr, Anchor.Floor, Anchor.AisleY},
                        true, End - First, 0, Item, Rates);
                    if (Branches.Num() != End - First)
                    {
                        OutError = TEXT("Cannot branch an internal conveyor manifold.");
                        return false;
                    }
                    for (int32 Index = First; Index < End; ++Index)
                        if (!ConnectFlow(Branches[Index - First], ConsumerRows[Index].Port, Item, 0.0))
                        {
                            OutError = TEXT("Cannot connect a conveyor manifold to its consumer.");
                            return false;
                        }
                    Sinks.Add({{Input, nullptr, Anchor.Floor, Anchor.AisleY}, INDEX_NONE, LaneRate});
                }
                Remaining -= LaneRate;
                First = End;
            }
        }

        // Reserve production, storage and export rates before routing unwanted items to the resource sinks.
        const auto NeedsRecyclingFeed = [&](const FEndpoint& Sink)
        {
            return Sink.Row != INDEX_NONE && Rows[Sink.Row].Plan.StartupStock.ItemClass == Item;
        };
        const auto SinkPriority = [&](const FEndpoint& Sink)
        {
            return NeedsRecyclingFeed(Sink) ? 0 : Sink.bResourceSink ? 2 : 1;
        };
        Sinks.StableSort([&](const FEndpoint& A, const FEndpoint& B) { return SinkPriority(A) < SinkPriority(B); });
        const auto GatherEndpoints = [](const TArray<FEndpoint>& Ports)
        {
            TArray<FactorySpawner::Logistics::FEndpoint> Endpoints;
            Endpoints.Reserve(Ports.Num());
            for (const auto& Endpoint : Ports)
                Endpoints.Add({Endpoint.Port.Location(), Endpoint.Port.Floor, Endpoint.Row, Endpoint.Remaining,
                               Endpoint.bExportOnly, Endpoint.bExternal, Endpoint.Line, Endpoint.bResourceSink});
            return Endpoints;
        };
        const bool bAlignInternalLiquidFloors = bSharedFuel && bPipe &&
            !Sources.ContainsByPredicate([](const FEndpoint& Source) { return Source.bExternal || Source.bExportOnly; }) &&
            !Sinks.ContainsByPredicate([&](const FEndpoint& Sink)
            {
                return Sink.bExternal || Sources.ContainsByPredicate([&](const FEndpoint& Source) { return Source.Row == Sink.Row; });
            });
        if (bAlignInternalLiquidFloors)
        {
            // Finish each shared flow block in deck order so later demands cannot reconnect completed blocks.
            const auto EarlierFloor = [](const FEndpoint& A, const FEndpoint& B)
            {
                return A.Port.Floor < B.Port.Floor;
            };
            Sources.StableSort(EarlierFloor);
            Sinks.StableSort(EarlierFloor);
        }
        auto FlowSources = GatherEndpoints(Sources);
        auto FlowSinks = GatherEndpoints(Sinks);
        TArray<FactorySpawner::Logistics::FLink> Links;
        const bool bLocalFuel = bInternalFuel && FootprintLimit.IsSet() && !bAlignInternalLiquidFloors;
        if (!FactorySpawner::Logistics::PlanMaterialFlow(FlowSources, FlowSinks, bPipe, bLocalFuel, ItemName,
                                                        Links, OutError))
            return false;

        TArray<FEdge> Edges;
        Edges.Reserve(Links.Num());
        for (const auto& Link : Links)
            Edges.Add({Link.Source, Link.Sink, Link.Rate});
        for (int32 Index = 0; Index < Sinks.Num(); ++Index)
            Sinks[Index].Edges = MoveTemp(FlowSinks[Index].Edges);
        for (int32 Index = 0; Index < Sources.Num(); ++Index)
            Sources[Index].Edges = MoveTemp(FlowSources[Index].Edges);

        for (auto& Source : Sources)
        {
            const auto IsResourceSink = [&](int32 Edge) { return Sinks[Edges[Edge].Sink].bResourceSink; };
            const bool bHasResourceSink = Source.Edges.ContainsByPredicate(IsResourceSink);
            const bool bHasRecyclingFeed = Source.Edges.ContainsByPredicate([&](int32 Edge)
            {
                return NeedsRecyclingFeed(Sinks[Edges[Edge].Sink]);
            });
            const auto UsesOverflow = [&](int32 Edge)
            {
                const auto& Sink = Sinks[Edges[Edge].Sink];
                if (bHasRecyclingFeed)
                    return !NeedsRecyclingFeed(Sink);
                // A requested output must receive its planned share while upstream inventories fill.
                return bHasResourceSink ? IsResourceSink(Edge) :
                    Sink.bExternal && !Plan.RequestedProducts.Contains(Material);
            };
            const int32 OverflowLinks = Algo::CountIf(Source.Edges, UsesOverflow);
            const int32 Overflow = OverflowLinks > 0 && OverflowLinks < Source.Edges.Num() && !bPipe ? OverflowLinks : 0;
            TArray<double> Rates;
            if (!bPipe)
            {
                Source.Edges.StableSort([&](int32 A, int32 B)
                {
                    if (Overflow && UsesOverflow(A) != UsesOverflow(B))
                        return UsesOverflow(A);
                    return Edges[A].Rate > Edges[B].Rate;
                });
                for (int32 Edge : Source.Edges)
                    Rates.Add(Edges[Edge].Rate);
            }
            FFlowPort BranchRoot = Source.Port;
            if (bSharedFuel && Source.Edges.Num() > 1 &&
                UFGItemDescriptor::GetForm(Item) == EResourceForm::RF_LIQUID)
            {
                const bool bFeedWaterFromTop = Source.bExternal && Material == TEXT("Desc_Water_C");
                int32 BranchDeck = bFeedWaterFromTop ? INDEX_NONE : TNumericLimits<int32>::Max();
                for (const int32 Edge : Source.Edges)
                {
                    const int32 Deck = Sinks[Edges[Edge].Sink].Port.Floor;
                    BranchDeck = bFeedWaterFromTop ? FMath::Max(BranchDeck, Deck) : FMath::Min(BranchDeck, Deck);
                }
                if (BranchDeck > Source.Port.Floor)
                {
                    // Lift the stream once before splitting it. Top feed keeps lower takeoffs from
                    // drawing water before the riser reaches the highest consumer deck.
                    const double Z = Floors.FindChecked(BranchDeck).DeckZ + 175.0;
                    TOptional<FBox> Location;
                    double BestDistance = TNumericLimits<double>::Max();
                    for (const double X : {PlatformBounds.Min.X - 450.0, PlatformBounds.Max.X + 400.0,
                                           PlatformBounds.Min.X - 750.0, PlatformBounds.Max.X + 1000.0})
                        for (double Y = PlatformBounds.Min.Y + 220.0; Y + 220.0 <= PlatformBounds.Max.Y; Y += 400.0)
                        {
                            const FBox Slot(FVector(X - 145.0, Y - 145.0, Z - 140.0),
                                            FVector(X + 145.0, Y + 145.0, Z + 140.0));
                            const double Distance = FMath::Abs(Source.Port.Location().X - X) +
                                                    FMath::Abs(Source.Port.Location().Y - Y);
                            if (Distance >= BestDistance ||
                                PipeJunctionClearances.ContainsByPredicate([&](const FBox& Used) { return Used.Intersect(Slot); }))
                                continue;
                            Location = Slot;
                            BestDistance = Distance;
                        }
                    if (Location)
                    {
                        PipeJunctionClearances.Add(*Location);
                        const auto Junction = SpawnPipeCross(Location->GetCenter());
                        if (Junction.Num() < 2)
                        {
                            OutError = FString::Printf(TEXT("Cannot create a shared riser for %s."), *ItemName);
                            return false;
                        }
                        CrossFloorPipeBuildables.Add(CastChecked<AFGBuildable>(Junction[0]->GetOwner()));
                        if (!ConnectFlow(Source.Port, {nullptr, Junction[0], BranchDeck}, Item, 0.0))
                        {
                            OutError = FString::Printf(TEXT("Cannot connect a shared riser for %s."), *ItemName);
                            return false;
                        }
                        BranchRoot = {nullptr, Junction[1], BranchDeck};
                        if (bFeedWaterFromTop)
                            UE_LOG(LogFactorySpawner, Display, TEXT("Water feed rises to deck %d before %d descending branches."),
                                BranchDeck, Source.Edges.Num());
                        UE_LOG(LogFactorySpawner, Verbose, TEXT("Shared fluid rise for %s: deck %d to %d before %d branches"),
                               *ItemName, Source.Port.Floor, BranchDeck, Source.Edges.Num());
                    }
                }
            }
            const auto Ports = ExpandFlow(BranchRoot, true, Source.Edges.Num(), Overflow, Item, Rates);
            if (Ports.Num() != Source.Edges.Num())
            {
                OutError = FString::Printf(TEXT("Cannot split the %s supply"), *ItemName);
                return false;
            }
            for (int32 Index = 0; Index < Ports.Num(); ++Index)
                Edges[Source.Edges[Index]].From = Ports[Index];
        }
        for (auto& Sink : Sinks)
        {
            if (Sink.bResourceSink)
            {
                for (const int32 EdgeIndex : Sink.Edges)
                    ResourceSinkFeeds.FindOrAdd(Sink.Row).Add(Edges[EdgeIndex].From);
                continue;
            }
            const auto Ports = ExpandFlow(Sink.Port, false, Sink.Edges.Num(), 0, Item);
            if (Ports.Num() != Sink.Edges.Num())
            {
                OutError = FString::Printf(TEXT("Cannot merge the %s supply"), *ItemName);
                return false;
            }
            for (int32 Index = 0; Index < Ports.Num(); ++Index)
                Edges[Sink.Edges[Index]].To = Ports[Index];
        }
        for (const FEdge& Edge : Edges)
        {
            if (Sinks[Edge.Sink].bResourceSink)
                continue;
            const bool bMeter = !Plan.bNoValves && bPipe && (!bInternalFuel || FootprintLimit) &&
                                Sources[Edge.Source].Edges.Num() > 1;
            int32 MeterBeltTier = 0;
            const auto& Branches = Sources[Edge.Source].Edges;
            if (!bPipe && Branches.ContainsByPredicate([&](int32 Other) { return Edges[Other].Rate > Edge.Rate + MinRate; }))
                MeterBeltTier = FindMeterBeltTier(Edge.Rate, Plan.BeltTier);
            if (!ConnectFlow(Edge.From, Edge.To, Item, bMeter ? Edge.Rate : 0, MeterBeltTier))
            {
                UE_LOG(LogFactorySpawner, Warning, TEXT("Logistics link failed for %s: %s to %s, at %.2f/min"),
                    *ItemName, *Edge.From.Location().ToCompactString(), *Edge.To.Location().ToCompactString(), Edge.Rate);
                OutError = FString::Printf(TEXT("Cannot connect logistics for %s (%.2f/min)"), *ItemName, Edge.Rate);
                return false;
            }
        }
    }

    // Merge solid byproducts once per physical sink inlet, including different items from independent lines.
    for (const auto& Feed : ResourceSinkFeeds)
    {
        const auto& Ports = RowConveyors[Feed.Key];
        const auto Inputs = ExpandFlow({Ports.Inputs[0].Connection, nullptr, Ports.Floor, Ports.InputAisleY},
                                       false, Feed.Value.Num(), 0, nullptr);
        if (Inputs.Num() != Feed.Value.Num())
        {
            OutError = TEXT("Cannot merge the belts into the AWESOME Sink.");
            return false;
        }
        for (int32 Index = 0; Index < Inputs.Num(); ++Index)
            if (!ConnectFlow(Feed.Value[Index], Inputs[Index], nullptr, 0))
            {
                OutError = TEXT("Cannot connect a byproduct belt to the AWESOME Sink.");
                return false;
            }
    }
    return true;
}
