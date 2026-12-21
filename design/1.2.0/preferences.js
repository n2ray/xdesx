const extraState = {
  wall: "auto",
  solidColor: solidPresets.blue[1],
  fitMode: "fill",
  widgetPositions: {},
  appearance: "system",
  density: "standard",
  appOptions: {},
  desktopLang: "系统默认",
  uiFont: false,
  filter: "清晰",
  fps: "自动",
  rotation: "0°",

  mouseRate: "标准",
  padRate: "标准",
  padType: "MacBook",
  exempt: false,
  ubuntuPage: "system",
  install: "ready",
  cache: true,
  storage: false,
  driver: "Mesa Turnip",
  driverReady: false,
  activeDriver: "Mesa Turnip",
  locale: "跟随 xdesx 语言",
  zone: "跟随手机时区",
  savedLocale: "跟随 xdesx 语言",
  savedZone: "跟随手机时区",
  keys: [],
  ssh: false,
  lan: false,
  sshFail: false,
  layers: true,
  locked: false,
  // The initial sample includes phone notifications from an authorized service.
  portal: true,
  noticeReady: true,
};
const prefStorage = "xdesx-preview-v5";
const savedFields = [
  "wall",
  "solidColor",
  "fitMode",
  "widgetPositions",
  "fnPosition",
  "widgets",
  "smallWeather",
  "locked",
  "density",
  "appOptions",
  "keyProfiles",
];
let imageURL = "",
  pictureName = "",
  wallRevision = 0;
