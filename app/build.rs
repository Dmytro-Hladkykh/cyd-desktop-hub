use std::env;

#[cfg(windows)]
#[path = "src/icon.rs"]
mod icon;

fn main() {
    println!("cargo::rustc-check-cfg=cfg(proto_standalone)");
    println!("cargo:rerun-if-env-changed=APP_VERSION");
    let raw_ver = env::var("APP_VERSION").unwrap_or_else(|_| "dev".to_string());
    let clean_ver = raw_ver.trim().trim_start_matches('v');
    let app_ver = if clean_ver.is_empty() { "dev" } else { clean_ver };
    println!("cargo:rustc-env=CYD_APP_VERSION={app_ver}");

    #[cfg(windows)]
    embed_windows_resources(app_ver);
}

#[cfg(windows)]
fn embed_windows_resources(app_ver: &str) {
    use std::path::PathBuf;

    let out_dir = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR"));
    let ico_path = out_dir.join("cyd.ico");
    write_ico(&ico_path).expect("write ico");

    let numeric_ver = parse_win_version(app_ver);
    let mut res = winresource::WindowsResource::new();
    res.set_icon(ico_path.to_str().unwrap());
    res.set("ProductName", "CYD Desktop Hub");
    res.set("FileDescription", "CYD Desktop Hub Companion");
    res.set("ProductVersion", app_ver);
    res.set("FileVersion", &numeric_ver);
    res.set("CompanyName", "CYD Desktop Hub");
    res.compile().expect("compile Windows resource");
}

#[cfg(windows)]
fn parse_win_version(ver: &str) -> String {
    let mut nums = [0u16; 4];
    for (i, part) in ver.split('.').take(4).enumerate() {
        let digits: String = part.chars().take_while(|c| c.is_ascii_digit()).collect();
        if let Ok(n) = digits.parse::<u16>() {
            nums[i] = n;
        }
    }
    if nums == [0, 0, 0, 0] {
        nums[0] = 1;
    }
    format!("{}.{}.{}.{}", nums[0], nums[1], nums[2], nums[3])
}

#[cfg(windows)]
fn write_ico(path: &std::path::Path) -> image::ImageResult<()> {
    use image::codecs::ico::{IcoEncoder, IcoFrame};

    let frames: Result<Vec<_>, _> = [16, 32, 48, 64]
        .into_iter()
        .map(|size| IcoFrame::as_png(&icon::render_rgba(size, None), size, size, image::ExtendedColorType::Rgba8))
        .collect();
    IcoEncoder::new(std::fs::File::create(path)?).encode_images(&frames?)
}
