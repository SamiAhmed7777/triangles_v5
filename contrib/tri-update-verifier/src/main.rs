//! Offline TUF 1.x verifier helper for the classic Triangles desktop wallet.
//!
//! The C++/Qt wallet shells out to this native binary because there is no
//! maintained C++ TUF client. This helper uses the maintained AWS Labs
//! `tough` implementation (TUF 1.0.x): root rotation, thresholds, expiry,
//! metadata rollback (durable datastore) and target length/SHA256.
//!
//! Commands:
//!   tri-update-verifier check --trust-root F --metadata-url U --targets-url U
//!       --datastore D --platform P --package K --installed V --high-water V
//!   tri-update-verifier download ... --target-name N --version V --length N
//!       --sha256 H --staging DIR
//!   tri-update-verifier verify-target ... --target-name N --version V
//!       --sha256 H --length L   (re-authenticate a persisted release, no download)
//!
//! All output is one JSON object on stdout; errors exit non-zero with
//! {"ok":false,"error":"..."}. Progress is emitted on stderr as
//! `progress <received> <total>`.

use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::io::Write;
use std::path::{Path, PathBuf};
use tough::{ExpirationEnforcement, Limits, RepositoryLoader, TargetName};
use url::Url;

const MAX_TARGET_BYTES: u64 = 512 * 1024 * 1024;
const SCHEMA: i64 = 1;
const CHANNEL: &str = "stable";

fn fail(msg: &str) -> ! {
    let v = json!({"ok": false, "error": msg});
    println!("{}", serde_json::to_string(&v).unwrap());
    std::process::exit(1);
}

fn parse_flags(args: &[String]) -> HashMap<String, String> {
    let mut m = HashMap::new();
    let mut i = 0;
    while i < args.len() {
        let a = &args[i];
        if let Some(k) = a.strip_prefix("--") {
            if i + 1 >= args.len() {
                fail(&format!("missing value for --{k}"));
            }
            m.insert(k.to_string(), args[i + 1].clone());
            i += 2;
        } else {
            fail(&format!("unexpected argument: {a}"));
        }
    }
    m
}

fn need<'a>(f: &'a HashMap<String, String>, key: &str) -> &'a str {
    match f.get(key) {
        Some(v) if !v.is_empty() => v.as_str(),
        _ => fail(&format!("missing --{key}")),
    }
}

fn version_tuple(components: usize, value: &str) -> Result<Vec<u64>, String> {
    let parts: Vec<&str> = value.split('.').collect();
    if parts.len() != components {
        return Err("noncanonical version".into());
    }
    let mut out = Vec::with_capacity(components);
    for p in parts {
        if p.is_empty() || p.len() > 9 || !p.bytes().all(|b| b.is_ascii_digit()) {
            return Err("noncanonical version".into());
        }
        if p.len() > 1 && p.starts_with('0') {
            return Err("noncanonical version".into());
        }
        out.push(p.parse::<u64>().map_err(|_| "noncanonical version".to_string())?);
    }
    Ok(out)
}

// Authenticated release metadata is necessary but not sufficient: the helper
// also binds the target to the exact Classic CI package type and filename.
fn expected_package_name(platform: &str, package: &str, version: &str) -> Option<String> {
    version_tuple(4, version).ok()?;
    match (platform, package) {
        ("windows-x64", "nsis") => Some(format!(
            "Cryptographic-Triangles-{version}-win-x64-setup.exe"
        )),
        ("linux-x64", "deb") => Some(format!(
            "cryptographic-triangles_{version}_amd64.deb"
        )),
        ("macos-arm64", "dmg") => Some(format!(
            "Cryptographic-Triangles-v{version}-macos-arm64.dmg"
        )),
        #[cfg(feature = "insecure-testing")]
        ("windows-x64" | "linux-x64" | "macos-arm64", "package") => Some(format!(
            "triangles_v5-{version}-{platform}-package.bin"
        )),
        _ => None,
    }
}

fn require_scope(product: &str, channel: &str, platform: &str, package: &str) {
    if product != "triangles_v5"
        || channel != CHANNEL
        || expected_package_name(platform, package, "0.0.0.0").is_none()
    {
        fail("unsupported Classic product, channel, platform or package");
    }
}

fn require_package_name(platform: &str, package: &str, version: &str, target_name: &str) {
    if expected_package_name(platform, package, version).as_deref() != Some(target_name) {
        fail("target does not match the supported package and release filename");
    }
}

