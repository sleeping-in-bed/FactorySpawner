# Factory Spawner

https://ficsit.app/mod/FactorySpawner

**2.3.0 版 · 适配《幸福工厂》1.2（2026-06-15）**

- 适配《幸福工厂》1.2 和 SML 3.12（虚幻引擎 5.6）。

**2.2.0 版 · 发布于 2025-12-24**

使用 [MIT 许可证](LICENSE)。

## 2.2.0 新增功能

- 支持燃煤发电机、燃油发电机和核电站。
- 可以用游戏内显示名称或内部 ID 指定配方。例如，`IronIngot` 和 `IngotIron` 都可用于指定铁锭配方。

## 2.1.0 新增功能

- 支持传送带升降机，方便生成紧凑的多层蓝图。升降机等级与传送带一致。
- 新增打包机、转换器、粒子加速器和量子编码器。

## 2.0.0 新增功能

- 支持通过游戏内聊天命令生成蓝图。
- 自动使用已解锁的最高传送带等级（Mk.1–Mk.6）。
- 解锁二级管道后自动使用二级管道。
- 可通过 `beltTier {number}` 手动指定传送带等级。

---

**Factory Spawner** 是《幸福工厂》的自动蓝图生成模组。输入目标产量或机器数量，模组会安排机器和配方，接好传送带、管道和电线，再把成品布局保存为游戏蓝图。

- 按产量规划整条产线，也可以按台数和楼层指定机器。
- 自动放置分流器、合流器和升降机，连接产线与对外接口。
- 自动铺设内部电线，留出对外接电点。

---

# 使用方法

[中文命令手册与物品对照](COMMANDS.zh-CN.md)

## 快速上手

打开游戏内聊天框，输入下面的命令即可生成铁板产线。

```bash
/FactorySpawner 2 Smelter IngotIron, 3 Constructor IronPlate
```

生成的蓝图按机器排自动命名。聊天框会显示名称，可以按名称在建造菜单的蓝图栏中查找。

