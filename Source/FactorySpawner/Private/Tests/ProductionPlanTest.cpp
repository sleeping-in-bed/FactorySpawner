#include "Production/ProductionPlan.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace
{
    FProductionRecipe Recipe(const TCHAR* Name, TArray<FProductionAmount> Inputs, TArray<FProductionAmount> Outputs)
    {
        return {Name, EBuildable::Constructor, MoveTemp(Inputs), MoveTemp(Outputs)};
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFactorySpawnerProductionParser, "FactorySpawner.Production.Request",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFactorySpawnerProductionParser::RunTest(const FString&)
{
    FProductionRequest Request;
    FString Error;
    if (!TestTrue(TEXT("Multi-product preview"),
                  ParseProductionRequest(TEXT("plan Motor=20, Stator=10, import Steel Pipe, export Water, "
                                              "recipe Iron Ingot=PureIronIngot, floor Motor=3, floorHeight 48, beltTier 6"),
                                         Request, Error)))
        return false;
    TestTrue(TEXT("Preview mode"), Request.bPreview);
    TestEqual(TEXT("Target rate"), Request.Targets.FindRef(TEXT("Motor")), 20.0);
    TestEqual(TEXT("Second target rate"), Request.Targets.FindRef(TEXT("Stator")), 10.0);
    TestTrue(TEXT("Import"), Request.Imports.Contains(TEXT("Steel Pipe")));
    TestTrue(TEXT("Export produced byproduct"), Request.ExportByproducts.Contains(TEXT("Water")));
    TestEqual(TEXT("Recipe override"), Request.RecipeChoices.FindRef(TEXT("Iron Ingot")), FString(TEXT("PureIronIngot")));
    TestEqual(TEXT("Floor"), Request.Floors.FindRef(TEXT("Motor")), 3);
    TestEqual(TEXT("Floor height"), Request.FloorHeight, 48);
    TestEqual(TEXT("Tier"), Request.BeltTier.Get(0), 6);
    TestFalse(TEXT("Compact by default"), Request.bCompact);
    TestFalse(TEXT("Skip foundations by default"), Request.bNoFoundations);
    TestFalse(TEXT("Signs enabled by default"), Request.bNoSigns);
    TestFalse(TEXT("Valves enabled by default"), Request.bNoValves);
    TestFalse(TEXT("Residual fuel burning disabled by default"), Request.bBurnResidualFuel);
    TestFalse(TEXT("Recipe presets are opt-in"), Request.bRecommendedAlts || Request.bPureAlts || Request.bComplexAlts);
    if (!TestTrue(TEXT("Recipe presets can be stacked with a manual base recipe"),
                  ParseProductionRequest(TEXT("plan CopperSheet=30, complexAlts, recipe Cement=Concrete, "
                                              "PUREALTS, Cement=60, recommendedAlts, allowLockedRecipes"), Request, Error)))
        return false;
    TestTrue(TEXT("All three presets are enabled"), Request.bRecommendedAlts && Request.bPureAlts && Request.bComplexAlts);
    TestTrue(TEXT("Locked recipes require opt-in"), Request.bAllowLockedRecipes);
    TestEqual(TEXT("Preserve the manual base recipe"), Request.RecipeChoices.FindRef(TEXT("Cement")), FString(TEXT("Concrete")));
    TestFalse(TEXT("Reject duplicate preset"), ParseProductionRequest(TEXT("plan Cable=10, complexAlts, COMPLEXALTS"), Request, Error));
    if (!TestTrue(TEXT("Accept several surplus routes"), ParseProductionRequest(TEXT("build CopperSheet=30, "
                                             "sink PolymerResin, sink Silica, sink HeavyOilResidue as PetroleumCoke"), Request, Error)))
        return false;
    TestTrue(TEXT("Keep both solid selections"), Request.SinkByproducts.Num() == 2 &&
             Request.SinkByproducts.Contains(TEXT("PolymerResin")) && Request.SinkByproducts.Contains(TEXT("Silica")));
    TestTrue(TEXT("Petroleum coke conversion requested"), Request.bSinkResidueAsCoke);
    TestFalse(TEXT("Reject duplicate sink selection"), ParseProductionRequest(TEXT("plan Cable=10, sink Silica, sink Silica"), Request, Error));
    if (!TestTrue(TEXT("Compact build without foundations or signs"),
                  ParseProductionRequest(TEXT("build Motor=10, CoMpAcT, noFoundations, NoSiGnS"), Request, Error)))
        return false;
    TestTrue(TEXT("Compact layout requested"), Request.bCompact);
    TestTrue(TEXT("Foundation-free blueprint requested"), Request.bNoFoundations);
    TestTrue(TEXT("Blueprint without signs requested"), Request.bNoSigns);
    if (!TestTrue(TEXT("Valveless multi-product blueprint"),
                  ParseProductionRequest(TEXT("build Plastic=100, Rubber=60, NoVaLvEs"), Request, Error)))
        return false;
    TestTrue(TEXT("Skip only valves"), Request.bNoValves && !Request.bNoSigns && !Request.bNoFoundations);
    TestEqual(TEXT("Target rate is preserved"), Request.Targets.FindRef(TEXT("Plastic")), 100.0);
    TestEqual(TEXT("Second target rate is preserved"), Request.Targets.FindRef(TEXT("Rubber")), 60.0);
    TestFalse(TEXT("Reject duplicate noValves"),
              ParseProductionRequest(TEXT("build Plastic=100, noValves, NOVALVES"), Request, Error));
    if (!TestTrue(TEXT("Burn surplus oil residue in a single blueprint"),
                  ParseProductionRequest(TEXT("build Plastic=255, Rubber=65, BurnResidualFuel"), Request, Error)))
        return false;
    TestTrue(TEXT("Opt into internal generation"), Request.bBurnResidualFuel);
    TestEqual(TEXT("The fuel flow is inferred from the outputs"), Request.Targets.Num(), 2);
    TestFalse(TEXT("Reject duplicate burnResidualFuel"),
              ParseProductionRequest(TEXT("build Plastic=100, burnResidualFuel, BURNRESIDUALFUEL"), Request, Error));
    TestFalse(TEXT("Reject duplicate noSigns"),
              ParseProductionRequest(TEXT("build Motor=10, noSigns, NOSIGNS"), Request, Error));
    TestFalse(TEXT("Reject duplicate compact"), ParseProductionRequest(TEXT("build Motor=10, compact, compact"), Request, Error));
    TestFalse(TEXT("Reject duplicate noFoundations"),
              ParseProductionRequest(TEXT("build Motor=10, noFoundations, noFoundations"), Request, Error));
    TestFalse(TEXT("Reject duplicate targets"), ParseProductionRequest(TEXT("build Motor=1, Motor=2"), Request, Error));
    TestFalse(TEXT("Reject negative rate"), ParseProductionRequest(TEXT("build Motor=-1"), Request, Error));
    if (!TestTrue(TEXT("Explicit vertical height"),
                  ParseProductionRequest(TEXT("build SpaceElevatorPart_12=10, maxHeight 1000, vertical, noFoundations, noSigns"),
                                         Request, Error)))
        return false;
    TestEqual(TEXT("Total height"), Request.MaxHeightMeters.Get(0), 1000);
    TestEqual(TEXT("Production rate"), Request.Targets.FindRef(TEXT("SpaceElevatorPart_12")), 10.0);
    if (!TestTrue(TEXT("Default vertical height"), ParseProductionRequest(TEXT("build Motor=10, vertical"), Request, Error)))
        return false;
    TestEqual(TEXT("Default total height"), Request.MaxHeightMeters.Get(0), 120);
    TestFalse(TEXT("Reject standalone maxHeight"), ParseProductionRequest(TEXT("build Motor=10, maxHeight 1000"), Request, Error));
    TestFalse(TEXT("Reject zero height"), ParseProductionRequest(TEXT("build Motor=10, vertical, maxHeight 0"), Request, Error));
    TestFalse(TEXT("Reject duplicate height"),
              ParseProductionRequest(TEXT("build Motor=10, vertical, maxHeight 40, maxHeight 80"), Request, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFactorySpawnerProductionSolid, "FactorySpawner.Production.SolidShared",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFactorySpawnerProductionSolid::RunTest(const FString&)
{
    const TArray<FProductionRecipe> Recipes = {
        Recipe(TEXT("Smelt"), {{TEXT("Ore"), 30}}, {{TEXT("Ingot"), 30}}),
        Recipe(TEXT("Plate"), {{TEXT("Ingot"), 30}}, {{TEXT("Plate"), 20}}),
        Recipe(TEXT("Rod"), {{TEXT("Ingot"), 15}}, {{TEXT("Rod"), 15}}),
        Recipe(TEXT("Screw"), {{TEXT("Rod"), 10}}, {{TEXT("Screw"), 40}}),
        Recipe(TEXT("RIP"), {{TEXT("Plate"), 30}, {TEXT("Screw"), 60}}, {{TEXT("RIP"), 5}})
    };
    FProductionRequest Request;
    Request.Targets = {{TEXT("RIP"), 5}, {TEXT("Rod"), 10}};
    TArray<FProductionOrder> Orders;
    TMap<FString, double> Inputs, Outputs;
    FString Error;
    if (!SolveProduction(Recipes, {TEXT("Ore")}, Request, Orders, Inputs, Outputs, Error))
    {
        AddError(Error);
        return false;
    }
    TestEqual(TEXT("Shared rod producer"), Orders.Num(), 5);
    TestEqual(TEXT("Imports aggregate both targets"), Inputs.FindRef(TEXT("Ore")), 70.0);
    TestEqual(TEXT("Plate output"), Outputs.FindRef(TEXT("RIP")), 5.0);
    TestEqual(TEXT("Rod output"), Outputs.FindRef(TEXT("Rod")), 10.0);
    TestEqual(TEXT("No unexpected outputs"), Outputs.Num(), 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFactorySpawnerProductionFluid, "FactorySpawner.Production.FluidByproduct",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFactorySpawnerProductionFluid::RunTest(const FString&)
{
    const TArray<FProductionRecipe> Recipes = {
        Recipe(TEXT("Plastic"), {{TEXT("Oil"), 30}}, {{TEXT("Plastic"), 20}, {TEXT("HeavyOil"), 10}}),
        Recipe(TEXT("Fuel"), {{TEXT("HeavyOil"), 6}}, {{TEXT("Fuel"), 4}}),
    };
    FProductionRequest Request;
    Request.Targets = {{TEXT("Plastic"), 20}, {TEXT("Fuel"), 4}};
    TArray<FProductionOrder> Orders;
    TMap<FString, double> Inputs, Outputs;
    FString Error;
    if (!SolveProduction(Recipes, {TEXT("Oil")}, Request, Orders, Inputs, Outputs, Error))
    {
        AddError(Error);
        return false;
    }
    TestEqual(TEXT("Crude oil input"), Inputs.FindRef(TEXT("Oil")), 30.0);
    TestEqual(TEXT("Unused heavy oil goes to an output"), Outputs.FindRef(TEXT("HeavyOil")), 4.0);

    Request.Imports.Add(TEXT("HeavyOil"));
    Request.ExportByproducts.Add(TEXT("HeavyOil"));
    if (!SolveProduction(Recipes, {TEXT("Oil")}, Request, Orders, Inputs, Outputs, Error))
    {
        AddError(Error);
        return false;
    }
    TestEqual(TEXT("Separate inlet"), Inputs.FindRef(TEXT("HeavyOil")), 6.0);
    TestEqual(TEXT("Separate full byproduct outlet"), Outputs.FindRef(TEXT("HeavyOil")), 10.0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFactorySpawnerProductionRecycle, "FactorySpawner.Production.RecycleAndStartup",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFactorySpawnerProductionRecycle::RunTest(const FString&)
{
    const TArray<FProductionRecipe> Recipes = {
        Recipe(TEXT("Alumina"), {{TEXT("Bauxite"), 120}, {TEXT("Water"), 180}},
               {{TEXT("Alumina"), 120}, {TEXT("Silica"), 50}}),
        Recipe(TEXT("Scrap"), {{TEXT("Alumina"), 240}, {TEXT("Coal"), 120}},
               {{TEXT("Scrap"), 360}, {TEXT("Water"), 120}}),
        Recipe(TEXT("Ingot"), {{TEXT("Scrap"), 90}, {TEXT("Silica"), 75}}, {{TEXT("Ingot"), 60}}),
        Recipe(TEXT("Silica"), {{TEXT("Quartz"), 22.5}}, {{TEXT("Silica"), 37.5}})
    };
    FProductionRequest Request;
    Request.Targets.Add(TEXT("Ingot"), 60);
    TArray<FProductionOrder> Orders;
    TMap<FString, double> Inputs, Outputs;
    FString Error;
    if (!SolveProduction(Recipes, {TEXT("Bauxite"), TEXT("Water"), TEXT("Coal"), TEXT("Quartz")},
                         Request, Orders, Inputs, Outputs, Error))
    {
        AddError(Error);
        return false;
    }
    TestEqual(TEXT("Water consumed minus recovered"), Inputs.FindRef(TEXT("Water")), 60.0);
    TestEqual(TEXT("Aggregate silica credits"), Inputs.FindRef(TEXT("Quartz")), 30.0);
    TestEqual(TEXT("No surplus water"), Outputs.FindRef(TEXT("Water")), 0.0);

    const TArray<FProductionRecipe> Blocked = {
        Recipe(TEXT("A"), {{TEXT("B"), 10}}, {{TEXT("A"), 10}}),
        Recipe(TEXT("B"), {{TEXT("A"), 5}}, {{TEXT("B"), 10}})
    };
    Request.Targets = {{TEXT("A"), 5}};
    TestFalse(TEXT("A balanced but unseeded loop fails"),
              SolveProduction(Blocked, {}, Request, Orders, Inputs, Outputs, Error));
    TestTrue(TEXT("Cold-start diagnostic"), Error.Contains(TEXT("cold-start")));

    const FString Plastic = TEXT("Desc_Plastic_C");
    const FString Rubber = TEXT("Desc_Rubber_C");
    const TCHAR* PlasticRecipeId = TEXT("Recipe_Alternate_Plastic_1_C");
    const TCHAR* RubberRecipeId = TEXT("Recipe_Alternate_RecycledRubber_C");
    const TArray<FProductionRecipe> OilRecipes = {
        Recipe(TEXT("Plastic"), {{TEXT("Oil"), 30}}, {{Plastic, 20}}),
        Recipe(TEXT("Rubber"), {{TEXT("Oil"), 30}}, {{Rubber, 20}}),
        Recipe(PlasticRecipeId, {{Rubber, 30}, {TEXT("Fuel"), 30}}, {{Plastic, 60}}),
        Recipe(RubberRecipeId, {{Plastic, 30}, {TEXT("Fuel"), 30}}, {{Rubber, 60}})
    };
    Request.Targets = {{Rubber, 60}};
    Request.PresetRecipeChoices = {{Plastic, PlasticRecipeId}, {Rubber, RubberRecipeId}};
    if (!TestTrue(TEXT("Keep both recycling recipes and seed the closed loop"),
                  SolveProduction(OilRecipes, {TEXT("Oil"), TEXT("Fuel")}, Request, Orders, Inputs, Outputs, Error)))
        return false;
    TestFalse(TEXT("No crude oil feeder"), Inputs.Contains(TEXT("Oil")));
    TestFalse(TEXT("Startup stock is not a recurring plastic input"), Inputs.Contains(Plastic));
    TestFalse(TEXT("Startup stock is not a recurring rubber input"), Inputs.Contains(Rubber));
    TestTrue(TEXT("Both refineries consume fuel"), FMath::IsNearlyEqual(Inputs.FindRef(TEXT("Fuel")), 60.0, 0.0001));
    TestTrue(TEXT("Recycled plastic refinery starts with rubber"), Orders.ContainsByPredicate([&](const auto& Order)
    {
        return OilRecipes[Order.RecipeIndex].Id == PlasticRecipeId && Order.StartupItem == Rubber;
    }));
    TestTrue(TEXT("Recycled rubber refinery starts with plastic"), Orders.ContainsByPredicate([&](const auto& Order)
    {
        return OilRecipes[Order.RecipeIndex].Id == RubberRecipeId && Order.StartupItem == Plastic;
    }));
    TestFalse(TEXT("Startup stock cannot substitute for fuel"),
              SolveProduction(OilRecipes, {TEXT("Oil")}, Request, Orders, Inputs, Outputs, Error));

    Request.RecipeChoices.Add(Rubber, TEXT("Rubber"));
    if (!TestTrue(TEXT("Manual original recipe takes priority"),
                  SolveProduction(OilRecipes, {TEXT("Oil"), TEXT("Fuel")}, Request, Orders, Inputs, Outputs, Error)))
        return false;
    TestEqual(TEXT("Original rubber needs only oil"), Inputs.FindRef(TEXT("Oil")), 90.0);
    TestFalse(TEXT("Do not produce fuel or plastic for original rubber"), Inputs.Contains(TEXT("Fuel")));
    TestFalse(TEXT("An open production chain needs no startup stock"), Orders.ContainsByPredicate([](const auto& Order)
    {
        return !Order.StartupItem.IsEmpty();
    }));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFactorySpawnerMaterialRequest, "FactorySpawner.Production.MaterialRequest",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFactorySpawnerMaterialRequest::RunTest(const FString&)
{
    FProductionRequest Request;
    FString Error;
    TestTrue(TEXT("Ordinary layout"), ParseProductionRequest(TEXT("build IronPlate=60"), Request, Error));
    TestFalse(TEXT("Material search requires explicit option"), Request.MinMaterialsItem.IsSet());

    TestTrue(TEXT("Preview total costs"),
             ParseProductionRequest(TEXT("plan IronPlate=60, minMaterials"), Request, Error));
    TestTrue(TEXT("Cost preview enabled"), Request.bPreview);
    TestTrue(TEXT("Total material optimization"), Request.MinMaterialsItem.IsSet() &&
             Request.MinMaterialsItem.GetValue().IsEmpty());

    TestTrue(TEXT("Combine height, belt and priority constraints"),
             ParseProductionRequest(TEXT("build IronPlate=60, minMaterials Iron Plate, vertical, maxHeight 120, beltTier 1, noFoundations"),
                                    Request, Error));
    TestEqual(TEXT("Localized names may contain spaces"), Request.MinMaterialsItem.Get(FString()),
              FString(TEXT("Iron Plate")));
    TestEqual(TEXT("Height cap"), Request.MaxHeightMeters.Get(0), 120);
    TestEqual(TEXT("Belt tier"), Request.BeltTier.Get(0), 1);
    TestTrue(TEXT("No foundations"), Request.bNoFoundations);

    TestFalse(TEXT("Reject duplicate material options"),
              ParseProductionRequest(TEXT("build IronPlate=60, minMaterials, minMaterials IronPlate"), Request, Error));
    return true;
}

#endif