fn components_for(product: &str) -> usize {
    if product == "triangles_v5" {
        4
    } else {
        3
    }
}

#[derive(Debug)]
struct Custom {
    schema: i64,
    product: String,
    channel: String,
    version: String,
    platform: String,
    package: String,
}

fn parse_custom(custom: &HashMap<String, Value>) -> Result<Custom, String> {
    const FIELDS: [&str; 6] = ["schema", "product", "channel", "version", "platform", "package"];
    if custom.len() != FIELDS.len() || !FIELDS.iter().all(|f| custom.contains_key(*f)) {
        return Err("unsupported schema".into());
    }
    let schema = match custom.get("schema") {
        Some(Value::Number(n)) if n.is_i64() || n.is_u64() => {
            n.as_i64().ok_or_else(|| "unsupported schema".to_string())?
        }
        _ => return Err("unsupported schema".into()),
    };
    if schema != SCHEMA {
        return Err("unsupported schema".into());
    }
    let s = |k: &str| -> Result<String, String> {
        custom
            .get(k)
            .and_then(Value::as_str)
            .map(str::to_string)
            .ok_or_else(|| "unsupported schema".to_string())
    };
    Ok(Custom {
        schema,
        product: s("product")?,
        channel: s("channel")?,
        version: s("version")?,
        platform: s("platform")?,
        package: s("package")?,
    })
}

fn target_sha256(t: &tough::schema::Target) -> String {
    t.hashes
        .sha256
        .clone()
        .into_vec()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

fn hex_decode(s: &str) -> Result<Vec<u8>, String> {
    if s.len() != 64 || !s.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err("invalid digest".into());
    }
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&s[i..i + 2], 16).map_err(|_| "invalid digest".to_string()))
        .collect()
}

fn load_repository(f: &HashMap<String, String>) -> Result<tough::Repository, String> {
    let trust_root = Path::new(need(f, "trust-root"));
    let meta_url = Url::parse(need(f, "metadata-url")).map_err(|e| format!("metadata url: {e}"))?;
    let targets_url = Url::parse(need(f, "targets-url")).map_err(|e| format!("targets url: {e}"))?;
    for u in [&meta_url, &targets_url] {
        // file: repositories exist only for explicitly opted-in test builds;
        // release builds accept https only.
        let allowed = u.scheme() == "https"
            || (cfg!(test) || cfg!(feature = "insecure-testing")) && u.scheme() == "file";
        if !allowed {
            return Err(format!("refusing non-https update repository: {}", u.scheme()));
        }
    }
    let meta = std::fs::metadata(trust_root)
        .map_err(|e| format!("trusted update root unavailable: {e}"))?;
    if !meta.is_file() || meta.len() == 0 || meta.len() > 1024 * 1024 {
        return Err("trusted update root is missing or malformed".into());
    }
    let root_bytes =
        std::fs::read(trust_root).map_err(|e| format!("read trusted update root: {e}"))?;
    let datastore = PathBuf::from(need(f, "datastore"));
    std::fs::create_dir_all(&datastore).map_err(|e| format!("create datastore: {e}"))?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(&datastore, std::fs::Permissions::from_mode(0o700))
            .map_err(|e| format!("set datastore permissions: {e}"))?;
    }
    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .map_err(|e| format!("tokio runtime: {e}"))?;
    rt.block_on(async {
        RepositoryLoader::new(&root_bytes, meta_url, targets_url)
            .datastore(&datastore)
            .limits(Limits::default())
            .expiration_enforcement(ExpirationEnforcement::Safe)
            .load()
            .await
            .map_err(|e| format!("TUF metadata verification failed: {e}"))
    })
}

