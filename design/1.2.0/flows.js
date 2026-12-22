// The preview stores app preferences only. All devices and sessions are local examples.
const sampleMacs = [
  {
    address: "macbook.local",
    account: "studio",
    fixed: false,
    credential: true,
  },
  {
    address: "mini.local",
    account: "",
    fixed: false,
    credential: false,
  },
];
const problem12 = '<small class="invalid12" role="alert"></small>';
function invalid12(id, message) {
  const input = $(id);
  input.closest(".pbody,.modal").querySelector(".invalid12").textContent =
    message;
  input.setAttribute("aria-invalid", "true");
  input.focus();
  return false;
}
function form12(title, html, save, label = "保存") {
  S.menu = "";
  popup();
  renderBar();
  ask(title, "", label, save);
  const el = $("dialog").querySelector(".modal");
  el.classList.add("form12");
  el.querySelector("p").outerHTML =
    '<div class="formBody">' + html + problem12 + "</div>";
  el.querySelector("input,select,button").focus();
}
function appPreferences(id) {
  const [name, type] = apps[id];
  const prev = S.appOptions[id] || {};
  if (type === "Linux") {
    form12(
      "兼容性 · " + name,
      option12(
        "title12",
        "使用系统标题栏",
        prev.title,
        "用于有独立主窗口的 Linux 应用",
      ) +
        "<p>兼容性配置由 Ubuntu 中的应用配置工具管理。可在该工具中读取 GPU、检查依赖、导入、导出或重置配置。</p>" +
        option12(
          "profile12",
          "保存后打开应用兼容性配置",
          false,
          "新会话使用已保存的配置",
        ),
      () => {
        S.appOptions[id] = { title: $("title12").checked };
        saveDesktop();
        if ($("profile12").checked) {
          dual.profileTarget = id;
          openApp("profilesTool");
        }
      },
    );
    return;
  }
  form12(
    "应用属性 · " + name,
    `<label class="field12"><span>启动窗口</span><select id="launch12">${["默认", "手机比例", "兼容模式"].map((t) => "<option " + (prev.mode === t ? "selected" : "") + ">" + t + "</option>").join("")}</select></label>
    <label class="field12"><span>相对大小</span><output id="relative12">${prev.size || 100}%</output>
      <input type="range" min="50" max="150" step="5" id="percent12" value="${prev.size || 100}"></label>
    ${option12("follow12", "跟随桌面缩放", prev.follow !== false, "关闭后可指定应用的基础 DPI")}
    ${field12("dpi12", "基础 DPI", prev.dpi || Math.round(160 * (S.scale || 1)), 'type="number" min="96" max="640"')}
    <small>范围 96–640 DPI。设置只影响此应用，下次打开时生效。</small>`,
    () => {
      const dpi = $("dpi12").valueAsNumber,
        follow = $("follow12").checked;
      if (!follow && (!Number.isInteger(dpi) || dpi < 96 || dpi > 640))
        return invalid12("dpi12", "请输入 96 到 640 之间的整数");
      S.appOptions[id] = {
        mode: $("launch12").value,
        size: +$("percent12").value,
        follow,
        dpi: follow ? prev.dpi : dpi,
      };
      saveDesktop();
      toast("已保存 · 下次打开时生效");
    },
  );
  $("percent12").oninput = (e) =>
    ($("relative12").textContent = e.target.value + "%");
  $("follow12").onchange = () => {
    $("dpi12").disabled = $("follow12").checked;
    $("dpi12").closest("label").hidden = $("follow12").checked;
    $("dialog").querySelector(".invalid12").textContent = "";
  };
  $("follow12").onchange();
}
function deviceForm(i) {
  const m = sampleMacs[i] || {};
  return (
    field12(
      "macName",
      "设备名称",
      macHosts[i] || "",
      'maxlength="48" placeholder="选填，默认使用设备地址"',
    ) +
    field12(
      "host",
      "Mac 地址",
      m.address || "",
      'maxlength="128" placeholder="studio.local"',
    ) +
    field12(
      "macUser",
      "账户",
      m.account || "",
      'maxlength="64" placeholder="请输入 Mac 账户" required',
    ) +
    option12(
      "macFixed",
      "固定 1080p",
      m.fixed ?? false,
      "默认自动适配。勾选后下次连接使用 1920 × 1080（16∶9）。",
    ) +
    (m.credential
      ? option12(
          "macForget",
          "清除此设备的已保存凭据",
          false,
          "保存后生效，下次需重新登录",
        )
      : "")
  );
}
function saveDevice(i) {
  const address = $("host").value.trim(),
    name = $("macName").value.trim() || address,
    account = $("macUser").value.trim();
  if (!account) return invalid12("macUser", "请填写账户");
  if (!name) return invalid12("host", "请填写设备地址");
  if (!address || /\s/.test(address))
    return invalid12("host", "请填写不含空格的设备地址");
  if (macHosts.some((n, j) => i !== j && n === name))
    return invalid12("macName", "此名称已被其他设备使用");
  if (
    sampleMacs.some(
      (m, j) => i !== j && m.address.toLowerCase() === address.toLowerCase() && m.account === account,
    )
  )
    return invalid12("host", "此地址和账户已在列表中");
  if (S.mac && S.host === macHosts[i]) S.host = name;
  macHosts[i] = name;
  sampleMacs[i] = {
    address,
    account,
    fixed: $("macFixed").checked,
    credential: !!sampleMacs[i]?.credential && !$("macForget")?.checked,
  };
  return true;
}
function deviceRows() {
  return (
    macHosts
      .map(
        (name, i) =>
          `<div class="device12">${pr("host:" + i, "laptop", esc(name), S.mac && S.host === name ? "已连接" : "登录", "")}${phoneMenu("manage:" + i, "设备设置", "settings", "onlyIcon")}</div>`,
      )
      .join("") || "<p>还没有保存的 Mac。添加设备后即可登录。</p>"
  );
}
function desktopDevices() {
  return macHosts
    .map(
      (name, i) =>
        `<div class="device12">${row("macLogin:" + i, "laptop", esc(name), S.mac && S.host === name ? "已连接" : "连接", esc(sampleMacs[i].address))}${ib("macLoginFull:" + i, "maximize", "直接在外屏全屏打开")}${ib("macEdit:" + i, "settings", "设备设置")}${ib("macRemove:" + i, "trash-2", "移除设备")}</div>`,
    )
    .join("");
}
function removeDevice(i) {
  if (macHosts[i] === S.host && S.mac) {
    S.mac = false;
    if (dual.full === "mac") endFull();
  }
  macHosts.splice(i, 1);
  sampleMacs.splice(i, 1);
}
function profileAction(cmd, v) {
  const i = Number(v);
  if (cmd === "systemFrame") {
    S.appOptions[v] = { ...S.appOptions[v], title: !S.appOptions[v]?.title };
    saveDesktop();
    S.menu = "";
    render();
  } else if (cmd === "compat") compatAction(v);
  else if (cmd === "options") appPreferences(v);
  else if (cmd === "confirm" && v === "mac")
    form12("添加 Mac", deviceForm(macHosts.length), () =>
      saveDevice(macHosts.length),
    );
  else if (cmd === "macEdit")
    form12("设备设置", deviceForm(i), () => saveDevice(i));
  else if (cmd === "macRemove")
    ask(
      "移除此 Mac？",
      esc(macHosts[i]) +
        " 及已保存的凭据将被移除。" +
        (S.mac && S.host === macHosts[i] ? "当前共享将断开。" : ""),
      "移除",
      () => removeDevice(i),
    );
  else if (cmd === "macLogin" || cmd === "macLoginFull") {
    dual.focus = "pair";
    dual.tab = "phone";
    phoneAction("host:" + i);
    dual.fullLogin = cmd === "macLoginFull";
    if (!dual.page && dual.fullLogin) {
      beginFull("mac");
      dual.fullLogin = false;
      render();
    }
  } else return false;
  return true;
}
// The editor stores both orders. Older previews only stored the visible keys.
function makeProfile(name, shown, available = []) {
  const clean = list => [...new Set(list.filter(k => typeof k === "string" && k))];
  const visible = clean(shown);
  const rest = clean([...available, ...keyChoices]).filter(k => !visible.includes(k));
  return { name, shown: visible, available: rest };
}
let profiles = [
  makeProfile("常用", ["Esc", "Tab", "Ctrl", "Alt", "Shift", "←", "↑", "↓", "→"]),
  makeProfile("编程", ["Esc", "Tab", "/", "-", "=", "[", "]", "{", "}"]),
  makeProfile("Mac", ["⌘", "⌥", "Shift", "Tab", "Copy", "Paste", "←", "→"]),
];
function loadKeyProfiles() {
  const saved = S.keyProfiles;
  if (!saved) return;
  const list = saved.profiles ?? Object.entries(saved.sets || {}).map(
    ([name, shown]) => ({ name, shown }),
  );
  if (!Array.isArray(list)) return;
  const loaded = [];
  for (const p of list) {
    if (typeof p?.name !== "string" || !Array.isArray(p.shown)) continue;
    const name = p.name || "默认";
    if (loaded.some(item => item.name === name)) continue;
    loaded.push(makeProfile(name, p.shown, Array.isArray(p.available) ? p.available : []));
  }
  if (!loaded.length) return;
  profiles = loaded;
  dual.keys = loaded.find(p => p.name === (saved.keys || "默认"))?.name ?? loaded[0].name;
}
const currentProfile = () => profiles.find(p => p.name === dual.keys);
function saveProfiles(profile) {
  dual.keys = profile.name;
  dual.keysDown = [];
  dual.keyScroll = 0;
  dual.shift = false;
  S.keyProfiles = { keys: dual.keys, profiles };
  saveDesktop();
}

