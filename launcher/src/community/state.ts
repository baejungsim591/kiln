// The Discord features' shared state for both UIs: the queries (settings, status, posts, feed, tester), the dialogs
// any page can open (send a report, sign in, what is sent and kept) with the report's draft, which outlives the dialog
// and a sign-in round trip, and the live feed from the backend (kiln://community).
//
// Requests: the settings and the status are local (no request). Posts, news and the tester's plan reach the relay;
// they are asked for only while the Community page is open (and the backend refreshes the posts every 5 minutes while
// signed in). With the page hidden in Settings nothing here asks for anything that leaves the PC.
import { useEffect } from "react";
import { useQuery, useQueryClient } from "@tanstack/react-query";
import { create } from "zustand";
import * as api from "../api/commands";
import type { CommunitySettings, LogTarget, ProblemKind, ReportDraft, SendFrom } from "../api/commands";
import { currentLocale, t } from "../i18n";
import { toast } from "../ui";

export const INVITE = "https://discord.gg/7pjr8SMTfU";
/** The Kiln Discord (its channels link opens the server in the Discord app; the web fallback is the invite). */
export const GUILD = "1568454645683195976";
/** "Open in Discord" for any Discord link (a post, the server, the invite): the Discord app when this PC has it, else the browser.
 *  Every Discord link goes this way; the browser opener (api.appOpenUrl) is for the rest (the backend hands it a Discord one too). */
export const openInDiscord = (url: string, fallback?: string) => { api.appOpenDiscord(url, fallback).catch((e) => toast.error(e)); };
export const PRIVACY_URL = "https://frostdev.io/kiln/privacy";
export const TERMS_URL = "https://frostdev.io/kiln/terms";
export const LINKS = {
  docs: "https://frostdev.io/kiln/wiki",
  issues: "https://github.com/frostdev-ops/kiln/issues",
  nexus: "https://www.nexusmods.com/enshrouded/mods/301",
  download: "https://frostdev.io/kiln/download",
};

export const cq = {
  settings: ["community", "settings"] as const,
  status: ["community", "status"] as const,
  posts: ["community", "posts"] as const,
  reports: ["community", "reports"] as const,
  feed: ["community", "feed"] as const,
  tester: ["community", "tester"] as const,
};

export const useCommunitySettings = () => useQuery({ queryKey: cq.settings, queryFn: api.communitySettingsGet, staleTime: 60_000 });
/** Whether the Community page, its tab, the reply count and "Send to Kiln support" show. False until known, so
 *  nothing hidden flashes up. */
export function useShown(): boolean {
  return useCommunitySettings().data?.shown === true;
}
export function useCommunity() {
  const shown = useShown();
  return useQuery({ queryKey: cq.status, queryFn: api.communityStatus, enabled: shown, refetchInterval: 60_000 });
}
/** The player's posts: asked for by the Community page (open) while signed in. */
export function usePosts(enabled: boolean) {
  return useQuery({ queryKey: cq.posts, queryFn: api.communityPosts, enabled, refetchInterval: 5 * 60_000, retry: false });
}
/** The reports sent without Discord, as last read (no request): the Community page and the Deck's tab. */
export function useReports() {
  const shown = useShown();
  return useQuery({ queryKey: cq.reports, queryFn: api.communityReports, enabled: shown, staleTime: 30_000 });
}
/** Asks Kiln support about the reports still open (the Community page, when it opens; the backend every 5 minutes). */
export function refreshReports(qc: ReturnType<typeof useQueryClient>) {
  return api.communityReportsRefresh().then((r) => { qc.setQueryData(cq.reports, r); return r; });
}

/** News and events: only the Community page asks, when it opens. */
export const useFeed = () => useQuery({ queryKey: cq.feed, queryFn: api.communityFeed, retry: false, staleTime: 10 * 60_000 });
export const useTester = (enabled = true) => useQuery({ queryKey: cq.tester, queryFn: api.testerStatus, enabled, retry: false });

