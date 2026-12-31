# FactoryCC for Windows, Linux and macOS

FactoryCC (FCC) turns a solved Factory Planner plan into a Factorio blueprint. You can try the bundled example offline, import a snapshot from the game or compile directly in single-player.

The mod follows each player's Factorio language. The web app follows the browser's preferred language. The Windows installer follows the display language. The command-line guide follows your system locale. Chinese locales use Simplified Chinese. Other locales use English. Reload the web page after changing browser preferences.

## Start the local backend

Use the same Mod ZIP for all three systems. Extract the Windows ZIP. On Linux or macOS, open a terminal in the download folder and replace `filename.sh` with the actual name of the script for your platform.

| Platform | Connect to the game | Open the web app |
| --- | --- | --- |
| Windows x64 | Double-click `FactoryCC.exe` | `.\FactoryCC.exe --web` |
| Linux x64, glibc 2.35+ | `sh filename.sh` | `sh filename.sh --web` |
| macOS 14+, Apple silicon only | `sh filename.sh` | `sh filename.sh --web` |

Linux and macOS use CPU routing. Windows builds can include CUDA. Development Mac bundles use ad hoc signatures and have no Apple notarization.

Replace `--web` with `--version` to see the build ID, API version, commit, platform and compiled CUDA support. Use `--readme` for this guide or `--licenses` for third-party notices.

## Try it offline

1. Run the web command in the table. If your browser stays closed, visit `http://127.0.0.1:18432/`.
2. The web app opens a transport belt example. Select **Compile blueprint**, then **Report** to see what was checked. Once verification passes, select **Copy blueprint** and import the string in Factorio.
3. Drag in a Factory Planner snapshot or a `factorycc.production.v1` file to use your own plan. The web app runs locally. It does not scan your saves.
4. Scroll to zoom and drag to pan. Press **0** to fit the layout. Select a material to highlight its route. Click a machine or beacon to inspect coverage.
5. **Export** offers the blueprint, production plan, physical design and report. Importing a saved `.synthesis.json` replays and verifies that design with marker text in your current language. **Verify layout** checks the existing blueprint. **Compile blueprint** starts a new search.

## Terminal and blueprint history

Double-click FactoryCC on Windows to open a window with navigation and window controls in one bar. Drag the logo or the empty part of the bar to move the window. Double-click either area to maximize or restore it. Run `FactoryCC --tui` to stay in your terminal. Click the top menu or use 1–5 to change pages, Tab to move focus, Enter to confirm, Esc to return and Ctrl+C to quit. If a job is running, confirm to stop it or press Esc to keep compiling. Typing in a text field edits its value. A one-second character stream builds the title, which then contracts to FCC. As the letters move to the upper left, the current page appears line by line. The game can connect during the intro. Preview or disable it in Settings. Click a recent blueprint below the connection summary, or use the arrow keys and Enter for details. On macOS and Linux, run `sh filename.sh --tui` for the terminal interface.

- **Overview** starts the game service. Press W or select **Start web** to launch the local web interface. By default, your browser opens automatically. Stopping HTTP keeps the game connected. Use `--web` to start the web interface alone.
- **During compilation** the bar shows the share of the trial budget used. Runtime depends on routing complexity. The chart and preview track the smallest feasible footprint seen so far. Final selection also considers construction costs and other objectives. Stopping a job requires confirmation and preserves existing history.
- **History** lists accepted compilations from the game and web interface. Press / to search by title, product ID, date or version. **View both diagrams** opens the production graph and physical layout in your browser, starting HTTP if needed. Pan, zoom or expand each view independently. Copy the blueprint or export a `.txt` file. Viewing a record leaves the live plan untouched.
- **Settings** lets you choose English, Chinese or the system language. Select **Save settings** to keep your changes. Restart the backend to apply UDP or language changes. Stop HTTP before changing its port.
- **Diagnostics** shows handshake results, last contact, build IDs, API versions and ports. After 30 seconds without a game request, Overview shows **Connection unknown**. Pausing or idling can have the same effect. The next request refreshes the display. No heartbeat is sent and this indicator does not expire your session. An explicit disconnect returns to the waiting screen.

