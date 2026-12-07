//! The relay's endpoints as the launcher calls them. The contract (every path, request and answer) is written out in
//! docs/kiln/launcher/discord.md; this file is its client.
//!
//! - One base address ([`super::settings::RelayBase`], default `https://frostdev.io/kiln/relay`), reached through the
//!   [`crate::net`] layer: https only, that one host, no redirects, public addresses only, bounded answers, no URL query
//!   or header value in any error. The session key goes in `Authorization: Bearer <key>` and only to that host.
//! - DELETE is allowed for this client only ([`crate::net::Client::allow_delete`]): sign out, forget, a post the player
//!   deletes, stop testing.
//! - Every refusal becomes a [`crate::Error`] whose `detail.kind` the UI shows ([`Kind`]); a dropped connection is
//!   `offline`, a server that answers badly is `relay`.
//! - Ids from answers are checked before they go into a path; texts and links before they are kept or shown.

use super::settings::RelayBase;
use super::{Account, AnonPost, Feed, SupportPost};
use crate::net::{self, Body, Method, Request, Transport};
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

/// A JSON answer may be this long (posts, the feed: a few KiB).
pub const ANSWER_MAX: u64 = 256 * 1024;
/// Anonymous histories include up to 20 reports × 50 replies × 4000 characters, plus metadata and JSON escaping
/// (relay-api.md). Only that endpoint needs this larger, still bounded answer; the other endpoints keep ANSWER_MAX.
const ANONYMOUS_POSTS_MAX: u64 = 32 * 1024 * 1024;
/// The known-problems list may be this long.
pub const KNOWN_MAX: u64 = 512 * 1024;
/// The zip the relay takes (PLAN 7.3).
pub const ZIP_MAX: u64 = 8 * 1024 * 1024;

/// What went wrong, as the UI words it (`detail.kind`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    /// No answer: the network is down or frostdev.io can't be reached.
    Offline,
    /// frostdev.io answered, but not as the relay (5xx, nonsense, a refusal without reason).
    Relay,
    /// The session is unknown or ended: sign in again.
    Signin,
    /// Not in the Kiln Discord.
    NotMember,
    /// The Discord account is younger than three days.
    TooYoung,
    /// Too many reports.
    RateLimited,
    /// The zip is over the relay's limit.
    TooBig,
    /// A sign-in that ran out, or a post that is gone.
    Expired,
    NotFound,
    BadRequest,
    /** Discord refused the relay's request, or its rate limit holds it (`discord-refused`, `discord-rate-limited`):
     *  frostdev.io answered, so not an outage; the problem is on Kiln's side, not the player's connection. */
    Discord,
    /// Reports without a Discord sign-in are turned off on the relay (`anonymous-off`).
    AnonOff,
    /// A web security layer refused the request before the relay (a non-JSON 403).
    Blocked,
    /// The relay (or what is in front of it) answered with a refusal that has no words of its own (a 4xx such as 422
    /// `bad-zip`, 409, 415): `detail.reason` is what it said. frostdev.io answered, so this is not an outage.
    Rejected,
}

impl Kind {
    pub fn as_str(self) -> &'static str {
        match self {
            Kind::Offline => "offline",
            Kind::Relay => "relay",
            Kind::Signin => "signin",
            Kind::NotMember => "not_member",
            Kind::TooYoung => "too_young",
            Kind::RateLimited => "rate_limited",
            Kind::TooBig => "too_big",
            Kind::Expired => "expired",
            Kind::NotFound => "not_found",
            Kind::BadRequest => "bad_request",
            Kind::Discord => "discord",
            Kind::AnonOff => "anon_off",
            Kind::Blocked => "blocked",
            Kind::Rejected => "rejected",
        }
    }
}

/// The `detail.kind` of an error from here, if it has one.
pub fn kind_of(e: &Error) -> Option<&str> {
    e.detail.as_ref()?.get("kind")?.as_str()
}

fn err(code: ErrorCode, kind: Kind, message: &str) -> Error {
    Error::new(code, message).with_detail(json!({ "kind": kind.as_str() }))
}

pub fn offline() -> Error {
    err(ErrorCode::Network, Kind::Offline, "You're offline.")
}

pub fn relay_down() -> Error {
    err(ErrorCode::Network, Kind::Relay, "Kiln support isn't answering right now.")
}

/// An answer that is not a success, as an error with the relay's reason (`{"error": kind, ...}`).
pub fn refusal(status: u16, body: &[u8]) -> Error {
    let parsed = serde_json::from_slice::<Value>(body);
    let is_json = parsed.is_ok();
    let v = parsed.unwrap_or(Value::Null);
    // the relay may spell its reasons with dashes (`not-member`)
    let reason = v.get("error").and_then(Value::as_str).unwrap_or("").replace('-', "_");
    let reason = reason.as_str();
    let num = |k: &str| v.get(k).and_then(Value::as_u64);
    // Discord's reason as the UI may show it: one line of printable text, at most 160 characters, or nothing
    let line = |k: &str| v.get(k).and_then(Value::as_str).map(str::trim).filter(|s| !s.is_empty() && s.chars().count() <= 160 && !s.chars().any(char::is_control));
    match (status, reason) {
        // docs/relay-api.md: Discord refused the request (502) or rate-limits the relay (503). Told apart by the reason,
        // so a 502 page of frostdev.io's own (no JSON) stays an outage
        (_, "discord_refused") => Error::new(ErrorCode::Refused, "Discord didn't accept this from Kiln support.")
            .with_detail(json!({ "kind": Kind::Discord.as_str(), "limited": false, "status": num("discordStatus"), "code": num("discordCode"), "reason": line("discordMessage") })),
        (_, "discord_rate_limited") => Error::new(ErrorCode::Busy, "Discord asks Kiln support to wait before posting again.")
            .with_detail(json!({ "kind": Kind::Discord.as_str(), "limited": true, "waitMin": num("retryAfter").map(|s| s.max(1).div_ceil(60)) })),
        (401, _) => err(ErrorCode::AuthFailed, Kind::Signin, "Sign in with Discord again."),
        (403, "not_member") => err(ErrorCode::Refused, Kind::NotMember, "You're not in the Kiln Discord yet."),
        (403, "too_young" | "too_new") => err(ErrorCode::Refused, Kind::TooYoung, "This Discord account is too new to send reports."),
        (403, "anonymous_off") => err(ErrorCode::Refused, Kind::AnonOff, "Kiln support takes reports only with a Discord sign-in right now."),
        // the verifier, secret or one-time code is not this sign-in's: the UI words it as a relay that answered badly,
        // the sign-in tells it apart (a code a local page made up must not end the attempt)
        (403, "refused") => Error::new(ErrorCode::Refused, "Kiln support isn't answering right now.").with_detail(json!({ "kind": Kind::Relay.as_str(), "refused": true })),
        // A security layer can answer with a 403 HTML page before the relay. Do not call that an outage;
        // All JSON refusals keep their handling, including unknown or missing reasons and the blocked-account answer.
        (403, "") if !is_json => err(ErrorCode::Refused, Kind::Blocked, "The request was blocked before reaching Kiln support. Please try again later."),
        (429, "slow_down") => Error::new(ErrorCode::Busy, "Asked too soon.").with_detail(json!({ "kind": Kind::Relay.as_str(), "slow": true })),
        (404, _) => err(ErrorCode::NotFound, Kind::NotFound, "Kiln support doesn't know this any more."),
        (410, _) => err(ErrorCode::Timeout, Kind::Expired, "This has expired."),
        (413, _) => Error::new(ErrorCode::Refused, "The report is too big to send.")
            .with_detail(json!({ "kind": Kind::TooBig.as_str(), "size": num("size"), "limit": num("limit").unwrap_or(ZIP_MAX) })),
        (429, _) => {
            let last = v.get("last").or_else(|| v.get("lastPost")).and_then(Value::as_str).filter(|u| super::is_discord_url(u));
            // which limit (docs/relay-api.md: `hour` and `day` per account, `network` per network, a rolling 24 hours for
            // the last two) and until when (`retryAt`); the UI words each limit apart
            // `anonymous`: everyone's reports without a sign-in together (their 429 also says `sent`)
            let limit = v.get("limit").and_then(Value::as_str).filter(|l| matches!(*l, "hour" | "day" | "network" | "anonymous"));
            let sent = num("sent").or(match limit { Some("hour") => Some(3), Some("day") => Some(10), Some("network") => Some(20), _ => None });
            let wait = num("waitMin").or_else(|| {
                let at = crate::util::parse_rfc3339(v.get("retryAt")?.as_str()?)?;
                Some(((at - crate::util::now_unix()).max(60) as u64).div_ceil(60))
            });
            // the words fit every sending limit (reports, test results, Volunteer): the UI says more for a report
            Error::new(ErrorCode::Busy, "Kiln support asks you to wait before sending again.")
                .with_detail(json!({ "kind": Kind::RateLimited.as_str(), "limit": limit, "sent": sent, "waitMin": wait, "last": last }))
        }
        (400, _) => rejection(status, ErrorCode::InvalidArgument, Kind::BadRequest, "Kiln support could not read the request.".into(), reason_of(&v, is_json, body)),
        // Any other 4xx is an answer, not an outage: the relay's reason is kept for the UI (a 422 `bad-zip` read as
        // "frostdev.io isn't answering" from 12-06 to 12-07). Not 408 (a timeout) or 407 (a proxy on the player's side, not
        // the relay), and not a JSON 403 without a reason we know: a blocked account gets the same words as a relay that
        // is down (PLAN 7.3).
        (400..=499, _) if !matches!(status, 403 | 407 | 408) => {
            let reason = reason_of(&v, is_json, body);
            let message = reason.as_ref().map_or_else(|| format!("Kiln support answered with an error (code {status})."), |r| format!("Kiln support said: {r}"));
            rejection(status, ErrorCode::Refused, Kind::Rejected, message, reason)
        }
        _ => relay_down(),
    }
}