function saveDesktop() {
  try {
    localStorage.setItem(
      prefStorage,
      JSON.stringify(Object.fromEntries(savedFields.map((k) => [k, S[k]]))),
    );
  } catch {
    toast("浏览器未允许保存，当前改动只在本次预览有效");
  }
}
function pictureStore(op, value) {
  return new Promise((resolve, reject) => {
    const req = indexedDB.open(prefStorage, 1);
    req.onupgradeneeded = () => req.result.createObjectStore("pictures");
    req.onerror = () => reject(req.error);
    req.onsuccess = () => {
      const db = req.result,
        tx = db.transaction(
          "pictures",
          op === "get" ? "readonly" : "readwrite",
        ),
        store = tx.objectStore("pictures");
      const io = op === "put" ? store.put(value, "wall") : store[op]("wall");
      tx.oncomplete = () => {
        db.close();
        resolve(io.result);
      };
      tx.onabort = () => {
        db.close();
        reject(tx.error);
      };
    };
  });
}
function showPhoto(file) {
  if (imageURL) URL.revokeObjectURL(imageURL);
  imageURL = file ? URL.createObjectURL(file) : "";
  pictureName = file?.name || "";
  root.style.setProperty("--custom", file ? `url("${imageURL}")` : "none");
}
function initDesktop() {
  Object.assign(S, extraState);
  try {
    const saved = JSON.parse(localStorage.getItem(prefStorage) || "{}");
    for (const key of savedFields) if (key in saved) S[key] = saved[key];
  } catch {}
  if (Object.hasOwn(solidPresets,S.wall)) {
    S.solidColor=solidPresets[S.wall][1];
    S.wall="solid";
  }
  if (!isSolidColor(S.solidColor)) S.solidColor=extraState.solidColor;
  if (!Object.hasOwn(wallChoices,S.wall) && !["custom","solid"].includes(S.wall)) S.wall="auto";
  bindSolidPicker($("workspace"), color=>{
    S.solidColor=color;
    preferenceAction("wall","solid");
  });
  if (opts.has("theme"))
    S.appearance = opts.get("theme") === "dark" ? "dark" : "light";
  S.dark =
    S.appearance === "system"
      ? matchMedia("(prefers-color-scheme: dark)").matches
      : S.appearance === "dark";
  const version = wallRevision;
  pictureStore("get")
    .then((file) => {
      if (version !== wallRevision || !file) return;
      showPhoto(file);
      applyWall();
      if (S.tab === "wallpaper" && $("win-settings")) windows();
    })
    .catch(() => {});
  $("upload").addEventListener("change", async (e) => {
    const file = e.target.files[0];
    e.target.value = "";
    if (!file) return;
    if (!/^image\/(jpeg|png|webp|avif|bmp)$/i.test(file.type)) {
      toast("请选择 JPG、PNG、WebP、AVIF 或 BMP 图片");
      return;
    }
    const img = new Image(),
      url = URL.createObjectURL(file);
    try {
      img.src = url;
      await img.decode();
    } catch {
      toast("图片未能打开，原壁纸已保留");
      return;
    } finally {
      URL.revokeObjectURL(url);
    }
    wallRevision++;
    showPhoto(file);
    S.wall = "custom";
    saveDesktop();
    render();
    try {
      await pictureStore("put", file);
      toast("已设为桌面背景，图片仅保存在本机浏览器");
    } catch {
      toast("当前浏览器无法保存图片，壁纸仅本次有效");
    }
  });
  setupDrag();
  matchMedia("(prefers-color-scheme: dark)").addEventListener("change", (e) => {
    if (S.appearance === "system") {
      S.dark = e.matches;
      render();
    }
  });
}
function applyWall() {
  const choice =
    S.wall === "auto" || (S.wall === "custom" && !imageURL)
      ? S.dark
        ? "night"
        : "day"
      : S.wall;
  if (choice==="solid") {
    root.style.setProperty("--desktop-color",S.solidColor);
    root.style.setProperty("--desktop-ink",solidInk(S.solidColor));
    root.style.setProperty("--wall","linear-gradient(var(--desktop-color),var(--desktop-color))");
  } else root.style.setProperty("--wall", `var(--${choice})`);
  const sky = $("sky");
  sky.style.backgroundSize =
    choice === "custom" && S.fitMode === "fit" ? "contain" : "cover";
  sky.dataset.tone = choice;
  $("widgets").dataset.tone = choice;
}
function wallpaperPage() {
  const title = S.wall==="solid" ? "纯色 · "+S.solidColor.toUpperCase() :
    S.wall==="auto" ? "折光 · 跟随系统" : wallChoices[S.wall] || pictureName || "我的图片";
  return (
    `<div class="wallhero"><div class="wallview" style="background-size:${S.wall === "custom" && S.fitMode === "fit" ? "contain" : "cover"}"></div><div class="fill"><b>${esc(title)}</b><small>仅用于当前桌面</small>${button("pref:pick", I("image", 16) + "选择本地图片…", "primary")}</div></div>` +
    hd("默认壁纸") +
    `<div class="wallset">${Object.entries(wallChoices)
      .map(([k, t]) =>
        button(
          "wall:" + k,
          `<i style="background-image:var(--${k})"></i><span>${t}</span>${S.wall === k ? tick(true) : ""}`,
          S.wall === k ? "on" : "",
        ),
      )
      .join("")}</div>` +
    hd("纯色背景") +
    solidPicker(S.solidColor,S.wall==="solid") +
    hd("我的图片") +
    card(
      (imageURL
        ? row(
            "wall:custom",
            "image",
            `<span class="ell">${esc(pictureName)}</span>`,
            tick(S.wall === "custom"),
          )
        : "") +
        setting(
          "图片布局",
          pick("fitMode", [
            ["fill", "填满"],
            ["fit", "适应"],
          ]),
          "填满会裁切边缘，适应保留整张图片。",
        ) +
        (imageURL ? row("pref:forget", "trash-2", "移除本地壁纸副本") : ""),
    ) +
    hd("桌面小组件") +
    card(
      row(
        "menu:widgets",
        "blocks",
        "管理小组件",
        arrow,
        `${S.widgets.length} 个`,
      ) +
        toggle("locked", "lock-keyhole", "锁定小组件位置") +
        row("pref:arrange", "rotate-ccw", "还原小组件位置"),
    )
  );
}
function setWidgetXY(el, x, y) {
  const space = $("widgets"),
    dx = Math.max(0, space.clientWidth - el.offsetWidth),
    dy = Math.max(0, space.clientHeight - el.offsetHeight);
  x = Math.max(0, Math.min(x, dx));
  y = Math.max(0, Math.min(y, dy));
  Object.assign(el.style, {
    left: x + "px",
    top: y + "px",
    right: "auto",
    bottom: "auto",
    transform: "none",
  });
  return [dx ? x / dx : 0, dy ? y / dy : 0];
}
function positionWidgets() {
  const box = $("widgets");
  box.classList.toggle("locked", S.locked);
  box.classList.toggle("small", !!S.smallWeather);
  for (const el of box.children) {
    const pos = S.widgetPositions[el.dataset.widget];
    el.classList.toggle("relocated", !!pos);
    if (pos)
      setWidgetXY(
        el,
        (box.clientWidth - el.offsetWidth) * pos[0],
        (box.clientHeight - el.offsetHeight) * pos[1],
      );
  }
}
function setupDrag() {
  const box = $("widgets");
  const coordinates = (el) => {
    const a = el.getBoundingClientRect(),
      b = box.getBoundingClientRect(),
      scale = box.clientWidth / b.width;
    return { x: (a.left - b.left) * scale, y: (a.top - b.top) * scale };
  };
  let move,
    ignoreClick = false;
  box.addEventListener("pointerdown", (e) => {
    ignoreClick = false;
    const el = e.target.closest("[data-widget]");
    if (
      !el ||
      dialog ||
      S.locked ||
      e.button !== 0 ||
      !e.isPrimary ||
      e.target.closest(".widget .square")
    )
      return;
    move = { el, id: e.pointerId, ...coordinates(el), origin: point(e) };
  });
  document.addEventListener("pointermove", (e) => {
    if (!move || move.id !== e.pointerId) return;
    const [x, y] = point(e),
      dx = x - move.origin[0],
      dy = y - move.origin[1],
      el = move.el;
    if (!move.pos) {
      if (Math.hypot(dx, dy) < 5) return;
      el.setPointerCapture(e.pointerId);
      el.classList.add("moving", "relocated");
      S.menu = "";
      renderBar();
      popup();
    }
    move.pos = setWidgetXY(el, move.x + dx, move.y + dy);
  });
  const end = (e) => {
    if (!move || move.id !== e.pointerId) return;
    if (move.pos) {
      if (e.type === "pointerup") {
        S.widgetPositions[move.el.dataset.widget] = move.pos;
        saveDesktop();
      } else setWidgetXY(move.el, move.x, move.y);
      move.el.classList.remove("moving");
      ignoreClick = true;
      setTimeout(() => (ignoreClick = false), 0);
    }
    move = null;
  };
  for (const ev of ["pointerup", "pointercancel"])
    document.addEventListener(ev, end, true);
  box.addEventListener(
    "click",
    (e) => {
      if (ignoreClick) {
        e.stopPropagation();
        e.preventDefault();
      }
    },
    true,
  );
  box.addEventListener("keydown", (e) => {
    const el = e.target.closest("[data-widget]");
    if (!el || S.locked || !e.key.startsWith("Arrow")) return;
    const dist = e.shiftKey ? 32 : 8,
      { x, y } = coordinates(el);
    el.classList.add("relocated");
    S.widgetPositions[el.dataset.widget] = setWidgetXY(
      el,
      x + dist * ((e.key === "ArrowRight") - (e.key === "ArrowLeft")),
      y + dist * ((e.key === "ArrowDown") - (e.key === "ArrowUp")),
    );
    saveDesktop();
    e.preventDefault();
    e.stopPropagation();
  });
}
function pick(key, choices) {
  return choose(
    key,
    choices.map((v) => (Array.isArray(v) ? v : [v, v])),
    S[key],
  );
}
const group = (label, content) => hd(label) + card(content);
const prefButton = (action, label, disabled = false, cls = "on") =>
  button("pref:" + action, label, cls).replace(
    "<button ",
    disabled ? "<button disabled " : "<button ",
  );
