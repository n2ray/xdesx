const sizes = [
  ["跟随窗口", 0, 0],
  ["小屏", 1024, 600],
  ["笔记本", 1366, 768],
  ["全高清", 1920, 1080],
  ["外接屏", 2560, 1600],
  ["4K", 3840, 2160],
  ["竖屏", 1080, 1920],
  ["窄屏", 390, 844],
  ["高清", 1280, 720],
  ["超窄屏", 320, 700],
  ["QHD", 2560, 1440],
];
const opts = new URLSearchParams(location.search);
const S = {
  menu: opts.get("view") || "launch",
  dark: opts.get("theme") === "dark",
  category: "全部",
  list: false,
  page: 0,
  q: "",
  tab: "display",
  size: sizes[+opts.get("size")] ? +opts.get("size") : 0,
  scale: [1, 1.25, 1.33, 1.5, 1.6, 1.75, 2, 2.5, 3].includes(+opts.get("scale"))
    ? +opts.get("scale")
    : 0,

  active: "",
  net: "Studio 5G",
  dnd: false,
  vol: 64,
  idleMinutes: 5,
  battery: true,
  clock: true,

  widgets: ["weather"],

  lang: "中",
  out: "系统默认",
  model: "ARZOPA",
  limit: 3,
  linux: true,
  mac: false,
  notifications: [
    ["wechat", "微信", "文件传输助手", "已收到桌面评审清单。", "14:29"],
    ["wechat", "微信", "设计小组", "下午的桌面评审改到 15:30 了。", "14:26"],
    ["files", "文件", "传输已完成", "项目简报.pdf 已保存到共享文件夹", "14:08"],
    ["calendar", "日历", "产品评审", "15:30 – 16:00 · 会议室 2", "13:50"],
  ],
};
const views = {
  home: "桌面",
  launch: "启动菜单",
  list: "应用列表",
  quick: "控制中心",
  notice: "通知中心",
  calendar: "日历与日程",
  settings: "全局设置",
  ubuntu: "Ubuntu / Linux",
  wallpaper: "桌面背景",
  tasks: "同应用多窗口",
  widgets: "桌面小组件",
  context: "右键菜单",
  sound: "声音输出",
  windows: "分屏窗口",
};
let runningWindows = {},
  z = 3,
  dialog = "",
  ctx = "",
  toastTimer,
  confirmTimer,
  month = 11,
  year = 2026,
  day = 17;
const dpr = () =>
  S.scale || [1, 1, 1, 1.25, 1.6, 2, 1.25, 1, 1, 1, 1.5][S.size];
const physical = () => {
  const size = external() && sizes[S.size][1] ? sizes[S.size].slice(1) : dual.autoSize;
  return dual.mode === "wired" && ["90°", "270°"].includes(S.rotation)
    ? [size[1], size[0]]
    : size;
};
function fit() {
  if (
    S.scale &&
    (physical()[0] / S.scale < 320 || physical()[1] / S.scale < 420)
  )
    S.scale = 0;
  let [w, h] = physical(),
    scale = dpr(),
    zoom = Math.min(dual.viewport[0] / w, dual.viewport[1] / h) * scale;
  let style = $("stage").style;

  style.width = w / scale + "px";
  style.height = h / scale + "px";
  style.setProperty("--zoom", zoom);
  for (let win of Object.values(runningWindows)) constrain(win);
}
const isMobile = () => $("stage").clientWidth < 640;
const time = () => (S.clock ? "14:32" : "2:32 PM");
function theme() {
  root.classList.toggle("dark", S.dark);
  root.classList.toggle("compact", S.density === "compact");
  applyWall();
}

const appIds = () => [
  ...new Set(Object.values(runningWindows).map((w) => w.app)),
];
const idsFor = (app) =>
  Object.keys(runningWindows).filter((id) => runningWindows[id].app === app);
const multi = (app) =>
  !["calendar", "weather", "mac", "settings", "music"].includes(app);
function windowTitle(w) {
  if (w.app === "files") return w.folder;
  if (w.app === "note" || w.app === "text")
    return w.note.trim().split("\n")[0]?.slice(0, 32) || "未命名";
  return apps[w.app][0];
}
function taskIcon(app) {
  const ids = idsFor(app),
    count = ids.length,
    active = ids.includes(S.active),
    group = count > 1;
  const open = group && S.menu === "tasks" && ctx === app;
  return taskButton(app,count,active,open);
}
function windowPicker() {
  const ids = idsFor(ctx);
  return panel(
    `<div class="row taskhead">${icon(ctx)}<b>${apps[ctx][0]}</b><span class="sublabel">${ids.length} 个窗口</span>${fill}${panelIcon("new:" + ctx, "plus", "新建窗口", 18)}</div><hr>` +
      ids
        .map((id) => {
          const w = runningWindows[id],
            title = esc(windowTitle(w)),
            status = w.hidden
              ? "已最小化"
              : id === S.active
                ? "当前窗口"
                : "已打开";
          return `<div class="row taskrow">${panelButton("switch:" + id, `<span class="number">${w.num}</span><span class="fill"><b class="ell">${title}</b><small>${status}</small></span>${tick(id === S.active)}`, "menurow fill " + (id === S.active ? "on" : ""), "切换到 " + windowTitle(w) + " · " + w.num)}${panelIcon("dismisswin:" + id, "x", "关闭第 " + w.num + " 个窗口", 16)}</div>`;
        })
        .join(""),
    "taskmenu left",
  );
}

function renderBar() {
  const oldScroll = $("running")?.scrollLeft || 0;
  const unread = visibleNotices().filter((n) => !n.read).length;
  $("bar").innerHTML =
    panelButton(
      "menu:launch",
      mark,
      "word " + (S.menu === "launch" ? "on" : ""),
      "启动菜单",
    ) +
    sep +
    '<nav id="running" aria-label="运行中的应用">' +
    appIds().map(taskIcon).join("") +
    "</nav>" +
    panelButton(
      "menu:input",
      S.lang,
      "wideOnly",
      S.lang === "中" ? "输入法 · 中文拼音" : "输入法 · English US",
    ) +
    `<span class="wifiStatus hideSmall" role="img" aria-label="Wi-Fi · ${esc(S.net)} · 由 Android 管理">${I("wifi", 18)}</span>` +
    panelIcon(
      "menu:sound",
      soundIcon(),
      dual.fixed
        ? "媒体音量 · 由输出设备控制"
        : S.vol
          ? "媒体音量 · " + S.vol + "%"
          : "媒体音量 · 静音",
      18,
      "wideOnly",
    ) +
    panelButton(
      "menu:battery",
      `${I("battery-full", 21)}${S.battery ? "86%" : ""}`,
      "battery hideSmall",
      "手机电池 · 86%",
    ) +
    sep +
    panelIcon(
      "menu:notice",
      S.dnd ? "bell-off" : "bell",
      "通知中心" +
        (S.dnd ? " · 免打扰" : "") +
        (unread ? " · " + unread + " 条未读" : ""),
      18,
      (unread && !S.dnd ? "badge " : "") + (S.menu === "notice" ? "on" : ""),
    ) +
    panelButton(
      "menu:calendar",
      `<span class="dateFull">12月17日 &nbsp;周四</span>${time()}`,
      "time",
      "日历与日程",
    ) +
    panelIcon(
      "menu:quick",
      "sliders-horizontal",
      "控制中心",
      18,
      S.menu === "quick" ? "on" : "",
    );
  $("design").innerHTML =
    ib("theme", S.dark ? "sun" : "moon", S.dark ? "切换浅色" : "切换深色", 17) +
    sep +
    button(
      "menu:preview",
      I("monitor", 16) + "<span>预览</span>" + I("chevron-down", 13),
      "",
      "预览设置 · P",
    );
  const bar = $("running");
  for (const entry of $("bar").querySelectorAll('[data-a^="menu:"]')) {
    const expanded = entry.dataset.a === "menu:" + S.menu;
    entry.classList.toggle("on", expanded);
    entry.setAttribute("aria-expanded", String(expanded));
  }
  bar.scrollLeft = oldScroll;
  const active = bar.querySelector(".task.on") || bar.querySelector(".focused");
  if (active && bar.scrollWidth > bar.clientWidth) {
    const left = active.offsetLeft,
      right = left + active.offsetWidth;
    if (left < bar.scrollLeft) bar.scrollLeft = left;
    else if (right > bar.clientWidth + bar.scrollLeft)
      bar.scrollLeft = right - bar.clientWidth;
  }
}
function weather() {
  return `<div><div class="clockface">${time()}</div><div class="date">12月17日 &nbsp; 星期四</div></div>`;
}
const music = () =>
  `<div class="row"><div class="cover"></div><div class="fill"><b>${S.song ? "Blue Hour" : "Sea of Clouds"}</b><small>Spotify · 海岸电台</small></div>${ib("prev", "skip-back", "上一首", 16)}${ib("play", S.playing ? "pause" : "play", S.playing ? "暂停" : "播放", 19)}${ib("next", "skip-forward", "下一首", 16)}</div>`;
