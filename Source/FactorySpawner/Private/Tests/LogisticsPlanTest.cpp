#include "Logistics/LogisticsPlan.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFactorySpawnerSupermarketFlow, "FactorySpawner.Production.SupermarketFlow",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/// 两条超市产线分别供给本线的机器，共用回收器接收两线余量。
bool FFactorySpawnerSupermarketFlow::RunTest(const FString&)
{
    using namespace FactorySpawner::Logistics;

    TArray<FEndpoint> Sources{
        {FVector::ZeroVector, 1, 0, 30.0, false, false, 0, false},
        {FVector(100, 0, 0), 1, 1, 40.0, false, false, 1, false}
    };
    TArray<FEndpoint> Sinks{
        {FVector::ZeroVector, 1, 2, 25.0, false, false, 1, false},
        {FVector(100, 0, 0), 1, 3, 20.0, false, false, 0, false},
        {FVector::ZeroVector, 1, 4, 25.0, false, false, INDEX_NONE, true}
    };
    TArray<FLink> Links;
    FString Error;
    if (!TestTrue(*Error, PlanMaterialFlow(Sources, Sinks, false, false, TEXT("Ore"), Links, Error)) ||
        !TestEqual(TEXT("One link per consumer and two to the sink"), Links.Num(), 4))
        return false;

    TestEqual(TEXT("First consumer uses line 1"), Links[0].Source, 1);
    TestEqual(TEXT("First consumer receives its full demand"), Links[0].Rate, 25.0);
    TestEqual(TEXT("Second consumer uses line 0"), Links[1].Source, 0);
    TestEqual(TEXT("Second consumer receives its full demand"), Links[1].Rate, 20.0);
    TestEqual(TEXT("Recycler receives remaining flow"), Links[2].Rate + Links[3].Rate, 25.0);
    return true;
}

#endif
