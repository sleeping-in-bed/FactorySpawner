#pragma once

#include "BuildPlanTypes.h"
#include "ItemAmount.h"

class UBuildableCache;
class UFGItemDescriptor;
class UFGRecipe;

struct FProductionAmount
{
    FString Item;
    double PerMinute;
};

struct FProductionRecipe
{
    FString Id;
    EBuildable Machine;
    TArray<FProductionAmount> Inputs;
    TArray<FProductionAmount> Outputs;
    bool bAlternate = false;
    bool bExplicitOnly = false;
};

struct FProductionRequest
{
    TMap<FString, double> Targets;
    TMap<FString, double> Supplies;
    TOptional<EBuildable> Storage;
    bool bSupermarket = false;
    TSet<FString> Imports;
    TSet<FString> ExportByproducts;
    TSet<FString> SinkByproducts;
    TMap<FString, FString> RecipeChoices;
    TMap<FString, FString> PresetRecipeChoices;
    TMap<FString, int32> Floors;
    TOptional<int32> BeltTier;
    TOptional<EPortSide> PortSide;
    TOptional<FIntPoint> MaxFootprintMeters;
    TOptional<int32> MaxHeightMeters;
    TOptional<FString> MinMaterialsItem; // An empty item selects minimum total construction cost.
    int32 FloorHeight = 0;
    bool bPreview = false;
    bool bCompact = false;
    bool bNoFoundations = false;
    bool bNoSigns = false;
    bool bNoValves = false;
    bool bBurnFuel = false;
    bool bBurnResidualFuel = false;
    bool bSinkResidueAsCoke = false;
    bool bSinkResinAsFabric = false;
    bool bAllowLockedRecipes = false;
    bool bRecommendedAlts = false;
    bool bPureAlts = false;
    bool bComplexAlts = false;
};

struct FProductionOrder
{
    int32 RecipeIndex;
    double Potential;
    int32 Floor;
    int32 Line = INDEX_NONE;
    FString StartupItem;
};

/// 一排机器的搭建参数、配方和物流数据。
struct FProductionRow
{
    /// 机器数量、运行速度和请求的楼层。
    FFactoryCommandToken Build{};
    /// 游戏里要装入机器的配方。
    TSubclassOf<UFGRecipe> Recipe;
    /// 超市内的独立产线索引，普通产线使用 INDEX_NONE。
    int32 Line = INDEX_NONE;
    /// 整排机器的每分钟用量，固体用件，流体用立方米。
    TArray<FProductionAmount> Inputs;
    /// 整排机器的每分钟产量，单位与进料一致。
    TArray<FProductionAmount> Outputs;
    /// 本排是否用于消纳其余机器排产生的剩余固体。
    bool bResourceSink = false;
    /// 单台机器开机时预填的物品和数量。
    FItemAmount StartupStock;
    double FullMachinePowerMW = 0.0;
};

struct FSupermarketLine
{
    FString Product;
    double TargetRate;
    TMap<FString, double> Imports;
    TMap<FString, double> Stock;
    TMap<FString, double> Exports;
};

struct FProductionPlan
{
    TOptional<EBuildable> Storage;
    TArray<FSupermarketLine> SupermarketLines;
    TMap<FString, double> Supplies;
    int32 BeltTier = 1;
    TArray<FProductionRow> Rows;
    FString ProductLabel;
    TMap<FString, TSubclassOf<UFGItemDescriptor>> Items;
    TSet<FString> ExportByproducts;
    TSet<FString> RequestedProducts;
    TMap<FString, double> Imports;
    TMap<FString, double> Exports;
    double BeltCapacity = 60;
    TMap<FString, double> SunkByproducts;
    double PipeCapacity = 300;
    double PeakPowerMW = 0;
    double ResidueToBurn = 0;
    double ResidueToCoke = 0;
    double InternalFuelRate = 0;
    int32 InternalFuelGeneratorsPerGroup = 0;
    double FuelLimitedPowerMW = 0;
    TOptional<int32> MaxHeightMeters;
    TSubclassOf<UFGItemDescriptor> PreferredMaterial;
    bool bMinimizeMaterials = false;
    bool bNoValves = false;
};

// Split into exact thirds/halves where possible, with nearly equal branch fan-out otherwise.
FIntVector SupermarketSplitCounts(int32 Lines);

bool ParseProductionRequest(const FString& Command, FProductionRequest& Out, FString& Error);
bool SolveProduction(const TArray<FProductionRecipe>& Recipes, const TSet<FString>& RawResources,
                     const FProductionRequest& Request, TArray<FProductionOrder>& Orders,
                     TMap<FString, double>& Imports, TMap<FString, double>& Exports, FString& Error);
bool BuildProductionPlan(UWorld* World, UBuildableCache* Cache, FProductionRequest Request,
                         int32 BeltTier, int32 PipeTier, FFactoryCommand& Command, FProductionPlan& Plan, FString& Error);
FString DescribeProduction(const FProductionPlan& Plan, double StartupPowerDelta = 0.0);
FString DescribeAlternateRecipes(const TSet<TSubclassOf<UFGRecipe>>& Recipes, bool bChinese);
