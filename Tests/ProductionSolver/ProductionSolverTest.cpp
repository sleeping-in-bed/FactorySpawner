#include "ProductionSolver.h"

#include <algorithm>
#include <cmath>
#include <iostream>

using namespace FactorySpawner::Production;

namespace
{
    /// 用求解器的流量精度校验计算结果。
    bool Near(double Actual, double Expected)
    {
        return std::abs(Actual - Expected) < RateTolerance;
    }

    /// 多个成品共用上游配方，固定的配方楼层和外部进出料应保留。
    bool SharedProduction()
    {
        const std::vector<Recipe> Recipes{
            {"Smelt", {{"Ore", 30}}, {{"Ingot", 30}}},
            {"Plate", {{"Ingot", 30}}, {{"Plate", 20}}},
            {"Rod", {{"Ingot", 15}}, {{"Rod", 15}}},
            {"Screw", {{"Rod", 10}}, {{"Screw", 40}}},
            {"RIP", {{"Plate", 30}, {"Screw", 60}}, {{"RIP", 5}}}
        };
        Request Input;
        Input.Targets = {{"RIP", 5}, {"Rod", 10}};
        Input.Floors = {{"RIP", 3}};
        Solution Result;
        std::string Error;
        return Solve(Recipes, {"Ore"}, Input, Result, Error) && Result.Orders.size() == 5 &&
            Result.Imports == Rates{{"Ore", 70}} && Result.Exports == Rates{{"RIP", 5}, {"Rod", 10}} &&
            Result.Orders.back().RecipeIndex == 4 && Result.Orders.back().Floor == 3;
    }

    /// 默认回用流体副产物，显式外供和外送时分别计算两条管路。
    bool FluidByproducts()
    {
        const std::vector<Recipe> Recipes{
            {"Plastic", {{"Oil", 30}}, {{"Plastic", 20}, {"Residue", 10}}},
            {"Fuel", {{"Residue", 6}}, {{"Fuel", 4}}}
        };
        Request Input;
        Input.Targets = {{"Fuel", 4}, {"Plastic", 20}};
        Solution Result;
        std::string Error;
        if (!Solve(Recipes, {"Oil"}, Input, Result, Error) ||
            Result.Imports != Rates{{"Oil", 30}} || Result.Exports.at("Residue") != 4.0)
            return false;
        Input.Imports = {"Residue"};
        Input.ExportByproducts = {"Residue"};
        return Solve(Recipes, {"Oil"}, Input, Result, Error) &&
            Result.Imports == Rates{{"Oil", 30}, {"Residue", 6}} && Result.Exports.at("Residue") == 10.0;
    }

    /// 再生配方预填循环物料。手动改回原配方时，启动库存和外部燃料需求随之去除。
    bool RecycledStartup()
    {
        const std::vector<Recipe> Recipes{
            {"Plastic", {{"Oil", 30}}, {{"Plastic", 20}}},
            {"Rubber", {{"Oil", 30}}, {{"Rubber", 20}}},
            {"Recipe_Alternate_Plastic_1_C", {{"Rubber", 30}, {"Fuel", 30}}, {{"Plastic", 60}}, true},
            {"Recipe_Alternate_RecycledRubber_C", {{"Plastic", 30}, {"Fuel", 30}}, {{"Rubber", 60}}, true}
        };
        Request Input;
        Input.Targets = {{"Rubber", 60}};
        Input.PresetRecipeChoices = {{"Plastic", Recipes[2].Id}, {"Rubber", Recipes[3].Id}};
        Solution Result;
        std::string Error;
        if (!Solve(Recipes, {"Oil", "Fuel"}, Input, Result, Error) || Result.Imports.size() != 1 ||
            !Near(Result.Imports.at("Fuel"), 60.0) || Result.Orders.size() != 2 ||
            !std::all_of(Result.Orders.begin(), Result.Orders.end(), [](const Order& Entry)
            {
                return Entry.StartupItem == (Entry.RecipeIndex == 2 ? "Rubber" : "Plastic");
            }))
            return false;
        Input.RecipeChoices = {{"Rubber", "Rubber"}};
        return Solve(Recipes, {"Oil", "Fuel"}, Input, Result, Error) &&
            Result.Imports == Rates{{"Oil", 90}} && Result.Orders.size() == 1 && Result.Orders[0].StartupItem.empty();
    }

    /// 即使物料平衡可以收敛，无启动来源的普通循环仍应被拒绝。
    bool RejectsUnseededLoop()
    {
        const std::vector<Recipe> Recipes{
            {"A", {{"B", 10}}, {{"A", 10}}},
            {"B", {{"A", 5}}, {{"B", 10}}}
        };
        Request Input;
        Input.Targets = {{"A", 5}};
        Solution Result;
        std::string Error;
        return !Solve(Recipes, {}, Input, Result, Error) && Error.find("cold-start") != std::string::npos;
    }

    /// 共用入口的余量按各排的剩余产能分摊，遇到限速支路后重新分配。
    bool StartupHeadroom()
    {
        const auto Shared = AllocateStartupHeadroom({2.0, 3.0, 1.0}, {
            {100.0, {{0, 30.0}, {1, 15.0}, {2, 20.0}}},
            {40.0, {{0, 30.0}}}
        });
        const auto Sink = AllocateStartupHeadroom({2.0, 2.0, 2.0}, {
            {60.0, {{0, 20.0}, {1, 20.0}, {-1, 20.0}}}
        });
        const auto ShortSupply = AllocateStartupHeadroom({2.0, 2.0, 1.0}, {
            {15.0, {{0, 20.0}}},
            {30.0, {{1, 10.0}, {2, 10.0}}}
        });
        return Near(Shared[0], 4.0 / 3.0) && Near(Shared[1], 8.0 / 3.0) && Near(Shared[2], 1.0) &&
            Near(Sink[0], 1.0) && Near(Sink[1], 1.0) && Near(Sink[2], 2.0) &&
            Near(ShortSupply[0], 1.0) && Near(ShortSupply[1], 2.0) && Near(ShortSupply[2], 1.0);
    }

    /// 超出单机带管容量时增加台数并降频，低于最低时钟或台数溢出时返回失败。
    bool MachineCapacity()
    {
        MachineAllocation Result;
        return AllocateMachines(2.0, 1.5, 0.01, Result) &&
            Result.Count == 3 && Near(Result.Clock, 2.0 / 3.0) && Result.PerRow == 1 &&
            AllocateMachines(2.0, 0.1, 0.01, Result) && Result.PerRow == 6 &&
            !AllocateMachines(0.005, 0.1, 0.01, Result) &&
            !AllocateMachines(1.0, 1e15, 0.01, Result);
    }
}

/// 执行全部独立用例，在发布版构建中也报告失败。
int main()
{
    const std::pair<const char*, bool (*)()> Tests[]{
        {"shared production", SharedProduction},
        {"fluid byproducts", FluidByproducts},
        {"recycled startup", RecycledStartup},
        {"unseeded loop", RejectsUnseededLoop},
        {"machine capacity", MachineCapacity},
        {"startup headroom", StartupHeadroom}
    };
    int Failures = 0;
    for (const auto& [Name, Run] : Tests)
        if (!Run())
        {
            std::cerr << "Failed: " << Name << '\n';
            ++Failures;
        }
    return Failures ? 1 : 0;
}
