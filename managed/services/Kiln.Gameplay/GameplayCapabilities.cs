// SPDX-License-Identifier: MIT
// Kiln.Gameplay in the capability registry (Kiln.Capabilities; docs/kiln/services/caps.md). Reported at the service's
// start (the first service tick, GameplayStartup). The native hook-group session rows change at first use;
// the sigdb row gameplay.build continues to describe resolved symbols/layouts.
namespace Kiln;

public static unsafe partial class Gameplay
{
    /// <summary>The capability names Kiln.Gameplay answers for.</summary>
    internal static class Caps
    {
        /// <summary>The native table is here (the core's row).</summary>
        public const string Service = "kiln.gameplay";

        /// <summary>sigdb: the event emitter (<see cref="Gameplay.Inject"/>).</summary>
        public const string Emit = "gameplay.emit";

        /// <summary>sigdb: recipes (<see cref="Gameplay.Recipe"/>, <see cref="Gameplay.WorkshopRecipes"/>).</summary>
        public const string Recipes = "gameplay.recipes";

        /// <summary>Kiln.Gameplay's own row: the entity lifecycle events work (<see cref="Gameplay.EntityEventsAvailable"/>).</summary>
        public const string EntityEvents = "gameplay.entity_events";

        /// <summary>Kiln.Gameplay's own row: natural spawns can be replaced (<see cref="Gameplay.ReplaceNaturalSpawns"/>).</summary>
        public const string SpawnReplace = "gameplay.spawn_replace";

        /// <summary>sigdb: item moves (<see cref="ContainerTransferEvent"/>). Since mod API 0.2.30.</summary>
        public const string Transfer = "gameplay.transfer";

        /// <summary>sigdb: sort, area deposit, upgrade (<see cref="ContainerActionEvent"/>).</summary>
        public const string ContainerOps = "gameplay.container_ops";

        /// <summary>sigdb: Flame Altar actions (<see cref="AltarActionEvent"/>).</summary>
        public const string AltarActions = "gameplay.altar_actions";

        /// <summary>sigdb: host kinds (<see cref="Gameplay.KindOf"/>, <see cref="ProtectionZone.Kinds"/>).</summary>
        public const string Kinds = "gameplay.kinds";

        /// <summary>Kiln.Gameplay's own row: object protections work (<see cref="Gameplay.ProtectObject"/>).</summary>
        public const string Objects = "gameplay.objects";

        /// <summary>Kiln.Gameplay's own row: a Kiln client shows a protected object's prompt as locked (not in 0.2.30).</summary>
        public const string ObjectsClient = "gameplay.objects.client";

        /// <summary>Kiln.Gameplay's own row: zones resolve their overlap (<see cref="Kiln.ZoneOverlap.SmallestWins"/>). Since
        /// 0.2.0-dev.32.16.</summary>
        public const string ZoneOverlap = "gameplay.zone_overlap";

        /// <summary>Kiln.Gameplay's own row: the item moves, container and Flame Altar actions and discards that protection
        /// or a handler judges are judged from Kiln.Players' held copy (kiln.gameplay.protect held_decide, ProtectHolds).
        /// Since 0.2.0-dev.32.18.</summary>
        public const string HeldInputs = "gameplay.held_inputs";

        /// <summary>The sigdb features kiln.gameplay serves.</summary>
        public static readonly string[] Features =
        [
            "gameplay.build", "gameplay.craft", "gameplay.discard", Emit, "gameplay.entities", "gameplay.intercept",
            "gameplay.queues", Recipes, "gameplay.spawn", "gameplay.terraform",
        ];

        /// <summary>The sigdb features kiln.gameplay.protect serves (since mod API 0.2.30).</summary>
        public static readonly string[] ProtectFeatures = [Transfer, ContainerOps, AltarActions, Kinds];
    }

    internal static readonly ServiceCapRows Rows = new(Caps.Service, ReportCapabilities);

