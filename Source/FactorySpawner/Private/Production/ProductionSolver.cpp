#include "ProductionSolver.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace FactorySpawner::Production
{
    namespace
    {
        constexpr auto RecycledPlastic = "Recipe_Alternate_Plastic_1_C";
        constexpr auto RecycledRubber = "Recipe_Alternate_RecycledRubber_C";
        constexpr int MaxIterations = 512;
        constexpr double MaxPotential = 1'000'000.0;

        /// 查找已有值，缺少键时保留容器原状。
        template <typename Map, typename Key>
        const typename Map::mapped_type* Find(const Map& Values, const Key& Id)
        {
            const auto Match = Values.find(Id);
            return Match == Values.end() ? nullptr : &Match->second;
        }

        /// 读取物品流量，缺少记录时按零处理。
        double FindRate(const Rates& Values, const std::string& Item)
        {
            const double* Rate = Find(Values, Item);
            return Rate ? *Rate : 0.0;
        }

        /// 合计配方里同一物品的单台满载流量。
        double RateOf(const std::vector<Amount>& Amounts, const std::string& Item)
        {
            double Rate = 0.0;
            for (const Amount& Entry : Amounts)
                if (Entry.Item == Item)
                    Rate += Entry.PerMinute;
            return Rate;
        }

        /// 判断产物能否进入厂内平衡，显式外送只限制副产物。
        bool Reusable(const Recipe& Entry, const std::string& Item, const Request& Input)
        {
            return !Input.ExportByproducts.contains(Item) || Entry.Outputs.front().Item == Item;
        }
    }

    /// 先平衡运行流量，再按配方依赖检查冷启动并生成生产顺序。
    bool Solve(const std::vector<Recipe>& Recipes, const std::set<std::string>& RawResources,
               const Request& Input, Solution& Result, std::string& Error)
    {
        Result = {};
        std::map<std::string, int> Defaults;
        std::map<std::string, int> RecipeIds;
        for (int Index = 0; Index < static_cast<int>(Recipes.size()); ++Index)
        {
            const Recipe& Entry = Recipes[Index];
            if (Entry.Outputs.empty())
                continue;
            RecipeIds[Entry.Id] = Index;
            if (Entry.ExplicitOnly)
                continue;
            const std::string& Product = Entry.Outputs.front().Item;
            const int* Prior = Find(Defaults, Product);
            if (!Prior || (Recipes[*Prior].Alternate && !Entry.Alternate))
                Defaults[Product] = Index;
        }
        auto Choices = Input.PresetRecipeChoices;
        for (const auto& [Item, RecipeId] : Input.RecipeChoices)
            Choices[Item] = RecipeId;
        for (const auto& [Item, RecipeId] : Choices)
        {
            const int* Index = Find(RecipeIds, RecipeId);
            if (!Index || RateOf(Recipes[*Index].Outputs, Item) <= RateTolerance || Input.Imports.contains(Item) ||
                !Reusable(Recipes[*Index], Item, Input))
            {
                Error = "Recipe " + RecipeId + " cannot supply " + Item;
                return false;
            }
            Defaults[Item] = *Index;
        }

        std::set<std::string> Visited;
        std::set<std::string> Unresolved;
        std::vector<int> OrderedRecipes;
        std::map<int, std::vector<std::string>> AssignedProducts;
        const std::function<void(const std::string&)> AddProduct = [&](const std::string& Item)
        {
            if (!Visited.insert(Item).second)
                return;
            if (Input.Imports.contains(Item) || (RawResources.contains(Item) && !Choices.contains(Item)))
                return;
            const int* Index = Find(Defaults, Item);
            if (!Index)
            {
                Unresolved.insert(Item);
                return;
            }
            auto& Products = AssignedProducts[*Index];
            const bool First = Products.empty();
            Products.push_back(Item);
            if (!First)
                return;
            for (const Amount& Ingredient : Recipes[*Index].Inputs)
                AddProduct(Ingredient.Item);
            OrderedRecipes.push_back(*Index);
        };
        for (const auto& Target : Input.Targets)
            AddProduct(Target.first);

        // 副产物可能减少已经遍历过的配方的用量，因此反复更新净需求直到流量收敛。
        std::vector<double> Potentials(Recipes.size());
        Rates Balance = Input.Targets;
        std::vector<double> RateScales(Recipes.size(), 1.0);
        for (const int Index : OrderedRecipes)
            for (const auto* Amounts : {&Recipes[Index].Inputs, &Recipes[Index].Outputs})
                for (const auto& Entry : *Amounts)
                    RateScales[Index] = std::max(RateScales[Index], Entry.PerMinute);
        bool Converged = false;
        for (int Iteration = 0; Iteration < MaxIterations; ++Iteration)
        {
            double Change = 0.0;
            for (const int Index : OrderedRecipes)
            {
                const Recipe& Entry = Recipes[Index];
                const double Previous = Potentials[Index];
                double Desired = 0.0;
                for (const auto& Item : AssignedProducts.at(Index))
                {
                    const double Output = RateOf(Entry.Outputs, Item);
                    Desired = std::max(Desired, (FindRate(Balance, Item) +
                        (Reusable(Entry, Item, Input) ? Output * Previous : 0.0)) / Output);
                }
                const double Delta = Desired - Previous;
                if (!std::isfinite(Desired) || Desired > MaxPotential)
                {
                    Error = "Required rate diverges for " + Entry.Id;
                    return false;
                }
                Potentials[Index] = Desired;
                Change = std::max(Change, std::abs(Delta) * RateScales[Index]);
                for (const auto& Ingredient : Entry.Inputs)
                    Balance[Ingredient.Item] += Ingredient.PerMinute * Delta;
                for (const auto& Product : Entry.Outputs)
                    if (Reusable(Entry, Product.Item, Input))
                        Balance[Product.Item] -= Product.PerMinute * Delta;
            }
            if (Change < RateTolerance)
            {
                Converged = true;
                break;
            }
        }
        if (!Converged)
        {
            Error = "Material balance did not converge. Supply an intermediate or select a different recipe.";
            return false;
        }
        for (const auto& Item : Unresolved)
        {
            if (FindRate(Balance, Item) > RateTolerance)
            {
                Error = "No unlocked recipe for " + Item + ". Unlock it or specify import " + Item + ".";
                return false;
            }
        }
        for (const auto& [Item, NetRate] : Balance)
        {
            if (NetRate > RateTolerance)
            {
                if (!RawResources.contains(Item) && !Input.Imports.contains(Item))
                {
                    Error = "Unmet demand for " + Item;
                    return false;
                }
                Result.Imports[Item] = NetRate;
            }
            const double Export = FindRate(Input.Targets, Item) - std::min(0.0, NetRate);
            if (Export > RateTolerance)
                Result.Exports[Item] = Export;
        }

        // 即使净需求已平衡，互相依赖的再生塑料和橡胶也需要预填第一批原料。
        std::map<int, std::string> StartupItems;
        const int* PlasticRecipe = Find(RecipeIds, RecycledPlastic);
        const int* RubberRecipe = Find(RecipeIds, RecycledRubber);
        if (PlasticRecipe && RubberRecipe && Potentials[*PlasticRecipe] > RateTolerance &&
            Potentials[*RubberRecipe] > RateTolerance)
        {
            const Recipe& Plastic = Recipes[*PlasticRecipe];
            const Recipe& Rubber = Recipes[*RubberRecipe];
            const auto& PlasticItem = Plastic.Outputs.front().Item;
            const auto& RubberItem = Rubber.Outputs.front().Item;
            if (RateOf(Plastic.Inputs, RubberItem) > RateTolerance && RateOf(Rubber.Inputs, PlasticItem) > RateTolerance &&
                Reusable(Plastic, PlasticItem, Input) && Reusable(Rubber, RubberItem, Input))
            {
                StartupItems[*PlasticRecipe] = RubberItem;
                StartupItems[*RubberRecipe] = PlasticItem;
            }
        }
        std::set<std::string> StartedItems;
        for (const auto& Item : Result.Imports)
            StartedItems.insert(Item.first);
        std::set<int> StartedRecipes;
        bool StartedAnother;
        do
        {
            StartedAnother = false;
            for (const int Index : OrderedRecipes)
            {
                const Recipe& Entry = Recipes[Index];
                const auto* StartupItem = Find(StartupItems, Index);
                if (Potentials[Index] <= RateTolerance || StartedRecipes.contains(Index) ||
                    std::any_of(Entry.Inputs.begin(), Entry.Inputs.end(), [&](const Amount& Ingredient)
                    {
                        return !StartedItems.contains(Ingredient.Item) &&
                            (!StartupItem || Ingredient.Item != *StartupItem);
                    }))
                    continue;
                StartedRecipes.insert(Index);
                for (const auto& Product : Entry.Outputs)
                    if (Reusable(Entry, Product.Item, Input))
                        StartedItems.insert(Product.Item);
                StartedAnother = true;
            }
        } while (StartedAnother);
        for (const int Index : OrderedRecipes)
        {
            if (Potentials[Index] > RateTolerance && !StartedRecipes.contains(Index))
            {
                Error = "No cold-start supply for " + Recipes[Index].Id +
                    ". Add an external input or choose another recipe.";
                return false;
            }
        }

        std::map<std::string, int> Stages;
        for (const int Index : OrderedRecipes)
        {
            if (Potentials[Index] <= RateTolerance)
                continue;
            const Recipe& Entry = Recipes[Index];
            int Stage = 0;
            for (const auto& Ingredient : Entry.Inputs)
                if (const int* Prior = Find(Stages, Ingredient.Item))
                    Stage = std::max(Stage, *Prior + 1);
            for (const auto& Product : Entry.Outputs)
            {
                Stages[Product.Item] = Stage;
                if (!Reusable(Entry, Product.Item, Input))
                    Result.Exports[Product.Item] += Product.PerMinute * Potentials[Index];
            }
            const int* FixedFloor = Find(Input.Floors, Entry.Id);
            const auto* StartupItem = Find(StartupItems, Index);
            Result.Orders.push_back({Index, Potentials[Index], FixedFloor ? *FixedFloor : std::min(8, 1 + Stage / 2),
                                     StartupItem ? *StartupItem : std::string{}});
        }
        if (Result.Orders.empty())
        {
            Error = "This plan contains no production machines";
            return false;
        }
        return true;
    }

    std::vector<double> AllocateStartupHeadroom(const std::vector<double>& MaxMultipliers,
                                                 const std::vector<StartupCapacity>& Limits)
    {
        std::vector<double> Multipliers(MaxMultipliers.size(), 1.0);
        std::vector<double> Growth;
        Growth.reserve(MaxMultipliers.size());
        for (double Limit : MaxMultipliers)
            Growth.push_back(std::max(0.0, Limit - 1.0));

        std::vector<double> Spare;
        Spare.reserve(Limits.size());
        for (const auto& Limit : Limits)
        {
            double Baseline = 0.0;
            for (const auto& [Row, Rate] : Limit.Rates)
                Baseline += Rate;
            // An intentionally undersupplied branch retains its existing clocks and uses no startup reserve.
            Spare.push_back(std::max(0.0, Limit.Capacity - Baseline));
        }

        while (std::any_of(Growth.begin(), Growth.end(), [](double Rate) { return Rate > RateTolerance; }))
        {
            double Fraction = 1.0;
            std::vector<double> Loads(Limits.size(), 0.0);
            for (std::size_t Index = 0; Index < Limits.size(); ++Index)
            {
                for (const auto& [Row, Rate] : Limits[Index].Rates)
                    if (Row >= 0)
                        Loads[Index] += Rate * Growth[Row];
                if (Loads[Index] > RateTolerance)
                    Fraction = std::min(Fraction, Spare[Index] / Loads[Index]);
            }
            for (std::size_t Row = 0; Row < Growth.size(); ++Row)
            {
                Multipliers[Row] += Growth[Row] * Fraction;
                Growth[Row] *= 1.0 - Fraction;
            }
            if (Fraction >= 1.0)
                break;
            for (std::size_t Index = 0; Index < Limits.size(); ++Index)
            {
                Spare[Index] = std::max(0.0, Spare[Index] - Loads[Index] * Fraction);
                if (Spare[Index] <= RateTolerance && Loads[Index] > RateTolerance)
                    for (const auto& [Row, Rate] : Limits[Index].Rates)
                        if (Row >= 0 && Rate > 0.0)
                            Growth[Row] = 0.0;
            }
        }
        return Multipliers;
    }

    int MachinesPerRow(double LanesAtFullClock, double Clock)
    {
        const double PerRow = LanesAtFullClock > RateTolerance
            ? std::clamp(std::floor(1.0 / (LanesAtFullClock * Clock) + RateTolerance), 1.0, 6.0)
            : 6.0;
        return static_cast<int>(PerRow);
    }

    /// 先按单机接口的带管容量限制时钟，再按每排总流量限制台数。
    bool AllocateMachines(double Potential, double LanesAtFullClock, double MinimumClock, MachineAllocation& Result)
    {
        const double RoundedCount = std::ceil(Potential * std::max(1.0, LanesAtFullClock) - RateTolerance);
        if (!std::isfinite(RoundedCount) || RoundedCount < 1 || RoundedCount > std::numeric_limits<int>::max())
            return false;
        const int Count = static_cast<int>(RoundedCount);
        const double Clock = Potential / Count;
        if (Clock + RateTolerance < MinimumClock)
            return false;
        Result = {Count, Clock, MachinesPerRow(LanesAtFullClock, Clock)};
        return true;
    }
}