function editProfiles() {
  const profile = currentProfile();
  const tabs = profiles.map(({name}, i) =>
    `<button role="tab" data-phone="set:${i}" aria-selected="${name === dual.keys}" title="${esc(name)}">${esc(name)}</button>`
  ).join("");
  const area = (which, title) => {
    const keys = profile[which];
    return `<section class="keyArea"><h4>${title}</h4>
      <div class="editKeys" data-zone="${which}" role="group" aria-label="${title}">
      ${keys.map((t, i) => `<button data-phone="${which}:${i}" title="${esc(keyLabel(t))}">${esc(keyLabel(t))}</button>`).join("")}</div></section>`;
  };
  return `<div class="profileBar">
    <div role="tablist" aria-label="功能键方案" class="profileTabs">${tabs}</div>
    ${phoneMenu("addProfile", "新建方案", "plus", "onlyIcon")}
    ${phoneMenu("profileMore", "更多方案操作", "more-horizontal", "onlyIcon")}
  </div>${area("shown","已显示的按键")}${area("available","候选按键")}`;
}
function profileMenu(add) {
  const i = profiles.indexOf(currentProfile());
  const item = (id, text, disabled = false) =>
    `<button data-phone="${id}" ${disabled ? "disabled" : ""}>${text}</button>`;
  const html = add
    ? item("copyKeys","复制当前方案") + item("newKeys","从默认按键开始")
    : item("renameKeys","重命名") + item("moveLeft","左移",i === 0) +
      item("moveRight","右移",i === profiles.length - 1) +
      item("keyDelete","删除",profiles.length === 1);
  const bar = document.querySelector(".profileBar");
  bar.insertAdjacentHTML("beforeend", `<div class="profilePopup">${html}</div>`);
  const popup = bar.lastElementChild;
  popup.dataset.toggle = add ? "addProfile" : "profileMore";
  popup.querySelector("button").focus({preventScroll:true});
}

