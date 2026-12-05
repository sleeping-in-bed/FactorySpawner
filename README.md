# FactorySpawner

FactorySpawner 是《幸福工厂》的自动工厂蓝图 Mod。输入目标产量或指定机器台数后，它会选配方、排楼层、接好传送带、管道和电线，再把结果保存到当前存档的蓝图库。可以限制整张蓝图的占地，也可以在候选布局里选建材用量最少的一种。

## 开发约定

### 目录和重要文件

下面列出仓库中的主要目录和关键入口。

维护这棵树时，只列目录和能说明职责、调用入口或构建方式的代表文件。新增普通实现文件、头文件或测试时，用所属目录的说明表达它的归属。只有目录边界、关键入口或构建方式变化时才更新文件树。

~~~text
FactorySpawner/
├── FactorySpawner.uplugin
├── Config/
├── Content/
├── Images/
├── Resources/
├── Source/
│   └── FactorySpawner/
│       ├── FactorySpawner.Build.cs
│       └── Private/
│           ├── FactorySpawner.cpp
│           ├── BuildPlanTypes.h
│           ├── Commands/
│           │   ├── FactorySpawnerChat.cpp
│           │   ├── FactoryCommandParser.cpp
│           │   └── BlueprintHttpServer.cpp
│           ├── Production/
│           │   ├── ProductionSolver.h
│           │   ├── ProductionSolver.cpp
│           │   ├── ProductionPlan.cpp
│           │   └── BuildableCache.cpp
│           ├── Layout/
│           │   └── ProductionLayout.cpp
│           ├── Logistics/
│           │   ├── LogisticsPlan.cpp
│           │   ├── ProductionLogistics.cpp
│           │   ├── GeneratorPipes.cpp
│           │   └── Supermarket.cpp
│           ├── Blueprints/
│           │   ├── BuildPlanGenerator.cpp
│           │   ├── BlueprintMeasurement.cpp
│           │   └── BlueprintSave.cpp
│           └── Tests/
├── Tests/
│   └── ProductionSolver/
│       ├── CMakeLists.txt
│       └── ProductionSolverTest.cpp
├── README.md
├── COMMANDS.zh-CN.md
└── LICENSE
~~~

| 目录或文件 | 职责 |
| --- | --- |
| `FactorySpawner.uplugin` | 声明插件名称、版本、运行时模块和 SML 依赖。 |
| `Config` | Unreal 和 Alpakit 的配置。`PluginSettings.ini` 把 `Resources` 带入发布包。`AccessTransformers.ini` 用于声明游戏 C++ 成员的访问规则，目前只有节标题。 |
| `Content` | 游戏加载的 Unreal 资产。`RootGameWorld_FactorySpawner.uasset` 在存档加载时注册聊天命令。 |
| `Images`、`Resources` | 分别存放 README 的演示图和游戏 Mod 列表的图标。 |
| `Source/FactorySpawner`、`FactorySpawner.Build.cs` | Unreal 模块源码。`Build.cs` 声明 Unreal、FactoryGame 和 SML 等编译依赖。 |
| `Private`、`FactorySpawner.cpp`、`BuildPlanTypes.h` | `Private` 收纳模块内部的头文件和实现，按职责将对应的 `.h` 和 `.cpp` 放在一起。`FactorySpawner.cpp` 注册模块并清理服务。`BuildPlanTypes.h` 放机器类型和命令数据等共用结构。有其他 Unreal C++ 模块需要引用的接口时再设 `Public`。 |
| `Commands` | `FactorySpawnerChat.cpp` 接聊天和命令文件，`FactoryCommandParser.cpp` 解析手动机器排。`BlueprintHttpServer.cpp` 接本机 API 请求，将任务排入同一个游戏内执行入口。 |
| `Production` | `BuildableCache.cpp` 查询已解锁的建筑和配方，`ProductionPlan.cpp` 把 Unreal 的数据转给求解器。`ProductionSolver.h/.cpp` 用标准 C++ 定义输入输出并计算配方、台数、时钟和流量。 |
| `Layout` | `ProductionLayout.cpp` 读取机器尺寸、接口和净空，拆分机器排、分配楼层、计算位置并给出候选布局。 |
| `Logistics` | `LogisticsPlan.cpp` 分配各出口和入口之间的流量。`ProductionLogistics.cpp` 实际搭建带、管和电路。`GeneratorPipes.cpp` 处理发电机流体管网，`Supermarket.cpp` 处理仓储和补货线路。 |
| `Blueprints` | `BuildPlanGenerator.cpp` 串起试搭、选方案和生成。`BlueprintMeasurement.cpp` 测量完工布局和材料，`BlueprintSave.cpp` 通过游戏接口保存。名称、图标和蓝图说明也归在这里。 |
| `Private/Tests`、`Tests/ProductionSolver` | 前者使用 Unreal 自动化测试覆盖命令和游戏侧逻辑。后者是标准 C++ 的独立测试，`CMakeLists.txt` 用 CMake 编译 Mod 使用的同一份求解器，`ProductionSolverTest.cpp` 验证纯计算结果。 |
| `README.md`、`COMMANDS.zh-CN.md`、`LICENSE` | 分别维护使用说明和开发规格、物品及配方 ID 对照、许可条款。 |

