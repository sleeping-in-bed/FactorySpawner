#include "FactorySpawnerChat.h"
#include "BlueprintCommandFile.h"
#include "BlueprintHttpServer.h"
#include "Blueprints/BlueprintIcon.h"
#include "FGBlueprintSubsystem.h"
#include "FGIconDatabaseSubsystem.h"
#include "Misc/Paths.h"
#include "FGRecipe.h"
#include "Equipment/FGBuildGun.h"
#include "FGCharacterPlayer.h"
#include "Command/CommandSender.h"
#include "Blueprints/BlueprintNaming.h"
#include "Production/BuildableCache.h"
#include "FactoryCommandParser.h"
#include "FactorySpawner.h"
#include "Blueprints/BuildPlanGenerator.h"
#include "Production/ProductionPlan.h"
#include "EngineUtils.h"

AFactorySpawnerChat* AFactorySpawnerChat::Get(UWorld* World)
{
    for (TActorIterator<AFactorySpawnerChat> It(World); It; ++It)
    {
        return *It;
    }
    return nullptr;
}

void AFactorySpawnerChat::BeginPlay()
{
    Super::BeginPlay();

    if (!BuildableCache)
        BuildableCache = NewObject<UBuildableCache>(this);

    ResetSubsystemData();
    BlueprintHttpServer::Attach(this);
    FFactorySpawnerModule::ChatLog(
        GetWorld(),
        TEXT("FactorySpawner loaded! Tool to generate commands: https://uniquesimon.github.io/satisfactory-planner/"));
}

void AFactorySpawnerChat::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    BlueprintHttpServer::Detach(this);
    ResetSubsystemData();
    BuildableCache = nullptr;

    Super::EndPlay(EndPlayReason);
}

void AFactorySpawnerChat::ResetSubsystemData()
{
    if (BuildableCache)
    {
        BuildableCache->ClearCache();
    }
}

AFactorySpawnerChat::AFactorySpawnerChat()
{
    CommandName = TEXT("FactorySpawner");
    MinNumberOfArguments = 2;
    Usage = FText::FromString(TEXT("/FactorySpawner <count> <machine> [recipe] [clock%] [floor=N], ... "
                                  "[beltTier N], [floorHeight metres], [fuel FuelName], [noFoundations] or /FactorySpawner plan|build Item=rate, "
                                  "[compact], [vertical], [maxHeight metres], [noFoundations], [noSigns], "
                                  "[minMaterials [Item]]. "
                                  "Use /FactorySpawner powerStorage 8x8x8 for a battery grid. "
                                  "These forms accept , name Blueprint Name and , icon IronPlate. "
                                  "Use /FactorySpawner setIcon IronPlate, name Blueprint Name to edit an existing icon, "
                                  "or /FactorySpawner run File.txt for a command file."));
}

EExecutionStatus AFactorySpawnerChat::ExecuteCommand_Implementation(UCommandSender* Sender,
                                                                    const TArray<FString>& Arguments,
                                                                    const FString& Label)
{
    FString Joined = FString::Join(Arguments, TEXT(" "));
    Sender->SendChatMessage(FString::Printf(TEXT("/FactorySpawner %s"), *Joined), FLinearColor::Green);

    FBlueprintCommandResult Result;
    return RunBlueprintCommand(MoveTemp(Joined), Result, Sender);
}