function widgets() {
  $("widgets").innerHTML = S.widgets
    .map((k) =>
      k === "weather"
        ? `<button data-a="menu:calendar" data-widget="weather" class="weather" aria-label="时钟与日期" title="时钟与日期">${weather()}</button>`
        : `<div class="widget" data-widget="${k}">${k === "music" ? music() : button("menu:calendar", I("calendar-days", 25) + "<div>产品评审<small>15:30 – 16:00 · 会议室 2</small></div>", "agenda")}</div>`,
    )
    .join("");
  positionWidgets();
}
const switcher = (key) =>
  `<span class="switch ${S[key] ? "yes" : ""}" aria-label="${S[key] ? "开启" : "关闭"}"></span>`;
const toggle = (key, i, t, hint) =>
  row("toggle:" + key, i, t, switcher(key), hint).replace(
    "<button ",
    `<button role="switch" aria-checked="${!!S[key]}" `,
  );
const title = (t, extra = "") =>
  `<div class="split heading"><h2>${t}</h2>${extra}</div>`;
const panel = (html, cls = "") => `<div class="pop ${cls}">${html}</div>`;
const pageSize = () =>
  $("stage").clientWidth < 490
    ? $("stage").clientHeight < 510
      ? 12
      : 16
    : $("stage").clientHeight < 645
      ? 12
      : 18;
const appList = () =>
  Object.keys(apps).filter(
    (k) =>
      (S.linux || apps[k][1] !== "Linux") &&
      (S.category === "全部" ||
        (S.category === "收藏" && dual.favorites.includes(k)) ||
        apps[k][1] === S.category) &&
      [apps[k][0], apps[k][1], k]
        .join(" ")
        .toLowerCase()
        .includes(S.q.trim().toLowerCase()),
  );
function catalog() {
  let keys = appList(),
    n = S.list ? 99 : pageSize(),
    cnt = Math.ceil(keys.length / n);
  S.page = Math.max(0, Math.min(Math.max(0, cnt - 1), S.page));
  $("results").innerHTML = keys.length
    ? `<div class="${S.list ? "listmode" : S.category === remoteCategory ? "grid remoteApps" : "grid"}">${keys
        .slice(S.page * n, S.page * n + n)
        .map((k) =>
          panelButton(
            "open:" + k,
            icon(k) +
              `<span class="ell">${apps[k][0]}${S.list ? `<small>${apps[k][1]}</small>` : ""}</span>`,
            "",
            apps[k][0] + " · " + apps[k][1],
          ),
        )
        .join("")}</div>`
    : !S.linux && S.category === "Linux"
      ? `<div class="empty">${I("terminal", 29)}Ubuntu · ${ubuntuStatus()}${panelButton("settings:ubuntu", "管理 Ubuntu", "on")}</div>`
      : S.category === "收藏" && !S.q
        ? `<div class="empty">${I("star", 29)}暂无可用的收藏应用${panelButton("cat:全部", "浏览所有应用", "on")}</div>`
        : `<div class="empty">${I("search", 29)}没有找到应用${panelButton("resetQuery", "清除筛选", "on")}</div>`;
  $("pager").innerHTML =
    cnt > 1
      ? Array.from({ length: cnt }, (_, i) =>
          panelButton(
            "page:" + i,
            "<i></i>",
            i === S.page ? "current" : "",
            "第 " + (i + 1) + " 页",
          ),
        ).join("")
      : "";
  $("results").scrollTop = 0;
}
function launch() {
  return panel(
    `<div class="launchTop"><label class="find">${I("search", 20)}<input autocomplete="off" type="search" id="query" aria-label="搜索应用" value="${esc(S.q)}" placeholder="搜索应用"><kbd>⌘ F</kbd></label><div class="filters">${["全部", "收藏", "Android", "Linux", remoteCategory].map((k) => panelButton("cat:" + k, k, "chip " + (k === S.category ? "active" : ""))).join("")}${fill}<div class="switcher">${panelIcon("grid", "layout-grid", "网格视图", 16, S.list ? "" : "selected")}${panelIcon("list", "list", "列表视图", 17, S.list ? "selected" : "")}</div></div></div><div class="catalog" id="results"></div><div class="pages" id="pager"></div><div class="launchFoot"><span class="device">${I("smartphone", 17)}Xiaomi 15 Ultra</span>${fill}${panelIcon("menu:widgets", "blocks", "桌面小组件")}${panelIcon("settings:display", "settings", "全局设置")}${sep}${panelIcon("confirm:exit", "power", "结束桌面")}</div>`,
    "launch left",
  );
}

const arrow = I("chevron-right", 16),
  tick = (k) => (k ? I("check", 17) : "");
const soundIcon = () => (dual.fixed || S.vol ? "volume-2" : "volume-x");
const range = (key, i, label) =>
  key === "vol" && dual.fixed
    ? `<div class="row">${I("volume-2")}<span>此设备使用固定音量<small>请在输出设备上调节</small></span></div>`
    : `<label class="row range" title="${label}">${I(i, 18)}<input type="range" min="0" max="100" aria-label="${label}" data-range="${key}" value="${S[key]}"><span>${S[key]}%</span></label>`;
const card = (h) => `<div class="card">${h}</div>`;

const idleControl = () =>
  setting(
    "空闲后调暗",
    pick("idleMinutes", [
      [1, "1 分钟"],
      [5, "5 分钟"],
      [10, "10 分钟"],
      [15, "15 分钟"],
      [0, "永不"],
    ]),
    "仅调暗手机上的 xdesx 窗口",
  );
const mediaControl = () =>
  `<div class="mediaControl"><div class="split"><b>媒体音量</b>${button("menu:sound", esc(S.out) + I("chevron-right", 14), "muted", "选择音频输出")}</div>${range("vol", S.vol ? "volume-2" : "volume-x", "媒体音量")}</div>`;
const quick = () =>
  panel(
    title("控制中心", ib("settings:display", "settings", "全局设置")) +
      `<div class="quick">${[
        ["toggle:dnd", "bell-off", "桌面免打扰"],
        ["toggle:battery", "battery-medium", "电量百分比"],
      ]
        .map(([action, i, t]) => {
          const key = action.slice(7);
          return `<div class="tile ${S[key] ? "active" : ""}">${button(action, I(i, 19) + `<span class="fill">${t}<small>${S[key] ? "已开启" : "已关闭"}</small></span>`)}</div>`;
        })
        .join("")}</div>` +
      card(mediaControl()) +
      row("settings:input", "touchpad", "触摸板设置", arrow),
    "controls",
  );