### 编码与注释规范

1. 注释用简体中文。代码标识符、Unreal API 名、命令参数、协议字段名和必要的英文术语沿用原文。
2. 每个结构体、类、枚举及其字段、枚举值都用 `///` 说明用途和含义。涉及尺寸、流量、功率、时间、数量或外部字段时，写明单位、字段映射和取值约束。
3. 每个具名 C++ 函数或方法的定义上方用 `///` 写中文文档注释，包括构造函数、析构函数、私有方法、覆写方法和测试函数。说明它做什么，必要时写明输入约束、输出、失败条件和副作用。有单独头文件声明的接口，可以在那里说明调用者需要知道的约定。
4. 函数内部用 `//` 解释局部决策、设计原因和业务约束。重点写清游戏线程、Unreal 对象生命周期、临时建筑清理、坐标换算、流量精度和布局取舍。
5. 测试注释说明验证的场景、边界和预期结果。断言已经能直接表达的判断交给断言本身。
6. 改代码时一起更新注释。删掉过时、错误和重复的说明。修改历史由 Git 记录。

### 构建和测试

- 将 Mod 放在 SML 工程的 `Mods/FactorySpawner`，在该工程中编译并用 Alpakit 打包。Unreal 自动化测试覆盖命令解析、配方求解、限宽拆排、布局成本和超市流量分配。
- 在仓库根目录运行以下命令，验证配方选择、台数、时钟、进出料和启动库存。需要 CMake 和支持 C++20 的编译器。

```sh
cmake -S Tests/ProductionSolver -B /tmp/factoryspawner-production-tests
cmake --build /tmp/factoryspawner-production-tests
ctest --test-dir /tmp/factoryspawner-production-tests --output-on-failure
```

- 改布局或物流时，用同样的命令在测试存档生成蓝图，核对占地、材料和连接。管网供液和断开启动电后的稳定性在实际游戏里验收。

## 使用方法

### 快速上手

载入存档，在游戏聊天框输入命令并回车。单独输入 `/FactorySpawner` 可以查看用法。各机器排、产量目标和附加选项之间用英文逗号分隔。

~~~text
/FactorySpawner 2 Smelter IngotIron, 3 Constructor IronPlate
/FactorySpawner plan Rotor=10
/FactorySpawner build Rotor=10
/FactorySpawner build Rotor=10, Motor=5
~~~

第一条按台数摆两台冶炼站和三台构筑站。`plan` 预览配方、台数、外部进出料和预计用电。`build` 生成蓝图。完成后按聊天里显示的名称，到建造菜单的蓝图栏查找。

放下蓝图后，按标牌接入原料、水或其他流体，再接通标为 `FACTORY POWER IN` 的电线杆。给成品和副产物留出畅通的出口。供液入口需要有足够扬程。

[COMMANDS.zh-CN.md](COMMANDS.zh-CN.md) 仅维护游戏物品的中英文名、形态、物品 ID 和配方 ID 对照表。命令语法、参数、示例和操作说明统一维护在本 README。加新物品或更正 ID 时更新对照表，加新命令或改用法时更新这里。

![蓝图示例截图](Images/screenshot.PNG)

### 按台数生成机器排

格式为 `/FactorySpawner 台数 机器类型 [配方] [时钟百分比] [floor=N], ...`。方括号内可省略。每组台数为正整数，配方位置接收一个词元，优先填写配方 ID。指定了配方的制造设备可以填写大于 0 且小于 100 的时钟百分比，例如 `75%`，省略时使用默认时钟。`floor=N` 放在机器组末尾，范围 1–8，默认第 1 层。

| 设备 | 机器类型参数 |
| --- | --- |
| 冶炼站 | `Smelter` |
| 构筑站 | `Constructor` |
| 装配站 | `Assembler` |
| 铸造站 | `Foundry` |
| 制造站 | `Manufacturer` |
| 精炼站 | `Refinery`、`OilRefinery` |
| 混料站 | `Blender` |
| 灌装站 | `Packager` |
| 转化站 | `Converter` |
| 粒子加速站 | `ParticleAccelerator`、`Accelerator`、`HadronCollider` |
| 量子编码站 | `QuantumEncoder`、`Encoder` |
| 生物质燃烧炉（传送带供料） | `BiomassGenerator` |
| 煤炭发电机 | `CoalGenerator` |
| 燃油发电机 | `FuelGenerator` |
| 核电站 | `NuclearReactor`、`NuclearPowerPlant` |