function displayPage() {
  return (
    card(
      `<div class="displayCard"><div class="screen"></div><div><h3>${esc(targetName())}</h3><p>${physical().join(" × ")} · 60 Hz</p><small>${modeTitle[dual.mode]} · ${dual.fault ? "显示异常" : external() ? "已连接" : "使用中"}</small><small>桌面当前渲染尺寸　${renderSize()}</small></div></div>`,
    ) +
    group(
      "缩放与分辨率",
      setting("界面大小", scaleSelect(true), "调整面板、窗口和图标大小") +
        setting(
          "渲染分辨率",
          pick("ratio", [
            [1, "原生"],
            [0.67, "67%"],
            [0.5, "50%"],
          ]),
          external() ? "保持外屏输出尺寸" : "仅调整桌面渲染尺寸",
        ) +
        setting("缩放方式", pick("filter", ["关闭", "清晰", "FSR", "像素"])),
    ) +
    group(
      external() ? "外屏输出" : "屏幕输出",
      setting(
        "帧率上限",
        pick("fps", ["自动", "30", "60", "120"]),
        S.fps === "自动" ? "跟随屏幕刷新率" : "最高 " + S.fps + " 帧/秒",
      ) +
        (dual.mode === "wired"
          ? setting("外屏旋转", pick("rotation", ["0°", "90°", "180°", "270°"]))
          : ""),
    )
  );
}
function stylePage() {
  return (
    group(
      "界面",
      setting(
          "桌面密度",
          pick("density", [
            ["standard", "标准"],
            ["compact", "紧凑"],
          ]),
          "调整菜单和列表间距，手机触控区保持不变",
        ) +
        setting(
          "语言",
          pick("desktopLang", ["系统默认", "English", "简体中文", "繁體中文"]),
        ),
    ) +
    group(
      "小字优化字体",
      setting(
        "更纱黑体 UI",
        prefButton("font", S.uiFont ? "删除字体" : "下载（约 25 MB）"),
        (S.uiFont ? "已安装" : "未安装") +
          " · 用于 xdesx 和 Linux 程序。占用约 48 MB，重新打开桌面和应用后生效。",
      ),
    ) +
    group(
      "顶部面板",
      toggle("battery", "battery-full", "显示电量百分比") +
        toggle("clock", "clock", "使用 24 小时制"),
    )
  );
}