    private static void ReportCapabilities()
    {
        var t = GameplayNative.T;
        if (t == null)
        {
            ServiceCaps.LowerFeatures(Caps.Service, Caps.Features);
        }
        ReportProtect();
        // gameplay.hammer_material is kiln-gameplay's own row while kiln.gameplay.hammer is here; without it, this one
        if (HammerNative.T == null)
            ServiceCaps.Static(HammerMaterials.Capability, false, CapabilityReason.ServiceOlder,
                "kiln.gameplay.hammer is not loaded (a kiln-gameplay older than 0.2.0-dev.32.16)", Caps.Service);
        if (GameplayNative.RequestHooks(t) != null) return; // Native owns the live group rows and legacy aliases.
        ServiceCaps.Static(Caps.EntityEvents, EntityEventsAvailable, CapabilityReason.Faulted,
            "the entity hooks are off on this build (see kiln.log), or this kiln.gameplay has no entity events", Caps.Service, "gameplay.entities");
        // the entry point alone is not enough: native refuses every replacement while the random spawners' hook is off
        var entry = t != null && GameplayNative.SpawnReplace(t) != null;
        ServiceCaps.Static(Caps.SpawnReplace, entry && Status is { SpawnHook: true },
            entry ? CapabilityReason.Faulted : CapabilityReason.ServiceOlder,
            entry ? "the random spawners' hook is off on this build (see kiln.log)" : "this kiln.gameplay has no spawn replacement (update Kiln)",
            Caps.Service, "gameplay.spawn");
    }
}

public static unsafe partial class Gameplay
{
    // kiln.gameplay.protect's rows (mod API 0.2.30): its sigdb features lowered when the table or a part is not here,
    // gameplay.objects its own, gameplay.objects.client unavailable in 0.2.30 (the client prompt is a follow-up).
    private static void ReportProtect()
    {
        ServiceCaps.Report(Caps.ObjectsClient, CapabilityState.Unavailable, CapabilityReason.ServiceOlder,
            "a Kiln client does not show a protected object's prompt as locked yet (the server refuses the action)");
        if (ProtectNative.Read() is not { } s)
        {
            var (reason, text) = ServiceCaps.Cause(CapabilityReason.ServiceOlder,
                "kiln.gameplay.protect is not loaded (a kiln-gameplay.dll older than 0.2.0-dev.31.33)", Caps.Service);
            foreach (var f in Caps.ProtectFeatures) ServiceCaps.Lower(f, reason, text);
            ServiceCaps.Static(Caps.Objects, false, reason, text, Caps.Service);
            ServiceCaps.Static(Caps.ZoneOverlap, false, reason, text, Caps.Service);
            return;
        }
        ServiceCaps.Static(Caps.ZoneOverlap, s.RankedZones != 0, CapabilityReason.ServiceOlder,
            "this kiln-gameplay.dll does not resolve zone overlaps (older than 0.2.0-dev.32.16)", Caps.Service);
        var why = ProtectNative.Reason(s);
        if (why.Length == 0) why = "see kiln.log (protect:)";
        if (s.Transfer == 0) ServiceCaps.LowerOff(Caps.Transfer, CapabilityReason.Faulted, why);
        if (s.ContainerOps == 0) ServiceCaps.LowerOff(Caps.ContainerOps, CapabilityReason.Faulted, why);
        if (s.AltarActions == 0) ServiceCaps.LowerOff(Caps.AltarActions, CapabilityReason.Faulted, why);
        if (s.Kinds == 0) ServiceCaps.LowerOff(Caps.Kinds, CapabilityReason.Faulted, why);
        ServiceCaps.Static(Caps.Objects, s.Objects != 0, CapabilityReason.Faulted, why, Caps.Service);
    }
}

/// <summary>Started by Kiln (ServiceTick.AutoStart) at its first service tick: the capability rows are there before a
/// mod asks for them, not from Kiln.Gameplay's first use; and the held client actions' filters (ProtectHolds, since
/// 0.2.0-dev.32.18), so that an object or a zone is honoured also when no mod uses Kiln.Gameplay.</summary>
internal static class GameplayStartup
{
    static GameplayStartup()
    {
        Gameplay.Rows.Ensure();
        ProtectHolds.Start();
        MissingItemsGate.Start();  // null-item: what a client that shows an item it lacks may do with it
    }
}
