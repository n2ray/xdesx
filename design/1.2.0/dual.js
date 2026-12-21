const dual = {
  mode: "wired",
  land: false,
  hole: "center",
  flipped: false,
  focus: "pair",
  keyboard: false,
  fn: false,
  keyScroll: 0,
  page: "",
  service: true,
  fault: false,
  pad: false,
  cursor: [0.65, 0.43],
  layouts: {},
  wireless: "",
  control: false,
  allowWeb: false,
  keys: "常用",
  keysDown: [],
  toastId: null,
  tab: "phone",
  full: "",
  passActive: false,
  physicalInput: false,
  extraTools: [],
  favorites: ["files", "chrome", "term", "note", "settings"],
  folded: new Set(),
};
const modeTitle = {
  wired: "有线外屏",
  portrait: "手机竖屏",
  landscape: "手机横屏",
  wireless: "无线显示",
};
const external = () => dual.mode === "wired" || dual.mode === "wireless";
const phoneWide = () => dual.mode === "landscape" || (external() && dual.land);
const ptitle = (t) => `<h4>${t}</h4>`;
const who = () =>
  S.menu === "launch"
    ? "启动菜单"
    : S.active && runningWindows[S.active]
      ? apps[runningWindows[S.active].app][0]
      : "桌面";
const targetName = () =>
  dual.mode === "wired"
    ? "ARZOPA"
    : dual.mode === "wireless"
      ? dual.wireless
      : "手机内屏";
function say(t) {
  clearTimeout(dual.toastId);
  $("feedback").textContent = t;
  dual.toastId = setTimeout(() => ($("feedback").textContent = ""), 2500);
}
function lab() {
  const d = dual;
  $("lab").innerHTML =
    `<div class="brand12">${mark}<b>xdesx</b><span>1.2.0 设计预览</span></div>
 <div class="outputs">${["wired", "portrait", "landscape"].map((k, i) => phoneMenu(k, modeTitle[k], ["monitor-smartphone", "smartphone", "rectangle-horizontal"][i], d.mode === k ? "chosen" : "")).join("")}</div>
 <div class="labActions">
 ${external() ? phoneMenu("cable", d.mode === "wired" ? "拔出外屏" : "断开无线", "log-out", "cable") : phoneMenu("wired", "接入外屏", "monitor", "cable")}
 <label class="cutoutPicker" title="模拟手机摄像头位置">${I("camera", 17)}<select id="cutout" aria-label="摄像头位置">${Object.entries(
   holeNames,
 )
   .map(
     ([v, n]) =>
       `<option value="${v}" ${d.hole === v ? "selected" : ""}>${n}</option>`,
   )
   .join("")}</select></label>
 ${phoneWide() ? phoneMenu("flip", "反向横屏", "rotate-ccw", "onlyIcon flip12") : ""}
 <label class="example">${I("layers", 17)}<select id="demo" aria-label="切换预览场景"><option value="">演示场景</option>${Object.entries(
   {
     ready: "双屏桌面",
     themes: "外观与语言",
     apps: "Android · 应用属性",
     windowInput: "手机窗口 · 键鼠直通",
     linuxInput: "Linux 游戏 · 键鼠直通",
     linuxApp: "Linux · 兼容性",
     profiles: "Mac · 设备管理",
     macLost: "Mac · 连接中断",
     editKeys: "功能键 · 编辑方案",
     noticeClone: "分身与常驻通知",
     headset: "耳机断开",
     pairing: "无线调试 · 手动配对",
     activate: "首次激活",
     typing: "键盘输入",
     func: "竖屏触控板 · 功能键",
     funcWide: "横屏触控板 · 浮动功能键",
     drop: "服务中断",
     fault: "外屏恢复",
     cast: "无线显示",
     browser: "浏览器授权",
     mac: "Mac 登录",
     wallpaper: "桌面背景",
     ubuntu: "Ubuntu / Linux",
     settings: "全局设置",
     updates: "检查更新 · 当前版本",
     upgrade: "检查更新 · 发现新版",
     checkFailed: "检查更新 · 网络异常",
     tasks: "多窗口",
     quick: "控制中心",
     fixed: "固定音量",
     full: "应用全屏",
     passthrough: "键鼠直通 · 最多按钮",
     notice: "通知中心",
     noticeOff: "手机通知 · 未授权",
     noticeLost: "手机通知 · 服务中断",
     sshFailed: "Ubuntu · SSH 启动失败",
     switcher: "切换窗口",
     oversize: "超宽窗口",
     res: "分辨率与缩放",
   },
 )
   .map(([v, n]) => `<option value="${v}">${n}</option>`)
   .join("")}</select></label>
 ${phoneMenu("theme", S.dark ? "浅色" : "深色", S.dark ? "sun" : "moon", "onlyIcon")}
 ${phoneMenu("guide", "操作说明", "circle-help", "onlyIcon")}</div>`;
  $("cutout").onchange = (e) => {
    d.hole = e.target.value;
    d.passActive = false;
    d.keysDown = [];
    d.shift = false;
    phoneRender();
  };
  $("demo").onchange = (e) => {
    if (e.target.value) scenario(e.target.value);
  };
}
function sizeViews() {
  const d = dual,
    w = innerWidth,
    h = innerHeight - $("lab").offsetHeight;
  const wide = phoneWide(),
    pw = wide ? 844 : 390,
    ph = wide ? 390 : 844;
  const narrow = w < 900 || h < 500;
  const pair = external() && !narrow && d.focus === "pair";
  const phoneOnly =
    !external() ||
    (!pair && (narrow ? d.tab === "phone" : d.focus === "phone"));
  const showPhone = phoneOnly || pair,
    showDisplay = external() && !phoneOnly;
  const desk = $("desk"),
    shell = $("phoneShell"),
    phone = $("phone"),
    monitor = $("monitor");
  const edge = pair ? Math.min(32, Math.round(w * 0.018)) : narrow ? 6 : 20;
  const room = h - edge * 2 - (external() ? 40 : 0),
    space = w - edge * 2;
  let ratio = Math.min((space - 10) / pw, (room - 10) / ph);
  if (pair) ratio = Math.min(ratio, (w * (wide ? 0.44 : 0.26) - 10) / pw);
  const sw = Math.round(pw * ratio) + 10,
    sh = Math.round(ph * ratio) + 10;
  const dw = space - (pair ? sw + edge : 0);
  desk.style.cssText = `--gap:${edge}px;--padEnd:${external() ? 40 : 0}px`;
  shell.hidden = !showPhone;
  monitor.hidden = !showDisplay;
  shell.style.cssText = `width:${sw}px;height:${sh}px`;
  phone.style.cssText = `width:${pw}px;height:${ph}px;transform:scale(${ratio});`;
  phone.className = [
    wide ? "wide" : "",
    wide && d.flipped ? "flipped" : "",
    external() ? "outside" : "local",
    d.keyboard ? "keyOpen" : "",
    d.fn ? "fnOpen" : "",
    d.pad ? "padMode" : "",
  ].join(" ");
  const nativeSize = S.size ? sizes[S.size][1] / sizes[S.size][2] : 16 / 10;
  const mw = Math.max(1, Math.min(dw, room * nativeSize)),
    mh = mw / nativeSize;
  monitor.style.cssText = `width:${mw}px;height:${mh}px`;
  const host = external() ? monitor : $("inside");
  if ($("stage").parentElement !== host) host.appendChild($("stage"));
  d.viewport = external()
    ? [mw, mh]
    : [$("inside").clientWidth, $("inside").clientHeight];
  const [vw, vh] = d.viewport;
  if (external()) {
    const width = Math.max(1100, Math.round(vw));
    d.autoSize = [width, Math.round(width / nativeSize)];
  } else {
    const scale = Math.max(wide ? 1.08 : 1.22, 422 / Math.max(1, vh));
    d.autoSize = [Math.round(vw * scale), Math.round(vh * scale)];
  }
  $("stage").classList.toggle("noSignal", d.fault || !d.service);
  $("stage").classList.toggle("phoneLocal", !external());
  monitor.dataset.error = d.fault
    ? "显示异常 · 请在手机上恢复"
    : !d.service
      ? d.page === "drop"
        ? "连接已中断 · 请在手机上重新激活"
        : "请在手机上完成激活"
      : d.page === "login" || d.page === "macFail"
        ? "请在手机上登录 Mac"
        : ["clear", "installRelease"].includes(d.page)
          ? "请在手机上确认"
          : "";
  $("stage").inert = !!d.page || !d.service || d.fault;
  const b = $("viewbar");
  if (d.fn) bindFunctionKeys();
  b.hidden = !external();
  if (external())
    b.innerHTML = `${narrow ? "" : phoneMenu("pair", "双屏", "monitor-smartphone", pair ? "chosen" : "")}${phoneMenu("screen", "仅桌面", "monitor", !showPhone ? "chosen" : "")}${phoneMenu("phone", "仅手机", "smartphone", !showDisplay ? "chosen" : "")}`;
}
function switchMode(k, keepFunctionKeys = false) {
  const d = dual;
  d.passActive = false;
  clearTimeout(d.toastId);
  $("feedback").textContent = "";
  if (d.mode !== k) {
    if (dialog === "rotation" || dialog === "ratio") finish(false);
    if (S.restore) d.layouts[d.mode] = windowLayout();
    d.mode = k;
    for (const w of Object.values(runningWindows)) {
      const saved = d.layouts[k]?.get(w);
      if (saved) {
        Object.assign(w, saved);
      } else if (!external()) w.snap = "max";
      else if (w.snap === "max") w.snap = "free";
    }
  }
  if (S.menu !== "launch") S.menu = "";
  d.page = "";
  d.fn = keepFunctionKeys && d.fn;
  d.shift = d.keyboard = d.fault = d.pad = false;
  d.keysDown = [];
  d.focus = "pair";
  d.tab = k === "wired" ? "screen" : "phone";
  d.land = false;
  if (k !== "wireless") {
    d.wireless = "";
    d.control = false;
    d.allowWeb = false;
  }
  if (!external()) {
    if (S.out === "外接显示器") S.out = "系统默认";
    if (S.size) d.oldSize = S.size;
    S.size = 0;
  } else if (d.oldSize) {
    S.size = d.oldSize;
    d.oldSize = 0;
  }
  if (!d.service) d.page = "activate";
  if (d.full && d.exitOnChange) endFull();
  $("fakeCursor").style.display = "none";
  render();
}