function ubuntuStatus() {
  return {
    ready: "已安装",
    missing: "未安装",
    downloading: "正在下载",
    paused: "下载已暂停",
    installing: "正在安装",
  }[S.install];
}
function ubuntuPage() {
  const state = S.install,
    ready = state === "ready",
    busy = state === "installing",
    down = state === "downloading",
    status = ubuntuStatus();
  const control = ready
    ? prefButton(
        "restart",
        "重启 Ubuntu",
        false,
        S.driver !== S.activeDriver ? "primary" : "on",
      )
    : down
      ? prefButton("pauseInstall", "暂停下载")
      : prefButton(
          "install",
          busy
            ? "正在安装…"
            : state === "paused"
              ? "继续下载"
              : "安装 Ubuntu 核心",
          busy,
          "primary",
        );
  const hero = `<div class="ubuntuHead">${icon("ubuntu")}<div class="fill"><h3>Ubuntu 26.04 LTS</h3><small>${status} · ARM64 · Burrow</small></div>${control}</div>`;
  const nav = `<div class="subnav">${Object.entries(ubuntuParts)
    .map(([v, n]) => button("part:" + v, n, S.ubuntuPage === v ? "on" : ""))
    .join("")}</div>`;
  let body = "";
  if (S.ubuntuPage === "system") {
    body =
      group(
        "安装与维护",
        setting(
          "Linux 应用",
          prefButton("refresh", "刷新应用列表", !ready),
          "重新读取启动菜单中的 Linux 应用",
        ) +
          setting(
            "安装包缓存",
            prefButton("cache", "清除缓存", !S.cache || busy || down),
            state === "paused"
              ? "保留已下载的部分，可继续下载。"
              : S.cache
                ? "已保留安装包，可离线重置。清除后不影响现有应用。"
                : "没有安装包缓存。下次重置需要重新下载。",
          ),
      ) +
      group(
        "系统恢复",
        setting(
          "重置系统",
          prefButton("wipe", "重置系统…", !ready, "danger"),
          "清空系统和主目录，恢复为全新 Ubuntu。",
        ) +
          setting(
            "删除 Ubuntu",
            prefButton("remove", "删除 Ubuntu…", !ready, "danger"),
            "移除系统、主目录和已下载的镜像。",
          ),
      ) +
      `<p class="footnote">预览操作只改变页面状态。${ready ? button("pref:empty", "预览未安装状态", "muted") : ""}</p>`;
  } else if (S.ubuntuPage === "storage") {
    body =
      group(
        "共享文件",
        row(
          "pref:shared",
          "folder",
          "共享文件夹",
          arrow,
          "/mnt/xdesx · 安卓系统文件选择器中打开 xdesx。卸载前请另存文件。",
        ),
      ) +
      group(
        "手机存储",
        setting(
          "手机公共文件",
          prefButton("storage", S.storage ? "修改授权" : "开启授权"),
          S.storage ? "已开启 · /mnt/phone" : "未开启",
        ) +
          `<p class="explain">允许 Ubuntu 应用和 SSH 会话读取、修改和删除手机公共文件。更改授权后，请重启 Ubuntu 和已开启的 SSH 服务。Thunar 删除的文件可能无法恢复。</p><code>sudo apt install thunar</code>`,
      );
  } else if (S.ubuntuPage === "graphics") {
    body =
      group(
        "Linux 图形驱动",
        setting(
          "Vulkan 驱动",
          pick("driver", ["Mesa Turnip", "高通原厂"]).replace(
            'value="高通原厂"',
            (S.driverReady ? "" : "disabled ") + 'value="高通原厂"',
          ),
          ready ? "当前使用 " + S.activeDriver : "安装 Ubuntu 后生效",
        ) +
          setting(
            "高通原厂驱动",
            prefButton("driverTest", "检测高通原厂驱动", S.driverReady),
            S.driverReady ? "模拟检测通过" : "通过检测后才可选择",
          ) +
          (ready && S.driver !== S.activeDriver
            ? '<p class="explain">驱动更改待生效。请先保存工作，再重启 Ubuntu。</p>'
            : ""),
      ) +
      `<p class="footnote">切换驱动后须重启 Ubuntu。此预览不会检测设备。</p>`;
  } else if (!ready) {
    body = card('<p class="explain">安装 Ubuntu 核心后即可配置此项。</p>');
  } else if (S.ubuntuPage === "region") {
    const zones = [
      "跟随手机时区",
      ...new Set([
        "Asia/Shanghai",
        "Europe/Berlin",
        "Asia/Taipei",
        "Asia/Hong_Kong",
        "UTC",
        ...(Intl.supportedValuesOf?.("timeZone") || []),
      ]),
    ];
    body = group(
      "地区偏好",
      setting(
        "应用语言",
        pick("locale", [
          "跟随 xdesx 语言",
          "简体中文",
          "繁體中文",
          "English (US)",
          "Deutsch",
        ]),
      ) +
        setting(
          "时区",
          `<input class="field" id="zone" list="zones" value="${esc(S.zone)}" aria-label="时区"><datalist id="zones">${zones.map((x) => `<option value="${x}"></option>`).join("")}</datalist>`,
        ) +
        setting(
          "应用设置",
          prefButton("region", "保存并重启"),
          `当前使用 ${esc(S.savedLocale)} · ${esc(S.savedZone)}`,
        ),
    );
  } else {
    const enable = toggle(
      "ssh",
      "terminal",
      "启用 SSH",
      !S.keys.length
        ? "先添加公钥才能启用 SSH。"
        : S.ssh && S.sshFail
          ? "启动失败，请重试"
          : S.ssh
            ? "SSH 正在运行 · 端口 8223"
            : "SSH 已关闭 · 端口 8223",
    );
    body =
      group(
        "远程登录",
        S.keys.length
          ? enable +
              (S.ssh && S.sshFail
                ? row("pref:retry", "refresh-cw", "重试启动 SSH")
                : "")
          : enable.replace("<button ", "<button disabled "),
      ) +
      card(
        toggle(
          "lan",
          "wifi",
          "允许从局域网或 VPN 连接",
          S.ssh && !S.sshFail
            ? S.lan
              ? "连接范围包含本机、局域网和 VPN"
              : "仅限本机连接"
            : S.lan
              ? "启动后允许局域网和 VPN 连接"
              : "启动后仅限本机连接",
        ) +
          (S.ssh && !S.sshFail
            ? `<code>ssh -p 8223 xdesk@127.0.0.1${S.lan ? "<br>ssh -p 8223 xdesk@192.0.2.10" : ""}</code>`
            : ""),
      ) +
      group(
        "SSH 公钥",
        S.keys
          .map((name, i) =>
            setting(esc(name), button("removeKey:" + i, "移除", "danger")),
          )
          .join("") + row("pref:addKey", "plus", "添加 SSH 公钥"),
      ) +
      '<p class="footnote">以 xdesk 账户登录。此处仅演示授权界面，不会启用网络服务或保存密钥。</p>';
  }
  return hero + nav + body;
}
function windowPage() {
  return (
    group(
      "窗口布局",
      toggle("restore", "panels-top-left", "记住窗口布局") +
        row("recover", "panels-top-left", "将窗口移回屏幕内", arrow),
    ) +
    group(
      "窗口快捷键",
      setting("切换窗口", "Alt + Tab", "按住 Shift 反向切换") +
        setting("关闭窗口", "Alt + F4") +
        setting("贴靠 / 最大化 / 还原", "Super + ← → ↑ ↓"),
    )
  );
}
function inputPage() {
  const speeds = ["慢", "标准", "快"];
  return (
    group("鼠标", setting("鼠标速度", pick("mouseRate", speeds))) +
    group(
      "触摸板",
      setting("触摸板手感", pick("padType", ["MacBook", "经典"])) +
        setting("触摸板速度", pick("padRate", speeds)) +
        toggle("reverse", "arrow-up-down", "自然滚动"),
    ) +
    group(
      "键盘",
      row(
        "menu:input",
        "keyboard",
        "输入法",
        arrow,
        S.lang === "中" ? "中文 · 拼音" : "English · US",
      ),
    )
  );
}
function energyPage() {
  const count = androidWindowCount();
  return (
    group(
      "安卓应用",
      setting(
        "安卓应用窗口上限",
        pick("limit", [2, 3, 4, 6, [0, "不限"]]),
        `已打开 ${count} 个安卓应用窗口，包含最小化窗口。`,
      ),
    ) +
    group(
      "后台与电量",
      setting(
        "电量优化豁免",
        prefButton("battery", S.exempt ? "修改设置" : "去开启"),
        S.exempt
          ? "已开启 · Doze 不限制 xdesx"
          : "未开启 · Doze 可能暂停网络和更新，需在手机上确认。",
      ),
    )
  );
}
function aboutPage() {
  return (
    card(
      `<div class="row brand">${mark}<h2>xdesx</h2><small data-installed>${software.installed}</small>${updateTail(true)}</div>` +
        `<p class="explain">在手机「更多」中检查更新。</p>` +
        setting("桌面", "xdesx-wm · xdesx-panel") +
        setting("渲染尺寸", renderSize()) +
        `<details><summary>开源项目致谢</summary><p class="explain">X.Org、Termux:X11、Xfce、GTK、Burrow、Ubuntu、Mesa、Turnip、Zink、OpenSSH、PipeWire、PulseAudio、Lucide、Simple Icons、SVG Logos</p></details>`,
    ) +
    group(
      "桌面合成",
      setting(
        S.layers ? "Android 独立窗口" : "XRender",
        prefButton(
          "layers",
          S.layers ? "切换到 XRender" : "启用 Android 独立窗口",
        ),
        S.layers
          ? "移动静止窗口时复用画面。"
          : S.hold
            ? "本次会话保持 XRender。"
            : "当前由 XRender 合成桌面。",
      ) +
        (!S.layers
          ? row("toggle:hold", "monitor", "本次保持 XRender", switcher("hold"))
          : "") +
        setting(
          "图层检查",
          prefButton("probe", "测试 Android 图层", S.layers),
          S.layers
            ? "切换到 XRender 后可测试。"
            : "短暂显示测试图形，不测量性能。",
        ),
    ) +
    group(
      "诊断与恢复",
      row("pref:native", "monitor", "恢复原生渲染分辨率和 1× 界面"),
    )
  );
}