~~~text
/FactorySpawner 3 Assembler Rotor 75%, 2 Constructor IronRod floor=1, beltTier 3
/FactorySpawner 2 Smelter IngotIron, 3 Constructor IronPlate, beltTier 3
/FactorySpawner 2 Smelter IngotIron floor=1, 3 Constructor IronPlate floor=2, beltTier 3
/FactorySpawner 12 Smelter, 10 Constructor, 5 Foundry, 10 Constructor, 4 Assembler, 3 Manufacturer
~~~

末条命令使用了示例截图中的机器排，全部省略了配方。手动排机器还支持 `floorHeight`、`beltTier`、`maxFootprint`、`portSide`、`noFoundations`、`noSigns`、`name`、`icon` 和燃油发电机使用的 `fuel`。

### 蓄电池阵列

~~~text
/FactorySpawner powerStorage 8x8x8, name 蓄电池塔 8x8x8
~~~

三个数字依次表示每排台数、每层排数和楼层数。示例生成 512 台蓄电池，总储能 51,200 MWh。蓄电池按 6 米间距铺开，每层蛇形接线，跨层电线沿楼板外侧连接。放下蓝图后，把电网接到底层标有 POWER STORAGE 的电线杆。

默认铺设楼板和顶盖，按蓄电池和接线高度计算层距。支持使用 `floorHeight` 指定最小层距、`maxFootprint` 限制含外侧电线杆的占地、`portSide` 指定接电侧，也支持 `noFoundations`、`noSigns`、`name` 和 `icon`。单张阵列最多 8,192 台。

### 按产量规划产线

`plan` 和 `build` 的目标写成 `物品=每分钟产量`，产量可以是正小数。固体单位为件/分钟，液体和气体单位为 m³/分钟。物品可用当前游戏语言的显示名、短 ID 或完整类名，例如 `转子`、`Rotor`、`Desc_Rotor_C`。名称重合时用 ID。`floor` 按配方定位，选了替代配方就填写该替代配方的 ID。

| 参数 | 用途 |
| --- | --- |
| `Rotor=10` | 每分钟产 10 个转子，可同时指定多个产物。 |
| `import IronScrew` | 从外部输入螺丝。矿石等原始资源默认外供。 |
| `recipe Rotor=Alternate_Rotor` | 为转子手动指定钢制转子配方。 |
| `recommendedAlts`、`pureAlts`、`complexAlts` | 启用可叠加的替代配方预设。 |
| `allowLockedRecipes` | 允许本条命令手动指定或所选预设使用未解锁配方。游戏内的解锁状态仍由存档管理。 |
| `export HeavyOilResidue` | 将指定副产物外送，并从厂内回用中排除。 |
| `floor Rotor=2` | 将使用 `Rotor` 配方的机器固定在第 2 层，范围 1–8。 |
| `floorHeight 32` | 相邻楼层最小间距，范围 16–64 米。按台数默认 32 米，按产量省略时按设备净空排布。 |
| `beltTier 3` | 主传送带和升降机使用 Mk.3，范围 1–6。省略时用已解锁的最高等级。管道独立选择等级。 |
| `compact` | 使用紧凑间距和净空，尝试更小的布局。 |
| `vertical`、`maxHeight 120` | 尝试垂直布局并限制完工总高度。`maxHeight` 需要和 `vertical` 一起用，单位为正整数米，默认 120 米。 |
| `maxFootprint 100x100` | 限制建成后蓝图的宽 × 长，使用两个正整数米。机器、地基、端口、管道、传送带、升降机和配套设施均计入。 |
| `minMaterials`、`minMaterials IronPlate` | 比较试搭成功的候选。后者优先选铁板用量最少的方案。 |
| `portSide left` / `portSide right` | 指定对外输入、输出和接电点放哪侧，默认右侧。 |
| `noFoundations` | 省略楼层地基、接口平台和顶盖。 |
| `noSigns` | 省略接口和仓储标牌。 |
| `noValves` | 省略产线分流支路的限流阀，保留管路和所需增压泵。 |
| `burnFuel`、`burnResidualFuel` | 用厂内产出的普通燃料发电，或把剩余重油残渣炼成燃料后发电。两项选一，需要已解锁的发电设备。 |
| `sink PolymerResin` | 满足厂内用料后，将该物品的净产出全部送入 AWESOME 回收器。可指定多种物品，也可与目标产量组合，例如 `Fabric=800, sink Fabric`。 |
| `sink HeavyOilResidue as PetroleumCoke` | 将剩余重油残渣转成石油焦再回收，需要已解锁的石油焦配方和回收器。 |
| `sink PolymerResin as Fabric` | 用聚酯织物配方和水消耗剩余聚合树脂，再将制成的纤维织物送入 AWESOME 回收器。超市中各产线就地制布，可共用回收器。 |
| `supermarket` | 启用超市蓝图，按成品分产线，集中入库存放。 |
| `storage standard` / `storage industrial` | 选择超市的集装箱，默认工业级。 |
| `supply OreIron=270` | 在超市模式下，为外接铁矿指定每分钟 270 个的计划供料量。 |
| `name 我的产线`、`icon IronPlate` | 指定蓝图名称和图标，也适用于按台数生成。 |

