# FactoryCC for Windows x64

FactoryCC (FCC) turns a solved Factory Planner plan into a Factorio blueprint. You can try the bundled example offline, import a snapshot from the game or compile directly in single-player.

The mod follows each player's Factorio language. The web app follows the browser's preferred language. The installer and this guide use the Windows display language. Chinese locales use Simplified Chinese. Other locales use English. Reload the web page after changing browser preferences.

## Try it offline

1. Extract `FactoryCC.exe` and `factorycc.dll` into the same folder. Open PowerShell there and run `.\FactoryCC.exe --web`.
2. The web app opens a transport belt example. Select **Compile blueprint**, then **Report** to see what was checked. Once verification passes, select **Copy blueprint** and import the string in Factorio.
3. Drag in a Factory Planner snapshot or a `factorycc.production.v1` file to use your own plan. The web app runs locally. It does not scan your saves.
4. Scroll to zoom and drag to pan. Press **0** to fit the layout. Select a material to highlight its route. Click a machine or beacon to inspect coverage.
5. **Export** offers the blueprint, production plan, physical design and report. Importing a saved `.synthesis.json` replays and verifies that design with marker text in your current language. **Verify layout** checks the existing blueprint. **Compile blueprint** starts a new search.

## Connect the game

Use Factorio 2.1.22 or later in the 2.1 series and Factory Planner 2.1.19 or later. Keep the mod and backend on the **same build**. Several development builds can share a release number. Check `.\FactoryCC.exe --version` and hover over the FCC title or connection status in the game to compare build IDs.