function keyProfileAction(id, v, d) {
  if (!["edit","keyName","keyDelete"].includes(d.page)) return false;
  const profile = currentProfile(), i = profiles.indexOf(profile);
  if (id === "addProfile" || id === "profileMore") {
    profileMenu(id === "addProfile");
    return true;
  }
  if (id === "shown" || id === "available") {
    const other = id === "shown" ? "available" : "shown";
    moveEditorKey(id, +v, other, profile[other].length);
    return true;
  }
  if (id === "set") saveProfiles(profiles[+v]);
  else if (["newKeys","copyKeys","renameKeys"].includes(id)) {
    d.rename = id === "renameKeys";
    d.copyKeys = id === "copyKeys";
    d.page = "keyName";
  } else if (id === "writeName") {
    const name = $("keyName").value.trim().replace(/\s+/g," ");
    if (!name || [...name].length > 20 || profiles.some(p =>
      (!d.rename || p !== profile) && p.name.toLowerCase() === name.toLowerCase())) {
      invalid12("keyName", "名称应为 1–20 个字，不能重复");
      return true;
    }
    if (d.rename) profile.name = name;
    else profiles.push(d.copyKeys
      ? makeProfile(name, profile.shown, profile.available)
      : makeProfile(name, defaultKeys));
    saveProfiles(d.rename ? profile : profiles.at(-1));
    d.page = "edit";
  } else if (id === "deleteSet" && profiles.length > 1) {
    profiles.splice(i,1);
    saveProfiles(profiles[Math.max(0,i-1)]);
    d.page = "edit";
  } else if (id === "moveLeft" || id === "moveRight") {
    const next = i + (id === "moveLeft" ? -1 : 1);
    if (!profiles[next]) return true;
    profiles.splice(next,0,...profiles.splice(i,1));
    saveProfiles(profile);
  } else return false;
  phoneRender();
  if (d.page === "keyName") $("keyName").focus();
  return true;
}

