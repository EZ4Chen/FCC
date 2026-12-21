# FactoryCC for Windows, Linux and macOS

FactoryCC (FCC) turns a solved Factory Planner plan into a Factorio blueprint. You can try the bundled example offline, import a snapshot from the game or compile directly in single-player.

The mod follows each player's Factorio language. The web app follows the browser's preferred language. The Windows installer follows the display language. The command-line guide follows your system locale. Chinese locales use Simplified Chinese. Other locales use English. Reload the web page after changing browser preferences.

## Start the local backend

Use the same Mod ZIP for all three systems. Extract the backend for your system. Run the commands from the extracted folder.

| Platform | Connect to the game | Open the web app |
| --- | --- | --- |
| Windows x64 | Double-click `FactoryCC.exe` | `.\FactoryCC.exe --web` |
| Linux x64, glibc 2.35+ | Extract with `tar -xzf` and run `./FactoryCC` | `./FactoryCC --web` |
| macOS 14+, Apple silicon and Intel | Open `FactoryCC.app` and look for FCC in the menu bar | `./FactoryCC.app/Contents/MacOS/FactoryCC --web` |

Linux and macOS use CPU routing. Windows builds can include CUDA. Development Mac bundles use ad hoc signatures and have no Apple notarization. Native Mac testing is pending.

Replace `--web` with `--version` to see the build ID, commit, platform and compiled CUDA support. Use `--readme` for this guide or `--licenses` for third-party notices.

## Try it offline

1. Run the web command in the table. If your browser stays closed, visit `http://127.0.0.1:18432/`.
2. The web app opens a transport belt example. Select **Compile blueprint**, then **Report** to see what was checked. Once verification passes, select **Copy blueprint** and import the string in Factorio.
3. Drag in a Factory Planner snapshot or a `factorycc.production.v1` file to use your own plan. The web app runs locally. It does not scan your saves.
4. Scroll to zoom and drag to pan. Press **0** to fit the layout. Select a material to highlight its route. Click a machine or beacon to inspect coverage.
5. **Export** offers the blueprint, production plan, physical design and report. Importing a saved `.synthesis.json` replays and verifies that design with marker text in your current language. **Verify layout** checks the existing blueprint. **Compile blueprint** starts a new search.

## Connect the game

Use Factorio 2.1.22 or later in the 2.1 series and Factory Planner 2.1.19 or later. Keep the mod and backend on the **same build**. Several development builds can share a release number. Check the backend's `--version` output and hover over the FCC title or connection status in the game to compare build IDs.