~~~text
/FactorySpawner plan IronPlateReinforced=5
/FactorySpawner plan SpaceElevatorPart_12=1
/FactorySpawner build Motor=20, Stator=10, import SteelPipe, floorHeight 40
/FactorySpawner build Rotor=10, recipe Rotor=Rotor, floor Rotor=2
/FactorySpawner build Plastic=20, export HeavyOilResidue
/FactorySpawner build IronPlateReinforced=10, compact, noFoundations, noSigns
/FactorySpawner build IronPlateReinforced=100, compact, noFoundations, noSigns
/FactorySpawner build IronPlateReinforced=100, compact, beltTier 4, maxFootprint 100x100
/FactorySpawner build SpaceElevatorPart_12=10, vertical, maxHeight 1000, noFoundations
~~~

`SpaceElevatorPart_12=1` 表示每分钟产 1 个 AI 拓展伺服器。`plan` 带占地限制、超市或省材料选项时，也会试搭布局并测量。用下面一对命令分别查看建材和保存蓝图。

~~~text
/FactorySpawner plan IronPlate=60, IronRod=30, IronScrew=120, beltTier 1, noFoundations, minMaterials IronPlate
/FactorySpawner build IronPlate=60, IronRod=30, IronScrew=120, beltTier 1, noFoundations, minMaterials IronPlate
~~~

### 替代配方预设

| 参数 | 配方 |
| --- | --- |
| `recommendedAlts` | 铸铁螺丝、坚固钢锭、氧化铝匀浆、高纯度铝锭、热交换器、冷却装置、传统电池、硝基火箭燃料、镀层铁桶、重型封闭式框架、热熔框架、重油残渣、稀释燃油、聚酯织物、混合涡轮燃油、再生塑料、再生橡胶、钢管混凝土梁、钦金电路板、塑料AI限制器、绝缘晶体振荡器、晶体计算机、超状态计算机、混合型铀棒、电磁连接杆、铀燃料单元、富铀、速成型钚棒、钚燃料单元、涡轮钻石、暗物质捕获器、电磁马达、涡轮电磁马达 |
| `pureAlts` | 高纯度铁锭、高纯度铜锭、热压铜板、塑性混凝土、纯石英晶体、高纯度钦金锭 |
| `complexAlts` | 拼接铁板、铁制电线、熔合急速电线、镀层铁板、镀层电缆、电解制铝、粗制二氧化硅、复合铝外壳、铜制转子 |

第一条用原版混凝土覆盖高纯度组的塑性混凝土，铜板仍可用热压配方。第二条叠加三组预设。预览和保存后的蓝图说明会列出选中的替代配方。高纯度组增加的用水计入外部输入。

~~~text
/FactorySpawner plan Cement=60, CopperSheet=30, pureAlts, recipe Cement=Concrete
/FactorySpawner build IronScrew=60, IronPlateReinforced=10, recommendedAlts, pureAlts, complexAlts
~~~

将涡轮燃油精炼站和灌装机固定在一楼，可以缩短低流量燃油的充管时间。以下示例还导入重油残渣，并指定钢桶和钢锭配方。若压缩煤或桶装涡轮燃油的配方也尚未解锁，可追加 `recipe CompactedCoal=Alternate_EnrichedCoal` 或 `recipe TurboFuel=PackagedTurboFuel`。

~~~text
/FactorySpawner build TurboFuel=9.375, import HeavyOilResidue, recipe LiquidTurboFuel=Alternate_TurboHeavyFuel, recipe FluidCanister=Alternate_SteelCanister, recipe SteelIngot=IngotSteel, allowLockedRecipes, floor Alternate_TurboHeavyFuel=1, floor PackagedTurboFuel=1, compact, beltTier 4, minMaterials
~~~

### 发电和副产物处理

以下燃煤示例分别生成同层两排机组、两层各一排机组。每排 5 台在 100% 时钟下需要 75 煤/分钟和 225 m³ 水/分钟，额定发电 375 MW。原煤和水按标牌从外部接入。