/// How long the reason of a [`Kind::Rejected`] answer may be (characters, then an ellipsis).
const REASON_MAX: usize = 200;

/// A refusal with its status and the relay's reason, for the UI's words.
fn rejection(status: u16, code: ErrorCode, kind: Kind, message: String, reason: Option<String>) -> Error {
    Error::new(code, message).with_detail(json!({ "kind": kind.as_str(), "status": status, "reason": reason }))
}

/// What a refusal says, as one printable line: a JSON body's `message` (the relay's sentence for players), else
/// `reason`, else its `error` code as words ("bad zip"); a body that is not JSON: its first line, unless it is a web page
/// (a security layer's HTML). Control characters and runs of spaces go, a long text is cut. `None` when there is nothing.
fn reason_of(v: &Value, is_json: bool, body: &[u8]) -> Option<String> {
    let text = if is_json {
        let text = |k: &str| v.get(k).and_then(Value::as_str).filter(|s| !s.trim().is_empty()).map(str::to_string);
        text("message").or_else(|| text("reason")).or_else(|| {
            let code = v.get("error").and_then(Value::as_str)?;
            (!code.is_empty() && code.len() <= 40 && code.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')).then(|| code.replace(['-', '_'], " "))
        })?
    } else {
        let head = &body[..body.len().min(2048)];
        let text = match std::str::from_utf8(head) {
            Ok(t) => t,
            // a character cut at the end of the 2 KiB read is fine; bytes that are not text are not a reason
            Err(e) if e.error_len().is_none() => std::str::from_utf8(&head[..e.valid_up_to()]).ok()?,
            Err(_) => return None,
        };
        // a byte order mark before a page is still a page
        let text = text.trim_start_matches('\u{feff}').trim();
        if text.starts_with('<') {
            return None;
        }
        text.lines().map(str::trim).find(|l| !l.is_empty())?.to_string()
    };
    // invisible format characters go too (direction overrides, zero-width ones), so the text reads as it is stored
    let line = text.chars().filter(|c| !is_format_char(*c)).map(|c| if c.is_control() { ' ' } else { c }).collect::<String>().split_whitespace().collect::<Vec<_>>().join(" ");
    if line.is_empty() {
        return None;
    }
    Some(if line.chars().count() > REASON_MAX { format!("{}\u{2026}", line.chars().take(REASON_MAX).collect::<String>()) } else { line })
}

/// Unicode format characters a shown text must not carry: soft hyphen, direction marks and overrides, zero-width
/// characters, the byte order mark, interlinear annotation.
fn is_format_char(c: char) -> bool {
    matches!(c, '\u{ad}' | '\u{61c}' | '\u{180e}' | '\u{200b}'..='\u{200f}' | '\u{202a}'..='\u{202e}' | '\u{2060}'..='\u{206f}' | '\u{feff}' | '\u{fff9}'..='\u{fffb}')
}

/// `[A-Za-z0-9_-]{1,64}`: what may go into a path.
pub fn check_id(id: &str) -> Result<&str> {
    if !id.is_empty() && id.len() <= 64 && id.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_') {
        Ok(id)
    } else {
        Err(Error::invalid("That id can't be sent to Kiln support."))
    }
}

/// The session key as the relay gave it: printable ASCII without spaces, 16 to 512 characters.
pub fn check_session(key: &str) -> Result<&str> {
    if (16..=512).contains(&key.len()) && key.bytes().all(|b| (0x21..=0x7e).contains(&b)) {
        Ok(key)
    } else {
        Err(Error::new(ErrorCode::Parse, "Kiln support sent a sign-in the launcher cannot keep."))
    }
}

// ---------------------------------------------------------------- shapes

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum SigninMode {
    /// Desktop: the system browser, back through a one-time listener on 127.0.0.1.
    Browser,
    /// Deck: a QR code and a short code for a phone.
    Qr,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Device {
    /// A desktop or laptop (the relay's word: `desktop`).
    #[serde(rename = "desktop")]
    Pc,
    Deck,
}

/// `POST /signin`.
#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SigninRequest {
    pub mode: SigninMode,
    /// Also join the Kiln Discord (asks Discord for `guilds.join`).
    pub join: bool,
    /// `base64url(sha256(secret))`; the secret proves the attempt is this launcher's at the exchange and at each poll.
    pub challenge: String,
    /// Browser mode: the loopback port the relay sends the browser back to.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub port: Option<u16>,
    pub device: Device,
    /// The launcher's version (the phone page shows it).
    pub version: String,
}

/// The answer to `POST /signin`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SigninStarted {
    pub id: String,
    /// The short code both screens show (QR pairing); empty in browser mode.
    #[serde(default)]
    pub code: String,
    /// What the browser or the phone opens (https on frostdev.io).
    pub url: String,
    pub expires_at: String,
}

impl SigninStarted {
    fn checked(self, base: &RelayBase) -> Result<SigninStarted> {
        let site_ok = crate::net::policy::parse_url(&self.url).is_ok_and(|u| u.host == base.host || u.host == super::settings::RELAY_SITE);
        let code_ok = self.code.len() <= 12 && self.code.bytes().all(|b| b.is_ascii_uppercase() || b.is_ascii_digit() || b == b'-');
        if check_id(&self.id).is_err() || !site_ok || !code_ok || crate::util::parse_rfc3339(&self.expires_at).is_none() {
            return Err(relay_down());
        }
        Ok(self)
    }
}

/// A session the relay handed out.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
pub struct Grant {
    /// The session key (the relay's field may be `token`).
    #[serde(alias = "token")]
    pub session: String,
    pub account: Account,
}

impl Grant {
    fn checked(self) -> Result<Grant> {
        check_session(&self.session)?;
        self.account.validate()?;
        Ok(self)
    }
}

/// The answer to `POST /reports/anonymous`.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AnonSent {
    pub post: AnonPost,
    /// The report's key (43 base64url characters): kept on this PC with the report, never shown.
    pub key: String,
    pub report_id: String,
    #[serde(default)]
    pub known: Option<String>,
    #[serde(default)]
    pub tags: Vec<String>,
}

/// `POST /signin/poll`'s answer.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PollState {
    Waiting,
    Approved(Grant),
    Denied,
    Expired,
    Canceled,
}

// ---------------------------------------------------------------- the transport for a relay on this machine

/// Plain HTTP to one address on this machine: the tests' fake relay, and (debug builds only, see the launcher) a relay
/// a developer runs locally. It sends what [`net::Client`] checked, to `addr` instead of the URL's host.
pub struct LoopbackTransport {
    addr: std::net::SocketAddr,
}

