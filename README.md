# Factory Spawner

https://ficsit.app/mod/FactorySpawner

**Version 2.3.0 - Satisfactory 1.2 compatibility update (2026-06-15)**

- 🔧 Updated for Satisfactory 1.2 / SML 3.12 (Unreal Engine 5.6)

**Version 2.2.0 - Release (2025-12-24)**

**License:** [MIT](LICENSE)

## 🎉 What's New

- ⚡ **Power generators added** — Coal Generator, Fuel Generator, Nuclear Power Plant.
- 📝 **Display name support** — Type recipes as shown in-game (e.g., "IronIngot" instead of "IngotIron"). But both work.

## From Version 2.1.0

- 🆕 **Conveyor lifts added** — Adds more compact vertical designs; lift tier matches belt tier.
- 🏭 **Added remaining production machines** — Packager, Converter, Particle Accelerator, Quantum Encoder.

## From Version 2.0.0

- 🔥 **Blueprint generation via chat commands** - No more schematics or recipes needed!
- 🔄 **Automatic belt tier detection** - Uses your highest unlocked belt tier (Mk1-Mk6)
- 💧 **Automatic pipeline tier** - Automatically uses Mk2 pipes when unlocked
- ⚙️ **Optional belt tier override** - Force a specific belt tier with `beltTier {number}`

---

**Factory Spawner** takes the hassle out of manually placing and wiring every machine.  
Simply tell it what you want to produce and how many machines you need, and it will:

- ✅ Spawn the requested machines and set their recipes
- 🔄 Automatically connect everything with belts
- ⚡ Wire up power poles and connect them to the grid
- 🛠️ Handle splitters, mergers, and constructors for smooth production chains

---

# Usage

[中文命令手册与物品对照](COMMANDS.zh-CN.md)

## Quick Start

Open the chat and type your factory command, e. g.

```bash
/FactorySpawner 2 Smelter IngotIron, 3 Constructor IronPlate
```

The generated blueprint is named after the machine rows. The chat message shows the name to look for.