~~~text
/FactorySpawner 5 CoalGenerator, 5 CoalGenerator
/FactorySpawner 5 CoalGenerator floor=1, 5 CoalGenerator floor=2, floorHeight 64
/FactorySpawner 5 CoalGenerator floor=1, 5 CoalGenerator floor=2, name 双层煤电厂
/FactorySpawner 2 BiomassGenerator floor=1, 2 BiomassGenerator floor=2, 2 BiomassGenerator floor=3, 2 BiomassGenerator floor=4, 2 BiomassGenerator floor=5, floorHeight 16, beltTier 1, name Biomass Power Tower x10
/FactorySpawner 4 FuelGenerator floor=1, 4 FuelGenerator floor=2, fuel RocketFuel, floorHeight 32, name Rocket Fuel Tower
/FactorySpawner 1 NuclearReactor floor=1, 1 NuclearReactor floor=2, floorHeight 48, name Nuclear Tower
~~~

`fuel` 用来选择手动指定的燃油发电机的设计燃料，可填写 `Fuel`、`Turbofuel`、`LiquidBiofuel`、`RocketFuel` 或 `IonizedFuel`，默认 `Fuel`。选项决定管网规划和标称流量，玩家按标牌供应对应燃料。火箭燃料是气体，跨楼层仍可直接沿管路输送。核电按铀燃料棒估算燃料和废料，两条固体物流和供水管分别接出。

用 `burnFuel` 或 `burnResidualFuel` 让炼油产线在厂内发电。先用外电启动精炼站和泵，等管道充液后再测产量和发电。下面的塑料和橡胶联产按每分钟 480 m³ 原油规划，副产重油残渣和燃料在厂内使用。`LiquidFuel=640` 示例按每分钟 960 m³ 原油、640 m³ 燃料、480 个聚合树脂规划，32 台发电机额定合计 8,000 MW。预留畅通的树脂出口。

~~~text
/FactorySpawner build Plastic=255, Rubber=65, recipe Plastic=Plastic, recipe Rubber=Rubber, burnResidualFuel, compact, beltTier 3, minMaterials
/FactorySpawner build LiquidFuel=640, recipe LiquidFuel=LiquidFuel, burnFuel, compact, noFoundations, beltTier 3, minMaterials
/FactorySpawner build LiquidFuel=640, recipe LiquidFuel=LiquidFuel, burnFuel, compact, beltTier 4, maxFootprint 100x100
~~~

下面的命令依次演示回收聚合树脂、每分钟将 20 m³ 重油残渣转为 60 个石油焦回收、用同一批残渣发电，以及同时回收聚合树脂和二氧化硅。

~~~text
/FactorySpawner build HeavyOilResidue=40, recipe HeavyOilResidue=Alternate_HeavyOilResidue, sink PolymerResin
/FactorySpawner build PolymerResin=130, recipe PolymerResin=Alternate_PolymerResin, sink HeavyOilResidue as PetroleumCoke
/FactorySpawner build PolymerResin=130, recipe PolymerResin=Alternate_PolymerResin, burnResidualFuel
/FactorySpawner build HeavyOilResidue=40, AluminaSolution=120, recipe HeavyOilResidue=Alternate_HeavyOilResidue, recipe AluminaSolution=AluminaSolution, sink PolymerResin, sink Silica
~~~

### 超市蓝图

超市把成品送入底层集装箱，从上层的独立产线补货。可以用 `supply` 声明计划供料量，按较低的供料速度补满箱子。`supply` 要填实际外供的物品，外供半成品先用 `import` 声明。未在厂内用完的流体副产物需要用 `export` 指定出口。液体成品可先桶装再入库。

~~~text
/FactorySpawner plan IronPlate=120, IronRod=60, IronScrew=240, supermarket, supply OreIron=270, beltTier 4
/FactorySpawner build IronPlate=120, IronRod=60, IronScrew=240, supermarket, supply OreIron=270, beltTier 4
/FactorySpawner build Plastic=20, supermarket, storage standard, export HeavyOilResidue
~~~

### 蓝图命名和图标

用 `name` 设置自定义名称，支持中文和空格，最长 80 个字符。在同一存档再次生成同名蓝图会覆盖原蓝图，名称比较忽略大小写。`icon` 接受物品 ID 或游戏图标名。`setIcon` 修改当前存档里已有蓝图的图标。`StorageIndustrial` 和 `StorageStandard` 分别是工业级和普通集装箱图标。

~~~text
/FactorySpawner build IronPlate=60, IronRod=30, IronScrew=120, name 基础铁件工厂
/FactorySpawner build Rotor=4, icon IronPlate
/FactorySpawner 2 CoalGenerator, icon Coal
/FactorySpawner setIcon StorageIndustrial, name 我的超市
~~~

### 文件命令与本机 HTTP

在单人存档中，把一条 UTF-8 命令保存在游戏 `Saved/FactorySpawner/Commands` 目录中。Windows 默认位置为 `%LOCALAPPDATA%\FactoryGame\Saved\FactorySpawner\Commands`，游戏使用自定义 `Saved` 目录时以该目录为准。文件可换行、可省略 `/FactorySpawner` 前缀，最大 64 KiB。用 `/FactorySpawner run File.txt` 执行。

