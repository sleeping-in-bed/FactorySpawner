#include "BuildPlanGenerator.h"

#include "Buildables/FGBuildablePowerStorage.h"
#include "FGPowerConnectionComponent.h"
#include "Production/BuildableCache.h"

/// 搭建蓄电池楼层和电网，临时建筑由蓝图生成流程清理。
bool FBuildPlanGenerator::BuildPowerStorageGrid(const FIntVector& Grid, FString& OutError)
{
    using FactorySpawner::Layout::FoundationSize;
    using FactorySpawner::Layout::FoundationThickness;
    constexpr double Spacing = 600.0;
    constexpr double TopClearance = 25.0;

    const auto StorageClass = Cache->GetBuildableClass<AFGBuildablePowerStorage>(EBuildable::PowerStorage);
    if (!StorageClass)
    {
        OutError = TEXT("The Power Storage class could not be loaded.");
        return false;
    }

    const int32 TilesX = FMath::CeilToInt(Grid.X * Spacing / FoundationSize);
    const int32 TilesY = FMath::CeilToInt(Grid.Y * Spacing / FoundationSize);
    const FVector2D PlatformSize(TilesX * FoundationSize, TilesY * FoundationSize);
    const FVector2D FirstCenter = (PlatformSize - FVector2D(Grid.X - 1, Grid.Y - 1) * Spacing) / 2.0;
    const FIntRect Tiles(0, 0, TilesX, TilesY);
    const int32 PerFloor = Grid.X * Grid.Y;
    const bool bEntryOnLeft = PortSide == EPortSide::Left;
    const double PadOffset = FoundationSize / 2.0;

    const auto SpawnSupportedPole = [&](const FVector& Position) -> UFGPowerConnectionComponent*
    {
        if (!bNoFoundations)
        {
            const FIntPoint Tile(FMath::FloorToInt(Position.X / FoundationSize),
                                 FMath::FloorToInt(Position.Y / FoundationSize));
            if (!SpawnFoundationGrid(FIntRect(Tile, Tile + FIntPoint(1, 1)), Position.Z, OutError))
                return nullptr;
        }
        auto* Pole = SpawnPowerPole(Position);
        if (!Pole)
            OutError = TEXT("Could not place a Power Storage connection pole.");
        return Pole;
    };

    FActorSpawnParameters Spawn;
    Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    UFGPowerConnectionComponent* Previous = nullptr;
    double Pitch = FloorHeight;

    for (int32 Floor = 0; Floor < Grid.Z; ++Floor)
    {
        const double Deck = Floor * Pitch;
        if (!bNoFoundations && !SpawnFoundationGrid(Tiles, Deck, OutError))
            return false;

        // 隔层反转蛇形路线，让同一段跨层电线的两端对齐。
        for (int32 Step = 0; Step < PerFloor; ++Step)
        {
            const int32 Index = Floor % 2 ? PerFloor - 1 - Step : Step;
            const int32 Row = Index / Grid.X;
            const int32 Column = Index % Grid.X;
            const int32 X = (Row % 2 == 0) == bEntryOnLeft ? Column : Grid.X - 1 - Column;
            const FVector Position(FirstCenter.X + X * Spacing, FirstCenter.Y + Row * Spacing, Deck);
            auto* Battery = World->SpawnActor<AFGBuildablePowerStorage>(
                StorageClass, FTransform(FRotator::ZeroRotator, Position), Spawn);
            if (!IsValid(Battery))
            {
                OutError = TEXT("Could not place Power Storage.");
                return false;
            }
            BuildablesForBlueprint.Add(Battery);
            auto* Connection = Battery->FindComponentByClass<UFGPowerConnectionComponent>();
            if (!Connection)
            {
                OutError = TEXT("Power Storage has no usable power connector.");
                return false;
            }

            if (!Previous)
            {
                const double Top = FMath::Max(Battery->GetComponentsBoundingBox(true).Max.Z,
                                              Connection->GetComponentLocation().Z) - Position.Z;
                const double CeilingThickness = bNoFoundations ? 0.0 : FoundationThickness;
                Pitch = FMath::Max(Pitch, 100.0 * FMath::CeilToDouble((Top + TopClearance + CeilingThickness) / 100.0));

                const FVector Entry(bEntryOnLeft ? -PadOffset : PlatformSize.X + PadOffset, Position.Y, Deck);
                Previous = SpawnSupportedPole(Entry);
                if (!Previous)
                    return false;
                if (!AddPortLabel(Entry + FVector(0, 0, 450), TEXT("POWER STORAGE")))
                {
                    OutError = TEXT("Could not label the Power Storage grid connection.");
                    return false;
                }
            }
            else if (Step == 0)
            {
                // 跨层电线沿楼板外缘走线。单排时交替使用两侧，以免两组电线杆重叠。
                const bool bNear = Grid.Y == 1 ? Floor % 2 != 0 : Row == 0;
                const double OutY = bNear ? -PadOffset : PlatformSize.Y + PadOffset;
                auto* Lower = SpawnSupportedPole(FVector(Position.X, OutY, Deck - Pitch));
                if (!Lower)
                    return false;
                auto* Upper = SpawnSupportedPole(FVector(Position.X, OutY, Deck));
                if (!Upper)
                    return false;
                WirePowerRoute(Previous, Lower);
                WirePowerRoute(Lower, Upper);
                Previous = Upper;
            }
            SpawnWireAndConnect(Previous, Connection);
            if (bBuildFailed)
            {
                OutError = TEXT("Could not connect the Power Storage grid.");
                return false;
            }
            Previous = Connection;
        }
    }
    return bNoFoundations || SpawnFoundationGrid(Tiles, Grid.Z * Pitch, OutError);
}