For a public release, install the matching [FactoryCC mod](https://mods.factorio.com/mod/factorycc) through Factorio's mod manager. For a development package, copy the included `factorycc_<release>.zip` intact to the game's mods directory. Enable FactoryCC and Factory Planner and restart the game. The backend installer leaves mods, saves and Steam settings untouched.

### One-time setup

Add `--enable-lua-udp 18434` to **Steam → Library → Factorio → Properties → General → Launch Options** and restart Factorio. If you have an old `"...\FactoryCC.exe" --launch %command%` entry, replace that part with the UDP option and keep other game arguments. Keeping `--launch` starts the backend with Factorio.

For other installations, append the same option to the Factorio shortcut. If you already use a Lua UDP port, keep it as long as it differs from the backend port, UDP 18433. Game mode listens on this fixed port. Use `--web --udp <port>` for isolated tests on a custom port.

You can run the extracted program directly. On Windows, the optional `.\FactoryCC.exe --install` command installs the executable in `%LOCALAPPDATA%\FactoryCC` and offers to copy the UDP option. To update the installation, close the old backend and run the installer from the new package. Update the mod at the same time.

### Import and compile

Select a solved factory in Factory Planner. Press **Ctrl + Shift + F** or enter `/fcc`. Select **Import FP plan**. Select **Sync FP plan** after editing the factory or switching plans. Sync preserves equipment and layout preferences but clears plan-specific inlet rules and the previous result when the plan changes.

The graph works without a backend. Multiplayer is read-only. Single-player supports snapshot export and local compilation. **Export snapshot** writes a JSON file in `script-output\factorycc` under the Factorio user data directory. Export a fresh snapshot after a game or mod update so FCC can measure the current equipment.

When you need to compile, start your local backend and select **Connect** in FCC. FCC checks the build ID before measuring equipment or submitting your plan. Configure the job and select **Compile**. If the game is paused while waiting for the first connection, select **Refresh**. Once verification passes, clear your cursor and select **Take blueprint**. Factorio shows the placement preview. FCC leaves placement to you.

The status shows the last reply. FCC sends no idle probes. Closing the panel lets a submitted job finish. Take any blueprint you need before selecting **Disconnect**. Disconnect stops the job and releases the compilation data and results. Your imported FP plan and preferences remain available. Close the console to quit a manually started backend.

## Set constraints

- **Layout** lets you keep planned machines, recipes and modules or recalculate machine counts to meet demand. Choose a preferred shape, an optional area limit and the delivery method. The area limit is binding. FCC weighs deviations outside the preferred shape range alongside area and material gathering time. Auto adds no shape penalty. Keep byproduct outlets clear.
- **Inputs** groups inlets for the same material or distributes them near consumers. Choose a side per material. A blank limit means unlimited supply. A limit applies to total local use across all inlets and excludes onward flow. It constrains design and verification. It does not add a physical throttle at the inlet.
- **Grouped inlet trials** compare inlet counts and pickup locations using allowed belts and stack heights. For example, 81 items/s on a single layer can use two express belts at 40.5 each or three fast belts at 27 each. Both the inlet hardware and the rest of the layout count toward construction cost. The report shows planned rates, the minimum belt speed for each rate, static passes and conflicts. Check the inlet table for the installed equipment.
- **Through belts** continue into the next copy on the opposite edge. Tile at full blueprint spacing and power each copy. Collect outputs from every copy. The report shows planned local use, belt capacity and the theoretical copy count. Rows and columns start at 1 in the top left.
- **Equipment** comes from the active game's recipes, machine footprints, module effects and transport prototypes. FCC reads the catalog and applies the current force's research and quality bonuses when capturing a snapshot for compilation or export. Export a new snapshot if its catalog is missing or belongs to another mod configuration.
- **Input belt speed** limits the unstacked items per second across both lanes. Auto uses the belts you allow. Surface belts can supply an inlet without a matching underground belt. A test loader is optional for static blueprint verification.
- **Inserters** use measured hand size, rotation, extension and pickup and drop positions. **Enable adjustable inserters** uses the distances and positions permitted by the prototype, settings and research. A reach of 1 and 3 tiles does not imply a reach of 2. Refresh older snapshots of Bob's Adjustable Inserters in the game.
- **Equipment quality** appears in the game's Equipment tab. Each model has a row of unlocked qualities in level order. Click an icon to select it and hover to see its stats. FCC can use any highlighted inserter, power pole or buffer chest. For pumps, output chests and tanks, select one model and quality per category.
- **Beacon coverage** counts actual beacon effects per machine. Factory Planner's build ratio allocates costs. The physical layout determines the installed count. With optimization on, FCC can redistribute work using measured speeds while preserving productivity, quality and the targets. With optimization off, each machine keeps its planned coverage. Both modes can share beacons.
- **Circuits** offers None, Minimal, Auto and Strict. None requires a physical split. Minimal prioritizes fewer circuit wires. Auto balances competing consumers and Strict also checks upstream branches. Output limiting is independent of sharing. Completion clocks follow the planned workload and productivity. Raising an input ceiling leaves the output target unchanged.
- **Local feedback** tests short responses to stock changes, pickups and completion pulses. An inconclusive result means the response did not finish in the observation window, which can happen with a slow quota. An unexpected response differs from the control target. Verify sustained throughput in the game.
- **Inventory feedback** fixes the equipment list. A selected consumer runs only when all its tank readings exceed their thresholds and any required completion credit is available. For shared internal and external products, use the marked outlets so the reserve controls remain effective.

### Stack sizes, chests and quality

Sync again after changing mods or researching upgrades. The offline app uses measurements in the imported snapshot.

- **Items per slot**. In Inputs, leave the multiplier blank to use the measured limit. A multiplier applies to the displayed base. The base comes from unmodified game data for known items and from the snapshot for mod-only items. If a mod raises iron plates from 100 to 2,000 per slot, blank and 20 both use 2,000. Enter 1 to budget 100. FCC rejects 21 and fractional item counts. These settings only affect planning.
- **Transfer and buffer chests**. Select allowed one-tile containers and qualities under Devices. FCC compares candidates within the same search budget. Capacity, separate item streams, inserter throughput and wiring all affect the count. The report lists the installed chest, quality, slots and planned capacity. Delivery chests and requester chests have separate roles.
- **Belt layers**. The default is one. Supply stacks as marked at the inlet and enable a suitable stack inserter for internal deposits. Research sets the upper limit. A yellow belt carries 15 items/s across both lanes with one layer or 60 items/s with four. Travel time per tile stays the same. Inserter hand size and items per inventory slot are calculated separately.
- **Material and recipe quality**. Linked materials share a selector. FCC checks grades against the actual recipe ports. Each external science pack can have its own quality. A rare agricultural science pack has three times the research capacity and a 5,760 second lifetime. Supply rates account for freshness and waiting time. If a quality change leaves internally produced packs without a destination, revise that balance in FP.

## Search and verification

Standard automatic search allows up to 128 tries. Quick allows 32 and Thorough allows 256. The first round counts. Later rounds use the success rate, unfinished branches, routing work and improvements to allocate the remaining budget. Before a layout passes, starts that have nearly resolved their conflicts can receive more trials. Search can finish early. The report lists the actual allocation, elapsed time and reason for each round.

For reproducible experiments, choose Manual and set starts, rounds, samples, inner limit and seed under **Search**. CPU threads and group size can be set separately. On Windows, CUDA appears when the backend can load the kernel. It accelerates batched reverse distance calculations. Layout, selection and verification run on the CPU.

The main area excludes the first underground pair and the marker combinator dedicated to each item inlet. It includes poles, controls, fluid ports and internal transport. Reserve the full size for placement. Among feasible candidates, FCC compares relative increases over the smallest area and shortest material gathering time and minimizes the larger increase. The chosen layout depends on the search budget.

A red belt in FP can be a unit of throughput. FCC uses only the equipment and quality levels you allow. It sizes inserters for each station and checks the load, hand speed and underground reach along each belt. Different sections can use different speeds. Inlet grouping, lane occupancy and supply limits can still require a faster belt.

**Equipment changes on this layout** lists replacements made after routing. Each end of an underground belt counts as one entity. FCC shows the difference in gathering time only when it has construction data and both bills have identical unpriced items and quantities. This figure measures the replacements on one layout. It cannot compare two blueprints.

Static checks cover installed machines, supply, demand, routing and available capacity. Test startup, congestion and sustained delivery in the game. On systems configured with a separate FactoryBench environment, `--web --fb <project-root>` enables three-window measurements. Initial charges use a cold start. Other eligible plans use a warm start. Chests, power generation and research use static checks.

### Startup and inventory

Use **Find startup charges** in the material menu. Supply only the listed amounts.

- For manual startup, place the specified items in the selected, marked buffer chests once. Match the indicated quality.
- For requester chests, power the network, fill the marked passive provider chest and put one logistic robot in the indicated roboport. Keep this network separate from existing networks.
- For starter fluid, supply the marked inlet until the pump locks. Disconnect the external source. The marked threshold measures tank contents only. The pipes and machines also need fluid.

Some loops accumulate their own initial charge. For uranium processing, the default 99.999% cold start target requires up to 10,395 draws to collect 40 U-235 at that confidence. The estimate assumes independent draws and adequate supplies. It measures startup probability only.

Random output is planned at its long-term mean. The report estimates inventory variation, extreme fill and drain times and samples with starvation, blockage or recovery. Finite buffers can run empty even when average supply equals demand. Event simulation estimates transport and waiting time. It excludes incomplete samples from the statistics and does not resolve every belt collision.

### Ground factories, recycling and launches

Solve the FP factory with the current force's research. You can select machines you already have in FP even before unlocking the technology to craft them. FCC does not check inventory, so use the blueprint's parts list to check quantities. Production recipes, machine qualities and logistics equipment still need to be unlocked. A manual productivity override that differs from the measured research bonus stops compilation. Pollution and spores appear in the report and need no output belts.

FP may omit the region. Check the selected planet when several match the recipes and equipment. Fulgora needs lightning protection. Connect an external heat source to heat exchangers and to heating pipes on Aquilo. Preheat a frozen factory before relying on the steady heat budget.

- **Sorting multiple products**. FCC compares sorting at the machine with sorting in groups or on shared belts. Machine rows, junctions and sorting sections can move and turn independently. Belt crossings and takeoffs determine the spacing. Filtered splitters remove one product at a time. The last product continues straight ahead. Belts merge only when both lanes can carry the remaining load. Connect every output because a full branch can block other items on the same lane. Shared sorting currently uses one or two solid inputs, with no beacons, feedback, perishables, fluids or forced output stacks.
- **Recycling and supply**. Connect every parallel input and output. Empty transfer chests can feed several belts. Recycling loops use gross rates for transport and net consumption for targets. When a factory makes and imports the same item, supply the external share specified in FP.
- **Quality**. Build machines, modules and beacons at the specified quality. Final products share an output across quality tiers by default. For belt delivery, select **Separate outputs by quality** to see the location and expected rate of each grade. All tiers count toward the total and must be collected. Fixed material quality is supported. Separate targets for each tier of the same item and routing randomly upgraded products into another step or a loop are unsupported.
- **Rockets**. Plan rocket part production inside the same silo. Once a rocket is ready, part production waits for launch. For a base game satellite launch, include rocket assembly and the satellite supply. Leave room for the cargo landing pad. The first batch of space science may take hours to arrive.

### Power, research and perishables

FCC counts ash and other spent fuel items as FP byproducts. Each unit of fuel leaves one item when the fuel defines a burnt result. Productivity does not increase that yield. FCC routes the planned share to other machines and sends the surplus to the marked outlet. Keep this outlet clear to prevent a shutdown. The machine must accept the selected fuel and have a burnt result inventory if the fuel leaves a residue.

Check gross generation, internal demand and net export separately. Electric inserters need startup power. A shortfall in the report can mean a shutdown after external power is removed. Check the FP fuel budget before disconnecting. Keep steam inputs at different temperatures on separate networks. For labs, select a technology matching the planned research cycle and science packs.

External inlet freshness is optional. Enter a percentage above 0 and up to 100. A blank field assumes full freshness for layout and shows the assumption in the report. For agricultural science, the report compares supply requirements and shows the minimum inlet freshness. A target equivalent to 10 fresh packs per second needs about 20 per second at 50% freshness before transport and waiting losses. FCC keeps the research target and reports insufficient capacity.

Keep spoilage removal outlets clear. Expired items do not count toward delivery. Natural conversions such as bacteria turning into ore count as production. Follow the startup list to prime biochambers that burn their own nutrients.

Pentapod and biter eggs can hatch during a power failure or a blockage. Limiting intake reduces the number at risk. Before a long stop, cut the supply and clear all eggs from machines, containers and belts. Spoilage outlets cannot prevent hatching.

## Troubleshooting

- **Plan infeasible under current constraints**. Check research, machines, supplies and site limits. For fixed machine counts, FCC checks inserter capacity before trying layouts. A larger search budget cannot create more positions around a machine.
- **Not yet supported**. This version cannot handle a requirement such as routing upgraded products back into production.
- **Search inconclusive**. The search budget ran out before FCC could deliver a verified layout. The plan may still be feasible. Check the diagnostic for attempts and constraints.

Use the `FCC-…` ID to find a record in `%LOCALAPPDATA%\FactoryCC\logs`. The backend records these three outcomes in `diagnostics-YYYY-MM-DD.jsonl` and errors or failed assessments in `errors-YYYY-MM-DD.jsonl`. Dates use UTC.

**Export diagnostic report** saves a file under `script-output\factorycc\reports` in the game or downloads it from the web app. Inspect the file before sharing. It may contain the production plan, mods, equipment and settings. Import a report with a complete snapshot in the matching web app to reproduce the problem.

Closing the web tab or game panel leaves a manually started backend running. Export any results you need, then press **Ctrl+C** in the terminal or choose **Quit FactoryCC** from the FCC menu on macOS.
