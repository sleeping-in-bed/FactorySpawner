#include "LogisticsPlan.h"
#include "Algo/AnyOf.h"

/// 分配端口流量，保持回收优先级、超市产线隔离和近距离运输规则。
bool FactorySpawner::Logistics::PlanMaterialFlow(TArrayView<FEndpoint> Sources, TArrayView<FEndpoint> Sinks,
    bool bPipe, bool bLocalFuel, const FString& ItemName, TArray<FLink>& Edges, FString& OutError)
{
    TArray<int32> SourceOrder;
    TSet<int32> ProducerRows;
    for (int32 Index = 0; Index < Sources.Num(); ++Index)
    {
        SourceOrder.Add(Index);
        if (!Sources[Index].bExternal)
            ProducerRows.Add(Sources[Index].Row);
    }
    const bool bLocalRouting = bLocalFuel || (!bPipe && !Algo::AnyOf(Sinks, [&](const FEndpoint& Sink)
    {
        return !Sink.bExternal && ProducerRows.Contains(Sink.Row);
    }));
    for (int32 SinkIndex = 0; SinkIndex < Sinks.Num(); ++SinkIndex)
    {
        auto& Sink = Sinks[SinkIndex];
        if (bLocalRouting)
        {
            const FVector Destination = Sink.Position;
            const auto Distance = [&](const FEndpoint& Source)
            {
                const FVector Delta = (Source.Position - Destination).GetAbs();
                return Delta.X + Delta.Y + Delta.Z * 2.0;
            };
            SourceOrder.StableSort([&](int32 A, int32 B)
            {
                if (Sources[A].bExternal != Sources[B].bExternal)
                    return !Sources[A].bExternal;
                if (bLocalFuel)
                {
                    const bool AOnFloor = Sources[A].Floor == Sink.Floor;
                    const bool BOnFloor = Sources[B].Floor == Sink.Floor;
                    if (AOnFloor != BOnFloor)
                        return AOnFloor;
                }
                return Distance(Sources[A]) < Distance(Sources[B]);
            });
        }
        for (const int32 SourceIndex : SourceOrder)
        {
            if (Sink.Remaining <= MinRate)
                break;
            auto& Source = Sources[SourceIndex];
            // 共用回收器只接各条产线分配完毕后剩余的产出。
            const bool bEligibleSource = Sink.bResourceSink ? !Source.bExternal : Source.Line == Sink.Line;
            if (!bEligibleSource || Source.Remaining <= MinRate || (!Sink.bExternal &&
                (Source.bExportOnly || Source.Row == Sink.Row)))
                continue;
            const double Rate = FMath::Min(Sink.Remaining, Source.Remaining);
            const int32 Edge = Edges.Add({SourceIndex, SinkIndex, Rate});
            Source.Edges.Add(Edge);
            Sink.Edges.Add(Edge);
            Source.Remaining -= Rate;
            Sink.Remaining -= Rate;
        }
        if (Sink.Remaining > MinRate)
        {
            OutError = FString::Printf(TEXT("Cannot route %.3f/min of %s to row %d"), Sink.Remaining, *ItemName, Sink.Row + 1);
            return false;
        }
    }
    for (auto& Source : Sources)
    {
        if (Source.Remaining > MinRate)
        {
            OutError = FString::Printf(TEXT("No outlet for %.3f/min of %s"), Source.Remaining, *ItemName);
            return false;
        }
    }
    return true;
}
