#include "BuildPlanGenerator.h"
#include "FactorySpawner.h"
#include "Algo/Count.h"
#include "BuildableCache.h"
#include "ProductionPlan.h"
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
    constexpr double MinRate = 0.0001;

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
}

FVector FBuildPlanGenerator::FFlowPort::Location() const
{
    return Belt ? Belt->GetComponentLocation() : Pipe->GetComponentLocation();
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
    constexpr double PortSpacing = 500.0;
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

bool FBuildPlanGenerator::ConnectFlow(FFlowPort From, FFlowPort To, TSubclassOf<UFGItemDescriptor> Item, double Rate)
{
    if (!From || !To || bool(From.Pipe) != bool(To.Pipe))
        return false;
    const FVector Start = From.Location();
    const FVector End = To.Location();
    if (From.Belt)
    {
        const bool bCrossFloor = From.Floor != To.Floor;
        if (!bCrossFloor && CanRunBeltDirectly(From.Belt, To.Belt))
            return SpawnBeltAndConnect(From.Belt, To.Belt);

        const double StartY = From.AisleY.Get(Start.Y);
        const double EndY = To.AisleY.Get(End.Y);
        const double ShaftY = (StartY + EndY) / 2.0;
        if (!bCrossFloor && (From.AisleY || To.AisleY))
        {
            for (const double TrackX : {(Start.X + End.X) / 2.0, Start.X, End.X})
                if (CanRunBeltViaAisle(Start, End, TrackX, StartY, EndY))
                    return SpawnBeltAndConnect(From.Belt, To.Belt, TrackX, From.AisleY, To.AisleY);
            if (bCompact)
            {
                const double MinX = FMath::Min(Start.X, End.X);
                const double MaxX = FMath::Max(Start.X, End.X);
                // Look beside the connected rows before committing to a route around the whole floor.
                for (const double Offset : {250.0, 500.0, 750.0})
                    for (const double TrackX : {MinX - Offset, MaxX + Offset})
                        if (CanRunBeltViaAisle(Start, End, TrackX, StartY, EndY))
                            return SpawnBeltAndConnect(From.Belt, To.Belt, TrackX, From.AisleY, To.AisleY);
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
                    return ConnectRowConveyors(From.Belt, To.Belt, X, true, From.AisleY, To.AisleY, Y);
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
                                           From.AisleY, To.AisleY, BestPosition.Y);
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
        return ConnectRowConveyors(From.Belt, To.Belt, bUseLeft ? LeftX : RightX, bCrossFloor, From.AisleY, To.AisleY);
    }

    // Short producer-to-manifold links inherit head lift from their supply. A rising edge starts
    // its first pump close enough to the source to be fed without climbing a whole floor first.
    double HeadCeiling = Start.Z + 650.0;
    if (From.Floor == To.Floor)
        return ConnectPipeRoute(From.Pipe, To.Pipe, Item, Rate, HeadCeiling);

    double ShaftX = PlatformBounds.Min.X - 1300.0;
    double ShaftY = (Start.Y + End.Y) / 2.0;
    if (FootprintLimit)
    {
        TOptional<FBox> Slot;
        const double MinY = PlatformBounds.Min.Y;
        // Reuse shaft positions for disjoint vertical spans. Reserve enough space for pumps and their power poles.
        for (const double Offset : {1400.0, 1850.0, 2300.0})
        {
            const double X = PlatformBounds.Min.X - Offset;
            for (double Y = MinY; Y <= MinY + FootprintLimit->Y - 2000.0; Y += 650.0)
            {
                const FBox Space(FVector(X - 160.0, Y - 140.0, FMath::Min(Start.Z, End.Z) - 150.0),
                                 FVector(X + 160.0, Y + 450.0, FMath::Max(Start.Z, End.Z) + 150.0));
                if (PipeShaftClearances.ContainsByPredicate([&](const FBox& Used) { return Used.Intersect(Space); }))
                    continue;
                ShaftX = X;
                ShaftY = Y;
                Slot = Space;
                break;
            }
            if (Slot)
                break;
        }
        if (!Slot)
            return false;
        PipeShaftClearances.Add(Slot.GetValue());
    }
    else
        ShaftX -= 450.0 * PipeShaftCount++;
    const FRotator CrossRotation = FRotationMatrix::MakeFromXY(FVector::UpVector, FVector::ForwardVector).Rotator();
    const auto TakePort = [](TArray<UFGPipeConnectionComponent*>& Ports, const FVector& Facing)
    {
        Ports.Sort([&](const UFGPipeConnectionComponent& A, const UFGPipeConnectionComponent& B)
        {
            return FVector::DotProduct(A.GetConnectorNormal(), Facing) < FVector::DotProduct(B.GetConnectorNormal(), Facing);
        });
        return Ports.Pop();
    };
    auto Entry = SpawnPipeCross(FVector(ShaftX, ShaftY, Start.Z), CrossRotation);
    auto Exit = SpawnPipeCross(FVector(ShaftX, ShaftY, End.Z), CrossRotation);
    if (Entry.Num() != 4 || Exit.Num() != 4)
        return false;
    const FVector AlongShaft = End.Z > Start.Z ? FVector::UpVector : FVector::DownVector;
    auto* RiseIn = TakePort(Entry, AlongShaft);
    auto* RiseOut = TakePort(Exit, -AlongShaft);
    return ConnectPipeRoute(From.Pipe, TakePort(Entry, FVector::ForwardVector), Item, 0.0, HeadCeiling) &&
        ConnectPipeRoute(RiseIn, RiseOut, Item, 0.0, HeadCeiling) &&
        ConnectPipeRoute(TakePort(Exit, FVector::ForwardVector), To.Pipe, Item, Rate, HeadCeiling);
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

TArray<FBuildPlanGenerator::FFlowPort> FBuildPlanGenerator::ExpandFlow(FFlowPort Root, bool bSource, int32 Links,
    int32 OverflowLinks, TSubclassOf<UFGItemDescriptor> Item)
{
    if (Links == 1)
        return {Root};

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
            Position.X = FMath::Min(Position.X - 500.0, PlatformBounds.Min.X - 600.0);
            Position.Y += 400.0 * ((LogisticsJunction++ % 5) + 1);
        }
        FFlowPort Trunk;
        FFlowPort First;
        FFlowPort Next;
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
        const bool bConnected = bSource ? ConnectFlow(Root, Trunk, Item, 0) : ConnectFlow(Trunk, Root, Item, 0);
        if (!bConnected)
            return {};
        if (OverflowLinks > 0 && Index == 0)
        {
            Ports = ExpandFlow(First, true, OverflowLinks, 0, Item);
            Ports.Append(ExpandFlow(Next, true, Links - OverflowLinks, 0, Item));
            return Ports;
        }
        Ports.Add(First);
        Root = Next;
    }
    Ports.Add(Root);
    return Ports;
}

bool FBuildPlanGenerator::BuildProductionLogistics(const FProductionPlan& Plan, FString& OutError)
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
    for (const auto& Row : Plan.Rows)
    {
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
        for (int32 RowIndex = 0; RowIndex < Plan.Rows.Num(); ++RowIndex)
        {
            const auto& Row = Plan.Rows[RowIndex];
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
        else if (!Terminals(Plan.Imports.FindRef(Material), true) || !Terminals(Plan.Exports.FindRef(Material), false))
        {
            OutError = FString::Printf(TEXT("Cannot create an external port for %s"), *ItemName);
            return false;
        }

        // Reserve production, storage and export rates before routing unwanted items to the resource sinks.
        Sinks.StableSort([](const FEndpoint& A, const FEndpoint& B) { return !A.bResourceSink && B.bResourceSink; });
        TArray<int32> SourceOrder;
        TSet<int32> ProducerRows;
        for (int32 Index = 0; Index < Sources.Num(); ++Index)
        {
            SourceOrder.Add(Index);
            if (!Sources[Index].bExternal)
                ProducerRows.Add(Sources[Index].Row);
        }
        const bool bLocalFuel = bInternalFuel && FootprintLimit.IsSet();
        const bool bLocalRouting = bLocalFuel || (!bPipe && !Sinks.ContainsByPredicate([&](const FEndpoint& Sink)
        {
            return !Sink.bExternal && ProducerRows.Contains(Sink.Row);
        }));
        TArray<FEdge> Edges;
        for (int32 SinkIndex = 0; SinkIndex < Sinks.Num(); ++SinkIndex)
        {
            auto& Sink = Sinks[SinkIndex];
            if (bLocalRouting)
            {
                const FVector Destination = Sink.Port.Location();
                const auto Distance = [&](const FEndpoint& Source)
                {
                    const FVector Delta = (Source.Port.Location() - Destination).GetAbs();
                    return Delta.X + Delta.Y + Delta.Z * 2.0;
                };
                SourceOrder.StableSort([&](int32 A, int32 B)
                {
                    if (Sources[A].bExternal != Sources[B].bExternal)
                        return !Sources[A].bExternal;
                    if (bLocalFuel)
                    {
                        const bool AOnFloor = Sources[A].Port.Floor == Sink.Port.Floor;
                        const bool BOnFloor = Sources[B].Port.Floor == Sink.Port.Floor;
                        if (AOnFloor != BOnFloor)
                            return AOnFloor;
                    }
                    return Distance(Sources[A]) < Distance(Sources[B]);
                });
            }
            for (const int32 SourceIndex : SourceOrder)
            {
                if (Sink.Remaining <= MinRate)
                    break;
                auto& Source = Sources[SourceIndex];
                // Shared resource sinks take only leftover factory output, after all line-specific consumers.
                const bool bEligibleSource = Sink.bResourceSink ? !Source.bExternal : Source.Line == Sink.Line;
                if (!bEligibleSource || Source.Remaining <= MinRate || (!Sink.bExternal &&
                    (Source.bExportOnly || Source.Row == Sink.Row)))
                    continue;
                const double Rate = FMath::Min(Sink.Remaining, Source.Remaining);
                const int32 Edge = Edges.Add({SourceIndex, SinkIndex, Rate});
                Source.Edges.Add(Edge);
                Sink.Edges.Add(Edge);
                Source.Remaining -= Rate;
                Sink.Remaining -= Rate;
            }
            if (Sink.Remaining > MinRate)
            {
                OutError = FString::Printf(TEXT("Cannot route %.3f/min of %s to row %d"), Sink.Remaining, *ItemName, Sink.Row + 1);
                return false;
            }
        }
        for (auto& Source : Sources)
        {
            if (Source.Remaining > MinRate)
            {
                OutError = FString::Printf(TEXT("No outlet for %.3f/min of %s"), Source.Remaining, *ItemName);
                return false;
            }
            const auto IsResourceSink = [&](int32 Edge) { return Sinks[Edges[Edge].Sink].bResourceSink; };
            const bool bHasResourceSink = Source.Edges.ContainsByPredicate(IsResourceSink);
            const auto UsesOverflow = [&](int32 Edge)
            {
                return bHasResourceSink ? IsResourceSink(Edge) : Sinks[Edges[Edge].Sink].bExternal;
            };
            const int32 OverflowLinks = Algo::CountIf(Source.Edges, UsesOverflow);
            const int32 Overflow = OverflowLinks > 0 && OverflowLinks < Source.Edges.Num() && !bPipe ? OverflowLinks : 0;
            if (Overflow)
                Source.Edges.StableSort([&](int32 A, int32 B) { return UsesOverflow(A) > UsesOverflow(B); });
            const auto Ports = ExpandFlow(Source.Port, true, Source.Edges.Num(), Overflow, Item);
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
            if (!ConnectFlow(Edge.From, Edge.To, Item, bMeter ? Edge.Rate : 0))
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
