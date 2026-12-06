import type { AdminGameNames } from "../../api/admin";
import { fold } from "./logic";

/** Candidate IDs for item_search. The server resolves these against its current catalog. */
export function matchingItemIds(game: AdminGameNames | null, query: string): number[] {
  const q = fold(query.trim());
  if (!game || !q) return [];
  const exact: number[] = [], prefix: number[] = [], partial: number[] = [];
  const words = q.split(/\s+/);
  for (const [key, display] of Object.entries(game.items)) {
    const id = Number(key);
    if (!Number.isInteger(id) || id <= 0 || id > 0xffffffff) continue;
    const local = fold(display);
    const english = fold(game.englishItems?.[key] ?? "");
    if (local === q || english === q) exact.push(id);
    else if (q.length > 1) {
      if (local.startsWith(q) || english.startsWith(q)) prefix.push(id);
      else if (words.every(w => local.includes(w)) || words.every(w => english.includes(w))) partial.push(id);
    }
  }
  return [...exact, ...prefix, ...partial].slice(0, 50);
}
