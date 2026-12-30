//! HTTP calls to the TailRemote host, and recursive file transfer.

use serde_json::{Value, json};
use std::fs::File;
use std::io::{self, Read};
use std::net::IpAddr;
use std::path::{Path, PathBuf};
use std::time::Duration;
use ureq::unversioned::resolver::{DefaultResolver, ResolvedSocketAddrs, Resolver};
use ureq::unversioned::transport::{DefaultConnector, NextTimeout};

pub type Result<T> = std::result::Result<T, Box<dyn std::error::Error + Send + Sync>>;

/// A refusal from the host, with its own words.
#[derive(Debug)]
pub struct HttpError {
    pub status: u16,
    pub message: String,
}

impl std::fmt::Display for HttpError {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        f.write_str(&self.message)
    }
}

impl std::error::Error for HttpError {}

fn checked(mut res: ureq::http::Response<ureq::Body>) -> Result<ureq::http::Response<ureq::Body>> {
    let status = res.status().as_u16();
    if status < 400 {
        return Ok(res);
    }
    let body: Value = res.body_mut().read_to_string().ok().and_then(|b| serde_json::from_str(&b).ok()).unwrap_or_default();
    let message = body["error"].as_str().map_or_else(
        || format!("The host answered {status}."),
        |e| e.chars().filter(|c| !c.is_control()).take(300).collect(),
    );
    Err(HttpError { status, message }.into())
}

#[derive(Clone)]
pub struct Api {
    pub base: String,
    /// The token for a host in Direct Network mode, under the names Linux and Windows hosts use; otherwise empty.
    cookie: String,
    agent: ureq::Agent,
}

pub struct Entry {
    pub name: String,
    pub dir: bool,
    pub size: u64,
}

/// JavaScript's encodeURIComponent.
pub fn encode(s: &str) -> String {
    s.bytes()
        .map(|b| match b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~' => (b as char).to_string(),
            _ => format!("%{b:02X}"),
        })
        .collect()
}

/// A path in `dir` that does not exist yet, so a download never overwrites.
pub fn unique(dir: &Path, name: &str) -> PathBuf {
    let first = dir.join(name);
    if !first.exists() {
        return first;
    }
    let (stem, ext) = match name.rfind('.') {
        Some(i) if i > 0 => name.split_at(i),
        _ => (name, ""),
    };
    (1..).map(|n| dir.join(format!("{stem} ({n}){ext}"))).find(|p| !p.exists()).unwrap()
}

/// A name from the host is one path component, never "..", "/" or empty.
pub fn safe_name(name: &str) -> bool {
    !name.is_empty() && name != "." && name != ".." && !name.contains(['/', '\0']) && (cfg!(not(windows)) || windows_name(name))
}

/// Windows also reads "\\" and ":" as path syntax, and opens a device for names like "con.txt".
fn windows_name(name: &str) -> bool {
    let stem = name.split('.').next().unwrap_or_default().trim_end().to_ascii_uppercase();
    let port = stem.strip_prefix("COM").or(stem.strip_prefix("LPT")).is_some_and(|n| n.chars().count() == 1);
    !name.contains(['\\', ':', '*', '?', '"', '<', '>', '|'])
        && !name.ends_with(['.', ' '])
        && !name.chars().any(|c| c.is_control())
        && !port
        && !["CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"].contains(&stem.as_str())
}

/// Asks Tailscale for a tailnet computer's address. With "Use Tailscale DNS" off the system cannot look its name up.
pub fn tailnet_ip(host: &str) -> Option<IpAddr> {
    let (name, _) = host.strip_suffix(".ts.net")?.split_once('.')?;
    // An app opened from the Dock has no /usr/local/bin in its PATH.
    let tool = if cfg!(target_os = "macos") { "/usr/local/bin/tailscale" } else { "tailscale" };
    let out = std::process::Command::new(tool).args(["ip", "-4", name]).output().ok()?;
    String::from_utf8(out.stdout).ok()?.trim().parse().ok()
}

#[derive(Debug, Default)]
struct Names(DefaultResolver);

