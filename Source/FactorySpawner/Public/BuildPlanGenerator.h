#pragma once

#include "CoreMinimal.h"
#include "BuildPlanTypes.h"

class UBuildableCache;
class AFGBuildable;
class AFGBuildableConveyorLift;
class UFGItemDescriptor;
class UFGRecipe;
struct FItemAmount;
class AFGCharacterPlayer;
class UFGManufacturerClipboardRCO;
struct FProductionPlan;
struct FBlueprintIcon;
struct FProductionRow;
class UFGPowerConnectionComponent;
class UFGPipeConnectionComponent;
class UFGFactoryConnectionComponent;
enum class EFactoryConnectionDirection : uint8;

struct FCachedPowerConnections
{
    UFGPowerConnectionComponent* LastMachine = nullptr;
    UFGPowerConnectionComponent* LastPole = nullptr;
    UFGPowerConnectionComponent* FirstPole = nullptr;
};

struct FConnectionQueue
{
    TQueue<UFGFactoryConnectionComponent*> Input;
    TQueue<UFGFactoryConnectionComponent*> Output;
    TQueue<UFGPipeConnectionComponent*> PipeInput;
    TQueue<UFGPipeConnectionComponent*> PipeOutput;
};

struct FConnector
{
    int32 Index;
    int32 LocationX;
    int32 LocationY;

    FConnector(int32 InIndex, int32 InX, int32 InY = 0) : Index(InIndex), LocationX(InX), LocationY(InY)
    {
    }
};

struct FMachineConnections
{
    int32 Length = 0;
    TArray<FConnector> Belt;
    TArray<FConnector> Pipe;
};

struct FMachineConfig
{
    int32 Width = 0;
    int32 Length = 0;
    TArray<FMachineConnections> InputConnections;
    TArray<FMachineConnections> OutputConnections;
};

#define MakeConnector FConnector

inline FMachineConnections MakeMachineConnections(int32 Length, std::initializer_list<FConnector> Belt = {},
                                                  std::initializer_list<FConnector> Pipe = {})
{
    return {Length, TArray<FConnector>(Belt), TArray<FConnector>(Pipe)};
}

inline FMachineConfig MakeMachineConfig(int32 Width, int32 Length,
                                        std::initializer_list<FMachineConnections> Inputs = {},
                                        std::initializer_list<FMachineConnections> Outputs = {})
{
    return {Width, Length, TArray<FMachineConnections>(Inputs), TArray<FMachineConnections>(Outputs)};
}

class FBuildPlanGenerator
{
  public:
    FBuildPlanGenerator(UWorld* InWorld, UBuildableCache* InCache, const FBlueprintIcon* InIconOverride);

    bool Generate(const FFactoryCommand& Command, FString& OutError, const FProductionPlan* Plan = nullptr,
                  bool bSave = true);
    const FString& GetMaterialSummary() const { return MaterialSummary; }

  private:
    static constexpr int32 WarehouseFloor = -2;
    static constexpr int32 SupermarketServiceFloor = -1;
    static constexpr double FoundationSize = 800.0;
    static constexpr double FoundationThickness = 100.0;
    static constexpr double ProductionLiftStagger = 250.0;

    struct FFloorLayout
    {
        double YCursor = 0;
        FBox2D Footprint{ForceInit};
        double DeckZ = 0;
        double RequiredRise = 0;
        double Top = 0;
        bool bEquipment = false;
    };

    struct FPreparedRow
    {
        const FMachineConfig* Machine = nullptr;
        const FMachineConnections* Input = nullptr;
        const FMachineConnections* Output = nullptr;
        TSubclassOf<UFGRecipe> Recipe;
        FVector2D Position = FVector2D::ZeroVector;
        int32 Floor = 1;
        double InputAisleY = 0;
        double OutputAisleY = 0;
        double MachinePitch = 0;
        bool bTurned = false;
    };

    struct FLayoutCandidate
    {
        TArray<FPreparedRow> Rows;
        TMap<int32, FFloorLayout> Floors;
        double EstimatedArea = 0;
        bool bBaseline = false;
        bool bLocalFuel = false;
        bool bMeteredRowFeeds = false;
    };