本机 HTTP 随单人存档启动，默认端口 8765，可以用游戏启动参数 `-FactorySpawnerHttpPort=8766` 修改。提交命令后用返回的任务 ID 查询结果。

~~~powershell
$api = 'http://127.0.0.1:8765'
$body = @{ command = 'build IronPlate=80, compact, beltTier 1, minMaterials' } | ConvertTo-Json
$job = Invoke-RestMethod -Method Post -Uri "$api/blueprints" -ContentType 'application/json; charset=utf-8' -Body $body
Invoke-RestMethod -Uri "$api/blueprints/status?id=$($job.id)"
~~~

如果结果为 `queued`，用同一个 ID 继续查询，直到 `completed` 或 `failed`。完成后可从响应读到名称、路径、摘要和材料清单。`plan` 返回 `preview: true`，蓝图路径为空。失败时查看 `error`。

### 通过 HTTP 生成蓝图的操作规则

1. 用户要求生成蓝图时，默认通过当前正在游玩的游戏实例的 HTTP 接口执行。先确认目标存档，再把蓝图直接生成到该存档的蓝图库。启动隔离实例、切换存档、重启游戏或更新 Mod，均需用户明确要求。
2. 复杂产线先在当前实例用 `plan` 试算。遇到未解锁的中间配方，优先用 `allowLockedRecipes` 配合 `recipe 产物=配方` 显式指定。`allowLockedRecipes` 只作用于本次命令中的手动配方和已选预设，游戏内的解锁状态由存档管理。
3. 当前版本缺少所需功能时，说明缺的是哪个参数或功能，以及它会怎样影响这张蓝图。降级副产物处理、改用其他配方或改成其他蓝图类型，先征得用户同意。
4. 新蓝图使用有意义的名称。用户要求替换已有蓝图时，直接用同名生成覆盖。仅在用户明确要求时备份旧蓝图。
5. 生成后核对 HTTP 任务状态、存档和实际蓝图文件。回复时给出蓝图名和实际执行的完整命令。产量来自试算时，标为设计产量或估算值。

### 在线生成命令