fn cmd_check(f: &HashMap<String, String>) -> Value {
    let product = f.get("product").cloned().unwrap_or_else(|| "triangles_v5".into());
    let channel = f.get("channel").cloned().unwrap_or_else(|| CHANNEL.into());
    let platform = need(f, "platform").to_string();
    let package = need(f, "package").to_string();
    let installed = need(f, "installed").to_string();
    let high_water = need(f, "high-water").to_string();
    require_scope(&product, &channel, &platform, &package);
    let components = components_for(&product);
    let installed_t = match version_tuple(components, &installed) {
        Ok(v) => v,
        Err(e) => fail(&format!("installed version: {e}")),
    };
    let hw_t = match version_tuple(components, &high_water) {
        Ok(v) => v,
        Err(e) => fail(&format!("high-water version: {e}")),
    };
    let repo = match load_repository(f) {
        Ok(r) => r,
        Err(e) => fail(&e),
    };
    let mut best: Option<(Vec<u64>, Value)> = None;
    let mut seen: HashMap<Vec<u64>, (String, u64, String)> = HashMap::new();
    for (name, target) in repo.all_targets() {
        let Ok(custom) = parse_custom(&target.custom) else {
            continue;
        };
        if custom.product != product
            || custom.channel != channel
            || custom.platform != platform
            || custom.package != package
        {
            continue;
        }
        let Ok(candidate) = version_tuple(components, &custom.version) else {
            continue;
        };
        if candidate <= installed_t || candidate < hw_t {
            continue;
        }
        let digest = target_sha256(target);
        if target.length == 0 || target.length > MAX_TARGET_BYTES {
            continue;
        }
        if digest.len() != 64 || !digest.bytes().all(|b| b.is_ascii_hexdigit()) {
            continue;
        }
        let name_s = name.raw().to_string();
        require_package_name(&platform, &package, &custom.version, &name_s);
        if let Some(prev) = seen.get(&candidate) {
            if prev.0 != name_s || prev.1 != target.length || prev.2 != digest {
                fail("ambiguous authenticated targets for one version");
            }
        }
        seen.insert(candidate.clone(), (name_s.clone(), target.length, digest.clone()));
        let better = best.as_ref().map(|(v, _)| candidate > *v).unwrap_or(true);
        if better {
            best = Some((
                candidate,
                json!({
                    "version": custom.version,
                    "target_name": name_s,
                    "length": target.length,
                    "sha256": digest,
                    "product": custom.product,
                    "channel": custom.channel,
                    "platform": custom.platform,
                    "package": custom.package
                }),
            ));
        }
    }
    match best {
        Some((_, t)) => json!({"ok": true, "available": true, "target": t}),
        None => json!({"ok": true, "available": false}),
    }
}

fn cmd_download(f: &HashMap<String, String>) -> Value {
    let product = need(f, "product");
    let channel = need(f, "channel");
    let platform = need(f, "platform");
    let package = need(f, "package");
    let version = need(f, "version");
    let target_name = need(f, "target-name");
    require_scope(product, channel, platform, package);
    require_package_name(platform, package, version, target_name);
    let length: u64 = need(f, "length").parse().unwrap_or_else(|_| fail("invalid --length"));
    let sha256 = need(f, "sha256").to_ascii_lowercase();
    if length == 0 || length > MAX_TARGET_BYTES {
        fail("target length exceeds bound");
    }
    if sha256.len() != 64 || !sha256.bytes().all(|b| b.is_ascii_hexdigit()) {
        fail("invalid digest");
    }
    if target_name.is_empty()
        || target_name.contains('/')
        || target_name.contains('\\')
        || target_name.contains("..")
    {
        fail("unsafe target name");
    }
    let repo = match load_repository(f) {
        Ok(r) => r,
        Err(e) => fail(&e),
    };
    let name = match TargetName::new(target_name) {
        Ok(n) => n,
        Err(e) => fail(&format!("target name: {e}")),
    };
    let entry = match repo.targets().signed.find_target(&name, false) {
        Ok(t) => t,
        Err(_) => fail("authenticated target missing"),
    };
    let custom = match parse_custom(&entry.custom) {
        Ok(c) => c,
        Err(e) => fail(&e),
    };
    if custom.product != product
        || custom.channel != channel
        || custom.platform != platform
        || custom.package != package
        || custom.version != version
        || entry.length != length
        || target_sha256(entry) != sha256
    {
        fail("authenticated target metadata mismatch");
    }
    let staging = PathBuf::from(need(f, "staging"));
    if let Err(e) = std::fs::create_dir_all(&staging) {
        fail(&format!("create staging dir: {e}"));
    }
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        if let Err(e) = std::fs::set_permissions(&staging, std::fs::Permissions::from_mode(0o700)) {
            fail(&format!("set staging permissions: {e}"));
        }
    }
    let final_path = staging.join(target_name);
    let tmp_path = staging.join(format!(".{target_name}.part"));
    let _ = std::fs::remove_file(&tmp_path);
    let expected = match hex_decode(&sha256) {
        Ok(v) => v,
        Err(e) => fail(&e),
    };
    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .unwrap_or_else(|e| fail(&format!("tokio runtime: {e}")));
    let result: Result<(), String> = rt.block_on(async {
        use futures_util::StreamExt;
        let stream = repo
            .read_target(&name)
            .await
            .map_err(|e| format!("TUF target fetch failed: {e}"))?
            .ok_or_else(|| "authenticated target not found".to_string())?;
        tokio::pin!(stream);
        let mut file = std::fs::File::create(&tmp_path).map_err(|e| format!("create partial: {e}"))?;
        let mut hasher = Sha256::new();
        let mut received: u64 = 0;
        while let Some(chunk) = stream.next().await {
            let bytes = chunk.map_err(|e| format!("TUF target verification failed: {e}"))?;
            received += bytes.len() as u64;
            if received > length {
                return Err("target exceeded authenticated length".into());
            }
            hasher.update(&bytes);
            file.write_all(&bytes).map_err(|e| format!("write partial: {e}"))?;
            eprintln!("progress {received} {length}");
        }
        file.sync_all().map_err(|e| format!("sync partial: {e}"))?;
        drop(file);
        if received != length {
            return Err("target length mismatch".into());
        }
        let actual = hasher.finalize();
        if actual.as_slice() != expected.as_slice() {
            return Err("target SHA256 mismatch".into());
        }
        Ok(())
    });
    if let Err(e) = result {
        let _ = std::fs::remove_file(&tmp_path);
        fail(&e);
    }
    if final_path.exists() {
        let _ = std::fs::remove_file(&final_path);
    }
    if let Err(e) = std::fs::rename(&tmp_path, &final_path) {
        let _ = std::fs::remove_file(&tmp_path);
        fail(&format!("finalize staged target: {e}"));
    }
    json!({
        "ok": true,
        "path": final_path.to_string_lossy(),
        "length": length,
        "sha256": sha256,
        "version": version
    })
}

