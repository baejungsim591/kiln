// SPDX-License-Identifier: MIT
//! KL801: the NuGet side of a Kiln.Sdk project. Kiln's packages (Kiln.Sdk, Kiln.Api, Kiln.TestKit, Kiln.Templates) are not
//! on nuget.org; they come from the MDK feed, a folder. Without a `nuget.config` that clears the sources and sends `Kiln.*`
//! to that folder only, NuGet also asks nuget.org, so a package published there under a Kiln id could be restored, and
//! Kiln.Sdk is an MSBuild SDK: its code runs at build time (kiln#205). The templates write the right file; this checks the
//! projects that were made before that (and any that lost it). Warning only: `kiln lint` and `kiln build` say it, never stop.
//!
//! It reads the nearest `nuget.config` (the project's folder, then each folder above it), the way NuGet looks for one,
//! with a small XML reader: a nuget.config is a few elements and attributes. NuGet merges every config up the tree plus the
//! user's and machine's own; this does not, on purpose (the file to fix is the nearest one, and it is the one that has to
//! say `<clear />`).

use std::path::{Path, PathBuf};

/// The packages the MDK feed ships (managed/Kiln.Sdk/pack.sh). Each must come from the feed only.
pub const KILN_PACKAGES: &[&str] = &["Kiln.Sdk", "Kiln.Api", "Kiln.TestKit", "Kiln.Templates"];

/// The page that explains the file and gives the snippet to copy (docs/kiln/modding/mdk.md, the heading `Package sources`),
/// as the modding site publishes it with each release.
pub const DOCS_URL: &str = "https://frostdev.io/kiln/api/modding/mdk.html#package-sources";

/// What is wrong with a project's NuGet setup.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Problem {
    /// No nuget.config in the project's folder or above it.
    Missing,
    /// The nearest nuget.config could not be read as XML.
    Unreadable(String),
    /// Its `<packageSources>` has no `<clear />`: the user's and machine's sources (nuget.org) apply too.
    NoClear,
    /// A source that is not a folder is listed, and nothing maps package ids to sources.
    NoMapping,
    /// A Kiln package id is not sent to local folder sources only (`source`: the one that is not, if any).
    NotLocal { id: String, source: Option<String> },
}

/// A [`Problem`] and the file it is about (none for [`Problem::Missing`]).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Finding {
    pub config: Option<PathBuf>,
    pub problem: Problem,
}

impl Finding {
    /// The warning, in plain words, on one line: what is wrong, what to add, the page.
    pub fn message(&self) -> String {
        let file = self.config.as_ref().map(|p| p.display().to_string()).unwrap_or_default();
        let snippet = "`<clear />` in `<packageSources>`, your MDK folder as a source, and a `<packageSourceMapping>` that sends `Kiln.*` to that folder only";
        match &self.problem {
            Problem::Missing => format!(
                "no nuget.config next to this project or in a folder above it, so NuGet may restore Kiln.Sdk, Kiln.Api or Kiln.TestKit from nuget.org instead of your MDK folder \
                 (Kiln's packages are not on nuget.org, and anyone can publish one under that name). Add a nuget.config with {snippet}: {DOCS_URL}"
            ),
            Problem::Unreadable(why) => format!(
                "{file} cannot be read as XML ({why}), so it is not known whether Kiln.* comes from your MDK folder only. Fix the file, or replace it with {snippet}: {DOCS_URL}"
            ),
            Problem::NoClear => format!(
                "{file} has no `<clear />` in `<packageSources>`, so the sources from your user and machine NuGet settings (nuget.org among them) are used as well. \
                 Add `<clear />` as the first line of `<packageSources>`, and send `Kiln.*` to your MDK folder only: {DOCS_URL}"
            ),
            Problem::NoMapping => format!(
                "{file} lists a source on the internet but has no `<packageSourceMapping>`, so Kiln.Sdk, Kiln.Api and Kiln.TestKit can come from nuget.org as well as from your MDK folder. \
                 Add a `<packageSourceMapping>` that sends `Kiln.*` to your MDK folder only and `*` to nuget.org: {DOCS_URL}"
            ),
            Problem::NotLocal { id, source } => format!(
                "{file} does not send {id} to a local folder only ({}), so a package of that name from the internet could be restored. \
                 Add `<packageSource key=\"kiln-local\"><package pattern=\"Kiln.*\" /></packageSource>` inside `<packageSourceMapping>`, with `kiln-local` the folder of your MDK: {DOCS_URL}",
                match source {
                    Some(s) => format!("it goes to {s}"),
                    None => "it goes to no source".to_string(),
                }
            ),
        }
    }
}