impl LoopbackTransport {
    /// Refuses anything but a loopback address.
    pub fn new(addr: std::net::SocketAddr) -> Result<LoopbackTransport> {
        if !addr.ip().is_loopback() {
            return Err(Error::new(ErrorCode::Refused, "Only a relay on this machine can be reached without https."));
        }
        Ok(LoopbackTransport { addr })
    }
}

impl Transport for LoopbackTransport {
    fn exchange(&self, req: net::WireRequest) -> Result<net::Response> {
        use std::io::{Read, Write};
        let fail = || net::network_error(&req.url);
        let mut c = std::net::TcpStream::connect_timeout(&self.addr, std::time::Duration::from_secs(5)).map_err(|_| fail())?;
        c.set_read_timeout(Some(std::time::Duration::from_secs(10))).map_err(|_| fail())?;
        let mut head = format!("{} {} HTTP/1.1\r\nHost: {}\r\nConnection: close\r\n", req.method.as_str(), req.url.path_and_query, req.url.host);
        for (k, v) in &req.headers {
            head.push_str(&format!("{k}: {v}\r\n"));
        }
        let len = req.body.len();
        if len > 0 || matches!(req.method, Method::Post | Method::Put | Method::Patch | Method::Delete) {
            head.push_str(&format!("Content-Length: {len}\r\n"));
        }
        head.push_str("\r\n");
        c.write_all(head.as_bytes()).map_err(|_| fail())?;
        match req.body {
            Body::Empty => {}
            Body::Bytes(b) => c.write_all(&b).map_err(|_| fail())?,
            Body::File { file, len } => {
                std::io::copy(&mut net::Exactly::new(file, len), &mut c).map_err(|_| fail())?;
            }
            Body::Reader { reader, len } => {
                std::io::copy(&mut net::Exactly::new(reader, len), &mut c).map_err(|_| fail())?;
            }
        }
        let mut raw = Vec::new();
        c.take(req.max_response + 64 * 1024).read_to_end(&mut raw).map_err(|_| fail())?;
        let end = raw.windows(4).position(|w| w == b"\r\n\r\n").ok_or_else(fail)?;
        let text = String::from_utf8_lossy(&raw[..end]).into_owned();
        let mut lines = text.split("\r\n");
        let status: u16 = lines.next().and_then(|l| l.split(' ').nth(1)).and_then(|s| s.parse().ok()).ok_or_else(fail)?;
        let headers: Vec<(String, String)> = lines.filter_map(|l| l.split_once(':')).map(|(k, v)| (k.trim().to_string(), v.trim().to_string())).collect();
        let mut body = raw[end + 4..].to_vec();
        if let Some(n) = headers.iter().find(|(k, _)| k.eq_ignore_ascii_case("content-length")).and_then(|(_, v)| v.parse::<usize>().ok()) {
            body.truncate(n);
        }
        if body.len() as u64 > req.max_response {
            return Err(net::too_large(&req.url));
        }
        Ok(net::Response { status, headers, body })
    }
}

// ---------------------------------------------------------------- the client

/// A request body: JSON, or a multipart form (a report with its zip).
pub enum Payload {
    None,
    Json(Value),
    /// (name, content type, file name, bytes)
    Form(Vec<(String, String, Option<String>, Vec<u8>)>),
}

/// What goes with a report's draft.
pub enum Attachment<'z> {
    /// (file name, the zip): the team's copy, or attached to the public post.
    Zip(&'z str, &'z [u8]),
    /// report.json alone, for the post, when nobody gets the zip.
    ReportJson(&'z [u8]),
}

pub struct Relay<'a> {
    client: net::Client<'a>,
    base: RelayBase,
    session: Option<String>,
}

impl<'a> Relay<'a> {
    /// `version`: the launcher's (the User-Agent says `kiln-launcher/<version>` and nothing else).
    pub fn new(base: RelayBase, transport: &'a dyn Transport, version: &str) -> Relay<'a> {
        let policy = net::Policy::new("Kiln support").credential_host(&base.host);
        Relay { client: net::Client::new(policy, transport, &format!("kiln-launcher/{version}")).allow_delete(), base, session: None }
    }

    pub fn with_session(mut self, key: &str) -> Relay<'a> {
        self.session = Some(key.to_string());
        self
    }

    pub fn base(&self) -> &RelayBase {
        &self.base
    }

    /// One call: the answer's body on a 2xx, else the refusal as an error.
    pub fn call(&self, method: Method, path: &str, payload: Payload, auth: bool, max: u64) -> Result<Vec<u8>> {
        let mut req = Request::new(method, self.base.url(path)).max_response(max).header("Accept", "application/json");
        if auth {
            let key = self.session.as_deref().ok_or_else(|| err(ErrorCode::AuthFailed, Kind::Signin, "Sign in with Discord first."))?;
            req = req.header("Authorization", &format!("Bearer {key}"));
        }
        req = match payload {
            Payload::None => req,
            Payload::Json(v) => req.json(&v),
            Payload::Form(parts) => {
                let boundary = format!("kiln-{}", crate::hash::hex(&crate::util::random_bytes::<12>()?));
                let body = form_body(&boundary, &parts);
                req.header("Content-Type", &format!("multipart/form-data; boundary={boundary}")).body(Body::Bytes(body))
            }
        };
        let resp = self.client.send(req).map_err(|e| match e.code {
            ErrorCode::Network => offline(),
            ErrorCode::Timeout => relay_down(),
            // too large an answer, a redirect: not the relay we know
            _ if e.code == ErrorCode::Refused && !e.message.contains("Nothing was sent") => relay_down(),
            _ => e,
        })?;
        if (200..300).contains(&resp.status) {
            Ok(resp.body)
        } else {
            Err(refusal(resp.status, &resp.body))
        }
    }

    fn json<T: for<'de> Deserialize<'de>>(&self, method: Method, path: &str, payload: Payload, auth: bool, max: u64) -> Result<T> {
        let body = self.call(method, path, payload, auth, max)?;
        serde_json::from_slice(&body).map_err(|_| relay_down())
    }

    // ---- sign-in

    pub fn signin_start(&self, req: &SigninRequest) -> Result<SigninStarted> {
        let v = serde_json::to_value(req)?;
        self.json::<SigninStarted>(Method::Post, "/signin", Payload::Json(v), false, ANSWER_MAX)?.checked(&self.base)
    }

    /// Desktop: the one-time code from the loopback and the secret behind the challenge.
    pub fn signin_exchange(&self, id: &str, code: &str, verifier: &str) -> Result<Grant> {
        let v = json!({ "id": check_id(id)?, "code": code, "verifier": verifier });
        self.json::<Grant>(Method::Post, "/signin/exchange", Payload::Json(v), false, ANSWER_MAX)?.checked()
    }

    /// Deck (and the desktop's fallback when the loopback is blocked): whether the attempt was approved.
    pub fn signin_poll(&self, id: &str, secret: &str) -> Result<PollState> {
        #[derive(Deserialize)]
        struct Answer {
            state: String,
            #[serde(default, alias = "token")]
            session: Option<String>,
            #[serde(default)]
            account: Option<Account>,
        }
        let v = json!({ "id": check_id(id)?, "secret": secret });
        let a: Answer = match self.json(Method::Post, "/signin/poll", Payload::Json(v), false, ANSWER_MAX) {
            Err(e) if kind_of(&e) == Some("expired") || kind_of(&e) == Some("not_found") => return Ok(PollState::Expired),
            // asked again too soon: still waiting
            Err(e) if e.detail.as_ref().and_then(|d| d.get("slow")).is_some() => return Ok(PollState::Waiting),
            r => r?,
        };
        Ok(match a.state.as_str() {
            "waiting" => PollState::Waiting,
            "approved" => match (a.session, a.account) {
                (Some(session), Some(account)) => PollState::Approved(Grant { session, account }.checked()?),
                _ => return Err(relay_down()),
            },
            "denied" => PollState::Denied,
            "canceled" | "cancelled" => PollState::Canceled,
            "expired" => PollState::Expired,
            _ => return Err(relay_down()),
        })
    }

    // ---- the account

    pub fn me(&self) -> Result<Account> {
        #[derive(Deserialize)]
        struct Answer {
            account: Account,
        }
        let a: Answer = self.json(Method::Get, "/me", Payload::None, true, ANSWER_MAX)?;
        a.account.validate()?;
        Ok(a.account)
    }

