#include "ProductionPlan.h"
#include "BuildableCache.h"
#include "Buildables/FGBuildableGeneratorFuel.h"
#include "Buildables/FGBuildableManufacturer.h"
#include "Buildables/FGBuildableManufacturerVariablePower.h"
#include "FGRecipe.h"
#include "FGRecipeManager.h"
#include "FGResourceSinkSubsystem.h"
#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"
#include "Resources/FGResourceDescriptor.h"

namespace
{
    constexpr double Epsilon = 0.00001;
    constexpr auto RecycledPlastic = TEXT("Recipe_Alternate_Plastic_1_C");
    constexpr auto RecycledRubber = TEXT("Recipe_Alternate_RecycledRubber_C");
    constexpr int32 RecyclingStartupBatches = 10;

    struct FPresetRecipe
    {
        bool FProductionRequest::*Enabled;
        const TCHAR* Id;
    };

    // Process enabled presets from lowest to highest priority. The game recipe supplies the product ID.
    constexpr FPresetRecipe RecipePresets[] = {
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_Screw_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_IngotSteel_1_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_SloppyAlumina_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_PureAluminumIngot_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_HeatSink_1_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_CoolingDevice_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_ClassicBattery_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_RocketFuel_Nitro_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_CoatedIronCanister_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_ModularFrameHeavy_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_HeatFusedFrame_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_HeavyOilResidue_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_DilutedFuel_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_TurboBlendFuel_C")},
        {&FProductionRequest::bRecommendedAlts, RecycledPlastic},
        {&FProductionRequest::bRecommendedAlts, RecycledRubber},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_EncasedIndustrialBeam_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_CircuitBoard_2_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_AILimiter_Plastic_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_CrystalOscillator_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_Computer_2_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_SuperStateComputer_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_UraniumCell_1_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_ElectromagneticControlRod_1_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_NuclearFuelRod_1_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_InstantPlutoniumCell_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_PlutoniumFuelUnit_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_Diamond_Turbo_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_DarkMatter_Trap_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_ElectricMotor_C")},
        {&FProductionRequest::bRecommendedAlts, TEXT("Recipe_Alternate_TurboMotor_1_C")},
        {&FProductionRequest::bPureAlts, TEXT("Recipe_Alternate_PureIronIngot_C")},
        {&FProductionRequest::bPureAlts, TEXT("Recipe_Alternate_PureCopperIngot_C")},
        {&FProductionRequest::bPureAlts, TEXT("Recipe_Alternate_SteamedCopperSheet_C")},
        {&FProductionRequest::bPureAlts, TEXT("Recipe_Alternate_WetConcrete_C")},
        {&FProductionRequest::bPureAlts, TEXT("Recipe_Alternate_PureQuartzCrystal_C")},
        {&FProductionRequest::bPureAlts, TEXT("Recipe_Alternate_PureCateriumIngot_C")},
        {&FProductionRequest::bComplexAlts, TEXT("Recipe_Alternate_ReinforcedIronPlate_2_C")},
        {&FProductionRequest::bComplexAlts, TEXT("Recipe_Alternate_Wire_1_C")},
        {&FProductionRequest::bComplexAlts, TEXT("Recipe_Alternate_Quickwire_C")},
        {&FProductionRequest::bComplexAlts, TEXT("Recipe_Alternate_CoatedIronPlate_C")},
        {&FProductionRequest::bComplexAlts, TEXT("Recipe_Alternate_CoatedCable_C")},
        {&FProductionRequest::bComplexAlts, TEXT("Recipe_Alternate_ElectroAluminumScrap_C")},
        {&FProductionRequest::bComplexAlts, TEXT("Recipe_Alternate_AlcladCasing_C")},
        {&FProductionRequest::bComplexAlts, TEXT("Recipe_Alternate_CopperRotor_C")}
    };

    FString Normalize(FString Value, const TCHAR* Prefix, bool bClassName)
    {
        if (bClassName)
        {
            Value.RemoveFromStart(Prefix);
            Value.RemoveFromEnd(TEXT("_C"));
        }
        FString Result;
        for (TCHAR Character : Value)
            if (FChar::IsAlnum(Character) || Character >= 128)
                Result.AppendChar(FChar::ToLower(Character));
        return Result;
    }

    bool Resolve(const TMap<FString, TArray<FString>>& Aliases, const FString& Input, const TCHAR* Kind,
                 const TCHAR* Prefix, FString& Out, FString& Error)
    {
        const TArray<FString>* Values = Aliases.Find(Normalize(Input, Prefix, true));
        if (!Values || Values->Num() != 1)
        {
            Error = FString::Printf(TEXT("%s '%s': %s"), Kind, *Input,
                                    Values ? *FString::Join(*Values, TEXT(", ")) : TEXT("unknown or unavailable"));
            return false;
        }
        Out = (*Values)[0];
        return true;
    }

    bool PositiveRate(const FString& Text, double& Value)
    {
        return LexTryParseString(Value, *Text) && FMath::IsFinite(Value) && Value > 0.0;
    }

    bool IsFluid(TSubclassOf<UFGItemDescriptor> Item)
    {
        const EResourceForm Form = UFGItemDescriptor::GetForm(Item);
        return Form == EResourceForm::RF_LIQUID || Form == EResourceForm::RF_GAS;
    }

    bool IsAlternateRecipe(TSubclassOf<UFGRecipe> Recipe)
    {
        return Recipe && (Recipe->GetName().StartsWith(TEXT("Recipe_Alternate_")) ||
                          Recipe->GetName() == TEXT("Recipe_PureAluminumIngot_C") ||
                          Recipe->GetPathName().Contains(TEXT("/AlternateRecipes/")));
    }

    double RateOf(const TArray<FProductionAmount>& Rates, const FString& Item)
    {
        double Value = 0;
        for (const FProductionAmount& Rate : Rates)
            if (Rate.Item == Item)
                Value += Rate.PerMinute;
        return Value;
    }

    bool Reusable(const FProductionRecipe& Recipe, const FString& Item, const FProductionRequest& Request)
    {
        return !Request.ExportByproducts.Contains(Item) || Recipe.Outputs[0].Item == Item;
    }

    void ApplyRates(TMap<FString, double>& Map, const TArray<FProductionAmount>& Rates, double Factor)
    {
        for (const FProductionAmount& Rate : Rates)
            Map.FindOrAdd(Rate.Item) += Rate.PerMinute * Factor;
    }
}