fn cmd_verify_target(f: &HashMap<String, String>) -> Value {
    let product = need(f, "product");
    let channel = need(f, "channel");
    let platform = need(f, "platform");
    let package = need(f, "package");
    let version = need(f, "version");
    let target_name = need(f, "target-name");
    require_scope(product, channel, platform, package);
    require_package_name(platform, package, version, target_name);
    let sha256 = need(f, "sha256").to_ascii_lowercase();
    let length = match need(f, "length").parse::<u64>() {
        Ok(v) => v,
        Err(_) => fail("invalid --length"),
    };
    // Same bounds cmd_download enforces: a persisted length of 0 or beyond the
    // size cap cannot authorize a replacement.
    if length == 0 || length > MAX_TARGET_BYTES {
        fail("invalid --length");
    }
    // Same unsafe-target-name check cmd_download enforces. The caller
    // (releaseFromJson) validates the name too, but the verifier is the
    // component that decides whether a release is still authenticated, so it
    // must not accept a name that could escape a staging directory.
    if target_name.is_empty()
        || target_name.contains('/')
        || target_name.contains('\\')
        || target_name.contains("..")
    {
        fail("unsafe target name");
    }
    let repo = match load_repository(f) {
        Ok(r) => r,
        Err(e) => fail(&e),
    };
    let name = match TargetName::new(target_name) {
        Ok(n) => n,
        Err(e) => fail(&format!("target name: {e}")),
    };
    let entry = match repo.targets().signed.find_target(&name, false) {
        Ok(t) => t,
        Err(_) => fail("authenticated target is missing from the current metadata"),
    };
    let custom = match parse_custom(&entry.custom) {
        Ok(c) => c,
        Err(e) => fail(&e),
    };
    if custom.product != product
        || custom.channel != channel
        || custom.platform != platform
        || custom.package != package
        || custom.version != version
    {
        fail("authenticated target metadata no longer matches the persisted release");
    }
    if entry.length != length {
        fail("authenticated target length no longer matches the persisted release");
    }
    let digest = target_sha256(entry);
    if digest != sha256 {
        fail("authenticated target digest no longer matches the persisted release");
    }
    json!({"ok": true, "authenticated": true})
}


const MAX_INVENTORY_BYTES: u64 = 1024 * 1024;

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct ManagedInventory {
    schema: u32,
    product: String,
    channel: String,
    platform: String,
    package: String,
    version: String,
    installer: String,
    installer_sha256: String,
    installer_length: u64,
    files: Vec<ManagedFile>,
}