在[《幸福工厂》在线规划器](https://uniquesimon.github.io/satisfactory-planner/)设计产线，复制生成的命令，再到游戏聊天框粘贴执行。

## 技术实现

本节记录项目已经实现的规则。修改规则时，沿着对应命令入口核对默认值、单位、出错条件和生成结果，再更新本节。

### 命令入口和执行

- SML 在载入存档时从 `RootGameWorld_FactorySpawner.uasset` 注册 `/FactorySpawner`。聊天命令、`run` 读取的文本和 HTTP 任务共用游戏线程上的命令执行入口。入口清除前缀和首尾空白，将换行和制表符换成空格，再从命令中提取名称和图标。
- `plan` 先求解并返回产量和用电。占地限制、省材料或超市预览还会临时试搭并返回测量结果。`build` 和按台数命令走保存流程，`setIcon` 走已有蓝图的外观更新流程。
- 文件入口只接受 `Commands` 目录中的 `.txt` 文件名，文件正文必须非空。HTTP 在单人存档绑定 `127.0.0.1`，接受最多 64 KiB 的 JSON 请求体，必须包含非空字符串 `command`。提交成功返回 HTTP 202 和任务 ID。最多有 8 个排队任务，队列满时返回 HTTP 429。任务表保留最多 64 条记录，超过时优先移除最早的已完成记录。
- HTTP 在游戏线程依次执行任务。关档时清理该存档的 API 路由和任务状态，任务只持有原存档命令对象的弱引用。查询未知或过期的 ID 返回 HTTP 404。执行失败通过 `status: failed` 和 `error` 返回。

### 配方选择与产线计算

- 配方和设备数据来自当前存档的配方系统。根据配方耗时把每批数量换算成每分钟流量，游戏中的流体数量另除以 1,000，统一为 m³/分钟。物品和配方用内部 ID 做匹配，显示名用于输入和输出。显示名对上多个 ID 时要求调用方给出具体 ID。
- 配方优先级为手动 `recipe` → `complexAlts` → `pureAlts` → `recommendedAlts` → 默认配方。参数顺序不改变优先级。默认优先使用可供该产物的普通配方。预设配方不可用时按优先级回退。`allowLockedRecipes` 只把手动指定和所选预设的候选配方加入本次计算。矿石等基础资源默认外供，确实要用矿物转化配方时显式指定。
- 普通产线对所有目标统一平衡进出料，可共用上游机器。每轮计算所需生产量和可回用副产物，重复直到流量收敛。显式 `import` 的物料从外部供给，显式 `export` 的副产物留给外部。无法收敛或某条生产链无法启动时，返回缺料、循环无法启动或物料平衡未收敛的错误。
- 求解得到每种配方需要的总运行倍率后，再按满载流量和单条带、管的容量向上取整机器台数，把总倍率均摊到每台。单台时钟低于游戏允许的最低值时返回错误。普通制造排最多放 6 台，输入或输出越接近带、管容量，每排放的机器越少。
- 末端成品和连续外送或回收的主产物按稳态目标设定时钟。确认带管、共用入口和副产物出口有余量后，提高上游机器时钟，最高到 100%。回用循环和有专门流量分组的燃油电站保留各自的时钟设置。入口牌写稳态满载需求，自定义供料量单列在蓝图说明中。生成后的峰值用电计入提速后的时钟。
- 再生塑料和再生橡胶互相依赖时，每台相关精炼站会预填 10 批启动用的塑料或橡胶，并计入建造成本。管线和电力就绪后先回供循环，余量再去其他产线、出料口或回收器。

### 楼层、尺寸和候选方案

- 机器排记录包含机器类型、配方、台数、进出流量和位置。布局用游戏里测得的机器尺寸和净空排布楼层。拆排时保留配方和单机时钟，按各段台数分摊进出流量。物流直接使用排布后的记录。
- 通过临时建筑读取机器外形和接口位置。紧凑布局还使用建筑硬净空计算间距。高度超过 12 米且未指定楼层的设备会尝试集中在设备层。显式指定的楼层优先保留。
- 带地基时按 8 米地基网格排布。普通产量布局按设备、物流的高度再预留 1.5 米顶部净空并向上取整到整米。紧凑布局根据一排是否使用管道，分别预留 0.75 米或 0.4 米顶部净空。紧凑且无地基时可以按 0.25 米调整层高。用户给出的 `floorHeight` 是最低要求，机器或走线更高时增加层距。
- 设置 `maxFootprint` 后，宽排可以拆成短排，进出料按各排台数分配，自动排布可以增加楼层。布线完成后，用整张蓝图的实际长宽检查 `maxFootprint`，用实际高度检查 `vertical` 的高度限制。
- 比较候选时先在游戏中临时搭建，再测占地、楼层、带长和建材。`minMaterials 物品` 先比较该物品数量，然后按建材总件数、带长和占地比较。只指定 `minMaterials` 时从建材总件数比较。保存时重建胜出的候选，省材料模式还会复核材料清单与试搭结果是否相同。试搭结束或中途失败时清理临时建筑。

### 传送带、分流器和升降机

- 物流对每种物料分别分配出口和入口的流量，再据此搭建传送带或管道。优先预留循环启动所需的内部进料，最后把剩余产出送到回收器。超市的产线各自分配进出料，共用回收器可以接收各条产线的余量。
- 跨层线路按接口位置选择较短的路线。传送带、升降机和管道可以穿过机器、地基和其他线路。水泵、管道分段和供电按实际路线计算。
- 默认使用当前存档已解锁的最高传送带等级。Mk.1–Mk.6 的标称运力依次为 60、120、270、480、780、1,200 件/分钟。`beltTier` 同时选择主带和升降机等级。只有支路耗料恰好等于某个可用的较低带速时，才用低等级短带限制该支路。
- 手动机器排按命令顺序匹配固体物流。每个入口优先寻找前面最近一排中同种物料且尚未占用的出口，每个出口只接一个入口。没有匹配的接口留作外接。常规生产蓝图按照计划流量，给每种物料分配来源、消费者和外部接口，按运力拆带。
- 同层传送带直接连接接口。跨层使用升降机，按两端接口的位置、方向和占地比较候选路线。多段升降机错开布置，由短传送带接续。
- 同一排的单台机器可直连，多台同速机器用二路或三路分流，机器较多时递归分组。不同耗料量的支路按需求分配，例如 30、15、15 件/分钟可以先二分，再把其中一半二分。先尝试用二分、三分精确配比，再考虑较短分流树近似。小比例支路可以多分几级，例如 125 和约 6.6 件/分钟可采用 17∶1。
- 足够长且单台耗料可用较低带速精确限定的机器排，会尝试串联方案，从主干逐台取料。五台同速机没有合适的限流方案且主干容得下六份流量时，可以六等分，五份供机器、一份回流。实际分流还受输入量和支路库存影响。

### 管道、阀门和扬程

- 液体和气体走独立管路，按物料和每分钟流量规划。配方管路按当前解锁管道等级使用 Mk.1 的 300 m³/分钟或 Mk.2 的 600 m³/分钟。超出单管容量时拆成多条。发电机按建筑的满载耗量和管道的实际流量上限分组。
- 同层连接按接口方向走管。跨层用管井和管接头接入、穿层、接出。限宽布局按竖向跨度和泵位余量预留空间，互不重叠的跨度可复用井位。长段按约 45 米间距加中间接头，给管道两端的转弯留空间。
- 向上输送液体时检查扬程。普通连接的起始规划余量是 6.5 米，跨过该高度时按可用型号插入增压泵。泵后的规划余量分别为 Mk.1 的 17 米、Mk.2 的 45 米，已扣除留给转弯、接头的余量。带电的泵接入工厂内部电路。气体管道沿同样的线路规划，提升高度时无需安装泵。
- 单个流体来源有多个流向时，普通产线在适用的分支按设计流量安装限流阀。厂内发电的燃料在限宽方案中参与该限流规则，不限宽方案的厂内燃料分支保持开放。`noValves` 关闭这项支路限流。阀门设定的是上限，现场供液仍取决于入口扬程、供量、管内存量和出口是否畅通。

### 发电与回收

- 生物质发电机按固态生物燃料的满载消耗和传送带运力分组。每组从最低层外侧单独接入。使用 Mk.1 时每路最多供 15 台，Mk.2 时最多 30 台。煤和核燃料棒走固体入口，核废料走独立固体出口。燃煤、燃油和核电使用的流体按满载流量分配管路。同种流体可在容量允许时共用一路。限宽布局还按楼层拆分发电管路，厂内燃料优先接同层来源。
- `burnFuel` 使用本厂生成的普通燃料，`burnResidualFuel` 用已解锁的残渣燃料油配方处理厂内的剩余重油残渣。发电机台数根据燃料热值、每分钟供应量和单台额定功率向上取整。蓝图说明同时显示机组额定功率和按供油量估算的可持续功率。燃料不足以让所有机组满载时，实际发电可能间歇波动。首次启动先给炼油设备和泵接外电。
- `sink` 按目标产量规划产线，满足厂内用料后，把指定物料的净产出全部送去回收。同一个物料选择回收或外送，回收需要游戏允许回收该固体。重油残渣可按指定规则转成石油焦再回收。多种固体余量按总流量和带速分配回收器，可合流到同一台。回收器接入内部电网，其耗电计入预计峰值。

### 超市蓝图

- 每种目标成品独立求解所需的上游机器。例如铁板和转子的产线各自产出内部所需的铁板。共享的是外部原料入口。仓库在最低层，其上设配送层和生产层。机器、分流器、合流器和横向物流放在仓库上方。
- 每条产线的固体成品及未指定外送的固体副产物入库。一个箱子只存一种物品，同种物品超过一条带的运力时可分多个箱子。箱子同向摆放，前方留取货通道，进料口由上面的升降机接入。默认用工业级集装箱，`storage standard` 改用普通箱。每箱两侧各有一块 2 × 2 米标牌，显示物品名称和图标。
- 每条外供线路按满载总需求或用户指定的 `supply` 规划，对各消费产线用二路、三路分流尽量均分。例如三条线共用 270 铁矿/分钟，三条都在取料时各约 90。固体入口可用所选 `beltTier` 或更低等级的带速精确匹配计划流量时采用该级带，其他速率由外部供应。箱子装满后，回堵让固体分流继续向有需求的支路送货。
- 机器按满载目标配置。`supply` 较低时补货会更慢，预览按初始分流估算补货速度。成品要以固体形式入库，剩余流体副产物需要明确出口。超市的厂内固体回收沿用普通产线规则。厂内燃料发电用普通生产模式。

### 对外接口、电网与蓝图保存

- 普通蓝图在 `portSide` 指定的一侧集中放对外端口。进料和出料分别成组，中间留对外电线杆。标牌写出物料和设计速率。超市的外部物流和接电位在仓库上方。`noSigns` 省略标牌，保留物流和接电。带地基布局会建接口平台并封顶。
- 机器排、电力设施、增压泵和回收器接入内部电网。长距离电线路径按约 75 米分段设置中继电杆，玩家到场后从外部电线杆接通。
- 自动名称取自目标产物和每分钟产量，或手动机器排的描述，再拼接命令配置的短哈希。`icon` 不参与自动名称计算。生成同名蓝图时保留已有名称、图标和颜色，显式 `icon` 可覆盖外观。新蓝图默认优先用箱子、发电机或单一主产物的图标。选择集装箱图标会使用深绿色底色。
- 蓝图通过游戏的蓝图子系统写入当前存档的蓝图库。生成说明记录实际选中的替代配方、外部输入、成品和副产物、预计峰值用电或发电。重建时刷新旧的自动说明，保留此前写在自动说明前的手写备注。`setIcon` 单独写入外观配置并刷新游戏里的显示。
- 已经放下的机器、带和管道使用游戏原版建筑类，卸载 Mod 后仍会保留。生成蓝图时仍可能用到当前未解锁的机器或建筑，实际可建造条件以当前存档为准。

## Discord 反馈

<https://discord.gg/Yzgw9yQK>

## 赞助

如果你喜欢这个模组，欢迎自愿支持原作者继续为《幸福工厂》开发工具。

[通过 PayPal 赞助原作者](https://www.paypal.com/donate/?hosted_button_id=883ATSZP7JLPS)