impl Resolver for Names {
    fn resolve(
        &self,
        uri: &ureq::http::Uri,
        config: &ureq::config::Config,
        timeout: NextTimeout,
    ) -> std::result::Result<ResolvedSocketAddrs, ureq::Error> {
        self.0.resolve(uri, config, timeout).or_else(|e| {
            let ip = uri.host().and_then(tailnet_ip).ok_or(e)?;
            let mut found = self.empty();
            found.push((ip, uri.port_u16().unwrap_or(443)).into());
            Ok(found)
        })
    }
}

impl Api {
    /// `base` is the host's address, with `/?token=...` behind it when the host runs in Direct Network mode.
    pub fn new(base: &str) -> Self {
        let (base, token) = base.split_once("/?token=").unwrap_or((base, ""));
        let cookie = if token.is_empty() { String::new() } else { format!("tr_auth={token}; tr_direct={token}") };
        let tls = ureq::tls::TlsConfig::builder()
            .provider(ureq::tls::TlsProvider::NativeTls)
            .root_certs(ureq::tls::RootCerts::PlatformVerifier)
            .build();
        let config = ureq::Agent::config_builder()
            .tls_config(tls)
            .timeout_connect(Some(Duration::from_secs(8)))
            .timeout_recv_response(Some(Duration::from_secs(30)))
            .http_status_as_error(false)
            .build();
        Api { base: base.trim_end_matches('/').into(), cookie, agent: ureq::Agent::with_parts(config, DefaultConnector::default(), Names::default()) }
    }

    pub fn get(&self, path: &str) -> Result<impl Read + use<>> {
        let res = self.agent.get(format!("{}{path}", self.base)).header("X-TailRemote", "1").header("Cookie", &self.cookie).call()?;
        Ok(checked(res)?.into_body().into_reader())
    }

    pub fn delete(&self, path: &str) -> Result<()> {
        let req = self.agent.delete(format!("{}{path}", self.base)).header("Origin", &self.base);
        checked(req.header("X-TailRemote", "1").header("Cookie", &self.cookie).call()?).map(drop)
    }

    pub fn get_bytes(&self, path: &str) -> Result<Vec<u8>> {
        let mut out = Vec::new();
        self.get(path)?.read_to_end(&mut out)?;
        Ok(out)
    }

    pub fn get_json(&self, path: &str) -> Result<Value> {
        Ok(serde_json::from_slice(&self.get_bytes(path)?)?)
    }

    fn post(&self, path: &str, headers: &[(&str, String)], body: impl ureq::AsSendBody) -> Result<Value> {
        let mut req = self
            .agent
            .post(format!("{}{path}", self.base))
            .header("Origin", &self.base)
            .header("X-TailRemote", "1")
            .header("Cookie", &self.cookie);
        for (k, v) in headers {
            req = req.header(*k, v);
        }
        let mut res = checked(req.send(body)?)?;
        Ok(serde_json::from_str(&res.body_mut().read_to_string()?)?)
    }

    pub fn post_json(&self, path: &str, body: &Value) -> Result<Value> {
        let headers = [("Content-Type", "application/json".to_string())];
        self.post(path, &headers, body.to_string().as_str())
    }

    pub fn post_bytes(&self, path: &str, body: &[u8]) -> Result<Value> {
        self.post(path, &[], body)
    }

    /// Lists a host folder ("" = home). Returns the resolved path and entries, folders first.
    pub fn list(&self, path: &str) -> Result<(String, Vec<Entry>)> {
        let v = self.get_json(&format!("/api/files/list?path={}", encode(path)))?;
        let mut entries: Vec<Entry> = v["entries"]
            .as_array()
            .into_iter()
            .flatten()
            .map(|e| Entry {
                name: e["name"].as_str().unwrap_or_default().into(),
                dir: e["dir"].as_bool().unwrap_or(false),
                size: e["size"].as_u64().unwrap_or(0),
            })
            .filter(|e| safe_name(&e.name))
            .collect();
        entries.sort_by_key(|e| (!e.dir, e.name.to_lowercase()));
        Ok((v["path"].as_str().ok_or("bad listing")?.into(), entries))
    }