function inputTarget() {
  const d = dual,
    app = runningWindows[d.full || S.active]?.app;
  if (!app || !d.service || d.fault || d.keyboard || d.mode === "wireless")
    return "";
  if (apps[app][1] === "Android") {
    if (d.full) return external() || d.physicalInput ? "Android 全屏" : "";
    return !external() && d.physicalInput ? "Android 窗口" : "";
  }
  return app === "steam" && (external() || d.physicalInput) ? "Linux 游戏" : "";
}
function phoneToolbar() {
  const native =
    dual.full && apps[runningWindows[dual.full]?.app]?.[1] === "Android";
  return renderPhoneTools(
    { ...dual, gameAvailable: !!inputTarget() },
    phoneWide(),
    native,
  );
}
function functionKeys() {
  const grip = phoneWide()
    ? `<button type="button" class="fnGrip" aria-label="移动功能键条" title="拖动或按方向键移动，双击复位"></button>`
    : "";
  return `<div class="fn12">${grip}<div class="keyline" role="group" aria-label="功能键，可左右滑动">${currentProfile().shown.map((t) => fnButton(t, dual.keysDown.includes(t) ? "selected12" : "")).join("")}</div></div>`;
}
function bindHorizontalRow(row, getScale) {
  // Touch and trackpad use native scrolling. Capture a mouse drag only after
  // it clears the tap threshold so releasing over a key cannot type it.
  let start;
  row.onpointerdown = (e) => {
    if (e.pointerType === "mouse" && e.button === 0)
      start = { x: e.clientX, left: row.scrollLeft };
  };
  row.onpointermove = (e) => {
    if (!start || !(e.buttons & 1)) return;
    const dx = (e.clientX - start.x) / getScale();
    if (!row.hasPointerCapture(e.pointerId)) {
      if (Math.abs(dx) < 5) return;
      row.setPointerCapture(e.pointerId);
    }
    row.scrollLeft = start.left - dx;
  };
  row.onpointerup = row.onpointercancel = () => (start = null);
  row.onwheel = (e) => {
    if (e.ctrlKey || e.shiftKey || Math.abs(e.deltaX) >= Math.abs(e.deltaY))
      return;
    e.preventDefault();
    row.scrollLeft += e.deltaY;
  };
}
function bindFunctionKeys() {
  const row = $("phoneBody").querySelector(".keyline");
  if (!row || $("phoneShell").hidden) return;
  const scale =
    $("phone").getBoundingClientRect().width / $("phone").offsetWidth;
  row.scrollLeft = dual.keyScroll;
  row.onscroll = () => {
    if (row.isConnected) dual.keyScroll = row.scrollLeft;
  };
  bindHorizontalRow(row, () => scale);
  const grip = row.previousElementSibling;
  if (!grip) return;
  const bar = row.parentElement;
  const area = external() ? $("touchField") : $("inside");
  const bounds = area.getBoundingClientRect();
  const parent = bar.offsetParent.getBoundingClientRect();
  const x0 = (bounds.left - parent.left) / scale + 8;
  const y0 = (bounds.top - parent.top) / scale + 8;
  const width = Math.max(0, area.clientWidth - bar.offsetWidth - 16);
  const height = Math.max(0, area.clientHeight - bar.offsetHeight - 16);
  const clamp = (n) => Math.max(0, Math.min(1, n));
  // Keep the panel and title row clear on first use and reset, without
  // restricting where the user can drag the strip.
  const inset = external() || dual.full || dual.pad
    ? 0
    : 2 * $("bar").offsetHeight * dpr() * area.clientHeight / dual.autoSize[1];
  const place = ([x, y] = [0.5, inset / (height || 1)]) => {
    bar.style.left = Math.round(x0 + width * clamp(x)) + "px";
    bar.style.top = Math.round(y0 + height * clamp(y)) + "px";
  };
  place(S.fnPosition);
  let drag;
  grip.onpointerdown = (e) => {
    if (e.button !== 0 || drag) return;
    grip.setPointerCapture(e.pointerId);
    drag = {
      id: e.pointerId,
      x: e.clientX,
      y: e.clientY,
      left: bar.offsetLeft,
      top: bar.offsetTop,
    };
  };
  grip.onpointermove = (e) => {
    if (drag?.id !== e.pointerId) return;
    drag.position = [
      clamp((drag.left - x0 + (e.clientX - drag.x) / scale) / (width || 1)),
      clamp((drag.top - y0 + (e.clientY - drag.y) / scale) / (height || 1)),
    ];
    place(drag.position);
  };
  grip.onlostpointercapture = (e) => {
    if (drag?.id !== e.pointerId) return;
    if (drag.position) {
      S.fnPosition = drag.position;
      saveDesktop();
    }
    drag = null;
  };
  grip.onkeydown = (e) => {
    const delta = {ArrowLeft:[-1,0],ArrowRight:[1,0],ArrowUp:[0,-1],ArrowDown:[0,1]}[e.key];
    if (!delta) return;
    e.preventDefault();
    e.stopPropagation();
    const step = e.shiftKey ? 32 : 8;
    S.fnPosition = [
      clamp((bar.offsetLeft - x0 + step * delta[0]) / (width || 1)),
      clamp((bar.offsetTop - y0 + step * delta[1]) / (height || 1)),
    ];
    place(S.fnPosition);
    saveDesktop();
  };
  grip.ondblclick = () => {
    delete S.fnPosition;
    place();
    saveDesktop();
  };
}
function phoneRender() {
  const d = dual;
  lab();

  if (
    d.passActive &&
    (!inputTarget() || d.captureId !== S.active || d.page || S.menu)
  )
    d.passActive = false;
  const toolbar = phoneToolbar();
  $("phoneTools").innerHTML = toolbar.html;
  d.extraTools = toolbar.hidden;
  $("phoneTools").inert = !!d.page;
  const keys = d.fn ? functionKeys() : "";
  $("phoneBody").innerHTML = `
 ${keys}
 <div id="pad12">
 <div class="touchField" id="touchField">
 <div class="padGlyph">${I("touchpad", 32)}<b>${external() ? esc(targetName()) : "触控板"}</b>${external() ? '<small id="padTarget"></small>' : "<small>滑动移动指针 · 轻点单击</small>"}</div>
 <i class="padCorner"></i><i class="padCorner"></i><i class="padCorner"></i><i class="padCorner"></i>
 </div>

 </div>
 ${d.keyboard ? keyboard12(dual) : ""}`;
  const overlay = $("phoneOverlay");
  const prev =
    overlay.dataset.page === d.page
      ? overlay.querySelector(".pbody")?.scrollTop
      : 0;
  const same = overlay.dataset.page === d.page;
  const draft = same && d.page ? readSheet(overlay) : null;
  const last = overlay.contains(document.activeElement)
    ? document.activeElement
    : null;
  overlay.dataset.page = d.page;
  overlay.innerHTML = d.page ? sheet12(d.page) : "";
  overlay.classList.toggle("visible", !!d.page);
  restoreSheet(draft);
  if (d.page === "edit") bindReorder();
  if (d.page) {
    const focusTarget =
      same && last
        ? last.id
          ? $(last.id)
          : [...overlay.querySelectorAll("[data-phone]")].find(
              (b) => b.dataset.phone === last.dataset.phone,
            )
        : null;
    if (focusTarget) focusTarget.focus({ preventScroll: true });
    else if (!same && d.page === "edit") {
      const sheet = overlay.querySelector(".sheet12");
      sheet.tabIndex = -1;
      sheet.focus({ preventScroll: true });
    } else if (!same)
      overlay.querySelector(".pheading button")?.focus({ preventScroll: true });
  }
  if (prev) overlay.querySelector(".pbody").scrollTop = prev;

  updateTarget();
  if ($("touchField")) padEvents();
  $("phoneBody").inert = !!d.page;
  if (!d.pad && d.mode === "landscape") $("fakeCursor").style.display = "none";
  if (d.page && d.focus === "screen") d.focus = "pair";
  if (!d.service || (d.page && (innerWidth < 900 || innerHeight < 560)))
    d.tab = "phone";
  sizeViews();
}
function updateTarget() {
  if ($("padTarget"))
    $("padTarget").textContent = dual.fault
      ? "画面异常"
      : dual.passActive
        ? "键鼠直通 · 轻触退出"
        : !dual.service
          ? "输入服务未连接"
          : `${dual.mode === "wired" ? "有线连接" : external() ? "无线显示" : "当前窗口"} · ${who()}`;
}
function mountDual() {
  $("stage").insertAdjacentHTML(
    "beforeend",
    `${button("unfull", "退出全屏", "fullReturn")}<div id="fakeCursor">${I("mouse-pointer-2", 25)}</div>`,
  );
  document.body.insertAdjacentHTML("beforeend", `<div id="viewbar"></div>`);
  document.addEventListener(
    "click",
    (e) => {
      const popup = document.querySelector(".profilePopup");
      if (popup && !popup.contains(e.target)) {
        const toggle = e.target.closest("[data-phone]")?.dataset.phone;
        popup.remove();
        if (!["addProfile","profileMore"].includes(toggle) || toggle === popup.dataset.toggle) {
          e.stopImmediatePropagation();
          return;
        }
      }
      const actionEl = e.target.closest("[data-phone]");
      if (actionEl) {
        e.stopPropagation();
        phoneAction(actionEl.dataset.phone);
        return;
      }
      if (e.target === $("phoneOverlay")) phoneAction("back");
      if (!e.target.closest("#stage")) e.stopPropagation();
    },
    true,
  );
  document.addEventListener(
    "keydown",
    (e) => {
      const popup = document.querySelector(".profilePopup");
      if (popup && e.key === "Escape") {
        e.preventDefault();
        e.stopImmediatePropagation();
        document.querySelector('[data-phone="' + popup.dataset.toggle + '"]').focus();
        popup.remove();
        return;
      }
      if (dual.page === "keyName" && e.target.id === "keyName" && e.key === "Enter" && !e.isComposing) {
        e.preventDefault();
        e.stopImmediatePropagation();
        phoneAction("writeName");
        return;
      }
      if (
        e.key === "Escape" &&
        (dual.page || dual.keyboard || dual.fn || dual.full) &&
        !dialog &&
        !S.menu
      ) {
        e.preventDefault();
        e.stopImmediatePropagation();
        phoneAction(
          dual.page
            ? "back"
            : dual.keyboard
              ? "keyboard"
              : dual.fn
                ? "fn"
                : "unfull",
        );
        return;
      }
      if (e.target.closest("#phoneOverlay,#lab")) e.stopImmediatePropagation();
    },
    true,
  );
  document.addEventListener(
    "contextmenu",
    (e) => {
      if (!e.target.closest("#stage")) {
        e.stopImmediatePropagation();
        if (!e.target.matches("input,textarea")) e.preventDefault();
      }
    },
    true,
  );
  dual.autoSize = [1100, 688];
  if (Object.hasOwn(holeNames, opts.get("hole"))) dual.hole = opts.get("hole");
  dual.flipped = opts.get("edge") === "right";
  dual.exitOnChange = true;
  const stored = opts.get("mode");
  if (["portrait", "landscape"].includes(stored)) dual.mode = stored;
  if (opts.get("focus") === "desktop") dual.focus = dual.tab = "screen";
  phoneRender();
}