    struct FBlueprintMeasurement
    {
        FVector Size = FVector::ZeroVector;
        double BeltLength = 0;
        int32 Lifts = 0;
        int32 FloorCount = 0;
        TMap<TSubclassOf<UFGItemDescriptor>, int64> MaterialCosts;
        int64 TotalMaterials = 0;
    };

    struct FItemPort
    {
        TSubclassOf<UFGItemDescriptor> Item;
        UFGFactoryConnectionComponent* Connection;
    };

    struct FMachineBeltInlet
    {
        UFGFactoryConnectionComponent* Port;
        FVector SplitterPosition;
    };

    struct FFlowPort
    {
        UFGFactoryConnectionComponent* Belt = nullptr;
        UFGPipeConnectionComponent* Pipe = nullptr;
        int32 Floor = 1;
        TOptional<double> AisleY;
        FVector Location() const;
        explicit operator bool() const { return Belt || Pipe; }
    };

    struct FStorageSlot
    {
        FString Material;
        int32 Line;
        double Rate;
        FFlowPort Intake;
    };

    struct FRowConveyors
    {
        int32 Floor;
        double InputAisleY = 0;
        double OutputAisleY = 0;
        TArray<FItemPort> Inputs;
        TArray<FItemPort> Outputs;
        TMap<FString, UFGPipeConnectionComponent*> PipeInputs;
        TMap<FString, UFGPipeConnectionComponent*> PipeOutputs;
        UFGFactoryConnectionComponent* GeneratorSolidPort = nullptr;
        UFGFactoryConnectionComponent* NuclearWaste = nullptr;
    };

    struct FBiomassSection
    {
        int32 Lane;
        int32 GeneratorCount;
        UFGFactoryConnectionComponent* Input;
        UFGFactoryConnectionComponent* RiserOutput;
    };

    struct FGeneratorPipeLane
    {
        TSubclassOf<UFGItemDescriptor> Item;
        double Rate = 0.0;
        TArray<UFGPipeConnectionComponent*> Sections;
        UFGPipeConnectionComponent* InternalInlet = nullptr;
        int32 Floor = 1;
    };