function moveEditorKey(from, index, to, slot) {
  const profile = currentProfile();
  if (from === to && index < slot) slot--;
  if (from === to && index === slot) return;
  const offsets = [...document.querySelectorAll(".editKeys")].map(grid => grid.scrollTop);
  const [key] = profile[from].splice(index, 1);
  profile[to].splice(slot, 0, key);
  saveProfiles(profile);
  phoneRender();
  document.querySelectorAll(".editKeys").forEach((grid,i) => grid.scrollTop = offsets[i]);
}
function linuxProfileView() {
  const name = apps[dual.profileTarget || "term"][0];
  return (
    '<div class="detail linux12"><h2>应用兼容性配置</h2>' +
    group(
      "应用配置",
      row("compat:choose", "terminal", name, arrow, "Ubuntu · Linux 应用") +
        row(
          "compat:gpu",
          "monitor",
          "读取 GPU",
          arrow,
          dual.gpuRead ? "已读取示例 GPU" : "自动",
        ) +
        row(
          "compat:check",
          "clipboard-list",
          "检查依赖",
          arrow,
          dual.deps ? "示例依赖已满足" : "检查当前应用所需组件",
        ),
    ) +
    group(
      "配置文件",
      row("compat:import", "folder", "导入配置…", arrow) +
        row("compat:export", "file-text", "导出配置…", arrow) +
        row("compat:reset", "rotate-ccw", "重置配置…", arrow),
    ) +
    '<p class="footnote">Ubuntu 工具的入口示意。实际配置由 Linux 应用管理，这里不会读写文件。</p></div>'
  );
}
function compatAction(v) {
  if (v === "gpu") dual.gpuRead = true;
  else if (v === "check") dual.deps = true;
  else if (v === "choose") {
    const ids = Object.keys(apps).filter(
      (k) => apps[k][1] === "Linux" && k !== "profilesTool",
    );
    form12(
      "选择应用",
      '<label class="field12">应用<select id="chooseLinux">' +
        ids
          .map(
            (k) =>
              '<option value="' +
              k +
              '" ' +
              (k === (dual.profileTarget || "term") ? "selected" : "") +
              ">" +
              apps[k][0] +
              "</option>",
          )
          .join("") +
        "</select></label>",
      () => {
        dual.profileTarget = $("chooseLinux").value;
        dual.deps = false;
      },
      "读取",
    );
    return;
  } else if (v === "reset" || v === "import") {
    const label = v === "reset" ? "重置" : "导入";
    ask(
      label + "配置？",
      "当前应用的配置将被替换。演示仅使用示例数据。",
      label,
      () => {
        dual.deps = false;
        toast("已" + label + "示例配置");
      },
    );
    return;
  } else {
    toast("导出配置 · 原生工具会打开文件选择器");
    return;
  }
  render();
}
function extraSheets(d, btn, desc, group) {
  return {
    manage: () => [
      d.deviceIndex === macHosts.length ? "添加 Mac" : "设备设置",
      deviceForm(d.deviceIndex) +
        problem12 +
        btn("storeMac", "保存") +
        btn("back", "取消", "muted") +
        (d.deviceIndex < macHosts.length
          ? btn("removeMac", "移除设备", "muted dangerText")
          : ""),
    ],
    removeMac: () => [
      "移除设备？",
      desc(
        "将移除 " +
          esc(macHosts[d.deviceIndex]) +
          " 及已保存的凭据。" +
          (S.mac && S.host === macHosts[d.deviceIndex]
            ? "当前共享将断开。"
            : ""),
      ) +
        btn("back", "取消", "muted") +
        btn("removeConfirmed", "移除设备", "danger"),
    ],
    lostMac: () => [
      "Mac 连接已中断",
      desc(esc(d.loginHost) + " · 请检查网络或设备的屏幕共享设置。") +
        btn("login", "重新登录") +
        btn("mac", "选择其他设备", "muted"),
    ],
    receiverAddress: () => [
      "手动连接",
      desc("输入接收器显示的地址。预览仅使用示例，不发起网络连接。") +
        field12(
          "receiverHost",
          "接收器地址",
          d.receiverHost || "192.0.2.16",
          'maxlength="128"',
        ) +
        problem12 +
        btn("useAddress", "下一步") +
        btn("back", "取消", "muted"),
    ],
    pairFail: () => [
      "未能连接接收器",
      desc("请确认两台设备在同一网络，并核对接收器上的新配对码。") +
        btn("receiver", "重新配对") +
        btn("cast", "返回无线显示", "muted"),
    ],
    keyName: () => [
      d.rename ? "重命名" : "新建方案",
      field12(
        "keyName",
        "方案名称",
        d.rename ? d.keys : "",
        'placeholder="例如 终端"',
      ) +
        problem12 +
        btn("writeName", "完成") +
        btn("back", "取消", "muted"),
    ],
    keyDelete: () => [
      "删除方案？",
      desc("删除「" + esc(d.keys) + "」及其中的按键布局？") +
        btn("back", "取消", "muted") +
        btn("deleteSet", "删除", "danger"),
    ],
    gestures: () => [
      "触控与键鼠",
      group(
        "触控板",
        desc(
          "单指、双指、三指轻点分别为左击、右击和中击。长按后移动可拖动，直接松开可右击。双指滑动可滚动，捏合可缩放。按住 Alt 双指滑动可模拟右键拖动。三指拖动，四指预览或切换窗口。",
        ),
      ) +
        group(
          "键鼠直通",
          desc(
            "Android 全屏、符合条件的手机应用窗口或 Linux 游戏可接管外接键鼠。轻触手机或按 Ctrl + Alt + G 退出。旋转、拔线或退出全屏时释放按键。",
          ),
        ) +
        group(
          "功能键",
          desc(
            "轻点修饰键作用于下一键。按键区可横向滑动。横屏可拖动左侧抓手。竖屏时按键条位于触摸板上方。",
          ),
        ) +
        btn("edit", "编辑功能键"),
    ],
  };
}
function sheetAction(id, v, d, page) {
  if (id === "manage") {
    d.deviceIndex = +v;
    d.page = id;
  } else if (id === "storeMac") {
    if (!saveDevice(d.deviceIndex)) return true;
    d.page = "mac";
    say("已保存设备");
  } else if (id === "removeConfirmed") {
    removeDevice(d.deviceIndex);
    d.page = "mac";
  } else if (id === "useAddress") {
    const address = $("receiverHost").value.trim();
    if (!address || /\s/.test(address)) {
      invalid12("receiverHost", "请填写接收器地址");
      return true;
    }
    d.receiverHost = address;
    d.page = "receiver";
  } else if (id === "port") {
    d.port = !d.port;
    d.pairCode = $("pairCode").value;
  } else if (id === "grant" && page === "debug") {
    if (!/^\d{6}$/.test($("pairCode").value))
      return invalid12("pairCode", "配对码应为 6 位数字") || true;
    if (
      d.port &&
      (!/^\d+$/.test($("portNumber").value) ||
        +$("portNumber").value < 1 ||
        +$("portNumber").value > 65535)
    )
      return invalid12("portNumber", "端口范围为 1–65535") || true;
    d.pairCode = "";
    d.service = true;
    d.page = "";
    say("桌面已就绪");
  } else if (id === "receive" && !/^\d{4}$/.test($("receiverCode").value)) {
    invalid12("receiverCode", "配对码应为 4 位数字");
    return true;
  } else return false;
  render();
  return true;
}