#[derive(serde::Deserialize)]
#[serde(deny_unknown_fields)]
struct ManagedFile {
    path: String,
    sha256: String,
    length: u64,
}

fn validate_managed_inventory(bytes: &[u8], version: &str, installer: &str,
                              package_hash: &str, package_length: u64) -> Result<(), String> {
    let m: ManagedInventory = serde_json::from_slice(bytes)
        .map_err(|e| format!("invalid managed inventory: {e}"))?;
    if m.schema != 1 || m.product != "triangles_v5" || m.channel != CHANNEL ||
        m.platform != "windows-x64" || m.package != "nsis" || m.version != version ||
        m.installer != installer || m.installer_sha256 != package_hash ||
        m.installer_length != package_length || m.files.is_empty() || m.files.len() > 4096 {
        return Err("managed inventory does not bind the authenticated installer".into());
    }
    let mut paths = std::collections::HashSet::new();
    let mut total: u64 = 0;
    for file in &m.files {
        if file.path.is_empty() || file.path.len() > 240 ||
            !file.path.is_ascii() || file.path.split('/').any(|part| {
                part.is_empty() || part == "." || part == ".." || part.ends_with('.') ||
                part.ends_with(' ') || part.bytes().any(|b| b < 32 ||
                    matches!(b, b'\\' | b':' | b'*' | b'?' | b'"' | b'<' | b'>' | b'|'))
            }) ||
            !paths.insert(file.path.to_ascii_lowercase()) ||
            hex_decode(&file.sha256).is_err() ||
            file.sha256 != file.sha256.to_ascii_lowercase() || file.length > MAX_TARGET_BYTES {
            return Err("unsafe or ambiguous managed inventory entry".into());
        }
        total = total.checked_add(file.length).ok_or("managed inventory size overflow")?;
        if total > 2 * 1024 * 1024 * 1024 {
            return Err("managed inventory exceeds extracted size bound".into());
        }
    }
    if !paths.contains("triangles-qt.exe") || !paths.contains("uninstall.exe") {
        return Err("managed inventory is missing wallet or uninstaller".into());
    }
    Ok(())
}