const visibleNotices = () =>
  S.notifications.filter(([k]) =>
    apps[k][1] === "Android"
      ? S.android && S.portal && S.noticeReady
      : apps[k][1] !== "Linux" || S.linux,
  );

function notice() {
  const current = visibleNotices(),
    groups = new Map();
  for (const n of current) {
    if (!groups.has(n[0])) groups.set(n[0], []);
    groups.get(n[0]).push(n);
  }
  const list = [...groups]
    .map(([app, rows]) => {
      const multiple = rows.length > 1,
        fold = multiple && dual.folded.has(app),
        shown = fold ? [rows.find((n) => !n.read) || rows[0]] : rows;
      return `<div class="card mini"><div class="row">${icon(app)}<b>${rows[0][1]}</b>${multiple ? button("fold:" + app, fold ? `展开 ${rows.length} 条` : "收起", "muted") : ""}${fill}${multiple && rows.some((n) => !n.pinned) ? ib("clearGroup:" + app, "trash-2", "清除该应用通知", 16) : ""}</div>${shown
        .map((n) => {
          const i = S.notifications.indexOf(n),
            [, , h, b, t] = n;
          const text = S.previewText
            ? h + "<small>" + b + "</small>"
            : "内容已隐藏";
          return `<div class="notice12">${button("readOpen:" + i, `<span>${n.read ? "" : "<i></i>"}${text}</span>`, "message", (n.read ? "已读" : "未读") + " · " + (S.previewText ? h : "内容已隐藏"))}<small>${t}</small>${n.read ? "" : ib("read:" + i, "check", "标为已读", 15)}${n.pinned ? '<small title="正在进行的通知">保留</small>' : ib("dismiss:" + i, "x", "清除此通知", 16)}</div>`;
        })
        .join("")}</div>`;
    })
    .join("");
  return panel(
    title("通知中心", ib("settings:notify", "settings", "通知设置")) +
      toggle(
        "dnd",
        "bell-off",
        "桌面免打扰",
        "隐藏桌面通知提示，手机不受影响",
      ) +
      (S.android && !S.portal
        ? row(
            "pref:portal",
            "smartphone",
            "允许访问手机通知",
            arrow,
            "尚未授权，仅显示桌面通知",
          )
        : S.android && !S.noticeReady
          ? row(
              "pref:rebind",
              "refresh-cw",
              "重新连接通知服务",
              arrow,
              "手机通知服务已断开",
            )
          : "") +
      (list
        ? `<div class="split"><h4>今天 · ${current.length}</h4>${fill}${current.some((n) => !n.read) ? button("readAll", "全部标为已读", "muted") : ""}${current.some((n) => !n.pinned) ? button("clear", current.some((n) => n.pinned) ? "清除可移除项" : "全部清除", "muted") : ""}</div>` +
          list
        : `<div class="empty">${I("bell", 36)}${S.android && S.portal && S.noticeReady ? "暂无通知" : "暂无桌面通知"}</div>`),
  );
}
function calendar() {
  let first = (new Date(year, month, 1).getDay() + 6) % 7,
    days = new Date(year, month + 1, 0).getDate(),
    event = day === 17 && year === 2026 && month === 11;
  return panel(
    title(
      `${year}年 ${month + 1}月`,
      `<div class="row">${ib("month:-1", "chevron-left", "上个月")}${button("today", "今天", "on")}${ib("month:1", "chevron-right", "下个月")}</div>`,
    ) +
      `<div class="calendar">${[..."一二三四五六日"].map((x) => `<span>${x}</span>`).join("")}${"<i></i>".repeat(first)}${Array.from({ length: days }, (_, n) => button("day:" + (n + 1), n + 1, n + 1 === day ? "primary" : "")).join("")}</div><hr><h4>${month + 1}月${day}日日程</h4>` +
      card(
        event
          ? row(
              "open:note",
              "calendar-days",
              "产品评审",
              arrow,
              "15:30 – 16:00 · 会议室 2",
            )
          : "<p>当天没有安排</p>",
      ),
  );
}
const sizeSelect = () =>
  choose(
    "size",
    sizes.map(([n, w, h], i) => [i, n + (w ? ` · ${w} × ${h}` : "")]),
    S.size,
  );
const scaleSelect = (percent = false) =>
  choose(
    "scale",
    (percent
      ? [0, 1, 1.25, 1.5, 1.75, 2, 2.5, 3]
      : [0, 1, 1.25, 1.33, 1.5, 1.6, 1.75, 2, 2.5, 3]
    )
      .filter(
        (v) =>
          percent ||
          !v ||
          (physical()[0] / v >= 320 && physical()[1] / v >= 420),
      )
      .map((v) => [
        v,
        v ? (percent ? Math.round(v * 100) + "%" : v + "×") : "自动",
      ]),
    S.scale,
  );
const setting = (t, control, hint = "") =>
  `<div class="setting"><div class="fill">${t}${hint ? `<small>${hint}</small>` : ""}</div>${control}</div>`;