EExecutionStatus AFactorySpawnerChat::RunBlueprintCommand(FString Joined, FBlueprintCommandResult& Result,
                                                          UCommandSender* Sender)
{
    check(IsInGameThread());
    Result = {};
    const auto Reply = [Sender](const FString& Message, const FLinearColor& Color = FLinearColor::White)
    {
        if (Sender)
            Sender->SendChatMessage(Message, Color);
    };
    FString& Error = Result.Error;
    auto* World = GetWorld();
    auto* Blueprints = World ? AFGBlueprintSubsystem::Get(World) : nullptr;
    if (!BuildableCache || !Blueprints)
    {
        Error = TEXT("Open a saved game before generating a blueprint.");
        Reply(Error, FLinearColor::Red);
        return EExecutionStatus::UNCOMPLETED;
    }

    const auto Normalize = [](FString& Text)
    {
        Text.ReplaceInline(TEXT("\r"), TEXT(" "));
        Text.ReplaceInline(TEXT("\n"), TEXT(" "));
        Text.ReplaceInline(TEXT("\t"), TEXT(" "));
        Text.TrimStartAndEndInline();
        if (!Text.RemoveFromStart(TEXT("/FactorySpawner "), ESearchCase::IgnoreCase))
            Text.RemoveFromStart(TEXT("FactorySpawner "), ESearchCase::IgnoreCase);
        Text.TrimStartInline();
    };
    Normalize(Joined);
    if (Joined.RemoveFromStart(TEXT("run "), ESearchCase::IgnoreCase))
    {
        if (GetNetMode() != NM_Standalone)
        {
            Error = TEXT("Command files are available in single-player sessions.");
            Reply(Error, FLinearColor::Red);
            return EExecutionStatus::BAD_ARGUMENTS;
        }
        const FString FileName = Joined.TrimStartAndEnd();
        if (!LoadBlueprintCommandFile(FileName, Joined, Error))
        {
            Reply(Error, FLinearColor::Red);
            return EExecutionStatus::BAD_ARGUMENTS;
        }
        Normalize(Joined);
    }

    FFactoryCommand Command;
    FString CustomName;
    if (!ExtractBlueprintName(Joined, CustomName, Error))
    {
        Reply(Error, FLinearColor::Red);
        return EExecutionStatus::BAD_ARGUMENTS;
    }

    if (Joined.Equals(TEXT("setIcon"), ESearchCase::IgnoreCase) ||
        Joined.StartsWith(TEXT("setIcon "), ESearchCase::IgnoreCase))
    {
        const FString IconName = Joined.Mid(7).TrimStartAndEnd();
        if (IconName.IsEmpty() || IconName.Contains(TEXT(",")) || CustomName.IsEmpty())
        {
            Error = TEXT("Use setIcon IronPlate, name Blueprint Name.");
            Reply(Error, FLinearColor::Red);
            return EExecutionStatus::BAD_ARGUMENTS;
        }
        auto* Descriptor = Blueprints->GetBlueprintDescriptorByNameString(CustomName);
        if (!Descriptor)
        {
            Error = FString::Printf(TEXT("Blueprint '%s' was not found in this session."), *CustomName);
            Reply(Error, FLinearColor::Red);
            return EExecutionStatus::UNCOMPLETED;
        }
        FBlueprintIcon Icon;
        if (!ResolveBlueprintIcon(World, BuildableCache, IconName, Icon, Error))
        {
            Reply(Error, FLinearColor::Red);
            return EExecutionStatus::BAD_ARGUMENTS;
        }

        FBlueprintRecord Record;
        Blueprints->GetBlueprintRecordForDescriptor(Descriptor, Record);
        Record.IconID = Icon.Id;
        Record.Color = Icon.Color.Get(Descriptor->GetColorOnInstance());
        const int32 Id = AFGIconDatabaseSubsystem::Get(World)->ResolvePersistentGlobalIconId(Icon.Id);
        const bool bAlreadySet = Descriptor->GetIconID() == Id && Descriptor->GetColorOnInstance() == Record.Color;
        if (!bAlreadySet)
        {
            if (!Blueprints->WriteBlueprintConfigToDisk(Record))
            {
                Error = FString::Printf(TEXT("Could not save the icon for blueprint '%s'."), *Record.BlueprintName);
                Reply(Error, FLinearColor::Red);
                return EExecutionStatus::UNCOMPLETED;
            }
            if (!RefreshBlueprintAppearance(*Blueprints, Record))
            {
                Error = FString::Printf(TEXT("Blueprint '%s' icon was saved, but the displayed icon did not update."),
                                        *Record.BlueprintName);
                Reply(Error, FLinearColor::Red);
                return EExecutionStatus::UNCOMPLETED;
            }
        }

        Result.Name = Record.BlueprintName;
        Result.Path = FPaths::ConvertRelativePathToFull(
            FPaths::Combine(Blueprints->GetSessionBlueprintPath(), Result.Name + TEXT(".sbpcfg")));
        Result.Summary = FString::Printf(TEXT("Blueprint icon %s: %s (%s)"),
            bAlreadySet ? TEXT("already set") : TEXT("updated"), *Result.Name, *IconName);
        UE_LOG(LogFactorySpawner, Display, TEXT("%s"), *Result.Summary);
        Reply(Result.Summary, FLinearColor::Green);
        return EExecutionStatus::COMPLETED;
    }

    FString IconName;
    FBlueprintIcon Icon;
    if (!ExtractBlueprintIcon(Joined, IconName, Error) ||
        (!IconName.IsEmpty() && !ResolveBlueprintIcon(World, BuildableCache, IconName, Icon, Error)))
    {
        Reply(Error, FLinearColor::Red);
        return EExecutionStatus::BAD_ARGUMENTS;
    }

    FProductionRequest Request;
    const bool bProduction = Joined.StartsWith(TEXT("plan "), ESearchCase::IgnoreCase) || Joined.StartsWith(TEXT("build "), ESearchCase::IgnoreCase);
    const bool bParsed = bProduction ? ParseProductionRequest(Joined, Request, Error)
                                      : FFactoryCommandParser::ParseCommand(Joined, Command, Error);
    if (!bParsed)
    {
        UE_LOG(LogFactorySpawner, Warning, TEXT("%s"), *Error);
        Reply(Error, FLinearColor::Red);
        return EExecutionStatus::BAD_ARGUMENTS;
    }


    int32 BeltTier = 1;
    int32 PipelineTier = 1;
    if (!Command.PowerStorageGrid)
    {
        // 按命令和已解锁等级选择传送带与管道。
        const TOptional<int32>& RequestedTier = bProduction ? Request.BeltTier : Command.BeltTier;
        if (RequestedTier.IsSet())
        {
            BeltTier = RequestedTier.GetValue();
        }
        else
        {
            BeltTier = BuildableCache->GetHighestUnlockedBeltTier(World);
        }

        BuildableCache->SetBeltClass(BeltTier);
        BuildableCache->SetLiftClass(BeltTier);

        PipelineTier = BuildableCache->GetHighestUnlockedPipelineTier(World);
        BuildableCache->SetPipelineClass(PipelineTier);

        Reply(FString::Printf(TEXT("Using Belt Tier: Mk%d, Pipeline Tier: Mk%d"), BeltTier, PipelineTier),
                                FLinearColor::Gray);
    }

    FProductionPlan Plan;
    if (bProduction)
    {
        if (!BuildProductionPlan(World, BuildableCache, Request, BeltTier, PipelineTier, Command, Plan, Error))
        {
            Reply(Error, FLinearColor::Red);
            return EExecutionStatus::UNCOMPLETED;
        }
        Result.Summary = DescribeProduction(Plan);
        UE_LOG(LogFactorySpawner, Display, TEXT("%s"), *Result.Summary);
        Reply(Result.Summary, FLinearColor::Gray);
    }
    else if (Command.PowerStorageGrid)
    {
        const FIntVector& Grid = *Command.PowerStorageGrid;
        Result.Summary = FString::Printf(TEXT("%d Power Storage units (%d x %d x %d), connected to one external pole"),
                                         Grid.X * Grid.Y * Grid.Z, Grid.X, Grid.Y, Grid.Z);
    }

    Command.BeltTier = BeltTier;
    Command.BlueprintName = MoveTemp(CustomName);
    if (Command.BlueprintName.IsEmpty())
    {
        FString BlueprintLabel = Plan.ProductLabel;
        if (Command.PowerStorageGrid)
        {
            const FIntVector& Grid = *Command.PowerStorageGrid;
            BlueprintLabel = FString::Printf(TEXT("Power Storage %dx%dx%d"), Grid.X, Grid.Y, Grid.Z);
        }
        else if (!bProduction)
        {
            TArray<FString> Labels;
            for (const FFactoryCommandToken& Row : Command.Rows)
            {
                const FString Machine = StaticEnum<EBuildable>()->GetNameStringByValue(static_cast<int64>(Row.MachineType));
                FString RowLabel = FString::Printf(TEXT("%d %s"), Row.Count, *Machine);
                if (Row.Recipe.IsSet())
                    RowLabel += TEXT(" ") + Row.Recipe.GetValue();
                if (Row.Floor > 1)
                    RowLabel += FString::Printf(TEXT(" F%d"), Row.Floor);
                Labels.Add(MoveTemp(RowLabel));
            }
            BlueprintLabel = FString::Join(Labels, TEXT(" - "));
        }
        const FString Configuration = bProduction ? Joined.Mid(Joined.Find(TEXT(" ")) + 1) : Joined;
        Command.BlueprintName = MakeAutomaticBlueprintName(BlueprintLabel, Configuration);
    }

    Result.Name = Command.BlueprintName;
    Result.bPreview = bProduction && Request.bPreview;
    if (Result.bPreview)
    {
        Reply(FString::Printf(TEXT("Blueprint name: %s"), *Command.BlueprintName), FLinearColor::Gray);
        if (!Plan.bMinimizeMaterials && !Command.MaxFootprintMeters && !Plan.Storage)
            return EExecutionStatus::COMPLETED;
    }

    if (Plan.bMinimizeMaterials)
        Reply(TEXT("Comparing construction materials for candidate layouts..."), FLinearColor::Gray);
    FBuildPlanGenerator Generator(World, BuildableCache, IconName.IsEmpty() ? nullptr : &Icon);
    if (!Generator.Generate(Command, Error, bProduction ? &Plan : nullptr, !Result.bPreview))
    {
        UE_LOG(LogFactorySpawner, Warning, TEXT("%s"), *Error);
        Reply(Error, FLinearColor::Red);
        return EExecutionStatus::UNCOMPLETED;
    }
    if (bProduction && Generator.GetStartupPowerDelta() > 0.0)
    {
        Result.Summary = DescribeProduction(Plan, Generator.GetStartupPowerDelta());
        Reply(FString::Printf(TEXT("Peak machine power with startup reserve: %.0f MW"),
                             Plan.PeakPowerMW + Generator.GetStartupPowerDelta()), FLinearColor::Gray);
    }
    Result.MaterialSummary = Generator.GetMaterialSummary();
    if (!Result.MaterialSummary.IsEmpty())
        Reply(Result.MaterialSummary, FLinearColor::Gray);
    if (Result.bPreview)
        return EExecutionStatus::COMPLETED;

    Result.Path = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(Blueprints->GetSessionBlueprintPath(), Result.Name + TEXT(".sbp")));

    if (Command.PowerStorageGrid)
    {
        UE_LOG(LogFactorySpawner, Display, TEXT("Blueprint generated: %s. %s"), *Result.Name, *Result.Summary);
    }
    else
    {
        UE_LOG(LogFactorySpawner, Display, TEXT("Blueprint generated: %s (%d rows)"),
               *Command.BlueprintName, Generator.GetBuiltRowCount());
    }
    Reply(FString::Printf(TEXT("Blueprint generated: %s"), *Command.BlueprintName), FLinearColor::Green);
    return EExecutionStatus::COMPLETED;
}