    pub fn signout(&self) -> Result<()> {
        self.call(Method::Delete, "/session", Payload::None, true, ANSWER_MAX).map(drop)
    }

    /// "Sign out and forget me"; `posts`: also delete the player's support posts on Discord.
    pub fn forget(&self, posts: bool) -> Result<()> {
        self.call(Method::Delete, if posts { "/me?posts=1" } else { "/me?posts=0" }, Payload::None, true, ANSWER_MAX).map(drop)
    }

    // ---- reports and posts

    /// `draft`: [`super::post::wire`]; `with`: the zip (file name, bytes), or report.json alone when the player chose
    /// that nobody gets the zip ([`crate::report::public_json`]): the relay builds the post from either.
    pub fn report(&self, draft: Value, with: Attachment) -> Result<SupportPost> {
        #[derive(Deserialize)]
        struct Answer {
            post: SupportPost,
        }
        let a: Answer = self.json(Method::Post, "/reports", report_form(draft, with)?, true, ANSWER_MAX)?;
        a.post.validate()?;
        Ok(a.post)
    }

    /// A report without a Discord sign-in (docs/kiln/launcher/discord.md, "Sending without Discord"): the same form,
    /// never with the session, so nothing ties it to an account. The answer's key is the only way to its replies.
    pub fn report_anonymous(&self, draft: Value, with: Attachment) -> Result<AnonSent> {
        let a: AnonSent = self.json(Method::Post, "/reports/anonymous", report_form(draft, with)?, false, ANSWER_MAX)?;
        check_session(&a.key).map_err(|_| relay_down())?;
        Ok(AnonSent { post: a.post.cleaned()?, ..a })
    }

    /// The posts of reports sent without a sign-in, by their keys (in the body, never in the address): one answer per
    /// key, in their order, `None` for a report the relay no longer knows. No keys: nothing is asked.
    pub fn anonymous_posts(&self, keys: &[String]) -> Result<Vec<Option<AnonPost>>> {
        if keys.is_empty() {
            return Ok(Vec::new());
        }
        #[derive(Deserialize)]
        struct Answer {
            posts: Vec<Option<AnonPost>>,
        }
        let a: Answer = self.json(Method::Post, "/anonymous/posts", Payload::Json(json!({ "keys": keys })), false, ANONYMOUS_POSTS_MAX)?;
        if a.posts.len() != keys.len() {
            return Err(relay_down());
        }
        a.posts.into_iter().map(|p| p.map(AnonPost::cleaned).transpose()).collect()
    }

    /// "Delete my post" for a report sent without a sign-in.
    pub fn anonymous_delete(&self, key: &str) -> Result<()> {
        let key = check_session(key).map_err(|_| Error::invalid("That report's key can't be sent to Kiln support."))?;
        self.call(Method::Post, "/anonymous/delete", Payload::Json(json!({ "key": key })), false, ANSWER_MAX).map(drop)
    }

    pub fn posts(&self) -> Result<Vec<SupportPost>> {
        #[derive(Deserialize)]
        struct Answer {
            posts: Vec<SupportPost>,
        }
        let a: Answer = self.json(Method::Get, "/posts", Payload::None, true, ANSWER_MAX)?;
        // a post that can't be shown is left out, not the whole list
        Ok(a.posts.into_iter().filter(|p| p.validate().is_ok()).take(200).collect())
    }

    pub fn post_seen(&self, id: &str) -> Result<()> {
        self.call(Method::Post, &format!("/posts/{}/seen", check_id(id)?), Payload::None, true, ANSWER_MAX).map(drop)
    }

    pub fn post_solved(&self, id: &str) -> Result<()> {
        self.call(Method::Post, &format!("/posts/{}/solved", check_id(id)?), Payload::None, true, ANSWER_MAX).map(drop)
    }

    pub fn post_delete(&self, id: &str) -> Result<()> {
        self.call(Method::Delete, &format!("/posts/{}", check_id(id)?), Payload::None, true, ANSWER_MAX).map(drop)
    }

    // ---- public

    /// News and events (no session is sent, even when there is one).
    pub fn feed(&self) -> Result<Feed> {
        Ok(self.json::<Feed>(Method::Get, "/feed", Payload::None, false, ANSWER_MAX)?.cleaned())
    }

    /// The known-problems list (no session is sent).
    pub fn known_issues(&self) -> Result<super::known::KnownList> {
        let body = self.call(Method::Get, "/known-issues", Payload::None, false, KNOWN_MAX)?;
        super::known::KnownList::parse(&body).map_err(|_| relay_down())
    }

    // ---- testers

    pub fn tester(&self) -> Result<super::testers::RemoteTester> {
        self.json(Method::Get, "/tester", Payload::None, true, ANSWER_MAX)
    }

    pub fn tester_join(&self, hardware: &super::hardware::Hardware, beta: bool) -> Result<()> {
        let v = json!({ "hardware": hardware.wire(), "beta": beta });
        self.call(Method::Post, "/tester", Payload::Json(v), true, ANSWER_MAX).map(drop)
    }

    // (`GET /tester` answers `{tester, hardware, results}`; a `plan` beside them is read when the relay serves one.)

    pub fn tester_leave(&self) -> Result<()> {
        self.call(Method::Delete, "/tester", Payload::None, true, ANSWER_MAX).map(drop)
    }

    pub fn tester_results(&self, results: Value, zip: Option<(&str, &[u8])>) -> Result<super::testers::ResultMark> {
        let mut parts = vec![("results".to_string(), "application/json".to_string(), None, results.to_string().into_bytes())];
        if let Some((name, z)) = zip {
            parts.push(("zip".to_string(), "application/zip".to_string(), Some(name.to_string()), z.to_vec()));
        }
        #[derive(Deserialize)]
        struct Answer {
            result: super::testers::ResultMark,
        }
        Ok(self.json::<Answer>(Method::Post, "/tester/results", Payload::Form(parts), true, ANSWER_MAX)?.result)
    }
}

/// The report form both report calls send: the draft, and the zip or report.json alone. A zip over the relay's limit
/// is refused here, before anything is sent.
fn report_form(draft: Value, with: Attachment) -> Result<Payload> {
    if let Attachment::Zip(_, z) = &with
        && z.len() as u64 > ZIP_MAX
    {
        return Err(refusal(413, json!({ "error": "too_big", "size": z.len(), "limit": ZIP_MAX }).to_string().as_bytes()));
    }
    let mut parts = vec![("draft".to_string(), "application/json".to_string(), None, draft.to_string().into_bytes())];
    match with {
        Attachment::Zip(name, z) => parts.push(("zip".to_string(), "application/zip".to_string(), Some(name.to_string()), z.to_vec())),
        Attachment::ReportJson(j) => parts.push(("report".to_string(), "application/json".to_string(), Some("report.json".to_string()), j.to_vec())),
    }
    Ok(Payload::Form(parts))
}

fn form_body(boundary: &str, parts: &[(String, String, Option<String>, Vec<u8>)]) -> Vec<u8> {
    let mut out = Vec::new();
    for (name, ctype, file, bytes) in parts {
        let file = file.as_ref().map(|f| format!("; filename=\"{}\"", f.replace(['"', '\r', '\n'], ""))).unwrap_or_default();
        out.extend_from_slice(format!("--{boundary}\r\nContent-Disposition: form-data; name=\"{name}\"{file}\r\nContent-Type: {ctype}\r\n\r\n").as_bytes());
        out.extend_from_slice(bytes);
        out.extend_from_slice(b"\r\n");
    }
    out.extend_from_slice(format!("--{boundary}--\r\n").as_bytes());
    out
}

#[cfg(test)]
mod tests {
    use super::super::testing::{multipart, ok, status, FakeRelay};
    use super::*;

    const KEY: &str = "kiln_s_0123456789abcdefghijklmnop";

    fn base() -> RelayBase {
        super::super::settings::relay_base(super::super::settings::DEFAULT_RELAY).unwrap()
    }

    fn account() -> Value {
        json!({ "id": "731204485922648124", "name": "emberfox", "member": true, "tester": false })
    }