/// True when this project file restores a Kiln package: the Kiln.Sdk MSBuild SDK, or a reference to a Kiln.* package
/// (a unit-test project's Kiln.TestKit). A project that imports Sdk.props from a Kiln checkout restores none.
pub fn references_kiln_packages(csproj_text: &str) -> bool {
    let t: String = csproj_text.chars().take(65536).collect();
    t.contains("Sdk=\"Kiln.Sdk") || t.contains("Sdk Name=\"Kiln.Sdk") || {
        let l = t.to_ascii_lowercase();
        l.contains("<packagereference include=\"kiln.")
    }
}

/// Checks the project in `project_dir` (the folder of its .csproj): None when the nearest nuget.config is as it should be.
pub fn check(project_dir: &Path) -> Option<Finding> {
    check_in(project_dir, None)
}

/// [`check`], looking no higher than `stop` (None: up to the root of the file system, as NuGet does). For tests, which must
/// not see a nuget.config that happens to sit above the scratch folder.
pub fn check_in(project_dir: &Path, stop: Option<&Path>) -> Option<Finding> {
    let dir = std::path::absolute(project_dir).unwrap_or_else(|_| project_dir.to_path_buf());
    let Some(config) = nearest_config_in(&dir, stop) else {
        return Some(Finding { config: None, problem: Problem::Missing });
    };
    let text = match std::fs::read(&config) {
        Ok(b) => String::from_utf8_lossy(&b).into_owned(),
        Err(e) => return Some(Finding { config: Some(config), problem: Problem::Unreadable(e.to_string()) }),
    };
    evaluate(&text).map(|problem| Finding { config: Some(config), problem })
}

/// The nearest `nuget.config` (any case, as NuGet on Windows and macOS reads it) from `dir` upwards.
pub fn nearest_config(dir: &Path) -> Option<PathBuf> {
    nearest_config_in(dir, None)
}

fn nearest_config_in(dir: &Path, stop: Option<&Path>) -> Option<PathBuf> {
    let mut d = Some(dir);
    while let Some(cur) = d {
        if let Ok(rd) = std::fs::read_dir(cur) {
            let mut found: Vec<PathBuf> = rd
                .flatten()
                .filter(|e| e.file_name().to_string_lossy().eq_ignore_ascii_case("nuget.config") && e.path().is_file())
                .map(|e| e.path())
                .collect();
            found.sort();
            if let Some(f) = found.into_iter().next() {
                return Some(f);
            }
        }
        if stop.is_some_and(|s| s == cur) {
            return None;
        }
        d = cur.parent();
    }
    None
}

/// What is wrong with the text of a nuget.config, if anything.
pub fn evaluate(text: &str) -> Option<Problem> {
    let root = match parse(text) {
        Ok(r) => r,
        Err(why) => return Some(Problem::Unreadable(why)),
    };
    let config = if root.name.eq_ignore_ascii_case("configuration") { Some(&root) } else { None };
    let Some(config) = config else { return Some(Problem::Unreadable("the root element is not <configuration>".into())) };
    // the sources, in order: <clear /> forgets the ones before it (and the user's and machine's)
    let mut cleared = false;
    let mut sources: Vec<(String, String)> = Vec::new();
    for ps in config.children_named("packageSources") {
        for c in &ps.children {
            if c.name.eq_ignore_ascii_case("clear") {
                cleared = true;
                sources.clear();
            } else if c.name.eq_ignore_ascii_case("add") {
                if let (Some(k), Some(v)) = (c.attr("key"), c.attr("value")) {
                    sources.retain(|(sk, _)| !sk.eq_ignore_ascii_case(k));
                    sources.push((k.to_string(), v.to_string()));
                }
            } else if c.name.eq_ignore_ascii_case("remove")
                && let Some(k) = c.attr("key")
            {
                sources.retain(|(sk, _)| !sk.eq_ignore_ascii_case(k));
            }
        }
    }
    if !cleared {
        return Some(Problem::NoClear);
    }
    if !sources.iter().any(|(_, v)| is_remote(v)) {
        return None; // nothing that is not a folder can be asked: no package can come from the internet
    }
    // packageSourceMapping: source key -> its patterns
    let mut mapping: Vec<(String, Vec<String>)> = Vec::new();
    for m in config.children_named("packageSourceMapping") {
        for s in m.children_named("packageSource") {
            let Some(key) = s.attr("key") else { continue };
            let pats: Vec<String> = s.children_named("package").filter_map(|p| p.attr("pattern")).map(str::to_string).collect();
            mapping.push((key.to_string(), pats));
        }
    }
    if mapping.is_empty() {
        return Some(Problem::NoMapping);
    }
    for id in KILN_PACKAGES {
        let allowed = sources_for(id, &mapping);
        if allowed.is_empty() {
            return Some(Problem::NotLocal { id: (*id).to_string(), source: None });
        }
        for key in allowed {
            let local = sources.iter().find(|(k, _)| k.eq_ignore_ascii_case(&key)).is_some_and(|(_, v)| !is_remote(v));
            if !local {
                return Some(Problem::NotLocal { id: (*id).to_string(), source: Some(key) });
            }
        }
    }
    None
}

