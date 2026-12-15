use std::env;

#[cfg(windows)]
#[path = "src/icon.rs"]
mod icon;

fn main() {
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
fn write_ico(path: &std::path::Path) -> std::io::Result<()> {
    use std::fs::File;
    use std::io::Write;

    // Generate crisp 32x32 and 64x64 32-bit BGRA BMP-in-ICO frames matching icon.rs
    let sizes: &[u32] = &[16, 32, 48, 64];
    let mut frames: Vec<(u32, Vec<u8>)> = Vec::new();
    for &sz in sizes {
        frames.push((sz, make_ico_bmp(sz)));
    }

    let mut f = File::create(path)?;
    // ICONDIR
    f.write_all(&[0, 0, 1, 0])?;
    f.write_all(&(frames.len() as u16).to_le_bytes())?;

    let mut offset = 6u32 + (frames.len() as u32) * 16;
    for (sz, data) in &frames {
        let dim = if *sz >= 256 { 0u8 } else { *sz as u8 };
        f.write_all(&[dim, dim, 0, 0])?;
        f.write_all(&1u16.to_le_bytes())?;
        f.write_all(&32u16.to_le_bytes())?;
        f.write_all(&(data.len() as u32).to_le_bytes())?;
        f.write_all(&offset.to_le_bytes())?;
        offset += data.len() as u32;
    }
    for (_, data) in &frames {
        f.write_all(data)?;
    }
    Ok(())
}

#[cfg(windows)]
fn make_ico_bmp(size: u32) -> Vec<u8> {
    let rgba = icon::render_rgba(size, None);
    let mask_stride = ((size + 31) / 32) * 4;
    let mask_size = (mask_stride * size) as usize;
    let pixel_size = (size * size * 4) as usize;
    let mut buf = Vec::with_capacity(40 + pixel_size + mask_size);

    // BITMAPINFOHEADER (height = size * 2 for XOR + AND mask)
    buf.extend_from_slice(&40u32.to_le_bytes());
    buf.extend_from_slice(&(size as i32).to_le_bytes());
    buf.extend_from_slice(&((size * 2) as i32).to_le_bytes());
    buf.extend_from_slice(&1u16.to_le_bytes());
    buf.extend_from_slice(&32u16.to_le_bytes());
    buf.extend_from_slice(&0u32.to_le_bytes());
    buf.extend_from_slice(&(pixel_size as u32).to_le_bytes());
    buf.extend_from_slice(&[0u8; 16]);

    // Bottom-up BGRA
    for y in (0..size).rev() {
        for x in 0..size {
            let i = ((y * size + x) * 4) as usize;
            buf.push(rgba[i + 2]);
            buf.push(rgba[i + 1]);
            buf.push(rgba[i]);
            buf.push(rgba[i + 3]);
        }
    }
    // AND mask (all 0 since alpha channel controls transparency)
    buf.resize(buf.len() + mask_size, 0);
    buf
}
