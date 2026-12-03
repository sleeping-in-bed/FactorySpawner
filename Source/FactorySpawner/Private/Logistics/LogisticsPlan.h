#pragma once

#include "CoreMinimal.h"

namespace FactorySpawner::Logistics
{
    /// 忽略低于此值的流量误差（件或立方米每分钟）。
    inline constexpr double MinRate = 0.0001;

    /// 单种物料的进出端口，使用测得的坐标和产线属性分配流量。
    struct FEndpoint
    {
        /// 接口的世界坐标（厘米）。
        FVector Position;
        /// 接口所在楼层。
        int32 Floor;
        /// 机器排索引，外部接口使用 INDEX_NONE。
        int32 Row;
        /// 尚未分配的流量（件或立方米每分钟）。
        double Remaining;
        /// 只允许从此端口外送。
        bool bExportOnly;
        /// 是否为产线边界接口。
        bool bExternal;
        /// 独立超市产线的索引，共用普通产线使用 INDEX_NONE。
        int32 Line;
        /// 是否为消纳多个产线剩余产出的回收器。
        bool bResourceSink;
        /// 分配到此端口的连线索引。
        TArray<int32> Edges;
    };

    /// 两个端口之间计划输送的一种物料。
    struct FLink
    {
        /// 输出端口在 Sources 中的索引。
        int32 Source;
        /// 输入端口在 Sinks 中的索引。
        int32 Sink;
        /// 此连线的计划流量（件或立方米每分钟）。
        double Rate;
    };

    /// 按传入的需求顺序分配物料，未满足的需求或未消纳的产出会使规划失败。
    bool PlanMaterialFlow(TArrayView<FEndpoint> Sources, TArrayView<FEndpoint> Sinks, bool bPipe, bool bLocalFuel,
                          const FString& ItemName, TArray<FLink>& Edges, FString& OutError);
}
