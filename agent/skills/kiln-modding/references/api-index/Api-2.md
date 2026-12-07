# Api (Kiln.Api): part 2 of 2

## IKilnResult — The shape of a result by Kiln's error rule: `IKilnResult.Ok` false with a `IKilnResult.Reason` when the game refused.
- `Ok { get; } -> bool` — True when the action happened.
- `Reason { get; } -> string?` — Why it did not happen; null when `IKilnResult.Ok`.

## ImcMessage — One inter-mod message.
- `Method { get; } -> string` — What the sender asks for; the receiver decides what the names mean.
- `Payload { get; } -> object?` — The data that goes with it; null when there is none.
- `PayloadAs<T>() -> T?` — The payload as `T`, or default when it is something else.
- `Sender { get; } -> string` — The sending mod's id (`kiln` when Kiln or a service sent it).

## IReadOnlyGameData `0.2.3` — The game's data before the game is entered: a bounded offline view, never the live registries.
- `Read(string key) -> BootDataResult` — One record: `item:<debugName>`, `template:<debugName>`, `skill:0x<8 hex digits>`...

## IResultEvent — An event with an `EventResult`; see `ResultEvent`.
- `Result { get; set; } -> EventResult` — The decision so far; `EventResult.Default` until a handler sets one.

## ItemId — An item type: FNV-1a-32 of the item's 16 GUID bytes, as the game computes it (and the dashboard catalog uses).
- `ItemId()`
- `ItemId(uint Value)`
- `static FromGuidBytes(ReadOnlySpan<byte> guid) -> ItemId` — The id the game gives the item with these GUID bytes (as stored in the game's data).
- `IsNone { get; } -> bool` — True for `ItemId.None`.
- `static readonly None -> ItemId` — No item (0).
- `Value { get; init; } -> uint` — The id; 0 is none.

## ItemInstanceRef — One particular item in the world (not an item type, which is `ItemId`, and not `Kiln.Blocks`' `ItemRef`, which names an item for a recipe): the item's entity and its...
- `ItemInstanceRef()`
- `ItemInstanceRef(EntityRef Entity, ItemId Item)`
- `Entity { get; init; } -> EntityRef` — The item's entity.
- `IsAlive { get; } -> bool` — Exactly the entity's `EntityRef.IsAlive`, nothing more.
- `IsNone { get; } -> bool` — True when this refers to no item entity.
- `Item { get; init; } -> ItemId` — The item's type.
- `static readonly None -> ItemInstanceRef` — No item.

## KilnEvent — Base class of every event on Kiln's event bus (`Events`).

## KilnHopBudget `0.2.46` — A mod's own budget for its tasks' hops each world step (`KilnTaskContext.ToTick`, `KilnTaskContext.OnTick`, `KilnTaskContext.PostToTick` and their `WorldKind`...
- `ClientMilliseconds { get; init; } -> double` — Milliseconds of each client world step the mod's hops may take: above 0 and finite, no upper limit.
- `DisplayName { get; } -> string` — The budget as text, for logs and UI: "64 hops, 2/1/1 ms a step (server/client/menu)".
- `HopsPerStep { get; init; } -> int` — The most hops of the mod's tasks a step runs, in every world: at least 1, no upper limit.
- `MenuMilliseconds { get; init; } -> double` — Milliseconds of each main-menu UI frame the mod's hops may take: above 0 and finite, no upper limit.
- `ServerMilliseconds { get; init; } -> double` — Milliseconds of each server world step the mod's hops may take: above 0 and finite, no upper limit (a hop is never...

## KilnLanguage `0.2.11` — The language Kiln's own UI shows (the Kiln menu and its pages, Kiln's windows and toasts, the Keys page, the lines kiln-ui.dll adds to the game's menus) and when it...
- `static Changed -> Action?` — Kiln's texts changed: `KilnLanguage.Current` is another language (the player's setting, or the game's language while...
- `static Current { get; } -> string` — The language Kiln's UI shows now, as a lower-case tag (`"en-us"`, `"zh-cn"`, `"de"`): `ui.language`'s tag, or the...
- `static OverlayInEnglish { get; } -> bool` — True while Kiln's overlay shows its texts in English although `KilnLanguage.Current` is another language: the...
- `static Setting { get; } -> string` — kiln.json `ui.language` as set: `"auto"` or the tag the player chose.

## KilnLog — kiln.log lines written as Kiln itself (no mod name), for Kiln's own tool assemblies.
- `static Info(string text) -> void` — Writes an `LogLevel.Info` line to `kiln.log` as Kiln itself.
- `static Warn(string text) -> void` — Writes a `LogLevel.Warn` line to `kiln.log` as Kiln itself.

## KilnTask `0.2.10` — A task a mod started with `KilnTasks`: its state, its fault, a way to cancel it and to await it.
- `AsTask() -> Task` — A `Task` that ends as this task does (the same one on every call), for composition.
- `Cancel() -> void` — Asks the task to stop: a task that has not started never starts (`KilnTaskState.Cancelled`), a running one sees...
- `Fault { get; } -> Exception?` — The exception that ended the task when `KilnTask.State` is `KilnTaskState.Faulted`; null in every other state.
- `GetAwaiter() -> KilnTask.Awaiter` — The awaiter `await task` uses.
- `Name { get; } -> string` — The name the task was started with.
- `State { get; } -> KilnTaskState` — Where the task stands now.
- `Wait() -> void` — Blocks until the task has ended, then throws its fault (or its `OperationCanceledException` when it was cancelled).

## KilnTask.Awaiter `0.2.10` — Awaits a `KilnTask`.
- `GetResult() -> void` — Throws the task's fault or cancellation.
- `IsCompleted { get; } -> bool` — True once the task has ended.
- `OnCompleted(Action continuation) -> void` — Runs `continuation` once when the task has ended.
- `UnsafeOnCompleted(Action continuation) -> void` — As `Awaiter.OnCompleted`, without flowing the execution context.

## `KilnTask<T>` `0.2.10` — A `KilnTask` whose work returns a value: `T value = await task;`.
- `AsTask() -> Task<T>` — A `Task` that ends as this task does (the same one on every call), for composition.
- `GetAwaiter() -> KilnTask<T>.Awaiter` — The awaiter `await task` uses.
- `Result { get; } -> T` — The work's result once the task has `KilnTaskState.Completed`.

## `KilnTask<T>.Awaiter` `0.2.10` — Awaits a `KilnTask` for its result, as `Awaiter` does.
- `GetResult() -> T` — The result, or the task's fault or cancellation.
- `IsCompleted { get; } -> bool` — True once the task has ended.
- `OnCompleted(Action continuation) -> void` — Runs `continuation` once when the task has ended.
- `UnsafeOnCompleted(Action continuation) -> void` — As `Awaiter.OnCompleted`, without flowing the execution context.

## KilnTaskContext `0.2.10` — What a task's work gets from Kiln: its cancellation, and the ways back to a world's tick.
- `Cancellation { get; } -> CancellationToken` — Signalled when the task is cancelled: `KilnTask.Cancel`, or Kiln stopping it (its mod unloads, a world it hops to...
- `NextGateWindow() -> KilnTaskContext.GateWindow` — `await ctx.NextGateWindow()` continues the work on a worker after a later Post edge of the task's session of its...
- `NextGateWindow(WorldKind world) -> KilnTaskContext.GateWindow` — `KilnTaskContext.NextGateWindow` after a later step of the named world: `NextGateWindow(WorldKind.Client)` resumes...
- `OnTick<T>(WorldKind world, Func<T> apply) -> Task<T>` — `KilnTaskContext.OnTick` on the named world's tick: `await ctx.OnTick(WorldKind.Client, () => _view.Selected)`.
- `OnTick<T>(Func<T> apply) -> Task<T>` — Runs `apply` once on the tick of the task's world and gives its result back...
- `PostToTick(WorldKind world, Action apply) -> void` — `KilnTaskContext.PostToTick` to the named world's tick: `ctx.PostToTick(WorldKind.Client, () => _view.Show(marks))`.
- `PostToTick(Action apply) -> void` — Hands `apply` to the tick of the task's world without waiting for it: it runs once, before a coming step's Pre handlers.
- `TickWorld { get; } -> WorldKind` — The world the parameterless `KilnTaskContext.ToTick`, `KilnTaskContext.OnTick`, `KilnTaskContext.PostToTick` and...
- `ToTick() -> KilnTaskContext.TickHop` — `await ctx.ToTick()` continues the work on the tick of the task's world (`KilnTaskContext.TickWorld`), before that...
- `ToTick(WorldKind world) -> KilnTaskContext.TickHop` — `await ctx.ToTick(WorldKind.Client)`: `KilnTaskContext.ToTick` to the named world (the server world's tick, or the...

## KilnTaskContext.GateWindow `0.2.10` — The awaitable of `KilnTaskContext.NextGateWindow`.
- `GetAwaiter() -> KilnTaskContext.GateWindow.Awaiter` — The awaiter `await` uses.

## KilnTaskContext.GateWindow.Awaiter `0.2.10` — Awaits the next gate window.
- `GetResult() -> void` — Throws the task's `OperationCanceledException` when the task was cancelled or the session ended first.
- `IsCompleted { get; } -> bool` — Always false: the work always waits for a later Post edge.
- `OnCompleted(Action continuation) -> void` — Queues `continuation` for a worker after the next Post edge.
- `UnsafeOnCompleted(Action continuation) -> void` — As `Awaiter.OnCompleted`.

## KilnTaskContext.TickHop `0.2.10` — The awaitable of `KilnTaskContext.ToTick`.
- `GetAwaiter() -> KilnTaskContext.TickHop.Awaiter` — The awaiter `await` uses.

## KilnTaskContext.TickHop.Awaiter `0.2.10` — Awaits a hop to the tick.
- `GetResult() -> void` — Throws the task's `OperationCanceledException` when the hop could not run.
- `IsCompleted { get; } -> bool` — True only on this task's tick (no hop needed), while the task is not cancelled.
- `OnCompleted(Action continuation) -> void` — Queues `continuation` for the tick, whatever context is current.
- `UnsafeOnCompleted(Action continuation) -> void` — As `Awaiter.OnCompleted`.

## KilnTaskOptions `0.2.10` — How `KilnTasks.Run` runs a task.
- `KilnTaskOptions()`
- `KilnTaskOptions(bool LongRunning = false, KilnTaskPriority Priority = KilnTaskPriority.Normal)`
- `Deconstruct(out bool LongRunning, out KilnTaskPriority Priority) -> void`
- `Equals(KilnTaskOptions other) -> bool`
- `LongRunning { get; init; } -> bool` — The task gets a dedicated worker instead of one of the shared ones: for work that runs for seconds or loops until...
- `static operator !=(KilnTaskOptions left, KilnTaskOptions right) -> bool`
- `static operator ==(KilnTaskOptions left, KilnTaskOptions right) -> bool`
- `Priority { get; init; } -> KilnTaskPriority` — The task's place in the mod's own queue.

## KilnTaskPriority `0.2.10` — A task's place in its mod's own queue.
enum: Normal, Low, High

## KilnTaskQueueFullException `0.2.10` — The mod already holds as many tasks as Kiln allows one mod (1024 that have not ended).

## KilnTasks `0.2.10` — Runs a mod's heavy work off the game's tick, on Kiln's own worker threads: scans, path finding, planning, file and network IO, big calculations.
- `HopBudget { get; set; } -> KilnHopBudget?` `0.2.46` — This mod's own budget for its tasks' hops each world step (since 0.2.0-dev.32.18); null (the default) for Kiln's: 64...
- `Run(string name, Action<KilnTaskContext> work, KilnTaskOptions? options = null) -> KilnTask` — Starts `work` on a Kiln worker and returns at once.
- `Run(string name, Func<KilnTaskContext, Task> work, KilnTaskOptions? options = null) -> KilnTask` — Starts async `work` on a Kiln worker and returns at once.
- `Run<T>(string name, Func<KilnTaskContext, Task<T>> work, KilnTaskOptions? options = null) -> KilnTask<T>` — Starts async `work` with a result on a Kiln worker and returns at once...

## KilnTaskState `0.2.10` — Where a Kiln task stands (`KilnTask.State`).
enum: None, Queued, Running, Completed, Faulted, Cancelled

## KilnUnavailableException — A capability is off in this process: its service is not loaded, this game build lacks it, or it does not exist on this side.
- `KilnUnavailableException(string capability, string? reason = null, Exception? innerException = null)` — A new exception for `capability`.
- `Capability { get; } -> string` — The capability that is off.
- `Reason { get; } -> string?` — Why it is off; null when unknown.

## Lifecycle — Current lifecycle state, for mods that load late (hot reload) and missed the events.
- `static IsServerRunning { get; } -> bool` — True while the world is live (`ServerPhase.Running`).
- `static ModsLoaded { get; } -> bool` — True once `ModsLoadedEvent` fired (all mods found at start-up are loaded).
- `static Phase { get; } -> ServerPhase` — Where the server is in its life now.
- `static StartedAtStep { get; } -> ulong` — Server-world step at which `ServerStartedEvent` fired (0 before).

## Logger — Writes to `kiln/logs/kiln.log`, tagged with the mod's id.
- `Debug(string message) -> void` — Writes a `LogLevel.Debug` line.
- `Error(Exception e, string message) -> void` — Writes an `LogLevel.Error` line: the message, then the exception (its type, message and stack).
- `Error(string message) -> void` — Writes an `LogLevel.Error` line.
- `Info(string message) -> void` — Writes an `LogLevel.Info` line.
- `Warn(string message) -> void` — Writes a `LogLevel.Warn` line.
- `Write(LogLevel level, string message) -> void` — Writes a line at `level`.

## LogLevel — How severe a log line is: from `LogLevel.Error` (1, the most severe) to `LogLevel.Trace` (5, the finest detail).
enum: Error, Warn, Info, Debug, Trace

## LoopWait — A wait of the engine's event loop, about to happen (`Pacing.OnLoopWait`).
- `LoopWait()`
- `LoopWait(int Milliseconds, long LeftNanoseconds, LoopWaitKind Kind = LoopWaitKind.Handles)`
- `Kind { get; init; } -> LoopWaitKind` — Which wait.
- `LeftNanoseconds { get; init; } -> long` — The time left before the loop's deadline.
- `Milliseconds { get; init; } -> int` — What the game will wait: the time left, truncated to whole milliseconds.

## LoopWaitHandler — Runs on the thread that waits, just before the event loop waits.
- `Invoke(in LoopWait wait) -> void`

## LoopWaitKind — Which wait of the event loop.
enum: Handles, Messages

## Mod — Base class of a Kiln mod.
- `Context { get; } -> ModContext` — The mod's view of Kiln.
- `Log { get; } -> Logger` — Shortcut for `Context.Log`.
- `virtual OnBoot(BootContext boot) -> void` `0.2.3` — The mod's boot phase (its kiln.mod.json says `"boot": true` or `"required"`): called once per process, on the boot...
- `virtual OnLoad() -> void` — Called once after the mod is loaded.
- `virtual OnUnload() -> void` — Called once before the mod is unloaded (server shutdown, reload, unload of a dependency, or disable).
- `Text(string key, params object?[] args) -> string` — A text of the mod, in the game's language (`Game.Language`): `Text("shop.buy")`, `Text("shop.price", 12)` for `{0}`...
- `TextIn(string language, string key, params object?[] args) -> string` — Like `Mod.Text` in another language (e.g. one a player chose in your own settings).
- `WorldConfig<T>(string? name = null) -> WorldConfig<T>` — The mod's settings for the world that is open: `WorldConfig<MySettings>().Value.Difficulty`.

## ModChangelogEntry `upcoming` — One version's notes from the mod's `kiln.mod.json "changelog"`.
- `ModChangelogEntry(string Version, string? Date, IReadOnlyList<string> Notes)`
- `Date { get; init; } -> string?` — The release day as written (`yyyy-MM-dd`); null when the entry has none.
- `Notes { get; init; } -> IReadOnlyList<string>` — The notes as written, in order; plain text, one bullet each.
- `Version { get; init; } -> string` — The version, normalized (`1.2` is `1.2.0`).

## `ModConfig<T>` — A mod's typed config.
- `Value { get; } -> T` — The running values.

## ModContext — Everything a mod gets from Kiln.
- `DataDirectory { get; } -> string` — Per-mod persistent directory (`kiln/data/<id>`), created on first use.
- `Files { get; } -> ModFiles` `0.2.47` — Read-only mod-relative files, for folder and package installs alike.
- `GameLog { get; } -> GameLogEvents` — Lines of the game's own log, delivered on the tick thread.
- `Info { get; } -> ModInfo` — The mod's identity and metadata (its `kiln.mod.json`).
- `Locale { get; } -> ModLocale` — The mod's strings from `locales/<language>.json` (see `Mod.Text`).
- `Log { get; } -> Logger` — The mod's logger: lines go to `kiln.log` tagged with the mod's id.
- `Messages { get; } -> ModMessages` — Inter-mod messages sent to this mod with `Mods.Send` (Forge's InterModComms).
- `Scheduler { get; } -> Scheduler` — Run work on the tick thread from anywhere; await the next tick.
- `Tasks { get; } -> KilnTasks` `0.2.10` — Run heavy work off the tick, on Kiln's own worker threads, attributed to this mod (`KilnTasks`).
- `Tick { get; } -> TickEvents` — Server-world tick events (24.5 Hz on a dedicated server).

## ModDependency — A dependency declared in `kiln.mod.json`.
- `ModDependency(string Id, string VersionRange, bool Optional)`
- `Id { get; init; } -> string` — The mod id depended on (`kiln` means Kiln itself).
- `Optional { get; init; } -> bool` — Load after it when present; load anyway when absent.
- `VersionRange { get; init; } -> string` — Accepted versions, e.g. `^1.2`, `>=1.0 <2`, `[1.0,2.0)`; `*` = any.

## ModDisabledEvent — The fault policy disabled a mod (too many exceptions within the window; kiln.json `mods.fault_limit`, `mods.fault_window_s`).
- `CrashReport { get; } -> string?` — Path of the crash report, when one was written.
- `Faults { get; } -> int` — The exceptions the mod threw since it was loaded.
- `Id { get; } -> string` — The disabled mod's id.
- `Reason { get; } -> string` — The last exception's message.

## ModEntry — One mod Kiln knows about (loaded or not).
- `Dependencies { get; } -> IReadOnlyList<ModDependency>` — The dependencies the mod declared, in manifest order.
- `Directory { get; } -> string` — The installed folder or `.kiln` filename; use `ModContext.Files` to read its content.
- `Error { get; } -> string?` — Why the mod is not loaded (or was disabled); null otherwise.
- `Id { get; } -> string` — The mod's id.
- `Info { get; } -> ModInfo?` — The full manifest metadata, when the manifest could be read.
- `IsLoaded { get; } -> bool` — True when `ModEntry.State` is `ModState.Loaded`.
- `LoadIndex { get; } -> int` — Position in the load order (0 = first), -1 when not loaded.
- `Name { get; } -> string` — The mod's display name.
- `Side { get; } -> ModSide` — Where the mod runs.
- `State { get; } -> ModState` — What became of the mod.
- `Stats { get; } -> ModStats` — Live stats (tick time, faults) of the running instance; zero when not loaded.
- `Version { get; } -> string` — The mod's version.

## ModFiles `0.2.47` — A mod's read-only content, whether installed as a folder or a `.kiln` package.
- `DisplayName { get; } -> string` — A never-null name for this mod's content, suitable for diagnostics.
- `Enumerate(string directory = "") -> IReadOnlyList<string>` — Lists files recursively beneath a relative directory (empty means the mod root).
- `Exists(string path) -> bool` — Whether a file exists (not a directory).
- `Open(string path) -> Stream` — Opens a readable, non-writable stream.
- `ReadAllBytes(string path) -> byte[]` — Reads a file into a new byte array.

## ModInfo — Identity and metadata of a loaded mod, from its `kiln.mod.json`.
- `ModInfo(string Id, string Name, string Version, string Directory)`
- `Advanced { get; init; } -> bool` — The mod opted into the advanced tier (raw hooks, symbols, coremod-style patches).
- `ApiVersion { get; init; } -> string` — The Kiln API range the mod declared (`apiVersion`).
- `Authors { get; init; } -> IReadOnlyList<string>` — The mod's authors from `kiln.mod.json`.
- `Changelog { get; init; } -> IReadOnlyList<ModChangelogEntry>` `upcoming` — The mod's notes per version from its `kiln.mod.json "changelog"`, newest first; empty when it has none or none Kiln...
- `Dependencies { get; init; } -> IReadOnlyList<ModDependency>` — Declared dependencies (required and optional), in manifest order.
- `Description { get; init; } -> string` — The mod's description from `kiln.mod.json`; empty when it has none.
- `Directory { get; init; } -> string` — The installed folder or `.kiln` filename.
- `Exports { get; init; } -> IReadOnlyList<string>` — Assemblies (file names) that dependent mods compile against and share at run time.
- `Features { get; init; } -> IReadOnlyList<string>` — Kiln features the mod requires (`Game.HasFeature`).
- `Id { get; init; } -> string` — Unique id (`[a-z0-9][a-z0-9._-]*`, at most 64 characters).
- `License { get; init; } -> string?` — The license the manifest names; null when it names none.
- `Name { get; init; } -> string` — Display name.
- `Side { get; init; } -> ModSide` — Where the mod runs: `server` (default), `client` or `both`.
- `SteamMessages { get; init; } -> bool` `0.2.13` — The mod talks to Steam users directly: its kiln.mod.json says `"steamMessages": true`, so it may open its own Steam...
- `Url { get; init; } -> string?` — The web address the manifest names; null when it names none.
- `Version { get; init; } -> string` — The mod's version (semantic versioning).

## ModLocale — A mod's strings in the languages it ships: one JSON file per language in `locales/` beside `kiln.mod.json` (`en.json`, `de.json`, `pt-BR.json`).
- `Directory { get; } -> string` — The `locales` folder (it need not exist).
- `const Fallback = "en" -> string` — The language every other falls back to.
- `Get(string key, params object?[] args) -> string` — The text of `key` in the language of the game (`Game.Language`), with its placeholders filled.
- `GetIn(string language, string key, params object?[] args) -> string` — Like `ModLocale.Get` for another language, e.g. one a player chose in your own settings.
- `Has(string key) -> bool` — Some file in the game language's lookup order has `key`.
- `Keys { get; } -> IReadOnlyList<string>` — Every key any file has, sorted.
- `Languages { get; } -> IReadOnlyList<string>` — The languages that have a file, as lower-case tags ("de", "pt-br"), sorted.
- `static LookupOrder(string language) -> IReadOnlyList<string>` — The language tags tried for `language`, in order: the language itself, its closest relatives, its main variety, English.
- `const MaxFileBytes = 1048576 -> int` — A locale file larger than this is not read (logged): texts, not data.
- `Missing(string language) -> IReadOnlyList<string>` — The keys the English file has that `language` has no text for in its own files: its file and its main variety's...
- `static Normalize(string? language) -> string` — "pt_BR", "PT-br" and " pt-br " are all "pt-br".
- `Reload() -> void` — Reads the files again.
- `TryGet(string key, out string text) -> bool` — The text of `key` in the language of the game, placeholders as written.

## ModMessages — A mod's inbox for `Mods.Send`.
- `Dropped { get; } -> long` — Messages dropped because the inbox was full.
- `On(string method, Action<ImcMessage> handler) -> IDisposable` — Handles messages for `method`; dispose the result to stop.
- `Queued { get; } -> int` — Messages waiting for a handler.
- `Take(string method) -> IReadOnlyList<ImcMessage>` — Takes (removes and returns) queued messages for `method` that no handler took, for mods that prefer to poll (Forge's...

## ModOperationResult — Result of a mod operation requested through `Mods`.
- `ModOperationResult(bool Ok, string Message, IReadOnlyList<string> Affected)`
- `Affected { get; init; } -> IReadOnlyList<string>` — Every mod id the operation unloaded or loaded (a reload cascades to dependents).
- `Message { get; init; } -> string` — What happened, for logs and chat.
- `Ok { get; init; } -> bool` — Whether the operation fully succeeded.

## ModReloadedEvent — A mod was hot-reloaded (control command `reload`, `Mods.ReloadAsync`).
- `Cascade { get; } -> IReadOnlyList<string>` — Dependents that were unloaded and loaded again with it, in load order.
- `Id { get; } -> string` — The reloaded mod's id.
- `Ok { get; } -> bool` — False when the mod or one of its dependents failed to load again.
- `Version { get; } -> string` — The version now on disk (it may have changed).

## Mods — The mod list, per-mod state and inter-mod messages.
- `static All { get; } -> IReadOnlyList<ModEntry>` — Every mod Kiln found, in load order (loaded first), then the ones that did not load.
- `const ApiVersion = "0.2.49" -> string` — The Kiln mod API version this Kiln implements; a manifest's `apiVersion` is checked against it.
- `static BootState(string modId) -> BootModReport` `0.2.3` — A mod's part in this process's boot generation (Mod.OnBoot, chapter 08): its state, its committed definitions...
- `static Current { get; } -> ModEntry?` — The mod whose code is running on this thread (null outside mod code).
- `static Get(string id) -> ModEntry?` — The mod with `id`, loaded or not; null when Kiln never saw it.
- `static IsLoaded(string id) -> bool` — True when the mod with this id is loaded.
- `static Load(string folder, Action<ModOperationResult> done) -> void` — Callback forms for code without a synchronization context (services, chat commands): the operation runs at the start...
- `static LoadAsync(string folder) -> Task<ModOperationResult>` — Loads a mod folder or `.kiln` filename beneath `kiln/mods/` at the start of the next step.
- `static Reload(string id, Action<ModOperationResult> done) -> void` — Callback forms for code without a synchronization context (services, chat commands): the operation runs at the start...
- `static ReloadAsync(string id) -> Task<ModOperationResult>` — Reloads a mod from disk at the start of the next step, together with every mod that depends on it (dependents unload...
- `static RuntimeApiVersion { get; } -> string` — The Kiln mod API version of the Kiln that is running (for example `0.2.37`); a manifest's `apiVersion` is checked...
- `static Send(string targetId, string method, object? payload = null) -> bool` — Sends an inter-mod message (Forge's `InterModComms.sendTo`).
- `static Side { get; } -> ModSide` — The side this process runs as (from the core: dedicated server or client).
- `static Unload(string id, Action<ModOperationResult> done) -> void` — Callback forms for code without a synchronization context (services, chat commands): the operation runs at the start...
- `static UnloadAsync(string id) -> Task<ModOperationResult>` — Unloads a mod (and its dependents) at the start of the next step.

## ModSide — Where a mod runs.
enum: Server, Client, Both

## ModsLoadedEvent — All mods found at start-up are loaded (Forge's `FMLLoadCompleteEvent`).
- `Loaded { get; } -> IReadOnlyList<ModEntry>` — Loaded mods in load order.
- `NotLoaded { get; } -> IReadOnlyList<ModEntry>` — Mods that failed or were skipped, with `ModEntry.Error`.

## ModState — What happened to a mod Kiln found in `kiln/mods`.
enum: Pending, Loaded, Disabled, Failed, Skipped, Unloaded

## ModStats — Time and faults of one mod since it was loaded.
- `ModStats()`
- `ModStats(long Steps, double TotalMs, double PreMsPerStep, double PostMsPerStep, double MaxMs, int Faults, int RecentFaults, DateTime? LastFault, string? LastFaultMessage)`
- `Faults { get; init; } -> int` — The exceptions it has thrown since it was loaded.
- `LastFault { get; init; } -> DateTime?` — When the last fault happened (UTC); null when there was none.
- `LastFaultMessage { get; init; } -> string?` — The exception type, its message and where it was thrown, for the last fault; null when there was none.
- `MaxMs { get; init; } -> double` — The longest single run of its handlers, in milliseconds.
- `PostMsPerStep { get; init; } -> double` — The average time its Post handlers took per step, in milliseconds.
- `PreMsPerStep { get; init; } -> double` — The average time its Pre handlers took per step, in milliseconds.
- `RecentFaults { get; init; } -> int` — The faults inside the fault policy's time window (`mods.fault_window_s`); the mod is disabled when this reaches...
- `Steps { get; init; } -> long` — The steps the mod's Pre handlers have run in since it was loaded.
- `TotalMs { get; init; } -> double` — The time spent in its handlers, Pre and Post together, in milliseconds.

## OverrideInfo — One claim in force (`Overrides.Active`).
- `OverrideInfo(string Mod, string Target, string Detail)`
- `Detail { get; init; } -> string` — For a resource field: its path and value.
- `Mod { get; init; } -> string` — The mod that holds it ("kiln" for Kiln's own tools).
- `Target { get; init; } -> string` — What it holds: the name given to `Overrides.Claim`, or a resource.

## OverrideResult — The answer to a claim.
- `OverrideResult(OverrideStatus Status, string Message, string? HeldBy = null)`
- `HeldBy { get; init; } -> string?` — For `OverrideStatus.Conflict`: the id of the mod that holds the thing.
- `Message { get; init; } -> string` — A sentence for the log or the player.
- `Ok { get; } -> bool` — True when `OverrideResult.Status` is `OverrideStatus.Applied`.
- `Status { get; init; } -> OverrideStatus` — What happened.

## Overrides — Changes a mod makes to shared things, each with a way back.
- `static Active { get; } -> IReadOnlyList<OverrideInfo>` — Every claim in force, by every mod, oldest first.
- `static Claim(string target, Action apply, Action restore) -> OverrideResult` — Claims `target` (any name that is the same for everyone who wants that thing, such as `"mymod:max-players"` or...
- `static HolderOf(string target) -> string?` — The id of the mod that holds `target` (a `Overrides.Claim` name), or null.
- `static Release(string target) -> bool` — Gives back this mod's claim on `target` (runs its restore).
- `static RestoreAll() -> int` — Gives back every claim this mod holds, newest first: resource fields get what the game had, and each...

## OverrideStatus — What happened to a claim.
enum: Applied, Conflict, NotFound, Unavailable

## Pacing — Where the engine waits and how many worker threads it starts.
- `static Available { get; } -> bool` — At least one wait or cap can be used on this build: Kiln found the place in the game's code.
- `static CapTaskWorkers(TaskWorkerCaps caps) -> bool` — Caps the worker threads each task group starts with, for the calling mod.
- `static EffectiveTaskWorkerCaps { get; } -> TaskWorkerCaps` — The cap each task group starts with, as the mods asked for them (0: left to the game).
- `static HandlerCount(PacingSites site) -> int` — Handlers registered now, per site (diagnostics).
- `static OnLoopWait(LoopWaitHandler handler) -> PacingHandler` — Runs `handler` before every wait of the engine's event loop on its handles, on the thread that waits: the main loop...
- `static OnServerWait(ServerWaitHandler handler) -> PacingHandler` — Runs `handler` where the server's game loop has picked its wait between two passes (`Pacing.ServerIdleWaitNs`...
- `const ServerIdleWaitNs = 40000000 -> long` — The server loop's wait with nobody online (nanoseconds).
- `const ServerMaxWaitNs = 1000000000 -> long` — The longest wait a handler can set for the server loop: what handlers leave is clamped into `Pacing.ServerMinWaitNs`...
- `const ServerMinWaitNs = 100000 -> long` — The shortest wait a handler can set for the server loop: the game's own shortest (`Pacing.ServerSlowWaitNs`).
- `const ServerOnlineWaitNs = 1000000 -> long` — The server loop's wait with players online.
- `const ServerSlowWaitNs = 100000 -> long` — The server loop's wait after a pass longer than 14 ms.
- `static Sites { get; } -> PacingSites` — Which waits this build lets mods pace (what the game's code lets Kiln hook).
- `static TaskWorkersStarted { get; } -> bool` — The task system has started its worker pools: caps come too late.

## PacingHandler — A pacing handler a mod registered.
- `Dispose() -> void` — Removes the handler.
- `Faulted { get; } -> bool` — The handler threw too often and was removed (see `Pacing`).
- `Found { get; } -> bool` — This build has the wait the handler is for (it will be called).

## PacingSites — Which of the game's waits this build lets mods pace.
enum: None, LoopWait, MessageWait, ServerWait, TaskWorkers

## PickupReevaluationResult `0.2.4` — What `Decisions.ReevaluatePickup` did.
- `PickupReevaluationResult(bool Ok, string? Reason, int ExposuresReset)`
- `ExposuresReset { get; init; } -> int` — How many exposures were reopened.
- `Ok { get; init; } -> bool` — True when at least one exposure was reopened.
- `Reason { get; init; } -> string?` — `NoActiveExposure` when the pair had none (no pickup was held for it, or the receiver left the item's range, or its...

## PlayerRef — A person on this server: the Steam id, the character they play (may be empty) and their session entity (none while offline).
- `PlayerRef()`
- `PlayerRef(ulong SteamId, Guid CharacterId, EntityRef Entity)`
- `CharacterId { get; init; } -> Guid` — The game's CharacterId; `Guid.Empty` when unknown.
- `Entity { get; init; } -> EntityRef` — The session entity while in game; `EntityRef.None` while offline.
- `HasCharacter { get; } -> bool` — True when the character is known.
- `IsNone { get; } -> bool` — True when every part is empty.
- `IsOnline { get; } -> bool` — True only when the held session entity has a serial and is still alive (`EntityRef.IsAlive`).
- `IsSamePerson(PlayerRef other) -> bool` — Compares Steam ids when both are non-zero; otherwise compares character ids when both are non-empty; otherwise false.
- `static readonly None -> PlayerRef` — No player.
- `static Of(EntityId player) -> PlayerRef` — The player whose session entity this is; `PlayerRef.None` when it is not a player in game.
- `Resolve() -> PlayerRef` — The same person, with their current session entity (`EntityRef.None` when offline).
- `SteamId { get; init; } -> ulong` — SteamID64; 0 when unknown.

## `Point<TIn, TOut>` — A point a mod defined: it asks it with `Point.Decide` whenever its rule applies.
- `AllowRefuse { get; } -> bool` — Whether a link may refuse: a `PointVerdict.Refuse` then ends the chain with `PointOutcome.Refused`.
- `Decide(TIn input, TOut answer) -> PointDecision<TOut>` — Asks the point: `answer` is the owner's own answer; each link follows in order and sees the answer as the links...
- `Links { get; } -> IReadOnlyList<PointLink>` — The links that run, in order.
- `Mode { get; } -> PointMode` — How links act on the answer.
- `Name { get; } -> string` — "\<owner id>:\<name>".
- `Owner { get; } -> string` — The id of the mod that defined the point.

## `PointDecision<TOut>` — The answer of `Point.Decide`.
- `PointDecision()`
- `PointDecision(PointOutcome Outcome, TOut Value, string? DecidedBy)`
- `DecidedBy { get; init; } -> string?` — The id of the mod whose link last changed the answer, or refused; null when no link did.
- `IsRefused { get; } -> bool` — True when `PointDecision.Outcome` is `PointOutcome.Refused`.
- `Outcome { get; init; } -> PointOutcome` — What the links did to the owner's answer.
- `Value { get; init; } -> TOut` — The answer after the links; when a link refused, the answer at that moment.
- `ValueOr(TOut refused) -> TOut` — The answer, or `refused` when a link refused.

## PointLink — One link on a point, for diagnostics and for switching it off.
- `Dispose() -> void` — Detaches the link.
- `Enabled { get; } -> bool` — False when the link was switched off, threw, or does not match the point's types.
- `Observer { get; } -> bool` — True for a link attached with Observe: it never changes the answer.
- `OffReason { get; } -> string?` — Why the link does not run, or null.
- `Order { get; } -> PointOrder` — Where the link runs among the point's links.
- `Owner { get; } -> string` — The mod that attached the link.
- `Point { get; } -> string` — The point's full name.

## PointMode — How links act on a point's answer, as the owning mod chooses.
enum: Observe, Advise, Override

## PointOrder — Where a link runs among the other links of a point: lower `PointOrder.Priority` first, then before or after the links of the named mods.
- `After { get; init; } -> IReadOnlyList<string>` — Mods whose links run before this one.
- `Before { get; init; } -> IReadOnlyList<string>` — Mods whose links run after this one.
- `static Default { get; } -> PointOrder` — The default order: priority 0, no before or after constraints.
- `Priority { get; init; } -> int` — Lower runs first.

## PointOutcome — What asking a point came to.
enum: Kept, Changed, Refused

## PointRegistry — The points and links of one set of mods.
- `AllLinks { get; } -> IReadOnlyList<PointLink>` — Every link, including those that are off.
- `Define<TIn, TOut>(string owner, string name, PointMode mode, bool allowRefuse = false) -> Point<TIn, TOut>` — Defines the point `<owner>:<name>`.
- `Defined { get; } -> IReadOnlyList<(string Name, string Owner, PointMode Mode)>` — Every defined point's name, owner and mode.
- `Extend<TIn, TOut>(string owner, string point, Func<TIn, TOut, (PointVerdict, TOut)> link, PointOrder? order = null) -> PointLink` — Attaches a link that may change the answer of `point` (a full name).
- `Log { get; set; } -> Action<string>?` — Where notes go (a link turned off, a cycle in the order).
- `Observe<TIn, TOut>(string owner, string point, Action<TIn, TOut> observer, PointOrder? order = null) -> PointLink` — Attaches a link that sees each answer and never changes it.
- `RemoveOwner(string owner) -> void` — Removes every point and link of `owner` (a mod that unloads), and foreign links to its points so their delegates and...
- `SetEnabled(string point, string owner, bool enabled) -> void` — Switches the links of `owner` on `point` off or back on (a player's choice; Enshwick keeps it in mods.toml).

## Points — Extension points between mods (see `PointRegistry`): the calling mod owns what it defines and attaches, and its points and links go when it unloads.
- `static Define<TIn, TOut>(string name, PointMode mode, bool allowRefuse = false) -> Point<TIn, TOut>` — Defines the point "\<this mod's id>:`name`".
- `static Extend<TIn, TOut>(string point, Func<TIn, TOut, (PointVerdict, TOut)> link, PointOrder? order = null) -> PointLink` — Attaches this mod's link to another mod's point, "\<owner id>:\<name>".
- `static Observe<TIn, TOut>(string point, Action<TIn, TOut> observer, PointOrder? order = null) -> PointLink` — Attaches this mod's observer to a point.
- `static Shared { get; } -> PointRegistry` — The registry every mod shares.

## PointVerdict — What a link does with the answer it is shown.
enum: Pass, Set, Refuse

## RangeAttribute — Allowed range of a number (config entry, command argument).
- `RangeAttribute(double min, double max)`
- `RangeAttribute(double min, double max, double step)` `0.2.17` — A range whose config slider moves in steps of `step` from `min` (`min`, `min + step`, `min + 2 * step`, ... up to...
- `Max { get; } -> double` — The highest allowed value (for a `TimeSpan`, in seconds).
- `Min { get; } -> double` — The lowest allowed value (for a `TimeSpan`, in seconds).
- `SoftMax { get; set; } -> bool` `0.2.26` — The high end is soft (mod API 0.2.26): the config slider stops at `RangeAttribute.Max`, but a value above it is kept...
- `SoftMin { get; set; } -> bool` `0.2.26` — The low end is soft (mod API 0.2.26): the config slider stops at `RangeAttribute.Min`, but a value below it, typed...
- `Step { get; } -> double?` `0.2.17` — The slider step given to the three-argument constructor, as given; null for `[Range(min, max)]`.

## Reflected — Components by name with the game's own field layout, and checked writes (kiln.world + kiln.types).
- `static All(string component) -> IReadOnlyList<EntityId>` — Every entity that has the component (loaded entities only).
- `static Component(EntityId entity, string component) -> ReflectedValue?` — The entity's component, or null when it has none.

## ReflectedResource — One of the game's resources as a reflected struct: read fields by path, change them, put them back.
- `Bytes { get; } -> byte[]` — A copy of the bytes the game gets for the resource now.
- `Count(string path) -> int` — The number of elements of the list or array at `path`, or the length in bytes of a text.
- `Describe(int maxArray = 8) -> string` — Every field with its value, one per line (`damageSetup.dmgMod = 1.5`), lists cut after `maxArray` elements.
- `Exists { get; } -> bool` — Whether the game (or a mod) still serves this resource.
- `Get<T>(string path) -> T` — The value at `path` converted to `T`.
- `Guid { get; } -> Guid` — The resource's GUID.
- `HeldBy(string path) -> string?` — The id of the mod that changed the field at `path` through `Overrides`, or null.
- `IsSet(string path) -> bool` — Whether the optional part at `path` is present, or the variant holds a value.
- `Original(string path) -> object?` — The value at `path` before any change made through `Overrides` (what the game has, or had when the first change was...
- `Part { get; } -> uint` — The resource's part index (0 for nearly every type).
- `Restore(string path) -> bool` — Gives the field back what it had before this mod changed it.
- `RestoreAll() -> int` — Undoes every change this mod made to this resource.
- `Set(string path, object? value) -> OverrideResult` — Changes one field (copy-on-write: the game gets the resource with your value in it).
- `this[string path] { get; set; } -> object?` — The value at `path`, as `ReflectedResource` describes.
- `Type { get; } -> GameType` — The resource's reflected type.
- `VariantType(string path) -> GameType?` — The type a variant at `path` holds (for example one component of a template), or null when empty.

## ReflectedResources — Reflected resources: `ReflectedResources.Get` a resource by GUID and type, list a type's resources, and find resources by the value of one of their fields.
- `static All(GameType type) -> IEnumerable<ReflectedResource>` — `ReflectedResources.All` with the type as a `GameType`.
- `static All(string type) -> IEnumerable<ReflectedResource>` — Every resource of a type, the game's and the mods' new ones, in the order kiln.assets lists them.
- `static Available { get; } -> bool` — Whether resources can be read: kiln.assets (with its resource hooks on, row `assets.resources`) and kiln.types are...
- `static FindByField(GameType type, string path, object? value) -> IReadOnlyList<ReflectedResource>` — `ReflectedResources.FindByField` with the type as a `GameType`.
- `static FindByField(string type, string path, object? value) -> IReadOnlyList<ReflectedResource>` — The resources of a type whose field `path` equals `value`.
- `static Get(Guid guid, GameType type, uint part = 0) -> ReflectedResource?` — `ReflectedResources.Get` with the type as a `GameType`.
- `static Get(Guid guid, string type, uint part = 0) -> ReflectedResource?` — The resource with this GUID and type (part 0 unless the type has parts), or null when the game has none.

## ReflectedValue — A reflected struct (a component, an event copy): read and write fields by path, checked against the game's types.
- `Bytes { get; } -> byte[]` — A copy of the current bytes.
- `Describe(int maxArray = 16) -> string` — Every scalar field with its value, one per line (`dataStorage[0] = 20`).
- `Entity { get; } -> EntityId` — The entity of a component view (0 for copies).
- `Get<T>(string path) -> T` — The scalar field at `path`, converted to `T` (invariant culture).
- `this[string path] { get; set; } -> object?` — A scalar field by path: bool, long, ulong or double; a nested struct as a `ReflectedValue` copy.
- `Type { get; } -> GameType` — The type of the value.

## RegistryThreadOnlyAttribute `0.2.17` — Use only on the owning registry callback's thread.

## RenderThreadAttribute — Call this on the game's render thread only (client).

## RequiresCapabilityAttribute — Marks a member that needs a capability.
- `RequiresCapabilityAttribute(string name)`
- `Name { get; } -> string` — The capability's name, as `Capabilities.Is` takes it.

## RequiresRestartAttribute — A change of this entry only applies after the mod reloads (or the server restarts): a live edit is written to the file and reported as pending, and the running value...

## ResultEvent — An event that asks handlers for a decision: Allow, Deny or Default (Forge's `@HasResult`).
- `Allow() -> void` — Sets `ResultEvent.Result` to `EventResult.Allow`.
- `Decide(bool vanilla) -> bool` — The decision, with `vanilla` for `EventResult.Default`.
- `Deny() -> void` — Sets `ResultEvent.Result` to `EventResult.Deny`.
- `Result { get; set; } -> EventResult` — The decision so far; `EventResult.Default` until a handler sets one.

## Scheduler — Gets work onto the tick thread.
- `NextTick() -> Scheduler.NextTickAwaitable` — `await Scheduler.NextTick()` continues on the tick thread at the next step.
- `Post(Action action) -> void` — Runs `action` on the tick thread before the next step's Pre handlers.
- `SynchronizationContext { get; } -> SynchronizationContext` — The context Kiln installs while the mod's code runs on the tick thread: `await` without `ConfigureAwait(false)`...

## Scheduler.NextTickAwaitable — What `Scheduler.NextTick` returns: `await` it to continue on the tick thread at the next step.
- `NextTickAwaitable()`
- `NextTickAwaitable(Scheduler scheduler)`
- `GetAwaiter() -> Scheduler.NextTickAwaitable.Awaiter` — The awaiter the `await` uses.

## Scheduler.NextTickAwaitable.Awaiter — The awaiter of `NextTickAwaitable`.
- `Awaiter()`
- `Awaiter(Scheduler scheduler)`
- `GetResult() -> void` — Returns nothing: the await has no value.
- `IsCompleted { get; } -> bool` — Always false: the continuation is posted to the tick thread (`Scheduler.Post`).
- `OnCompleted(Action continuation) -> void` — Posts `continuation` to the tick thread.
- `UnsafeOnCompleted(Action continuation) -> void` — Posts `continuation` to the tick thread.

## ServerOnlyAttribute — Works on the server only (a dedicated server, or the host of a local game).

## ServerPhase — Where the server is in its life, as Kiln sees it.
enum: Booting, Starting, Running, Stopping, Idle

## ServerStartedEvent — The world is live (Forge's `ServerStartedEvent`): the game switched from `LoadEcsScene` to `Run` and the server world steps.
- `Source { get; } -> string` — How Kiln knew: `game-log` (the Run switch was seen), `first-step` (no log mirror), `timeout` (the switch line never...
- `Step { get; } -> ulong` — The server-world step it fired on.

## ServerStartingEvent — The server is starting: mods are loaded and the server world steps (Forge's `ServerStartingEvent`: register commands and world hooks here).
- `Step { get; } -> ulong` — The server-world step it fired on.

## ServerStoppingEvent — The server is shutting down (Forge's `ServerStoppingEvent`).
- `Reason { get; } -> string` — What triggered it: `SIGINT` (console Ctrl-C), `SIGTERM`, `SIGHUP`, `SIGQUIT`, `game-log` (the game's own shutdown...
- `Step { get; } -> ulong` — The server-world step it fired on.

## ServerWaitHandler — Runs on the thread that waits (the server loop, once a pass): `waitNanoseconds` is what the loop picked; set it to change it.
- `Invoke(ref long waitNanoseconds) -> void`

## SubscribeAttribute — Marks a method of a `Mod` (or of an object passed to `Events.Register`) as an event handler.
- `SubscribeAttribute(EventPriority priority = EventPriority.Normal)` — Marks the method as a handler that runs at `priority`.
- `Priority { get; } -> EventPriority` — Where the handler runs among the handlers of the event.
- `ReceiveCanceled { get; init; } -> bool` — Also run for events an earlier handler canceled.

## SyncedAttribute — Marks an entry (or a whole section) of a server or common config that clients must know (Forge: a server config synced at login).

## TaskWorkerCaps — The most worker threads the task system starts each group with; 0 leaves a group as the game sizes it.
- `TaskWorkerCaps()`
- `TaskWorkerCaps(int Default, int Background)`
- `static AtMost(int workers) -> TaskWorkerCaps` — The same cap for both groups.
- `Background { get; init; } -> int` — The background group: streaming, saves and other slow work.
- `Default { get; init; } -> int` — The default group, which also sizes the ECS task queue.
- `IsEmpty { get; } -> bool` — Both groups are left as the game sizes them.

## TickEvents — Server-world tick events of one mod.
- `Post -> TickHandler?` — After the sim step, once the world's jobs have finished.
- `Pre -> TickHandler?` — Before the world's sim step.

## TickHandler — A handler of `TickEvents.Pre` or `TickEvents.Post`; it gets the step's `TickInfo`.
- `Invoke(in TickInfo tick) -> void`

## TickInfo — One server-world sim step.
- `Clock { get; } -> uint` — The game's 60 Hz tick clock.
- `ClockDelta { get; } -> uint` — Game clock advance since the previous step (60 Hz units; 2-3 on a dedicated server).
- `ClockDeltaTime { get; } -> TimeSpan` — Game time elapsed since the previous step.
- `ClockPeriod { get; } -> long` — The game's raw tick period value.
- `Step { get; } -> ulong` — Steps since the server started, from 1.
- `WallDelta { get; } -> TimeSpan` — Wall time elapsed since the previous step.
- `WallDeltaMs { get; } -> double` — Wall-clock milliseconds since the previous step started.

## TickThreadOnlyAttribute — Call this on the tick thread only.

## WorkerThreadAttribute — Runs on, or may be called from, a worker thread; never touch game state there.

## `WorldConfig<T>` — A mod's typed settings for one world (see `Config.RegisterWorld`).
- `Value { get; } -> T` — The running values: the open world's, or the defaults while no world is open.

## WorldKind `0.2.4` — The kinds of world a process runs (kiln_api.h's KILN_WORLD_* values).
enum: Server, Prediction, Client, Menu `0.2.12`

## WorldPosition — A world position in metres (x east, y up, z north).
- `WorldPosition()`
- `WorldPosition(double X, double Y, double Z)`
- `DistanceTo(WorldPosition o) -> double` — The straight-line distance to `o`, in metres.
- `static From(Vector3 v) -> WorldPosition` — A position from a `Vector3` (metres).
- `ToVector3() -> Vector3` — This position as a `Vector3` (single precision).
- `X { get; init; } -> double` — Metres east.
- `Y { get; init; } -> double` — Metres up.
- `Z { get; init; } -> double` — Metres north.
