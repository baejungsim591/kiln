// /servers/:id/logs: the server's log files: kiln.log, the game log, proxy.log, mod logs. The live console is on the
// Overview; crash reports and tick stats have their own entries in the server's list.
// (0.2.0-dev.32.26) `?mod=<id>` (the Mods page's "Open its log"): that mod's log first.
import { useParams, useSearchParams } from "react-router-dom";
import { LogsFor } from "../LogsPage";

export default function ServerLogsPage() {
  const { id = "" } = useParams();
  const [params] = useSearchParams();
  return <LogsFor target={{ server: id }} embedded mod={params.get("mod") ?? undefined} tabs={["kiln", "game", "proxy", "mods"]} />;
}
