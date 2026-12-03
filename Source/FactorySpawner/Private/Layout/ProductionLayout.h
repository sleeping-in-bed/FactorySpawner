#pragma once

#include "Production/ProductionPlan.h"

/// 按机器接口顺序记录用于物流通道的偏移。
struct FConnector
{
    /// 机器连接组件数组中的下标。
    int32 Index;
    /// 横向偏移（米）。
    int32 LocationX;
    /// 接口相对默认高度的偏移（米）。
    int32 LocationY;

    /// 指定接口在一排机器中的相对位置。
    FConnector(int32 InIndex, int32 InX, int32 InY = 0) : Index(InIndex), LocationX(InX), LocationY(InY)
    {
    }
};

/// 机器进料侧或出料侧的一组带管接口。
struct FMachineConnections
{
    /// 从机器中心到物流通道的距离（米）。
    int32 Length = 0;
    /// 传送带接口。
    TArray<FConnector> Belt;
    /// 管道接口。
    TArray<FConnector> Pipe;
};

/// 用于排布的机器设计尺寸及可选接口组合。
struct FMachineConfig
{
    /// 常规机器排中相邻机器的间距（米）。
    int32 Width = 0;
    /// 机器沿进出料通道方向的长度（米）。
    int32 Length = 0;
    /// 按配方的带管数量选择的进料接口组合。
    TArray<FMachineConnections> InputConnections;
    /// 按配方的带管数量选择的出料接口组合。
    TArray<FMachineConnections> OutputConnections;
};

namespace FactorySpawner::Layout
{
    /// 标准地基长宽，单位为厘米。
    inline constexpr double FoundationSize = 800.0;
    /// 标准地基厚度，单位为厘米。
    inline constexpr double FoundationThickness = 100.0;

    /// 单层平台的占地和高度，距离使用厘米。
    struct FFloorLayout
    {
        /// 手动排布中下一排的纵向起点。
        double YCursor = 0;
        /// 本层建筑在水平面上的包围盒。
        FBox2D Footprint{ForceInit};
        /// 地板表面的世界高度。
        double DeckZ = 0;
        /// 为本层设备和物流预留的层高。
        double RequiredRise = 0;
        /// 本层设备和物流的实际最高点。
        double Top = 0;
        /// 本层是否放置高设备。
        bool bEquipment = false;
    };

    /// 机器排及其游戏接口和布局，拆排后记录仍是独立完整的。
    struct FPreparedRow
    {
        /// 一排机器的配方、台数和逻辑流量。
        FProductionRow Plan;
        /// 对应机器类型的静态占地配置。
        const FMachineConfig* Machine = nullptr;
        /// 与配方进料匹配的接口组合。
        const FMachineConnections* Input = nullptr;
        /// 与配方出料匹配的接口组合。
        const FMachineConnections* Output = nullptr;
        /// 本排首台机器的水平坐标（厘米）。
        FVector2D Position = FVector2D::ZeroVector;
        /// 实际分配的楼层号。
        int32 Floor = 1;
        /// 进料通道在布局中的纵坐标（厘米）。
        double InputAisleY = 0;
        /// 出料通道在布局中的纵坐标（厘米）。
        double OutputAisleY = 0;
        /// 相邻机器的布局间距（厘米）。
        double MachinePitch = 0;
        /// 本排机器是否转向 180 度。
        bool bTurned = false;
    };

    /// 可供实际试搭和测量的一份机器及平台排布。
    struct FLayoutCandidate
    {
        /// 含流量和位置的机器排。
        TArray<FPreparedRow> Rows;
        /// 楼层号到平台布局的映射。
        TMap<int32, FFloorLayout> Floors;
        /// 排序用的估算占地或布局成本。
        double EstimatedArea = 0;
        /// 是否作为实测占地的比较基准。
        bool bBaseline = false;
        /// 是否将就近供油的机组放在同层。
        bool bLocalFuel = false;
        /// 试搭时是否采用限流的串接进料。
        bool bMeteredRowFeeds = false;
    };

    /// 游戏测量到的机器尺寸，使用 Unreal 厘米。
    struct FMachineGeometry
    {
        /// 机器包围盒，紧凑模式包含硬净空。
        FBox Bounds;
        /// 仅计模型的顶部高度。
        double MeshTop;
    };

    /// 依据头顶净空计算屋顶表面高度，单位为厘米。
    double RoofSurfaceZ(double ObstructionZ);

    /// 使用实测尺寸排布机器并返回候选，量值使用 Unreal 厘米。
    bool PlanProductionLayout(const FFactoryCommand& Command, const FProductionPlan* Production, bool bCompact,
                              double FloorHeight, const TOptional<FVector2D>& FootprintLimit,
                              const TMap<EBuildable, FMachineGeometry>& MachineGeometry, TArray<FPreparedRow>& Rows,
                              TMap<int32, FFloorLayout>& Floors, TArray<FLayoutCandidate>& Candidates, FString& OutError);
}