![Demo Screenshot](https://raw.githubusercontent.com/uniqueSimon/FactorySpawner/refs/heads/master/Images/screenshot.PNG)

## Command Syntax

```bash
/FactorySpawner {number} {machine type} {recipe} {underclock}
```

(without curly braces)

- **number** → Number of machines in a row
- **machine type** → Smelter, Constructor, Assembler, Foundry, Manufacturer, Refinery, Blender, Packager, Converter, ParticleAccelerator, QuantumEncoder, BiomassGenerator, CoalGenerator, FuelGenerator, NuclearReactor
- **recipe** (optional) → e.g. IngotIron, IronPlate, Motor, Computer
- **underclock** (optional) → The clock speed of each machine in the row (Value in %: 0 - 100)

You can chain multiple commands, separated by commas. Each creates a new row of machines:

```bash
/FactorySpawner {number 1} {machine type 1} {recipe 1}, {number 2} {machine type 2} {recipe 2}
```

---

# Examples

This spawns **2 Smelters** making Iron Ingots and **3 Constructors** making Iron Plates, all connected with belts and power:

```bash
/FactorySpawner 2 Smelter IngotIron, 3 Constructor IronPlate
```

Here is the config from the screenshot (without recipes).

```bash
/FactorySpawner 12 Smelter, 10 Constructor, 5 Foundry, 10 Constructor, 4 Assembler, 3 Manufacturer
```

## Production planner

Use `plan` to preview inputs, outputs and estimated machine power. Use `build` to create the blueprint.

```text
/FactorySpawner plan IronPlateReinforced=5
/FactorySpawner build Motor=20, Stator=10, import SteelPipe, floorHeight 40
/FactorySpawner build Plastic=20, export HeavyOilResidue
/FactorySpawner plan SpaceElevatorPart_12=1
/FactorySpawner build IronPlateReinforced=10, compact, noFoundations, noSigns
/FactorySpawner build SpaceElevatorPart_12=10, vertical, maxHeight 1000, noFoundations
```

Targets and interfaces use units/min for solid items or m³/min for fluids. Names can be localized display names or internal identifiers. For example, the AI Expansion Server can also be requested as `SpaceElevatorPart_12=1`. Use comma-separated settings:

- `import Item` uses an external supply of that item.
- `recipe Item=RecipeName` selects a specific recipe for an item, including its original recipe.
- `export Item` exports production of that item as a byproduct instead of using it inside the factory.
- `floor RecipeName=3` sets the floor of a recipe.
- `floorHeight 48` sets the minimum floor spacing in metres for a production plan. `beltTier 5` selects the belt and lift tier.
- `minMaterials` measures the construction cost after routing each candidate and minimizes the total item count. Add an item, such as `minMaterials IronPlate`, to minimize its count first. `plan` reports the winning bill of materials and `build` saves that layout.
- `compact` makes `build` favor a smaller ground footprint. It compares different row layouts and floor groupings while accounting for deck height and routing distance. Each layout uses the same recipes and target rates.
- `vertical` compares different floor assignments, builds and measures the most promising candidates, and chooses a small ground footprint with logistics included. `maxHeight 1000` caps the complete blueprint at 1,000 metres. The default cap is 120 metres. `floorHeight` still controls minimum spacing between decks.
- `portSide left` or `portSide right` groups external material inputs, outputs, and power on a single side. The default is right. This also works with explicit machine rows.
- `maxFootprint 100x100` limits the finished blueprint to a shared width × length in metres, including belts, pipes, foundations, and the port platform. Production plans and explicit machine rows may spread across extra decks. Explicit floor assignments are preserved. `plan` measures the routed layout when a footprint limit is present.
- `noFoundations` omits floor decks, the external port platform, and the roof. With foundations enabled, the port platform joins the ground deck and the roof covers the top deck. Both count toward the blueprint construction cost.
- Add `noSigns` to `build` to skip all port signs and their construction materials. Material ports, the power pole and all connections are still included.

The planner defaults to unlocked recipes and shares upstream production between targets. It packs machine rows into parallel bands, groups machines taller than 12 m on one equipment floor, and rounds each deck spacing up to the next metre after leaving 1.5 m of clearance below the next foundation. An explicit `floor` assignment takes priority. Surplus byproducts get their own outlets. If a closed recycling loop cannot start with the available inputs, the planner reports the missing starter supply. Use `import` to feed that material from outside.

Blueprints are named after their products and rates or machine rows, with a short suffix to distinguish configurations. The `plan` command previews the name. Add `, name Rotor factory` to either command form to choose a specific name. Generating the same name replaces that blueprint in the current game session. The blueprint description records external input, output and byproduct rates, plus estimated peak power use or rated generation with reference fuels. Regeneration updates this information and preserves user notes. After placing it, connect the material inputs and the external power pole. The default signs identify each port and mark the pole as `FACTORY POWER IN`. Solid inputs and outlets are arranged along the ground-level sides near their production rows. Pipe ports are grouped at the front in the default layout. In compact layouts, belt and pipe inputs share one side of the factory and outputs share the opposite side, with at least 5 metres between ports on either side. Supply liquids with enough pressure and keep product and byproduct outlets clear.

### Alternate recipe presets

Add one or more presets to `plan` or `build`. They apply to requested products and their upstream ingredients, including in supermarket layouts.

| Option | Recipes |
| --- | --- |
| `recommendedAlts` | Cast Screws, Solid Steel Ingot |
| `pureAlts` | Pure Iron Ingot, Pure Copper Ingot, Steamed Copper Sheet, Wet Concrete, Pure Quartz Crystal, Pure Caterium Ingot |
| `complexAlts` | Stitched Iron Plate, Iron Wire, Fused Quickwire, Coated Iron Plate, Coated Cable |

For each item, `recipe` takes precedence over `complexAlts`, followed by `pureAlts`, `recommendedAlts`, and the default recipe. Flag order is independent of priority. An explicit `recipe` can select the original recipe. `import` supplies an item externally. Unavailable preset recipes fall back to the next available choice. Add `allowLockedRecipes` to let selected presets and explicit `recipe` settings use locked recipes for the blueprint without unlocking them in the save.

```text
/FactorySpawner plan Cement=60, CopperSheet=30, pureAlts, recipe Cement=Concrete
/FactorySpawner build IronScrew=60, IronPlateReinforced=10, recommendedAlts, pureAlts, complexAlts
```

The preview lists the alternates selected for the plan. The saved blueprint description lists the alternate recipes actually installed on its machines, along with input rates such as the water required by `pureAlts`.

### Commands from files and local HTTP

In a single-player save, put a UTF-8 text file containing one full command in FactoryGame's Saved/FactorySpawner/Commands folder and run /FactorySpawner run File.txt. Commands can span lines and may omit the /FactorySpawner prefix. Files are limited to 64 KiB.

The loopback API starts automatically when you load a single-player save. It uses port 8765 by default. Set -FactorySpawnerHttpPort=8766 to choose another port. Blueprint routes are removed when you leave the save. Send a JSON object with a command string to POST /blueprints. Poll GET /blueprints/status?id=... for the blueprint name, path, summaries or error. Preview jobs do not save a blueprint. See the PowerShell example in [the command reference](COMMANDS.zh-CN.md#文件命令与本机-http).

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

## Multi-floor Blueprints

Add `floor=N` after a row's recipe and optional clock speed. Floors are numbered 1–8 and rows without a floor use floor 1.

```text
/FactorySpawner 2 Smelter IngotIron floor=1, 3 Constructor IronPlate floor=2, beltTier 3
```

The rows on each floor share an 8 m foundation grid. For explicit machine-row commands, floors are 32 m apart by default. Add a comma-separated `floorHeight 48` setting to set the spacing in metres (16–64 m). Higher floors can be entered before lower floors when the recipe needs a downward conveyor.

In a multi-floor blueprint, each identified solid ingredient can be connected to an unused matching output from the nearest earlier row. Each output serves one input. Horizontal belts link the layouts on the same floor and feed lift sections outside the platforms for cross-floor routes. Any unpaired or unidentified ports stay available for external connections.

Coal, fuel and nuclear generator rows share ground-level fluid inlets where capacity permits. Each coal row has a sign at its belt inlet showing its full-load coal demand. Add `noSigns` to omit port signs without removing connections. Use `fuel RocketFuel` (or `Fuel`, `Turbofuel`, `LiquidBiofuel`, `IonizedFuel`) to size fuel generator feeds. Rising liquid routes, including those in production blueprints, can add wired pumps; gas needs none. See the port labels and blueprint description for supply rates and startup requirements.

## Automatic Tier Selection

The mod **automatically detects and uses your highest unlocked belt and pipeline tiers**!

- 🔄 **Belts**: Uses Mk1-Mk6 based on what you've unlocked
- 💧 **Pipelines**: Automatically uses Mk2 pipelines if available

You can also override the belt tier:

```bash
/FactorySpawner 2 Smelter IngotIron, 3 Constructor IronPlate, beltTier 3
```

This forces the mod to use **Mk3 belts** instead of auto-detection.

---

# ⚡ Automatically Generate Commands

👉 [**Open Satisfactory Planner**](https://uniquesimon.github.io/satisfactory-planner/)

With this tool you can **plan your factories online** and instantly generate a **config command string**.  
No manual typing required — just:

1. Design your factory setup in the planner.  
2. Copy the generated config string to your clipboard.  
3. Paste it directly into the in-game chat (`Ctrl + V`).  

Your factory will be ready in seconds! 🚀

# Safe to Uninstall

All placed buildables are just **vanilla ones**, so you can safely uninstall the mod at any time.

# Known Issues

- You can spawn machines that have not yet been unlocked.

# Feedback on Discord

<https://discord.gg/Yzgw9yQK>

# 💛 Donation

Your support means a lot and helps me keep creating awesome stuff for *Satisfactory*!

☕ [Donate via PayPal](https://www.paypal.com/donate/?hosted_button_id=883ATSZP7JLPS)

Totally optional — but very appreciated!