| Setting | Default | How it works |
| --- | --- | --- |
| Idle exit | 0, off | Set a timeout in minutes. Terminal actions and backend requests reset the timer. Active jobs can finish. |
| Open browser when HTTP starts | On | When disabled, press W once to start HTTP and again to open the browser. |
| Notify when compilation finishes | On | Requires desktop notification permission and, on Linux, `notify-send`. Quiet mode suppresses notifications. |
| Color theme | Classic | Preview Amber or Green before saving. |
| Pixel font on startup | On, Windows only | Turn this off, save and restart to use the standard font. |
| Check daily | On for releases, off for development builds | The interactive app checks GitHub and the Mod Portal on startup or when enabled, at most once per 24 hours. |
| Log level | Normal | Choose Errors only or Verbose. Verbose logs include the operation, source, outcome and elapsed time. |
| Folder | Blank | A new folder applies to newly submitted jobs. Existing records stay in place. |
| Keep newest | 0, unlimited | After confirmation, each successful save removes older records beyond this limit. Folders with extra files or modified blueprints or previews stay intact. |

The Windows app uses the built-in **pixel font** by default. Run `FactoryCC.exe --window` for the standard font or `FactoryCC.exe --pixel` for the pixel font. These options apply only to the current launch. The pixel window loads Fusion Pixel privately for this process. On any platform, choose **Export font** in Settings or run `FactoryCC --export-font "folder"` to save the font, license and a standalone `wezterm.lua` profile. Regular terminals use their own font preferences.

**Release notifications**. Settings shows the local time of the last check and separate results for the backend and mod. **Check now** queries stable GitHub releases and the Factorio Mod Portal using the system `curl` client. No plans, blueprints or local versions are sent. Connect Factorio to compare the mod’s release number. Development suffixes do not indicate which build is newer.

Overview offers release notes and the matching download when available (ZIP on Windows, `.sh` on Linux and macOS). Update the mod in Factorio. Manual checks can show skipped updates again. Failed automatic checks appear in Settings without interrupting your work. Installation is always manual.

The first save creates `FCC-history` under your user data folder. Windows uses `%LOCALAPPDATA%\FactoryCC\FCC-history`, Linux uses `$XDG_STATE_HOME/FactoryCC/FCC-history` (normally `~/.local/state/FactoryCC/FCC-history`) and macOS uses `~/Library/Application Support/FactoryCC/FCC-history`. This path stays the same when you extract an upgrade or start the program elsewhere.

Earlier development builds saved records in the working directory. To keep using an existing library, enter its full `FCC-history` path in **Settings → Folder** and save. The bottom of History shows the active path. `--history-dir "path"` overrides it for one run. FCC leaves existing folders in place.

Each record contains the original `blueprint.txt`, diagram data in `preview.json` and metadata in `record.json`. Review these files before sharing. Disabling autosave keeps existing records. Verification and repeated downloads do not add copies. Export replayable designs and full reports separately.

## Connect the game

Use Factorio 2.1.22 or later in the 2.1 series and Factory Planner 2.1.19 or later. **When upgrading from a build that predates the API handshake, update the backend and mod together once, restart Factorio and refresh any open web tabs.** After that, different builds can connect if their API versions match and the backend supports the required features. The six-character development suffix such as `0.2.9-a13fc8` identifies a build without indicating its age. Hover over the FCC title or run `--version` to see the build ID and API version. Check Diagnostics and the Steam launch path if a different backend is running.

