// Where a server's folder is (owner 12-06: "an easy way to see where the server's folder is", 0.2.0-dev.32.25): the
// path in mono, shortened in the middle (the whole path on hover), with Open folder and Copy path. A remote server: its
// host and the folder over there, with Copy. The server's head, its Overview and the server list's menu use it.
import { Copy, FolderOpen } from "lucide-react";
import * as api from "../../api/commands";
import type { ServerInstance } from "../../api/commands";
import { IconButton, PathText, toast } from "../../ui";
import { t as tr, useT } from "../../i18n";

/** Copies `text` to the clipboard and says so (`what`: the toast's title). */
export async function copyText(text: string, what: string) {
  try {
    if (!navigator.clipboard) throw new Error(tr("servers.folder.noClipboard"));
    await navigator.clipboard.writeText(text);
    toast.ok(what, text);
  } catch (e) { toast.error(e, tr("servers.folder.copyFailed")); }
}

/** Opens a server's folder (or a path in it: `rel`, shown selected in its folder when it is a file). */
export function openServerPath(dir: string, rel?: string) {
  const go = rel ? api.appOpenPath(rel, dir) : api.appOpenPath(dir);
  go.catch((e) => toast.error(e, tr("servers.folder.openFailed")));
}

/** The folder a server's files are in, as the player reads it: a local folder, or a remote host's. */
export function serverWhere(s: Pick<ServerInstance, "kind" | "dir" | "remote"> | null | undefined): { local: string | null; remote: string | null } {
  if (!s) return { local: null, remote: null };
  if (s.kind === "remote") {
    const r = s.remote;
    return { local: null, remote: r?.host ? `${r.host}${r.dir ? `:${r.dir}` : ""}` : null };
  }
  return { local: s.dir ?? null, remote: null };
}

/** The server folder line: the path, Open folder (a folder on this PC), Copy path. Nothing when it has none. */
export function ServerFolder({ server, label = true }: { server: Pick<ServerInstance, "kind" | "dir" | "remote"> | null | undefined; label?: boolean }) {
  const t = useT();
  const { local, remote } = serverWhere(server);
  const path = local ?? remote;
  if (!path) return null;
  return (
    <span className="k-srv-folder" data-testid="server-folder">
      {label && <span className="k-label">{remote ? t("servers.folder.remote") : t("servers.folder.label")}</span>}
      <PathText path={path} />
      {local && <IconButton size="s" label={t("servers.folder.open")} icon={<FolderOpen />} onClick={() => openServerPath(local)} />}
      <IconButton size="s" label={t("servers.folder.copy")} icon={<Copy />} onClick={() => void copyText(path, t("servers.folder.copied"))} />
    </span>
  );
}