For a public release, install the matching [FactoryCC mod](https://mods.factorio.com/mod/factorycc) through Factorio's mod manager. For a development package, copy the included `factorycc_<release>.zip` intact to the game's mods directory. Enable FactoryCC and Factory Planner and restart the game. The backend installer leaves mods, saves and Steam settings untouched.

### Steam

1. Close Factorio and any manually started backend. Run `.\FactoryCC.exe --install`. The installer verifies both files and installs them in `%LOCALAPPDATA%\FactoryCC`.
2. Copy the complete launch option from the installer. In Steam, open **Library → Factorio → Properties → General → Launch Options**. Paste the line, keeping the path quotes and `%command%`. Put extra Factorio options after `%command%`.
3. Start Factorio from Steam. The launcher starts the backend silently and closes it when the game exits. A matching backend you started manually stays open until you close it.

To update, exit the game and backend and run the installer from the new package. Update the mod at the same time. If the build IDs differ, close the old backend and check which executable the Steam launch option starts. Remove the FCC command from Steam before removing the installed files.

### Other installations

Run the following command with your actual game path.

```powershell
.\FactoryCC.exe --launch "D:\Game\Factorio\bin\x64\factorio.exe"
```

The launcher adds `--enable-lua-udp 18434` when necessary. The game and service need separate ports. The default service port is UDP 18433. To launch them separately, start `.\FactoryCC.exe --companion` and supply the Lua UDP option when starting Factorio.

### Import and compile

Select a solved factory in Factory Planner. Press **Ctrl + Shift + F** or enter `/fcc`. Select **Import FP plan**. Select **Sync FP plan** after editing the factory or switching plans. Sync preserves equipment and layout preferences but clears plan-specific inlet rules and the previous result when the plan changes.

The graph works without a backend. Multiplayer is read-only. Single-player supports snapshot export and local compilation. **Export snapshot** writes a JSON file in `script-output\factorycc` under the Factorio user data directory. Export a fresh snapshot after a game or mod update so FCC can measure the current equipment.

Select **Compile** to configure and submit a job. If the game is paused while waiting for the first connection, select **Refresh**. Once verification passes, clear your cursor and select **Take blueprint**. Factorio shows the placement preview. FCC leaves placement to you.

## Set constraints

- **Layout** lets you keep planned machines, recipes and modules or recalculate machine counts to meet demand. Choose a preferred shape, an optional area limit and the delivery method. The area limit is binding. FCC weighs deviations outside the preferred shape range alongside area and material gathering time. Auto adds no shape penalty. Keep byproduct outlets clear.
- **Inputs** groups inlets for the same material or distributes them near consumers. Choose a side per material. A blank limit means unlimited supply. A limit applies to total local use across all inlets and excludes onward flow. It constrains design and verification. It does not add a physical throttle at the inlet.
- **Through belts** continue into the next copy on the opposite edge. Tile at full blueprint spacing and power each copy. Collect outputs from every copy. The report shows planned local use, belt capacity and the theoretical copy count. Rows and columns start at 1 in the top left.
- **Equipment** uses prototypes measured in the current game. Bob's Adjustable Inserters can use pickup and drop positions permitted by your research and settings. Direct insertion accounts for hand size, rotation, extension and lane offsets.
- **Equipment quality** appears in the game's Equipment tab. Each model has a row of unlocked qualities in level order. Click an icon to select it and hover to see its stats. FCC can use any highlighted inserter, power pole or buffer chest. For pumps, output chests and tanks, select one model and quality per category.
- **Beacon coverage** counts actual beacon effects per machine. Factory Planner's build ratio allocates costs. The physical layout determines the installed count. With optimization on, FCC can redistribute work using measured speeds while preserving productivity, quality and the targets. With optimization off, each machine keeps its planned coverage. Both modes can share beacons.
- **Circuits** offers None, Minimal, Auto and Strict. None requires a physical split. Minimal prioritizes fewer circuit wires. Auto balances competing consumers and Strict also checks upstream branches. Set output limiting separately to restrict production by completion pulses.
- **Inventory feedback** fixes the equipment list. Only selected consumers may use surplus above the tank reserve. For shared internal and external products, use the marked outlets so the reserve controls remain effective.

### Stack sizes, chests and quality

Sync again after changing mods or researching upgrades. The offline app uses measurements in the imported snapshot.

- **Items per slot**. In Inputs, leave the multiplier blank to use the measured limit. A multiplier applies to the displayed base. The base comes from unmodified game data for known items and from the snapshot for mod-only items. If a mod raises iron plates from 100 to 2,000 per slot, blank and 20 both use 2,000. Enter 1 to budget 100. FCC rejects 21 and fractional item counts. These settings only affect planning.
- **Transfer and buffer chests**. Select allowed one-tile containers and qualities under Devices. FCC compares candidates within the same search budget. Capacity, separate item streams, inserter throughput and wiring all affect the count. The report lists the installed chest, quality, slots and planned capacity. Delivery chests and requester chests have separate roles.
- **Belt layers**. The default is one. Supply stacks as marked at the inlet and enable a suitable stack inserter for internal deposits. Research sets the upper limit. A yellow belt carries 15 items/s across both lanes with one layer or 60 items/s with four. Travel time per tile stays the same. Inserter hand size and items per inventory slot are calculated separately.
- **Material and recipe quality**. Linked materials share a selector. FCC checks grades against the actual recipe ports. Each external science pack can have its own quality. A rare agricultural science pack has three times the research capacity and a 5,760 second lifetime. Supply rates account for freshness and waiting time. If a quality change leaves internally produced packs without a destination, revise that balance in FP.

## Search and verification

Standard automatic search allows up to 128 tries. Quick allows 32 and Thorough allows 256. The first round counts. Later rounds use the success rate, unfinished branches and improvements to allocate the remaining budget. Search can finish early. The report lists the actual allocation, elapsed time and reason for each round.

For reproducible experiments, choose Manual and set starts, rounds, samples, inner limit and seed under **Search**. CPU threads and group size can be set separately. CUDA appears when the backend can load the kernel. It accelerates batched reverse distance calculations. Layout, selection and verification run on the CPU.

The main area excludes the first underground pair and the marker combinator dedicated to each item inlet. It includes poles, controls, fluid ports and internal transport. Reserve the full size for placement. Among feasible candidates, FCC compares relative increases over the smallest area and shortest material gathering time and minimizes the larger increase. The chosen layout depends on the search budget.

Static checks cover installed machines, supply, demand, routing and available capacity. Test startup, congestion and sustained delivery in the game. On systems configured with a separate FactoryBench environment, `.\FactoryCC.exe --web --fb <project-root>` enables three-window measurements. Initial charges use a cold start. Other eligible plans use a warm start. Chests, power generation and research use static checks.

### Startup and inventory

Use **Find startup charges** in the material menu. Supply only the listed amounts.

- For manual startup, place the specified items in the selected, marked buffer chests once. Match the indicated quality.
- For requester chests, power the network, fill the marked passive provider chest and put one logistic robot in the indicated roboport. Keep this network separate from existing networks.
- For starter fluid, supply the marked inlet until the pump locks. Disconnect the external source. The marked threshold measures tank contents only. The pipes and machines also need fluid.

Some loops accumulate their own initial charge. For uranium processing, the default 99.999% cold start target requires up to 10,395 draws to collect 40 U-235 at that confidence. The estimate assumes independent draws and adequate supplies. It measures startup probability only.

Random output is planned at its long-term mean. The report estimates inventory variation, extreme fill and drain times and samples with starvation, blockage or recovery. Finite buffers can run empty even when average supply equals demand. Event simulation estimates transport and waiting time. It excludes incomplete samples from the statistics and does not resolve every belt collision.

### Ground factories, recycling and launches

Solve the FP factory with the current force's research. Check that the recipes, machines and logistics equipment are unlocked. A manual productivity override that differs from the measured research bonus stops compilation. Pollution and spores appear in the report and need no output belts.

FP may omit the region. Check the selected planet when several match the recipes and equipment. Fulgora needs lightning protection. Connect an external heat source to heat exchangers and to heating pipes on Aquilo. Preheat a frozen factory before relying on the steady heat budget.

- **Sorting multiple products**. FCC compares sorting at the machine with sorting in groups or on shared belts. Machine rows, junctions and sorting sections can move and turn independently. Belt crossings and takeoffs determine the spacing. Filtered splitters remove one product at a time. The last product continues straight ahead. Belts merge only when both lanes can carry the remaining load. Connect every output because a full branch can block other items on the same lane. Shared sorting currently uses one or two solid inputs, with no beacons, feedback, perishables, fluids or forced output stacks.
- **Recycling and supply**. Connect every parallel input and output. Empty transfer chests can feed several belts. Recycling loops use gross rates for transport and net consumption for targets. When a factory makes and imports the same item, supply the external share specified in FP.
- **Quality**. Build machines, modules and beacons at the specified quality. Final products share an output across quality tiers by default. For belt delivery, select **Separate outputs by quality** to see the location and expected rate of each grade. All tiers count toward the total and must be collected. Fixed material quality is supported. Separate targets for each tier of the same item and routing randomly upgraded products into another step or a loop are unsupported.
- **Rockets**. Plan rocket part production inside the same silo. Once a rocket is ready, part production waits for launch. For a base game satellite launch, include rocket assembly and the satellite supply. Leave room for the cargo landing pad. The first batch of space science may take hours to arrive.

### Power, research and perishables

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

Closing the web tab or game panel leaves a manually started backend running. Export any results you need, then close its console or press **Ctrl+C**. Use `.\FactoryCC.exe --licenses` for license notices.