    /// Copies a host file or folder into `local_dir`. Returns the new local path.
    pub fn download(&self, remote: &str, dir: bool, local_dir: &Path, progress: &dyn Fn(&str)) -> Result<PathBuf> {
        let name = remote.trim_end_matches('/').rsplit('/').next().unwrap_or_default();
        if !safe_name(name) {
            return Err("unsafe file name".into());
        }
        // The host lists links to folders as folders, so a link to a parent would never end.
        if remote.split('/').count() > 64 {
            return Err("folders are nested too deeply".into());
        }
        let target = unique(local_dir, name);
        progress(name);
        if dir {
            std::fs::create_dir(&target)?;
            for e in self.list(remote)?.1 {
                self.download(&format!("{remote}/{}", e.name), e.dir, &target, progress)?;
            }
        } else {
            let mut body = self.get(&format!("/api/files/get?path={}", encode(remote)))?;
            let mut file = File::create_new(&target)?;
            if let Err(e) = io::copy(&mut body, &mut file) {
                let _ = std::fs::remove_file(&target); // no half files
                return Err(e.into());
            }
        }
        Ok(target)
    }

    /// Sends a local file or folder. `dest` is "clipboard", "desktop" or "folder" (needs `dest_path`,
    /// which must have been listed first). Returns the path the host gave the top item.
    pub fn upload(&self, local: &Path, dest: &str, dest_path: &str, progress: &dyn Fn(&str)) -> Result<String> {
        let top = local.file_name().and_then(|n| n.to_str()).ok_or("unsupported file name")?;
        let id = format!("gpui-{}", std::time::UNIX_EPOCH.elapsed()?.as_nanos());
        self.upload_entry(local, top, dest, dest_path, &id, progress)
    }

    fn upload_entry(&self, local: &Path, rel: &str, dest: &str, dest_path: &str, id: &str, progress: &dyn Fn(&str)) -> Result<String> {
        let meta = std::fs::symlink_metadata(local)?;
        let name = rel.rsplit('/').next().unwrap_or(rel);
        let mut headers = vec![
            ("X-Filename", encode(name)),
            ("X-Relative-Path", encode(rel)),
            ("X-Transfer-Id", id.to_string()),
            ("X-Destination", dest.to_string()),
        ];
        if dest == "folder" {
            headers.push(("X-Destination-Path", encode(dest_path)));
        }
        progress(rel);
        let res = if meta.is_dir() {
            headers.push(("X-Entry-Type", "directory".into()));
            let res = self.post("/api/files/upload", &headers, &[][..])?;
            for child in std::fs::read_dir(local)? {
                let child = child?;
                let kind = child.file_type()?;
                // Symlinks are skipped: they can loop.
                if let (true, Some(n)) = (kind.is_dir() || kind.is_file(), child.file_name().to_str()) {
                    self.upload_entry(&child.path(), &format!("{rel}/{n}"), dest, dest_path, id, progress)?;
                }
            }
            res
        } else {
            self.post("/api/files/upload", &headers, File::open(local)?)?
        };
        Ok(res["path"].as_str().unwrap_or(name).to_string())
    }

    pub fn set_clipboard_files(&self, names: &[String]) -> Result<()> {
        self.post_json("/api/clipboard", &json!({ "files": names })).map(drop)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tailnet_names_only() {
        for other in ["localhost", "192.168.1.2", "example.com", "ts.net", "x.ts.net"] {
            assert_eq!(tailnet_ip(other), None, "{other}");
        }
    }

    #[test]
    fn names() {
        assert_eq!(encode("a b/é"), "a%20b%2F%C3%A9");
        assert!(safe_name("x.txt") && !safe_name("..") && !safe_name("a/b") && !safe_name(""));
        for bad in ["..\\x", "C:x", "nul", "Com1.txt", "con .txt", "a.", "a "] {
            assert!(!windows_name(bad), "{bad}");
        }
        assert!(windows_name("console.txt") && windows_name("é (1).tar.gz"));
        let dir = std::env::temp_dir().join(format!("tr-unique-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("a.txt"), "1").unwrap();
        assert_eq!(unique(&dir, "a.txt"), dir.join("a (1).txt"));
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