/// A source that is not a folder on this PC: an http(s) address (nuget.org, a feed served on the web).
fn is_remote(value: &str) -> bool {
    let v = value.trim().to_ascii_lowercase();
    v.starts_with("http://") || v.starts_with("https://")
}

/// The sources NuGet may take package `id` from: those with the most specific pattern that matches it (an exact id, else
/// the longest `prefix*`, else `*`), as NuGet's package source mapping decides. Empty: no pattern matches.
fn sources_for(id: &str, mapping: &[(String, Vec<String>)]) -> Vec<String> {
    let id = id.to_ascii_lowercase();
    let score = |pattern: &str| -> Option<usize> {
        let p = pattern.trim().to_ascii_lowercase();
        if p == "*" {
            Some(0)
        } else if let Some(prefix) = p.strip_suffix('*') {
            id.starts_with(prefix).then_some(prefix.len() + 1)
        } else {
            (p == id).then_some(usize::MAX)
        }
    };
    let best_of = |pats: &Vec<String>| pats.iter().filter_map(|p| score(p)).max();
    let best = mapping.iter().filter_map(|(_, pats)| best_of(pats)).max();
    match best {
        None => Vec::new(),
        Some(b) => mapping.iter().filter(|(_, pats)| best_of(pats) == Some(b)).map(|(k, _)| k.clone()).collect(),
    }
}

// ------------------------------------------------------------------------------------------------- a tiny XML reader

#[derive(Debug, Default)]
struct Node {
    name: String,
    attrs: Vec<(String, String)>,
    children: Vec<Node>,
}

impl Node {
    fn attr(&self, name: &str) -> Option<&str> {
        self.attrs.iter().find(|(k, _)| k.eq_ignore_ascii_case(name)).map(|(_, v)| v.as_str())
    }
    fn children_named<'a>(&'a self, name: &'a str) -> impl Iterator<Item = &'a Node> {
        self.children.iter().filter(move |c| c.name.eq_ignore_ascii_case(name))
    }
}