/** Everything the page shows that may have changed, but not the public news (it is read once when the page opens). */
export const refreshCommunity = (qc: ReturnType<typeof useQueryClient>) =>
  qc.invalidateQueries({ predicate: (q) => q.queryKey[0] === "community" && q.queryKey[1] !== "feed" && q.queryKey[1] !== "prepare" });

export async function setCommunity(qc: ReturnType<typeof useQueryClient>, patch: Partial<Pick<CommunitySettings, "shown" | "presence" | "presencePack" | "notify">>) {
  const s = await api.communitySettingsSet(patch);
  qc.setQueryData(cq.settings, s);
  await refreshCommunity(qc);
  return s;
}

/** Where a report was started: its preselected kind. */
const KIND_OF: Record<SendFrom, ProblemKind> = { logs: "noload", banner: "noload", crash: "crash", community: "noload", deck: "noload" };

/** `session`: the prepared report this dialog shows and sends (a new one for another place or a new report).
 *  `sentAnon`: the report went without Discord (its replies show on the Community page). */
interface SendState { from: SendFrom; target: LogTarget | null; step: "write" | "check" | "sent"; draft: ReportDraft; sentUrl: string | null; session: number; sentAnon?: string | null }
let sendSession = 0;
const sameTarget = (a: LogTarget | null, b: LogTarget | null) => JSON.stringify(a) === JSON.stringify(b);
interface CommunityUi {
  send: SendState | null;
  /** The report sent without Discord whose replies are open on the Community page (a notification's Show opens it). */
  report: string | null;
  setReport: (id: string | null) => void;
  signIn: { resumeSend: boolean } | null;
  privacy: boolean;
  openSend: (from: SendFrom, target: LogTarget | null, kind?: ProblemKind) => void;
  setSend: (s: Partial<SendState>) => void;
  setDraft: (d: Partial<ReportDraft>) => void;
  closeSend: () => void;
  openSignIn: (resumeSend?: boolean) => void;
  closeSignIn: () => void;
  setPrivacy: (on: boolean) => void;
}

export const useCommunityUi = create<CommunityUi>((set, get) => ({
  send: null,
  report: null,
  setReport: (id) => set({ report: id }),
  signIn: null,
  privacy: false,
  openSend: (from, target, kind) => {
    const was = get().send;
    // a draft started earlier and not sent is offered again (the same words)
    if (was && was.step !== "sent") {
      const same = was.from === from && sameTarget(was.target, target);
      set({ send: { ...was, step: "write", from, target, session: same ? was.session : ++sendSession } });
      return;
    }
    set({ send: { from, target, step: "write", sentUrl: null, session: ++sendSession, draft: { title: "", kind: kind ?? KIND_OF[from], text: "", zip: "team", when: null } } });
  },
  setSend: (s) => { const cur = get().send; if (cur) set({ send: { ...cur, ...s } }); },
  setDraft: (d) => { const cur = get().send; if (cur) set({ send: { ...cur, draft: { ...cur.draft, ...d } } }); },
  closeSend: () => {
    const cur = get().send;
    // a sent report is done; an unsent draft with words in it is kept for the next "Send to Kiln support"
    const keep = cur && cur.step !== "sent" && (cur.draft.title || cur.draft.text);
    set({ send: keep ? { ...cur, step: "write" } : null });
    useSendOpen.setState({ open: false });
  },
  openSignIn: (resumeSend = false) => set({ signIn: { resumeSend } }),
  closeSignIn: () => set({ signIn: null }),
  setPrivacy: (on) => set({ privacy: on }),
}));

/** Whether the send dialog is showing (the draft can outlive it). */
export const useSendOpen = create<{ open: boolean }>(() => ({ open: false }));
export function openSendReport(from: SendFrom, target: LogTarget | null, kind?: ProblemKind) {
  useCommunityUi.getState().openSend(from, target, kind);
  useSendOpen.setState({ open: true });
}

/** The Community page with a report sent without Discord open at its replies (`deck`: the Deck's tab). */
export function showReport(id: string | null, deck = false) {
  useCommunityUi.getState().setReport(id);
  const want = deck ? "#/deck/community" : "#/community";
  if (typeof location !== "undefined" && location.hash !== want) location.hash = want;
}

