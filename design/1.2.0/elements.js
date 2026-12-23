// Shared markup for the interactive desktop and the component catalogue.
const $ = (id) => document.getElementById(id),
  root = document.documentElement;
const I = (n, s = 19) =>
  `<span class="ic" style="--sz:${s}px">${symbols[n] || symbols.square}</span>`;
symbols["triangle-alert"] =
  '<svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M10.3 4a2 2 0 0 1 3.4 0l8 14a2 2 0 0 1-1.7 3H4a2 2 0 0 1-1.7-3Z"/><path d="M12 9v4m0 4h.01"/></svg>';
const signalIcon = (state,size) => I(state === "ok" ? "circle-check" : "triangle-alert",size);
const esc = (s) =>
  String(s).replace(
    /[&<>"']/g,
    (c) =>
      ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[
        c
      ],
  );
const button = (a, label, cls = "", name = "", tooltip = name) =>
  `<button data-a="${a}" class="${cls}" ${name ? `aria-label="${esc(name)}"` : ""}${tooltip ? ` title="${esc(tooltip)}"` : ""}>${label}</button>`;
const panelButton = (a, label, cls, name) => button(a, label, cls, name, "");
const panelIcon = (a, i, name, s = 19, c = "") => panelButton(a, I(i, s), "square " + c, name);
function taskButton(app, count, active, open) {
  const group = count > 1;
  const label = apps[app][0] + (group ? " · " + count + " 个窗口" : "");
  const badge = group ? `<span class="count" aria-hidden="true">${count < 10 ? count : ""}</span>` : "";
  return `<button data-a="task:${app}" class="task${active ? " focused" : ""}${open ? " on" : ""}${group ? " grouped" : ""}" aria-label="${esc(label)}" ${group ? `aria-haspopup="true" aria-expanded="${!!open}"` : ""}>${icon(app)}${badge}</button>`;
}
const ib = (a, i, t, s = 19, c = "") => button(a, I(i, s), "square " + c, t);
const sep = '<span class="sep"></span>',
  fill = '<span class="fill"></span>';
const svg = (b, v = 48) =>
  `<svg viewBox="0 0 ${v} ${v}" aria-hidden="true">${b}</svg>`;
const grad = (a, b) => `linear-gradient(155deg,${a},${b})`;
const mark = svg(
  '<path d="M5 5L43 43M5 43L16 32M32 16L43 5" fill="none" stroke="currentColor" stroke-width="9.3" stroke-linecap="round"/>',
);
const art = {
  files: svg(
    '<path fill="#ffc052" d="M3 14Q3 9 8 9H18L23 14H40Q45 14 45 19V35Q45 40 40 40H8Q3 40 3 35Z"/><rect x="7" y="16" width="34" height="19" rx="3" fill="#fff"/><path fill="#ffb01f" d="M3 22Q3 19 6 19H42Q45 19 45 22V36Q45 40 40 40H8Q3 40 3 36Z"/>',
  ),
  term: svg(
    '<path d="M11 14L21 24L11 34M24 34H37" stroke="#fff" stroke-width="4" fill="none" stroke-linecap="round" stroke-linejoin="round"/>',
  ),
  note: svg(
    '<rect x="9" y="7" width="30" height="35" rx="5" fill="#fff"/><path stroke="#eb861b" stroke-width="2.4" stroke-linecap="round" d="M16 17H32M16 24H32M16 31H24"/>',
  ),
  mac: svg(
    '<rect x="4" y="7" rx="4" width="40" height="28" fill="#eefaff"/><path fill="#427aff" d="M7 10H41V29H7Z"/><path fill="#84c9ff" d="M7 25Q17 12 27 19T41 12V30H7Z"/><path fill="#fff" d="M21 34H27L28 39H34V41H14V39H20Z"/>',
  ),
  calendar: '<span class="calnum">17</span>',
  weather: svg(
    '<circle cx="30" cy="17" r="11" fill="#ffd04d"/><path fill="#fff" d="M13 39C1 39 2 22 12 22C13 8 34 8 35 24C46 24 46 39 35 39Z"/>',
  ),
};
const remoteCategory = "其它设备";
const apps = {
  files: ["文件", "Linux", "files", "#fff", 100],
  chrome: ["Chrome", "Android", "chrome", "#fff", 82],
  wechat: ["微信", "Android", "wechat", "#09bf62", 75],
  photos: ["相册", "Android", "google-photos", "#fff", 78],
  calendar: ["日历", "Android", "calendar"],
  settings: ["设置", "系统", "settings", grad("#9aaabd", "#455873"), 72],
  code: ["VS Code", "Linux", "visual-studio-code", "#fff", 74],
  term: ["终端", "Linux", "term", grad("#3c465c", "#151a23"), 100],
  firefox: ["Firefox", "Linux", "firefox", "#fff", 85],
  note: ["便签", "Android", "note", grad("#ffd24f", "#ff951d"), 100],
  music: ["Spotify", "Android", "spotify-icon", "#101716", 81],
  mac: ["Mac 屏幕共享", remoteCategory, "mac", grad("#67cafd", "#2464ed"), 95],
  gmail: ["Gmail", "Android", "google-gmail", "#fff", 67],
  maps: ["地图", "Android", "google-maps", "#fff", 74],
  red: ["小红书", "Android", "xiaohongshu", "#ff2545", 81],
  bili: ["哔哩哔哩", "Android", "bilibili", "#fb7199", 73],
  youtube: ["YouTube", "Android", "youtube-icon", "#fff", 75],
  steam: ["Steam", "Linux", "steam", "#fff", 85],
  ubuntu: ["Ubuntu", "Linux", "ubuntu", "#fff", 82],
  slack: ["Slack", "Linux", "slack-icon"],
  notion: ["Notion", "Android", "notion-icon"],
  telegram: ["Telegram", "Android", "telegram", "#fff", 87],
  github: ["GitHub", "Linux", "github", "#1d2331"],
  figma: ["Figma", "Android", "figma", "#191a21"],
  drive: ["云端硬盘", "Android", "google-drive"],
  blender: ["Blender", "Linux", "blender"],
  vlc: ["VLC", "Linux", "vlcmediaplayer", "#ff8709"],
  weather: ["天气", "Android", "weather", grad("#44bcf5", "#2a70ed"), 95],
  clock: ["时钟", "Android", "clock", grad("#383d58", "#10131e")],
  calc: ["计算器", "Android", "calculator", grad("#52cc91", "#098659")],
  meet: ["Meet", "Android", "google-meet"],
  clone: ["微信 · 分身", "Android", "wechat", "#09bf62", 75],
  profilesTool: ["应用兼容性配置", "Linux", "settings", "#536784", 74],
  text: ["文本编辑器", "Linux", "file-text", "#5485d4"],
};
function icon(k) {
  let [name, kind, g, c = "#fff", size = 72] = apps[k] || apps.files;
  let body = art[g] || logos[g] || symbols[g];
  if (logos[g]) {
    let uid = "id" + ++iconid + "x";
    body = body
      .replace(/id="([^"]+)"/g, `id="${uid}$1"`)
      .replaceAll("url(#", "url(#" + uid)
      .replaceAll('href="#', 'href="#' + uid);
  }
  return `<span class="appicon" style="--tile:${c};--inner:${size}%">${body}</span>`;
}
let iconid = 0;
const row = (a, i, t, tail = "", hint = "") =>
  button(
    a,
    `${i ? I(i, 18) : ""}<span class="fill">${t}${hint ? `<small>${hint}</small>` : ""}</span>${tail}`,
    "menurow",
  );
