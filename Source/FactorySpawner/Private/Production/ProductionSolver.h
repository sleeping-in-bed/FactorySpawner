#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

namespace FactorySpawner::Production
{
    /// 物料平衡收敛和流量比较使用的每分钟误差。
    inline constexpr double RateTolerance = 0.00001;

    /// 按物品 ID 保存每分钟流量，固体用件，流体用立方米。
    using Rates = std::map<std::string, double>;

    /// 一种物品在配方中的满载流量。
    struct Amount
    {
        /// 物品的内部 ID。
        std::string Item;

        /// 单台机器满载时的每分钟用量或产量。
        double PerMinute;
    };

    /// 求解所需的配方数据，主产物排在首位。
    struct Recipe
    {
        /// 配方的内部 ID。
        std::string Id;

        /// 单台机器满载时的原料清单。
        std::vector<Amount> Inputs;

        /// 单台机器满载时的产物清单。
        std::vector<Amount> Outputs;

        /// 替代配方的默认优先级低于普通配方。
        bool Alternate = false;

        /// 仅用于显式指定或启用预设的配方。
        bool ExplicitOnly = false;
    };

    /// 用户给出的生产目标和约束，物品与配方名称已解析为内部 ID。
    struct Request
    {
        /// 成品的目标每分钟产量。
        Rates Targets;

        /// 必须从外部供给的物品 ID。
        std::set<std::string> Imports;

        /// 指定外送的副产物 ID。
        std::set<std::string> ExportByproducts;

        /// 用户指定的物品 ID 到配方 ID 的映射。
        std::map<std::string, std::string> RecipeChoices;

        /// 预设指定的物品 ID 到配方 ID 的映射。
        std::map<std::string, std::string> PresetRecipeChoices;

        /// 配方 ID 到固定楼层号的映射，楼层从 1 开始。
        std::map<std::string, int> Floors;
    };

    /// 一种配方所需的运行倍率和放置要求。
    struct Order
    {
        /// 配方在输入数组中的下标。
        int RecipeIndex;

        /// 总运行倍率，1 为单台机器的满载产能。
        double Potential;

        /// 指定或按生产阶段推导的楼层号。
        int Floor;

        /// 需要预填的启动物料 ID，空字符串表示无需预填。
        std::string StartupItem;
    };

    /// 求解成功后的配方顺序和外部进出料。
    struct Solution
    {
        /// 按上游到下游排列的配方运行要求。
        std::vector<Order> Orders;

        /// 外部输入的每分钟流量。
        Rates Imports;

        /// 对外输出的每分钟流量，包含未回用的副产物。
        Rates Exports;
    };

    /// 将配方总倍率分摊到机器和机器排后的结果。
    struct MachineAllocation
    {
        /// 所需机器台数。
        int Count;

        /// 单台机器运行倍率，1 为满载。
        double Clock;

        /// 单排可放置的最大台数，范围 1–6。
        int PerRow;
    };

    /// 一段共享物流的容量和各机器排在稳态时占用的流量。负排号代表固定流量。
    struct StartupCapacity
    {
        double Capacity;
        std::map<int, double> Rates;
    };

    /// 在物流有余量时按比例提高各排时钟，已达上限的支路释放剩余容量给其他排。
    std::vector<double> AllocateStartupHeadroom(const std::vector<double>& MaxMultipliers,
                                                 const std::vector<StartupCapacity>& Limits);

    /// 按配方、外部供给和目标产量计算稳定运行方案，并检查循环能否启动。
    bool Solve(const std::vector<Recipe>& Recipes, const std::set<std::string>& RawResources,
               const Request& Input, Solution& Result, std::string& Error);

    /// 按单排物流容量和运行时钟计算每排机器上限。
    int MachinesPerRow(double LanesAtFullClock, double Clock);

    /// 按总倍率、满载流量占单条物流容量的最大比例和最低时钟分配机器。
    bool AllocateMachines(double Potential, double LanesAtFullClock, double MinimumClock, MachineAllocation& Result);
}
