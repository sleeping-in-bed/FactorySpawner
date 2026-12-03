#include "Layout/ProductionLayout.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFactorySpawnerSplitProductionRow, "FactorySpawner.Production.SplitProductionRow",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/// 限宽拆排后各段仍在指定楼层，总台数和流量守恒，每台保留原有启动库存。
bool FFactorySpawnerSplitProductionRow::RunTest(const FString&)
{
    using namespace FactorySpawner::Layout;

    const FMachineConfig Machine{10, 8};
    const FMachineConnections Ports;
    FPreparedRow Row;
    Row.Plan.Build.MachineType = EBuildable::Constructor;
    Row.Plan.Build.Count = 11;
    Row.Plan.Build.Floor = Row.Floor = 2;
    Row.Plan.Build.bFixedFloor = true;
    Row.Plan.Build.ClockPercent = 75.0f;
    Row.Plan.Inputs.Add({TEXT("Ore"), 110.0});
    Row.Plan.Outputs.Add({TEXT("Product"), 55.0});
    Row.Plan.StartupStock.Amount = 3;
    Row.Machine = &Machine;
    Row.Input = &Ports;
    Row.Output = &Ports;
    const TMap<EBuildable, FMachineGeometry> Geometry{
        {EBuildable::Constructor, {FBox(FVector(-500, -400, 0), FVector(500, 400, 800)), 800.0}}
    };
    FFactoryCommand Command;
    Command.bNoFoundations = true;
    const FProductionPlan Production;
    TArray<FPreparedRow> Rows{Row};
    TMap<int32, FFloorLayout> Floors;
    TArray<FLayoutCandidate> Candidates;
    FString Error;
    if (!TestTrue(*Error, PlanProductionLayout(Command, &Production, false, 0, FVector2D(10000, 10000),
                                               Geometry, Rows, Floors, Candidates, Error)) ||
        !TestFalse(TEXT("Fits a footprint candidate"), Candidates.IsEmpty()))
        return false;

    const auto& Parts = Candidates[0].Rows;
    TestEqual(TEXT("Three row segments"), Parts.Num(), 3);
    int32 Count = 0;
    double InputRate = 0;
    double OutputRate = 0;
    for (const auto& Part : Parts)
    {
        TestEqual(TEXT("Fixed floor"), Part.Floor, 2);
        TestEqual(TEXT("Unchanged machine clock"), Part.Plan.Build.ClockPercent.Get(0.0f), 75.0f);
        TestEqual(TEXT("Startup stock per machine"), Part.Plan.StartupStock.Amount, 3);
        if (Part.Plan.Inputs.Num() != 1 || Part.Plan.Outputs.Num() != 1)
            return false;
        Count += Part.Plan.Build.Count;
        InputRate += Part.Plan.Inputs[0].PerMinute;
        OutputRate += Part.Plan.Outputs[0].PerMinute;
    }
    TestEqual(TEXT("Machine count conserved"), Count, 11);
    TestTrue(TEXT("Input conserved"), FMath::IsNearlyEqual(InputRate, 110.0));
    TestTrue(TEXT("Output conserved"), FMath::IsNearlyEqual(OutputRate, 55.0));
    return true;
}

#endif