const choose = (key, choices, selected) =>
  `<select aria-label="${key}" data-select="${key}">${choices.map(([v, t]) => `<option value="${v}" ${v == selected ? "selected" : ""}>${t}</option>`).join("")}</select>`;
const phoneMenu = (id, label, icon, cls = "") =>
  `<button type="button" class="${cls}" data-phone="${id}" aria-label="${label}" title="${label}">${icon ? I(icon, 20) : ""}<span>${label}</span></button>`;
const pr = (id, icon, label, desc = "", end = "") => {
  const content = `${I(icon, 20)}<span class="fill">${label}${desc ? `<small>${esc(desc)}</small>` : ""}</span>`;
  return id
    ? `<button class="phoneRow" data-phone="${id}">${content}${end}</button>`
    : `<div class="phoneRow">${content}</div>`;
};
const field12 = (id, label, value = "", attrs = "") =>
  `<label class="field12"><span>${label}</span><input id="${id}" autocomplete="off" value="${esc(value)}" ${attrs}></label>`;
const option12 = (id, label, checked, hint = "") =>
  `<label class="opt12"><input type="checkbox" id="${id}" ${checked ? "checked" : ""}><span>${label}${hint ? "<small>" + hint + "</small>" : ""}</span></label>`;
const defaultKeys = ["Esc", "Tab", "Ctrl", "Alt", "←", "↓", "↑", "→", "↵"];
// IDs match PhoneFunctionKeys. Localize the label, never the saved value.
const keyChoices = [
  "Ctrl", "Alt", "/", "←", "↓", "↑", "→", "Tab", "Esc", "↵",
  "Space", "⌫", "Del", "@", "Shift", "⌘", "⌥", "⌃", "Copy", "Paste",
  "Cut", "SelectAll", "Undo", "Home", "End", "PgUp", "PgDn", "F1", "F2", "F3",
  "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", "Super",
  "Ins", "Caps", "Menu", "~", "|", "\\", "-", "_", "$", "#",
  "&", "*", "[", "]", "{", "}", "`", "'", "\"", "=",
  "+", ":", ";", "<", ">", "(", ")", "!", "^", "%",
];
const shortcutLabels = {Copy:"复制",Paste:"粘贴",Cut:"剪切",SelectAll:"全选",Undo:"撤销"};
const keyLabel = id => Object.hasOwn(shortcutLabels, id) ? shortcutLabels[id] : id;
const fnButton = (id, cls = "") => phoneMenu("key:" + esc(id), esc(keyLabel(id)), "", cls);