function fitPublicKey() {
  const editor = $("publicKey");
  if (!editor) return;
  editor.style.height = "auto";
  editor.style.height = editor.scrollHeight + 2 + "px";
}
function keyEditor() {
  const editor = $("publicKey"),
    hint = $("keyHint");
  const normal = "自动折行显示，提交时仍需一行 OpenSSH 公钥。请勿输入私钥。";
  function update(message = normal) {
    hint.textContent = message;
    fitPublicKey();
  }
  function fillKey(value) {
    editor.value = value.trim();
    editor.focus();
    editor.setSelectionRange(0, 0);
    editor.scrollTop = 0;
    update();
  }
  editor.closest(".modal").classList.add("keyDialog");
  editor.addEventListener("input", () => update());
  $("pasteKey").onclick = async () => {
    try {
      const value = await navigator.clipboard.readText();
      if (!editor.isConnected) return;
      if (!value.trim()) {
        editor.focus();
        update("剪贴板没有文本，请先复制一行 OpenSSH 公钥。");
        return;
      }
      if (value.includes("PRIVATE KEY-----")) {
        editor.focus();
        update("剪贴板内容疑似私钥，已拒绝粘贴。请复制 .pub 文件中的公钥。");
        return;
      }
      fillKey(value);
    } catch {
      if (!editor.isConnected) return;
      editor.focus();
      update("浏览器未允许读取剪贴板。请按 ⌘V、Ctrl+V 或长按文本框粘贴。");
    }
  };
  $("sampleKey").onclick = () =>
    fillKey("ssh-ed25519 AAAADemoOnly xdesk@studio");
  editor.focus();
  update();
}