    #[test]
    fn me_sends_the_session_key_and_the_version_only() {
        let fake = FakeRelay::start(|_| ok(json!({ "account": account() })));
        let t = fake.transport();
        let a = Relay::new(base(), &t, "0.2.0-dev.29.18").with_session(KEY).me().unwrap();
        assert_eq!(a.name, "emberfox");
        let seen = fake.seen();
        assert_eq!(seen.len(), 1);
        assert_eq!((seen[0].method.as_str(), seen[0].target.as_str()), ("GET", "/kiln/relay/me"));
        assert_eq!(seen[0].header("authorization"), Some(format!("Bearer {KEY}").as_str()));
        assert_eq!(seen[0].header("user-agent"), Some("kiln-launcher/0.2.0-dev.29.18"));
        assert_eq!(seen[0].header("host"), Some("frostdev.io"));
        assert!(seen[0].header("cookie").is_none() && seen[0].header("referer").is_none());
    }

    #[test]
    fn the_public_feed_never_carries_the_session() {
        let fake = FakeRelay::start(|_| ok(json!({ "releases": [{ "title": "Kiln 0.2.0-dev.29.18", "date": "2026-11-17T10:00:00Z", "line": "Notes.", "url": "https://frostdev.io/kiln/download" }], "events": [] })));
        let t = fake.transport();
        let f = Relay::new(base(), &t, "1").with_session(KEY).feed().unwrap();
        assert_eq!(f.releases.len(), 1);
        assert!(fake.seen()[0].header("authorization").is_none());
    }

    #[test]
    fn refusals_become_the_kinds_the_ui_words() {
        let cases: Vec<(u16, Value, &str)> = vec![
            (401, json!({}), "signin"),
            (403, json!({ "error": "not_member" }), "not_member"),
            (403, json!({ "error": "too_young" }), "too_young"),
            (403, json!({ "error": "blocked" }), "relay"),
            (404, json!({}), "not_found"),
            (413, json!({ "error": "too_big", "size": 21_400_000, "limit": 8_388_608 }), "too_big"),
            (429, json!({ "error": "rate_limited", "sent": 3, "waitMin": 38, "last": "https://discord.com/channels/1/2" }), "rate_limited"),
            (500, json!({}), "relay"),
            (502, Value::Null, "relay"),
        ];
        for (code, body, kind) in cases {
            let b = body.clone();
            let fake = FakeRelay::start(move |_| status(code, b.clone()));
            let t = fake.transport();
            let e = Relay::new(base(), &t, "1").with_session(KEY).posts().unwrap_err();
            assert_eq!(kind_of(&e), Some(kind), "{code} {body}");
            if kind == "rate_limited" {
                let d = e.detail.clone().unwrap();
                assert_eq!((d["sent"].as_u64(), d["waitMin"].as_u64(), d["last"].as_str()), (Some(3), Some(38), Some("https://discord.com/channels/1/2")));
            }
            if kind == "too_big" {
                assert_eq!(e.detail.unwrap()["limit"], 8_388_608);
            }
        }
    }