function preview() {
  return panel(
    title("设计预览", ib("close", "x", "关闭")) +
      `<div class="themePair">${["浅色", "深色"].map((t, i) => button("skin:" + i, `<i class="${i ? "night" : "day"}"></i>${t} ${tick(i === +S.dark)}`, i === +S.dark ? "on" : "")).join("")}</div>` +
      setting("分辨率", sizeSelect()) +
      setting(
        "界面大小",
        scaleSelect(),
        Math.round($("stage").clientWidth) +
          " × " +
          Math.round($("stage").clientHeight) +
          " 逻辑像素",
      ) +
      `<hr><h4>切换场景</h4><div class="scenes">${Object.entries(views)
        .map(([v, n]) => button("scene:" + v, n))
        .join(
          "",
        )}</div><hr><div class="split"><small>P 预览　D 明暗　Esc 返回</small>${button("reset", "重置", "muted")}</div>`,
    "bottom",
  );
}
const audioHint = `<p class="footnote">未连接 Shizuku 时，仅尝试切换 xdesx 播放的声音。实际输出由 Android 决定。</p>`;
const popups = {
  launch,
  quick,
  notice,
  calendar,
  preview,

  sound: () =>
    panel(
      title(
        "媒体音量",
        dual.fixed ? "" : ib("mute", soundIcon(), S.vol ? "静音" : "取消静音"),
      ) +
        range("vol", S.vol ? "volume-2" : "volume-x", "媒体音量") +
        hd("首选音频输出") +
        card(
          audioRoutes()
            .map((x, i) =>
              row(
                "audio:" + x,
                {
                  系统默认: "volume-2",
                  外接显示器: "monitor",
                  手机扬声器: "smartphone",
                  "Buds Pro": "headphones",
                }[x],
                x,
                tick(S.out === x),
              ),
            )
            .join(""),
        ) +
        audioHint,
    ),
  input: () =>
    panel(
      row("lang:中", "keyboard", "中文 · 拼音", tick(S.lang === "中")) +
        row("lang:EN", "keyboard", "English · US", tick(S.lang === "EN")) +
        "<hr>" +
        row("settings:input", "settings", "输入与触摸板", arrow),
      "narrow",
    ),
  battery: () =>
    panel(
      title("手机电池", I("battery-full", 27)) +
        `<div class="batteryBig">86%</div><p>正在使用电池 · Xiaomi 15 Ultra</p>` +
        toggle("battery", "battery-medium", "显示电量百分比") +
        row("settings:energy", "settings", "性能与电源", arrow),
    ),
  weather: () =>
    panel(
      title("柏林 · 18°", I(S.dark ? "cloud-moon" : "cloud-sun", 30)) +
        "<p>多云　最高 21°　最低 13°</p>" +
        card(
          `<div class="split">${["15:00", "16:00", "17:00", "18:00", "19:00"].map((x, i) => `<div class="vstack center"><small>${x}</small>${I(["sun", "cloud-sun", "cloud", "cloud", "cloud-moon"][i])}<b>${19 - i}°</b></div>`).join("")}</div>`,
        ) +
        row("menu:widgets", "blocks", "管理小组件", arrow),
    ),
  context: () =>
    panel(
      row("menu:launch", "layout-grid", "所有应用") +
        row("menu:widgets", "blocks", "添加小组件") +
        row("settings:wallpaper", "wallpaper", "桌面背景") +
        "<hr>" +
        row("home", "panels-top-left", "显示桌面") +
        row("settings:display", "monitor", "显示设置") +
        row(
          "menu:preview",
          "sliders-horizontal",
          "设计预览",
          I("chevron-right", 15),
        ),
      "narrow left",
    ),
  appctx: () => {
    const ids = idsFor(ctx),
      android = apps[ctx][1] === "Android";
    return panel(
      row("open:" + ctx, "arrow-up-right", "打开" + apps[ctx][0]) +
        (multi(ctx) ? row("new:" + ctx, "plus", "新建窗口") : "") +
        row(
          "fav:" + ctx,
          "star",
          dual.favorites.includes(ctx) ? "取消收藏" : "添加到收藏",
        ) +
        (ids.length > 1
          ? row(
              "task:" + ctx,
              "panels-top-left",
              "切换窗口",
              String(ids.length),
            )
          : ids.length
            ? row("quit:" + ids[0], "x", "关闭窗口")
            : "") +
        (android || apps[ctx][1] === "Linux"
          ? "<hr>" +
            row("full:" + ctx, "maximize", "全屏打开") +
            row(
              "options:" + ctx,
              "scaling",
              android ? "应用属性" : "兼容性与标题栏",
              arrow,
              android
                ? (S.appOptions[ctx]?.mode || "默认") +
                    " · " +
                    (S.appOptions[ctx]?.size || 100) +
                    "%"
                : "应用兼容性配置",
            )
          : "") +
        (apps[ctx][1] === "Linux"
          ? "<hr>" + row("settings:ubuntu", "terminal", "Ubuntu / Linux", arrow)
          : ""),
      "narrow",
    );
  },
  switcher: () =>
    panel(
      title("切换窗口", ib("close", "x", "关闭")) +
        (Object.keys(runningWindows)
          .map((k) =>
            row(
              "switch:" + k,
              apps[runningWindows[k].app][1] === "Linux"
                ? "terminal"
                : "panels-top-left",
              esc(
                apps[runningWindows[k].app][0] +
                  " · " +
                  windowTitle(runningWindows[k]),
              ),
              k === S.active ? I("check") : "",
            ),
          )
          .join("") || "<p>没有打开的窗口</p>") +
        row("home", "panel-bottom", "显示桌面"),
      "left",
    ),
  tasks: windowPicker,

  widgets: () =>
    panel(
      title("桌面小组件", ib("close", "x", "关闭")) +
        (S.locked
          ? "<p>位置已锁定。关闭「锁定小组件位置」后可拖动。</p>"
          : "<p>拖动小组件即可调整位置。</p>") +
        [
          ["weather", "时钟与日期", "4 × 2"],
          ["calendar", "今日日程", "4 × 1"],
          ["music", "音乐播放", "4 × 1"],
        ]
          .map(([k, t, size]) =>
            card(
              `<div class="row mini">${icon(k)}<div class="fill">${t}<small>${size}</small></div>${button("widget:" + k, S.widgets.includes(k) ? "移除" : "添加", S.widgets.includes(k) ? "muted" : "on")}</div>`,
            ),
          )
          .join("") +
        toggle("smallWeather", "scaling", "紧凑时钟") +
        toggle("locked", "lock-keyhole", "锁定小组件位置") +
        row("pref:arrange", "rotate-ccw", "还原小组件位置") +
        "<small>在设备上首次添加时，需要在手机上确认授权。此处仅演示布局。</small>",
      "left",
    ),
  snap: () =>
    panel(
      row("snap:left", "panel-left", "贴靠左半屏") +
        row("snap:right", "panel-right", "贴靠右半屏") +
        [
          ["top-left", "左上"],
          ["top-right", "右上"],
          ["bottom-left", "左下"],
          ["bottom-right", "右下"],
        ]
          .map(([pos, name]) => row("snap:" + pos, "grid-3x3", name + "角"))
          .join("") +
        (runningWindows[S.active]?.oversize
          ? row("shiftWindow", "move-horizontal", "移动到另一侧")
          : "") +
        row("top", "pin", runningWindows[S.active]?.top ? "取消置顶" : "置顶") +
        (apps[runningWindows[S.active]?.app]?.[1] === "Linux"
          ? row(
              "systemFrame:" + runningWindows[S.active].app,
              "panels-top-left",
              "使用系统标题栏",
              tick(!!S.appOptions[runningWindows[S.active].app]?.title),
            )
          : "") +
        row("full", "expand", "全屏") +
        row("snap:max", "maximize", "最大化") +
        row("snap:free", "minimize-2", "还原窗口"),
      "narrow",
    ),
};
function popup() {
  updateTarget();
  $("popup").innerHTML = popups[S.menu]?.() || "";
  if (S.menu === "launch") catalog();
  if ($("query")) $("query").setSelectionRange(S.q.length, S.q.length);
  const clock = $("widgets").querySelector(".weather"),
    pane = $("popup").firstChild;
  if (clock) {
    clock.style.visibility = "";
    if (pane && S.menu !== "launch") {
      const a = clock.getBoundingClientRect(),
        b = pane.getBoundingClientRect();
      if (
        a.left < b.right &&
        a.right > b.left &&
        a.top < b.bottom &&
        a.bottom > b.top
      )
        clock.style.visibility = "hidden";
    }
  }
  if (S.menu === "preview" && $("stage").clientHeight < 855)
    $("popup").firstChild.classList.add("dense");
  if (
    [
      "input",
      "sound",
      "battery",
      "calendar",
      "notice",
      "tasks",
    ].includes(S.menu)
  ) {
    const anchor = $("bar").querySelector(
        '[data-a="' +
          (S.menu === "tasks" ? "task:" + ctx : "menu:" + S.menu) +
          '"]',
      ),
      p = $("popup").firstChild;
    if (anchor?.offsetWidth) {
      p.style.left =
        Math.max(
          9,
          Math.min(
            S.menu === "tasks"
              ? anchor.offsetLeft +
                  $("running").offsetLeft -
                  $("running").scrollLeft
              : anchor.offsetLeft + anchor.offsetWidth / 2 - p.offsetWidth / 2,
            $("stage").clientWidth - p.offsetWidth - 12,
          ),
        ) + "px";
      p.style.right = "auto";
    }
  }
  if (["context", "appctx", "snap"].includes(S.menu) && S.point) {
    let v = $("popup").firstChild,
      [x, y] = S.point;
    v.style.left =
      Math.max(6, Math.min(x, $("stage").clientWidth - v.offsetWidth - 8)) +
      "px";
    v.style.top =
      Math.max(44, Math.min(y, $("stage").clientHeight - v.offsetHeight - 8)) +
      "px";
  }
}

const tabs = {
  display: ["monitor", "显示"],
  style: ["palette", "外观与语言"],
  wallpaper: ["wallpaper", "桌面背景"],
  ubuntu: ["terminal", "Ubuntu / Linux"],
  windows: ["panels-top-left", "桌面与窗口"],
  input: ["mouse", "输入与触摸板"],
  audio: ["volume-2", "声音"],
  notify: ["bell", "通知"],
  energy: ["battery-medium", "性能与电源"],
  about: ["info", "关于与诊断"],
};
Object.assign(S, {
  speed: 55,
  scroll: 45,
  restore: true,
  previewText: true,
  android: true,
  ratio: 1,

  note: "产品评审\n\n15:30 – 16:00 · 会议室 2\n\n检查外接屏下的窗口布局和小组件。",
});
const hd = (k) => `<h4>${k}</h4>`;
const renderSize = () =>
  physical()
    .map((x) => Math.round(x * S.ratio))
    .join(" × ");