bool ParseProductionRequest(const FString& Command, FProductionRequest& Out, FString& Error)
{
    Out = {};
    const int32 Split = Command.Find(TEXT(" "));
    if (Split < 0)
    {
        Error = TEXT("Specify a product and rate, e.g. plan IronPlate=20");
        return false;
    }
    Out.bPreview = Command.Left(Split).Equals(TEXT("plan"), ESearchCase::IgnoreCase);
    TArray<FString> Groups;
    Command.Mid(Split + 1).ParseIntoArray(Groups, TEXT(","), true);
    bool bHeightSet = false;
    bool bVertical = false;
    for (FString Group : Groups)
    {
        Group.TrimStartAndEndInline();
        FString Key;
        FString Value;
        TArray<FString> Parts;
        Group.ParseIntoArrayWS(Parts);
        if (!Parts.IsEmpty() && Parts[0].Equals(TEXT("maxFootprint"), ESearchCase::IgnoreCase))
        {
            if (!ParseMaxFootprint(Parts, Out.MaxFootprintMeters, Error))
                return false;
            continue;
        }
        if (!Parts.IsEmpty() && Parts[0].Equals(TEXT("portSide"), ESearchCase::IgnoreCase))
        {
            if (!ParsePortSide(Parts, Out.PortSide, Error))
                return false;
            continue;
        }
        bool* Setting = nullptr;
        if (Group.Equals(TEXT("supermarket"), ESearchCase::IgnoreCase))
            Setting = &Out.bSupermarket;
        else if (Group.Equals(TEXT("compact"), ESearchCase::IgnoreCase))
            Setting = &Out.bCompact;
        else if (Group.Equals(TEXT("vertical"), ESearchCase::IgnoreCase))
            Setting = &bVertical;
        else if (Group.Equals(TEXT("noFoundations"), ESearchCase::IgnoreCase))
            Setting = &Out.bNoFoundations;
        else if (Group.Equals(TEXT("noSigns"), ESearchCase::IgnoreCase))
            Setting = &Out.bNoSigns;
        else if (Group.Equals(TEXT("noValves"), ESearchCase::IgnoreCase))
            Setting = &Out.bNoValves;
        else if (Group.Equals(TEXT("burnFuel"), ESearchCase::IgnoreCase))
            Setting = &Out.bBurnFuel;
        else if (Group.Equals(TEXT("burnResidualFuel"), ESearchCase::IgnoreCase))
            Setting = &Out.bBurnResidualFuel;
        else if (Group.Equals(TEXT("allowLockedRecipes"), ESearchCase::IgnoreCase))
            Setting = &Out.bAllowLockedRecipes;
        else if (Group.Equals(TEXT("recommendedAlts"), ESearchCase::IgnoreCase))
            Setting = &Out.bRecommendedAlts;
        else if (Group.Equals(TEXT("pureAlts"), ESearchCase::IgnoreCase))
            Setting = &Out.bPureAlts;
        else if (Group.Equals(TEXT("complexAlts"), ESearchCase::IgnoreCase))
            Setting = &Out.bComplexAlts;
        if (Setting)
        {
            if (*Setting)
            {
                Error = FString::Printf(TEXT("Duplicate setting: %s"), *Group);
                return false;
            }
            *Setting = true;
        }
        else if (!Parts.IsEmpty() && Parts[0].Equals(TEXT("storage"), ESearchCase::IgnoreCase))
        {
            if (Out.Storage || Parts.Num() != 2)
            {
                Error = TEXT("Specify storage standard or storage industrial once.");
                return false;
            }
            if (Parts[1].Equals(TEXT("standard"), ESearchCase::IgnoreCase))
                Out.Storage = EBuildable::StorageStandard;
            else if (Parts[1].Equals(TEXT("industrial"), ESearchCase::IgnoreCase))
                Out.Storage = EBuildable::StorageIndustrial;
            else
            {
                Error = TEXT("Use storage standard or storage industrial.");
                return false;
            }
        }
        else if (Group.RemoveFromStart(TEXT("supply "), ESearchCase::IgnoreCase))
        {
            double Rate;
            Group.Split(TEXT("="), &Key, &Value);
            Key.TrimStartAndEndInline();
            Value.TrimStartAndEndInline();
            if (Key.IsEmpty() || Out.Supplies.Contains(Key) || !PositiveRate(Value, Rate))
            {
                Error = TEXT("Specify each supplied material once with a positive rate, e.g. supply OreIron=270.");
                return false;
            }
            Out.Supplies.Add(Key, Rate);
        }
        else if (Group.RemoveFromStart(TEXT("import "), ESearchCase::IgnoreCase))
        {
            Out.Imports.Add(Group.TrimStartAndEnd());
        }
        else if (Group.RemoveFromStart(TEXT("export "), ESearchCase::IgnoreCase))
        {
            Out.ExportByproducts.Add(Group.TrimStartAndEnd());
        }
        else if (Group.RemoveFromStart(TEXT("sink "), ESearchCase::IgnoreCase))
        {
            Group.TrimStartAndEndInline();
            if (Group.Equals(TEXT("HeavyOilResidue as PetroleumCoke"), ESearchCase::IgnoreCase))
            {
                if (Out.bSinkResidueAsCoke)
                {
                    Error = TEXT("Specify sink HeavyOilResidue as PetroleumCoke once.");
                    return false;
                }
                Out.bSinkResidueAsCoke = true;
            }
            else if (Group.Contains(TEXT(" as ")) || Group.IsEmpty() || Out.SinkByproducts.Contains(Group))
            {
                Error = TEXT("Use sink Item once per material or sink HeavyOilResidue as PetroleumCoke.");
                return false;
            }
            else
                Out.SinkByproducts.Add(Group);
        }
        else if (Group.Equals(TEXT("minMaterials"), ESearchCase::IgnoreCase) ||
                 Group.StartsWith(TEXT("minMaterials "), ESearchCase::IgnoreCase))
        {
            if (Out.MinMaterialsItem.IsSet())
            {
                Error = TEXT("Set minMaterials only once");
                return false;
            }
            FString Item;
            Group.Split(TEXT(" "), nullptr, &Item);
            Out.MinMaterialsItem = Item.TrimStartAndEnd();
        }
        else if (Group.RemoveFromStart(TEXT("maxHeight "), ESearchCase::IgnoreCase))
        {
            int32 Height = 0;
            if (Out.MaxHeightMeters.IsSet() || !LexTryParseString(Height, *Group.TrimStartAndEnd()) || Height <= 0)
            {
                Error = TEXT("Set maxHeight once, as a positive whole number of metres");
                return false;
            }
            Out.MaxHeightMeters = Height;
        }
        else if (Group.StartsWith(TEXT("floorHeight ")) || Group.StartsWith(TEXT("beltTier ")))
        {
            Group.Split(TEXT(" "), &Key, &Value);
            int32 Number = 0;
            const bool bHeight = Key.Equals(TEXT("floorHeight"), ESearchCase::IgnoreCase);
            if (!LexTryParseString(Number, *Value.TrimStartAndEnd()) ||
                (bHeight ? Number < 16 || Number > 64 || bHeightSet : Number < 1 || Number > 6 || Out.BeltTier.IsSet()))
            {
                Error = TEXT("Set floorHeight once (16-64 metres) and beltTier once (1-6)");
                return false;
            }
            if (bHeight)
            {
                Out.FloorHeight = Number;
                bHeightSet = true;
            }
            else
                Out.BeltTier = Number;
        }
        else
        {
            const bool bRecipe = Group.RemoveFromStart(TEXT("recipe "), ESearchCase::IgnoreCase);
            const bool bFloor = Group.RemoveFromStart(TEXT("floor "), ESearchCase::IgnoreCase);
            Group.Split(TEXT("="), &Key, &Value);
            Key.TrimStartAndEndInline();
            Value.TrimStartAndEndInline();
            if (Key.IsEmpty() || Value.IsEmpty())
            {
                Error = FString::Printf(TEXT("Expected name=value in '%s'"), *Group);
                return false;
            }
            if (bRecipe && !Out.RecipeChoices.Contains(Key))
                Out.RecipeChoices.Add(Key, Value);
            else if (bFloor && !Out.Floors.Contains(Key))
            {
                int32 Floor = 0;
                if (!LexTryParseString(Floor, *Value) || Floor < 1 || Floor > 8)
                {
                    Error = TEXT("Floor must be 1-8");
                    return false;
                }
                Out.Floors.Add(Key, Floor);
            }
            else
            {
                double Rate;
                if (bFloor || bRecipe || Out.Targets.Contains(Key) || !PositiveRate(Value, Rate))
                {
                    Error = FString::Printf(TEXT("Duplicate setting or invalid rate: %s"), *Group);
                    return false;
                }
                Out.Targets.Add(Key, Rate);
            }
        }
    }
    if (bVertical && !Out.MaxHeightMeters.IsSet())
        Out.MaxHeightMeters = 120;
    if (!bVertical && Out.MaxHeightMeters.IsSet())
    {
        Error = TEXT("maxHeight requires vertical");
        return false;
    }
    if (Out.bBurnFuel && Out.bBurnResidualFuel)
    {
        Error = TEXT("Choose either burnFuel or burnResidualFuel.");
        return false;
    }
    if (!Out.bSupermarket && (Out.Storage || !Out.Supplies.IsEmpty()))
    {
        Error = TEXT("storage and supply require supermarket.");
        return false;
    }
    if (Out.bSupermarket && (Out.bBurnFuel || Out.bBurnResidualFuel))
    {
        Error = TEXT("Use export for unused liquid fuel or residue in a supermarket.");
        return false;
    }
    if (!Out.Targets.IsEmpty())
        return true;
    Error = TEXT("Specify at least one product and rate");
    return false;
}