    #[test]
    fn the_relays_dashed_reasons_and_its_retry_time_read_the_same() {
        assert_eq!(kind_of(&refusal(403, br#"{"error":"not-member","invite":"https://discord.gg/7pjr8SMTfU"}"#)), Some("not_member"));
        assert_eq!(kind_of(&refusal(403, br#"{"error":"too-new","retryAt":"2026-11-20T00:00:00.000Z"}"#)), Some("too_young"));
        assert_eq!(kind_of(&refusal(401, br#"{"error":"signed-out"}"#)), Some("signin"));
        assert_eq!(kind_of(&refusal(503, br#"{"error":"unavailable"}"#)), Some("relay"));
        let at = crate::util::rfc3339(crate::util::now_unix() + 38 * 60 - 10);
        let e = refusal(429, format!(r#"{{"error":"rate-limited","limit":"hour","retryAt":"{at}","lastPost":"https://discord.com/channels/1/2"}}"#).as_bytes());
        let d = e.detail.unwrap();
        assert_eq!((d["kind"].as_str(), d["sent"].as_u64(), d["waitMin"].as_u64(), d["last"].as_str()), (Some("rate_limited"), Some(3), Some(38), Some("https://discord.com/channels/1/2")));
        assert_eq!(d["limit"], "hour");
        // the day's and the network's limits say which they are (the UI words them apart: not "in the last hour")
        let at = crate::util::rfc3339(crate::util::now_unix() + 5 * 3600);
        for (limit, sent) in [("day", 10), ("network", 20)] {
            let d = refusal(429, format!(r#"{{"error":"rate-limited","limit":"{limit}","retryAt":"{at}","lastPost":null}}"#).as_bytes()).detail.unwrap();
            assert_eq!((d["limit"].as_str(), d["sent"].as_u64(), d["waitMin"].as_u64(), d["last"].is_null()), (Some(limit), Some(sent), Some(300), true));
        }
        // a limit the launcher doesn't know is left out, not guessed
        assert!(refusal(429, br#"{"error":"rate-limited","limit":"week"}"#).detail.unwrap()["limit"].is_null());
        // the session's field may be called token
        let g: Grant = serde_json::from_value(json!({ "token": KEY, "account": account() })).unwrap();
        assert_eq!(g.session, KEY);
    }

    #[test]
    fn discords_refusal_and_rate_limit_are_told_apart_from_an_outage() {
        // Discord refused the relay's request: its status, code and reason, for the UI's "Discord didn't accept it"
        let e = refusal(502, br#"{"error":"discord-refused","message":"Discord did not accept this.","discordStatus":400,"discordCode":50035,"discordMessage":"Invalid Form Body (name: This field is required)"}"#);
        let d = e.detail.unwrap();
        assert_eq!(d["kind"], "discord");
        assert_eq!(d["limited"], false);
        assert_eq!((d["status"].as_u64(), d["code"].as_u64(), d["reason"].as_str()), (Some(400), Some(50035), Some("Invalid Form Body (name: This field is required)")));
        // a reason that is not one short line is left out, not shown
        let d = refusal(502, format!(r#"{{"error":"discord-refused","discordStatus":403,"discordCode":null,"discordMessage":"{}"}}"#, "x".repeat(400)).as_bytes()).detail.unwrap();
        assert_eq!((d["kind"].as_str(), d["status"].as_u64(), d["code"].is_null(), d["reason"].is_null()), (Some("discord"), Some(403), true, true));
        assert!(refusal(502, br#"{"error":"discord-refused","discordStatus":403,"discordMessage":"Missing\u001bAccess"}"#).detail.unwrap()["reason"].is_null());
        // Discord's rate limit: when to try again, in minutes (at least one)
        let d = refusal(503, br#"{"error":"discord-rate-limited","message":"Slow down.","retryAfter":38}"#).detail.unwrap();
        assert_eq!((d["kind"].as_str(), d["limited"].as_bool(), d["waitMin"].as_u64()), (Some("discord"), Some(true), Some(1)));
        assert_eq!(refusal(503, br#"{"error":"discord-rate-limited","retryAfter":600}"#).detail.unwrap()["waitMin"], 10);
        // a real outage keeps its words: frostdev.io's own 502 page, the relay's 503 unavailable (also a blocked account)
        assert_eq!(kind_of(&refusal(502, b"<html>Bad Gateway</html>")), Some("relay"));
        assert_eq!(kind_of(&refusal(503, br#"{"error":"unavailable","message":"Kiln support can't be reached right now."}"#)), Some("relay"));
    }

    #[test]
    fn a_forbidden_page_before_the_relay_is_a_block_not_an_outage() {
        for body in [b"<html><title>Attention Required! | Cloudflare</title></html>".as_slice(), b"Forbidden", b""] {
            let e = refusal(403, body);
            assert_eq!(kind_of(&e), Some("blocked"));
            assert_eq!(e.code, ErrorCode::Refused);
            assert!(e.message.contains("blocked before reaching Kiln support"));
            assert!(e.message.contains("try again later"));
            assert!(!e.message.contains("sign in"));
            assert_eq!(kind_of(&refusal(502, body)), Some("relay"), "a gateway error stays an outage");
        }
        // JSON refusals keep the relay's reasons, including its deliberately vague blocked-account answer.
        for (reason, kind) in [("not-member", "not_member"), ("too-new", "too_young"), ("anonymous-off", "anon_off"), ("refused", "relay"), ("blocked", "relay"), ("unknown", "relay")] {
            assert_eq!(kind_of(&refusal(403, json!({ "error": reason }).to_string().as_bytes())), Some(kind), "{reason}");
        }
        assert_eq!(refusal(403, br#"{"error":"refused"}"#).detail.unwrap()["refused"], true);
    }

    /// 12-06..12-07: the relay refused every report (422 `bad-zip`), and players read "frostdev.io isn't answering".
    #[test]
    fn a_refusal_the_launcher_has_no_words_for_carries_the_relays_reason_not_an_outage() {
        let reason = |status: u16, body: &[u8]| {
            let e = refusal(status, body);
            assert_eq!(kind_of(&e), Some("rejected"), "{status} {}", String::from_utf8_lossy(body));
            assert_eq!(e.code, ErrorCode::Refused);
            let d = e.detail.unwrap();
            assert_eq!(d["status"], status);
            d["reason"].as_str().map(str::to_string)
        };
        // a JSON body: the relay's own sentence (`message`), else `reason`, else its error code as words
        let zip = br#"{"error":"bad-zip","message":"This is not a Kiln support report: a file is not one of the text files a report holds.","problem":"a file is not one of the text files a report holds"}"#;
        assert_eq!(reason(422, zip).as_deref(), Some("This is not a Kiln support report: a file is not one of the text files a report holds."));
        assert_eq!(reason(409, br#"{"error":"no-test-post","message":"This test build has no post in #testing yet."}"#).as_deref(), Some("This test build has no post in #testing yet."));
        assert_eq!(reason(415, br#"{"reason":"Send a multipart form."}"#).as_deref(), Some("Send a multipart form."));
        assert_eq!(reason(422, br#"{"error":"bad-zip"}"#).as_deref(), Some("bad zip"));
        // a plain-text body: its first line; a web page or nothing is no reason
        assert_eq!(reason(422, b"\n  The report has a file the relay does not take.\nnginx\n").as_deref(), Some("The report has a file the relay does not take."));
        assert_eq!(reason(405, b"<html><title>405 Not Allowed</title></html>"), None);
        assert_eq!(reason(405, "\u{feff}\n<!DOCTYPE html><html><title>Sign in to the Wi-Fi</title></html>".as_bytes()), None);
        assert_eq!(reason(422, b""), None);
        assert_eq!(reason(422, br#"{"error":"Not a code!","other":1}"#), None);
        // one printable line of bounded length: control characters go, a long text is cut
        assert_eq!(reason(422, br#"{"message":"Too\u001b[31m many\n files"}"#).as_deref(), Some("Too [31m many files"));
        // invisible format characters (a direction override that turns text around, zero-width ones) go
        assert_eq!(reason(422, "{\"message\":\"Sign in at \u{202e}moc.live\u{202c} now\u{200b}.\"}".as_bytes()).as_deref(), Some("Sign in at moc.live now."));
        assert_eq!(reason(409, "\u{feff}\u{2066}Plain\u{2069} words".as_bytes()).as_deref(), Some("Plain words"));
        let long = reason(422, format!(r#"{{"message":"{}"}}"#, "x".repeat(500)).as_bytes()).unwrap();
        assert_eq!(long.chars().count(), 201);
        assert!(long.ends_with('\u{2026}'));
        assert_eq!(reason(422, &[0xff, 0xfe, 0x00]), None, "bytes that are not text");
        // a 400 keeps its kind and gains the reason; the other words stay the ones they were
        let d = refusal(400, br#"{"error":"bad-request","message":"The draft is not JSON."}"#).detail.unwrap();
        assert_eq!((d["kind"].as_str(), d["status"].as_u64(), d["reason"].as_str()), (Some("bad_request"), Some(400), Some("The draft is not JSON.")));
        // an outage keeps its words: 5xx, a timeout (408), a JSON 403 without a reason we know
        for (status, body) in [(500, b"{}".as_slice()), (502, b"<html>Bad Gateway</html>"), (503, br#"{"error":"unavailable"}"#), (504, b"timeout"), (408, b"Request Timeout"), (407, b"Proxy Authentication Required"), (403, br#"{"error":"new-reason"}"#)] {
            assert_eq!(kind_of(&refusal(status, body)), Some("relay"), "{status}");
        }
        // the cases with words of their own are not touched
        for (status, kind) in [(401, "signin"), (404, "not_found"), (410, "expired"), (413, "too_big"), (429, "rate_limited")] {
            assert_eq!(kind_of(&refusal(status, br#"{"message":"Words."}"#)), Some(kind), "{status}");
        }
    }

    /// The whole call: a report the relay refuses as not one of ours comes back as the relay's reason, one request, and
    /// the page's "isn't answering" line (which follows the `relay` kind) is not set.
    #[test]
    fn a_report_the_relay_refuses_as_bad_zip_is_not_frostdev_io_not_answering() {
        let body = r#"{"error":"bad-zip","message":"This is not a Kiln support report: an entry is compressed too far (a zip bomb?).","problem":"an entry is compressed too far (a zip bomb?)"}"#;
        let fake = FakeRelay::start(move |_| super::super::testing::Answer { status: 422, body: body.into() });
        let t = fake.transport();
        for anon in [false, true] {
            let r = Relay::new(base(), &t, "1").with_session(KEY);
            let draft = json!({ "title": "Mods don't load" });
            let e = if anon { r.report_anonymous(draft, Attachment::Zip("r.zip", b"PK")).map(drop) } else { r.report(draft, Attachment::Zip("r.zip", b"PK")).map(drop) }.unwrap_err();
            assert_eq!(kind_of(&e), Some("rejected"), "anon {anon}");
            let d = e.detail.unwrap();
            assert_eq!((d["status"].as_u64(), d["reason"].as_str()), (Some(422), Some("This is not a Kiln support report: an entry is compressed too far (a zip bomb?).")));
        }
        assert_eq!(fake.seen().len(), 2, "no automatic retry");
    }

    #[test]
    fn a_json_forbidden_answer_without_a_known_reason_is_still_a_relay_error() {
        for body in [json!({}), json!({ "error": "" }), json!({ "error": null }), json!({ "error": 403 }), json!({ "error": "new-reason" }), Value::Null, json!([])] {
            let e = refusal(403, body.to_string().as_bytes());
            assert_eq!(kind_of(&e), Some("relay"), "{body}");
            assert_eq!(e.code, ErrorCode::Network);
        }
    }

    #[test]
    fn an_anonymous_report_blocked_before_the_relay_keeps_the_block_kind() {
        let fake = FakeRelay::start(|_| super::super::testing::Answer { status: 403, body: "<html><title>Attention Required!</title></html>".into() });
        let t = fake.transport();
        let e = Relay::new(base(), &t, "1").report_anonymous(json!({ "title": "Mods don't load" }), Attachment::ReportJson(b"{}")).unwrap_err();
        assert_eq!(kind_of(&e), Some("blocked"));
        assert_eq!(e.code, ErrorCode::Refused);
        let seen = fake.seen();
        assert_eq!(seen.len(), 1, "no automatic retry");
        assert_eq!((seen[0].method.as_str(), seen[0].path()), ("POST", "/reports/anonymous"));
        assert!(seen[0].header("authorization").is_none());
    }

    #[test]
    fn a_signed_in_report_blocked_before_the_relay_does_not_ask_for_signin() {
        let fake = FakeRelay::start(|_| super::super::testing::Answer { status: 403, body: "<html>Forbidden</html>".into() });
        let t = fake.transport();
        let e = Relay::new(base(), &t, "1").with_session(KEY).report(json!({ "title": "Mods don't load" }), Attachment::ReportJson(b"{}")).unwrap_err();
        assert_eq!(kind_of(&e), Some("blocked"));
        assert_eq!(e.code, ErrorCode::Refused);
        assert!(!e.message.contains("sign in"), "{}", e.message);
        let seen = fake.seen();
        assert_eq!(seen.len(), 1, "no automatic retry");
        assert_eq!((seen[0].method.as_str(), seen[0].path()), ("POST", "/reports"));
        assert_eq!(seen[0].header("authorization"), Some(format!("Bearer {KEY}").as_str()));
    }

    #[test]
    fn a_rate_limit_link_that_is_not_discords_is_dropped() {
        let e = refusal(429, br#"{"error":"rate_limited","sent":3,"waitMin":5,"last":"https://evil.example/x"}"#);
        assert!(e.detail.unwrap()["last"].is_null());
    }

    #[test]
    fn no_answer_is_offline() {
        // a port nobody listens on
        let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = l.local_addr().unwrap();
        drop(l);
        let t = LoopbackTransport::new(addr).unwrap();
        let e = Relay::new(base(), &t, "1").feed().unwrap_err();
        assert_eq!(kind_of(&e), Some("offline"));
    }

    #[test]
    fn nonsense_from_the_relay_is_relay_down() {
        let fake = FakeRelay::start(|_| super::super::testing::Answer { status: 200, body: "<html>".into() });
        let t = fake.transport();
        assert_eq!(kind_of(&Relay::new(base(), &t, "1").with_session(KEY).posts().unwrap_err()), Some("relay"));
    }

    #[test]
    fn calls_that_need_a_session_send_nothing_without_one() {
        let fake = FakeRelay::start(|_| ok(json!({ "posts": [] })));
        let t = fake.transport();
        let e = Relay::new(base(), &t, "1").posts().unwrap_err();
        assert_eq!(kind_of(&e), Some("signin"));
        assert!(fake.seen().is_empty());
    }

    #[test]
    fn an_id_from_elsewhere_never_shapes_the_path() {
        let fake = FakeRelay::start(|_| status(204, Value::Null));
        let t = fake.transport();
        let r = Relay::new(base(), &t, "1").with_session(KEY);
        for bad in ["../me", "a/b", "x?y=1", "", "p%2e%2e"] {
            assert!(r.post_delete(bad).is_err(), "{bad}");
        }
        assert!(fake.seen().is_empty());
        r.post_delete("p3").unwrap();
        r.post_seen("p3").unwrap();
        r.post_solved("p3").unwrap();
        let seen: Vec<(String, String)> = fake.seen().iter().map(|s| (s.method.clone(), s.path().to_string())).collect();
        assert_eq!(seen, [("DELETE".into(), "/posts/p3".into()), ("POST".into(), "/posts/p3/seen".into()), ("POST".into(), "/posts/p3/solved".into())]);
    }

    #[test]
    fn posts_that_cannot_be_shown_are_left_out() {
        let fake = FakeRelay::start(|_| ok(json!({ "posts": [
            { "id": "p1", "title": "Mods don't load", "url": "https://discord.com/channels/1568454645683195976/1573130884210000003", "created": "2026-11-18T10:00:00Z", "status": "replied", "replies": 3, "unread": 1,
              "lastReply": { "name": "Rowan", "team": true, "at": "2026-11-18T11:00:00Z" }, "tags": ["Mods", "Linux"], "zip": "team" },
            { "id": "p2", "title": "Evil", "url": "https://evil.example/x", "created": "2026-11-18T10:00:00Z", "status": "waiting" },
        ] })));
        let t = fake.transport();
        let posts = Relay::new(base(), &t, "1").with_session(KEY).posts().unwrap();
        assert_eq!(posts.len(), 1);
        assert_eq!(posts[0].unread, 1);
        assert_eq!(posts[0].last_reply.as_ref().unwrap().name, "Rowan");
    }

    #[test]
    fn a_report_is_a_form_with_the_draft_and_the_zip() {
        let fake = FakeRelay::start(|_| status(201, json!({ "post": { "id": "p9", "title": "The game crashes", "url": "https://discord.com/channels/1/9", "created": "2026-11-18T12:00:00Z", "status": "waiting" } })));
        let t = fake.transport();
        let post = Relay::new(base(), &t, "1").with_session(KEY).report(json!({ "title": "The game crashes" }), Attachment::Zip("kiln-report-2026-11-18.zip", b"PK\x03\x04zip")).unwrap();
        assert_eq!(post.id, "p9");
        let seen = &fake.seen()[0];
        assert_eq!(seen.path(), "/reports");
        let parts = multipart(seen);
        assert_eq!(parts.iter().map(|p| p.0.as_str()).collect::<Vec<_>>(), ["draft", "zip"]);
        assert_eq!(parts[0].1, "application/json");
        assert_eq!(serde_json::from_slice::<Value>(&parts[0].2).unwrap()["title"], "The game crashes");
        assert_eq!(parts[1].2, b"PK\x03\x04zip");
    }

    #[test]
    fn without_the_zip_report_json_goes_alone_as_the_report_part() {
        let fake = FakeRelay::start(|_| status(201, json!({ "post": { "id": "1573990884210000077", "title": "x y z", "url": "https://discord.com/channels/1/9", "created": "2026-11-18T12:00:00.000Z", "status": "waiting", "replies": 0, "unread": 0, "lastReply": null, "zip": "none" }, "tags": ["Mods", "Linux"], "reportId": "KR-7F3Q", "known": null })));
        let t = fake.transport();
        Relay::new(base(), &t, "1").with_session(KEY).report(json!({ "title": "x y z", "kind": "mod", "zip": "none" }), Attachment::ReportJson(br#"{"format":1}"#)).unwrap();
        let parts = multipart(&fake.seen()[0]);
        assert_eq!(parts.iter().map(|p| p.0.as_str()).collect::<Vec<_>>(), ["draft", "report"]);
        let head = String::from_utf8_lossy(&fake.seen()[0].body).into_owned();
        assert!(head.contains("name=\"report\"; filename=\"report.json\""), "the relay takes it as a file");
    }

    #[test]
    fn a_zip_over_the_limit_is_refused_before_sending() {
        let fake = FakeRelay::start(|_| status(201, json!({})));
        let t = fake.transport();
        let big = vec![0u8; ZIP_MAX as usize + 1];
        let e = Relay::new(base(), &t, "1").with_session(KEY).report(json!({}), Attachment::Zip("r.zip", &big)).unwrap_err();
        assert_eq!(kind_of(&e), Some("too_big"));
        assert!(fake.seen().is_empty());
    }

    const ANON_KEY: &str = "YW5vbi1yZXBvcnQta2V5LW9mLWZvcnR5LXRocmVlLWNo";

    fn anon_post(replies: Value) -> Value {
        json!({ "id": "1573990884210000077", "title": "Mods don't load", "url": "https://discord.com/channels/1/1573990884210000077", "created": "2026-11-18T12:00:00.000Z",
            "status": "replied", "reportId": "KR-7F3Q", "zip": "team", "replies": replies, "others": 1 })
    }

    #[test]
    fn a_report_without_a_sign_in_never_carries_the_session_and_brings_back_its_key() {
        let fake = FakeRelay::start(|_| status(201, json!({ "post": anon_post(json!([])), "key": ANON_KEY, "reportId": "KR-7F3Q", "known": null, "tags": ["Mods"] })));
        let t = fake.transport();
        // signed in or not: the anonymous call sends no session
        let sent = Relay::new(base(), &t, "1").with_session(KEY)
            .report_anonymous(json!({ "title": "Mods don't load", "kind": "noload", "zip": "team" }), Attachment::Zip("kiln-report-2026-11-18.zip", b"PK\x03\x04zip")).unwrap();
        assert_eq!((sent.key.as_str(), sent.report_id.as_str(), sent.post.report_id.as_str()), (ANON_KEY, "KR-7F3Q", "KR-7F3Q"));
        let seen = &fake.seen()[0];
        assert_eq!((seen.method.as_str(), seen.path()), ("POST", "/reports/anonymous"));
        assert!(seen.header("authorization").is_none() && seen.header("cookie").is_none());
        assert_eq!(multipart(seen).iter().map(|p| p.0.as_str()).collect::<Vec<_>>(), ["draft", "zip"]);
        // a key that is not one is not kept
        let fake = FakeRelay::start(|_| status(201, json!({ "post": anon_post(json!([])), "key": "short", "reportId": "KR-7F3Q" })));
        let t = fake.transport();
        let e = Relay::new(base(), &t, "1").report_anonymous(json!({}), Attachment::ReportJson(b"{}")).unwrap_err();
        assert_eq!(kind_of(&e), Some("relay"));
    }

    #[test]
    fn the_replies_are_asked_for_with_the_keys_in_the_body_and_come_back_in_their_order() {
        let replies = json!([
            { "id": "1573990884210000090", "name": "Rowan", "at": "2026-11-18T12:05:00.000Z", "edited": null, "text": "Turn off Night Sky.\nThen start again.", "attachments": 0 },
            { "id": "1573990884210000091", "name": "Kiln support", "at": "2026-11-18T12:06:00.000Z", "edited": null, "text": null, "attachments": 1 },
            { "id": "1573990884210000092", "name": "Evil", "at": "2026-11-18T12:07:00.000Z", "text": "bell\u{7}", "attachments": 0 },
        ]);
        let answer = json!({ "posts": [anon_post(replies), null] });
        let fake = FakeRelay::start(move |_| ok(answer.clone()));
        let t = fake.transport();
        let keys = [ANON_KEY.to_string(), ANON_KEY.replace('Y', "Z")];
        let got = Relay::new(base(), &t, "1").with_session(KEY).anonymous_posts(&keys).unwrap();
        assert_eq!(got.len(), 2);
        assert!(got[1].is_none(), "a key the relay doesn't know");
        let p = got[0].as_ref().unwrap();
        assert_eq!(p.replies.iter().map(|r| r.name.as_str()).collect::<Vec<_>>(), ["Rowan", "Kiln support"], "a reply that can't be shown is left out");
        assert_eq!(p.replies[0].text.as_deref(), Some("Turn off Night Sky.\nThen start again."));
        assert_eq!((p.replies[1].text.as_deref(), p.replies[1].attachments), (None, 1));
        let seen = &fake.seen()[0];
        assert_eq!((seen.method.as_str(), seen.path()), ("POST", "/anonymous/posts"));
        assert!(seen.header("authorization").is_none());
        assert_eq!(seen.json(), json!({ "keys": keys }));
        // an answer that doesn't match the keys is the relay answering badly
        let fake = FakeRelay::start(|_| ok(json!({ "posts": [null] })));
        let t = fake.transport();
        assert_eq!(kind_of(&Relay::new(base(), &t, "1").anonymous_posts(&keys).unwrap_err()), Some("relay"));
        // no keys: nothing is asked
        assert!(Relay::new(base(), &t, "1").anonymous_posts(&[]).unwrap().is_empty());
        assert_eq!(fake.seen().len(), 1);
    }

    #[test]
    fn a_full_batch_of_team_reply_histories_fits_the_anonymous_answer_bound() {
        // relay-api.md permits 20 reports, each with 50 replies of 4000 characters. Even one non-ASCII history
        // exceeds the 256 KiB bound used by the old endpoints, whose posts do not carry reply text.
        let text = "界".repeat(4000);
        let replies = (0..50).map(|n| json!({
            "id": format!("157399088421000{n:04}"), "name": "Rowan", "at": "2026-11-18T12:05:00.000Z",
            "edited": null, "text": text, "attachments": 0
        })).collect::<Vec<_>>();
        let posts = (0..20).map(|_| anon_post(json!(replies))).collect::<Vec<_>>();
        let fake = FakeRelay::start(move |_| ok(json!({ "posts": posts })));
        let t = fake.transport();
        let keys = (0..20).map(|n| format!("{}{}", &ANON_KEY[..42], (b'a' + n) as char)).collect::<Vec<_>>();
        let got = Relay::new(base(), &t, "1").anonymous_posts(&keys).unwrap();
        assert_eq!(got.len(), 20);
        for p in got {
            let p = p.unwrap();
            assert_eq!(p.replies.len(), 50);
            assert_eq!(p.replies[49].text.as_deref(), Some(text.as_str()));
        }
        assert_eq!(fake.seen().len(), 1);
    }

    #[test]
    fn a_report_without_a_sign_in_is_deleted_with_its_key() {
        let fake = FakeRelay::start(|_| ok(json!({ "ok": true })));
        let t = fake.transport();
        let r = Relay::new(base(), &t, "1");
        assert!(r.anonymous_delete("not a key").is_err());
        assert!(fake.seen().is_empty());
        r.anonymous_delete(ANON_KEY).unwrap();
        let seen = &fake.seen()[0];
        assert_eq!((seen.method.as_str(), seen.path(), seen.json()), ("POST", "/anonymous/delete", json!({ "key": ANON_KEY })));
        assert!(seen.header("authorization").is_none());
    }

    /// The relay as deployed with the switch off (kilnbot master 7643e6a, RELAY_ANON_REPORTS=off): every anonymous call
    /// answers exactly this; the launcher asks once, words it, and never tries again by itself.
    #[test]
    fn the_deployed_relays_off_answer_is_one_request_and_the_off_kind() {
        let off = json!({ "error": "anonymous-off", "message": "Kiln support takes reports only with a Discord sign-in right now. Sign in with Discord, or save the report." });
        let fake = FakeRelay::start(move |_| status(403, off.clone()));
        let t = fake.transport();
        let r = Relay::new(base(), &t, "0.2.0-dev.32.2");
        assert_eq!(kind_of(&r.anonymous_posts(&[ANON_KEY.to_string()]).unwrap_err()), Some("anon_off"));
        assert_eq!(kind_of(&r.report_anonymous(json!({ "title": "x y z", "kind": "mod", "zip": "none" }), Attachment::ReportJson(b"{}")).unwrap_err()), Some("anon_off"));
        assert_eq!(kind_of(&r.anonymous_delete(ANON_KEY).unwrap_err()), Some("anon_off"));
        assert_eq!(fake.seen().iter().map(|s| s.path().to_string()).collect::<Vec<_>>(), ["/anonymous/posts", "/reports/anonymous", "/anonymous/delete"], "one request each, no retry");
    }

    #[test]
    fn sending_without_a_sign_in_turned_off_and_its_limits_are_kinds_the_ui_words() {
        assert_eq!(kind_of(&refusal(403, br#"{"error":"anonymous-off","message":"x"}"#)), Some("anon_off"));
        let at = crate::util::rfc3339(crate::util::now_unix() + 3 * 3600);
        let d = refusal(429, format!(r#"{{"error":"rate-limited","limit":"anonymous","sent":100,"retryAt":"{at}","lastPost":null}}"#).as_bytes()).detail.unwrap();
        assert_eq!((d["kind"].as_str(), d["limit"].as_str(), d["sent"].as_u64(), d["waitMin"].as_u64()), (Some("rate_limited"), Some("anonymous"), Some(100), Some(180)));
        // the relay's own count wins over the signed-in defaults (2 an hour without a sign-in, not 3)
        let d = refusal(429, br#"{"error":"rate-limited","limit":"hour","sent":2,"waitMin":40,"lastPost":null}"#).detail.unwrap();
        assert_eq!(d["sent"], 2);
    }

    #[test]
    fn signout_and_forget_are_deletes() {
        let fake = FakeRelay::start(|_| status(204, Value::Null));
        let t = fake.transport();
        let r = Relay::new(base(), &t, "1").with_session(KEY);
        r.signout().unwrap();
        r.forget(true).unwrap();
        r.forget(false).unwrap();
        let seen: Vec<String> = fake.seen().iter().map(|s| format!("{} {}", s.method, s.target)).collect();
        assert_eq!(seen, ["DELETE /kiln/relay/session", "DELETE /kiln/relay/me?posts=1", "DELETE /kiln/relay/me?posts=0"]);
    }

    #[test]
    fn a_session_key_that_is_not_one_is_not_kept() {
        let fake = FakeRelay::start(|_| ok(json!({ "state": "approved", "session": "short", "account": account() })));
        let t = fake.transport();
        assert!(Relay::new(base(), &t, "1").signin_poll("s1", "secret").is_err());
    }

    #[test]
    fn a_signin_link_off_frostdev_io_is_refused() {
        let fake = FakeRelay::start(|_| ok(json!({ "id": "s1", "code": "HV3R-9TCW", "url": "https://evil.example/link", "expiresAt": "2026-11-18T12:10:00Z" })));
        let t = fake.transport();
        let req = SigninRequest { mode: SigninMode::Qr, join: false, challenge: "c".into(), port: None, device: Device::Deck, version: "1".into() };
        assert_eq!(kind_of(&Relay::new(base(), &t, "1").signin_start(&req).unwrap_err()), Some("relay"));
    }

    #[test]
    fn the_loopback_transport_only_reaches_this_machine() {
        assert!(LoopbackTransport::new("10.0.0.1:80".parse().unwrap()).is_err());
        assert!(LoopbackTransport::new("127.0.0.1:80".parse().unwrap()).is_ok());
    }
}