    bool PrepareRow(const FFactoryCommandToken& RowConfig, int32 RowIndex, FPreparedRow& Row, FString& OutError);
    bool PlanLayout(FFactoryCommand& Command, FProductionPlan* Plan, TArray<FPreparedRow>& Rows,
                    TArray<FLayoutCandidate>& Candidates, FString& OutError);
    bool GenerateMeasuredBlueprint(const FFactoryCommand& Command, TArray<FLayoutCandidate>& Candidates,
                                   bool bSave, FString& OutError);
    bool GenerateBlueprint(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows, bool bSave,
                           FBlueprintMeasurement& Measurement, FString& OutError,
                           const FBlueprintMeasurement* Expected = nullptr);
    bool PlanBiomassSupply(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows, FString& OutError);
    bool PlanGeneratorPipes(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows, FString& OutError);
    bool BuildGeneratorPipes(FString& OutError);
    bool ConnectCoalInlet(UFGFactoryConnectionComponent* Input, int32 Floor, int32 GeneratorCount, FString& OutError);
    bool ProcessRow(const FFactoryCommandToken& RowConfig, const FPreparedRow& Row, int64 BiomassOffset,
                    FString& OutError);
    void PlaceMachines(const FFactoryCommandToken& RowConfig, TSubclassOf<UFGRecipe> Recipe, double Width, int32 Length,
                       const FMachineConnections& InputConnections, const FMachineConnections& OutputConnections,
                       int64 BiomassOffset, const TArray<int32>* PipeLanes);
    void CalculateMachineSetup(EBuildable MachineType, TSubclassOf<UFGRecipe> Recipe,
                               const TOptional<float>& Underclock, double Width, int32 Length,
                               const FMachineConnections& InputConnections,
                               const FMachineConnections& OutputConnections, bool bFirstUnitInRow, bool bEvenIndex,
                               bool bLastIndex, int32 BiomassLane, int32 GeneratorPipeLane, bool bNewPipeSection,
                               TArray<TArray<FMachineBeltInlet>>& ProductionInlets);
    static int32 FindMeterBeltTier(double Rate, int32 SelectedTier);
    UFGFactoryConnectionComponent* BuildRowBeltInlet(TConstArrayView<FMachineBeltInlet> Inlets, double RatePerMachine,
                                                    int32 ManifoldTier);
    void SpawnWireAndConnect(UFGPowerConnectionComponent* A, UFGPowerConnectionComponent* B);
    UFGPowerConnectionComponent* SpawnPowerPole(const FVector& Location);
    AFGBuildable* SpawnMachine(const FVector& Location, EBuildable MachineType, TSubclassOf<UFGRecipe> Recipe,
                      const TOptional<float>& Underclock, UFGPowerConnectionComponent*& outPowerConn,
                      TArray<UFGFactoryConnectionComponent*>& outBeltConn,
                      TArray<UFGPipeConnectionComponent*>& outPipeConn);
    TArray<UFGFactoryConnectionComponent*> SpawnSplitterOrMerger(const FVector& Location, EBuildable SplitterOrMerger,
                                                                bool bTurned = false, TOptional<double> Yaw = {});
    void SpawnLiftOrBeltAndConnect(UFGFactoryConnectionComponent* From, UFGFactoryConnectionComponent* To);
    bool SpawnBeltAndConnect(UFGFactoryConnectionComponent* From, UFGFactoryConnectionComponent* To,
                             TOptional<double> BypassX = {}, TOptional<double> FromAisleY = {},
                             TOptional<double> ToAisleY = {}, bool bShortApproach = false, int32 BeltTier = 0);
    AFGBuildableConveyorLift* SpawnLift(const FVector& Location, double OutputZ, double InputYaw, double OutputYaw);
    void SpawnLiftAndConnect(UFGFactoryConnectionComponent* From, UFGFactoryConnectionComponent* To);
    TArray<UFGPipeConnectionComponent*> SpawnPipeCross(const FVector& Location, const FRotator& Rotation = FRotator::ZeroRotator);
    bool SpawnPipeAndConnect(UFGPipeConnectionComponent* From, UFGPipeConnectionComponent* To);
    static FIntRect FoundationTiles(const FBox2D& Footprint);
    static double RoofSurfaceZ(double ObstructionZ);
    bool SpawnFoundationGrid(const FIntRect& Tiles, double SurfaceZ, FString& OutError);
    bool BuildFloorPlatforms(bool bSpawnFoundations, bool bReportFloors, FString& OutError);
    bool BuildPortPlatform(FString& OutError);
    bool BuildRoof(FString& OutError);
    FString DescribeBlueprint(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows,
                             const FString& PreviousDescription, TSubclassOf<UFGItemDescriptor>& SingleProduct) const;
    bool BuildProductionLogistics(const FProductionPlan& Plan, FString& OutError);
    bool PrepareSupermarket(FString& OutError);
    bool BuildSupermarketStorage(FString& OutError);
    TArray<FFlowPort> SplitSupermarketInput(FFlowPort From, int32 Consumers, int32 InletTier,
                                            TSubclassOf<UFGItemDescriptor> Item);
    bool AddStorageSign(const FVector& Location, const FVector& Facing, TSubclassOf<UFGItemDescriptor> Item);
    bool AddSupermarketFoundations(FString& OutError);
    bool ConnectFlow(FFlowPort From, FFlowPort To, TSubclassOf<UFGItemDescriptor> Item, double Rate, int32 BeltTier = 0);
    bool ConnectPipeRoute(UFGPipeConnectionComponent* From, UFGPipeConnectionComponent* To,
                          TSubclassOf<UFGItemDescriptor> Item, double Rate, double& HeadCeiling);
    bool CanRunBeltDirectly(const UFGFactoryConnectionComponent* From, const UFGFactoryConnectionComponent* To) const;
    bool CanRunBeltViaAisle(const FVector& Start, const FVector& End, double TrackX, double StartY, double EndY) const;
    TArray<FFlowPort> ExpandFlow(FFlowPort Root, bool bSource, int32 Links, int32 OverflowLinks,
                                  TSubclassOf<UFGItemDescriptor> Item, TConstArrayView<double> Rates = {});
    TArray<FFlowPort> ExpandWeightedBelt(FFlowPort Root, TSubclassOf<UFGItemDescriptor> Item, FIntVector Shares);
    FVector ReservePortPosition(int32 Slot, double Height);
    FVector ReserveMaterialPort(bool bImport, double Height);
    UFGFactoryConnectionComponent* SpawnBeltTerminal(const FVector& Location, bool bImport);
    FFlowPort SpawnFlowTerminal(bool bImport, TSubclassOf<UFGItemDescriptor> Item, double Rate, int32 Lane);
    bool BuildExternalPower(FString& OutError);
    bool AddPortLabel(const FVector& Location, const FString& Text);
    void RecordPipePort(UFGPipeConnectionComponent* MachinePort,
                        UFGPipeConnectionComponent* RowPort,
                        const TArray<FItemAmount>& RecipeItems, TMap<FString, UFGPipeConnectionComponent*>& Ports);
    void WirePowerRoute(UFGPowerConnectionComponent* From, UFGPowerConnectionComponent* To);
    bool ConnectRows(const FFactoryCommand& Command, const TArray<FPreparedRow>& Rows, FString& OutError);
    bool BuildBiomassSupply(FString& OutError);
    bool ConnectRowConveyors(UFGFactoryConnectionComponent* From, UFGFactoryConnectionComponent* To,
                             double ShaftX, bool bCrossFloor, TOptional<double> FromAisleY = {},
                             TOptional<double> ToAisleY = {}, TOptional<double> InteriorShaftY = {},
                             bool bShortApproach = false, int32 InletBeltTier = 0);
    void RecordRowPort(UFGFactoryConnectionComponent* MachinePort,
                       const TArray<UFGFactoryConnectionComponent*>& ManifoldPorts, EFactoryConnectionDirection Direction,
                       const TArray<FItemAmount>& RecipeItems, TArray<FItemPort>& RowPorts);