bool SolveProduction(const TArray<FProductionRecipe>& Recipes, const TSet<FString>& RawResources,
                     const FProductionRequest& Request, TArray<FProductionOrder>& Orders,
                     TMap<FString, double>& Imports, TMap<FString, double>& Exports, FString& Error)
{
    Orders.Reset();
    Imports.Reset();
    Exports.Reset();
    TMap<FString, int32> Defaults;
    TMap<FString, int32> RecipeIds;
    for (int32 Index = 0; Index < Recipes.Num(); ++Index)
    {
        const FProductionRecipe& Recipe = Recipes[Index];
        if (Recipe.Outputs.IsEmpty())
            continue;
        RecipeIds.Add(Recipe.Id, Index);
        if (Recipe.bExplicitOnly)
            continue;
        const FString& Product = Recipe.Outputs[0].Item;
        const int32* Prior = Defaults.Find(Product);
        if (!Prior || (Recipes[*Prior].bAlternate && !Recipe.bAlternate))
            Defaults.Add(Product, Index);
    }
    auto Choices = Request.PresetRecipeChoices;
    Choices.Append(Request.RecipeChoices);
    for (const auto& Choice : Choices)
    {
        const int32* Index = RecipeIds.Find(Choice.Value);
        if (!Index || RateOf(Recipes[*Index].Outputs, Choice.Key) <= Epsilon || Request.Imports.Contains(Choice.Key) ||
            !Reusable(Recipes[*Index], Choice.Key, Request))
        {
            Error = FString::Printf(TEXT("Recipe %s cannot supply %s"), *Choice.Value, *Choice.Key);
            return false;
        }
        Defaults.Add(Choice.Key, *Index);
    }

    TSet<FString> Visited;
    TSet<FString> Unresolved;
    TArray<int32> OrderedRecipes;
    TMap<int32, TArray<FString>> AssignedProducts;
    TFunction<void(const FString&)> AddProduct = [&](const FString& Item)
    {
        if (Visited.Contains(Item))
            return;
        Visited.Add(Item);
        if (Request.Imports.Contains(Item) || (RawResources.Contains(Item) && !Choices.Contains(Item)))
            return;
        const int32* RecipeIndex = Defaults.Find(Item);
        if (!RecipeIndex)
        {
            Unresolved.Add(Item);
            return;
        }
        const int32 Index = *RecipeIndex;
        const bool bFirst = !AssignedProducts.Contains(Index);
        AssignedProducts.FindOrAdd(Index).Add(Item);
        if (!bFirst)
            return;
        for (const FProductionAmount& Input : Recipes[Index].Inputs)
            AddProduct(Input.Item);
        OrderedRecipes.Add(Index);
    };
    TArray<FString> TargetNames;
    Request.Targets.GetKeys(TargetNames);
    TargetNames.Sort();
    for (const FString& Item : TargetNames)
        AddProduct(Item);

    // Update net demand in place. A byproduct can reduce the rate of a recipe already visited,
    // so iterate until all rate changes are below the rounding threshold.
    TArray<double> Potentials;
    Potentials.SetNumZeroed(Recipes.Num());
    TMap<FString, double> Balance = Request.Targets;
    TMap<int32, double> RateScale;
    for (const int32 Index : OrderedRecipes)
    {
        double Scale = 1.0;
        for (const auto* Amounts : {&Recipes[Index].Inputs, &Recipes[Index].Outputs})
            for (const auto& Amount : *Amounts)
                Scale = FMath::Max(Scale, Amount.PerMinute);
        RateScale.Add(Index, Scale);
    }
    bool bConverged = false;
    for (int32 Iteration = 0; Iteration < 512; ++Iteration)
    {
        double Change = 0;
        for (const int32 Index : OrderedRecipes)
        {
            const FProductionRecipe& Recipe = Recipes[Index];
            const double Previous = Potentials[Index];
            double Desired = 0;
            for (const FString& Item : AssignedProducts.FindChecked(Index))
            {
                const double Output = RateOf(Recipe.Outputs, Item);
                Desired = FMath::Max(Desired, (Balance.FindRef(Item) +
                    (Reusable(Recipe, Item, Request) ? Output * Previous : 0.0)) / Output);
            }
            const double Delta = Desired - Previous;
            if (!FMath::IsFinite(Desired) || Desired > 1000000.0)
            {
                Error = FString::Printf(TEXT("Required rate diverges for %s"), *Recipe.Id);
                return false;
            }
            Potentials[Index] = Desired;
            Change = FMath::Max(Change, FMath::Abs(Delta) * RateScale.FindChecked(Index));
            ApplyRates(Balance, Recipe.Inputs, Delta);
            for (const FProductionAmount& Product : Recipe.Outputs)
                if (Reusable(Recipe, Product.Item, Request))
                    Balance.FindOrAdd(Product.Item) -= Product.PerMinute * Delta;
        }
        if (Change < Epsilon)
        {
            bConverged = true;
            break;
        }
    }
    if (!bConverged)
    {
        Error = TEXT("Material balance did not converge. Supply an intermediate or select a different recipe.");
        return false;
    }
    for (const FString& Item : Unresolved)
    {
        if (Balance.FindRef(Item) > Epsilon)
        {
            Error = FString::Printf(TEXT("No unlocked recipe for %s. Unlock it or specify import %s."), *Item, *Item);
            return false;
        }
    }
    for (const auto& Entry : Balance)
    {
        if (Entry.Value > Epsilon)
        {
            if (!RawResources.Contains(Entry.Key) && !Request.Imports.Contains(Entry.Key))
            {
                Error = FString::Printf(TEXT("Unmet demand for %s"), *Entry.Key);
                return false;
            }
            Imports.Add(Entry.Key, Entry.Value);
        }
        const double Export = Request.Targets.FindRef(Entry.Key) - FMath::Min(0.0, Entry.Value);
        if (Export > Epsilon)
            Exports.Add(Entry.Key, Export);
    }

    // A steady-state solution can still require a material that none of its machines can produce first.
    TMap<int32, FString> StartupItems;
    const int32* PlasticRecipe = RecipeIds.Find(RecycledPlastic);
    const int32* RubberRecipe = RecipeIds.Find(RecycledRubber);
    if (PlasticRecipe && RubberRecipe && Potentials[*PlasticRecipe] > Epsilon && Potentials[*RubberRecipe] > Epsilon)
    {
        const FString& Plastic = Recipes[*PlasticRecipe].Outputs[0].Item;
        const FString& Rubber = Recipes[*RubberRecipe].Outputs[0].Item;
        if (RateOf(Recipes[*PlasticRecipe].Inputs, Rubber) > Epsilon &&
            RateOf(Recipes[*RubberRecipe].Inputs, Plastic) > Epsilon &&
            Reusable(Recipes[*PlasticRecipe], Plastic, Request) && Reusable(Recipes[*RubberRecipe], Rubber, Request))
        {
            StartupItems.Add(*PlasticRecipe, Rubber);
            StartupItems.Add(*RubberRecipe, Plastic);
        }
    }
    TSet<FString> StartedItems;
    for (const auto& Import : Imports)
        StartedItems.Add(Import.Key);
    TSet<int32> StartedRecipes;
    bool bStartedAnother;
    do
    {
        bStartedAnother = false;
        for (const int32 Index : OrderedRecipes)
        {
            const FProductionRecipe& Recipe = Recipes[Index];
            const FString* StartupItem = StartupItems.Find(Index);
            if (Potentials[Index] <= Epsilon || StartedRecipes.Contains(Index) ||
                Recipe.Inputs.ContainsByPredicate([&](const auto& Input)
                {
                    return !StartedItems.Contains(Input.Item) && (!StartupItem || Input.Item != *StartupItem);
                }))
                continue;
            StartedRecipes.Add(Index);
            for (const auto& Output : Recipe.Outputs)
                if (Reusable(Recipe, Output.Item, Request))
                    StartedItems.Add(Output.Item);
            bStartedAnother = true;
        }
    } while (bStartedAnother);
    for (const int32 Index : OrderedRecipes)
    {
        if (Potentials[Index] > Epsilon && !StartedRecipes.Contains(Index))
        {
            Error = FString::Printf(TEXT("No cold-start supply for %s. Add an external input or choose another recipe."),
                                    *Recipes[Index].Id);
            return false;
        }
    }

    TMap<FString, int32> Stages;
    for (const int32 Index : OrderedRecipes)
    {
        if (Potentials[Index] <= Epsilon)
            continue;
        const FProductionRecipe& Recipe = Recipes[Index];
        int32 Stage = 0;
        for (const FProductionAmount& Input : Recipe.Inputs)
            if (const int32* Prior = Stages.Find(Input.Item))
                Stage = FMath::Max(Stage, *Prior + 1);
        for (const FProductionAmount& Output : Recipe.Outputs)
        {
            Stages.FindOrAdd(Output.Item) = Stage;
            if (!Reusable(Recipe, Output.Item, Request))
                Exports.FindOrAdd(Output.Item) += Output.PerMinute * Potentials[Index];
        }
        const int32* FixedFloor = Request.Floors.Find(Recipe.Id);
        Orders.Add({Index, Potentials[Index], FixedFloor ? *FixedFloor : FMath::Min(8, 1 + Stage / 2),
                    INDEX_NONE, StartupItems.FindRef(Index)});
    }
    if (Orders.IsEmpty())
    {
        Error = TEXT("This plan contains no production machines");
        return false;
    }
    return true;
}

