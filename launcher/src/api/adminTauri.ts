// The launcher's admin transport and host: the Tauri commands admin_connect, admin_call, admin_subscribe, ... and the
// `kiln://admin` event (src-tauri/src/commands/admin.rs, the Rust AdminHub: handshake, pings, reconnects), exactly the
// calls the admin hub made before the transport seam; and what the pages need from the launcher around them (the map
// art, a stopped server's crash reports, restarting a server the launcher manages). Launcher only: the admin pages'
// package (@kiln/admin-ui) never imports this module. src/main.tsx imports it first, so the hub has its transport
// before anything renders.
//
// Two things named "restart" stay apart: Kiln.Admin's op `server_restart` (the server restarts itself) is an op like
// any other, an `admin_call` through this transport (kapOps.serverRestart); the launcher's own Tauri command
// `server_restart` (it stops and starts a server it manages) is only launcherAdminHost.restartManagedServer.
import { convertFileSrc } from "@tauri-apps/api/core";
import { pickGameNames } from "../admin/pick/names";
import { useAssetsStatus } from "../components/GameArt";
import { configureAdmin, type AdminHost, type AdminTransport } from "./admin";
import {
  adminCall, adminConnect, adminDisconnect, adminSubscribe, adminUnsubscribe, isTauri, logsCrashReports, onKilnEvent, serverRestart,
} from "./commands";

export const tauriAdminTransport: AdminTransport = {
  name: "tauri",
  kinds: ["auto", "tcp", "file", "ssh"],
  connect: (serverId, want) => adminConnect(serverId, want),
  disconnect: (session) => adminDisconnect(session).then(() => undefined),
  call: (session, op, args) => adminCall(session, op, args),
  subscribe: (session, topic) => adminSubscribe(session, topic).then(() => undefined),
  unsubscribe: (session, topic) => adminUnsubscribe(session, topic).then(() => undefined),
  listen: (handler) => onKilnEvent("kiln://admin", handler),
};

export const launcherAdminHost: AdminHost = {
  /** a release build: the `kiln-asset` protocol (src-tauri/src/assets.rs), prefix admin/; dev and a plain browser: the
   *  default (/assets-local/, vite serves launcher/assets-local) */
  assetsRoot: () => {
    if (!isTauri() || import.meta.env.DEV) return undefined;
    const base = convertFileSrc("", "kiln-asset");
    return `${base.endsWith("/") ? base : `${base}/`}admin/`;
  },
  /** the item icons of the launcher's own game art (made from the user's installed game; prefix editor/, the save
   *  editor's folder): the `kiln-asset` protocol in a release build, else the dev server's /assets-local/editor/ */
  itemIconsRoot: () => {
    if (!isTauri() || import.meta.env.DEV) return "/assets-local/editor/";
    const base = convertFileSrc("", "kiln-asset");
    return `${base.endsWith("/") ? base : `${base}/`}editor/`;
  },
  /** the display names of the launcher's own game art (names/names.json beside the icons: every item in 15 languages,
   *  made from the user's installed game); none where the art is not made yet, and the pages then show the server's */
  useGameNamesRevision: () => useAssetsStatus().data?.editor.extracted ?? undefined,
  gameNames: async (language, revision) => {
    const r = await fetch(`${launcherAdminHost.itemIconsRoot!()}names/names.json?v=${encodeURIComponent(revision ?? "")}`);
    if (!r.ok || !(r.headers.get("content-type") ?? "").includes("json")) return null;
    return pickGameNames(await r.json(), language);
  },
  useArtStatus: () => useAssetsStatus().data?.admin,
  /** the launcher's own words for a map without art (its Game art prepares it) */
  useMapNoArt: () => undefined,
  crashReportsFromDisk: (serverId) => logsCrashReports({ server: serverId }),
  restartManagedServer: (serverId) => serverRestart(serverId),
};

configureAdmin({ transport: tauriAdminTransport, host: launcherAdminHost });