let acceptPreference, installTimer;
function ask(title, description, label, accept) {
  messages.preference = [title, description, label];
  acceptPreference = accept;
  modal("preference");
}
function setInstall(state) {
  clearTimeout(installTimer);
  S.install = state;
  S.linux = state === "ready";
  if (state === "installing" || state === "downloading") {
    installTimer = setTimeout(
      () => {
        setInstall(state === "downloading" ? "installing" : "ready");
        if (S.linux) {
          S.cache = true;
          toast("Ubuntu 已安装（预览）");
        }
        render();
      },
      state === "downloading" ? 4500 : 1500,
    );
  }
}
function stopLinux() {
  for (const [id, w] of Object.entries(runningWindows))
    if (apps[w.app][1] === "Linux") hide(id, true);
}
function restartLinux() {
  stopLinux();
  S.activeDriver = S.driver;
  if (S.ubuntuPage === "region") {
    S.savedLocale = S.locale;
    S.savedZone = S.zone;
  }
  toast("Ubuntu 已重启（预览）");
}
function preferenceAction(cmd, v) {
  if (cmd === "part") {
    S.ubuntuPage = v;
    render();
    $("win-settings").querySelector(".detail").scrollTop = 0;
    return;
  }
  if (cmd === "wall") {
    S.wall = v;
    saveDesktop();
    render();
    return;
  }
  if (cmd === "removeKey")
    return ask(
      "移除此公钥？",
      "已建立的会话不会因此断开。移除最后一把公钥后关闭 SSH。",
      "移除",
      () => {
        S.keys.splice(+v, 1);
        if (!S.keys.length) S.ssh = S.sshFail = false;
      },
    );
  switch (v) {
    case "shared":
      if (!S.linux) {
        S.ubuntuPage = "system";
        toast("请先安装 Ubuntu 核心");
        break;
      }
      openApp("files");
      runningWindows[S.active].folder = "共享文件夹";
      break;
    case "pick":
      $("upload").click();
      return;
    case "forget":
      return ask("移除本地壁纸副本？", "这不会影响原始文件。", "移除", () => {
        wallRevision++;
        showPhoto(null);
        if (S.wall === "custom") S.wall = "auto";
        saveDesktop();
        pictureStore("delete").catch(() => toast("浏览器未允许删除副本"));
      });
    case "arrange":
      S.widgetPositions = {};
      saveDesktop();
      toast("已还原小组件位置");
      break;
    case "font":
      return ask(
        S.uiFont ? "删除更纱黑体 UI？" : "下载更纱黑体 UI？",
        "下次打开桌面和应用时生效。此预览不会修改字体文件。",
        S.uiFont ? "模拟删除" : "模拟下载",
        () => {
          S.uiFont = !S.uiFont;
        },
      );
    case "empty":
      dual.sshSample = null;
      stopLinux();
      setInstall("missing");
      S.cache = false;
      S.ssh = S.sshFail = S.lan = false;
      S.keys = [];
      break;
    case "install":
      if (S.install === "paused") setInstall("downloading");
      else
        return ask(
          "安装 Ubuntu 核心？",
          "将演示下载、安装和应用列表更新。不会下载任何文件。",
          "开始安装",
          () => setInstall(S.cache ? "installing" : "downloading"),
        );
      break;
    case "pauseInstall":
      S.cache = true;
      setInstall("paused");
      break;
    case "cache":
      return ask(
        "清除安装包缓存？",
        "已安装的系统和个人文件不受影响。",
        "清除缓存",
        () => {
          S.cache = false;
          if (S.install === "paused") setInstall("missing");
        },
      );
    case "refresh":
      toast(
        "已刷新 " +
          Object.values(apps).filter((a) => a[1] === "Linux").length +
          " 个 Linux 应用（预览）",
      );
      break;
    case "region":
      if (S.zone !== "跟随手机时区") {
        try {
          new Intl.DateTimeFormat("zh-CN", { timeZone: S.zone });
        } catch {
          toast("请选择有效时区，例如 Europe/Berlin");
          $("zone").focus();
          return;
        }
      }
      return ask(
        "保存并重启 Ubuntu？",
        "语言与时区将应用到 Linux 应用。重启会关闭所有 Linux 窗口。",
        "保存并重启",
        restartLinux,
      );
    case "restart":
      return ask(
        "重启 Ubuntu？",
        "重启将关闭 Linux 窗口。" +
          (S.ssh && !S.sshFail ? "SSH 会话也会断开。" : "") +
          "请先保存工作。安卓应用保持运行。",
        "重启 Ubuntu",
        restartLinux,
      );
    case "remove":
    case "wipe": {
      const remove = v === "remove";
      return ask(
        remove ? "删除 Ubuntu？" : "重置 Ubuntu 系统？",
        `将关闭所有 Linux 窗口，清空系统和主目录${remove ? "，并删除安装镜像" : "，然后重新安装系统"}。共享文件夹 /mnt/xdesx 不受影响。此操作仅在预览中模拟。`,
        remove ? "删除 Ubuntu" : "确认重置",
        () => {
          stopLinux();
          S.keys = [];
          dual.sshSample = null;
          S.ssh = S.sshFail = S.lan = false;
          S.locale = S.savedLocale = extraState.locale;
          S.zone = S.savedZone = extraState.zone;
          S.activeDriver = S.driver = extraState.driver;
          if (remove) S.cache = false;
          setInstall(
            remove ? "missing" : S.cache ? "installing" : "downloading",
          );
        },
      );
    }
    case "driverTest":
      S.driverReady = true;
      toast("模拟检测通过，现在可以选择高通原厂驱动");
      break;
    case "addKey":
      ask(
        "添加 SSH 公钥",
        '<span class="keyTools"><label for="publicKey">OpenSSH 公钥</label><button type="button" class="on" id="pasteKey">' +
          I("clipboard", 16) +
          '粘贴</button></span><textarea rows="6" id="publicKey" wrap="soft" spellcheck="false" autocapitalize="off" autocomplete="off" autocorrect="off" placeholder="ssh-ed25519 …" aria-label="SSH 公钥" aria-describedby="keyHint"></textarea><small id="keyHint" role="status"></small><button type="button" id="sampleKey" class="muted">填入示例</button>',
        "添加",
        () => {
          const value = $("publicKey").value.trim();
          if (
            new TextEncoder().encode(value).length > 6144 ||
            !/^(ssh-(ed25519|rsa)|ecdsa-sha2-nistp\d+) [a-zA-Z0-9+/=]+( [^\r\n]*)?$/.test(
              value,
            )
          ) {
            $("keyHint").textContent =
              "请输入一行 OpenSSH 格式的公钥，最多 6144 字节。";
            $("publicKey").focus();
            return false;
          }
          S.keys.push(
            value.split(" ").slice(2).join(" ").slice(0, 48) ||
              "公钥 " + (S.keys.length + 1),
          );
        },
      );
      keyEditor();
      return;
    case "ssh":
    case "lan":
      if (v === "ssh" && !S.keys.length) return;
      if ((v === "lan" && !S.lan) || S.ssh)
        return ask(
          v === "ssh"
            ? "关闭 SSH？"
            : S.lan
              ? "仅限本机连接？"
              : "允许局域网或 VPN 连接？",
          S.ssh && !S.sshFail
            ? "更改将中断现有 SSH 会话。"
            : v === "lan" && !S.lan
              ? "只应向可信网络开放。此预览不启动任何网络服务。"
              : "设置将在下次启动服务时生效。",
          "确认",
          () => {
            S[v] = !S[v];
            if (v === "ssh") S.sshFail = false;
          },
        );
      S[v] = !S[v];
      break;
    case "retry":
      if (!S.ssh || !S.sshFail || !S.keys.length) return;
      S.sshFail = false;
      toast("SSH 服务已重新启动（预览）");
      break;
    case "rebind":
      if (!S.portal || S.noticeReady) return;
      S.noticeReady = true;
      toast("手机通知服务已连接（预览）");
      break;
    case "storage":
    case "battery":
    case "portal": {
      const k = v === "battery" ? "exempt" : v;
      return ask(
        {
          storage: "手机公共文件访问权限",
          battery: "电量优化豁免",
          portal: "手机通知访问设置",
        }[v],
        "正式版将在手机系统设置里确认。此处只演示权限变化。",
        S[k] ? "模拟关闭" : "模拟允许",
        () => {
          S[k] = !S[k];
          if (k === "portal") S.noticeReady = S.portal;
        },
      );
    }
    case "native":
      S.ratio = 1;
      S.scale = 1;
      toast("已恢复原生渲染分辨率和 1× 界面");
      break;
    case "layers":
      S.layers = !S.layers;
      S.hold = false;
      break;
    case "probe":
      $("stage").classList.add("probe");
      setTimeout(() => $("stage").classList.remove("probe"), 1800);
      return;
  }
  render();
}
