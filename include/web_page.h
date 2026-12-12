#pragma once
#include <pgmspace.h>

static const char WEB_INDEX_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="color-scheme" content="dark">
<title>CYD Desktop Hub</title>
<style>
:root{
  --bg:#0b0d12;
  --surface:#12151e;
  --elev:#191d29;
  --elev2:#222738;
  --border:rgba(255,255,255,.08);
  --border-hi:rgba(255,255,255,.16);
  --text:#eef1f8;
  --sub:#9aa3b8;
  --muted:#677089;
  --accent:#7c9cff;
  --accent-2:#a78bfa;
  --green:#34d399;
  --green-bg:rgba(52,211,153,.12);
  --amber:#fbbf24;
  --amber-bg:rgba(251,191,36,.12);
  --red:#f87171;
  --red-bg:rgba(248,113,113,.12);
  --radius:16px;
  --r-sm:10px;
}
*{box-sizing:border-box}
html,body{margin:0;padding:0;min-height:100%}
body{
  background:
    radial-gradient(900px 420px at 15% -10%, rgba(124,156,255,.14), transparent 60%),
    radial-gradient(700px 360px at 90% -15%, rgba(167,139,250,.11), transparent 55%),
    var(--bg);
  color:var(--text);
  font:14px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,Inter,sans-serif;
  -webkit-font-smoothing:antialiased;
}
button,input,select{font:inherit;color:inherit}
a{color:var(--accent);text-decoration:none}
a:hover{text-decoration:underline}
:focus-visible{outline:2px solid var(--accent);outline-offset:2px}

.shell{max-width:780px;margin:0 auto;padding:24px 18px 56px}

