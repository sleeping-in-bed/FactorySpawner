#include "ProductionLayout.h"

#include "Algo/Unique.h"
#include "FGRecipe.h"

namespace
{
    constexpr double TallMachineHeight = 1200.0;
    constexpr double DeckHeightStep = 100.0;
    constexpr double OverheadClearance = 150.0;
    constexpr double RowSideMargin = 160.0;
    constexpr double AisleMargin = 250.0;
    constexpr double AisleInset = 100.0;
    constexpr double CompactMachineGap = 25.0;
    constexpr double CompactSolidAisleMargin = 90.0;
    constexpr double CompactDryOverhead = 40.0;
    constexpr double CompactFluidOverhead = 75.0;
    constexpr double CompactDeckHeightStep = 25.0;

    double CompactLayoutCost(FVector2D Size, double Corridor, double Height, double RouteCost)
    {
        // Compare the ground footprint, allowing extra space for vertical access to higher decks.
        const double Allowance = Corridor + Height;
        return (Size.X + Allowance) * (Size.Y + Allowance) * (1.0 + RouteCost);
    }

    struct FRowFootprint
    {
        int32 Index;
        double Width;
        double Front;
        double Back;
    };

    struct FRowBand
    {
        TArray<const FRowFootprint*> Rows;
        double Width = 0;
        double Front = 0;
        double Back = 0;
    };
}

/// 根据最高障碍物预留屋顶净空并对齐地基高度。
double FactorySpawner::Layout::RoofSurfaceZ(double ObstructionZ)
{
    constexpr double RoofHeadroom = 150.0;
    return FMath::CeilToDouble((ObstructionZ + RoofHeadroom + FoundationThickness) / FoundationThickness)
           * FoundationThickness;
}