// Inventory is independently authenticated against current signed TUF
// metadata, including the exact corresponding installer hash and length.
// A preserved installed-version manifest does not authorize a downgrade:
// this command returns only data, never an installer, and does not alter
// the wallet high-water mark. Cached bytes avoid downloading old installers.
fn cmd_managed_inventory(f: &HashMap<String, String>) -> Value {
    let product = need(f, "product");
    let channel = need(f, "channel");
    let platform = need(f, "platform");
    let package = need(f, "package");
    if product != "triangles_v5" || channel != CHANNEL ||
        platform != "windows-x64" || package != "nsis" {
        fail("managed inventory only supports Classic Windows NSIS");
    }
    let version = need(f, "version");
    let installed = need(f, "installed");
    let high_water = need(f, "high-water");
    let v = version_tuple(4, version).unwrap_or_else(|e| fail(&e));
    let current = version_tuple(4, installed).unwrap_or_else(|e| fail(&e));
    let hw = version_tuple(4, high_water).unwrap_or_else(|e| fail(&e));
    if v != current && (v < current || v < hw) {
        fail("inventory is neither installed nor eligible update version");
    }
    let installer = expected_package_name(platform, package, version)
        .unwrap_or_else(|| fail("invalid installer version"));
    let inventory_name = format!("{installer}.managed.json");
    let repo = load_repository(f).unwrap_or_else(|e| fail(&e));
    let installer_target = TargetName::new(installer.as_str()).unwrap_or_else(|e| fail(&e.to_string()));
    let inventory_target = TargetName::new(inventory_name.as_str()).unwrap_or_else(|e| fail(&e.to_string()));
    let p = repo.targets().signed.find_target(&installer_target, false)
        .unwrap_or_else(|_| fail("installer package is absent from authenticated metadata"));
    let i = repo.targets().signed.find_target(&inventory_target, false)
        .unwrap_or_else(|_| fail("managed inventory is absent from authenticated metadata"));
    for (entry, expected_type) in [(p, "nsis"), (i, "nsis-inventory")] {
        let c = parse_custom(&entry.custom).unwrap_or_else(|e| fail(&e));
        if c.product != product || c.channel != channel || c.platform != platform ||
            c.package != expected_type || c.version != version {
            fail("inventory or installer metadata scope mismatch");
        }
    }
    if p.length == 0 || p.length > MAX_TARGET_BYTES ||
        i.length == 0 || i.length > MAX_INVENTORY_BYTES {
        fail("installer or inventory length exceeds bounds");
    }
    let bytes = if let Some(cached) = f.get("manifest-file") {
        // Never trust this mutable cache without matching signed length/hash.
        let meta = std::fs::metadata(cached).unwrap_or_else(|_| fail("cached inventory missing"));
        if !meta.is_file() || meta.len() != i.length {
            fail("cached inventory length mismatch");
        }
        use std::io::Read;
        let file = std::fs::File::open(cached).unwrap_or_else(|_| fail("cached inventory unreadable"));
        let mut bytes = Vec::new();
        file.take(i.length + 1).read_to_end(&mut bytes)
            .unwrap_or_else(|_| fail("cached inventory read failed"));
        bytes
    } else {
        let rt = tokio::runtime::Builder::new_current_thread().enable_all().build()
            .unwrap_or_else(|e| fail(&e.to_string()));
        rt.block_on(async {
            use futures_util::StreamExt;
            let stream = repo.read_target(&inventory_target).await
                .unwrap_or_else(|e| fail(&e.to_string()))
                .unwrap_or_else(|| fail("authenticated inventory target unavailable"));
            tokio::pin!(stream);
            let mut bytes = Vec::new();
            while let Some(chunk) = stream.next().await {
                let chunk = chunk.unwrap_or_else(|e| fail(&e.to_string()));
                if (bytes.len() as u64).saturating_add(chunk.len() as u64) > i.length {
                    fail("inventory exceeded authenticated length");
                }
                bytes.extend_from_slice(&chunk);
            }
            bytes
        })
    };
    let digest = format!("{:x}", Sha256::digest(&bytes));
    if bytes.len() as u64 != i.length || digest != target_sha256(i) {
        fail("managed inventory signed digest mismatch");
    }
    validate_managed_inventory(&bytes, version, &installer, &target_sha256(p), p.length)
        .unwrap_or_else(|e| fail(&e));
    let exact_text = String::from_utf8(bytes).unwrap_or_else(|_| fail("inventory is not UTF-8"));
    json!({"ok":true, "authenticated":true, "inventory_name":inventory_name,
        "sha256":digest, "manifest":exact_text})
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.is_empty() {
        fail("usage: tri-update-verifier <check|download|verify-target|managed-inventory> [--flag value ...]");
    }
    let cmd = args[0].as_str();
    let flags = parse_flags(&args[1..]);
    let out = match cmd {
        "check" => cmd_check(&flags),
        "download" => cmd_download(&flags),
        "verify-target" => cmd_verify_target(&flags),
        "managed-inventory" => cmd_managed_inventory(&flags),
        _ => fail(&format!("unknown command: {cmd}")),
    };
    println!("{}", serde_json::to_string(&out).unwrap());
}

#[cfg(test)]
mod managed_inventory_tests {
    use super::*;
    fn fixture() -> Value {
        json!({"schema":1,"product":"triangles_v5","channel":"stable",
            "platform":"windows-x64","package":"nsis","version":"6.2.6.9",
            "installer":"Cryptographic-Triangles-6.2.6.9-win-x64-setup.exe",
            "installer_sha256":"ab".repeat(32),"installer_length":300,
            "files":[{"path":"triangles-qt.exe","sha256":"cd".repeat(32),"length":100},
                     {"path":"uninstall.exe","sha256":"ef".repeat(32),"length":200}]})
    }
    fn valid(m: Value) -> bool {
        validate_managed_inventory(&serde_json::to_vec(&m).unwrap(),"6.2.6.9",
            "Cryptographic-Triangles-6.2.6.9-win-x64-setup.exe",&"ab".repeat(32),300).is_ok()
    }
    #[test]
    fn bound_exact_install_inventory() {
        assert!(valid(fixture()));
        let mut m=fixture(); m["installer_sha256"]=json!("cd".repeat(32)); assert!(!valid(m));
        let mut m=fixture(); m["version"]=json!("6.2.6.8"); assert!(!valid(m));
        let mut m=fixture(); m["files"][0]["path"]=json!("../triangles-qt.exe"); assert!(!valid(m));
        let mut m=fixture(); m["files"][1]["path"]=json!("TRIANGLES-QT.EXE"); assert!(!valid(m));
        let mut m=fixture(); m["files"][0]["length"]=json!(0.25); assert!(!valid(m));
    }
}