/* Top bar */
.topbar{display:flex;align-items:center;justify-content:space-between;gap:14px;margin-bottom:20px;flex-wrap:wrap}
.brand{display:flex;align-items:center;gap:12px}
.logo{
  width:38px;height:38px;border-radius:11px;flex:none;
  background:linear-gradient(135deg,var(--accent-2),var(--accent));
  display:grid;place-items:center;
  box-shadow:0 6px 20px rgba(124,156,255,.28);
}
.logo svg{width:20px;height:20px;color:#0b0d12}
.brand-txt h1{margin:0;font-size:17px;font-weight:700;letter-spacing:-.2px;line-height:1.2}
.brand-txt p{margin:2px 0 0;font-size:12px;color:var(--muted)}
.top-right{display:flex;align-items:center;gap:10px}
.conn-pill{
  display:inline-flex;align-items:center;gap:7px;
  padding:6px 11px;border-radius:999px;
  background:var(--surface);border:1px solid var(--border);
  font-size:12px;color:var(--sub);font-variant-numeric:tabular-nums;
}
.dot{width:7px;height:7px;border-radius:50%;background:var(--green);box-shadow:0 0 8px var(--green)}
.dot.off{background:var(--red);box-shadow:none}
.lang-seg{
  display:inline-flex;background:var(--surface);border:1px solid var(--border);
  border-radius:999px;padding:3px;gap:2px;
}
.lang-seg button{
  border:none;background:transparent;color:var(--muted);
  font-size:12px;font-weight:600;padding:4px 10px;border-radius:999px;
  cursor:pointer;transition:background .15s,color .15s;
}
.lang-seg button.on{background:var(--elev2);color:var(--text)}

/* Overview status strip */
.status-bar{
  display:grid;grid-template-columns:repeat(3,1fr);gap:10px;
  margin-bottom:20px;
}
@media(max-width:620px){.status-bar{grid-template-columns:1fr}}
.st-tile{
  display:flex;align-items:center;gap:11px;
  background:var(--surface);border:1px solid var(--border);
  border-radius:13px;padding:11px 14px;
}
.st-ico{
  width:34px;height:34px;border-radius:10px;flex:none;
  display:grid;place-items:center;background:var(--elev);color:var(--sub);
}
.st-ico.ok{background:var(--green-bg);color:var(--green)}
.st-ico.warn{background:var(--amber-bg);color:var(--amber)}
.st-ico svg{width:17px;height:17px}
.st-meta{min-width:0}
.st-k{font-size:11px;color:var(--muted);text-transform:uppercase;letter-spacing:.6px}
.st-v{font-size:13px;font-weight:600;color:var(--text);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}

/* Stepper */
.stepper{
  display:grid;grid-template-columns:repeat(4,1fr);gap:8px;
  background:var(--surface);border:1px solid var(--border);
  border-radius:var(--radius);padding:6px;margin-bottom:18px;
}
@media(max-width:620px){.stepper{grid-template-columns:repeat(2,1fr)}}
.step-btn{
  display:flex;align-items:center;gap:9px;width:100%;
  border:1px solid transparent;background:transparent;
  padding:9px 11px;border-radius:11px;cursor:pointer;text-align:left;
  transition:background .15s,border-color .15s,color .15s;
}
.step-btn:hover{background:rgba(255,255,255,.03)}
.step-btn.active{background:var(--elev);border-color:var(--border-hi)}
.step-num{
  width:24px;height:24px;border-radius:50%;flex:none;
  display:grid;place-items:center;font-size:12px;font-weight:700;
  background:var(--elev2);color:var(--sub);transition:all .15s;
}
.step-btn.active .step-num{background:var(--accent);color:#0b0d12}
.step-btn.done .step-num{background:var(--green-bg);color:var(--green)}
.step-btn.active.done .step-num{background:var(--green);color:#0b0d12}
.step-lbl{min-width:0}
.step-lbl b{display:block;font-size:13px;font-weight:600;color:var(--sub);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.step-btn.active .step-lbl b{color:var(--text)}
.step-lbl span{display:block;font-size:11px;color:var(--muted);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}

/* Main panel */
.panel{
  background:var(--surface);border:1px solid var(--border);
  border-radius:var(--radius);padding:24px;
  box-shadow:0 16px 40px rgba(0,0,0,.35);
}
@media(max-width:560px){.panel{padding:18px}}
.step-pane{display:none}
.step-pane.active{display:block;animation:fade .18s ease}
@keyframes fade{from{opacity:0;transform:translateY(4px)}to{opacity:1;transform:none}}
@media(prefers-reduced-motion:reduce){.step-pane.active{animation:none}}

.pane-head{margin-bottom:20px}
.pane-kicker{font-size:11px;font-weight:700;letter-spacing:.9px;text-transform:uppercase;color:var(--accent);margin-bottom:4px}
.pane-head h2{margin:0;font-size:20px;font-weight:700;letter-spacing:-.25px}
.pane-head p{margin:5px 0 0;color:var(--sub);font-size:13.5px}

/* Forms */
.field{margin-bottom:16px}
.field:last-child{margin-bottom:0}
.field > label{display:block;font-size:12.5px;font-weight:600;color:var(--sub);margin-bottom:6px}
.input,select.input{
  width:100%;background:var(--bg);border:1px solid var(--border);
  color:var(--text);border-radius:var(--r-sm);padding:10px 12px;
  outline:none;transition:border-color .15s,box-shadow .15s;
}
.input:hover,select.input:hover{border-color:var(--border-hi)}
.input:focus,select.input:focus{border-color:var(--accent);box-shadow:0 0 0 3px rgba(124,156,255,.16)}
.input::placeholder{color:var(--muted)}
.grid2{display:grid;grid-template-columns:1fr 1fr;gap:12px}
.riot-row{display:grid;grid-template-columns:104px 1fr 120px;gap:10px}
@media(max-width:560px){.grid2,.riot-row{grid-template-columns:1fr}}
.tag-wrap{position:relative}
.tag-wrap::before{
  content:"#";position:absolute;left:12px;top:50%;transform:translateY(-50%);
  color:var(--muted);font-weight:700;pointer-events:none;
}
.tag-wrap .input{padding-left:24px}

.hint{font-size:12px;color:var(--muted);margin:6px 0 0;line-height:1.45}

/* Banner / status chip */
.banner{
  display:block;
  padding:11px 13px;border-radius:var(--r-sm);
  background:var(--elev);border:1px solid var(--border);
  font-size:13px;color:var(--sub);margin-top:10px;
}
.banner.ok{background:var(--green-bg);border-color:rgba(52,211,153,.28);color:var(--green)}
.banner.warn{background:var(--amber-bg);border-color:rgba(251,191,36,.28);color:var(--amber)}
.banner.err{background:var(--red-bg);border-color:rgba(248,113,113,.3);color:var(--red)}
.banner b{font-weight:600}

/* Toggle switch row */
.toggle-row{
  display:flex;align-items:center;justify-content:space-between;gap:16px;
  padding:13px 14px;border-radius:12px;
  background:var(--elev);border:1px solid var(--border);
  margin-bottom:10px;
}
.toggle-row:last-child{margin-bottom:0}
.toggle-txt b{display:block;font-size:13.5px;font-weight:600;color:var(--text)}
.toggle-txt span{display:block;font-size:12px;color:var(--sub);margin-top:2px}
.switch{
  position:relative;flex:none;width:44px;height:24px;
  appearance:none;-webkit-appearance:none;
  background:var(--elev2);border:1px solid var(--border-hi);
  border-radius:999px;cursor:pointer;transition:background .18s,border-color .18s;
}
.switch::after{
  content:"";position:absolute;top:2px;left:2px;width:18px;height:18px;
  border-radius:50%;background:#cbd5e1;transition:transform .18s,background .18s;
}
.switch:checked{background:var(--accent);border-color:var(--accent)}
.switch:checked::after{transform:translateX(20px);background:#0b0d12}

/* Range slider */
.slider-box{
  padding:14px 16px;border-radius:12px;
  background:var(--elev);border:1px solid var(--border);margin-bottom:12px;
}
.slider-top{display:flex;align-items:center;justify-content:space-between;margin-bottom:10px}
.slider-top b{font-size:13.5px;font-weight:600}
.slider-val{
  font-size:13px;font-weight:700;color:var(--accent);
  font-variant-numeric:tabular-nums;background:rgba(124,156,255,.12);
  padding:2px 9px;border-radius:999px;
}
input[type=range]{
  width:100%;height:6px;accent-color:var(--accent);cursor:pointer;
}

/* Terminal command */
.cmd-box{
  display:flex;align-items:stretch;gap:8px;
  background:var(--bg);border:1px solid var(--border);
  border-radius:12px;padding:6px 6px 6px 14px;margin-bottom:14px;
}
.cmd-box code{
  flex:1;align-self:center;font-family:ui-monospace,"Cascadia Code",Consolas,monospace;
  font-size:12.5px;color:var(--green);word-break:break-all;line-height:1.45;
}
@media(max-width:520px){.cmd-box{flex-direction:column;padding:12px}}

/* Mini steps list */
.guide-steps{list-style:none;margin:0;padding:0;counter-reset:gs}
.guide-steps li{
  counter-increment:gs;display:flex;gap:11px;align-items:flex-start;
  padding:7px 0;color:var(--sub);font-size:13px;line-height:1.5;
}
.guide-steps li::before{
  content:counter(gs);flex:none;width:22px;height:22px;border-radius:50%;
  background:var(--elev2);color:var(--accent);font-size:11.5px;font-weight:700;
  display:grid;place-items:center;margin-top:1px;
}
.guide-steps code{
  background:var(--bg);border:1px solid var(--border);
  padding:1px 6px;border-radius:6px;font-size:12px;color:var(--text);
}

/* Collapsible details */
details.fold{
  margin-top:12px;background:var(--elev);border:1px solid var(--border);
  border-radius:12px;padding:2px 14px;
}
details.fold summary{
  cursor:pointer;padding:10px 0;font-size:13px;font-weight:600;color:var(--sub);
  list-style:none;display:flex;align-items:center;justify-content:space-between;
}
details.fold summary::-webkit-details-marker{display:none}
details.fold summary::after{content:"+";font-size:16px;color:var(--muted);transition:transform .15s}
details.fold[open] summary::after{content:"\2212"}
details.fold .fold-body{padding:2px 0 14px}

/* Connected PCs */
.pc-list{display:flex;flex-direction:column;gap:8px;margin-top:8px}
.pc-item{
  display:flex;align-items:center;justify-content:space-between;gap:12px;
  padding:10px 14px;border-radius:11px;background:var(--elev);border:1px solid var(--border);
}
.pc-name{display:flex;align-items:center;gap:9px;font-weight:600;font-size:13.5px}
.pc-name svg{width:16px;height:16px;color:var(--green)}

/* Theme swatches */
.theme-grid{display:grid;grid-template-columns:repeat(5,1fr);gap:8px;margin-bottom:10px}
@media(max-width:600px){.theme-grid{grid-template-columns:repeat(2,1fr)}}
.th-btn{
  display:flex;flex-direction:column;gap:7px;padding:10px 10px;border-radius:11px;
  background:var(--elev);border:1px solid var(--border);cursor:pointer;text-align:left;
  transition:border-color .15s,background .15s,box-shadow .15s;
}
.th-btn:hover{border-color:var(--border-hi)}
.th-btn.on{border-color:var(--accent);box-shadow:0 0 0 2px rgba(124,156,255,.22);background:var(--elev2)}
.th-dots{display:flex;gap:5px;align-items:center}
.th-dots i{width:13px;height:13px;border-radius:50%;display:block;border:1px solid rgba(255,255,255,.16)}
.th-btn b{font-size:12px;font-weight:600;color:var(--text);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}

/* Custom palette editor */
.custom-pal{
  display:none;background:var(--elev);border:1px solid var(--border);
  border-radius:12px;padding:12px 14px;margin-bottom:14px;
}
.custom-pal.show{display:block;animation:fade .18s ease}
.night-br{display:none;margin-top:8px}
.night-br.show{display:block;animation:fade .18s ease}
.tk-grid{display:grid;grid-template-columns:repeat(4,1fr);gap:8px}
@media(max-width:600px){.tk-grid{grid-template-columns:repeat(2,1fr)}}
.mac-grid{display:grid;grid-template-columns:repeat(2,1fr);gap:10px}
@media(max-width:620px){.mac-grid{grid-template-columns:1fr}}
.mac-card{background:var(--bg);border:1px solid var(--border);border-radius:10px;padding:10px;display:flex;flex-direction:column;gap:7px}
.mac-row{display:flex;gap:6px;align-items:center}
.mac-row .input,.mac-row select{padding:7px 9px;font-size:12.5px}
.mac-foot{display:flex;align-items:center;justify-content:space-between;gap:8px;padding-top:2px;font-size:11.5px;color:var(--sub)}
.mac-foot label{display:flex;align-items:center;gap:5px;margin:0;cursor:pointer;font-size:11.5px;color:var(--sub);font-weight:500}
.mac-ico-act{display:flex;gap:5px;align-items:center}
.mini-btn{padding:4px 8px;border-radius:7px;border:1px solid var(--border);background:var(--elev);color:var(--sub);font-size:11px;font-weight:600;cursor:pointer}
.mini-btn:hover{border-color:var(--border-hi);color:var(--text)}
.mini-btn.on{border-color:var(--accent);color:var(--accent)}
.ota-bar{height:8px;background:var(--bg);border-radius:99px;overflow:hidden;border:1px solid var(--border);margin:10px 0 6px;display:none}
.ota-bar.show{display:block}
.ota-fill{height:100%;width:0%;background:linear-gradient(90deg,var(--accent),var(--accent2));transition:width .15s}
.cp-grid{display:grid;grid-template-columns:repeat(5,1fr);gap:8px}
@media(max-width:600px){.cp-grid{grid-template-columns:repeat(2,1fr)}}
.cp-item{
  display:flex;align-items:center;gap:8px;padding:6px 8px;border-radius:9px;
  background:var(--bg);border:1px solid var(--border);cursor:pointer;
}
.cp-item:hover{border-color:var(--border-hi)}
.cp-item input[type=color]{
  width:26px;height:26px;padding:0;border:none;background:transparent;cursor:pointer;flex:none;
}
.cp-item input[type=color]::-webkit-color-swatch-wrapper{padding:0}
.cp-item input[type=color]::-webkit-color-swatch{border:1px solid rgba(255,255,255,.2);border-radius:6px}
.cp-meta{min-width:0}
.cp-meta b{display:block;font-size:11px;font-weight:600;color:var(--text);line-height:1.2;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.cp-meta span{display:block;font-family:ui-monospace,Consolas,monospace;font-size:10.5px;color:var(--muted);text-transform:uppercase}

/* Screen rotation selector */
.rot-grid{display:grid;grid-template-columns:repeat(4,1fr);gap:8px;margin-bottom:14px}
@media(max-width:560px){.rot-grid{grid-template-columns:repeat(2,1fr)}}
.rot-btn{
  display:flex;align-items:center;gap:9px;padding:10px 11px;border-radius:11px;
  background:var(--elev);border:1px solid var(--border);cursor:pointer;text-align:left;
  transition:border-color .15s,background .15s,box-shadow .15s;
}
.rot-btn:hover{border-color:var(--border-hi)}
.rot-btn.on{border-color:var(--accent);box-shadow:0 0 0 2px rgba(124,156,255,.22);background:var(--elev2)}
.rot-ico{width:24px;height:24px;flex:none;display:grid;place-items:center;color:var(--sub)}
.rot-btn.on .rot-ico{color:var(--accent)}
.rot-btn b{display:block;font-size:13px;font-weight:700;color:var(--text);line-height:1.2}
.rot-btn span{display:block;font-size:11px;color:var(--muted);line-height:1.25;margin-top:1px}

/* Screen order & visibility manager */
.scr-list{display:flex;flex-direction:column;gap:7px;margin-bottom:6px}
.scr-row{
  display:flex;align-items:center;gap:10px;
  padding:9px 12px;border-radius:11px;
  background:var(--elev);border:1px solid var(--border);
  transition:opacity .15s,border-color .15s;
}
.scr-row.off{opacity:.52}
.scr-dot{width:9px;height:9px;border-radius:50%;flex:none}
.scr-info{flex:1;min-width:0}
.scr-info b{display:block;font-size:13px;font-weight:600;color:var(--text);line-height:1.2}
.scr-info span{display:block;font-size:11.5px;color:var(--sub);line-height:1.25;margin-top:1px}
.scr-ord{display:flex;gap:4px;flex:none}
.ord-btn{
  width:26px;height:26px;border-radius:7px;border:1px solid var(--border);
  background:var(--bg);color:var(--sub);display:grid;place-items:center;
  cursor:pointer;padding:0;transition:background .15s,color .15s,border-color .15s;
}
.ord-btn:hover:not(:disabled){background:var(--elev2);border-color:var(--border-hi);color:var(--text)}
.ord-btn:disabled{opacity:.28;cursor:default}

/* Action cards on Display step */
.util-grid{display:grid;grid-template-columns:repeat(3,1fr);gap:10px;margin-top:18px}
@media(max-width:600px){.util-grid{grid-template-columns:1fr}}
.util-btn{
  display:flex;flex-direction:column;align-items:flex-start;gap:4px;
  padding:13px 14px;border-radius:12px;cursor:pointer;text-align:left;
  background:var(--elev);border:1px solid var(--border);transition:border-color .15s,background .15s;
}
.util-btn:hover{border-color:var(--border-hi);background:var(--elev2)}
.util-btn b{font-size:13px;font-weight:600;color:var(--text)}
.util-btn span{font-size:11.5px;color:var(--muted);line-height:1.35}
.util-btn.danger-card{border-color:rgba(248,113,113,.22)}
.util-btn.danger-card b{color:var(--red)}
.util-btn.danger-card:hover{background:var(--red-bg);border-color:rgba(248,113,113,.45)}

/* Buttons & footer bar */
.btn{
  display:inline-flex;align-items:center;justify-content:center;gap:7px;
  border:1px solid transparent;border-radius:var(--r-sm);
  padding:10px 16px;font-size:13.5px;font-weight:600;cursor:pointer;
  transition:filter .15s,background .15s,transform .08s,border-color .15s;
  white-space:nowrap;
}
.btn:active{transform:scale(.98)}
.btn-primary{
  background:linear-gradient(135deg,var(--accent),var(--accent-2));
  color:#0b0d12;box-shadow:0 4px 16px rgba(124,156,255,.22);
}
.btn-primary:hover{filter:brightness(1.08)}
.btn-ghost{background:var(--elev);border-color:var(--border);color:var(--text)}
.btn-ghost:hover{background:var(--elev2);border-color:var(--border-hi)}
.btn-danger{background:var(--red-bg);border-color:rgba(248,113,113,.3);color:var(--red)}
.btn-danger:hover{background:rgba(248,113,113,.22)}
.btn-sm{padding:6px 11px;font-size:12px}

.pane-foot{
  display:flex;align-items:center;justify-content:space-between;gap:10px;
  margin-top:24px;padding-top:18px;border-top:1px solid var(--border);flex-wrap:wrap;
}
.pane-foot-r{display:flex;align-items:center;gap:8px;margin-left:auto}

.footer{
  display:flex;align-items:center;justify-content:space-between;gap:12px;
  margin-top:18px;padding:0 4px;font-size:12px;color:var(--muted);flex-wrap:wrap;
}

/* Native confirmation dialog */
dialog{
  background:var(--surface);color:var(--text);
  border:1px solid var(--border-hi);border-radius:var(--radius);
  padding:22px;max-width:400px;width:calc(100% - 32px);
  box-shadow:0 24px 64px rgba(0,0,0,.6);
}
dialog::backdrop{background:rgba(5,7,11,.72);backdrop-filter:blur(4px)}
dialog h3{margin:0 0 8px;font-size:17px}
dialog p{margin:0 0 18px;color:var(--sub);font-size:13.5px;line-height:1.5}
.dlg-actions{display:flex;justify-content:flex-end;gap:8px}

/* Toast */
.toast{
  position:fixed;left:50%;bottom:24px;z-index:50;
  transform:translateX(-50%) translateY(72px);opacity:0;
  background:var(--elev2);color:var(--text);border:1px solid var(--border-hi);
  padding:10px 16px;border-radius:12px;font-size:13px;font-weight:600;
  box-shadow:0 12px 32px rgba(0,0,0,.45);
  transition:transform .22s ease,opacity .22s ease;pointer-events:none;
}
.toast.show{transform:translateX(-50%) translateY(0);opacity:1}
.toast.ok{border-color:rgba(52,211,153,.4);color:var(--green)}
.toast.err{border-color:rgba(248,113,113,.45);color:var(--red)}
</style>
</head>
<body>
<div class="shell">
  <header class="topbar">
    <div class="brand">
      <div class="logo" aria-hidden="true">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">
          <rect x="2" y="3" width="20" height="14" rx="3"/><path d="M8 21h8M12 17v4"/>
        </svg>
      </div>
      <div class="brand-txt">
        <h1>CYD Desktop Hub</h1>
        <p data-i="subtitle"></p>
      </div>
    </div>
    <div class="top-right">
      <div class="lang-seg" id="langsw" role="group" aria-label="Language">
        <button type="button" data-l="en">EN</button>
        <button type="button" data-l="uk">UA</button>
      </div>
      <div class="conn-pill" id="connPill"><span class="dot" id="connDot"></span><span id="hdr">...</span></div>
    </div>
  </header>

  <section class="status-bar" aria-label="Device status">
    <div class="st-tile">
      <div class="st-ico ok" id="icoWifi">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"><path d="M5 12.55a11 11 0 0 1 14.08 0M8.53 16.11a6 6 0 0 1 6.95 0M12 20h.01"/></svg>
      </div>
      <div class="st-meta">
        <div class="st-k" data-i="st_wifi"></div>
        <div class="st-v" id="s_wifi">--</div>
      </div>
    </div>
    <div class="st-tile">
      <div class="st-ico" id="icoPc">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="3" width="20" height="14" rx="2"/><path d="M8 21h8M12 17v4"/></svg>
      </div>
      <div class="st-meta">
        <div class="st-k" data-i="st_pc"></div>
        <div class="st-v" id="s_pc">--</div>
      </div>
    </div>
    <div class="st-tile">
      <div class="st-ico" id="icoVal">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polygon points="12 2 15.09 8.26 22 9.27 17 14.14 18.18 21.02 12 17.77 5.82 21.02 7 14.14 2 9.27 8.91 8.26 12 2"/></svg>
      </div>
      <div class="st-meta">
        <div class="st-k">Valorant</div>
        <div class="st-v" id="s_val">--</div>
      </div>
    </div>
  </section>
  <div class="banner warn" id="crashBox" style="display:none;align-items:center;gap:10px"><span id="crashTxt" style="flex:1;word-break:break-all"></span><button class="btn btn-ghost btn-sm" id="crashClr" type="button"></button></div>

  <nav class="stepper" role="tablist" id="stepper">
    <button type="button" class="step-btn active" role="tab" data-step="0" aria-selected="true">
      <span class="step-num">1</span>
      <span class="step-lbl"><b data-i="s1_tab"></b><span id="sub_0"></span></span>
    </button>
    <button type="button" class="step-btn" role="tab" data-step="1" aria-selected="false">
      <span class="step-num">2</span>
      <span class="step-lbl"><b data-i="s2_tab"></b><span id="sub_1"></span></span>
    </button>
    <button type="button" class="step-btn" role="tab" data-step="2" aria-selected="false">
      <span class="step-num">3</span>
      <span class="step-lbl"><b data-i="s3_tab"></b><span id="sub_2"></span></span>
    </button>
    <button type="button" class="step-btn" role="tab" data-step="3" aria-selected="false">
      <span class="step-num">4</span>
      <span class="step-lbl"><b data-i="s4_tab"></b><span id="sub_3"></span></span>
    </button>
  </nav>

  <main class="panel">
    <!-- STEP 1: LOCATION & TIME -->
    <section class="step-pane active" data-pane="0">
      <div class="pane-head">
        <div class="pane-kicker" data-i="s1_kicker"></div>
        <h2 data-i="s1_title"></h2>
        <p data-i="s1_desc"></p>
      </div>

      <div class="field">
        <label for="preset" data-i="preset"></label>
        <select class="input" id="preset"><option value="" data-i="choose"></option></select>
      </div>

      <div class="field">
        <label for="city" data-i="cityname"></label>
        <input class="input" id="city" maxlength="31" autocomplete="address-level2">
        <p class="hint" data-i="weather_note"></p>
      </div>

      <details class="fold" id="locAdv">
        <summary data-i="loc_adv"></summary>
        <div class="fold-body">
          <div class="grid2 field">
            <div><label for="lat" data-i="lat"></label><input class="input" id="lat" type="number" step="0.0001"></div>
            <div><label for="lon" data-i="lon"></label><input class="input" id="lon" type="number" step="0.0001"></div>
          </div>
          <div class="field">
            <label for="tz" data-i="tz"></label>
            <input class="input" id="tz" maxlength="47">
            <p class="hint" data-i="tz_note"></p>
          </div>
        </div>
      </details>

      <div class="pane-foot">
        <span></span>
        <div class="pane-foot-r">
          <button type="button" class="btn btn-primary" id="save1" data-i="save_next"></button>
        </div>
      </div>
    </section>

    <!-- STEP 2: CONNECT PC -->
    <section class="step-pane" data-pane="1">
      <div class="pane-head">
        <div class="pane-kicker" data-i="s2_kicker"></div>
        <h2 data-i="s2_title"></h2>
        <p data-i="s2_desc"></p>
      </div>

      <div class="field">
        <label data-i="install_title"></label>
        <div class="cmd-box">
          <code id="installcmd">&hellip;</code>
          <button type="button" class="btn btn-primary btn-sm" id="copycmd" data-i="copy"></button>
        </div>
        <ol class="guide-steps">
          <li><span data-ih="pc_s1"></span></li>
          <li><span data-ih="pc_s2"></span></li>
          <li><span data-ih="pc_s3"></span></li>
        </ol>
      </div>

      <div class="field" style="margin-top:20px">
        <label data-i="paired_title"></label>
        <div id="paired" class="pc-list"></div>
      </div>

      <details class="fold">
        <summary data-i="pc_more"></summary>
        <div class="fold-body">
          <p class="hint" style="margin-top:0"><span data-i="manual"></span> <a id="dl" href="#" target="_blank" rel="noopener" data-i="manual_link"></a>.</p>
          <p class="hint" data-ih="uninstall_note"></p>
          <p class="hint" data-i="cpu_note"></p>
        </div>
      </details>

      <div class="pane-foot">
        <button type="button" class="btn btn-ghost" data-go="0" data-i="back"></button>
        <div class="pane-foot-r">
          <button type="button" class="btn btn-primary" data-go="2" data-i="next"></button>
        </div>
      </div>
    </section>

    <!-- STEP 3: VALORANT -->
    <section class="step-pane" data-pane="2">
      <div class="pane-head">
        <div class="pane-kicker" data-i="s3_kicker"></div>
        <h2 data-i="s3_title"></h2>
        <p data-i="s3_desc"></p>
      </div>

      <div class="riot-row field">
        <div>
          <label for="region" data-i="region"></label>
          <select class="input" id="region">
            <option value="eu">EU</option><option value="na">NA</option><option value="ap">AP</option>
            <option value="kr">KR</option><option value="latam">LATAM</option><option value="br">BR</option>
          </select>
        </div>
        <div>
          <label for="rname" data-i="rname"></label>
          <input class="input" id="rname" maxlength="31" placeholder="Player">
        </div>
        <div>
          <label for="rtag" data-i="tag"></label>
          <div class="tag-wrap"><input class="input" id="rtag" maxlength="11" placeholder="EUW"></div>
        </div>
      </div>

      <div class="field">
        <label for="apikey" data-i="apikey_lbl"></label>
        <input class="input" id="apikey" type="password" maxlength="79" autocomplete="off" spellcheck="false">
        <div class="banner" id="keystat">&hellip;</div>
        <details class="fold" id="keyguide">
          <summary data-i="guide_title"></summary>
          <div class="fold-body">
            <ol class="guide-steps">
              <li><span data-ih="guide1"></span></li>
              <li><span data-ih="guide2"></span></li>
              <li><span data-ih="guide3"></span></li>
              <li><span data-ih="guide4"></span></li>
            </ol>
          </div>
        </details>
      </div>

      <div class="field" style="margin-top:18px">
        <div class="toggle-row">
          <div class="toggle-txt">
            <b data-i="autoswitch"></b>
            <span data-i="autoswitch_desc"></span>
          </div>
          <input class="switch" id="autoswitch" type="checkbox" role="switch">
        </div>
        <div class="toggle-row">
          <div class="toggle-txt">
            <b data-i="enemy"></b>
            <span data-i="enemy_desc"></span>
          </div>
          <input class="switch" id="enemystats" type="checkbox" role="switch">
        </div>
      </div>

      <div class="banner err" id="valerrBox" style="display:none"></div>

      <div class="pane-foot">
        <button type="button" class="btn btn-ghost" data-go="1" data-i="back"></button>
        <div class="pane-foot-r">
          <button type="button" class="btn btn-primary" id="save3" data-i="save_next"></button>
        </div>
      </div>
    </section>

    <!-- STEP 4: DISPLAY & DEVICE -->
    <section class="step-pane" data-pane="3">
      <div class="pane-head">
        <div class="pane-kicker" data-i="s4_kicker"></div>
        <h2 data-i="s4_title"></h2>
        <p data-i="s4_desc"></p>
      </div>

      <div class="field">
        <label data-i="theme_lbl"></label>
        <div class="theme-grid" id="themeGrid" role="radiogroup">
          <button type="button" class="th-btn" data-th="0"><span class="th-dots"><i style="background:#1e1e2e"></i><i style="background:#89b4fa"></i><i style="background:#cba6f7"></i></span><b>Catppuccin</b></button>
          <button type="button" class="th-btn" data-th="1"><span class="th-dots"><i style="background:#162330"></i><i style="background:#ff4655"></i><i style="background:#34e08a"></i></span><b>VALORANT</b></button>
          <button type="button" class="th-btn" data-th="2"><span class="th-dots"><i style="background:#000000"></i><i style="background:#56e1ff"></i><i style="background:#c084fc"></i></span><b>Pure Black</b></button>
          <button type="button" class="th-btn" data-th="3"><span class="th-dots"><i style="background:#2e3440"></i><i style="background:#88c0d0"></i><i style="background:#a3be8c"></i></span><b>Nord</b></button>
          <button type="button" class="th-btn" data-th="4"><span class="th-dots"><i id="cd0" style="background:#11111b"></i><i id="cd1" style="background:#89b4fa"></i><i id="cd2" style="background:#f38ba8"></i></span><b data-i="theme_custom"></b></button>
        </div>
        <div class="custom-pal" id="customPal">
          <div class="cp-grid">
            <label class="cp-item"><input type="color" id="cp0" value="#11111b"><span class="cp-meta"><b data-i="cp_bg"></b><span id="cph0">#11111b</span></span></label>
            <label class="cp-item"><input type="color" id="cp1" value="#1e1e2e"><span class="cp-meta"><b data-i="cp_card"></b><span id="cph1">#1e1e2e</span></span></label>
            <label class="cp-item"><input type="color" id="cp2" value="#cdd6f4"><span class="cp-meta"><b data-i="cp_text"></b><span id="cph2">#cdd6f4</span></span></label>
            <label class="cp-item"><input type="color" id="cp3" value="#89b4fa"><span class="cp-meta"><b data-i="cp_acc1"></b><span id="cph3">#89b4fa</span></span></label>
            <label class="cp-item"><input type="color" id="cp4" value="#f38ba8"><span class="cp-meta"><b data-i="cp_acc2"></b><span id="cph4">#f38ba8</span></span></label>
          </div>
          <p class="hint" data-i="cp_hint"></p>
        </div>
      </div>

      <div class="field">
        <label data-i="rot_lbl"></label>
        <div class="rot-grid" id="rotGrid" role="radiogroup">
          <button type="button" class="rot-btn" data-rot="0">
            <span class="rot-ico" aria-hidden="true"><svg width="22" height="16" viewBox="0 0 22 16" fill="none" stroke="currentColor" stroke-width="1.6"><rect x="1" y="1" width="20" height="14" rx="2.5"/><path d="M5 12h12" stroke-opacity=".5"/></svg></span>
            <div><b>0&deg;</b><span data-i="rot_land"></span></div>
          </button>
          <button type="button" class="rot-btn" data-rot="1">
            <span class="rot-ico" aria-hidden="true"><svg width="16" height="22" viewBox="0 0 16 22" fill="none" stroke="currentColor" stroke-width="1.6"><rect x="1" y="1" width="14" height="20" rx="2.5"/><path d="M4 17h8" stroke-opacity=".5"/></svg></span>
            <div><b>90&deg;</b><span data-i="rot_port"></span></div>
          </button>
          <button type="button" class="rot-btn" data-rot="2">
            <span class="rot-ico" aria-hidden="true"><svg width="22" height="16" viewBox="0 0 22 16" fill="none" stroke="currentColor" stroke-width="1.6"><rect x="1" y="1" width="20" height="14" rx="2.5"/><path d="M5 4h12" stroke-opacity=".5"/></svg></span>
            <div><b>180&deg;</b><span data-i="rot_land"></span></div>
          </button>
          <button type="button" class="rot-btn" data-rot="3">
            <span class="rot-ico" aria-hidden="true"><svg width="16" height="22" viewBox="0 0 16 22" fill="none" stroke="currentColor" stroke-width="1.6"><rect x="1" y="1" width="14" height="20" rx="2.5"/><path d="M4 5h8" stroke-opacity=".5"/></svg></span>
            <div><b>270&deg;</b><span data-i="rot_port"></span></div>
          </button>
        </div>
        <p class="hint" data-i="rot_hint"></p>
      </div>

      <div class="field">
        <label data-i="scr_lbl"></label>
        <div class="scr-list" id="scrList"></div>
        <p class="hint" data-i="scr_hint"></p>
      </div>

      <details class="fold" style="margin-bottom:12px">
        <summary data-i="tk_fold"></summary>
        <div class="fold-body">
          <datalist id="tkList"></datalist>
          <div class="tk-grid" id="tkGrid"></div>
          <p class="hint" data-i="tk_hint" style="margin-top:8px"></p>
        </div>
      </details>

      <details class="fold" style="margin-bottom:14px">
        <summary data-i="mac_fold"></summary>
        <div class="fold-body">
          <div class="mac-grid" id="macGrid"></div>
          <p class="hint" data-i="mac_hint" style="margin-top:8px"></p>
          <div style="margin-top:10px;display:flex;justify-content:flex-end">
            <button type="button" class="btn btn-primary" id="saveMacros" data-i="mac_save"></button>
          </div>
        </div>
      </details>

      <div class="slider-box">
        <div class="slider-top">
          <b data-i="brightness"></b>
          <span class="slider-val"><span id="bval">--</span>%</span>
        </div>
        <input id="bright" type="range" min="10" max="100" step="1">
      </div>

      <div class="toggle-row">
        <div class="toggle-txt">
          <b data-i="autodim"></b>
          <span data-i="autodim_desc"></span>
        </div>
        <input class="switch" id="autodim" type="checkbox" role="switch">
      </div>
      <div class="toggle-row">
        <div class="toggle-txt">
          <b data-i="nightclk"></b>
          <span data-i="nightclk_desc"></span>
        </div>
        <input class="switch" id="nightclk" type="checkbox" role="switch">
      </div>
      <div class="slider-box night-br" id="nightBrBox">
        <div class="slider-top">
          <b data-i="night_bright"></b>
          <span class="slider-val"><span id="nbval">--</span>%</span>
        </div>
        <input id="nbright" type="range" min="1" max="50" step="1">
        <p class="hint" data-i="night_bright_hint" style="margin-top:8px"></p>
      </div>

      <div class="util-grid">
        <button type="button" class="util-btn" id="refresh">
          <b data-i="refresh"></b>
          <span data-i="refresh_desc"></span>
        </button>
        <button type="button" class="util-btn" id="tcal">
          <b data-i="tcal"></b>
          <span data-i="tcal_desc"></span>
        </button>
        <button type="button" class="util-btn danger-card" id="wifireset">
          <b data-i="wifireset"></b>
          <span data-i="wifireset_desc"></span>
        </button>
      </div>

      <details class="fold" style="margin-top:14px">
        <summary data-i="ota_fold"></summary>
        <div class="fold-body">
          <p class="hint" data-i="ota_hint" style="margin-bottom:10px"></p>
          <div style="display:flex;gap:8px;align-items:center;flex-wrap:wrap">
            <input type="file" id="otaFile" accept=".bin" class="input" style="flex:1;min-width:180px;padding:7px 10px">
            <button type="button" class="btn btn-primary" id="otaBtn" data-i="ota_btn"></button>
          </div>
          <div class="ota-bar" id="otaBar"><div class="ota-fill" id="otaFill"></div></div>
          <p class="hint" id="otaMsg" style="margin-top:6px"></p>
        </div>
      </details>

      <div class="pane-foot">
        <button type="button" class="btn btn-ghost" data-go="2" data-i="back"></button>
        <div class="pane-foot-r">
          <button type="button" class="btn btn-primary" id="save4" data-i="save"></button>
        </div>
      </div>
    </section>
  </main>

  <footer class="footer">
    <span>CYD Desktop Hub &middot; <span id="fw"></span></span>
    <span id="upTxt"></span>
  </footer>
</div>

<dialog id="resetDlg">
  <h3 data-i="dlg_reset_t"></h3>
  <p data-i="dlg_reset_p"></p>
  <div class="dlg-actions">
    <button type="button" class="btn btn-ghost" id="dlgCancel" data-i="cancel"></button>
    <button type="button" class="btn btn-danger" id="dlgConfirm" data-i="wifireset"></button>
  </div>
</dialog>

<div class="toast" id="toast" role="status" aria-live="polite"></div>

<script>
const L={
en:{
  subtitle:"Desktop companion settings",
  st_wifi:"Wi-Fi",st_pc:"PC App",
  sig_exc:"Excellent",sig_good:"Good",sig_fair:"Fair",sig_weak:"Weak",
  pc_on:"Connected",pc_off:"Not connected",
  val_on:"Configured",val_off:"Not set up",
  s1_tab:"Location",s2_tab:"PC App",s3_tab:"Valorant",s4_tab:"Display",
  s1_kicker:"Step 1 of 4",s1_title:"Weather & local time",s1_desc:"Choose your city so the display shows accurate local time, weather, and daily session resets.",
  s2_kicker:"Step 2 of 4",s2_title:"Connect your Windows PC",s2_desc:"Install the lightweight companion app to stream CPU, GPU, RAM stats and live match info.",
  s3_kicker:"Step 3 of 4",s3_title:"Valorant profile",s3_desc:"Link your Riot ID to track your rank, daily session, and live match stats.",
  s4_kicker:"Step 4 of 4",s4_title:"Display & device",s4_desc:"Adjust screen brightness, touch calibration, and device settings.",
  preset:"City",choose:"— Select a city —",cityname:"Display name",
  weather_note:"Weather updates automatically every 20 minutes.",
  loc_adv:"Custom coordinates & time zone",lat:"Latitude",lon:"Longitude",tz:"Time zone",
  tz_note:"Automatically filled when choosing a city from the list.",
  install_title:"One-line Windows installer (no admin required)",copy:"Copy",copied:"Copied",
  pc_s1:'Press <b>Win + X</b> &rarr; <b>Terminal</b>, paste the command and press Enter.',
  pc_s2:'Open the app and click <b>Show code on display</b>, then enter the 4-digit code.',
  pc_s3:'Done — the app runs quietly in the system tray and starts with Windows.',
  paired_title:"Connected computers",no_pcs:"No computers connected yet.",unpair:"Disconnect",
  pc_more:"Manual download & CPU temperature info",
  manual:"Prefer a direct download?",manual_link:"Download from Releases",
  uninstall_note:'Uninstall any time via <b>Settings &rarr; Apps</b> (&ldquo;CYD Desktop Hub&rdquo;).',
  cpu_note:"GPU load and temperature work automatically. For exact CPU core temperature while playing Valorant, run LibreHardwareMonitor (Remote Web Server) or HWiNFO64 (Shared Memory).",
  region:"Region",rname:"Riot Name",tag:"Tag",apikey_lbl:"HenrikDev API Key",
  guide_title:"How to get a free API key (~2 min)",
  guide1:'Open <a href="https://api.henrikdev.xyz/dashboard/" target="_blank" rel="noopener">api.henrikdev.xyz/dashboard</a> and sign in with Discord.',
  guide2:'Create a new <b>Basic</b> API key for <b>VALORANT</b> (free &amp; instant).',
  guide3:'Copy the generated key (starts with <code>HDEV-</code>).',
  guide4:'Paste the key above and click <b>Save &amp; Continue</b>.',
  autoswitch:"Auto-switch screens in-game",
  autoswitch_desc:"Opens Valorant stats when the game launches, switches to LIVE in a match, and returns afterward.",
  enemy:"Show enemy stats in LIVE",
  enemy_desc:"Displays opponents' ranks and K/D once a match loads. Off by default.",
  brightness:"Screen brightness",
  theme_lbl:"Display theme",
  theme_custom:"Custom",
  cp_bg:"Background",cp_card:"Cards",cp_text:"Text",cp_acc1:"Accent 1",cp_acc2:"Accent 2",
  cp_hint:"Borders, muted text, and secondary shades are derived automatically for crisp readability.",
  rot_lbl:"Screen orientation",
  rot_land:"Landscape",
  rot_port:"Portrait",
  rot_hint:"Adapts the layout automatically for vertical (90\u00b0 / 270\u00b0) or horizontal (0\u00b0 / 180\u00b0) stands. Touch adjusts automatically.",
  scr_lbl:"Screens & order",
  scr_hint:"Hide screens you don't use or reorder tabs. Disabled screens stop all background polling, API requests, and PC sensors.",
  sc0_n:"Weather & Clock",sc0_d:"Local time, current weather & 3-day forecast",
  sc1_n:"PC Stats",sc1_d:"CPU, GPU, RAM, temperatures & network",
  sc2_n:"VALORANT",sc2_d:"Rank, RR progress, Act chart & daily session",
  sc3_n:"LIVE Match",sc3_d:"Optional \u00b7 uses Riot local client (off by default)",
  sc4_n:"Media Player",sc4_d:"Now playing, album art & playback controls",
  sc5_n:"Macro Pad",sc5_d:"6 customizable Stream Deck buttons for your PC",
  sc6_n:"Market Tickers",sc6_d:"Live crypto & currency rates with 7-day charts",
  sc7_n:"Bongo Cat",sc7_d:"Animated desk mascot reacting to CPU, music & taps",
  tk_fold:"Market tickers (4 slots)",
  tk_hint:"Pick a crypto (18 coins) or type any world currency pair like USD/UAH, GBP/UAH, CHF/EUR, USD/JPY.",
  mac_fold:"Macro Pad buttons (6 slots)",
  mac_hint:"Pick a preset, enable Toggle for ON/OFF & slash indicators (real Windows sync for Mic/Audio Mute & Play), or upload a custom PNG/JPG icon.",
  mac_save:"Save buttons",
  mac_tog:"Toggle",
  mac_ico_up:"Icon",
  mac_ico_ok:"Custom icon",
  mac_ico_clr:"Clear",
  t_badtk:"Use a listed crypto (BTC, ETH...) or a pair like USD/UAH",
  ota_fold:"Firmware update over Wi-Fi (OTA)",
  ota_hint:"Upload a cyd-desktop-hub-*-update.bin file from GitHub Releases to update wirelessly.",
  ota_btn:"Upload & Update",
  ota_pick:"Choose a .bin firmware file first",
  ota_up:"Uploading firmware... ",
  ota_ok:"Update complete! Rebooting display...",
  ota_err:"Update failed: ",
  t_minscr:"Keep at least one screen enabled",
  autodim:"Auto-dim in low light",
  autodim_desc:"Automatically lowers display brightness at night using the built-in light sensor.",
  nightclk:"Night clock in the dark",
  nightclk_desc:"Switches to a minimal pure-black clock when the room goes dark. Tap screen to wake.",
  night_bright:"Night brightness",
  night_bright_hint:"Used by Night clock and Auto-dim when the room is dark.",
  refresh:"Refresh data",refresh_desc:"Update weather and Valorant stats now",
  tcal:"Calibrate touch",tcal_desc:"Run the 4-point touch calibration on the display",
  wifireset:"Reset Wi-Fi",wifireset_desc:"Clear saved network and restart in setup mode",
  dlg_reset_t:"Reset Wi-Fi settings?",
  dlg_reset_p:"The device will forget the current Wi-Fi network and reboot into setup mode (CYD-Desktop-Setup).",
  cancel:"Cancel",back:"Back",next:"Continue",save:"Save changes",save_next:"Save & Continue",
  k_bad:"Key contains invalid characters — check for spaces or quotes.",
  k_unsaved:"New key entered — click Save to apply.",
  k_saved:"API key saved (<b>{m}</b>). Leave blank to keep it.",
  k_none:"API key required to load Valorant rank and match stats.",
  ph_keep:"Saved — leave blank to keep current key",
  t_badkey:"Invalid API key format",t_coords:"Please check coordinates",t_saved:"Settings saved",
  t_err:"Could not save settings",t_refresh:"Refreshing weather & Valorant…",
  t_tcal:"Follow the targets on the display",t_reboot:"Rebooting into setup mode…",
  t_unpaired:"Computer disconnected",t_lang:"Language updated",
  offline:"Offline",lasterr:"Valorant: ",crash:"Unexpected restarts: {n}. Last: ",crash_clear:"Clear",drops:"link drops since boot: {n}",up:"Uptime ",d:"d",h:"h",m:"m",
  sub_ready:"Ready",sub_setup:"Set up",sub_pcs:"{n} paired"
},
uk:{
  subtitle:"Налаштування настільного екрана",
  st_wifi:"Wi-Fi",st_pc:"Застосунок ПК",
  sig_exc:"Відмінний",sig_good:"Добрий",sig_fair:"Середній",sig_weak:"Слабкий",
  pc_on:"Підключено",pc_off:"Не підключено",
  val_on:"Налаштовано",val_off:"Не налаштовано",
  s1_tab:"Локація",s2_tab:"ПК",s3_tab:"Valorant",s4_tab:"Дисплей",
  s1_kicker:"Крок 1 з 4",s1_title:"Погода та місцевий час",s1_desc:"Оберіть місто для точного часу, прогнозу погоди та щоденного скидання сесії о 00:00.",
  s2_kicker:"Крок 2 з 4",s2_title:"Підключення Windows ПК",s2_desc:"Встановіть легкий застосунок для передачі телеметрії CPU, GPU, RAM та LIVE-матчу.",
  s3_kicker:"Крок 3 з 4",s3_title:"Профіль Valorant",s3_desc:"Прив'яжіть Riot ID для відображення рангу, денної сесії та статистики в матчі.",
  s4_kicker:"Крок 4 з 4",s4_title:"Дисплей і пристрій",s4_desc:"Яскравість екрана, калібрування сенсора та обслуговування пристрою.",
  preset:"Місто",choose:"— Оберіть місто —",cityname:"Назва на екрані",
  weather_note:"Погода оновлюється автоматично кожні 20 хвилин.",
  loc_adv:"Власні координати та часовий пояс",lat:"Широта",lon:"Довгота",tz:"Часовий пояс",
  tz_note:"Заповнюється автоматично при виборі міста зі списку.",
  install_title:"Встановлення однією командою (права адміна не потрібні)",copy:"Копіювати",copied:"Скопійовано",
  pc_s1:'Натисніть <b>Win + X</b> &rarr; <b>Термінал</b>, вставте команду й натисніть Enter.',
  pc_s2:'Відкрийте застосунок, натисніть <b>Показати код на екрані</b> та введіть 4 цифри.',
  pc_s3:'Готово — застосунок працює у треї та запускається разом із Windows.',
  paired_title:"Підключені комп'ютери",no_pcs:"Поки що жоден ПК не підключено.",unpair:"Відключити",
  pc_more:"Ручне завантаження та температура CPU",
  manual:"Потрібен окремий файл?",manual_link:"Завантажити з Releases",
  uninstall_note:'Видалити можна будь-коли у <b>Параметри &rarr; Програми</b> («CYD Desktop Hub»).',
  cpu_note:"Навантаження і температура GPU працюють одразу. Для точної температури CPU під час гри у Valorant запустіть LibreHardwareMonitor (Remote Web Server) або HWiNFO64 (Shared Memory).",
  region:"Регіон",rname:"Riot Name",tag:"Тег",apikey_lbl:"Ключ HenrikDev API",
  guide_title:"Як отримати безкоштовний ключ (~2 хв)",
  guide1:'Відкрийте <a href="https://api.henrikdev.xyz/dashboard/" target="_blank" rel="noopener">api.henrikdev.xyz/dashboard</a> та увійдіть через Discord.',
  guide2:'Створіть новий <b>Basic</b> API-ключ для <b>VALORANT</b> (безкоштовно й миттєво).',
  guide3:'Скопіюйте згенерований ключ (починається з <code>HDEV-</code>).',
  guide4:'Вставте ключ вище і натисніть <b>Зберегти і далі</b>.',
  autoswitch:"Автоперемикання екранів у грі",
  autoswitch_desc:"Відкриває статистику при запуску гри, перемикає на НАЖИВО у матчі й повертає назад після.",
  enemy:"Показувати статистику ворогів у НАЖИВО",
  enemy_desc:"Показує ранги та K/D суперників після завантаження матчу. Типово вимкнено.",
  brightness:"Яскравість екрана",
  theme_lbl:"Тема оформлення",
  theme_custom:"Своя",
  cp_bg:"Фон",cp_card:"Картки",cp_text:"Текст",cp_acc1:"Акцент 1",cp_acc2:"Акцент 2",
  cp_hint:"Рамки, приглушений текст і додаткові відтінки підбираються автоматично для гарної читабельності.",
  rot_lbl:"Орієнтація екрана",
  rot_land:"Горизонт.",
  rot_port:"Вертикаль",
  rot_hint:"Автоматично адаптує інтерфейс під вертикальну (90\u00b0 / 270\u00b0) або горизонтальну (0\u00b0 / 180\u00b0) підставку. Сенсор підлаштовується сам.",
  scr_lbl:"Екрани та порядок",
  scr_hint:"Вимкніть зайві екрани або змініть їх порядок. Вимкнені екрани повністю зупиняють фонові запити, API та сенсори на ПК.",
  sc0_n:"Погода та годинник",sc0_d:"Час, поточна погода та прогноз на 3 дні",
  sc1_n:"Статистика ПК",sc1_d:"CPU, GPU, RAM, температури та мережа",
  sc2_n:"VALORANT",sc2_d:"Ранг, прогрес RR, графік акту та денна сесія",
  sc3_n:"LIVE-матч",sc3_d:"Опційно \u00b7 локальний клієнт Riot (типово вимкнено)",
  sc4_n:"Медіаплеєр",sc4_d:"Трек, обкладинка альбому та керування",
  sc5_n:"Макро-панель",sc5_d:"6 налаштовуваних кнопок Stream Deck для ПК",
  sc6_n:"Курси та крипта",sc6_d:"Криптовалюти й валютні пари з 7-денним графіком",
  sc7_n:"Котик Bongo Cat",sc7_d:"Анімований маскот, що реагує на ПК, музику й дотики",
  tk_fold:"Тікери ринку (4 слоти)",
  tk_hint:"Оберіть крипту (18 монет) або введіть будь-яку світову валютну пару: USD/UAH, GBP/UAH, CHF/EUR, USD/JPY.",
  mac_fold:"Кнопки макро-панелі (6 слотів)",
  mac_hint:"Оберіть пресет, увімкніть Toggle для індикації ON/OFF і перекреслення (синхронізація з Windows для Mic/Audio Mute та Play) або завантажте свою PNG/JPG іконку.",
  mac_save:"Зберегти кнопки",
  mac_tog:"Перемикач",
  mac_ico_up:"Іконка",
  mac_ico_ok:"Своя іконка",
  mac_ico_clr:"Скинути",
  t_badtk:"Введіть крипту (BTC, ETH...) або пару на кшталт USD/UAH",
  ota_fold:"Оновлення прошивки по Wi-Fi (OTA)",
  ota_hint:"Оберіть файл cyd-desktop-hub-*-update.bin із GitHub Releases для бездротового оновлення.",
  ota_btn:"Завантажити і оновити",
  ota_pick:"Спочатку оберіть файл прошивки .bin",
  ota_up:"Завантаження прошивки... ",
  ota_ok:"Оновлено! Перезавантаження дисплея...",
  ota_err:"Помилка оновлення: ",
  t_minscr:"Має бути увімкнений хоча б один екран",
  autodim:"Автоприглушення в темряві",
  autodim_desc:"Автоматично знижує яскравість вночі за вбудованим датчиком освітлення.",
  nightclk:"Нічний годинник у темряві",
  nightclk_desc:"Показує мінімалістичний чорний годинник, коли в кімнаті темно. Торкніться, щоб розбудити.",
  night_bright:"Нічна яскравість",
  night_bright_hint:"Використовується для нічного годинника та автоприглушення у темряві.",
  refresh:"Оновити дані",refresh_desc:"Оновити погоду та Valorant зараз",
  tcal:"Калібрувати сенсор",tcal_desc:"Запустити 4-точкове калібрування на екрані",
  wifireset:"Скинути Wi-Fi",wifireset_desc:"Забути мережу й перезавантажити у режим налаштування",
  dlg_reset_t:"Скинути налаштування Wi-Fi?",
  dlg_reset_p:"Пристрій забуде поточну Wi-Fi мережу та перезавантажиться в режим налаштування (CYD-Desktop-Setup).",
  cancel:"Скасувати",back:"Назад",next:"Далі",save:"Зберегти",save_next:"Зберегти і далі",
  k_bad:"У ключі є зайві символи — перевірте пробіли або лапки.",
  k_unsaved:"Введено новий ключ — натисніть «Зберегти».",
  k_saved:"Ключ збережено (<b>{m}</b>). Залиште поле порожнім, щоб не змінювати.",
  k_none:"Потрібен API-ключ для завантаження статистики Valorant.",
  ph_keep:"Збережено — залиште порожнім, щоб не змінювати",
  t_badkey:"Некоректний формат API-ключа",t_coords:"Перевірте координати",t_saved:"Збережено",
  t_err:"Не вдалося зберегти",t_refresh:"Оновлюю погоду та Valorant…",
  t_tcal:"Натискайте мішені на екрані пристрою",t_reboot:"Перезавантаження…",
  t_unpaired:"Комп'ютер відключено",t_lang:"Мову змінено",
  offline:"Немає зв'язку",lasterr:"Valorant: ",crash:"Неочікуваних перезапусків: {n}. Останній: ",crash_clear:"Очистити",drops:"обривів з моменту запуску: {n}",up:"Працює ",d:"д",h:"год",m:"хв",
  sub_ready:"Готово",sub_setup:"Налаштувати",sub_pcs:"Підкл.: {n}"
}};

const P=[
  ["Київ / Kyiv",50.4501,30.5234,"EET-2EEST,M3.5.0/3,M10.5.0/4"],
  ["Львів / Lviv",49.8397,24.0297,"EET-2EEST,M3.5.0/3,M10.5.0/4"],
  ["Одеса / Odesa",46.4825,30.7233,"EET-2EEST,M3.5.0/3,M10.5.0/4"],
  ["Харків / Kharkiv",49.9935,36.2304,"EET-2EEST,M3.5.0/3,M10.5.0/4"],
  ["Дніпро / Dnipro",48.4647,35.0462,"EET-2EEST,M3.5.0/3,M10.5.0/4"],
  ["Warsaw",52.2297,21.0122,"CET-1CEST,M3.5.0,M10.5.0/3"],
  ["Berlin",52.52,13.405,"CET-1CEST,M3.5.0,M10.5.0/3"],
  ["Prague",50.0755,14.4378,"CET-1CEST,M3.5.0,M10.5.0/3"],
  ["Amsterdam",52.3676,4.9041,"CET-1CEST,M3.5.0,M10.5.0/3"],
  ["London",51.5074,-0.1278,"GMT0BST,M3.5.0/1,M10.5.0"],
  ["Istanbul",41.0082,28.9784,"<+03>-3"],
  ["New York",40.7128,-74.006,"EST5EDT,M3.2.0,M11.1.0"],
  ["Los Angeles",34.0522,-118.2437,"PST8PDT,M3.2.0,M11.1.0"],
  ["Tokyo",35.6762,139.6503,"JST-9"]
];

const $=id=>document.getElementById(id);
let lang="en",loaded=false,keyMask="",last=null,pcs=[],initStepSet=false,curTheme=0,curRot=0;
let curCustom=["#11111b","#1e1e2e","#cdd6f4","#89b4fa","#f38ba8"];
let curScreens=[{id:0,on:true},{id:1,on:true},{id:2,on:true},{id:3,on:false},{id:4,on:true},{id:5,on:true},{id:6,on:true},{id:7,on:true}];
let curTickers=["BTC","ETH","USD/UAH","EUR/UAH"];
let curMacros=[
  {label:"Mute Mic",action:"sys:mic_mute",icon:0,color:2,toggle:true,has_icon:false},
  {label:"Screenshot",action:"hotkey:win+shift+s",icon:1,color:0,toggle:false,has_icon:false},
  {label:"Save Clip",action:"hotkey:alt+f10",icon:2,color:1,toggle:false,has_icon:false},
  {label:"Play/Pause",action:"media:play_pause",icon:4,color:3,toggle:true,has_icon:false},
  {label:"Mute Audio",action:"media:mute",icon:6,color:4,toggle:true,has_icon:false},
  {label:"Lock PC",action:"hotkey:win+l",icon:3,color:5,toggle:false,has_icon:false}
];
const SCR_COLS=["#89b4fa","#cba6f7","#f38ba8","#fab387","#94e2d5","#f9e2af","#a6e3a1","#b4befe"];
const CRYPTO_IDS=["BTC","ETH","SOL","TON","BNB","XRP","DOGE","LTC","ADA","AVAX","DOT","LINK","POL","SUI","ARB","OP","NEAR","TRX"];
const TK_PRESETS=[...CRYPTO_IDS,"USD/UAH","EUR/UAH","GBP/UAH","CHF/UAH","USD/PLN","EUR/PLN","EUR/USD","GBP/USD","USD/JPY","USD/CZK"];
const MAC_PRESETS=[
  ["Custom","",false],
  ["Mic Mute (Win)","sys:mic_mute",true],
  ["Mute Discord","hotkey:ctrl+shift+m",true],
  ["Deafen Discord","hotkey:ctrl+shift+d",true],
  ["Mute Audio","media:mute",true],
  ["Play / Pause","media:play_pause",true],
  ["Next Track","media:next",false],
  ["Screenshot","hotkey:win+shift+s",false],
  ["Save Clip","hotkey:alt+f10",false],
  ["Lock PC","hotkey:win+l",false],
  ["Task Manager","hotkey:ctrl+shift+esc",false],
  ["YouTube","url:https://youtube.com",false]
];
const MAC_ICONS=["Mic","Shot","Clip","Lock","Play","Bell","Vol","Gear","Sync","Key","Discord","Spotify","OBS","YouTube","Steam","Web"];
const MAC_COLS=["Blue","Mauve","Red","Green","Peach","Teal"];
const t=k=>(L[lang][k]??L.en[k]??k);
function syncCustomUI(){
  curCustom.forEach((c,i)=>{$("cp"+i).value=c;$("cph"+i).textContent=c;});
  $("cd0").style.background=curCustom[1];
  $("cd1").style.background=curCustom[3];
  $("cd2").style.background=curCustom[4];
}
function syncThemeUI(){
  document.querySelectorAll("#themeGrid .th-btn").forEach(b=>b.classList.toggle("on",+b.dataset.th===curTheme));
  $("customPal").classList.toggle("show",curTheme===4);
  syncCustomUI();
}
function syncRotUI(){document.querySelectorAll("#rotGrid .rot-btn").forEach(b=>b.classList.toggle("on",+b.dataset.rot===curRot));}
function syncNightUI(){$("nightBrBox").classList.toggle("show",$("autodim").checked||$("nightclk").checked);}
async function pushScreens(){
  try{const r=await post({screens:curScreens});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
  catch(e){toast(t("t_err"),"err");}
}
function renderScreens(){
  const box=$("scrList");if(!box)return;box.innerHTML="";
  curScreens.forEach((sc,i)=>{
    const row=document.createElement("div");row.className="scr-row"+(sc.on?"":" off");
    const dot=document.createElement("span");dot.className="scr-dot";dot.style.background=SCR_COLS[sc.id]||"#89b4fa";
    const info=document.createElement("div");info.className="scr-info";
    const b=document.createElement("b");b.textContent=t("sc"+sc.id+"_n");
    const sp=document.createElement("span");sp.textContent=t("sc"+sc.id+"_d");
    info.appendChild(b);info.appendChild(sp);
    const ord=document.createElement("div");ord.className="scr-ord";
    const up=document.createElement("button");up.type="button";up.className="ord-btn";up.disabled=i===0;up.title="\u2191";
    up.innerHTML='<svg width="12" height="12" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"><path d="M18 15l-6-6-6 6"/></svg>';
    up.onclick=()=>{const tmp=curScreens[i-1];curScreens[i-1]=curScreens[i];curScreens[i]=tmp;renderScreens();pushScreens();};
    const dn=document.createElement("button");dn.type="button";dn.className="ord-btn";dn.disabled=i===curScreens.length-1;dn.title="\u2193";
    dn.innerHTML='<svg width="12" height="12" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"><path d="M6 9l6 6 6-6"/></svg>';
    dn.onclick=()=>{const tmp=curScreens[i+1];curScreens[i+1]=curScreens[i];curScreens[i]=tmp;renderScreens();pushScreens();};
    ord.appendChild(up);ord.appendChild(dn);
    const sw=document.createElement("input");sw.type="checkbox";sw.className="switch";sw.role="switch";sw.checked=!!sc.on;
    sw.onchange=()=>{
      const onCnt=curScreens.filter(x=>x.on).length;
      if(!sw.checked&&onCnt<=1){sw.checked=true;toast(t("t_minscr"),"err");return;}
      sc.on=sw.checked;row.classList.toggle("off",!sc.on);pushScreens();
    };
    row.appendChild(dot);row.appendChild(info);row.appendChild(ord);row.appendChild(sw);
    box.appendChild(row);
  });
}
function isValidTicker(v){
  if(CRYPTO_IDS.includes(v))return true;
  if(/^[A-Z]{3}\/[A-Z]{3}$/.test(v)&&v.slice(0,3)!==v.slice(4))return true;
  return false;
}
function renderTickers(){
  const dl=$("tkList");
  if(dl&&!dl.children.length)TK_PRESETS.forEach(opt=>{const o=document.createElement("option");o.value=opt;dl.appendChild(o);});
  const g=$("tkGrid");if(!g)return;g.innerHTML="";
  curTickers.forEach((val,i)=>{
    const inp=document.createElement("input");inp.className="input";inp.setAttribute("list","tkList");
    inp.maxLength=10;inp.value=val;inp.placeholder="USD/UAH";inp.style.textTransform="uppercase";
    inp.onchange=async()=>{
      const v=inp.value.trim().toUpperCase();inp.value=v;
      if(!isValidTicker(v)){toast(t("t_badtk"),"err");inp.value=curTickers[i];return;}
      if(v===curTickers[i])return;
      curTickers[i]=v;
      try{const r=await post({tickers:curTickers});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
      catch(e){toast(t("t_err"),"err");}
    };
    g.appendChild(inp);
  });
}
function imageToRgb565B64(file){
  return new Promise((res,rej)=>{
    const img=new Image();
    const url=URL.createObjectURL(file);
    img.onload=()=>{
      try{
        const cv=document.createElement("canvas");cv.width=32;cv.height=32;
        const ctx=cv.getContext("2d");
        ctx.fillStyle="#1e1e2e";ctx.fillRect(0,0,32,32);
        const s=Math.min(img.width,img.height);
        ctx.drawImage(img,(img.width-s)/2,(img.height-s)/2,s,s,0,0,32,32);
        const d=ctx.getImageData(0,0,32,32).data;
        const out=new Uint8Array(2048);
        for(let p=0,o=0;p<d.length;p+=4,o+=2){
          const v=((d[p]&0xF8)<<8)|((d[p+1]&0xFC)<<3)|(d[p+2]>>3);
          out[o]=v>>8;out[o+1]=v&0xFF;
        }
        let bin="";for(let k=0;k<out.length;++k)bin+=String.fromCharCode(out[k]);
        res(btoa(bin));
      }catch(e){rej(e);}
      finally{URL.revokeObjectURL(url);}
    };
    img.onerror=()=>{URL.revokeObjectURL(url);rej(new Error("img"));};
    img.src=url;
  });
}
async function uploadMacroIcon(slot,b64){
  const r=await fetch("/api/macro-icon/"+slot,{method:"POST",headers:{"Content-Type":"text/plain","X-CYD-UI":"1"},body:b64||""});
  if(!r.ok)throw 0;
  curMacros[slot].has_icon=!!b64;
  renderMacros();
  toast(t("t_saved"),"ok");
}
function renderMacros(){
  const g=$("macGrid");if(!g)return;g.innerHTML="";
  curMacros.forEach((m,i)=>{
    const card=document.createElement("div");card.className="mac-card";
    const r1=document.createElement("div");r1.className="mac-row";
    const lbl=document.createElement("input");lbl.className="input";lbl.maxLength=13;lbl.value=m.label||"";lbl.placeholder="Button "+(i+1);
    lbl.oninput=()=>curMacros[i].label=lbl.value;
    const ico=document.createElement("select");ico.style.width="84px";
    MAC_ICONS.forEach((n,idx)=>{const o=document.createElement("option");o.value=idx;o.textContent=n;ico.appendChild(o);});
    ico.value=String(m.icon||0);ico.onchange=()=>curMacros[i].icon=+ico.value;
    const col=document.createElement("select");col.style.width="74px";
    MAC_COLS.forEach((n,idx)=>{const o=document.createElement("option");o.value=idx;o.textContent=n;col.appendChild(o);});
    col.value=String(m.color||0);col.onchange=()=>curMacros[i].color=+col.value;
    r1.appendChild(lbl);r1.appendChild(ico);r1.appendChild(col);

    const r2=document.createElement("div");r2.className="mac-row";
    const pre=document.createElement("select");pre.style.width="126px";
    MAC_PRESETS.forEach(([pn,pa])=>{const o=document.createElement("option");o.value=pa;o.textContent=pn;pre.appendChild(o);});
    const act=document.createElement("input");act.className="input";act.maxLength=47;act.value=m.action||"";act.placeholder="hotkey:ctrl+shift+m";
    const match=MAC_PRESETS.find(p=>p[1]&&p[1]===m.action);
    pre.value=match?match[1]:"";
    const r3=document.createElement("div");r3.className="mac-foot";
    const togLbl=document.createElement("label");
    const tog=document.createElement("input");tog.type="checkbox";tog.checked=!!m.toggle;
    tog.onchange=()=>curMacros[i].toggle=tog.checked;
    togLbl.appendChild(tog);togLbl.appendChild(document.createTextNode(t("mac_tog")));
    pre.onchange=()=>{
      if(pre.value){
        act.value=pre.value;curMacros[i].action=pre.value;
        const f=MAC_PRESETS.find(p=>p[1]===pre.value);
        if(f){
          tog.checked=!!f[2];curMacros[i].toggle=!!f[2];
          if(!lbl.value){lbl.value=f[0].slice(0,13);curMacros[i].label=lbl.value;}
        }
      }
    };
    act.oninput=()=>{curMacros[i].action=act.value;const f=MAC_PRESETS.find(p=>p[1]&&p[1]===act.value);pre.value=f?f[1]:"";};
    r2.appendChild(pre);r2.appendChild(act);

    const icoAct=document.createElement("div");icoAct.className="mac-ico-act";
    const fi=document.createElement("input");fi.type="file";fi.accept="image/*";fi.style.display="none";
    fi.onchange=async()=>{
      if(!fi.files[0])return;
      try{const b64=await imageToRgb565B64(fi.files[0]);await uploadMacroIcon(i,b64);}
      catch(e){toast(t("t_err"),"err");}
      fi.value="";
    };
    const upBtn=document.createElement("button");upBtn.type="button";upBtn.className="mini-btn"+(m.has_icon?" on":"");
    upBtn.textContent=m.has_icon?t("mac_ico_ok"):t("mac_ico_up");
    upBtn.onclick=()=>fi.click();
    icoAct.appendChild(fi);icoAct.appendChild(upBtn);
    if(m.has_icon){
      const clr=document.createElement("button");clr.type="button";clr.className="mini-btn";clr.textContent="\u00d7";clr.title=t("mac_ico_clr");
      clr.onclick=async()=>{try{await uploadMacroIcon(i,"");}catch(e){toast(t("t_err"),"err");}};
      icoAct.appendChild(clr);
    }
    r3.appendChild(togLbl);r3.appendChild(icoAct);

    card.appendChild(r1);card.appendChild(r2);card.appendChild(r3);
    g.appendChild(card);
  });
}

const sel=$("preset");
P.forEach((p,i)=>{const o=document.createElement("option");o.value=i;o.textContent=p[0];sel.appendChild(o)});
sel.onchange=()=>{
  const p=P[sel.value];if(!p)return;
  const parts=p[0].split(" / ");
  $("city").value=lang==="uk"?parts[0]:parts[parts.length-1];
  $("lat").value=p[1];$("lon").value=p[2];$("tz").value=p[3];
};

function goStep(n){
  document.querySelectorAll(".step-btn").forEach((b,i)=>{
    b.classList.toggle("active",i===n);
    b.setAttribute("aria-selected",i===n?"true":"false");
  });
  document.querySelectorAll(".step-pane").forEach((p,i)=>p.classList.toggle("active",i===n));
}
document.querySelectorAll(".step-btn").forEach(b=>b.onclick=()=>goStep(+b.dataset.step));
document.querySelectorAll("[data-go]").forEach(b=>b.onclick=()=>goStep(+b.dataset.go));

function toast(msg,kind){
  const e=$("toast");e.textContent=msg;
  e.className="toast show"+(kind?" "+kind:"");
  clearTimeout(e._t);e._t=setTimeout(()=>e.className="toast"+(kind?" "+kind:""),2400);
}

function fmtUp(s){
  const d=Math.floor(s/86400),h=Math.floor(s%86400/3600),m=Math.floor(s%3600/60);
  return d?d+t("d")+" "+h+t("h"):h?h+t("h")+" "+m+t("m"):m+t("m");
}

function rssiLabel(r){
  if(r>=-60)return t("sig_exc");
  if(r>=-70)return t("sig_good");
  if(r>=-80)return t("sig_fair");
  return t("sig_weak");
}

function syncStepBadges(){
  const hasCity=$("city").value.trim().length>0;
  const hasPc=pcs.length>0||(last&&last.pc);
  const hasVal=$("rname").value.trim()&&$("rtag").value.trim()&&keyMask;
  const states=[hasCity,hasPc,hasVal,true];
  const subs=[
    hasCity?$("city").value.trim():t("sub_setup"),
    pcs.length?t("sub_pcs").replace("{n}",pcs.length):t("sub_setup"),
    hasVal?$("rname").value.trim():t("sub_setup"),
    $("bright").value+"%"
  ];
  document.querySelectorAll(".step-btn").forEach((b,i)=>{
    b.classList.toggle("done",!!states[i]&&i<3);
    b.querySelector(".step-num").textContent=(states[i]&&i<3)?"\u2713":String(i+1);
    $("sub_"+i).textContent=subs[i];
  });
}

function esc(s){return String(s).replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]))}

function keyStatus(){
  const k=$("apikey").value.trim(),bad=k&&!/^[A-Za-z0-9_-]+$/.test(k);
  const ks=$("keystat");
  if(bad){ks.className="banner err";ks.textContent=t("k_bad");}
  else if(k){ks.className="banner warn";ks.textContent=t("k_unsaved");}
  else if(keyMask){ks.className="banner ok";ks.innerHTML=t("k_saved").replace("{m}",esc(keyMask));}
  else{ks.className="banner warn";ks.textContent=t("k_none");}
  $("keyguide").open=!keyMask&&!k;
}
$("apikey").oninput=keyStatus;

function renderPaired(){
  const box=$("paired");box.innerHTML="";
  if(!pcs.length){
    const p=document.createElement("p");p.className="hint";p.textContent=t("no_pcs");
    box.appendChild(p);return;
  }
  pcs.forEach(pc=>{
    const row=document.createElement("div");row.className="pc-item";
    const nm=document.createElement("div");nm.className="pc-name";
    nm.innerHTML='<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="3" width="20" height="14" rx="2"/><path d="M8 21h8M12 17v4"/></svg>';
    const sp=document.createElement("span");sp.textContent=pc.name;nm.appendChild(sp);
    const btn=document.createElement("button");btn.type="button";btn.className="btn btn-danger btn-sm";btn.textContent=t("unpair");
    btn.onclick=async()=>{
      btn.disabled=true;
      try{
        const r=await apiPost("/api/unpair",{slot:pc.slot});
        if(!r.ok)throw 0;
        toast(t("t_unpaired"),"ok");load();
      }catch(e){toast(t("t_err"),"err");btn.disabled=false;}
    };
    row.appendChild(nm);row.appendChild(btn);box.appendChild(row);
  });
}

function renderStatus(st){
  $("connDot").className="dot";
  $("hdr").textContent=st.ip;
  $("s_wifi").textContent=rssiLabel(st.rssi);
  $("s_wifi").title=st.rssi+" dBm"+(st.wifi_drops?" · "+t("drops").replace("{n}",st.wifi_drops)+(st.wifi_reason?" ("+st.wifi_reason+")":""):"");
  $("icoWifi").className="st-ico "+(st.rssi>=-75?"ok":"warn");
  $("s_pc").textContent=st.pc?t("pc_on"):t("pc_off");
  $("icoPc").className="st-ico "+(st.pc?"ok":"");
  const hasVal=$("rname").value.trim()&&$("rtag").value.trim()&&keyMask;
  $("s_val").textContent=hasVal?t("val_on"):t("val_off");
  $("icoVal").className="st-ico "+(hasVal?"ok":"");
  $("fw").textContent="v"+String(st.fw).replace(/^v/,"");
  const cb=$("crashBox"),cr=st.crash;
  if(cr&&cr.crashes&&cr.last){const l=cr.last;cb.style.display="flex";$("crashClr").textContent=t("crash_clear");$("crashTxt").textContent=t("crash").replace("{n}",cr.crashes)+[l.exc,l.reason,"v"+String(l.fw).replace(/^v/,""),l.uptime?(l.uptime<60?l.uptime+"s":fmtUp(l.uptime)):"",(l.tasks||[]).join("/"),l.bt].filter(Boolean).join(" · ");}
  else{cb.style.display="none";}
  $("upTxt").textContent=t("up")+fmtUp(st.uptime);
  const vb=$("valerrBox");
  if(st.val_error){vb.style.display="flex";vb.textContent=t("lasterr")+st.val_error;}
  else{vb.style.display="none";}
  if(st.app_url)$("dl").href=st.app_url;
  if(st.install_cmd)$("installcmd").textContent=st.install_cmd;
  syncStepBadges();
}

function applyLang(){
  document.documentElement.lang=lang==="uk"?"uk":"en";
  document.querySelectorAll("[data-i]").forEach(e=>e.textContent=t(e.dataset.i));
  document.querySelectorAll("[data-ih]").forEach(e=>e.innerHTML=t(e.dataset.ih));
  document.querySelectorAll("#langsw button").forEach(b=>b.classList.toggle("on",b.dataset.l===lang));
  $("apikey").placeholder=keyMask?t("ph_keep"):"HDEV-xxxxxxxx-...";
  keyStatus();renderPaired();renderScreens();renderMacros();
  if(last)renderStatus(last);else syncStepBadges();
}

const apiPost=(url,b)=>fetch(url,{method:"POST",headers:{"Content-Type":"application/json","X-CYD-UI":"1"},body:b!==undefined?JSON.stringify(b):"{}"});
const post=b=>apiPost("/api/settings",b);

async function load(){
  try{
    const r=await fetch("/api/state");const j=await r.json();const s=j.settings;last=j.status;
    if(!loaded){
      loaded=true;
      lang=s.lang==="uk"?"uk":"en";
      $("city").value=s.city;$("lat").value=s.lat;$("lon").value=s.lon;$("tz").value=s.tz;
      $("region").value=s.region;$("rname").value=s.rname;$("rtag").value=s.rtag;
      keyMask=s.apikey||"";
      $("bright").value=s.brightness;$("bval").textContent=s.brightness;
      const nb=Number.isInteger(s.night_brightness)?s.night_brightness:8;
      $("nbright").value=nb;$("nbval").textContent=nb;
      $("autodim").checked=!!s.autodim;$("nightclk").checked=!!s.night_clock;syncNightUI();
      $("autoswitch").checked=!!s.autoswitch;$("enemystats").checked=!!s.enemy_stats;
      if(Array.isArray(s.custom_colors)&&s.custom_colors.length===5)curCustom=s.custom_colors.slice();
      if(Array.isArray(s.screens)&&s.screens.length===8)curScreens=s.screens.map(x=>({id:+x.id,on:!!x.on}));
      if(Array.isArray(s.tickers)&&s.tickers.length===4)curTickers=s.tickers.slice();
      if(Array.isArray(s.macros)&&s.macros.length===6)curMacros=s.macros.map(m=>({label:m.label||"",action:m.action||"",icon:+m.icon||0,color:+m.color||0,toggle:!!m.toggle,has_icon:!!m.has_icon}));
      curTheme=Number.isInteger(s.theme)?s.theme:0;syncThemeUI();
      curRot=Number.isInteger(s.rotation)?s.rotation:0;syncRotUI();
      renderScreens();renderTickers();renderMacros();
      const idx=P.findIndex(p=>Math.abs(p[1]-s.lat)<0.02&&Math.abs(p[2]-s.lon)<0.02);
      if(idx>=0)sel.value=String(idx);
      applyLang();
      if(!initStepSet){
        initStepSet=true;
        const hasPc=(j.paired&&j.paired.length>0)||last.pc;
        const hasVal=s.rname&&s.rtag&&keyMask;
        if(!s.city)goStep(0);
        else if(!hasPc)goStep(1);
        else if(!hasVal)goStep(2);
        else goStep(0);
      }
    }
    pcs=j.paired||[];renderPaired();renderStatus(last);
  }catch(e){
    $("connDot").className="dot off";$("hdr").textContent=t("offline");
  }
}

document.querySelectorAll("#langsw button").forEach(b=>b.onclick=async()=>{
  if(b.dataset.l===lang)return;lang=b.dataset.l;applyLang();
  try{const r=await post({lang});if(!r.ok)throw 0;toast(t("t_lang"),"ok")}catch(e){toast(t("t_err"),"err")}
});

let bt;
$("bright").oninput=e=>{
  $("bval").textContent=e.target.value;syncStepBadges();
  clearTimeout(bt);bt=setTimeout(()=>post({brightness:+e.target.value,preview:true}),120);
};
$("bright").onchange=async e=>{
  clearTimeout(bt);
  try{const r=await post({brightness:+e.target.value});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
  catch(err){toast(t("t_err"),"err");}
};
$("autodim").onchange=async()=>{
  syncNightUI();
  try{const r=await post({autodim:$("autodim").checked});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
  catch(e){toast(t("t_err"),"err");}
};
$("nightclk").onchange=async()=>{
  syncNightUI();
  try{const r=await post({night_clock:$("nightclk").checked});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
  catch(e){toast(t("t_err"),"err");}
};
let nbt;
$("nbright").oninput=e=>{
  $("nbval").textContent=e.target.value;
  clearTimeout(nbt);nbt=setTimeout(()=>post({night_brightness:+e.target.value,preview:true}),120);
};
$("nbright").onchange=async e=>{
  clearTimeout(nbt);
  try{const r=await post({night_brightness:+e.target.value});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
  catch(err){toast(t("t_err"),"err");}
};
document.querySelectorAll("#rotGrid .rot-btn").forEach(b=>b.onclick=async()=>{
  const rot=+b.dataset.rot;if(rot===curRot)return;curRot=rot;syncRotUI();
  try{const r=await post({rotation:rot});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
  catch(e){toast(t("t_err"),"err");}
});
document.querySelectorAll("#themeGrid .th-btn").forEach(b=>b.onclick=async()=>{
  const th=+b.dataset.th;if(th===curTheme)return;curTheme=th;syncThemeUI();
  const body=th===4?{theme:th,custom_colors:curCustom}:{theme:th};
  try{const r=await post(body);if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
  catch(e){toast(t("t_err"),"err");}
});
let ct;
for(let i=0;i<5;++i){
  const el=$("cp"+i);
  el.oninput=()=>{
    curCustom[i]=el.value;syncCustomUI();
    clearTimeout(ct);ct=setTimeout(()=>post({theme:4,custom_colors:curCustom,preview:true}),140);
  };
  el.onchange=async()=>{
    clearTimeout(ct);
    curCustom[i]=el.value;syncCustomUI();
    try{const r=await post({theme:4,custom_colors:curCustom});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
    catch(e){toast(t("t_err"),"err");}
  };
}

async function savePayload(payload,nextStep,btn){
  if(btn)btn.disabled=true;
  try{
    const r=await post(payload);
    if(!r.ok)throw 0;
    if(payload.apikey)$("apikey").value="";
    loaded=false;await load();
    toast(t("t_saved"),"ok");
    if(typeof nextStep==="number")goStep(nextStep);
  }catch(e){toast(t("t_err"),"err");}
  finally{if(btn)btn.disabled=false;}
}

$("save1").onclick=()=>{
  const lat=parseFloat($("lat").value),lon=parseFloat($("lon").value);
  if(isNaN(lat)||isNaN(lon)||lat<-90||lat>90||lon<-180||lon>180){toast(t("t_coords"),"err");$("locAdv").open=true;return;}
  savePayload({city:$("city").value.trim(),lat,lon,tz:$("tz").value.trim(),lang},1,$("save1"));
};

$("save3").onclick=()=>{
  const b={
    region:$("region").value,
    rname:$("rname").value.trim(),
    rtag:$("rtag").value.trim().replace(/^#/,""),
    autoswitch:$("autoswitch").checked,
    enemy_stats:$("enemystats").checked
  };
  const k=$("apikey").value.trim();
  if(k){
    if(!/^[A-Za-z0-9_-]+$/.test(k)){toast(t("t_badkey"),"err");return;}
    b.apikey=k;
  }
  savePayload(b,3,$("save3"));
};

$("saveMacros").onclick=async()=>{
  $("saveMacros").disabled=true;
  try{const r=await post({macros:curMacros});if(!r.ok)throw 0;toast(t("t_saved"),"ok");}
  catch(e){toast(t("t_err"),"err");}
  finally{$("saveMacros").disabled=false;}
};
$("otaBtn").onclick=()=>{
  const f=$("otaFile").files[0];
  if(!f){$("otaMsg").textContent=t("ota_pick");return;}
  const fd=new FormData();fd.append("firmware",f,f.name);
  const xhr=new XMLHttpRequest();
  $("otaBtn").disabled=true;$("otaBar").classList.add("show");$("otaFill").style.width="0%";
  xhr.upload.onprogress=e=>{
    if(e.lengthComputable){const p=Math.round(e.loaded*100/e.total);$("otaFill").style.width=p+"%";$("otaMsg").textContent=t("ota_up")+p+"%";}
  };
  xhr.onload=()=>{
    if(xhr.status===200){
      $("otaFill").style.width="100%";$("otaMsg").textContent=t("ota_ok");toast(t("ota_ok"),"ok");
      setTimeout(()=>location.reload(),6000);
    }else{
      let err=xhr.status;try{err=JSON.parse(xhr.responseText).error||err;}catch(_){}
      $("otaMsg").textContent=t("ota_err")+err;toast(t("t_err"),"err");$("otaBtn").disabled=false;
    }
  };
  xhr.onerror=()=>{$("otaMsg").textContent=t("ota_err")+"network";toast(t("t_err"),"err");$("otaBtn").disabled=false;};
  xhr.open("POST","/api/ota");xhr.setRequestHeader("X-CYD-UI","1");xhr.send(fd);
};

$("save4").onclick=()=>{
  savePayload({brightness:+$("bright").value,night_brightness:+$("nbright").value,autodim:$("autodim").checked,night_clock:$("nightclk").checked,rotation:curRot,theme:curTheme,custom_colors:curCustom,screens:curScreens,tickers:curTickers,macros:curMacros},null,$("save4"));
};

$("copycmd").onclick=async()=>{
  const s=$("installcmd").textContent;
  try{await navigator.clipboard.writeText(s);}
  catch(e){
    const r=document.createRange();r.selectNodeContents($("installcmd"));
    const sl=getSelection();sl.removeAllRanges();sl.addRange(r);document.execCommand("copy");sl.removeAllRanges();
  }
  toast(t("copied"),"ok");
};

$("refresh").onclick=async()=>{
  try{const r=await apiPost("/api/refresh");if(!r.ok)throw 0;toast(t("t_refresh"),"ok");}
  catch(e){toast(t("t_err"),"err");}
};
$("tcal").onclick=async()=>{
  try{const r=await apiPost("/api/touch-calibrate");if(!r.ok)throw 0;toast(t("t_tcal"),"ok");}
  catch(e){toast(t("t_err"),"err");}
};

const dlg=$("resetDlg");
$("wifireset").onclick=()=>dlg.showModal();
$("dlgCancel").onclick=()=>dlg.close();
dlg.addEventListener("click",e=>{if(e.target===dlg)dlg.close();});
$("crashClr").onclick=async()=>{await apiPost("/api/crash-clear").catch(()=>{});$("crashBox").style.display="none";};
$("dlgConfirm").onclick=async()=>{
  dlg.close();
  await apiPost("/api/wifi-reset").catch(()=>{});
  toast(t("t_reboot"),"ok");
};

applyLang();load();setInterval(load,5000);
</script>
</body>
</html>)HTML";