bool BuildProductionPlan(UWorld* World, UBuildableCache* Cache, FProductionRequest Request,
                         int32 BeltTier, int32 PipeTier, FFactoryCommand& Command, FProductionPlan& Plan, FString& Error)
{
    const AFGRecipeManager* Manager = AFGRecipeManager::Get(World);
    if (!Manager)
    {
        Error = TEXT("Recipe manager unavailable");
        return false;
    }

    const EBuildable SupportedMachines[] = {
        EBuildable::Smelter, EBuildable::Constructor, EBuildable::Assembler, EBuildable::Foundry,
        EBuildable::Manufacturer, EBuildable::OilRefinery, EBuildable::Blender, EBuildable::Converter,
        EBuildable::ParticleAccelerator, EBuildable::QuantumEncoder, EBuildable::Packager
    };
    TMap<UClass*, EBuildable> MachineTypes;
    for (const EBuildable Type : SupportedMachines)
        if (const TSubclassOf<AFGBuildableManufacturer> Machine = Cache->GetBuildableClass<AFGBuildableManufacturer>(Type))
            MachineTypes.Add(Machine.Get(), Type);

    TMap<FString, TArray<FString>> ItemAliases;
    TMap<FString, TArray<FString>> RecipeAliases;
    TSet<FString> RawResources;
    const auto AddItem = [&](TSubclassOf<UFGItemDescriptor> Item)
    {
        if (!Item || Plan.Items.Contains(Item->GetName()))
            return;
        const FString Id = Item->GetName();
        Plan.Items.Add(Id, Item);
        ItemAliases.FindOrAdd(Normalize(Id, TEXT("Desc_"), true)).AddUnique(Id);
        ItemAliases.FindOrAdd(Normalize(UFGItemDescriptor::GetItemName(Item).ToString(), TEXT(""), false)).AddUnique(Id);
        if (Item->IsChildOf(UFGResourceDescriptor::StaticClass()) || Item->GetPathName().Contains(TEXT("/RawResources/")))
            RawResources.Add(Id);
    };
    for (const auto& Item : Manager->GetAllItemDescriptors())
        AddItem(Item);

    const auto& Available = Manager->GetAllAvailableRecipes();
    auto Candidates = Available;
    TArray<FString> PresetRecipes;
    for (const FPresetRecipe& Preset : RecipePresets)
        if (Request.*Preset.Enabled)
            PresetRecipes.Emplace(Preset.Id);
    TSet<TSubclassOf<UFGRecipe>> ExplicitOnly;
    if (Request.bAllowLockedRecipes && (!Request.RecipeChoices.IsEmpty() || !PresetRecipes.IsEmpty()))
    {
        TSet<FString> Selectors;
        for (const FString& Recipe : PresetRecipes)
            Selectors.Add(Normalize(Recipe, TEXT("Recipe_"), true));
        for (const auto& Choice : Request.RecipeChoices)
            Selectors.Add(Normalize(Choice.Value, TEXT("Recipe_"), true));
        for (const auto& Class : Manager->GetAllRecipes())
        {
            if (!Class || Available.Contains(Class))
                continue;
            if (Selectors.Contains(Normalize(Class->GetName(), TEXT("Recipe_"), true)) ||
                Selectors.Contains(Normalize(Class.GetDefaultObject()->GetDisplayName().ToString(), TEXT(""), false)))
            {
                Candidates.AddUnique(Class);
                ExplicitOnly.Add(Class);
            }
        }
    }
    Candidates.Sort([](const auto& A, const auto& B) { return GetNameSafe(A.Get()) < GetNameSafe(B.Get()); });
    TArray<FProductionRecipe> Recipes;
    TArray<TSubclassOf<UFGRecipe>> Classes;
    for (const auto& Class : Candidates)
    {
        if (!Class)
            continue;
        const UFGRecipe* Recipe = Class.GetDefaultObject();
        const double Duration = Recipe->GetManufacturingDuration();
        if (Duration <= 0 || Recipe->GetProducts().IsEmpty())
            continue;
        TArray<TSubclassOf<UObject>> Producers;
        Recipe->GetProducedIn(Producers);
        const EBuildable* Machine = nullptr;
        for (const auto& Producer : Producers)
        {
            Machine = MachineTypes.Find(Producer.Get());
            if (Machine)
                break;
        }
        if (!Machine)
            continue;

        FProductionRecipe Entry{Class->GetName(), *Machine};
        Entry.bAlternate = IsAlternateRecipe(Class) || Entry.Id.Contains(TEXT("Residual")) ||
                           Entry.Id.Contains(TEXT("Recycled"));
        Entry.bExplicitOnly = ExplicitOnly.Contains(Class);
        const auto CopyAmounts = [&](const TArray<FItemAmount>& Source, TArray<FProductionAmount>& Destination)
        {
            for (const FItemAmount& Amount : Source)
            {
                if (!Amount.ItemClass || Amount.Amount <= 0)
                    continue;
                AddItem(Amount.ItemClass);
                const double Unit = IsFluid(Amount.ItemClass) ? 1000.0 : 1.0;
                Destination.Add({Amount.ItemClass->GetName(), 60.0 * Amount.Amount / Duration / Unit});
            }
        };
        CopyAmounts(Recipe->GetIngredients(), Entry.Inputs);
        CopyAmounts(Recipe->GetProducts(), Entry.Outputs);
        if (Entry.Outputs.IsEmpty())
            continue;
        RecipeAliases.FindOrAdd(Normalize(Entry.Id, TEXT("Recipe_"), true)).AddUnique(Entry.Id);
        RecipeAliases.FindOrAdd(Normalize(Recipe->GetDisplayName().ToString(), TEXT(""), false)).AddUnique(Entry.Id);
        Recipes.Add(MoveTemp(Entry));
        Classes.Add(Class);
    }

    Plan.bMinimizeMaterials = Request.MinMaterialsItem.IsSet();
    if (Plan.bMinimizeMaterials && !Request.MinMaterialsItem->IsEmpty())
    {
        FString Item;
        if (!Resolve(ItemAliases, Request.MinMaterialsItem.GetValue(), TEXT("Construction material"), TEXT("Desc_"), Item, Error))
            return false;
        Plan.PreferredMaterial = Plan.Items.FindChecked(Item);
    }

    FProductionRequest Resolved;
    for (const auto& Target : Request.Targets)
    {
        FString Item;
        if (!Resolve(ItemAliases, Target.Key, TEXT("Item"), TEXT("Desc_"), Item, Error))
            return false;
        Resolved.Targets.FindOrAdd(Item) += Target.Value;
    }
    const auto ResolveItems = [&](const TSet<FString>& Source, TSet<FString>& Destination)
    {
        for (const FString& Name : Source)
        {
            FString Item;
            if (!Resolve(ItemAliases, Name, TEXT("Item"), TEXT("Desc_"), Item, Error))
                return false;
            Destination.Add(Item);
        }
        return true;
    };
    if (!ResolveItems(Request.Imports, Resolved.Imports) ||
        !ResolveItems(Request.ExportByproducts, Resolved.ExportByproducts))
        return false;
    if (!ResolveItems(Request.SinkByproducts, Resolved.SinkByproducts))
        return false;
    const FString Residue = TEXT("Desc_HeavyOilResidue_C");
    const FString Coke = TEXT("Desc_PetroleumCoke_C");
    if (Request.bSinkResidueAsCoke && (Request.bBurnResidualFuel || Resolved.ExportByproducts.Contains(Residue) ||
                                       Resolved.ExportByproducts.Contains(Coke)))
    {
        Error = TEXT("Choose a single treatment for surplus heavy oil residue and its coke: sink, export, or burnResidualFuel.");
        return false;
    }
    auto* SinkSubsystem = AFGResourceSinkSubsystem::Get(World);
    for (const FString& Item : Resolved.SinkByproducts)
    {
        const auto Descriptor = Plan.Items.FindChecked(Item);
        if (Resolved.ExportByproducts.Contains(Item) || UFGItemDescriptor::GetForm(Descriptor) != EResourceForm::RF_SOLID ||
            !SinkSubsystem || SinkSubsystem->GetResourceSinkPointsForItem(Descriptor) <= 0)
        {
            Error = FString::Printf(TEXT("Cannot sink %s. Select a sinkable solid without an explicit export, or convert heavy oil residue to coke."), *Item);
            return false;
        }
    }
    const FString Fuel = TEXT("Desc_LiquidFuel_C");
    if (Request.bBurnFuel && (Resolved.Imports.Contains(Fuel) || Resolved.ExportByproducts.Contains(Fuel)))
    {
        Error = TEXT("burnFuel requires fuel produced inside the blueprint. Remove its import or export.");
        return false;
    }
    for (const FString& Id : PresetRecipes)
    {
        const auto* Recipe = Recipes.FindByPredicate([&](const FProductionRecipe& Entry) { return Entry.Id == Id; });
        if (Recipe && !Resolved.Imports.Contains(Recipe->Outputs[0].Item))
            Resolved.PresetRecipeChoices.Add(Recipe->Outputs[0].Item, Id);
    }
    for (const auto& Choice : Request.RecipeChoices)
    {
        FString Item;
        FString Recipe;
        if (!Resolve(ItemAliases, Choice.Key, TEXT("Item"), TEXT("Desc_"), Item, Error) ||
            !Resolve(RecipeAliases, Choice.Value, TEXT("Recipe"), TEXT("Recipe_"), Recipe, Error))
            return false;
        Resolved.RecipeChoices.Add(Item, Recipe);
    }
    for (const auto& Floor : Request.Floors)
    {
        FString Recipe;
        if (!Resolve(RecipeAliases, Floor.Key, TEXT("Recipe"), TEXT("Recipe_"), Recipe, Error))
            return false;
        Resolved.Floors.Add(Recipe, Floor.Value);
    }

    TArray<FString> TargetIds;
    Resolved.Targets.GetKeys(TargetIds);
    TargetIds.Sort();

    TArray<FProductionOrder> Orders;
    const auto RouteDiscardedProducts = [&](const FProductionRequest& LineRequest, TArray<FProductionOrder>& LineOrders,
                                             TMap<FString, double>& Outputs, int32 Line)
    {
        const auto TakeSurplus = [&](const FString& Item)
        {
            const double Surplus = Outputs.FindRef(Item) - LineRequest.Targets.FindRef(Item);
            if (Surplus > Epsilon)
            {
                const double Kept = Outputs.FindChecked(Item) - Surplus;
                if (Kept > Epsilon)
                    Outputs.FindChecked(Item) = Kept;
                else
                    Outputs.Remove(Item);
            }
            return FMath::Max(0.0, Surplus);
        };
        double CokeRate = 0;
        if (Request.bSinkResidueAsCoke)
        {
            const double ResidueRate = TakeSurplus(Residue);
            if (ResidueRate > Epsilon)
            {
                const int32 Index = Recipes.IndexOfByPredicate([&](const FProductionRecipe& Recipe)
                {
                    return Recipe.Id == TEXT("Recipe_PetroleumCoke_C") && RateOf(Recipe.Inputs, Residue) > Epsilon &&
                        RateOf(Recipe.Outputs, Coke) > Epsilon;
                });
                if (Index == INDEX_NONE)
                {
                    Error = TEXT("Unlock Petroleum Coke to sink surplus heavy oil residue.");
                    return false;
                }
                const auto& Recipe = Recipes[Index];
                const double Potential = ResidueRate / RateOf(Recipe.Inputs, Residue);
                const int32* Floor = Resolved.Floors.Find(Recipe.Id);
                LineOrders.Add({Index, Potential, Floor ? *Floor : 1, Line});
                Plan.ResidueToCoke += ResidueRate;
                CokeRate = Potential * RateOf(Recipe.Outputs, Coke);
            }
        }
        auto Materials = Resolved.SinkByproducts.Array();
        if (CokeRate > Epsilon)
            Materials.AddUnique(Coke);
        Materials.Sort();
        for (const FString& Item : Materials)
        {
            const double NetSurplus = Resolved.SinkByproducts.Contains(Item) ? TakeSurplus(Item) : 0.0;
            const double Rate = NetSurplus + (Item == Coke ? CokeRate : 0.0);
            if (Rate > Epsilon)
                Plan.SunkByproducts.FindOrAdd(Item) += Rate;
        }
        return true;
    };
    if (Request.bSupermarket)
    {
        Plan.Storage = Request.Storage.Get(EBuildable::StorageIndustrial);
        for (const FString& Id : TargetIds)
        {
            if (IsFluid(Plan.Items.FindChecked(Id)) || Resolved.ExportByproducts.Contains(Id))
            {
                Error = TEXT("Supermarkets store solid products. Package fluid targets and use export for unwanted byproducts.");
                return false;
            }
            FProductionRequest LineRequest = Resolved;
            const double Target = Resolved.Targets.FindChecked(Id);
            LineRequest.Targets.Reset();
            LineRequest.Targets.Add(Id, Target);
            TArray<FProductionOrder> LineOrders;
            TMap<FString, double> Outputs;
            auto& Line = Plan.SupermarketLines.Add_GetRef({Id, Target});
            if (!SolveProduction(Recipes, RawResources, LineRequest, LineOrders, Line.Imports, Outputs, Error))
                return false;
            if (!RouteDiscardedProducts(LineRequest, LineOrders, Outputs, Plan.SupermarketLines.Num() - 1))
                return false;
            for (auto& Order : LineOrders)
            {
                Order.Line = Plan.SupermarketLines.Num() - 1;
                Orders.Add(MoveTemp(Order));
            }
            for (const auto& Import : Line.Imports)
                Plan.Imports.FindOrAdd(Import.Key) += Import.Value;
            for (const auto& Output : Outputs)
            {
                if (Resolved.ExportByproducts.Contains(Output.Key))
                {
                    Line.Exports.Add(Output.Key, Output.Value);
                    Plan.Exports.FindOrAdd(Output.Key) += Output.Value;
                }
                else if (IsFluid(Plan.Items.FindChecked(Output.Key)))
                {
                    Error = FString::Printf(TEXT("Provide a destination for the liquid byproduct %s using export."),
                                           *UFGItemDescriptor::GetItemName(Plan.Items.FindChecked(Output.Key)).ToString());
                    return false;
                }
                else
                    Line.Stock.Add(Output.Key, Output.Value);
            }
        }
        for (const auto& Supply : Request.Supplies)
        {
            FString Item;
            if (!Resolve(ItemAliases, Supply.Key, TEXT("Supplied item"), TEXT("Desc_"), Item, Error))
                return false;
            if (!Plan.Imports.Contains(Item) || Plan.Supplies.Contains(Item))
            {
                Error = FString::Printf(TEXT("The supplied material %s must be imported and specified once."), *Supply.Key);
                return false;
            }
            Plan.Supplies.Add(Item, Supply.Value);
        }
    }
    else if (!SolveProduction(Recipes, RawResources, Resolved, Orders, Plan.Imports, Plan.Exports, Error))
        return false;
    else if (!RouteDiscardedProducts(Resolved, Orders, Plan.Exports, INDEX_NONE))
        return false;

    if (Request.bSinkResidueAsCoke && Plan.ResidueToCoke <= Epsilon)
    {
        Error = TEXT("sink HeavyOilResidue as PetroleumCoke requires surplus heavy oil residue.");
        return false;
    }

    if (Request.bBurnResidualFuel)
    {
        const FString ResidualFuel = TEXT("Recipe_ResidualFuel_C");
        for (const FString& Fluid : {Residue, Fuel})
        {
            if (Resolved.Targets.Contains(Fluid) || Resolved.Imports.Contains(Fluid) ||
                Resolved.ExportByproducts.Contains(Fluid))
            {
                Error = TEXT("burnResidualFuel uses surplus heavy oil residue and fuel inside the blueprint. Remove their targets, imports and exports.");
                return false;
            }
        }
        if (const FString* Choice = Resolved.RecipeChoices.Find(Fuel); Choice && *Choice != ResidualFuel)
        {
            Error = TEXT("burnResidualFuel uses the Residual Fuel recipe.");
            return false;
        }
        Plan.ResidueToBurn = Plan.Exports.FindRef(Residue);
        if (Plan.ResidueToBurn <= Epsilon)
        {
            Error = TEXT("burnResidualFuel requires surplus heavy oil residue from the production line.");
            return false;
        }
        const int32 Index = Recipes.IndexOfByPredicate([&](const FProductionRecipe& Recipe)
        {
            return Recipe.Id == ResidualFuel && Recipe.Inputs.Num() == 1 && Recipe.Inputs[0].Item == Residue &&
                   Recipe.Outputs.Num() == 1 && Recipe.Outputs[0].Item == Fuel;
        });
        if (Index == INDEX_NONE)
        {
            Error = TEXT("Unlock the Residual Fuel recipe to use burnResidualFuel.");
            return false;
        }

        const auto& Recipe = Recipes[Index];
        const double Potential = Plan.ResidueToBurn / Recipe.Inputs[0].PerMinute;
        const int32 Floor = Resolved.Floors.Contains(ResidualFuel) ? Resolved.Floors.FindChecked(ResidualFuel) : 1;
        Orders.Add({Index, Potential, Floor});
        Plan.Exports.Remove(Residue);
        Plan.InternalFuelRate = Potential * Recipe.Outputs[0].PerMinute;
    }

    int32 FuelGeneratorCount = 0;
    if (Request.bBurnFuel || Request.bBurnResidualFuel)
    {
        Plan.InternalFuelRate += Plan.Exports.FindRef(Fuel);
        if (Plan.InternalFuelRate <= Epsilon)
        {
            Error = TEXT("burnFuel requires fuel output from the production line, e.g. build LiquidFuel=40, burnFuel.");
            return false;
        }
        if (!Available.ContainsByPredicate([](const auto& Class)
            { return GetNameSafe(Class.Get()) == TEXT("Recipe_GeneratorFuel_C"); }))
        {
            Error = TEXT("Unlock the Fuel-Powered Generator to burn fuel inside the blueprint.");
            return false;
        }
        const auto Generator = Cache->GetBuildableClass<AFGBuildableGeneratorFuel>(EBuildable::FuelGenerator);
        const double Power = Generator ? Generator.GetDefaultObject()->GetDefaultPowerProductionCapacity() : 0.0;
        const double FuelEnergy = 1000.0 * UFGItemDescriptor::GetEnergyValue(Plan.Items.FindChecked(Fuel));
        if (Power <= Epsilon || FuelEnergy <= Epsilon)
        {
            Error = TEXT("Cannot calculate the fuel generator's consumption.");
            return false;
        }

        Plan.Exports.Remove(Fuel);
        Plan.FuelLimitedPowerMW = Plan.InternalFuelRate * FuelEnergy / 60.0;
        FuelGeneratorCount = FMath::CeilToInt(Plan.FuelLimitedPowerMW / Power - Epsilon);
        FuelGeneratorCount = FMath::Max(1, FuelGeneratorCount);
    }

    for (const FString& Id : TargetIds)
        Plan.RequestedProducts.Add(Id);
    TArray<FString> Labels;
    for (const FString& Id : TargetIds)
    {
        const auto Item = Plan.Items.FindChecked(Id);
        Labels.Add(FString::Printf(TEXT("%s %s%s"), *UFGItemDescriptor::GetItemName(Item).ToString(),
                                   *FString::SanitizeFloat(Resolved.Targets.FindChecked(Id), 0),
                                   IsFluid(Item) ? TEXT(" m3") : TEXT("")));
    }
    Plan.ProductLabel = FString::Join(Labels, TEXT(" - ")) + TEXT(" per min");

    Plan.BeltTier = BeltTier;
    Plan.BeltCapacity = BeltItemsPerMinute(BeltTier);
    Plan.PipeCapacity = PipeTier == 2 ? 600.0 : 300.0;
    Plan.bNoValves = Request.bNoValves;
    Plan.ExportByproducts = MoveTemp(Resolved.ExportByproducts);
    Plan.MaxHeightMeters = Request.MaxHeightMeters;
    Command.FloorHeightMeters = Request.FloorHeight;
    Command.BeltTier = BeltTier;
    Command.bCompact = Request.bCompact;
    Command.PortSide = Request.PortSide;
    Command.MaxFootprintMeters = Request.MaxFootprintMeters;
    Command.bNoFoundations = Request.bNoFoundations;
    Command.bNoSigns = Request.bNoSigns;

    for (const FProductionOrder& Order : Orders)
    {
        const FProductionRecipe& Recipe = Recipes[Order.RecipeIndex];
        const auto Machine = Cache->GetBuildableClass<AFGBuildableManufacturer>(Recipe.Machine);
        const AFGBuildableManufacturer* Defaults = Machine.GetDefaultObject();
        const auto FullLanes = [&](const TArray<FProductionAmount>& Rates)
        {
            double Ratio = 0;
            for (const auto& Rate : Rates)
                Ratio = FMath::Max(Ratio, Rate.PerMinute /
                    (IsFluid(Plan.Items.FindChecked(Rate.Item)) ? Plan.PipeCapacity : Plan.BeltCapacity));
            return Ratio;
        };
        const double LanesAtFullClock = FMath::Max(FullLanes(Recipe.Inputs), FullLanes(Recipe.Outputs));
        const int32 Count = FMath::CeilToInt(Order.Potential * FMath::Max(1.0, LanesAtFullClock) - Epsilon);
        const double Clock = Order.Potential / FMath::Max(Count, 1);
        if (Count < 1 || Clock + Epsilon < Defaults->GetCurrentMinPotential())
        {
            Error = FString::Printf(TEXT("%s cannot run that slowly with the available belt/pipe tier. Increase the target rate or tier."),
                                    *Recipe.Id);
            return false;
        }
        const int32 PerRow = LanesAtFullClock > Epsilon
            ? FMath::Clamp(FMath::FloorToInt(1.0 / (LanesAtFullClock * Clock) + Epsilon), 1, 6) : 6;
        const auto* Variable = Cast<AFGBuildableManufacturerVariablePower>(Defaults);
        const UFGRecipe* RecipeData = Classes[Order.RecipeIndex].GetDefaultObject();
        const double BasePeak = Variable
            ? FMath::Max(Variable->mEstimatedMaximumPowerConsumption,
                         RecipeData->GetPowerConsumptionConstant() + RecipeData->GetPowerConsumptionFactor())
            : Defaults->GetDefaultProducingPowerConsumption();
        Plan.PeakPowerMW += BasePeak * FMath::Pow(Clock, 1.32192809489) * Count;
        for (int32 Remaining = Count; Remaining > 0; Remaining -= PerRow)
        {
            const int32 RowCount = FMath::Min(PerRow, Remaining);
            FFactoryCommandToken& Row = Command.Rows.AddDefaulted_GetRef();
            Row.Count = RowCount;
            Row.MachineType = Recipe.Machine;
            Row.Floor = Order.Floor;
            Row.ClockPercent = Clock * 100;
            FProductionRow& Flow = Plan.Rows.AddDefaulted_GetRef();
            Flow.Recipe = Classes[Order.RecipeIndex];
            Flow.Line = Order.Line;
            if (!Order.StartupItem.IsEmpty())
            {
                const auto Item = Plan.Items.FindChecked(Order.StartupItem);
                // Buffer enough recipe batches for material to cross the belts before the loop can feed itself.
                Flow.StartupStock = FItemAmount(Item,
                    FItemAmount::GetAmountFromItemAmounts(RecipeData->GetIngredients(), Item) * RecyclingStartupBatches);
            }
            Row.bFixedFloor = Resolved.Floors.Contains(Recipe.Id);
            Flow.Inputs = Recipe.Inputs;
            Flow.Outputs = Recipe.Outputs;
            for (auto* Rates : {&Flow.Inputs, &Flow.Outputs})
                for (auto& Rate : *Rates)
                    Rate.PerMinute *= Clock * RowCount;
        }
    }
    for (int32 Remaining = FuelGeneratorCount; Remaining > 0;)
    {
        auto& Row = Command.Rows.AddDefaulted_GetRef();
        Row.Count = FMath::Min(Remaining, 6);
        Row.MachineType = EBuildable::FuelGenerator;
        Row.Floor = 1;
        // A shared trunk is safe at the same height. Bounded layouts can allocate separate feeds to each floor.
        Row.bFixedFloor = !Command.MaxFootprintMeters.IsSet();
        Plan.Rows.AddDefaulted();
        Remaining -= Row.Count;
    }
    if (!Plan.SunkByproducts.IsEmpty())
    {
        const auto SinkClass = Cache->GetBuildableClass<AFGBuildableFactory>(EBuildable::ResourceSink);
        if (!SinkClass || !Available.ContainsByPredicate([](const auto& Class)
            { return GetNameSafe(Class.Get()) == TEXT("Recipe_ResourceSink_C"); }))
        {
            Error = TEXT("Unlock the AWESOME Sink to dispose of surplus items inside the blueprint.");
            return false;
        }
        const double Power = SinkClass.GetDefaultObject()->GetDefaultProducingPowerConsumption();
        TArray<FString> ItemsToSink;
        Plan.SunkByproducts.GetKeys(ItemsToSink);
        ItemsToSink.Sort();
        double Space = 0;
        for (const FString& Item : ItemsToSink)
        {
            for (double Remaining = Plan.SunkByproducts.FindChecked(Item); Remaining > Epsilon;)
            {
                if (Space <= Epsilon)
                {
                    auto& Row = Command.Rows.AddDefaulted_GetRef();
                    Row.Count = 1;
                    Row.MachineType = EBuildable::ResourceSink;
                    Plan.Rows.AddDefaulted_GetRef().bResourceSink = true;
                    Plan.PeakPowerMW += Power;
                    Space = Plan.BeltCapacity;
                }
                const double Rate = FMath::Min(Remaining, Space);
                Plan.Rows.Last().Inputs.Add({Item, Rate});
                Space -= Rate;
                Remaining -= Rate;
            }
        }
    }
    return true;
}

