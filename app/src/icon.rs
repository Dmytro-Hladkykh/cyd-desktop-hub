/// Procedural RGBA icon matching the CYD Desktop Hub lavender->blue monitor logo + optional status dot.
pub fn render_rgba(size: u32, status: Option<&str>) -> Vec<u8> {
    let s = size as f32;
    let r_outer = s * 0.25;
    let dot_col = status.and_then(|st| match st {
        "connected" => Some([166u8, 227, 161, 255]),
        "searching" => Some([249u8, 226, 175, 255]),
        "offline" => Some([243u8, 139, 168, 255]),
        "unpaired" => Some([108u8, 112, 134, 255]),
        _ => None,
    });
    let dot_r = s * 0.20;
    let dot_cx = s - dot_r - 1.5;
    let dot_cy = s - dot_r - 1.5;
    let border_w = (s * 0.04).max(1.2);

    let mut out = vec![0u8; (size * size * 4) as usize];
    for y in 0..size {
        for x in 0..size {
            let fx = x as f32 + 0.5;
            let fy = y as f32 + 0.5;
            let mut col = [0u8; 4];

            if in_rounded_rect(fx, fy, 0.0, 0.0, s, s, r_outer) {
                let k = (fy / s).clamp(0.0, 1.0);
                col = [
                    (203.0 + (137.0 - 203.0) * k) as u8,
                    (166.0 + (180.0 - 166.0) * k) as u8,
                    (247.0 + (250.0 - 247.0) * k) as u8,
                    255,
                ];
                let m = s * 0.20;
                if in_rounded_rect(fx, fy, m, m + s * 0.05, s - m, s - m - s * 0.10, s * 0.07)
                    || (fx >= s * 0.4375 && fx <= s * 0.5625 && fy >= s - m - s * 0.10 && fy <= s - m + s * 0.05)
                {
                    col = [17, 17, 27, 255];
                }
                if in_rounded_rect(fx, fy, m + s * 0.07, m + s * 0.125, s * 0.50, m + s * 0.196, s * 0.025) {
                    col = [249, 226, 175, 255];
                }
                if in_rounded_rect(fx, fy, m + s * 0.07, s * 0.475, s - m - s * 0.07, s * 0.525, s * 0.017) {
                    col = [166, 227, 161, 255];
                }
            }

            if let Some(dc) = dot_col {
                let dx = fx - dot_cx;
                let dy = fy - dot_cy;
                let d2 = dx * dx + dy * dy;
                if d2 <= dot_r * dot_r {
                    col = if d2 <= (dot_r - border_w).max(1.0).powi(2) {
                        dc
                    } else {
                        [17, 17, 27, 255]
                    };
                }
            }

            let i = ((y * size + x) * 4) as usize;
            out[i..i + 4].copy_from_slice(&col);
        }
    }
    out
}

fn in_rounded_rect(x: f32, y: f32, x0: f32, y0: f32, x1: f32, y1: f32, r: f32) -> bool {
    if x < x0 || x > x1 || y < y0 || y > y1 {
        return false;
    }
    let rx = (x0 + r - x).max(0.0).max(x - (x1 - r));
    let ry = (y0 + r - y).max(0.0).max(y - (y1 - r));
    rx * rx + ry * ry <= r * r
}