/** The backend's live feed: refreshes the queries. A reply's system notification comes from the backend (when the
 *  player asked for them: the setting for a signed-in post, the report's own switch for one sent without Discord); the
 *  browser mock, which has none, shows the launcher's own notice instead. A notification's Show (`show`) opens the
 *  report. Mounted once by each shell. */
export function useCommunityFeed(deck = false) {
  const qc = useQueryClient();
  useEffect(() => {
    let off: (() => void) | undefined;
    let live = true;
    api.onKilnEvent("kiln://community", (e) => {
      void refreshCommunity(qc);
      if (e.kind === "show") { showReport(e.post ?? null, deck); return; }
      if (e.kind !== "reply" || api.isTauri()) return;
      const on = e.anonymous ? e.notify === true : qc.getQueryData<{ notify: boolean }>(cq.status)?.notify;
      if (!on) return;
      const action = e.anonymous
        ? { label: t("community.notify.show"), onClick: () => showReport(e.post ?? null, deck) }
        : e.url ? { label: t("community.posts.open"), onClick: () => openInDiscord(e.url!) } : null;
      toast.info(t("community.notify.title"), t("community.notify.detail", { by: e.by ?? "", title: e.title ?? "" }), { actions: action ? [action] : [] });
    }).then((f) => (live ? (off = f) : f()));
    return () => { live = false; off?.(); };
  }, [qc, deck]);
}

/** "2 hours ago" from an ISO time, in the current UI language (rough, as the rest of the launcher says it). */
export function ago(iso: string, now = Date.now()): string {
  const s = Math.max(0, (now - new Date(iso).getTime()) / 1000);
  if (s < 90) return t("common.time.justNow");
  const relative = new Intl.RelativeTimeFormat(currentLocale(), { numeric: "auto" });
  const m = Math.round(s / 60);
  if (m < 60) return relative.format(-m, "minute");
  const h = Math.round(m / 60);
  if (h < 36) return relative.format(-h, "hour");
  const d = Math.round(h / 24);
  // Keep the old fallback for invalid times rather than passing a non-finite value to Intl.
  return Number.isFinite(d) ? relative.format(-d, "day") : `${d} days ago`;
}

export const clockTime = (iso: string | null) => (iso ? new Date(iso).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" }) : "");
/** "Saturday 21 November, 20:00" in the player's time zone. */
export const eventTime = (iso: string) => {
  const d = new Date(iso);
  // a time the relay gave in words is shown as it is
  if (Number.isNaN(d.getTime())) return iso;
  return `${d.toLocaleDateString([], { weekday: "long", day: "numeric", month: "long" })}, ${d.toLocaleTimeString([], { hour: "numeric", minute: "2-digit" })}`;
};

/** The `detail.kind` of a community error ("offline", "relay", "not_member", ...). */
export const errKind = (e: unknown): string | null => {
  const d = (e as { detail?: { kind?: string } })?.detail;
  return d?.kind ?? null;
};

/** The page's one sentence under its title. */
export function sayLine(s: api.CommunityStatus | undefined, deck = false): string {
  if (!s) return "";
  const acct = s.account;
  if (!s.online) return acct && !deck ? t("community.say.offline", { time: clockTime(s.postsAsOf) }) : t("community.say.offlineOut");
  if (s.relay !== "ok" && acct) return t("community.say.relay", { time: clockTime(s.postsAsOf) });
  // signed out, a reply to a report sent without Discord: the count says so
  if (!acct) return s.unread ? t("community.say.unreadOut", { count: s.unread }) : deck ? t("community.deck.sayOut") : t("community.say.out");
  return s.unread ? t("community.say.unread", { name: acct.name, count: s.unread }) : t("community.say.in", { name: acct.name });
}

/** Whether a report goes without Discord: signed out, or signed in but not in the Kiln Discord (the owner: no sign-in
 *  or membership needed to send; replies show in the launcher; for more help, join the Discord). */
export const sendsAnonymously = (acct: api.CommunityAccount | null | undefined) => !acct || !acct.member;