function settings() {
  const sections = {
    display: displayPage,
    style: stylePage,
    wallpaper: wallpaperPage,
    ubuntu: ubuntuPage,
    windows: windowPage,
    input: inputPage,
    audio: () =>
      card(
        setting("首选音频输出", pick("out", audioRoutes())) +
          range("vol", soundIcon(), "媒体音量"),
      ) +
      audioHint,
    notify: () =>
      card(
        toggle(
          "dnd",
          "bell-off",
          "桌面免打扰",
          "隐藏桌面通知提示，手机不受影响",
        ) +
          toggle("android", "smartphone", "显示 Android 通知") +
          toggle(
            "previewText",
            "eye",
            "显示通知内容",
            S.previewText ? "显示标题和摘要" : "隐藏标题和摘要",
          ) +
          row(
            "pref:portal",
            "smartphone",
            "手机通知访问设置",
            arrow,
            !S.portal
              ? "未授权"
              : !S.noticeReady
                ? "已授权 · 服务未连接"
                : "已授权",
          ),
      ),
    energy: energyPage,
    about: aboutPage,
  };
  return `<div class="rail"><h2>设置</h2>${Object.entries(tabs)
    .map(([k, [i, t]]) =>
      button("tab:" + k, I(i, 19) + t, "menurow " + (S.tab === k ? "on" : "")),
    )
    .join("")}</div><div class="detail"><div class="shortnav">${choose(
    "tab",
    Object.entries(tabs).map(([k, v]) => [k, v[1]]),
    S.tab,
  )}</div><h2>${tabs[S.tab][1]}</h2>${sections[S.tab]()}</div>`;
}
function content(w) {
  const k = w.app;
  if (k === "settings") return settings();
  if (k === "profilesTool") return linuxProfileView();
  if (k === "mac" && (!S.mac || w.manageDevices))
    return `<div class="detail macDevices"><div class="split"><h2>我的 Mac</h2>${S.mac ? button("macResume", "返回共享", "on") : ""}</div>
      ${hd("已保存 " + macHosts.length + " 台设备")}
      ${card(desktopDevices() + row("confirm:mac", "plus", "添加 Mac"))}
      <section class="macGuide" aria-label="Mac 屏幕共享连接说明">
        <div>
          <h3>仅支持「高性能」屏幕共享</h3>
          <p>Mac 需搭载 Apple 芯片，运行 <span>macOS Sonoma 14</span> 或更高版本。</p>
          <p>每台 Mac 同时只能开启一个高性能会话。建议使用低延迟的有线网络。</p>
        </div>
        <div>
          <h3>如何连接</h3>
          <ol>
            <li>在 Mac 上打开「系统设置 → 通用 → 共享」。</li>
            <li>开启「屏幕共享」，点详情按钮，允许你的 Mac 账户访问。</li>
            <li>点「添加 Mac」，填写地址和账户。保存后点「连接」。</li>
          </ol>
        </div>
      </section></div>`;
  if (k === "mac")
    return `<div class="showcase">${icon(k)}<h2>${esc(S.host || "Mac")}</h2><p>屏幕共享 · ${dual.macMode || "自动分辨率"} · 模拟连接</p>${button("full", "进入全屏", "on")}${button("macDevices", "管理设备", "muted")}${button("macPanel", "切换或断开连接", "muted")}</div>`;
  if (k === "files")
    return `<div class="rail">${["主目录", "文档", "下载", "图片", "共享文件夹"].map((n, i) => button("folder:" + n, I(["folder", "file-text", "download", "image", "share-2"][i]) + n, "menurow " + (n === w.folder ? "on" : ""))).join("")}</div><div class="detail"><div class="split"><h2>${w.folder}</h2>${w.folder !== "主目录" ? ib("folder:主目录", "arrow-left", "返回") : ""}</div><div class="files">${(w.folder === "主目录" ? ["文档", "下载", "图片", "共享文件夹"] : []).map((x) => button("folder:" + x, icon("files") + x)).join("")}${w.folder !== "文档" ? button("open:photos", '<div class="cover"></div>弧光.png') : ""}${button("open:note", icon("note") + "评审记录.txt")}</div></div>`;
  if (k === "term")
    return `<div class="terminal">Ubuntu 26.04 LTS · ARM64\n\nxdesk@ubuntu:~$ uname -m\naarch64\n\nxdesk@ubuntu:~$ ls\nDesktop   Documents   Downloads   Pictures\n\nxdesk@ubuntu:~$ ▋</div>`;
  if (k === "note" || k === "text")
    return `<textarea class="notearea" aria-label="便签内容">${esc(w.note)}</textarea>`;
  if (k === "photos") return `<div class="photo"></div>`;
  if (k === "music")
    return `<div class="showcase">${icon(k)}<h2>Spotify</h2>${card(music())}</div>`;
  const pref = w.appSettings;
  const desc =
    apps[k][1] === "Android" && pref?.size
      ? esc(pref.mode) +
        " · " +
        pref.size +
        "% · " +
        (pref.follow ? "跟随桌面缩放" : pref.dpi + " DPI")
      : apps[k][1] + " 应用窗口示意";
  return `<div class="showcase">${icon(k)}<h2>${apps[k][0]}</h2><p>${desc}</p>${button("menu:snap", "调整窗口", "on pill")}</div>`;
}
const bounds = () => ({
  w: $("stage").clientWidth,
  h: $("stage").clientHeight - 42,
});
function windowLayout() {
  return new Map(Object.values(runningWindows).map((win) => {
    const { x, y, w, h, snap } = win;
    return [win, { x, y, w, h, snap }];
  }));
}
function constrain(w) {
  const { w: W, h: H } = bounds();
  if (w.snap === "free") {
    w.snap = "";
    w.w = Math.min(800, W - 40);
    w.h = Math.min(530, H - 32);
    w.x = (W - w.w) / 2;
    w.y = 42 + (H - w.h) / 2;
  }
  if (w.snap) {
    const half = w.snap !== "max" && W >= 700,
      quarter = half && H >= 430 && w.snap.includes("-"),
      right = w.snap.endsWith("right"),
      bottom = w.snap.startsWith("bottom");
    Object.assign(w, {
      x: half && right ? Math.ceil(W / 2) : 0,
      y: 42 + (quarter && bottom ? Math.ceil(H / 2) : 0),
      w: half ? (right ? Math.floor : Math.ceil)(W / 2) : W,
      h: quarter ? (bottom ? Math.floor : Math.ceil)(H / 2) : H,
    });
  }
  if (w.oversize) {
    w.w = Math.max(w.w, 800);
    w.h = Math.max(w.h, 480);
    w.x = Math.max(Math.min(0, W - w.w), Math.min(w.x, Math.max(0, W - w.w)));
    w.y = Math.max(42, Math.min(w.y, H));
    return;
  }
  w.w = Math.min(W, Math.max(w.w, 315));
  w.h = Math.min(H, Math.max(w.h, 215));
  w.x = Math.max(0, Math.min(W - w.w, w.x));
  w.y = Math.max(42, Math.min(42 + H - w.h, w.y));
}
function place(k) {
  let w = runningWindows[k],
    el = $("win-" + k);
  if (!el) return;
  Object.assign(el.style, {
    left: w.x + "px",
    top: w.y + "px",
    width: w.w + "px",
    height: w.h + "px",
    zIndex: w.z + (w.top ? 10000 : 0),
    borderRadius: w.snap ? "0" : "",
  });
  el.dataset.focus = S.active === k;
  if (w.oversize)
    Object.assign(el.querySelector(".caption").style, {
      width: Math.min(bounds().w, w.w) + "px",
      marginLeft: Math.max(0, -w.x) + "px",
    });
}
function windows() {
  for (const el of $("workspace").querySelectorAll(".notearea")) {
    const w = runningWindows[el.closest("[data-window]").dataset.window];
    if (w) w.cursor = [el.selectionStart, el.selectionEnd, el.scrollTop];
  }
  const old = $("win-settings");
  const top = old?.querySelector(".detail")?.scrollTop || 0,
    railTop = old?.querySelector(".rail")?.scrollTop || 0;
  $("workspace").innerHTML = Object.entries(runningWindows)
    .filter(([k, w]) => !w.hidden)
    .map(
      ([k, w]) =>
        `<article id="win-${k}" data-window="${k}" class="window"><div class="caption">${icon(w.app)}<span class="ell">${apps[w.app][0]}${S.appOptions[w.app]?.title ? " · 系统标题栏" : ""}${idsFor(w.app).length > 1 ? " · " + w.num : ""}</span>${ib("snapmenu:" + k, "chevron-down", "窗口布局", 15)}${fill}${windowControls(k, w.snap)}</div><div class="wbody">${content(w)}</div><div class="handle"></div></article>`,
    )
    .join("");
  Object.keys(runningWindows).forEach(place);
  for (const el of $("workspace").querySelectorAll(".notearea")) {
    const w = runningWindows[el.closest("[data-window]").dataset.window];
    const [start, end, scroll] = w.cursor || [
      el.value.length,
      el.value.length,
      0,
    ];
    el.setSelectionRange(start, end);
    el.scrollTop = scroll;
  }
  let detail = $("win-settings")?.querySelector(".detail");
  if (detail) {
    detail.scrollTop = top;
    $("win-settings").querySelector(".rail").scrollTop = railTop;
  }
}
function focus(k) {
  S.active = k;
  if (k) runningWindows[k].z = ++z;
  updateTarget();
  Object.keys(runningWindows).forEach(place);
  renderBar();
}