/// 试排机器楼层，将尺寸、流量和位置放入同一条机器排记录。
bool FactorySpawner::Layout::PlanProductionLayout(const FFactoryCommand& Command, const FProductionPlan* Production,
    bool bCompact, double FloorHeight, const TOptional<FVector2D>& FootprintLimit,
    const TMap<EBuildable, FMachineGeometry>& MachineGeometry, TArray<FPreparedRow>& Rows,
    TMap<int32, FFloorLayout>& Floors, TArray<FLayoutCandidate>& Candidates, FString& OutError)
{
    TArray<int32> EquipmentStages;
    TSet<int32> ExplicitFloors;
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
    {
        const auto Type = Rows[Index].Plan.Build.MachineType;
        if (Rows[Index].Plan.Build.bFixedFloor)
            ExplicitFloors.Add(Rows[Index].Floor);
        else if (MachineGeometry.FindChecked(Type).Bounds.Max.Z > TallMachineHeight)
            EquipmentStages.Add(Rows[Index].Floor);
    }

    int32 EquipmentFloor = INDEX_NONE;
    if (!EquipmentStages.IsEmpty())
    {
        EquipmentStages.Sort();
        EquipmentFloor = EquipmentStages[EquipmentStages.Num() / 2];
        while (ExplicitFloors.Contains(EquipmentFloor))
            ++EquipmentFloor;
    }

    const bool bVertical = Production && Production->MaxHeightMeters.IsSet();
    const double Thickness = Command.bNoFoundations ? 0.0 : FoundationThickness;
    const double SideMargin = bCompact ? 90.0 : RowSideMargin;
    // Keep foundation decks on the normal vertical grid. Bare equipment can use smaller height increments.
    const double VerticalGrid = bCompact && Command.bNoFoundations ? CompactDeckHeightStep : DeckHeightStep;
    const double Grid = bCompact && Command.bNoFoundations ? 100.0 : FoundationSize;
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
    {
        auto& Row = Rows[Index];
        Row.MachinePitch = Row.Machine->Width * 100.0;
        if (!bCompact)
            continue;
        const FBox& Bounds = MachineGeometry.FindChecked(Rows[Index].Plan.Build.MachineType).Bounds;
        Row.MachinePitch = 2 * FMath::Max(FMath::Abs(Bounds.Min.X), FMath::Abs(Bounds.Max.X)) + CompactMachineGap;
        for (const auto* Ports : {Row.Input, Row.Output})
            for (const auto* Connectors : {&Ports->Belt, &Ports->Pipe})
                for (const auto& Connector : *Connectors)
                    Row.MachinePitch = FMath::Max(Row.MachinePitch, 2 * FMath::Abs(Connector.LocationX) * 100.0 + 140.0);
    }
    const FString FuelId = TEXT("Desc_LiquidFuel_C");
    const auto FuelOutput = [&](const FProductionRow& Flow)
    {
        const auto* Output = Flow.Outputs.FindByPredicate([&](const auto& Rate) { return Rate.Item == FuelId; });
        return Output ? Output->PerMinute : 0.0;
    };
    const bool bCanPairFuel = FootprintLimit && Production && Production->InternalFuelRate > 0 &&
        ExplicitFloors.IsEmpty() && Rows.ContainsByPredicate([&](const auto& Row) { return FuelOutput(Row.Plan) > 0; }) &&
        !Rows.ContainsByPredicate([&](const auto& Row) { return Row.Plan.Recipe && FuelOutput(Row.Plan) == 0; });

    if (FootprintLimit)
    {
        TArray<FPreparedRow> SplitRows;
        const double TargetWidth = FMath::Max(0.0, (FootprintLimit->X - 1600.0) * 0.53);
        for (const auto& Row : Rows)
        {
            const int32 Total = Row.Plan.Build.Count;
            int32 RowLimit = FMath::Max(1, FMath::FloorToInt((TargetWidth - 2 * SideMargin) / Row.MachinePitch));
            if (bCanPairFuel)
                RowLimit = FMath::Min(RowLimit, 2);
            for (int32 Remaining = Total; Remaining > 0;)
            {
                const int32 Count = FMath::Min(RowLimit, Remaining);
                auto& Part = SplitRows.Add_GetRef(Row);
                Part.Plan.Build.Count = Count;
                // 流量按本排台数分摊，循环配方的启动库存仍按单台保留。
                for (auto* Rates : {&Part.Plan.Inputs, &Part.Plan.Outputs})
                    for (auto& Rate : *Rates)
                        Rate.PerMinute *= double(Count) / Total;
                Remaining -= Count;
            }
        }
        Rows = MoveTemp(SplitRows);
    }
    TArray<FRowFootprint> Geometry;
    TArray<double> Heights;
    TArray<int32> BaseFloors;
    for (int32 Index = 0; Index < Rows.Num(); ++Index)
    {
        auto& Row = Rows[Index];
        const FBox& Bounds = MachineGeometry.FindChecked(Rows[Index].Plan.Build.MachineType).Bounds;
        const double Height = Bounds.Max.Z;
        if (EquipmentFloor != INDEX_NONE && !Rows[Index].Plan.Build.bFixedFloor)
        {
            if (Height > TallMachineHeight)
                Row.Floor = EquipmentFloor;
            else if (Row.Floor >= EquipmentFloor)
                ++Row.Floor;
        }
        BaseFloors.Add(Row.Floor);
        const int32 Count = Rows[Index].Plan.Build.Count;
        const bool bDirect = bCompact && Count == 1;
        const double HalfLength = bCompact
            ? FMath::Max3(Row.Machine->Length * 50.0, FMath::Abs(Bounds.Min.Y), FMath::Abs(Bounds.Max.Y))
            : Row.Machine->Length * 50.0;
        double Top = Height;
        for (const FMachineConnections* Ports : {Row.Input, Row.Output})
        {
            for (const FConnector& Connector : Ports->Belt)
            {
                Top = FMath::Max(Top, 100.0 + Connector.LocationY * 100.0);
            }
            for (const FConnector& Connector : Ports->Pipe)
            {
                Top = FMath::Max(Top, 175.0 + Connector.LocationY * 100.0);
            }
        }
        const bool bUsesPipes = Row.Input->Pipe.Num() || Row.Output->Pipe.Num();
        const double Clearance = bCompact ? (bUsesPipes ? 150.0 : CompactSolidAisleMargin) : AisleMargin;
        Geometry.Add({Index, Row.MachinePitch * Count + 2 * SideMargin,
            FMath::Max(HalfLength, bDirect ? 0.0 : Row.Input->Length * 100.0) + Clearance,
            FMath::Max(HalfLength, bDirect ? 0.0 : Row.Output->Length * 100.0) + Clearance});
        Heights.Add(Top);
    }

    TArray<TPair<int32, int32>> MaterialLinks;
    if (bCompact && Production && !FootprintLimit)
    {
        TMap<FString, int32> LastProducer;
        for (int32 Index = 0; Index < Rows.Num(); ++Index)
        {
            const auto& Row = Rows[Index].Plan;
            for (const auto& Input : Row.Inputs)
                if (const int32* Source = LastProducer.Find(Input.Item))
                    MaterialLinks.Emplace(*Source, Index);
            for (const auto& Output : Row.Outputs)
                LastProducer.Add(Output.Item, Index);
        }
    }

    TOptional<FVector2D> DeckLimit;
    const auto Pack = [&](const TArray<int32>& Assignment, bool bAlternate, bool bKeepOrder,
                          TMap<int32, FFloorLayout>& Layout, TArray<FPreparedRow>& Placement,
                          double* OutHeight = nullptr)
    {
        TMap<int32, TArray<FRowFootprint>> FloorRows;
        for (int32 Index = 0; Index < Placement.Num(); ++Index)
        {
            if (Assignment[Index] == INDEX_NONE)
                continue;
            Placement[Index].Floor = Assignment[Index];
            FloorRows.FindOrAdd(Assignment[Index]).Add(Geometry[Index]);
            auto& Floor = Layout.FindOrAdd(Assignment[Index]);
            Floor.bEquipment |= MachineGeometry.FindChecked(Rows[Index].Plan.Build.MachineType).Bounds.Max.Z > TallMachineHeight;
            const auto& Row = Placement[Index];
            const bool bUsesPipes = Row.Input->Pipe.Num() || Row.Output->Pipe.Num();
            const double Headroom = bCompact
                ? (bUsesPipes ? CompactFluidOverhead : CompactDryOverhead) : OverheadClearance;
            const double Rise = FMath::CeilToDouble((Heights[Index] + Headroom + Thickness) / VerticalGrid)
                              * VerticalGrid;
            Floor.RequiredRise = FMath::Max3(Floor.RequiredRise, Rise, FloorHeight);
        }

        TArray<int32> FloorNumbers;
        Layout.GetKeys(FloorNumbers);
        FloorNumbers.Sort();
        FBox2D Envelope(ForceInit);
        double DeckZ = 0;
        double TopZ = 0;
        for (const int32 Number : FloorNumbers)
        {
            auto& Floor = Layout.FindChecked(Number);
            Floor.DeckZ = DeckZ;
            DeckZ += Floor.RequiredRise;
            auto& Footprints = FloorRows.FindChecked(Number);
            if (!bKeepOrder)
                Footprints.StableSort([](const FRowFootprint& A, const FRowFootprint& B)
                {
                    return A.Front + A.Back > B.Front + B.Back;
                });

            double TotalArea = 0;
            double Widest = 0;
            double SumWidths = 0;
            for (const auto& Row : Footprints)
            {
                TotalArea += Row.Width * (Row.Front + Row.Back);
                Widest = FMath::Max(Widest, Row.Width);
                SumWidths += Row.Width;
                // Deck spacing includes hard clearances. The roof uses the actual mesh and is checked again after routing.
                const double Top = Command.bNoFoundations ? Heights[Row.Index]
                    : MachineGeometry.FindChecked(Rows[Row.Index].Plan.Build.MachineType).MeshTop;
                TopZ = FMath::Max(TopZ, Floor.DeckZ + Top);
            }
            const int32 MinWidth = FMath::CeilToInt(Widest / Grid);
            int32 MaxWidth = FMath::Max(MinWidth, FMath::CeilToInt(
                FMath::Min(SumWidths, 2.0 * FMath::Sqrt(TotalArea)) / Grid));
            if (DeckLimit)
            {
                MaxWidth = FMath::Min(FMath::CeilToInt(SumWidths / Grid), FMath::FloorToInt(DeckLimit->X / Grid));
                if (MinWidth > MaxWidth)
                    return TNumericLimits<double>::Max();
            }
            double BestCost = TNumericLimits<double>::Max();
            TArray<FRowBand> BestBands;
            // Sample widths on large floors to bound the search without spawning trial layouts.
            const int32 Step = bCompact ? FMath::Max(1, FMath::DivideAndRoundUp(MaxWidth - MinWidth, 22)) : 1;
            for (int32 Width = MinWidth; ; Width = FMath::Min(Width + Step, MaxWidth))
            {
                TArray<FRowBand> Bands;
                for (const auto& Row : Footprints)
                {
                    int32 BandIndex = Bands.IndexOfByPredicate([&](const FRowBand& Candidate)
                    {
                        return Candidate.Width + Row.Width <= Width * Grid;
                    });
                    if (BandIndex == INDEX_NONE)
                        BandIndex = Bands.AddDefaulted();
                    auto& Band = Bands[BandIndex];
                    const bool bTurned = bAlternate && BandIndex % 2 == 1;
                    Band.Rows.Add(&Row);
                    Band.Width += Row.Width;
                    Band.Front = FMath::Max(Band.Front, bTurned ? Row.Back : Row.Front);
                    Band.Back = FMath::Max(Band.Back, bTurned ? Row.Front : Row.Back);
                }

                double UsedWidth = 0;
                double UsedLength = 0;
                for (const auto& Band : Bands)
                {
                    UsedWidth = FMath::Max(UsedWidth, Band.Width);
                    UsedLength += Band.Front + Band.Back;
                }
                UsedWidth = FMath::CeilToDouble(UsedWidth / Grid);
                UsedLength = FMath::CeilToDouble(UsedLength / Grid);
                const double Cost = UsedWidth * UsedLength +
                    (bCompact ? 0.15 : 1.0) * FMath::Square(UsedWidth - UsedLength);
                const bool bFits = !DeckLimit || UsedLength * Grid <= DeckLimit->Y;
                if (bFits && Cost < BestCost)
                {
                    BestCost = Cost;
                    BestBands = MoveTemp(Bands);
                }
                if (Width == MaxWidth)
                    break;
            }

            if (BestBands.IsEmpty())
                return TNumericLimits<double>::Max();
            double Y = 0;
            for (int32 BandIndex = 0; BandIndex < BestBands.Num(); ++BandIndex)
            {
                const auto& Band = BestBands[BandIndex];
                const bool bTurned = bAlternate && BandIndex % 2 == 1;
                double X = 0;
                for (const FRowFootprint* Footprint : Band.Rows)
                {
                    auto& Row = Placement[Footprint->Index];
                    Row.bTurned = bTurned;
                    const double FirstX = SideMargin + Row.MachinePitch / 2.0;
                    Row.Position = FVector2D(X + (bTurned ? Footprint->Width - FirstX : FirstX), Y + Band.Front);
                    const double FrontAisle = Y + (bCompact ? 45.0 : AisleInset);
                    const double BackAisle = Y + Band.Front + Band.Back - (bCompact ? 45.0 : AisleInset);
                    Row.InputAisleY = bTurned ? BackAisle : FrontAisle;
                    Row.OutputAisleY = bTurned ? FrontAisle : BackAisle;
                    X += Footprint->Width;
                }
                Floor.Footprint += FVector2D(0, Y);
                Y += Band.Front + Band.Back;
                Floor.Footprint += FVector2D(X, Y);
            }
            Envelope += Floor.Footprint;
        }
        const FVector2D Size = Envelope.GetSize();
        // Include space at the perimeter for terminals and corridors, and account for layouts with more lifts.
        const double Corridor = 1000.0 + 350.0 * FloorNumbers.Num();
        double MaterialDistance = 0.0;
        for (const auto& Link : MaterialLinks)
        {
            const auto& Source = Placement[Link.Key];
            const auto& Sink = Placement[Link.Value];
            MaterialDistance += FMath::Abs(Source.Position.X - Sink.Position.X)
                + FMath::Abs(Source.OutputAisleY - Sink.InputAisleY)
                + 2.0 * FMath::Abs(Layout.FindChecked(Source.Floor).DeckZ - Layout.FindChecked(Sink.Floor).DeckZ);
        }
        const double RouteCost = MaterialLinks.IsEmpty() ? 0.0
            : 0.12 * MaterialDistance / (MaterialLinks.Num() * (Size.X + Size.Y + Corridor));
        const double Height = Command.bNoFoundations ? TopZ : RoofSurfaceZ(TopZ);
        if (OutHeight)
            *OutHeight = Height;
        if (bVertical)
            return (Size.X + 1000.0) * (Size.Y + 1000.0) * (1.0 + RouteCost);
        return bCompact ? CompactLayoutCost(Size, Corridor, Height, RouteCost)
                        : (Size.X + Corridor) * (Size.Y + Corridor) * Height;
    };

    if (FootprintLimit)
    {
        const double HeightLimit = bVertical ? Production->MaxHeightMeters.GetValue() * 100.0
                                             : TNumericLimits<double>::Max();
        const auto TryPack = [&](const TArray<int32>& Assignment, FLayoutCandidate& Candidate)
        {
            Candidate.Rows = Rows;
            Candidate.Floors.Reset();
            double Height = 0;
            Candidate.EstimatedArea = Pack(Assignment, true, false, Candidate.Floors, Candidate.Rows, &Height);
            return Candidate.EstimatedArea < TNumericLimits<double>::Max() && Height <= HeightLimit;
        };

        TArray<int32> PairedFuelFloors;
        if (bCanPairFuel)
        {
            // Match a deck's refinery output to its generator feed so fuel does not have to fill a tall riser first.
            int32 GeneratorCount = 0;
            TArray<int32> GeneratorRows;
            for (int32 Index = 0; Index < Rows.Num(); ++Index)
                if (Rows[Index].Plan.Build.MachineType == EBuildable::FuelGenerator)
                {
                    GeneratorRows.Add(Index);
                    GeneratorCount += Rows[Index].Plan.Build.Count;
                }
            const double FuelPerGenerator = Production->InternalFuelRate / GeneratorCount;
            int32 NextGenerator = 0;
            int32 Floor = 0;
            PairedFuelFloors.Init(INDEX_NONE, Rows.Num());
            for (int32 Index = 0; Index < Rows.Num(); ++Index)
            {
                const double Output = FuelOutput(Rows[Index].Plan);
                if (Output <= 0)
                    continue;
                PairedFuelFloors[Index] = ++Floor;
                double AssignedFuel = 0;
                while (NextGenerator < GeneratorRows.Num() && AssignedFuel + 0.0001 < Output)
                {
                    const int32 Generator = GeneratorRows[NextGenerator++];
                    PairedFuelFloors[Generator] = Floor;
                    AssignedFuel += Rows[Generator].Plan.Build.Count * FuelPerGenerator;
                }
                if (!FMath::IsNearlyEqual(AssignedFuel, Output, 0.0001))
                {
                    PairedFuelFloors.Reset();
                    break;
                }
            }
            if (PairedFuelFloors.Contains(INDEX_NONE))
                PairedFuelFloors.Reset();
        }
        TArray<int32> Order;
        for (int32 Index = 0; Index < Rows.Num(); ++Index)
            if (!Rows[Index].Plan.Build.bFixedFloor)
                Order.Add(Index);
        Order.StableSort([&](int32 A, int32 B) { return BaseFloors[A] < BaseFloors[B]; });

        const bool bSharedFuel = Production && Production->InternalFuelGeneratorsPerGroup > 0;
        const bool bPackProductionBelowGenerators = bSharedFuel && ExplicitFloors.IsEmpty();
        if (bPackProductionBelowGenerators)
            Order.StableSort([&](int32 A, int32 B)
            {
                return Rows[A].Plan.Build.MachineType != EBuildable::FuelGenerator &&
                       Rows[B].Plan.Build.MachineType == EBuildable::FuelGenerator;
            });

        // Leave space for the exterior interface and piping/conveyor corridors. Test the routed envelope as well.
        for (const double MarginX : {1000.0, 1600.0, 2400.0, 3200.0, 4000.0})
        {
            const TArray<double, TInlineAllocator<3>> MarginsY = bSharedFuel ?
                TArray<double, TInlineAllocator<3>>{200.0, 600.0, 1000.0} :
                TArray<double, TInlineAllocator<3>>{200.0, 1000.0};
            for (const double MarginY : MarginsY)
            {
                DeckLimit = FVector2D(FootprintLimit->X - MarginX, FootprintLimit->Y - MarginY);
                TArray<int32> Assignment;
                Assignment.Init(INDEX_NONE, Rows.Num());
                for (int32 Index = 0; Index < Rows.Num(); ++Index)
                    if (Rows[Index].Plan.Build.bFixedFloor)
                        Assignment[Index] = BaseFloors[Index];

                int32 Floor = 1;
                while (ExplicitFloors.Contains(Floor))
                    ++Floor;
                FLayoutCandidate Candidate;
                if (!bPackProductionBelowGenerators && !PairedFuelFloors.IsEmpty() && TryPack(PairedFuelFloors, Candidate))
                {
                    Candidate.bLocalFuel = true;
                    Candidates.Add(MoveTemp(Candidate));
                    Candidate = {};
                }
                bool bPlaced = true;
                for (const int32 Index : Order)
                {
                    Assignment[Index] = Floor;
                    if (!TryPack(Assignment, Candidate))
                    {
                        do { ++Floor; } while (ExplicitFloors.Contains(Floor));
                        Assignment[Index] = Floor;
                        if (!TryPack(Assignment, Candidate))
                        {
                            bPlaced = false;
                            break;
                        }
                    }
                }
                if (bPlaced && TryPack(Assignment, Candidate))
                    Candidates.Add(MoveTemp(Candidate));
            }
        }
        if (Candidates.IsEmpty())
        {
            OutError = FString::Printf(TEXT("Cannot pack the machine rows inside maxFootprint %.0fx%.0f m with room for logistics. Check the equipment size, explicit floors and maxHeight."),
                                       FootprintLimit->X / 100.0, FootprintLimit->Y / 100.0);
            return false;
        }
        return true;
    }

    if (bVertical || Production->bMinimizeMaterials)
    {
        const double HeightLimit = bVertical ? Production->MaxHeightMeters.GetValue() * 100.0
                                             : TNumericLimits<double>::Max();
        TArray<FLayoutCandidate> Trials;
        TArray<TArray<int32>> TriedAssignments;
        double LowestHeight = TNumericLimits<double>::Max();
        const auto AddTrial = [&](const TArray<int32>& Assignment)
        {
            if (TriedAssignments.Contains(Assignment))
                return;
            TriedAssignments.Add(Assignment);
            FLayoutCandidate Trial;
            Trial.Rows = Rows;
            double Height = 0;
            Trial.EstimatedArea = Pack(Assignment, true, true, Trial.Floors, Trial.Rows, &Height);
            LowestHeight = FMath::Min(LowestHeight, Height);
            if (Height <= HeightLimit)
                Trials.Add(MoveTemp(Trial));
        };

        TArray<int32> AutomaticRows;
        double TotalArea = 0;
        const auto Area = [&](int32 Index)
        {
            const auto& Row = Geometry[Index];
            return Row.Width * (Row.Front + Row.Back);
        };
        const auto IsEquipment = [&](int32 Index)
        {
            return MachineGeometry.FindChecked(Rows[Index].Plan.Build.MachineType).Bounds.Max.Z > TallMachineHeight;
        };
        for (int32 Index = 0; Index < Rows.Num(); ++Index)
        {
            if (!Rows[Index].Plan.Build.bFixedFloor)
            {
                AutomaticRows.Add(Index);
                TotalArea += Area(Index);
            }
        }
        AutomaticRows.StableSort([&](int32 A, int32 B) { return BaseFloors[A] < BaseFloors[B]; });
        AddTrial(BaseFloors);
        for (int32 Divisions = 1; Divisions <= AutomaticRows.Num(); )
        {
            TArray<int32> Assignment = BaseFloors;
            const double TargetArea = TotalArea / Divisions;
            double UsedArea = 0;
            int32 Floor = 1;
            while (ExplicitFloors.Contains(Floor))
                ++Floor;
            bool bEquipment = false;
            for (const int32 Index : AutomaticRows)
            {
                const double RowArea = Area(Index);
                const bool bTall = IsEquipment(Index);
                if (UsedArea > 0 && (bTall != bEquipment || UsedArea + RowArea / 2.0 > TargetArea))
                {
                    do { ++Floor; } while (ExplicitFloors.Contains(Floor));
                    UsedArea = 0;
                }
                Assignment[Index] = Floor;
                UsedArea += RowArea;
                bEquipment = bTall;
            }
            AddTrial(Assignment);
            if (Divisions == AutomaticRows.Num())
                break;
            Divisions = FMath::Min(AutomaticRows.Num(), Divisions + FMath::Max(1, Divisions / 2));
        }

        if (Trials.IsEmpty())
        {
            OutError = FString::Printf(TEXT("No machine layout fits maxHeight %d m. The shortest trial needs at least %.2f m."),
                                       Production->MaxHeightMeters.GetValue(), LowestHeight / 100.0);
            return false;
        }

        // Measure a few layouts at different heights. Perimeter routing can dominate the machine footprint.
        Trials.StableSort([](const FLayoutCandidate& A, const FLayoutCandidate& B)
        {
            return A.EstimatedArea < B.EstimatedArea;
        });
        int32 Shortest = 0;
        int32 Tallest = 0;
        for (int32 Index = 1; Index < Trials.Num(); ++Index)
        {
            if (Trials[Index].Floors.Num() < Trials[Shortest].Floors.Num())
                Shortest = Index;
            if (Trials[Index].Floors.Num() > Trials[Tallest].Floors.Num())
                Tallest = Index;
        }
        const int32 Midpoint = (Trials[Shortest].Floors.Num() + Trials[Tallest].Floors.Num()) / 2;
        const int32 Middle = Trials.IndexOfByPredicate([&](const FLayoutCandidate& Trial)
        {
            return Trial.Floors.Num() <= Midpoint;
        });
        TArray<int32> Selected;
        for (const int32 Index : {0, Tallest, Middle, Shortest})
            Selected.AddUnique(Index);
        const int32 BaselineCount = Selected.Num();
        if (Production->bMinimizeMaterials)
        {
            TSet<int32> MeasuredFloorCounts;
            for (const int32 Index : Selected)
                MeasuredFloorCounts.Add(Trials[Index].Floors.Num());
            for (const int32 DesiredFloors : {1, 2, 3, 4, 5})
            {
                if (MeasuredFloorCounts.Contains(DesiredFloors))
                    continue;
                const int32 Index = Trials.IndexOfByPredicate([&](const FLayoutCandidate& Trial)
                {
                    return Trial.Floors.Num() == DesiredFloors;
                });
                if (Index != INDEX_NONE)
                    Selected.Add(Index);
            }

            TArray<int32> Flat = BaseFloors;
            for (const int32 Index : AutomaticRows)
                Flat[Index] = 1;
            const int32 TrialCount = Trials.Num();
            AddTrial(Flat);
            if (Trials.Num() > TrialCount)
                Selected.Add(TrialCount);
        }
        for (int32 Position = 0; Position < Selected.Num(); ++Position)
        {
            FLayoutCandidate& Trial = Trials[Selected[Position]];
            Trial.bBaseline = bVertical && Position < BaselineCount;
            Candidates.Add(MoveTemp(Trial));
        }
        if (bVertical)
            return true;
    }

    TArray<FPreparedRow> BestRows = Rows;
    double BestScore = Pack(BaseFloors, false, bCompact, Floors, BestRows);
    if (bCompact)
    {
        const auto Consider = [&](const TArray<int32>& Assignment, bool bTurned, bool bKeepOrder)
        {
            TMap<int32, FFloorLayout> Layout;
            TArray<FPreparedRow> Placement = Rows;
            const double Score = Pack(Assignment, bTurned, bKeepOrder, Layout, Placement);
            if (Score < BestScore)
            {
                BestScore = Score;
                Floors = MoveTemp(Layout);
                BestRows = MoveTemp(Placement);
            }
        };
        Consider(BaseFloors, true, false);
        if (ExplicitFloors.IsEmpty())
        {
            TArray<int32> Stages = BaseFloors;
            Stages.Sort();
            Stages.SetNum(Algo::Unique(Stages));
            for (const int32 GroupSize : {2, FMath::Max(2, Stages.Num())})
            {
                TArray<int32> Grouped;
                for (const int32 Floor : BaseFloors)
                {
                    const int32 Stage = Stages.IndexOfByKey(Floor);
                    const int32 EquipmentStage = Stages.IndexOfByKey(EquipmentFloor);
                    if (EquipmentStage == INDEX_NONE || Stage < EquipmentStage)
                        Grouped.Add(Stage / GroupSize);
                    else if (Stage == EquipmentStage)
                        Grouped.Add(Stages.Num());
                    else
                        Grouped.Add(Stages.Num() + 1 + (Stage - EquipmentStage - 1) / GroupSize);
                }
                Consider(Grouped, true, true);
            }
        }
    }
    if (Production->bMinimizeMaterials)
        Candidates.Insert({MoveTemp(BestRows), MoveTemp(Floors), BestScore, true}, 0);
    else
        Rows = MoveTemp(BestRows);
    return true;
}

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFactorySpawnerCompactLayoutCost, "FactorySpawner.Production.CompactLayoutCost",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFactorySpawnerCompactLayoutCost::RunTest(const FString&)
{
    const double LargeFlat = CompactLayoutCost({17600, 16800}, 1350, 1070, 0.04);
    const double LargeStacked = CompactLayoutCost({14000, 13000}, 1700, 2280, 0.07);
    TestTrue(TEXT("A smaller ground footprint can justify stacking a large factory"), LargeStacked < LargeFlat);

    const double SmallFlat = CompactLayoutCost({4400, 4400}, 1350, 1070, 0.04);
    const double SmallStacked = CompactLayoutCost({3800, 3800}, 1700, 2280, 0.07);
    TestTrue(TEXT("A small footprint reduction does not justify another floor"), SmallFlat < SmallStacked);
    return true;
}

#endif
