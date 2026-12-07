import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { SendError } from "../src/community/SendDialog";
import { DeckSendError } from "../src/community/DeckSend";

const blocked = { kind: "blocked", detail: {} };
const noop = () => {};
const desktop = (canSignIn: boolean, anon: boolean) => renderToStaticMarkup(
  <SendError err={blocked} anon={anon} size={1} retry={noop} sendWithout={noop} sendAnon={noop} save={noop} recheck={noop} signIn={canSignIn ? noop : undefined} />);
const deck = (canSignIn: boolean, anon: boolean) => renderToStaticMarkup(
  <DeckSendError err={blocked} anon={anon} size={1} canSignIn={canSignIn} />);

for (const [name, render] of [["desktop", desktop], ["Deck", deck]] as const) {
  test(`${name}: signed-in players are not told to sign in after a blocked report`, () => {
    // Non-members already have a Discord sign-in too, even though their reports go anonymously.
    for (const anon of [false, true]) {
      const html = render(false, anon);
      expect(html).toContain("The request was blocked");
      expect(html).toContain("blocked before reaching Kiln support");
      expect(html).toContain("Your draft is kept. Try again later.");
      expect(html.toLowerCase()).not.toContain("sign in");
      expect(html).not.toContain("Kiln support can&#x27;t be reached");
    }
  });

  test(`${name}: signed-out players may still try Discord after a blocked report`, () => {
    const html = render(true, true);
    expect(html).toContain("blocked before reaching Kiln support");
    expect(html).toContain("Your draft is kept");
    expect(html).toContain("sign in with Discord and send the report that way");
  });
}

// 12-06..12-07: the relay refused every report (422 `bad-zip`) and the window said "frostdev.io isn't answering". The
// backend's `rejected` kind (a JSON message, a plain-text line, no reason at all) is worded with what the relay said.
const ZIP = "This is not a Kiln support report: a file is not one of the text files a report holds.";
const rejected = (detail: Record<string, unknown>, kind = "rejected") => ({ kind, detail });
for (const [name, render] of [
  ["desktop", (err: ReturnType<typeof rejected>) => renderToStaticMarkup(<SendError err={err} anon={false} size={1} retry={noop} sendWithout={noop} sendAnon={noop} save={noop} recheck={noop} />)],
  ["Deck", (err: ReturnType<typeof rejected>) => renderToStaticMarkup(<DeckSendError err={err} anon={false} size={1} canSignIn={false} />)],
] as const) {
  test(`${name}: a refusal the relay gave shows its reason, not that frostdev.io isn't answering`, () => {
    // a JSON `message` and a plain-text line reach the window the same way: as `detail.reason`
    for (const kind of ["rejected", "bad_request"]) {
      const html = render(rejected({ status: 422, reason: ZIP }, kind));
      expect(html).toContain("Kiln support didn&#x27;t accept the report");
      expect(html).toContain("Kiln support said: This is not a Kiln support report: a file is not one of the text files a report holds. This is not a problem with your connection.");
      expect(html).toContain("Your report is kept");
      expect(html).not.toContain("isn&#x27;t answering");
      expect(html).not.toContain("can&#x27;t be reached");
    }
  });

  test(`${name}: a refusal with no reason (a web page) says it was a refusal and its code`, () => {
    const html = render(rejected({ status: 405, reason: null }));
    expect(html).toContain("Kiln support answered with an error (code 405) and no reason.");
    expect(html).not.toContain("isn&#x27;t answering");
  });

  test(`${name}: a real outage keeps the old words`, () => {
    const html = render({ kind: "relay", detail: {} });
    expect(html).toContain("frostdev.io isn&#x27;t answering");
  });
}

test("rejectedWords: the reason loses its last full stop and the words are in en.json", async () => {
  const { rejectedWords } = await import("../src/community/parts");
  expect(rejectedWords({ status: 409, reason: "This test build has no post in #testing yet." }).text)
    .toBe("Kiln support said: This test build has no post in #testing yet. This is not a problem with your connection. Your report is kept: try again later, or save the report and post it yourself.");
  expect(rejectedWords({ status: 422, reason: "   " }).text).toContain("(code 422)");
  expect(rejectedWords({}).text).toContain("(code 0)");
});
