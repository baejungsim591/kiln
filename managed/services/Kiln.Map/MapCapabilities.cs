// SPDX-License-Identifier: MIT
// Kiln.Map in the capability registry (docs/kiln/services/caps.md). "kiln.map" is the core's row for its table and
// "map.view" / "map.view.clip" (since 0.2.0-dev.32.13 also "map.fog" / "map.fog.reveal", since kiln#184 "map.layers") are sigdb features (the core
// reports them); Kiln.Map reports its own rows: map.clicks (the press listener), map.menu (the popup: needs the overlay
// and the clicks) and map.actions (kiln:map: needs kiln.net). A missing table lowers the features it serves. Reported at
// the first service tick (MapStartup) and again every 300 steps. MapGameMarkers' rows (markers.game_rows,
// markers.game_hidden) are kiln-markers'.
namespace Kiln;

internal static class MapCaps
{
    public const string Service = "kiln.map";
    public const string View = "map.view";
    public const string Clip = "map.view.clip";
    public const string Clicks = "map.clicks";
    public const string Menu = "map.menu";
    public const string Actions = "map.actions";
    public const string Fog = "map.fog", FogReveal = "map.fog.reveal";  // sigdb features kiln.map v3 serves (0.2.0-dev.32.13)
    public const string Layers = "map.layers";  // the sigdb feature kiln.map v4 serves (kiln#184): Map.AddLayer draws

    internal static readonly ServiceCapRows Rows = new(Service, Report, everySteps: 300);

    internal static bool ViewOn => Capabilities.Is(View) && Capabilities.Is(Service);

    private static unsafe void Report()
    {
        var here = MapNative.T != null;
        if (!here) ServiceCaps.LowerFeatures(Service, View, Clip, Fog, FogReveal, Layers);
        var client = Client.Available && Client.IsClient;
        if (!client)
        {
            const string side = "the world map is a game client's (a server runs map actions: map.actions)";
            ServiceCaps.Report(Clicks, CapabilityState.Unavailable, CapabilityReason.WrongSide, side);
            ServiceCaps.Report(Menu, CapabilityState.Unavailable, CapabilityReason.WrongSide, side);
        }
        else
        {
            // the listener starts with the first mod that uses the map: until then the rows say what it would need
            var ready = here && Ui.Available && (MapRuntime.Listening || !MapRuntime.ClientStarted);
            ServiceCaps.Static(Clicks, ready && Capabilities.Is(View), CapabilityReason.ServiceMissing,
                !here ? "kiln.map is not in this core" : !Ui.Available ? "needs Kiln's overlay (kiln.ui)" : "Kiln.Map's press listener could not start",
                View, "kiln.ui");
            ServiceCaps.Static(Menu, ready && Capabilities.Is(View), CapabilityReason.ServiceMissing,
                "needs map.clicks and Kiln's overlay", Clicks);
        }
        ServiceCaps.Static(Actions, Network.Available, CapabilityReason.ServiceMissing,
            "map actions travel over kiln.net (mod networking), which is not available here", "kiln.net");
    }
}