function windowControls(k, snap) {
  return `${ib("fullscreen:" + k, "expand", "全屏", 16)}${ib("min:" + k, "minus", "最小化", 16)}${ib("max:" + k, snap ? "copy" : "square", snap ? "还原" : "最大化", 14)}${ib("quit:" + k, "x", "关闭", 17, "exit")}`;
}
function keyboard12(d) {
  return `<div class="softKeys"><div class="cand">${["你好", "桌面", "输入", "测试", "工作"].map((t) => phoneMenu("key:" + t, t)).join("")}${phoneMenu("keyboard", "收起键盘", "chevron-down", "onlyIcon")}</div>${["qwertyuiop", "asdfghjkl", "zxcvbnm"].map((line, i) => `<div class="keys12">${i === 2 ? phoneMenu("shift", "⇧", "", d.shift ? "selected12" : "") : ""}${[...line].map((k) => phoneMenu("key:" + k, d.shift ? k.toUpperCase() : k)).join("")}${i === 2 ? phoneMenu("key:Backspace", "⌫") : ""}</div>`).join("")}<div class="keys12">${phoneMenu("lang", "中 / 英")}${phoneMenu("key:Space", "空格", "", "space12")}${phoneMenu("key:Enter", "换行", "", "enter12")}</div></div>`;
}
const ubuntuParts = {
  system: "系统管理",
  storage: "文件与存储",
  graphics: "图形驱动",
  region: "语言与时区",
  ssh: "SSH",
};