const audioRoutes = () => [
  "系统默认",
  ...(external() ? ["外接显示器"] : []),
  "手机扬声器",
  ...(dual.budsGone ? [] : ["Buds Pro"]),
];
const macHosts = ["MacBook Pro", "Mac mini"];
function sheet12(k) {
  const d = dual,
    btn = (id, t, c = "on") => phoneMenu(id, t, "", "take " + c),
    desc = (t) => `<p>${t}</p>`,
    check = (b) => (b ? I("check", 18) : ""),
    group = (t, body) => ptitle(t) + `<div class="pgroup">${body}</div>`;
  const pages = {
    ...extraSheets(d, btn, desc, group),
    more: () => [
      "更多",
      (d.extraTools.length
        ? group(
            "工具栏",
            d.extraTools
              .map(([key, label, icon]) => pr(key, icon, label))
              .join(""),
          )
        : "") +
        group(
          "设备与输入",
          (d.mode === "wired"
            ? pr(null, "cast", "无线显示", "有线外屏使用中")
            : pr("cast", "cast", "无线显示", d.wireless
                ? d.wireless + (d.control ? " · 可控制" : " · 仅查看")
                : "未连接", arrow)) +
            pr("screenInfo", "monitor", "屏幕设置与恢复", d.fault ? "显示异常" : "", arrow) +
            pr("edit", "fnKeys", "编辑功能键", d.keys, arrow) +
            pr("audio", soundIcon(), "声音输出", S.out, arrow),
        ) +
        group(
          "系统与帮助",
          pr(d.service ? "permissions" : "activate", "lock-keyhole", "连接与授权", "", d.service ? "" : arrow) +
            pr("updates", "refresh-cw", "检查更新", "", updateTail()) +
            pr("guide", "circle-help", "操作说明", "", arrow) +
            pr("end", "log-out", "结束桌面"),
        ),
    ],
    updates: updatePage,
    releaseNotes: () => [
      "版本说明",
      group(
        "xdesx 1.1.2 · 正式版",
        desc(
          "<b>应用内更新</b><br>在「更多 → 检查更新」查看正式版，下载后由 Android 确认安装。",
        ) +
          desc(
            "<b>输入服务交接</b><br>下次覆盖升级时，正在运行的输入服务会尝试自动交接。从 1.1.1 或更早版本升级以及手机重启后，仍需连接 Wi-Fi 启动无线调试服务。",
          ) +
          desc(
            "<b>统一主题</b><br>手机控件、外屏面板和窗口装饰共用主题定义，保留原有布局与配色。",
          ),
      ),
    ],
    installRelease: () => [
      "安装 xdesx " + software.stable + "？",
      desc("请先保存工作。安装会结束桌面，已有的 Ubuntu 环境会保留。") +
        desc("这是安装确认预览，不会更改设备。") +
        btn("release:install", "模拟安装") +
        btn("back", "稍后安装", "muted"),
    ],
    xrender: () => [
      "窗口或菜单画面异常",
      desc(
        "切换到 XRender 合成桌面，保留分辨率和窗口。如果只是文字太大，请返回并恢复原生分辨率。",
      ) +
        btn("doRender", "切换到 XRender") +
        btn("back", "取消", "muted"),
    ],
    screenInfo: () => [
      "屏幕设置与恢复",
      (d.fault
        ? desc("外屏画面异常。先恢复分辨率，窗口和应用会保留。") +
          btn("recover", "恢复原生分辨率")
        : "") +
        group(
          "当前屏幕",
          pr(
            null,
            "monitor",
            esc(targetName()),
            (physical() || []).join(" × "),
          ) +
            pr(
              "exitPref",
              "minimize-2",
              "切换屏幕时退出全屏",
              d.exitOnChange ? "已开启" : "已关闭",
              check(d.exitOnChange),
            ),
        ) +
        group(
          "显示与窗口恢复",
          (d.fault
            ? ""
            : pr(
                "recover",
                "rotate-ccw",
                "恢复原生分辨率",
                "渲染和界面大小恢复至 100%",
              )) +
            (S.layers
              ? pr(
                  "xrender",
                  "layers",
                  "窗口或菜单画面异常",
                  "",
                  arrow,
                )
              : "") +
            pr("rescue", "move", "将窗口移回屏幕内"),
        ) +
        group("触摸板", idleControl()),
    ],
    audio: () => [
      "声音输出",
      group(
        "播放设备",
        audioRoutes()
          .map((t) => pr("audioTo:" + t, "volume-2", t, "", check(S.out === t)))
          .join(""),
      ) + desc("预览只切换输出示意，不修改手机音量。"),
    ],
    guide: () => [
      "操作说明",
      pr("gestures", "mouse", "触控与键鼠", "手势、键鼠直通与功能键", arrow) +
        group(
          "桌面操作",
          desc("右键点击启动菜单中的应用，可收藏或新建窗口。点击窗口标题旁的箭头，可选择贴靠和全屏。") +
          desc("外屏画面异常时，在手机「更多 → 屏幕设置与恢复」中恢复原生分辨率。"),
        ),
    ],
    edit: () => [
      "编辑功能键",
      editProfiles(),
    ],
    activate: () => [
      "激活 xdesx",
      desc("需要启动输入服务，才能在桌面控制应用。请选择一种激活方式。") +
        pr("debug", "wifi", "无线调试", "使用 6 位配对码", arrow) +
        pr("shizuku", "lock-keyhole", "Shizuku", "已有服务时直接授权") +
        desc("HyperOS 用户请检查开发者选项中的 USB 调试（安全设置）。"),
    ],
    debug: () => [
      "无线调试",
      desc(
        "在开发者选项中打开无线调试，选择使用配对码配对。可从手机通知填写，或在此手动输入端口。",
      ) +
        field12(
          "pairCode",
          "配对码",
          d.pairCode || "384207",
          'inputmode="numeric" maxlength="6"',
        ) +
        pr(
          "port",
          "keyboard",
          "手动端口",
          d.port ? "已启用" : "自动查找",
          check(d.port),
        ) +
        (d.port
          ? field12(
              "portNumber",
              "配对端口",
              "37125",
              'inputmode="numeric" maxlength="5"',
            )
          : "") +
        desc("仅使用示例数据，不会启动调试服务。") +
        problem12 +
        btn("grant", "模拟配对成功") +
        btn("deny", "模拟授权失败", "muted"),
    ],
    shizuku: () => [
      "Shizuku 授权",
      desc("请在手机上确认授权请求。预览不会发起真实请求。") +
        btn("grant", "允许") +
        btn("deny", "拒绝", "muted"),
    ],
    deny: () => [
      "未获授权",
      desc("输入服务尚未启动。检查授权后重试，或切换激活方式。") +
        btn("activate", "重新选择激活方式"),
    ],
    drop: () => [
      "输入服务已中断",
      desc("桌面已暂停接收输入，窗口内容仍保留。") +
        btn("grant", "重新连接") +
        btn("activate", "重新激活", "muted"),
    ],
    cast: () => [
      "无线显示",
      d.mode === "wireless"
          ? desc(
              esc(d.wireless) + " · " + (d.control ? "允许控制" : "仅查看"),
            ) +
            (d.allowWeb
              ? btn(
                  d.control ? "revoke" : "web",
                  d.control ? "撤销控制" : "申请控制",
                )
              : "") +
            btn("cable", "断开连接", "muted")
          : pr("receiver", "cast", "连接接收器", "使用 4 位配对码", arrow) +
            pr("browser", "globe", "浏览器访问", "首次连接仅查看", arrow),
    ],
    receiver: () => [
      "接收器配对",
      desc("请核对接收器上的 4 位配对码。") +
        pr(
          "receiverAddress",
          "monitor",
          "接收器地址",
          d.receiverHost || "客厅接收器 · 自动发现",
          arrow,
        ) +
        field12(
          "receiverCode",
          "配对码",
          "4286",
          'inputmode="numeric" maxlength="4"',
        ) +
        problem12 +
        btn("pairFail", "模拟配对失败", "muted") +
        btn("receive", "确认连接") +
        btn("back", "取消", "muted"),
    ],
    browser: () => [
      "允许浏览器查看？",
      desc(
        "仅在可信网络使用。浏览器可以看到桌面内容，未加密连接可能泄露画面。此处模拟本地访问。",
      ) +
        btn("watch", "允许查看") +
        btn("close", "拒绝", "muted"),
    ],
    web: () => [
      "允许浏览器控制？",
      desc("对方将可点击和输入。可在「更多 → 无线显示」随时撤销控制。") +
        btn("allow", "允许控制") +
        btn("back", "保持仅查看", "muted"),
    ],
    mac: () => [
      "Mac 屏幕共享",
      group(
        "已保存的设备",
        deviceRows() + pr("manage:" + macHosts.length, "plus", "添加 Mac", "", arrow),
      ) + (S.mac ? btn("macOff", "断开共享", "muted") : ""),
    ],
    login: () => [
      "登录 " + d.loginHost,
      desc("使用手机键盘输入密码，外屏不显示凭据。此处仅演示输入状态。") +
        field12(
          "loginAccount",
          "账户",
          sampleMacs[macHosts.indexOf(d.loginHost)]?.account || "",
          'placeholder="输入示例账户"',
        ) +
        `<div class="code12">${"•".repeat(d.mask) || "密码"}</div>` +
        btn("macOK", "模拟登录") +
        btn("macFail", "模拟密码错误", "muted") +
        keyboard12(dual),
    ],
    macFail: () => [
      "无法登录",
      desc("本次登录失败，密码已清空。请重试或切换设备。") +
        btn("login", "重新输入") +
        btn("mac", "切换设备", "muted"),
    ],
    quitNative: () => [
      "关闭当前应用？",
      desc("关闭应用将结束此窗口。若要继续在窗口中使用，请选择退出全屏。") +
        btn("quitNow", "关闭应用", "danger") +
        btn("close", "取消", "muted"),
    ],
    end: () => [
      "结束桌面？",
      desc("将关闭预览中的窗口并断开共享。未保存的编辑可能丢失。") +
        btn("endNow", "结束桌面", "danger") +
        btn("close", "取消", "muted"),
    ],
    stopped: () => ["桌面已结束", btn("grant", "重新启动桌面")],
  };
  const [name, body] = pages[k]();
  return `<section class="sheet12" role="dialog" aria-label="${esc(name)}"><div class="pheading">${k === "more" ? "" : phoneMenu("back", "返回", "arrow-left", "onlyIcon")}<b class="fill">${esc(name)}</b>${d.service ? phoneMenu("close", "关闭", "x", "onlyIcon") : ""}</div><div class="pbody">${body}</div></section>`;
}
function scenario(k) {
  const d = dual;
  if (d.sshSample) {
    Object.assign(S, d.sshSample);
    d.sshSample = null;
  }
  clearTimeout(d.toastId);
  $("feedback").textContent = "";
  d.fixed = k === "fixed";
  d.fullLogin = false;
  d.pairCode = "";
  d.port = false;
  d.budsGone = k === "headset";
  if (d.budsGone && S.out === "Buds Pro") S.out = "系统默认";
  S.notifications = S.notifications.filter((n) => !n.special);
  if (!["updates", "upgrade", "checkFailed"].includes(k)) resetRelease();
  d.mask = 0;
  d.shift = false;
  if (dialog) finish(false);
  d.service = true;
  d.page = "";
  d.fault = d.keyboard = d.fn = d.pad = false;
  d.keysDown = [];
  endFull();
  if (
    [
      "ready",
      "drop",
      "fault",
      "typing",
      "func",
      "funcWide",
      "mac",
      "activate",
    ].includes(k) &&
    !external()
  )
    switchMode("wired");
  if (k === "activate") desktop();
  if (k === "windowInput" || k === "linuxInput") {
    const linux = k === "linuxInput";
    switchMode(linux ? "wired" : "landscape");
    scene("home");
    if (linux && !S.linux) {
      scene("ubuntu");
      say("请先完成 Ubuntu 安装");
    } else {
      d.physicalInput = true;
      openApp(linux ? "steam" : "wechat");
      if (linux) beginFull(S.active);
    }
  } else if (k === "apps" || k === "linuxApp") {
    scene("home");
    ctx = k === "apps" ? "chrome" : "term";
    if (k === "linuxApp" && !S.linux) {
      scene("ubuntu");
      say("请先完成 Ubuntu 安装");
    } else appPreferences(ctx);
  } else if (k === "profiles") {
    scene("home");
    openApp("mac");
    runningWindows.mac.manageDevices = true;
  } else if (k === "themes") {
    scene("settings");
    S.tab = "style";
  } else if (k === "editKeys") {
    scene("home");
    phoneAction("edit");
  } else if (k === "pairing") {
    scene("home");
    d.service = false;
    d.port = true;
    d.page = "debug";
  } else if (k === "headset") {
    scene("home");
    S.menu = "sound";
    say("耳机已断开 · " + S.out);
  } else if (k === "noticeClone") {
    S.android = S.portal = S.noticeReady = true;
    S.notifications.unshift(
      Object.assign(
        ["clone", "微信 · 分身", "工作群", "会议室已预订", "14:26"],
        { special: true },
      ),
      Object.assign(["music", "Spotify", "正在播放", "音频服务", "14:23"], {
        special: true,
        pinned: true,
        read: true,
      }),
    );
    scene("notice");
  } else if (k === "macLost") {
    d.loginHost = S.mac ? S.host : macHosts[0];
    if (runningWindows.mac) hide("mac", true);
    S.mac = false;
    d.page = d.loginHost ? "lostMac" : "mac";
  } else if (["updates", "upgrade", "checkFailed"].includes(k)) {
    releaseDemo(k);
  } else if (["notice", "noticeOff", "noticeLost"].includes(k)) {
    S.android = true;
    S.portal = k !== "noticeOff";
    S.noticeReady = k === "notice";
    scene("notice");
  } else if (k === "sshFailed") {
    if (!S.linux) {
      scene("ubuntu");
      say("Ubuntu " + ubuntuStatus() + "，安装后可预览 SSH");
      render();
      return;
    }
    d.sshSample = { keys: S.keys, ssh: S.ssh, sshFail: S.sshFail, lan: S.lan };
    S.keys = ["示例公钥"];
    S.ssh = S.sshFail = true;
    scene("ubuntu");
    S.ubuntuPage = "ssh";
  } else if (k === "drop" || k === "activate") {
    d.service = false;
    d.page = k;
  } else if (k === "fault") {
    d.fault = true;
    d.page = "screenInfo";
  } else if (k === "fixed") scene("quick");
  else if (k === "full" || k === "passthrough") {
    if (k === "passthrough") {
      switchMode("landscape");
      d.physicalInput = true;
    }
    openApp("wechat");
    if (S.active && runningWindows[S.active].app === "wechat")
      beginFull(S.active);
  } else if (k === "typing") {
    openApp("note");
    d.keyboard = true;
  } else if (k === "func" || k === "funcWide") {
    d.land = k === "funcWide";
    d.fn = true;
  } else if (k === "cast" || k === "browser") {
    switchMode("portrait");
    d.page = k;
  } else if (k === "mac") {
    d.loginHost = macHosts[0];
    d.mask = 0;
    d.page = d.loginHost ? "login" : "mac";
  } else if (k === "oversize") {
    switchMode("portrait");
    scene("oversize");
  } else if (k === "res") scene("preview");
  else if (k === "switcher") S.menu = "switcher";
  else scene(k === "ready" ? "home" : k);
  d.focus = "pair";
  d.tab =
    d.page || d.keyboard || d.fn || k === "linuxInput" ? "phone" : "screen";
  render();
}
function endFull() {
  dual.full = "";
  dual.passActive = false;
  dual.physicalInput = false;
  $("stage").classList.remove("full12");
}
function beginFull(id) {
  showWindow(id);
  dual.full = id;
  $("stage").classList.add("full12");
}
function type12(t) {
  const d = dual;
  if (d.page === "login") {
    d.mask = Math.min(14, Math.max(0, d.mask + (t === "Backspace" ? -1 : 1)));
    phoneRender();
    return;
  }
  if (["Ctrl", "Alt", "Shift", "⌘", "⌥", "⌃", "Super"].includes(t)) {
    d.keysDown = d.keysDown.includes(t)
      ? d.keysDown.filter((k) => k !== t)
      : [...d.keysDown, t];
    phoneRender();
    return;
  }
  if (t === "Esc") {
    S.menu = "";
    d.keysDown = [];
    render();
    return;
  }
  const el =
    $("publicKey") ||
    $("query") ||
    $("win-" + S.active)?.querySelector(".notearea");
  if (t === "⌫") t = "Backspace";
  if (!el || t.includes(" ") || Object.hasOwn(shortcutLabels,t) || /^(Home|End|Del|Ins|Menu|Caps|PgUp|PgDn|F[0-9]+)$/.test(t)) {
    say("模拟按键 · " + [...d.keysDown, t].join(" + "));
    d.keysDown = [];
    d.shift = false;
    phoneRender();
    return;
  }
  let l = el.selectionStart,
    r = el.selectionEnd;
  if (["←", "↑", "↓", "→"].includes(t)) {
    el.setSelectionRange(
      Math.max(0, l + ("←↑".includes(t) ? -1 : 1)),
      Math.max(0, l + ("←↑".includes(t) ? -1 : 1)),
    );
    return;
  }
  const map = { "↵": "\n", Space: " ", Backspace: "", Enter: "\n", Tab: "\t" };
  if (t === "Backspace" && l === r) l = Math.max(0, l - 1);
  el.setRangeText(
    map[t] ?? (d.shift || d.keysDown.includes("Shift") ? t.toUpperCase() : t),
    l,
    r,
    "end",
  );
  el.dispatchEvent(new Event("input", { bubbles: true }));
  el.scrollTop = el.scrollHeight;
  d.keysDown = [];
  d.shift = false;
  phoneRender();
}

