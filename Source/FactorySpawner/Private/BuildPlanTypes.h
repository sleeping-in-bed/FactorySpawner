#pragma once

#include "CoreMinimal.h"

UENUM(BlueprintType)
enum class EBuildable : uint8
{
    // Machines
    Smelter,
    Constructor,
    Assembler,
    Foundry,
    Manufacturer,
    OilRefinery,
    Blender,
    Converter,
    ParticleAccelerator,
    QuantumEncoder,
    Packager,

    // Generators
    BiomassGenerator,
    CoalGenerator,
    FuelGenerator,
    NuclearReactor,

    // Utility
    Splitter,
    Merger,
    PowerPole,
    /// 蓄电池，用于阵列蓝图。
    PowerStorage,
    Foundation,
    Pipeline,
    Pipeline2,
    PipeCross,
    PipePump,
    PipePump2,
    PipeValve,
    SmartSplitter,
    PortSign,
    StorageSign,
    StorageStandard,
    StorageIndustrial,
    ResourceSink,

    // Transport
    Belt,
    Lift,
    PowerLine,

    Invalid
};

inline double BeltItemsPerMinute(int32 Tier)
{
    constexpr double Rates[] = {60, 120, 270, 480, 780, 1200};
    return Rates[FMath::Clamp(Tier, 1, static_cast<int32>(UE_ARRAY_COUNT(Rates))) - 1];
}

enum class EPortSide { Left, Right };

inline bool ParsePortSide(const TArray<FString>& Parts, TOptional<EPortSide>& Side, FString& Error)
{
    if (!Side.IsSet() && Parts.Num() == 2)
    {
        if (Parts[1].Equals(TEXT("left"), ESearchCase::IgnoreCase))
            Side = EPortSide::Left;
        else if (Parts[1].Equals(TEXT("right"), ESearchCase::IgnoreCase))
            Side = EPortSide::Right;
        if (Side.IsSet())
            return true;
    }
    Error = TEXT("Specify portSide left or portSide right once");
    return false;
}

inline bool ParseMaxFootprint(const TArray<FString>& Parts, TOptional<FIntPoint>& Limit, FString& Error)
{
    FString Width;
    FString Length;
    FIntPoint Size;
    if (!Limit.IsSet() && Parts.Num() == 2 && Parts[1].ToLower().Split(TEXT("x"), &Width, &Length) &&
        LexTryParseString(Size.X, *Width) && LexTryParseString(Size.Y, *Length) && Size.X > 0 && Size.Y > 0)
    {
        Limit = Size;
        return true;
    }
    Error = TEXT("Specify maxFootprint once, as two positive whole numbers of metres, e.g. maxFootprint 100x100");
    return false;
}

struct FFactoryCommandToken
{
    int32 Count = 0;
    EBuildable MachineType;
    TOptional<FString> Recipe;
    TOptional<float> ClockPercent; // percent value (e.g. 75.5)
    int32 Floor = 1;
    bool bFixedFloor = false;
};

struct FFactoryCommand
{
    TArray<FFactoryCommandToken> Rows;
    /// 蓄电池阵列的列数、排数和层数。
    TOptional<FIntVector> PowerStorageGrid;
    FString BlueprintName;
    TOptional<int32> BeltTier; // optional belt tier override (1-6 for Mk1-Mk6)
    TOptional<FString> GeneratorFuel;
    TOptional<EPortSide> PortSide;
    TOptional<FIntPoint> MaxFootprintMeters;
    int32 FloorHeightMeters = 32;
    bool bCompact = false;
    bool bNoFoundations = false;
    bool bNoSigns = false;
};