For a public release, install the matching [FactoryCC mod](https://mods.factorio.com/mod/factorycc) through Factorio's mod manager. For a development package, copy the included `factorycc_<release>.zip` intact to the game's mods directory. Enable FactoryCC and Factory Planner and restart the game. The backend installer leaves mods, saves and Steam settings untouched.

Existing terminal settings and valid v1 history entries remain readable. If a snapshot uses an unknown format or lacks measured equipment data, import the factory again in the game and export a fresh snapshot for the web app.

### One-time setup

Add `--enable-lua-udp 18434` to **Steam → Library → Factorio → Properties → General → Launch Options** and restart Factorio. If you have an old `"...\FactoryCC.exe" --launch %command%` entry, replace that part with the UDP option and keep other game arguments. Keeping `--launch` starts the backend with Factorio.

For other installations, append the same option to the Factorio shortcut. If you already use a Lua UDP port, keep it as long as it differs from the backend port. The backend defaults to UDP 18433. Change the port in **Settings** and restart the backend, or use `--udp <port>` for one run. In Factorio, set **Settings → Mod settings → Per player → FactoryCC backend UDP port** to the same backend port, then disconnect and reconnect. The game's `--enable-lua-udp` number must remain separate.

On Windows, the optional `.\FactoryCC.exe --install` command installs the executable in `%LOCALAPPDATA%\FactoryCC` and offers to copy the UDP option. To update the installation, close the old backend and run the installer from the new package. Update the mod at the same time.

### Import and compile

Select a solved factory in Factory Planner. Press **Ctrl + Shift + F** or enter `/fcc`. Select **Import FP plan**. Select **Sync FP plan** after editing the factory or switching plans. Sync sends changes over the existing connection. Offline sync stays local. Sync preserves equipment and layout preferences but clears plan-specific inlet rules and the previous result when the plan changes.

The graph works without a backend. Multiplayer is read-only. Single-player supports snapshot export and local compilation. **Export snapshot** writes a JSON file in `script-output\factorycc` under the Factorio user data directory. Export a fresh snapshot after a game or mod update so FCC can measure the current equipment.

When you need to compile, start your local backend and select **Connect** in FCC. FCC checks the API version and available features before measuring equipment or submitting your plan. Configure the job and select **Compile**. If the game is paused while waiting for the first connection, select **Refresh**. Once verification passes, clear your cursor and select **Take blueprint**. Factorio shows the placement preview. FCC leaves placement to you.

The status shows the last reply. FCC sends no idle probes. Closing the panel lets a submitted job finish. Take any blueprint you need before selecting **Disconnect**. Disconnect stops the job and releases the compilation data and results. Your imported FP plan and preferences remain available. Close the console to quit a manually started backend.

## Set constraints

- **Layout** lets you keep planned machines, recipes and modules or recalculate machine counts to meet demand. Choose a preferred shape, an optional area limit and the delivery method. The area limit is binding. FCC weighs deviations outside the preferred shape range alongside area and construction work. Auto adds no shape penalty. Keep byproduct outlets clear.
- **Inputs** groups inlets for the same material or distributes them near consumers. Choose a side per material. A blank limit means unlimited supply. A limit applies to total local use across all inlets and excludes onward flow. It constrains design and verification. It does not add a physical throttle at the inlet.
- **Grouped inlet trials** compare inlet counts and pickup locations using allowed belts and stack heights. For example, 81 items/s on a single layer can use two express belts at 40.5 each or three fast belts at 27 each. Both the inlet hardware and the rest of the layout count toward construction cost. The report shows planned rates, the minimum belt speed for each rate, static passes and conflicts. Check the inlet table for the installed equipment.
- **Through belts** continue into the next copy on the opposite edge. Tile at full blueprint spacing and power each copy. Collect outputs from every copy. The report shows planned local use, belt capacity and the theoretical copy count. Rows and columns start at 1 in the top left.
- **Equipment** comes from the active game's recipes, machine footprints, module effects and transport prototypes. FCC reads the catalog and applies the current force's research and quality bonuses when capturing a snapshot for compilation or export. Export a new snapshot if its catalog is missing or belongs to another mod configuration.
- **Planet selection** updates the equipment list. Logistics equipment needs a known crafting or gathering source, which can be on another planet. Placement rules apply even when planning ahead. If several belts share an underground belt, select one of them.
- **Input labels** use the standard constant combinator by default. Clocks and sensors may overwrite signals, so FCC only uses devices that retain the blueprint's signal settings. Export a new snapshot after updating to capture placement restrictions and signal capabilities.
- **Planning ahead** is off by default. In Factorio, go to **Settings → Mod settings → Per player → FactoryCC** and enable **Plan with unresearched recipes, equipment and qualities**. You can plan with recipes and logistics equipment unlocked by future research and select higher qualities. Quality modules use the full quality distribution. This setting leaves research unchanged. Productivity, inserter hand size and belt stacking still use current bonuses. Changing the setting keeps the imported FP plan, disconnects the backend and clears the previous result. Reconnect and compile again. For the web app, export and import a new snapshot.
- **Input belt speed** limits the unstacked items per second across both lanes. Auto uses the belts you allow. Surface belts can supply an inlet without a matching underground belt. A test loader is optional for static blueprint verification.
- **Inserters** use measured hand size, rotation, extension and pickup and drop positions. **Enable adjustable inserters** uses the distances and positions permitted by the prototype, settings and research. A reach of 1 and 3 tiles does not imply a reach of 2. Refresh older snapshots of Bob's Adjustable Inserters in the game.
- **Equipment quality** appears in the game's Equipment tab. Each model has a row of available qualities in level order. Click an icon to select it and hover to see its stats. FCC can use any highlighted inserter, power pole or buffer chest. For pumps, output chests and tanks, select one model and quality per category.
- **Beacon coverage** counts actual beacon effects per machine. Factory Planner's build ratio allocates costs. The physical layout determines the installed count. With optimization on, FCC can redistribute work using measured speeds while preserving productivity, quality and the targets. With optimization off, each machine keeps its planned coverage. Both modes can share beacons.
- **Circuits** offers None, Minimal, Auto and Strict. None requires physical distribution. Minimal uses only the controls needed at the planned rate. Neither guarantees proportional sharing under shortages. Auto manages competing deliveries and may leave the remaining supply for the last consumer. Strict also checks upstream competition and end-of-belt pickups.
- **Shared feeds** can serve several rows per delivery. FCC compares separate lines, serial pickups and branching trunks with local pickups. Passive sharing requires equal planned loads at every split and a distinct delivery on each final leg. An equal split alternates between open outputs and can keep feeding one side when the other backs up. A priority branch gives one side first access.
- **Pickup meters** count arrivals and actual pickups. Through belts and supplies released from protected stock use the sum of local pickups as their basis. Stock at the end of the belt can release the pickup restriction. If new supplies enter after pickups have begun, FCC checks stock at or before the first pickup. Strict follows each machine's actual destinations and excludes uncontrolled direct transfers that compete for the same output inventory.
- **Shared input lanes** can carry two ingredients on opposite sides of one belt near a machine row. Each side must fit its speed, stack height and pickup capacity. Separate meters need separate filtered inserters. Shared belt entities count once in construction. The cost of the join, inserters and wiring may still favor separate belts.
- **Completion limits** work independently of sharing. The report counts machines already limited by their installed capacity separately from machines that need completion clocks. Clocks follow the planned workload and productivity. Raising an input ceiling leaves the output target unchanged.
- **Local feedback** checks short responses to stock changes, pickups and completion pulses. For fully metered feeds, individual test items follow directed paths with travel delays. Sources contribute in proportion to planned rates. The report counts unclaimed items and deviations from each group's share. An inconclusive response has not finished in the observation window. An unexpected response differs from the control target.
- **Single-source outage** estimates how much demand remains unreachable due to routing after losing one source and scaling all requests for that material to the remaining supply. The report gives the largest such deficit as a fraction of original demand. For priority splitters, FCC also estimates the share of demand that must wait for a preferred output to back up. The larger fraction enters the layout comparison. The checks omit cascading shutdowns, batch pickups, belt congestion and real-time fluid dynamics. Verify sustained output in the game.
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

The main area excludes the first underground pair and the marker combinator dedicated to each item inlet. It includes poles, controls, fluid ports and internal transport. Reserve the full size for placement. With a manufacturing catalog, FCC divides known factory work, land and unrecovered stock costs by effective production seconds. Only candidates with matching unpriced bills compete on this ratio. Shape and outage exposure help break ties. Area limits and production requirements still apply. The search budget determines which layouts can compete.

Each process requires a recipe and device allowed on the same planet. Processes may use different planets. Manufacturing estimates exclude interplanetary transport and do not verify shipping routes. Placement rules still apply on the target planet. Within each identical unpriced bill, percentages refer to known work. Across bills, cost dominance requires no greater known work and no greater quantity of each missing item and grade. Group representatives compete on shared physical and service criteria.

Expected run duration defaults to 3600 seconds. The inventory assessment window controls observation only. Static estimates propagate pool releases, transfers and processing times to the requested outputs, assuming proportional sharing. Fluid travel, stochastic production or unresolved cycles can leave coverage incomplete. Complete observations replace the estimate. FCC combines startup and projected steady deficits for each outlet before taking the largest loss in target seconds. Loop time carries no additional penalty.

Save materials assigns zero cost to land. Balanced and Save space use the lowest and highest known positive work for an allowed belt tile. Both may coincide. Custom accepts machine-seconds per tile. The full main rectangle counts. The largest empty edge rectangle is informational. FCC estimates solids in transit from flow times travel time and charges only the unrecovered share. Full recovery is the default.

The original installation can compete with cheaper carriers and variants that restore original belt or inserter speeds on critical paths. Slack only guides proposals. Each variant is assessed again after installation.

FCC minimizes total machine-seconds of extraction, crafting and recycling for the whole bill. Each item grade balances separately. Expected output can meet demand, feed another process or return through recycling. Only the expected recovered quantity is credited. There is no fixed exchange rate between grades.

The reference workshop uses standard extraction equipment and normal-quality machines with empty slots or a full set of one normal-quality productivity or quality module. It accounts for machine bonuses, research, processing speed and grade probabilities. The workshop is assumed to exist. Its capital cost, beacon effects, transit and waiting are excluded. The result is a long-run average. Export the plan again to capture these data.

A red belt in FP can be a unit of throughput. FCC uses only the equipment and quality levels you allow. It sizes inserters for each station and checks the load, hand speed and underground reach along each belt. Different sections can use different speeds. Inlet grouping, lane occupancy and supply limits can still require a faster belt.

**Equipment changes on this layout** lists replacements made after routing. Each end of an underground belt counts as one entity. FCC shows the difference in construction work only when it has construction data and both bills have identical unpriced items and quantities. This figure measures the replacements on one layout. It cannot compare two blueprints.

Static checks cover installed machines, supply, demand, routing and available capacity. Test startup, congestion and sustained delivery in the game. Chest delivery, power generation and research support static checks only.

For an isolated test, set `FACTORIO_EXE` to the matching game executable. For extra mods, set `FACTORIO_MODS` to a trusted directory with the exact versions and settings. Run `--web --fb <FactoryBench-install-dir>` with the directory containing the native FactoryBench executable and its mod.

In single-player, hold Shift and click **Export snapshot**. Import `script-output/factorycc/bench-*.json` into the local web app. Keep this file private. It includes your map seed, research and mod settings. Ordinary exports omit this environment. FactoryBench measures three consecutive windows. Plans with an initial charge require a cold start. Other eligible belt deliveries use a warm start.

### Startup and inventory

Use **Find startup charges** in the material menu. Supply only the listed amounts.

- For manual startup, place the specified items in the selected, marked buffer chests once. Match the indicated quality.
- For requester chests, power the network, fill the marked passive provider chest and put one logistic robot in the indicated roboport. Keep this network separate from existing networks.
- For starter fluid, supply the marked inlet until the pump locks. Disconnect the external source. The marked threshold measures tank contents only. The pipes and machines also need fluid.

Some loops accumulate their own initial charge. For uranium processing, the default 99.999% cold start target requires up to 10,395 draws to collect 40 U-235 at that confidence. The estimate assumes independent draws and adequate supplies. It measures startup probability only.

When production lines compete for an item and FCC can trace the full route, it estimates deliveries from an empty start, at two-thirds supply and after full supply resumes. Independent branches can start at different times. Only ingredients required by the same recipe need to arrive together. The branch delay estimate does not count as inventory in transit.

Random output is planned at its long-term mean. The report estimates inventory variation, extreme fill and drain times and samples with starvation, blockage or recovery. Finite buffers can run empty even when average supply equals demand. Event simulation estimates transport and waiting time. It excludes incomplete samples from the statistics and does not resolve every belt collision.

For return loops, cycle time informs the inventory estimate. FCC weighs startup loss alongside area and manufacturing work, without a separate cycle penalty. If a run ends before the steady window opens, the total startup deficit cannot identify earlier deliveries. FCC retains the static estimate. FCC converts each outlet’s delivery deficit to seconds at its target rate and reports the largest deficit separately for startup and steady operation. If the economic recommendation completes only a startup observation, FCC records inventory, material in transit and machine completions over the same interval for the alternatives. An early lead alone cannot replace the recommendation. Look up a candidate by ID in `profile.runtime_audit` in the backend result for the selection details.

### Ground factories, recycling and launches

Solve the FP factory with the current force's research bonuses. You can select machines you already have in FP even before unlocking the technology to craft them. FCC does not check inventory, so use the blueprint's parts list to check quantities. By default, production recipes, machine qualities and logistics equipment need to be unlocked. A manual productivity override that differs from the measured research bonus stops compilation. Pollution and spores appear in the report and need no output belts.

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

Closing the web tab or game panel leaves a manually started backend running. Export any results you need, then press **Ctrl+C** in the terminal.