function showWindow(id, snap) {
  const win = runningWindows[id];
  if (snap !== undefined) win.snap = snap;
  win.hidden = false;
  win.z = ++z;
  S.active = id;
  S.menu = "";
  constrain(win);
}
const androidWindowCount = () =>
  Object.values(runningWindows).filter((w) => apps[w.app][1] === "Android")
    .length;
function openApp(app, snap, create = false) {
  if (["weather", "calendar"].includes(app)) {
    S.menu = app;
    return;
  }
  const ids = idsFor(app);
  if (ids.length && (!create || !multi(app))) {
    const latest = ids.reduce((a, b) =>
      runningWindows[a].z >= runningWindows[b].z ? a : b,
    );
    showWindow(latest, snap);
    return;
  }
  if (
    apps[app][1] === "Android" &&
    S.limit &&
    androidWindowCount() >= S.limit
  ) {
    toast("已达到安卓窗口上限，请关闭窗口或在「性能与电源」里调整");
    return;
  }
  const num = Math.max(0, ...ids.map((id) => runningWindows[id].num)) + 1;
  const id = num === 1 ? app : app + "-" + num;
  const { w, h } = bounds();
  const W = Math.min(
      S.appOptions[app]?.mode === "手机比例"
        ? 390
        : S.appOptions[app]?.mode === "兼容模式"
          ? 600
          : app === "settings"
            ? 912
            : 740,
      w - 56,
    ),
    H = Math.min(app === "settings" ? 670 : app === "mac" ? 540 : 484, h - 30);
  const shift = (ids.length % 5) * 26;
  runningWindows[id] = {
    app,
    num,
    appSettings: { ...S.appOptions[app] },
    w: W,
    h: H,
    x: (w - W) / 2 + shift,
    y: 42 + (h - H) / 2 + shift,
    folder: "主目录",
    note: "",
    snap: !external() || isMobile() ? "max" : "",
  };
  showWindow(id, snap);
}
function hide(k, quit = false) {
  if (k === dual.full) endFull();
  if (quit) {
    if (runningWindows[k]?.app === "mac") S.mac = false;
    delete runningWindows[k];
  } else if (runningWindows[k]) runningWindows[k].hidden = true;
  S.active =
    Object.keys(runningWindows)
      .filter((x) => !runningWindows[x].hidden)
      .sort((a, b) => runningWindows[b].z - runningWindows[a].z)[0] || "";
  S.menu = "";
}
function desktop() {
  endFull();
  Object.values(runningWindows).forEach((w) => (w.hidden = true));
  S.active = "";
  S.menu = "";
}
function scene(k) {
  desktop();
  S.point = null;
  if (k === "oversize") {
    openApp("files");
    Object.assign(runningWindows[S.active], {
      oversize: true,
      snap: "",
      w: 800,
      h: 480,
      x: 0,
      y: 42,
    });
  } else if (k === "tasks") {
    ctx = "files";
    setInstall("ready");
    if (!idsFor(ctx).length) openApp(ctx);
    if (idsFor(ctx).length < 2) {
      openApp(ctx, undefined, true);
      runningWindows[S.active].folder = "下载";
    }
    showWindow(idsFor(ctx)[0]);
    S.menu = "tasks";
  } else if (k === "windows") {
    setInstall("ready");
    openApp("files", "left");
    openApp("term", "right");
    if (bounds().w < 700) toast("屏幕较窄，已改为窗口堆叠");
  } else if (["settings", "ubuntu", "wallpaper"].includes(k)) {
    S.tab = k === "settings" ? "display" : k;
    if (k === "ubuntu") S.ubuntuPage = "system";
    openApp("settings");
  } else if (k === "launch" || k === "list") {
    S.q = "";
    S.category = "全部";
    S.page = 0;
    S.list = k === "list";
    S.menu = "launch";
  } else if (k !== "home") S.menu = k;
}

