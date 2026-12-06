// HTR, 2026-12-06: Share refused Item Skill Descriptions as "changed in its folder" because the mod rewrites its own log
// there at every start. When only log files are newer than the entry's import (`detail.onlyLogs`), the toast says so in
// one plain line, and "Use the changed files" stays its way out.
import { beforeEach, expect, test } from "bun:test";
import { QueryClient } from "@tanstack/react-query";
import { notifyLibraryChanged } from "../src/shell/libraryChanged";
import { useToasts } from "../src/ui";
import { t } from "../src/i18n";

beforeEach(() => useToasts.setState({ items: [] }));

const refusal = (onlyLogs?: boolean) => ({
  code: "hash_mismatch",
  message: "Item Skill Descriptions was changed in its folder",
  detail: { libraryChanged: { kind: "shroudtopia", id: "item-skill-text", version: "0.3.0", hash: "kdh1:473c2c4d" }, name: "Item Skill Descriptions",
    folder: "/library/shroudtopia/item-skill-text/0.3.0+473c2c4d", ...(onlyLogs === undefined ? {} : { onlyLogs }) },
});

test("only a rewritten log: the toast says it is the mod's own log and safe, with Use the changed files", () => {
  expect(notifyLibraryChanged(new QueryClient(), refusal(true), () => {})).toBe(true);
  const [item] = useToasts.getState().items;
  expect(String(item.title)).toBe("Item Skill Descriptions was changed in its folder");
  expect(String(item.detail)).toContain("Only its log file changed: the mod rewrites it itself, which is safe. \"Use the changed files\" fixes it.");
  expect(String(item.detail)).toContain(t("shell.libraryChanged.detail"));
  expect(item.actions?.map((a) => a.label)).toEqual(["Use the changed files"]);
});

test("another change, or an older backend without the flag: the toast is as before", () => {
  for (const onlyLogs of [false, undefined]) {
    useToasts.setState({ items: [] });
    expect(notifyLibraryChanged(new QueryClient(), refusal(onlyLogs))).toBe(true);
    const [item] = useToasts.getState().items;
    expect(String(item.detail)).toBe(t("shell.libraryChanged.detail"));
    expect(String(item.detail)).not.toContain("log file");
  }
});