  private:
    // Core references
    UWorld* World;
    UBuildableCache* Cache;
    const FBlueprintIcon* IconOverride;
    AFGCharacterPlayer* Player = nullptr;
    UFGManufacturerClipboardRCO* RCO = nullptr;

    // Blueprint output
    TArray<AFGBuildable*> BuildablesForBlueprint;

    // Layout state
    TMap<int32, FFloorLayout> Floors;
    TArray<FRowConveyors> RowConveyors;
    TArray<FStorageSlot> StorageSlots;
    FBox StorageBounds{ForceInit};
    double StorageYaw = 0;
    int32 StorageColumns = 1;
    int32 ServiceColumns = 1;
    int32 ServiceJunction = 0;
    TSet<FIntPoint> WarehouseLiftTiles;
    TArray<int64> BiomassOffsets;
    TArray<FBiomassSection> BiomassSections;
    TArray<TArray<int32>> GeneratorRowLanes;
    TArray<FGeneratorPipeLane> GeneratorPipeLanes;
    TSubclassOf<UFGItemDescriptor> GeneratorFuel;
    int32 CoalInletCount = 0;
    bool bNoSigns = false;
    bool bUseMk2Pump = false;
    double BiomassFuelRate = 0.0;
    int32 BiomassLaneSize = 0;
    FBox2D PlatformBounds{ForceInit};
    FBox2D ExternalPortBounds{ForceInit};
    int32 GroundFloor = MAX_int32;
    int32 InputPortCount = 0;
    int32 OutputPortCount = 0;
    EPortSide PortSide = EPortSide::Right;
    TOptional<double> SplitterInputYaw;
    TOptional<double> MergerOutputYaw;
    double FloorHeight = 0;
    double XCursor = 0;
    double YCursor = 0;
    double RowZ = 0;
    const FProductionPlan* Production = nullptr;
    FString MaterialSummary;
    UFGPowerConnectionComponent* FirstMachinePole = nullptr;
    TArray<TArray<FBox2D>> LeftConveyorLanes;
    TArray<TArray<FBox2D>> RightConveyorLanes;
    TArray<FBox> MachineClearances;
    TArray<FBox> InteriorLiftClearances;
    int32 LogisticsJunction = 0;
    int32 PipeShaftCount = 0;
    TOptional<FVector2D> FootprintLimit;
    TArray<FBox> PipeShaftClearances;
    TArray<FBox> PipeJunctionClearances;
    bool bCompact = false;
    bool bNoFoundations = false;
    bool bRowTurned = false;
    bool bMeteredRowFeeds = false;
    bool bBuildFailed = false;

    // Connection state
    FCachedPowerConnections CachedPowerConnections;
    FConnectionQueue ConnectionQueue;
};
