// Reports sent without Discord: the key never reaches this window. Replies are read-only; more help is on Discord.
import { MoreHorizontal } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { useQueryClient } from "@tanstack/react-query";
import * as api from "../api/commands";
import type { AnonReport } from "../api/commands";
import { t, useT } from "../i18n";
import { Button, Card, ConfirmDanger, EmptyState, Menu, StatusPill, toast } from "../ui";
import { INVITE, ago, cq, errKind, openInDiscord, refreshReports, useCommunity, useCommunityUi, useReports } from "./state";
import { statusWord } from "./parts";

/** Read once when the page opens, not on every local change, and never retry the relay's off answer. */
export function useReportRefresh() {
  const qc = useQueryClient();
  const s = useCommunity().data;
  const asked = useRef(false);
  const [error, setError] = useState<unknown>(null);
  useEffect(() => {
    if (!s || asked.current) return;
    asked.current = true;
    if (s.anonOff) return;
    void refreshReports(qc).catch((e) => { setError(e); void qc.invalidateQueries({ queryKey: cq.status }); });
  }, [s, qc]);
  return s?.anonOff || errKind(error) === "anon_off";
}

export function reportLine(p: AnonReport) {
  const last = p.replies.at(-1);
  return last ? t("community.posts.lastReplyTeam", { name: last.name, ago: ago(last.at) }) : t("community.posts.noReply", { ago: ago(p.created) });
}

/** Shared by desktop and Deck. Text is plain, never HTML; null content and attachments point to Discord. */
export function ReportReplies({ report: p }: { report: AnonReport }) {
  const t = useT();
  return <div className="k-stack kc-replies" style={{ gap: 14 }}>
    {p.gone && <p className="kc-p k-muted">{t("community.reports.goneText")}</p>}
    {p.replies.map((r) => <section key={r.id} className="kc-reply">
      <div className="k-row" style={{ gap: 8, flexWrap: "wrap" }}><b>{r.name}</b><StatusPill tone="info">{t("community.reports.team")}</StatusPill><span className="k-hint">{ago(r.at)}{r.edited ? ` · ${t("community.reports.edited")}` : ""}</span></div>
      <p className="kc-p kc-reply-text">{r.text === null ? t("community.reports.unreadable") : r.text}</p>
      {r.attachments > 0 && <p className="kc-p k-muted">{t("community.reports.attachments", { count: r.attachments })}</p>}
    </section>)}
    {p.others > 0 && <p className="kc-p k-muted">{t("community.reports.others", { count: p.others })}</p>}
    <p className="kc-p">{t("community.reports.noAnswer")}</p>
  </div>;
}

export function ReportsCard({ signedIn, net }: { signedIn: boolean; net: boolean }) {
  const t = useT();
  const reports = useReports();
  const off = useReportRefresh();
  if (signedIn && !reports.data?.length) return null;
  return <Card title={t("community.reports.title")} sub={t("community.reports.sub")} data-testid="kc-reports">
    {off && <p className="kc-p k-muted">{t("community.reports.off")}</p>}
    {!reports.data?.length ? <EmptyState title={t("community.reports.empty")} /> : <div className="kc-posts">{reports.data.map((p) => <ReportRow key={p.id} p={p} net={net && !off} />)}</div>}
  </Card>;
}

function ReportRow({ p, net }: { p: AnonReport; net: boolean }) {
  const t = useT();
  const qc = useQueryClient();
  const selected = useCommunityUi((s) => s.report);
  const [expanded, setExpanded] = useState(selected === p.id);
  const [del, setDel] = useState(false);
  const ref = useRef<HTMLDivElement>(null);
  const w = statusWord(p);
  useEffect(() => { if (selected === p.id) { setExpanded(true); ref.current?.scrollIntoView({ block: "nearest" }); } }, [selected, p.id]);
  useEffect(() => { if (expanded && p.unread) void api.communityReportSeen(p.id).then((r) => qc.setQueryData(cq.reports, r)).catch((e) => toast.error(e)); }, [expanded, p.unread, p.replies.length, p.id, qc]);
  const change = (promise: Promise<AnonReport[]>) => promise.then((r) => { qc.setQueryData(cq.reports, r); }).catch((e) => { toast.error(e); throw e; });
  return <div ref={ref} className={"kc-report" + (p.unread ? " hot" : "")} data-testid="kc-report" data-post={p.id}>
    <div className="kc-post">
      <div className="kc-post-main">
        <div className="kc-post-title" title={p.reportId}>{p.title}</div>
        <div className="kc-post-line k-hint">{reportLine(p)} {p.replies.length > 0 ? t("community.posts.replies", { count: p.replies.length }) + "." : ""}</div>
      </div>
      <StatusPill tone={p.gone ? "idle" : w.tone}>{t(p.gone ? "community.reports.gone" : `community.posts.status.${w.key}`)}</StatusPill>
      <Button size="s" aria-expanded={expanded} onClick={() => { setExpanded(!expanded); useCommunityUi.getState().setReport(expanded ? null : p.id); }}>{t(expanded ? "community.reports.hide" : "community.reports.read")}</Button>
      <Menu label={t("community.posts.more", { title: p.title })} icon={<MoreHorizontal />} size="s" items={[
        { label: t("community.posts.copyLink"), onSelect: () => { navigator.clipboard?.writeText(p.url).then(() => toast.ok(t("community.posts.copied"))).catch(() => {}); } },
        { label: t(p.notify ? "community.reports.notifyOff" : "community.reports.notifyOn"), onSelect: () => { void change(api.communityReportNotify(p.id, !p.notify)).catch(() => {}); } },
        { label: t("community.posts.delete"), danger: true, disabled: !net || p.gone, onSelect: () => setDel(true) },
        { label: t("community.reports.remove"), onSelect: () => { void change(api.communityReportForget(p.id)).then(() => toast.info(t("community.reports.removed"))).catch(() => {}); } },
      ]} />
    </div>
    {expanded && <div className="kc-report-body">
      <ReportReplies report={p} />
      <div className="k-row" style={{ gap: 10 }}>
        <Button size="s" onClick={() => openInDiscord(INVITE)}>{t("community.join")}</Button>
        <Button size="s" onClick={() => openInDiscord(p.url)}>{t("community.posts.open")}</Button>
      </div>
    </div>}
    <ConfirmDanger open={del} onClose={() => setDel(false)} title={t("community.posts.deleteAsk")} word={t("common.confirmWord.delete")} action={t("common.delete")}
      message={<p>{t("community.posts.deleteText")}</p>} onConfirm={() => change(api.communityReportDelete(p.id))} />
  </div>;
}