function render() {
  theme();
  phoneRender();
  fit();
  fitPublicKey();
  renderBar();
  widgets();

  windows();
  popup();
}
function toast(t) {
  clearTimeout(toastTimer);
  $("toast").textContent = t;
  toastTimer = setTimeout(() => ($("toast").textContent = ""), 2400);
}
const messages = {
  exit: [
    "结束桌面？",
    "此操作将关闭所有预览窗口。手机和电脑不受影响。",
    "结束桌面",
  ],

  help: [
    "预览快捷键",
    "P　打开预览设置<br>D　切换明暗主题<br>⌘ / Ctrl + F　搜索应用<br>Esc　关闭浮层<br>右键应用　新建窗口<br>双击标题栏　最大化或还原",
    "知道了",
  ],
  rotation: ["保留外屏旋转？", "", "保留更改"],
  ratio: ["保留显示设置？", "请确认新的渲染分辨率。", "保留更改"],
  widget: [
    "添加 Android 小组件？",
    "实际使用时，请在手机上确认允许 xdesx 显示此小组件。此预览不会申请系统权限。",
    "模拟允许",
  ],
  ended: ["桌面已结束", "这是本地设计预览，实际连接未受影响。", "重新进入"],
};
function modal(k) {
  dialog = k;
  const [t, p, action] = messages[k];
  const timed = k === "ratio" || k === "rotation";
  const detail = k === "rotation" ? `外屏旋转已设为 ${S.rotation}。`
    : k === "ratio" ? `桌面渲染分辨率已切换为 ${renderSize()}。` : p;
  $("dialog").innerHTML =
    `<div class="modal" role="dialog" aria-modal="true" aria-label="${t}"><h2>${t}</h2><p>${detail}${timed ? `<br><span id="seconds">15</span> 秒后将自动恢复。` : ""}</p><div class="actions">${["help", "ended"].includes(k) ? "" : button("cancel", timed ? "恢复" : "取消", "pill")}${button("accept", action, "primary")}</div></div>`;
  $("dialog").querySelector("button").focus();
  if (timed) {
    let s = 15;
    clearInterval(confirmTimer);
    confirmTimer = setInterval(() => {
      if (--s <= 0) finish(false);
      else $("seconds").textContent = s;
    }, 1000);
  }
}
function finish(yes) {
  clearInterval(confirmTimer);
  if (dialog === "ratio" || dialog === "rotation") {
    if (!yes) {
      Object.assign(S, S.previous.values);
      S.previous.layout?.forEach((bounds, win) => Object.assign(win, bounds));
    }
    S.previous = null;
  }
  if (yes) {
    if (dialog === "preference" && acceptPreference() === false) return;
    if (dialog === "exit") {
      runningWindows = {};
      S.mac = false;
      desktop();
      modal("ended");
      return;
    }
    if (dialog === "ended") S.menu = "launch";
    if (dialog === "widget") {
      S.widgets.push(S.add);
      saveDesktop();
      S.menu = "";
      toast("已添加到桌面");
    }
  }
  dialog = "";
  $("dialog").innerHTML = "";
  render();
}
function adjust(key, val) {
  if (
    key === "scale" &&
    +val &&
    (physical()[0] / +val < 320 || physical()[1] / +val < 420)
  ) {
    toast("该倍率下可用空间不足，请先在预览里选择更大分辨率");
    render();
    return;
  }
  if (key === "size" && !external()) {
    switchMode("wired");
    S.menu = "preview";
  }
  if (key === "size") {
    S.scale = 0;
    S.ratio = 1;
  }

  const timed = key === "ratio" || key === "rotation";
  if (timed) S.previous = {
    values: { [key]: S[key], scale: S.scale },
    layout: key === "rotation" ? windowLayout() : null,
  };
  S[key] = ["size", "scale", "ratio", "limit", "idleMinutes"].includes(key)
    ? Number(val)
    : val;
  if (["fitMode", "density"].includes(key)) saveDesktop();
  if (key === "desktopLang") toast("已选择 " + val + "，预览文案保持简体中文");
  render();
  if (key === "tab") $("win-settings").querySelector(".detail").scrollTop = 0;
  if (timed) modal(key);
}
function recoverWindows() {
  for (const w of Object.values(runningWindows)) {
    w.snap = "";
    w.x = (bounds().w - w.w) / 2;
    w.y = 50;
  }
  toast("窗口已移回可见区域");
}
function action(a, e) {
  let [cmd, v] = a.split(":");
  if (
    (dual.page || !dual.service || dual.fault) &&
    !["theme", "cancel", "accept"].includes(cmd)
  )
    return;
  if (dialog && cmd !== "accept" && cmd !== "cancel") return;
  if (profileAction(cmd, v) || extraAction(cmd, v)) return;
  if (cmd === "accept" || cmd === "cancel") {
    finish(cmd === "accept");
    return;
  }
  if (
    ["pref", "part", "wall", "removeKey"].includes(cmd) ||
    (cmd === "toggle" && ["ssh", "lan"].includes(v))
  )
    return preferenceAction(cmd, v);
  if (cmd === "menu") {
    if (v === "snap") S.point = point(e);
    if (v === "preview" && S.menu !== "preview") S.back = S.menu;
    S.menu = S.menu === v ? (v === "preview" ? S.back || "" : "") : v;
    if (S.menu === "launch") {
      S.page = 0;
      S.q = "";
      S.category = "全部";
    }
  } else if (cmd === "close") S.menu = S.menu === "preview" ? S.back || "" : "";
  else if (cmd === "home") desktop();
  else if (cmd === "scene") scene(v);
  else if (cmd === "theme" || cmd === "skin") {
    S.dark = cmd === "theme" ? !S.dark : !!+v;
    S.appearance = S.dark ? "dark" : "light";
  } else if (cmd === "reset") {
    ask(
      "恢复预览默认值？",
      "清除本机预览保存的壁纸副本、小组件布局、应用属性和功能键方案。原始图片不受影响。",
      "恢复默认",
      () => {
        try {
          localStorage.removeItem(prefStorage);
        } catch {}
        pictureStore("delete")
          .catch(() => {})
          .finally(() => location.reload());
      },
    );
    return;
  } else if (cmd === "toggle") {
    S[v] = !S[v];
    if (v === "restore" && !S.restore) dual.layouts = {};
    if (["smallWeather", "locked"].includes(v)) {
      saveDesktop();
    }
  } else if (cmd === "page") S.page = +v;
  else if (cmd === "cat") {
    S.category = v;
    S.page = 0;
  } else if (cmd === "grid" || cmd === "list") {
    S.list = cmd === "list";
    S.page = 0;
  } else if (cmd === "resetQuery") {
    S.q = "";
    S.category = "全部";
  } else if (cmd === "task") {
    const ids = idsFor(v);
    if (ids.length > 1) {
      const close = S.menu === "tasks" && ctx === v;
      ctx = v;
      S.menu = close ? "" : "tasks";
    } else if (ids[0] === S.active) hide(ids[0]);
    else if (ids.length) showWindow(ids[0]);
  } else if (cmd === "switch") showWindow(v);
  else if (cmd === "dismisswin") {
    hide(v, true);
    if (idsFor(ctx).length > 1) S.menu = "tasks";
  } else if (cmd === "open" || cmd === "new") {
    if (!S.linux && apps[v][1] === "Linux") {
      toast("Ubuntu · " + ubuntuStatus());
      S.tab = "ubuntu";
      S.ubuntuPage = "system";
      openApp("settings");
    } else openApp(v, undefined, cmd === "new");
  } else if (cmd === "tab" || cmd === "settings") {
    S.tab = v;
    openApp("settings");
  } else if (cmd === "quit" || cmd === "min") hide(v, cmd === "quit");
  else if (cmd === "max")
    showWindow(v, runningWindows[v].snap ? "free" : "max");
  else if (cmd === "snapmenu") {
    S.active = v;
    S.point = point(e);
    S.menu = "snap";
  } else if (cmd === "snap" && S.active) showWindow(S.active, v);
  else if (cmd === "folder") runningWindows[S.active].folder = v;
  else if (cmd === "recover") recoverWindows();
  else if (cmd === "month") {
    let dt = new Date(year, month + Number(v), 1);
    year = dt.getFullYear();
    month = dt.getMonth();
    day = 1;
  } else if (cmd === "day") day = +v;
  else if (cmd === "today") {
    year = 2026;
    month = 11;
    day = 17;
  } else if (cmd === "audio") S.out = v;
  else if (cmd === "lang") {
    S.lang = v;
    S.menu = "";
  } else if (cmd === "mute") {
    if (S.vol) {
      S.beforeMute = S.vol;
      S.vol = 0;
    } else S.vol = S.beforeMute || 64;
  } else if (cmd === "play") S.playing = !S.playing;
  else if (cmd === "next" || cmd === "prev") S.song = !S.song;
  else if (cmd === "help" || cmd === "confirm") {
    S.menu = "";
    render();
    modal(v || "help");
    return;
  } else if (cmd === "widget") {
    if (S.widgets.includes(v)) {
      S.widgets = S.widgets.filter((x) => x !== v);
      saveDesktop();
    } else {
      S.add = v;
      modal("widget");
      return;
    }
  }
  render();
  if (
    cmd === "tab" ||
    cmd === "settings" ||
    (cmd === "scene" && $("win-settings"))
  )
    $("win-settings").querySelector(".detail").scrollTop = 0;
}
function point(e) {
  const r = $("stage").getBoundingClientRect(),
    f = $("stage").clientWidth / r.width;
  return [(e.clientX - r.left) * f, (e.clientY - r.top) * f];
}
function key(e) {
  if (dual.page || !dual.service || dual.fault) return;
  if (dialog) {
    if (e.key === "Tab") {
      const f = [
        ...$("dialog").querySelectorAll("button,input,textarea,select"),
      ].filter((el) => !el.disabled && el.getClientRects().length);
      e.preventDefault();
      f[
        (f.indexOf(document.activeElement) + (e.shiftKey ? -1 : 1) + f.length) %
          f.length
      ].focus();
    }
    if (e.key === "Escape" && dialog !== "ended")
      finish(false);
    return;
  }
  if (e.key === "Escape") {
    const closedMenu = S.menu;
    S.menu = S.menu === "preview" ? S.back || "" : "";
    renderBar();
    popup();
    if (closedMenu)
      $("bar")
        .querySelector('[data-a="menu:' + closedMenu + '"]')
        ?.focus();
    return;
  }
  if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "f") {
    e.preventDefault();
    S.menu = "launch";
    S.category = "全部";
    S.q = "";
    S.page = 0;
    render();
    $("query").focus();
    return;
  }
  if (S.menu === "launch" && e.key.startsWith("Arrow")) {
    const buttons = [...$("results").querySelectorAll('[data-a^="open:"]')];
    const i = buttons.indexOf(e.target);
    if (
      buttons.length &&
      (i !== -1 || (e.target.id === "query" && e.key === "ArrowDown"))
    ) {
      e.preventDefault();
      const columns = buttons.filter(
        (b) => b.offsetTop === buttons[0].offsetTop,
      ).length;
      const offset = {
        ArrowLeft: -1,
        ArrowRight: 1,
        ArrowUp: -columns,
        ArrowDown: columns,
      }[e.key];
      if (i < 0) buttons[0].focus();
      else if (i + offset < 0 && S.page === 0) $("query").focus();
      else if (buttons[i + offset]) buttons[i + offset].focus();
      else if (
        !S.list &&
        (offset < 0 || S.page + 1 < Math.ceil(appList().length / pageSize()))
      ) {
        S.page += Math.sign(offset);
        catalog();
        const next = $("results").querySelectorAll("button");
        next[offset < 0 ? next.length - 1 : 0]?.focus();
      }
      return;
    }
  }
  if (e.target.id === "query" && e.key === "Enter") {
    let k = appList()[0];
    if (k) action("open:" + k, e);
    return;
  }
  if (
    e.target.matches("input,textarea,select") ||
    e.ctrlKey ||
    e.metaKey ||
    e.altKey
  )
    return;
  if (e.key.toLowerCase() === "p") action("menu:preview", e);
  if (e.key.toLowerCase() === "d") action("theme", e);
  if (S.menu === "launch" && ["ArrowLeft", "ArrowRight"].includes(e.key)) {
    S.page += e.key === "ArrowLeft" ? -1 : 1;
    catalog();
  }
}
document.addEventListener("keydown", key);
document.addEventListener("click", (e) => {
  const b = e.target.closest("[data-a]");
  if (b) {
    action(b.dataset.a, e);
    return;
  }
  if (!dual.page && !dialog && !e.target.closest(".pop") && S.menu) {
    S.menu = "";
    renderBar();
    popup();
  }
});
document.addEventListener("input", (e) => {
  let t = e.target;
  if (t.id === "zone") S.zone = t.value.trim();
  if (t.id === "query") {
    S.q = t.value;
    S.page = 0;
    catalog();
  }
  if (t.dataset.range) {
    S[t.dataset.range] = +t.value;
    for (const match of document.querySelectorAll(
      `[data-range="${t.dataset.range}"]`,
    )) {
      match.value = t.value;
      match.nextElementSibling.textContent = t.value + "%";
      if (t.dataset.range === "vol") {
        const icon = match.previousElementSibling;
        if (icon.dataset.state !== soundIcon()) {
          icon.innerHTML = symbols[soundIcon()];
          icon.dataset.state = soundIcon();
        }
      }
    }
    if (t.dataset.range === "vol") {
      const mute = document.querySelector('[data-a="mute"]');
      if (mute && mute.title !== (S.vol ? "静音" : "取消静音")) {
        mute.title = S.vol ? "静音" : "取消静音";
        mute.setAttribute("aria-label", mute.title);
        mute.querySelector(".ic").innerHTML = symbols[soundIcon()];
      }
    }
  }
  if (t.classList.contains("notearea"))
    runningWindows[t.closest("[data-window]").dataset.window].note = t.value;
});
document.addEventListener("change", (e) => {
  let t = e.target;
  if (t.dataset.select) adjust(t.dataset.select, t.value);
  if (t.dataset.range) {
    renderBar();
    widgets();
  }
});
document.addEventListener("contextmenu", (e) => {
  if (dialog || dual.page || e.target.closest("input,textarea,select")) return;
  e.preventDefault();
  let b = e.target.closest("[data-a]");
  let [c, v] = b?.dataset.a.split(":") || [];
  if ((c === "open" || c === "task") && apps[v]) {
    ctx = v;
    S.menu = "appctx";
  } else if (e.target.closest("#widgets")) S.menu = "widgets";
  else if (e.target.closest(".caption")) {
    S.menu = "snap";
    S.active = e.target.closest("[data-window]").dataset.window;
  } else S.menu = "context";
  S.point = point(e);
  renderBar();
  popup();
});
let drag = null;
document.addEventListener("pointerdown", (e) => {
  const el = e.target.closest("[data-window]");
  if (!el || dialog || dual.page || e.button !== 0) return;
  const k = el.dataset.window;
  focus(k);
  if (e.target.closest("button")) return;
  const resize = e.target.classList.contains("handle");
  if (e.altKey && runningWindows[k].oversize) {
    e.preventDefault();
    runningWindows[k].snap = "";
  }
  if (
    (e.target.closest(".caption") || resize || e.altKey) &&
    !runningWindows[k].snap &&
    e.isTrusted
  ) {
    drag = { k, resize, start: point(e), w: { ...runningWindows[k] } };
    el.setPointerCapture(e.pointerId);
  }
});
document.addEventListener("pointermove", (e) => {
  if (!drag) return;
  const { k, start, w, resize } = drag,
    [x, y] = point(e),
    win = runningWindows[k];
  if (resize) {
    win.w = w.w + x - start[0];
    win.h = w.h + y - start[1];
  } else {
    win.x = w.x + x - start[0];
    win.y = w.y + y - start[1];
  }
  constrain(win);
  place(k);
});
for (const evt of ["pointerup", "pointercancel", "lostpointercapture"])
  document.addEventListener(evt, () => (drag = null));
document.addEventListener("dblclick", (e) => {
  if (e.target.closest(".caption") && !e.target.closest("button"))
    action("max:" + e.target.closest("[data-window]").dataset.window, e);
});
window.addEventListener("resize", () => {
  sizeViews();
  fit();
  fitPublicKey();
  positionWidgets();
  renderBar();
  windows();
  popup();
});
$("bar").addEventListener(
  "wheel",
  (e) => {
    const strip = $("running");
    if (
      strip.contains(e.target) &&
      strip.scrollWidth > strip.clientWidth &&
      Math.abs(e.deltaY) > Math.abs(e.deltaX)
    ) {
      e.preventDefault();
      strip.scrollLeft += e.deltaY;
    }
  },
  { passive: false },
);
initDesktop();
loadKeyProfiles();
mountDual();
installFlowKeys();
const initialView = S.menu;
fit();
openApp("files");
openApp("files", undefined, true);
runningWindows[S.active].folder = "下载";
openApp("wechat");
openApp("term");
scene(Object.hasOwn(views, initialView) ? initialView : "home");
render();

if (opts.get("demo")) scenario(opts.get("demo"));