// Preserve non-secret edits through a palette change or a phone redraw.
function readSheet(el) {
  const values = new Map();
  for (const input of el.querySelectorAll("input[id]")) {
    if (
      input.type !== "password" &&
      !["pairCode", "receiverCode"].includes(input.id)
    )
      values.set(input.id, [input.value, input.checked]);
  }
  return values;
}
function restoreSheet(values) {
  if (!values) return;
  for (const [id, [value, checked]] of values) {
    const input = $(id);
    if (input) {
      input.value = value;
      input.checked = checked;
    }
  }
}
function bindReorder() {
  const tabs = document.querySelector(".profileTabs");
  const active = tabs.querySelector('[aria-selected="true"]');
  const body = tabs.closest(".pbody");
  const scale = () => body.getBoundingClientRect().width / body.offsetWidth || 1;
  bindHorizontalRow(tabs, scale);
  tabs.scrollLeft = dual.tabOffset || 0;
  if (active.offsetLeft < tabs.scrollLeft || active.offsetLeft + active.offsetWidth > tabs.scrollLeft + tabs.clientWidth)
    tabs.scrollLeft = active.offsetLeft - 20;
  tabs.onscroll = () => { if (tabs.isConnected) dual.tabOffset = tabs.scrollLeft; };

  let drag, timer, tick;
  const clearMark = () => {
    body.querySelector(".dropZone")?.classList.remove("dropZone");
    body.querySelector(".beforeKey,.afterKey")?.classList.remove("beforeKey","afterKey");
  };
  function locate() {
    const {x,y} = drag;
    const grid = document.elementFromPoint(x,y)?.closest(".editKeys");
    clearMark();
    drag.target = null;
    if (!grid || !body.contains(grid)) return;
    grid.classList.add("dropZone");
    let slot = grid.children.length;
    for (const [i,key] of Array.from(grid.children).entries()) {
      const r = key.getBoundingClientRect();
      if (y > r.bottom + 2 * drag.scale) continue;
      if (x > r.right && key.nextElementSibling?.offsetTop === key.offsetTop) continue;
      slot = i + Number(x > r.left + r.width / 2);
      key.classList.add(slot === i ? "beforeKey" : "afterKey");
      break;
    }
    drag.target = { zone: grid.dataset.zone, slot };
    const rect = grid.getBoundingClientRect();
    const edge = Math.min(rect.height / 4, 28 * drag.scale);
    const step = y < rect.top + edge ? -5 : y > rect.bottom - edge ? 5 : 0;
    if (step && !tick && (step < 0 ? grid.scrollTop > 0 : grid.scrollTop + grid.clientHeight < grid.scrollHeight))
      tick = requestAnimationFrame(() => {
        tick = 0;
        if (!body.isConnected || !drag) return;
        grid.scrollTop += step;
        locate();
      });
  }
  function position() {
    const r = body.getBoundingClientRect();
    drag.ghost.style.left = (drag.x - r.left) / drag.scale + "px";
    drag.ghost.style.top = (drag.y - r.top) / drag.scale + "px";
    if (tick) cancelAnimationFrame(tick);
    tick = 0;
    locate();
  }
  function start() {
    if (!drag || drag.ghost || !body.isConnected) return;
    const {button, pointer} = drag;
    body.setPointerCapture(pointer);
    drag.ghost = document.createElement("div");
    drag.ghost.className = "keyGhost";
    drag.ghost.textContent = button.textContent;
    drag.ghost.style.width = button.offsetWidth + "px";
    drag.ghost.style.height = button.offsetHeight + "px";
    body.appendChild(drag.ghost);
    button.classList.add("movingKey");
    position();
  }
  function stop() {
    clearTimeout(timer);
    cancelAnimationFrame(tick);
    tick = 0;
    drag?.button.classList.remove("movingKey");
    drag?.ghost?.remove();
    drag = null;
    clearMark();
  }
  body.onpointerdown = e => {
    const button = e.target.closest(".editKeys button");
    if (!button || e.button !== 0 || !e.isPrimary || drag) return;
    drag = {button, pointer:e.pointerId, scale:scale(), x:e.clientX, y:e.clientY};
    timer = setTimeout(start, 340);
  };
  // Allow native vertical scrolling until a long press claims the gesture.
  body.addEventListener("touchmove", e => {
    if (drag?.ghost && e.cancelable) e.preventDefault();
  }, {passive:false});
  body.onpointermove = e => {
    if (drag?.pointer !== e.pointerId) return;
    if (!drag.ghost) {
      if (Math.hypot(e.clientX-drag.x, e.clientY-drag.y) < 6) return;
      if (e.pointerType === "touch") return stop();
      start();
    }
    drag.x = e.clientX;
    drag.y = e.clientY;
    position();
  };
  body.onpointerup = e => {
    if (drag?.pointer !== e.pointerId) return;
    const {button, target} = drag;
    stop();
    if (target) {
      const [zone, index] = button.dataset.phone.split(":");
      moveEditorKey(zone, +index, target.zone, target.slot);
    }
  };
  body.onpointerleave = () => { if (!drag?.ghost) stop(); };
  body.onpointercancel = body.onlostpointercapture = stop;
}
function installFlowKeys() {
  document.addEventListener(
    "keydown",
    (e) => {
      if (e.key !== "Tab" || !dual.page || !e.target.closest("#phoneOverlay"))
        return;
      const nodes = [
        ...$("phoneOverlay").querySelectorAll(
          "button:not(:disabled),input:not(:disabled),select",
        ),
      ];
      if (
        (e.shiftKey && e.target === nodes[0]) ||
        (!e.shiftKey && e.target === nodes.at(-1))
      ) {
        e.preventDefault();
        (e.shiftKey ? nodes.at(-1) : nodes[0]).focus();
      }
    },
    true,
  );
  document.addEventListener("input", (e) => {
    if (!e.target.matches('[aria-invalid="true"]')) return;
    e.target.removeAttribute("aria-invalid");
    const error = e.target
      .closest(".modal,.pbody")
      ?.querySelector(".invalid12");
    if (error) error.textContent = "";
  });
  document.addEventListener("keydown", (e) => {
    if (
      e.repeat ||
      dialog ||
      dual.page ||
      e.target.closest("input,textarea,select")
    )
      return;
    if (e.ctrlKey && e.altKey && e.code === "KeyG" && inputTarget()) {
      e.preventDefault();
      phoneAction("passthrough");
    }
    if (e.altKey && e.key === "Tab" && !dual.full && dual.service) {
      const ids = Object.keys(runningWindows).sort(
        (a, b) => runningWindows[b].z - runningWindows[a].z,
      );
      if (!ids.length) return;
      e.preventDefault();
      const last = S.menu === "switcher" ? dual.cycle : S.active;
      dual.cycle =
        ids[
          (Math.max(0, ids.indexOf(last)) +
            (e.shiftKey ? -1 : 1) +
            ids.length) %
            ids.length
        ];
      S.menu = "switcher";
      popup();
      $("popup")
        .querySelector('[data-a="switch:' + dual.cycle + '"]')
        ?.focus();
    }
  });
  document.addEventListener("keyup", (e) => {
    if (
      e.key === "Alt" &&
      dual.cycle &&
      S.menu === "switcher" &&
      runningWindows[dual.cycle]
    ) {
      S.menu = "";
      showWindow(dual.cycle);
      render();
    }
    if (e.key === "Alt") dual.cycle = "";
  });
}