![蓝图示例截图](https://raw.githubusercontent.com/uniqueSimon/FactorySpawner/refs/heads/master/Images/screenshot.PNG)

## 按台数指定机器

```bash
/FactorySpawner {number} {machine type} {recipe} {underclock}
```

输入时用实际值替换花括号里的内容。

- `number` 为一排的机器台数。
- `machine type` 为机器类型。可用值包括 `Smelter`、`Constructor`、`Assembler`、`Foundry`、`Manufacturer`、`Refinery`、`Blender`、`Packager`、`Converter`、`ParticleAccelerator`、`QuantumEncoder`、`BiomassGenerator`、`CoalGenerator`、`FuelGenerator` 和 `NuclearReactor`。
- `recipe` 为可选配方，例如 `IngotIron`、`IronPlate`、`Motor` 或 `Computer`。
- `underclock` 为可选的降频百分比，必须大于 0 且小于 100。省略时使用 100%。

多排机器用英文逗号分隔。每组参数生成一排机器。

```bash
/FactorySpawner {number 1} {machine type 1} {recipe 1}, {number 2} {machine type 2} {recipe 2}
```

---

# 命令示例

下面的命令创建 **2 台熔炉**生产铁锭，再用 **3 台构造器**生产铁板，自动连接传送带和电线。

```bash
/FactorySpawner 2 Smelter IngotIron, 3 Constructor IronPlate
```

下面是截图用到的命令。机器组省略了配方参数。

```bash
/FactorySpawner 12 Smelter, 10 Constructor, 5 Foundry, 10 Constructor, 4 Assembler, 3 Manufacturer
```

## 按产量规划工厂

用 `plan` 预览输入、输出和预计机器用电，用 `build` 生成蓝图。

```text
/FactorySpawner plan IronPlateReinforced=5
/FactorySpawner build Motor=20, Stator=10, import SteelPipe, floorHeight 40
/FactorySpawner build Plastic=20, export HeavyOilResidue
/FactorySpawner plan SpaceElevatorPart_12=1
/FactorySpawner build IronPlateReinforced=10, compact, noFoundations, noSigns
/FactorySpawner build SpaceElevatorPart_12=10, vertical, maxHeight 1000, noFoundations
```

目标产量和接口流量均按分钟计算，固体用件/分钟，流体用 m³/分钟。物品可用当前游戏语言的显示名称或内部 ID，例如用 `SpaceElevatorPart_12=1` 生成每分钟生产 1 个 AI 拓展伺服器的蓝图。各设置用英文逗号分隔。

- `import Item` 从外部供应指定物品。
- `recipe Item=RecipeName` 为指定物品选择配方，可以选原版配方或替代配方。
- `export Item` 将指定物品的副产量外送，供其他工厂使用。
- `floor RecipeName=3` 把使用指定配方的机器安排到第 3 层。
- `floorHeight 48` 将最小层距设为 48 米。`beltTier 5` 选择五级传送带和升降机。
- `minMaterials` 比较各候选布局接好物流后的建材总件数，选择总件数最少的方案。`minMaterials IronPlate` 则优先比较铁板用量。用 `plan` 查看选中的材料清单，用 `build` 保存该布局。
- `compact` 根据机器高度和物流走线比较不同排布和楼层分组，优先选用占地较小的布局。各候选布局按相同配方和目标产量计算。
- `vertical` 测量多种楼层方案接好物流后的实际占地。可用 `maxHeight 1000` 将整张蓝图限高设为 1,000 米，默认上限为 120 米。`floorHeight` 仍用于控制最小层距。
- `portSide left` 或 `portSide right` 将对外进料、出料和接电点集中到一侧，默认右侧。按台数指定机器时也可使用。
- `maxFootprint 100x100` 将整张蓝图限制在 100 × 100 米内，传送带、管道、地基和接口平台都计入尺寸。按产量或按台数生成时，均可通过增加楼层满足尺寸限制，手动指定的楼层优先保留。加上尺寸限制后，`plan` 会测量接好物流的布局。
- `noFoundations` 省略楼层地基、接口平台和屋顶。带地基时，接口平台与底层相连，屋顶覆盖顶层，平台和屋顶都计入建材。
- `noSigns` 省略接口标牌和相应建材，保留物料接口、电线杆和各项连接。

规划器默认使用已解锁配方，多个产物可以共用上游产线。机器按排并列布置，高于 12 米的设备集中在设备层。规划带地基的楼层时，模组会在下一层地基下预留 1.5 米净空，并将层距向上取整到整米。手动指定的 `floor` 优先。多余副产物会安排独立出口。如果循环产线缺少启动物料，规划器会指出缺什么，可以用 `import` 从外部供应。

蓝图名称取自目标产物和产量，或指定的机器排，末尾附有用于区分配置的短后缀。`plan` 可以预览名称。按产量或按台数生成时，都可以加 `, name Rotor factory` 自定义名称。在同一存档生成同名蓝图会覆盖原蓝图。

蓝图说明会记录输入、成品与副产物的速率，以及预计峰值用电或额定发电量和参考燃料。重新生成时会更新这些信息，并保留手写备注。放置蓝图后，按标牌接入原料，并连接标记为 `FACTORY POWER IN` 的对外电线杆。对外输入和输出集中在 `portSide` 选择的一侧，分别成组。液体供应需有足够的扬程，并保持成品和副产物出口畅通。

### 自动分配供料

同一排同速机器使用共同的固体进料口。有一台机器时直接接入，有多台时用二路或三路分流，较大的机组再分组供料。按产量生成时，不同产线共用一条固体来源会依据各组每分钟的总用量分流，再分配给组内各支路。例如每分钟需要 30、15、15 件时，先二分，再将其中一半二分。需要 40、10、10 件时，先按 2∶1 分给两组，再将小组二分。有高低流量支路共用一条来源时，如果低流量刚好等于较低等级的带速，可以用该级带限制这条支路，其余传送带和升降机使用指定等级。无法精确分流时，会尝试用少量分流器近似。例如 100 和约 62 件／分钟可用 5∶3。低流量不足总量八分之一时会多分几级，例如 125 和约 6.6 件／分钟可用 17∶1。近似分流的实际供料仍受支路库存和输入量影响。

同排机器每台的耗料量恰好等于较低等级的带速时，生成器也会试排限流串联，将每台机器的短支路限制在其耗料量，并比较候选的占地、实测带长和建材。五台同速机器没有合适的限流带时，如果主干放得下六份流量，会将其中一份送回进料端，把其余五份均分给机器。开启 `minMaterials` 时优先按建材计数选择。

同时使用再生塑料和再生橡胶时，精炼站的预填物料负责启动，后续成品先回供循环，余量再进其他产线。超市入口仍按产物分配原料，产线内部再按机器的需求分流。流体使用独立的管路、扬程和管径规划，可用 `noValves` 省略限流阀。

### 替代配方预设

可在 `plan` 或 `build` 中添加一个或多个预设。普通产线和超市蓝图都支持预设，覆盖目标成品及其上游物料。

| 参数 | 配方 |
| --- | --- |
| `recommendedAlts` | 铸铁螺丝、坚固钢锭、氧化铝匀浆、高纯度铝锭、热交换器、冷却装置、传统电池、硝基火箭燃料、镀层铁桶、重型封闭式框架、热熔框架、重油残渣、稀释燃油、混合涡轮燃油、再生塑料、再生橡胶、钢管混凝土梁、钦金电路板、塑料AI限制器、绝缘晶体振荡器、晶体计算机、超状态计算机、混合型铀棒、电磁连接杆、铀燃料单元、速成型钚棒、钚燃料单元、涡轮钻石、暗物质捕获器、电磁马达、涡轮电磁马达 |
| `pureAlts` | 高纯度铁锭、高纯度铜锭、热压铜板、塑性混凝土、纯石英晶体、高纯度钦金锭 |
| `complexAlts` | 拼接铁板、铁制电线、熔合急速电线、镀层铁板、镀层电缆、电解制铝、复合铝外壳、铜制转子 |

同一物品的配方按手动 `recipe`、`complexAlts`、`pureAlts`、`recommendedAlts`、默认配方的顺序选择。命令里各参数的书写顺序不影响优先级。手动指定原版配方可以覆盖预设。使用 `import` 的物品由外部供应。预设配方不可用时会按优先级尝试下一项。加上 `allowLockedRecipes` 后，手动指定和所选预设可使用尚未解锁的配方，存档里的解锁进度保持原样。

产线同时使用再生塑料和再生橡胶并形成循环时，蓝图会给每台精炼站预填 10 批所需的橡胶或塑料。启动原料计入蓝图建造成本，建成后已放在对应精炼站里。接好燃料和电力后，循环即可启动。

```text
/FactorySpawner plan Cement=60, CopperSheet=30, pureAlts, recipe Cement=Concrete
/FactorySpawner build IronScrew=60, IronPlateReinforced=10, recommendedAlts, pureAlts, complexAlts
```

预览会显示规划选中的替代配方。生成后，蓝图说明会列出实际装进机器的替代配方，以及外部输入速率，例如 `pureAlts` 带来的用水量。

### 在厂内处理副产物

用 `sink 物品` 将多余的固体副产物接进蓝图内的 AWESOME 回收器。同一条命令可写多个 `sink`。模组先安排厂内用料和目标产量，再处理余量。同一物品不可同时指定 `sink` 和 `export`。所有待回收的固体可合流共用回收器，按总流量和传送带运力计算台数。回收器接入厂内电网，每台用电 30 MW。

```text
/FactorySpawner build HeavyOilResidue=40, recipe HeavyOilResidue=Alternate_HeavyOilResidue, sink PolymerResin
/FactorySpawner build PolymerResin=130, recipe PolymerResin=Alternate_PolymerResin, sink HeavyOilResidue as PetroleumCoke
/FactorySpawner build PolymerResin=130, recipe PolymerResin=Alternate_PolymerResin, burnResidualFuel
/FactorySpawner build HeavyOilResidue=40, AluminaSolution=120, recipe HeavyOilResidue=Alternate_HeavyOilResidue, recipe AluminaSolution=AluminaSolution, sink PolymerResin, sink Silica
```

第一条把多余的聚合树脂直接回收。第二条把每分钟副产的 20 m³ 重油残渣制成 60 个石油焦，再用回收器处理。第三条把厂内剩余重油残渣制成燃料，接入燃油发电机，需要外部供电启动产线。供油低于发电机耗油速度时，发电机会随燃料积累间歇运行。第四条同时回收聚合树脂和二氧化硅。`plan` 和蓝图说明会列出内部处理量。

回收固体需要解锁 AWESOME 回收器，转制石油焦还需要解锁石油焦配方。其他流体可在生产链内用掉，也可接外送管。固体回收和转石油焦回收均可用于超市蓝图。

### 文件命令与本机 HTTP

在单人存档中，把包含一条完整命令的 UTF-8 文本文件放入游戏的 `Saved/FactorySpawner/Commands` 目录，然后执行 `/FactorySpawner run File.txt`。文件中的命令可换行，也可省略 `/FactorySpawner` 前缀。文件上限为 64 KiB。

载入单人存档时会自动开启仅供本机访问的 HTTP 接口，默认端口为 8765。可用 `-FactorySpawnerHttpPort=8766` 更换端口。退出存档后会关闭蓝图接口。向 `POST /blueprints` 发送包含命令字符串的 JSON 对象，再轮询 `GET /blueprints/status?id=...` 获取蓝图名称、路径、摘要或错误信息。预览任务只返回结果。PowerShell 示例见[中文命令手册](COMMANDS.zh-CN.md#文件命令与本机-http)。

## 超市蓝图

超市蓝图把常用建材集中到一个取货区。玩家从底层集装箱取货，上层产线负责补货。哪种材料用掉了，就补哪种。箱子装满后，对应产线会随传送带回堵而逐步停产。

### 底层取货，上层生产

- 最底层专门放集装箱。默认使用工业级集装箱，也可以选择普通集装箱。箱子同向紧挨排列，取货侧留出通道。
- 每个箱子只存一种成品，输入面和输出面各贴一块 2 × 2 米方形标牌，显示物品图标和名称。
- 每个箱子由一条从上层下来的传送带升降机直接进料。生产机器、分流器、合流器和横向走带都放在上层。
- 成品直接入箱。需要外送的剩余副产物可以单独配置出口，出口也设在上层。

### 独立产线，共用原料入口

每种成品都有从原料到成品的独立产线。即使两种成品都需要铁板，也各自生产所需的铁板。共享的外部原料通过二路、三路分流器尽量均分，避免供料不足时一条产线长期占走大部分原料。

例如，三条产线共用每分钟 270 个铁矿，三条都在取料时，各自约分到每分钟 90 个。其中一条产线的箱子装满后，分流器会把可用原料继续送往仍有需求的支路。

### 按实际供料补货

机器按设定的成品产量配置，外部供料速度可以单独指定。即使工厂满载需要每分钟 1,000 个铁矿，也可以只接入每分钟 270 个，让有缺口的箱子慢慢补满。

预览会列出满载原料需求、计划供料速度和各产线的预计补货速度。可用原版带速限制的入口会选用对应传送带，其余速率由外部供料控制。

在 `plan` 或 `build` 命令中加 `supermarket`。下面的超市储备铁板、铁棒和螺丝，三条产线共享每分钟 270 个铁矿。

~~~text
/FactorySpawner build IronPlate=120, IronRod=60, IronScrew=240, supermarket, supply OreIron=270, beltTier 4
~~~

用 `storage standard` 改用普通集装箱。可搭配 `maxFootprint 100x100`、`portSide left` 和 `noFoundations`。更多选项见[中文命令手册](COMMANDS.zh-CN.md#超市蓝图)。

## 多层蓝图

在一排机器的配方和可选降频参数之后加上 `floor=N`，楼层范围为 1–8。省略时放在第 1 层。

```text
/FactorySpawner 2 Smelter IngotIron floor=1, 3 Constructor IronPlate floor=2, beltTier 3
```

同一层的机器排共用 8 米地基网格。按台数生成时，默认层距为 32 米。可另加一组 `floorHeight 48` 来指定层距，取值范围为 16–64 米。需要让传送带向下输送时，可先填写高楼层的机器排。

在多层蓝图中，每个识别出的固体物料入口会尝试连接前面最近一排中尚未占用的同种物料出口。每个出口服务一个入口。同层的机器排用水平传送带连接，跨层运输则经过平台外侧的升降机。未匹配或识别的接口保留给外部连接。

管道容量允许时，燃煤、燃油和核电机组会共用底层流体入口。每排燃煤发电机的进料口有标牌，注明满载煤耗。加 `noSigns` 可省略标牌并保留连接。用 `fuel RocketFuel` 指定燃油发电机的供料类型，也可选择 `Fuel`、`Turbofuel`、`LiquidBiofuel` 或 `IonizedFuel`。液体管道向上时，模组会按需加装并接好增压泵，这也适用于普通生产蓝图。气体可以直接沿管道输送。供料速率和启动要求见接口标牌与蓝图说明。

## 传送带和管道等级

模组会自动使用当前存档已解锁的最高传送带和管道等级。

- 传送带和升降机支持 Mk.1–Mk.6。
- 解锁二级管道后，会自动使用二级管道。

可以手动指定传送带等级。

```bash
/FactorySpawner 2 Smelter IngotIron, 3 Constructor IronPlate, beltTier 3
```

这条命令会使用 **三级传送带**。

---

# 在线生成命令

打开[《幸福工厂》在线规划器](https://uniquesimon.github.io/satisfactory-planner/)，设计产线并生成可粘贴到游戏里的命令。

1. 在规划器中布置你的产线。
2. 将生成的命令复制到剪贴板。
3. 在游戏内聊天框按 `Ctrl + V` 粘贴并执行。

# 卸载模组

已放置的建筑都使用原版建筑类，卸载模组后仍会保留。

# 已知问题

- 模组可能生成含有尚未解锁机器的蓝图。

# Discord 反馈

<https://discord.gg/Yzgw9yQK>

# 赞助

如果你喜欢这个模组，欢迎自愿支持原作者继续为《幸福工厂》开发工具。

[通过 PayPal 赞助原作者](https://www.paypal.com/donate/?hosted_button_id=883ATSZP7JLPS)