FIntVector SupermarketSplitCounts(int32 Lines)
{
    if (Lines % 3 == 0)
        return FIntVector(Lines / 3);
    return FIntVector(Lines / 2, Lines - Lines / 2, 0);
}

FString DescribeAlternateRecipes(const TSet<TSubclassOf<UFGRecipe>>& Recipes, bool bChinese)
{
    TArray<FString> Names;
    for (const auto& Recipe : Recipes)
    {
        if (!IsAlternateRecipe(Recipe))
            continue;
        FString Name = Recipe.GetDefaultObject()->GetDisplayName().ToString();
        Name.RemoveFromStart(TEXT("替代："));
        Name.RemoveFromStart(TEXT("Alternate:"));
        Names.AddUnique(Name.TrimStartAndEnd());
    }
    if (Names.IsEmpty())
        return {};
    Names.Sort();
    return (bChinese ? TEXT("\n替代配方：") : TEXT("\nAlternate recipes: ")) +
        FString::Join(Names, bChinese ? TEXT("、") : TEXT(", "));
}

FString DescribeProduction(const FFactoryCommand& Command, const FProductionPlan& Plan)
{
    int32 Machines = 0;
    for (const FFactoryCommandToken& Row : Command.Rows)
        Machines += Row.Count;
    TSet<TSubclassOf<UFGRecipe>> Recipes;
    for (const FProductionRow& Row : Plan.Rows)
        if (Row.Recipe)
            Recipes.Add(Row.Recipe);
    const bool bChinese = FInternationalization::Get().GetCurrentLanguage()->GetName().StartsWith(TEXT("zh"));
    const FString AlternateSummary = DescribeAlternateRecipes(Recipes, bChinese);
    const auto DescribeRates = [&](const TMap<FString, double>& Rates)
    {
        TArray<FString> Keys;
        Rates.GetKeys(Keys);
        Keys.Sort();
        TArray<FString> Lines;
        for (const FString& Key : Keys)
        {
            const auto Item = Plan.Items.FindChecked(Key);
            Lines.Add(FString::Printf(TEXT("%s %.2f %s/min"), *UFGItemDescriptor::GetItemName(Item).ToString(),
                                     Rates.FindChecked(Key), IsFluid(Item) ? TEXT("m3") : TEXT("items")));
        }
        return FString::Join(Lines, TEXT(", "));
    };
    FString SinkSummary;
    if (!Plan.SunkByproducts.IsEmpty())
        SinkSummary += TEXT("\nInternal AWESOME Sink: ") + DescribeRates(Plan.SunkByproducts);
    if (Plan.ResidueToCoke > Epsilon)
        SinkSummary += FString::Printf(TEXT("\nHeavy oil residue converted to petroleum coke: %.2f m3/min"), Plan.ResidueToCoke);
    if (Plan.Storage)
    {
        TArray<double> Refill;
        Refill.Init(1.0, Plan.SupermarketLines.Num());
        TMap<FString, double> Offered = Plan.Imports;
        for (const auto& Supply : Plan.Supplies)
            Offered.Add(Supply.Key, Supply.Value);
        for (const auto& Supply : Offered)
        {
            TArray<int32> Consumers;
            for (int32 Index = 0; Index < Plan.SupermarketLines.Num(); ++Index)
                if (Plan.SupermarketLines[Index].Imports.Contains(Supply.Key))
                    Consumers.Add(Index);
            const auto Allocate = [&](auto&& Self, TConstArrayView<int32> Lines, double Rate) -> void
            {
                if (Lines.Num() == 1)
                {
                    const int32 Index = Lines[0];
                    const double Need = Plan.SupermarketLines[Index].Imports.FindChecked(Supply.Key);
                    Refill[Index] = FMath::Min(Refill[Index], Rate / Need);
                    return;
                }
                const FIntVector Counts = SupermarketSplitCounts(Lines.Num());
                const double Share = Rate / (Counts.Z > 0 ? 3 : 2);
                int32 Offset = 0;
                for (const int32 Count : {Counts.X, Counts.Y, Counts.Z})
                {
                    if (Count > 0)
                        Self(Self, Lines.Slice(Offset, Count), Share);
                    Offset += Count;
                }
            };
            Allocate(Allocate, Consumers, Supply.Value);
        }
        TArray<FString> Lines;
        for (int32 Index = 0; Index < Plan.SupermarketLines.Num(); ++Index)
        {
            const auto& Line = Plan.SupermarketLines[Index];
            const auto Item = Plan.Items.FindChecked(Line.Product);
            Lines.Add(FString::Printf(TEXT("%s %.2f / %.2f items/min"),
                *UFGItemDescriptor::GetItemName(Item).ToString(), Refill[Index] * Line.TargetRate, Line.TargetRate));
        }
        FString Summary = FString::Printf(TEXT("%d machines, estimated machine peak %.0f MW\nFull-load inputs: %s\n"
                                               "Planned supply: %s\nRefill estimate with all branches open: %s"),
                                           Machines, Plan.PeakPowerMW, *DescribeRates(Plan.Imports), *DescribeRates(Offered),
                                           *FString::Join(Lines, TEXT(", ")));
        if (!Plan.Exports.IsEmpty())
            Summary += TEXT("\nByproduct exports: ") + DescribeRates(Plan.Exports);
        return Summary + SinkSummary + AlternateSummary;
    }
    FString Summary = FString::Printf(TEXT("%d machines, estimated machine peak %.0f MW\nInputs: %s\nOutputs: %s"),
                                     Machines, Plan.PeakPowerMW, *DescribeRates(Plan.Imports), *DescribeRates(Plan.Exports));
    if (Plan.ResidueToBurn > 0)
        Summary += FString::Printf(TEXT("\nInternal heavy oil residue processed: %.2f m3/min"), Plan.ResidueToBurn);
    if (Plan.InternalFuelRate > 0)
        Summary += FString::Printf(TEXT("\nInternal fuel: %.2f m3/min for up to %.0f MW"),
                                   Plan.InternalFuelRate, Plan.FuelLimitedPowerMW);
    return Summary + SinkSummary + AlternateSummary;
}