/// Elements and attributes of an XML text (comments, processing instructions, CDATA and text are skipped). Errors say what
/// is wrong in a few words; this is not a validator, only as strict as nuget.config needs (balanced tags, quoted values).
fn parse(text: &str) -> Result<Node, String> {
    let b = text.strip_prefix('\u{feff}').unwrap_or(text).as_bytes();
    let mut i = 0;
    let mut stack: Vec<Node> = Vec::new();
    let mut root: Option<Node> = None;
    while i < b.len() {
        if b[i] != b'<' {
            i += 1;
            continue;
        }
        let rest = &b[i..];
        if rest.starts_with(b"<!--") {
            i += find(rest, b"-->").ok_or("a comment is not closed")? + 3;
        } else if rest.starts_with(b"<![CDATA[") {
            i += find(rest, b"]]>").ok_or("a CDATA section is not closed")? + 3;
        } else if rest.starts_with(b"<?") {
            i += find(rest, b"?>").ok_or("a <? ... ?> is not closed")? + 2;
        } else if rest.starts_with(b"<!") {
            i += find(rest, b">").ok_or("a <! ... > is not closed")? + 1;
        } else if rest.starts_with(b"</") {
            let end = find(rest, b">").ok_or("an end tag is not closed")?;
            let name = String::from_utf8_lossy(&rest[2..end]).trim().to_string();
            let node = stack.pop().ok_or_else(|| format!("</{name}> closes nothing"))?;
            if !node.name.eq_ignore_ascii_case(&name) {
                return Err(format!("</{name}> closes <{}>", node.name));
            }
            match stack.last_mut() {
                Some(parent) => parent.children.push(node),
                None => root = Some(node),
            }
            i += end + 1;
        } else {
            // a start tag: name, attributes, then > or />
            let mut j = 1;
            let name_end = rest[j..].iter().position(|c| c.is_ascii_whitespace() || *c == b'>' || *c == b'/').ok_or("a tag is not closed")? + j;
            let mut node = Node { name: String::from_utf8_lossy(&rest[j..name_end]).to_string(), ..Node::default() };
            if node.name.is_empty() {
                return Err("a < with no element name".into());
            }
            j = name_end;
            loop {
                while j < rest.len() && rest[j].is_ascii_whitespace() {
                    j += 1;
                }
                match rest.get(j) {
                    None => return Err(format!("<{}> is not closed", node.name)),
                    Some(b'>') => {
                        stack.push(node);
                        i += j + 1;
                        break;
                    }
                    Some(b'/') => {
                        if rest.get(j + 1) != Some(&b'>') {
                            return Err(format!("a stray / in <{}>", node.name));
                        }
                        match stack.last_mut() {
                            Some(parent) => parent.children.push(node),
                            None => root = Some(node),
                        }
                        i += j + 2;
                        break;
                    }
                    Some(_) => {
                        let eq = rest[j..].iter().position(|c| *c == b'=').ok_or_else(|| format!("an attribute of <{}> has no value", node.name))? + j;
                        let key = String::from_utf8_lossy(&rest[j..eq]).trim().to_string();
                        let mut k = eq + 1;
                        while k < rest.len() && rest[k].is_ascii_whitespace() {
                            k += 1;
                        }
                        let quote = *rest.get(k).filter(|c| **c == b'"' || **c == b'\'').ok_or_else(|| format!("the value of {key} is not quoted"))?;
                        let close = rest[k + 1..].iter().position(|c| *c == quote).ok_or_else(|| format!("the value of {key} is not closed"))? + k + 1;
                        node.attrs.push((key, unescape(&String::from_utf8_lossy(&rest[k + 1..close]))));
                        j = close + 1;
                    }
                }
            }
        }
        if stack.is_empty() && root.is_some() {
            break;
        }
    }
    if let Some(open) = stack.last() {
        return Err(format!("<{}> is not closed", open.name));
    }
    root.ok_or_else(|| "no element".to_string())
}

fn find(hay: &[u8], needle: &[u8]) -> Option<usize> {
    hay.windows(needle.len()).position(|w| w == needle)
}