function phoneAction(a) {
  const d = dual,
    [id, ...args] = a.split(":"),
    v = args.join(":"),
    page = d.page;
  if (sheetAction(id, v, d, page) || keyProfileAction(id, v, d)) return;
  if (id === "release") return releaseAction(v);
  if (id === "theme") {
    action("theme");
    return;
  }
  if (["pair", "screen", "phone"].includes(id)) {
    d.focus = d.tab = id;
    render();
    return;
  }
  if (
    !d.service &&
    ["wired", "portrait", "landscape", "cable", "guide"].includes(id)
  ) {
    say("请先在手机上恢复服务");
    return;
  }
  if (["wired", "portrait", "landscape", "cable"].includes(id)) {
    switchMode(id === "cable" ? "portrait" : id);
    return;
  }
  if (d.fault && !d.page && id !== "screenInfo" && id !== "more") {
    d.page = "screenInfo";
    render();
    return;
  }
  if (id === "passthrough") {
    if (!d.passActive && !inputTarget()) return;
    d.passActive = !d.passActive;
    d.captureId = d.passActive ? S.active : "";
    d.keysDown = [];
    d.shift = false;
    say(
      d.passActive
        ? "键鼠直通 · Ctrl + Alt + G 或轻触手机退出"
        : "已退出直通（模拟）",
    );
    phoneRender();
    return;
  }
  if (id === "flip") {
    d.passActive = false;
    d.flipped = !d.flipped;
    d.keysDown = [];
    d.shift = false;
    $("fakeCursor").style.display = "none";
    render();
    return;
  }
  if (id === "rotate") {
    d.passActive = false;
    d.keysDown = [];
    d.shift = false;
    if (!external()) return switchMode(phoneWide() ? "portrait" : "landscape", true);
    d.land = !d.land;
  } else if (id === "keyboard") {
    if (page === "login") {
      d.mask = 0;
      d.page = "mac";
    } else {
      d.keyboard = !d.keyboard;
      d.pad = false;
      if (
        d.keyboard &&
        !dialog &&
        !$("query") &&
        !$("win-" + S.active)?.querySelector(".notearea")
      ) {
        endFull();
        openApp("note");
      }
    }
  } else if (id === "key") return type12(v);
  else if (id === "shift") {
    d.shift = !d.shift;
    phoneRender();
    return;
  } else if (id === "lang") {
    S.lang = S.lang === "中" ? "EN" : "中";
    say(S.lang === "中" ? "中文输入" : "英文输入");
  } else if (id === "fn") {
    d.fn = !d.fn;
    d.keysDown = [];
  } else if (id === "pad") {
    d.pad = !d.pad;
    if (d.pad) moveCursor();
    else $("fakeCursor").style.display = "none";
    d.keyboard = false;
    d.keysDown = [];
  } else if (id === "back" || id === "close") {
    const parent = {
      manage: "mac",
      removeMac: "mac",
      lostMac: "mac",
      keyName: "edit",
      keyDelete: "edit",
      gestures: "guide",
      guide: "more",
      receiverAddress: "receiver",
      pairFail: "cast",
      debug: "activate",
      shizuku: "activate",
      deny: "activate",
      receiver: "cast",
      browser: "cast",
      web: "cast",
      login: "mac",
      macFail: "mac",
      end: "more",
      screenInfo: "more",
      updates: "more",
      installRelease: "updates",
      releaseNotes: "updates",
      xrender: "screenInfo",
      audio: "more",
      cast: "more",
      edit: "more",
    };
    d.page = id === "close" ? "" : parent[page] || "";
    if (page === "debug") d.pairCode = "";
    if (page === "login" || page === "macFail") d.fullLogin = false;
    if (!d.service && page === "drop") d.page = "drop";
    if (!d.service && !d.page)
      d.page = page === "stopped" ? "stopped" : "activate";
    d.mask = 0;
  } else if (id === "permissions") {
    d.page = "";
    say("桌面控制已授权");
  } else if (id === "audioTo") S.out = v;
  else if (id === "exitPref") d.exitOnChange = !d.exitOnChange;
  else if (id === "doRender") {
    S.layers = false;
    d.fault = false;
    d.page = "";
    say("已切换到 XRender");
  } else if (id === "recover" || id === "rescue") {
    d.page = "";
    if (id === "recover") {
      d.fault = false;
      S.scale = 1;
      S.ratio = 1;
      say("已恢复原生分辨率");
    } else {
      if (d.fault) d.page = "screenInfo";
      recoverWindows();
    }
  } else if (id === "grant") {
    d.service = true;
    d.page = "";
    say("桌面已就绪");
  } else if (id === "receive" || id === "watch") {
    d.allowWeb = id === "watch";
    d.control = !d.allowWeb;
    d.wireless = d.allowWeb ? "浏览器" : d.receiverHost || "客厅接收器";
    switchMode("wireless");
    d.page = "cast";
  } else if (id === "revoke" || id === "allow") {
    d.control = id === "allow";
    d.page = "cast";
  } else if (id === "host" || id === "login") {
    if (v !== undefined) {
      d.loginHost = macHosts[+v];
      d.fullLogin = false;
    }
    if (id === "host" && S.mac && d.loginHost === S.host) {
      d.page = "";
      openApp("mac");
      runningWindows.mac.manageDevices = false;
      d.tab = "screen";
      render();
      return;
    }
    d.mask = 0;
    d.page = "login";
  } else if (id === "macOK") {
    const m = sampleMacs[macHosts.indexOf(d.loginHost)];
    d.macMode = m?.fixed ? "1920 × 1080" : "自动分辨率";
    S.host = d.loginHost;
    S.mac = true;
    d.page = "";
    d.mask = 0;
    endFull();
    openApp("mac");
    runningWindows.mac.manageDevices = false;
    if (d.fullLogin) beginFull("mac");
    d.fullLogin = false;
    say(S.host + " · 已连接（模拟）");
  } else if (id === "macOff") {
    S.mac = false;
    if (runningWindows.mac) hide("mac", true);
    d.page = "mac";
  } else if (id === "quitNow") {
    if (d.full) hide(d.full, true);
    d.page = "";
  } else if (id === "endNow") {
    runningWindows = {};
    S.active = S.menu = "";
    S.mac = false;
    endFull();
    switchMode("portrait");
    d.service = false;
    d.page = "stopped";
  } else if (id === "unfull") endFull();
  else {
    if (id === "macFail") d.mask = 0;
    if (id === "deny") d.pairCode = "";
    d.page = id;
  }
  if (d.page && d.focus === "screen") d.focus = "pair";
  render();
}
function moveCursor() {
  const c = $("fakeCursor");
  c.style.cssText = `display:block;left:${dual.cursor[0] * 100}%;top:${dual.cursor[1] * 100}%`;
}
function clickPad(right) {
  const r = $("stage").getBoundingClientRect(),
    [x, y] = dual.cursor;
  const clientX = r.left + r.width * x,
    clientY = r.top + r.height * y;
  const el = document
    .elementsFromPoint(clientX, clientY)
    .find((n) => n.closest("#stage"));
  if (!el?.closest("#stage")) {
    say("请切换到双屏预览或桌面");
    return;
  }
  moveCursor();
  const event = (t) =>
    el.dispatchEvent(
      new MouseEvent(t, {
        bubbles: true,
        cancelable: true,
        clientX,
        clientY,
        button: right ? 2 : 0,
      }),
    );
  if (!right) event("pointerdown");
  event(right ? "contextmenu" : "click");
}
function padEvents() {
  const pad = $("touchField");
  const surface = dual.pad && dual.mode === "landscape";
  let p;
  pad.onpointerdown = (e) => {
    if (dual.passActive) {
      phoneAction("passthrough");
      return;
    }
    p = { x: e.clientX, y: e.clientY, sum: 0, time: e.timeStamp };
    pad.setPointerCapture(e.pointerId);
    moveCursor();
  };
  pad.onpointermove = (e) => {
    if (!p) return;
    const dx = e.clientX - p.x,
      dy = e.clientY - p.y;
    p.sum += Math.abs(dx) + Math.abs(dy);
    p.x = e.clientX;
    p.y = e.clientY;
    const rect = pad.getBoundingClientRect(),
      width = Math.max(150, rect.width);
    dual.cursor = dual.cursor.map((v, i) =>
      Math.min(
        0.995,
        Math.max(
          0.005,
          v + (i ? dy / (surface ? rect.height : width) : dx / width),
        ),
      ),
    );
    moveCursor();
  };
  pad.onpointerup = (e) => {
    if (p && p.sum < 6) clickPad(e.timeStamp - p.time >= 500);
    p = null;
  };
  pad.onpointercancel = () => (p = null);
}
function extraAction(cmd, v) {
  const d = dual;
  if (cmd === "shiftWindow") {
    const w = runningWindows[S.active];
    w.snap = "";
    w.x = w.x < 0 ? 0 : bounds().w - w.w;
    S.menu = "";
  } else if (cmd === "macDevices" || cmd === "macResume") {
    runningWindows.mac.manageDevices = cmd === "macDevices";
  } else if (cmd === "macPanel") {
    d.page = "mac";
    S.menu = "";
  } else if (cmd === "fav") {
    d.favorites = d.favorites.includes(v)
      ? d.favorites.filter((k) => k !== v)
      : [...d.favorites, v];
    S.menu = "launch";
  } else if (cmd === "top") {
    const w = runningWindows[S.active];
    w.top = !w.top;
    S.menu = "";
  } else if (cmd === "fullscreen") {
    if (runningWindows[v]) beginFull(v);
  } else if (cmd === "full") {
    if (v) {
      openApp(v);
      if (runningWindows[S.active]?.app !== v) {
        render();
        return true;
      }
    }
    if (S.active) beginFull(S.active);
  } else if (cmd === "unfull") endFull();
  else if (cmd === "readAll") {
    visibleNotices().forEach((n) => (n.read = true));
  } else if (cmd === "read" || cmd === "readOpen") {
    const item = S.notifications[+v];
    item.read = true;
    if (cmd === "readOpen") return action("open:" + item[0]) || true;
  } else if (["clear", "dismiss", "clearGroup"].includes(cmd)) {
    const selected =
      cmd === "clear"
        ? visibleNotices()
        : cmd === "clearGroup"
          ? visibleNotices().filter((n) => n[0] === v)
          : [S.notifications[+v]];
    const pending = selected.filter((n) => n && !n.pinned);
    if (pending.length) {
      ask(
        `清除 ${pending.length} 条通知？`,
        pending.some((n) => apps[n[0]][1] === "Android")
          ? "手机上的对应通知也会清除。"
          : "仅清除桌面上的通知。",
        "清除",
        () => {
          S.notifications = S.notifications.filter((n) => n.pinned || !pending.includes(n));
        },
      );
    }
    return true;
  } else if (cmd === "fold") {
    d.folded.has(v) ? d.folded.delete(v) : d.folded.add(v);
  } else return false;
  render();
  return true;
}
window.addEventListener("blur", () => {
  if (dual.keysDown.length || dual.shift || dual.passActive) {
    dual.passActive = false;
    dual.shift = false;
    dual.keysDown = [];
    phoneRender();
  }
});