fn unescape(s: &str) -> String {
    s.replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&apos;", "'").replace("&amp;", "&")
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The config the templates write.
    const TEMPLATE: &str = r#"<?xml version="1.0" encoding="utf-8"?>
<!-- comments, even with a <tag> and "quotes" inside -->
<configuration>
  <packageSources>
    <clear />
    <add key="kiln-local" value="/opt/kiln/mdk/nuget" />
    <add key="nuget.org" value="https://api.nuget.org/v3/index.json" />
  </packageSources>
  <packageSourceMapping>
    <packageSource key="kiln-local">
      <package pattern="Kiln.*" />
    </packageSource>
    <packageSource key="nuget.org">
      <package pattern="*" />
    </packageSource>
  </packageSourceMapping>
</configuration>
"#;

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("kiln-nuget-lint-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn the_templates_config_is_fine() {
        assert_eq!(evaluate(TEMPLATE), None);
    }

    #[test]
    fn a_missing_config_is_missing() {
        let d = tmp("missing");
        let proj = d.join("repo/MyMod");
        std::fs::create_dir_all(&proj).unwrap();
        let f = check_in(&proj, Some(&d)).expect("a finding");
        assert_eq!(f.problem, Problem::Missing);
        assert!(f.config.is_none());
        let m = f.message();
        assert!(m.contains("no nuget.config") && m.contains("<clear />") && m.contains("Kiln.*") && m.contains(DOCS_URL), "{m}");
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn no_clear_is_found() {
        let text = TEMPLATE.replace("    <clear />\n", "");
        assert_eq!(evaluate(&text), Some(Problem::NoClear));
        let f = Finding { config: Some("/p/nuget.config".into()), problem: Problem::NoClear };
        let m = f.message();
        assert!(m.starts_with("/p/nuget.config has no `<clear />`") && m.contains("first line of `<packageSources>`") && m.contains(DOCS_URL), "{m}");
    }

    #[test]
    fn a_config_that_only_adds_the_feed_has_no_clear() {
        // what the templates wrote before kiln#205
        let text = r#"<configuration><packageSources><add key="kiln-local" value="/opt/kiln" /></packageSources></configuration>"#;
        assert_eq!(evaluate(text), Some(Problem::NoClear));
    }

    #[test]
    fn a_clear_after_the_adds_still_counts_as_one_but_forgets_them() {
        let text = r#"<configuration><packageSources><add key="a" value="https://x.example/i.json" /><clear /></packageSources></configuration>"#;
        // cleared, and nothing remains: no remote source, so nothing can come from the internet
        assert_eq!(evaluate(text), None);
    }

    #[test]
    fn no_mapping_is_found_when_a_source_is_on_the_internet() {
        let text = r#"<configuration><packageSources><clear /><add key="kiln-local" value="/opt/kiln" /><add key="nuget.org" value="https://api.nuget.org/v3/index.json" /></packageSources></configuration>"#;
        assert_eq!(evaluate(text), Some(Problem::NoMapping));
        let m = Finding { config: Some("/p/nuget.config".into()), problem: Problem::NoMapping }.message();
        assert!(m.contains("no `<packageSourceMapping>`") && m.contains("`Kiln.*`") && m.contains(DOCS_URL), "{m}");
    }

    #[test]
    fn only_folder_sources_need_no_mapping() {
        let text = r#"<configuration><packageSources><clear /><add key="kiln-local" value="/opt/kiln" /><add key="other" value="C:\feeds\mine" /></packageSources></configuration>"#;
        assert_eq!(evaluate(text), None);
    }

    #[test]
    fn kiln_mapped_to_the_internet_source_too_is_not_local_only() {
        let text = TEMPLATE.replace(r#"<package pattern="*" />"#, r#"<package pattern="*" /><package pattern="Kiln.*" />"#);
        match evaluate(&text) {
            Some(Problem::NotLocal { id, source }) => {
                assert_eq!(id, "Kiln.Sdk");
                assert_eq!(source.as_deref(), Some("nuget.org"));
            }
            other => panic!("{other:?}"),
        }
        // everything to both sources, nothing special for Kiln.*
        let text = r#"<configuration><packageSources><clear /><add key="kiln-local" value="/opt/kiln" /><add key="nuget.org" value="https://api.nuget.org/v3/index.json" /></packageSources>
            <packageSourceMapping><packageSource key="kiln-local"><package pattern="*" /></packageSource><packageSource key="nuget.org"><package pattern="*" /></packageSource></packageSourceMapping></configuration>"#;
        assert!(matches!(evaluate(text), Some(Problem::NotLocal { source: Some(s), .. }) if s == "nuget.org"));
    }

    #[test]
    fn kiln_mapped_to_nothing_or_to_an_unlisted_source_is_not_local_only() {
        // only nuget.org is mapped: Kiln.* matches `*`, which is nuget.org
        let text = TEMPLATE.replace(r#"<package pattern="Kiln.*" />"#, r#"<package pattern="Other.*" />"#);
        assert!(matches!(evaluate(&text), Some(Problem::NotLocal { source: Some(s), .. }) if s == "nuget.org"));
        // no `*` and no Kiln.* pattern at all: the ids match no source
        let text = r#"<configuration><packageSources><clear /><add key="kiln-local" value="/opt/kiln" /><add key="nuget.org" value="https://api.nuget.org/v3/index.json" /></packageSources>
            <packageSourceMapping><packageSource key="nuget.org"><package pattern="Newtonsoft.*" /></packageSource></packageSourceMapping></configuration>"#;
        assert!(matches!(evaluate(text), Some(Problem::NotLocal { source: None, .. })));
        // Kiln.* goes to a source key the file never lists
        let text = TEMPLATE.replace(r#"<packageSource key="kiln-local">"#, r#"<packageSource key="nowhere">"#);
        assert!(matches!(evaluate(&text), Some(Problem::NotLocal { source: Some(s), .. }) if s == "nowhere"));
    }

    #[test]
    fn the_most_specific_pattern_wins() {
        // Kiln.Sdk exactly to the folder, the rest of Kiln.* to nuget.org: Kiln.Api is not local only
        let text = TEMPLATE.replace(r#"<package pattern="Kiln.*" />"#, r#"<package pattern="Kiln.Sdk" />"#).replace(r#"<package pattern="*" />"#, r#"<package pattern="Kiln.*" /><package pattern="*" />"#);
        assert!(matches!(evaluate(&text), Some(Problem::NotLocal { id, source: Some(s) }) if id == "Kiln.Api" && s == "nuget.org"));
        // every Kiln id exactly, to the folder: fine, whatever `*` and Kiln.* say
        let ids: String = KILN_PACKAGES.iter().map(|i| format!(r#"<package pattern="{i}" />"#)).collect();
        let text = TEMPLATE.replace(r#"<package pattern="Kiln.*" />"#, &ids).replace(r#"<package pattern="*" />"#, r#"<package pattern="Kiln.*" /><package pattern="*" />"#);
        assert_eq!(evaluate(&text), None);
    }

    #[test]
    fn patterns_and_keys_ignore_case() {
        let text = TEMPLATE.replace("Kiln.*", "kiln.*").replace(r#"key="kiln-local" value"#, r#"key="Kiln-Local" value"#);
        assert_eq!(evaluate(&text), None);
    }

    #[test]
    fn a_broken_file_is_unreadable_not_ok() {
        for bad in ["", "<configuration>", "<configuration><packageSources></configuration>", "<configuration><a b=c /></configuration>", "just text", "<a></b>"] {
            assert!(matches!(evaluate(bad), Some(Problem::Unreadable(_))), "{bad:?}: {:?}", evaluate(bad));
        }
        let m = Finding { config: Some("/p/nuget.config".into()), problem: Problem::Unreadable("x".into()) }.message();
        assert!(m.contains("cannot be read as XML") && m.contains(DOCS_URL), "{m}");
    }

    #[test]
    fn entities_comments_cdata_and_a_bom_are_read() {
        let text = format!(
            "\u{feff}{}",
            TEMPLATE.replace("/opt/kiln/mdk/nuget", "/opt/R&amp;D/nuget").replace("</configuration>", "<![CDATA[ <add key=\"x\" value=\"https://x.example\" /> ]]><!-- <clear /> --></configuration>")
        );
        assert_eq!(evaluate(&text), None);
        assert!(matches!(parse(&text).unwrap().children_named("packageSources").next().unwrap().children[1].attr("value"), Some("/opt/R&D/nuget")));
        assert_eq!(unescape("a&amp;b&lt;&quot;"), "a&b<\"");
    }

    #[test]
    fn the_nearest_config_wins_and_a_parent_config_is_found() {
        let d = tmp("nearest");
        let proj = d.join("repo/mods/MyMod");
        std::fs::create_dir_all(&proj).unwrap();
        std::fs::write(d.join("repo/NuGet.Config"), TEMPLATE).unwrap();
        // a config in a parent folder counts (NuGet reads every folder up the tree)
        assert_eq!(nearest_config_in(&proj, Some(&d)).unwrap(), d.join("repo/NuGet.Config"));
        assert_eq!(check_in(&proj, Some(&d)), None);
        // a nearer one is the one that is looked at
        std::fs::write(d.join("repo/mods/nuget.config"), r#"<configuration><packageSources><add key="kiln-local" value="/opt/kiln" /></packageSources></configuration>"#).unwrap();
        assert_eq!(nearest_config_in(&proj, Some(&d)).unwrap(), d.join("repo/mods/nuget.config"));
        let f = check_in(&proj, Some(&d)).unwrap();
        assert_eq!(f.problem, Problem::NoClear);
        assert_eq!(f.config.unwrap(), d.join("repo/mods/nuget.config"));
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn a_project_that_restores_kiln_packages_is_told_from_one_that_does_not() {
        assert!(references_kiln_packages(r#"<Project Sdk="Kiln.Sdk/0.2.0-dev.32.28"><PropertyGroup/></Project>"#));
        assert!(references_kiln_packages(r#"<Project Sdk="Microsoft.NET.Sdk"><ItemGroup><PackageReference Include="Kiln.TestKit" Version="1" /></ItemGroup></Project>"#));
        assert!(references_kiln_packages(r#"<Project><Sdk Name="Kiln.Sdk" Version="1" /></Project>"#));
        // a repository sample imports Sdk.props from the checkout; a plain project restores nothing of Kiln's
        assert!(!references_kiln_packages(r#"<Project><Import Project="../../../managed/Kiln.Sdk/Sdk/Sdk.props" /></Project>"#));
        assert!(!references_kiln_packages(r#"<Project Sdk="Microsoft.NET.Sdk"><ItemGroup><PackageReference Include="Newtonsoft.Json" Version="13" /></ItemGroup></Project>"#));
    }
}
