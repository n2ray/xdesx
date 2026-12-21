const $ = (id) => document.getElementById(id);
const I = (n, s = 18) =>
  `<span class="ic" style="--sz:${s}px">${symbols[n]}</span>`;
const params = new URLSearchParams(location.search);
let mode = params.has("normal")
    ? "normal"
    : params.has("full")
      ? "full"
      : "max",
  selected = "",
  dark = params.get("theme") === "dark",
  zones = params.has("zones");
const names = {
  keyboard: "键盘",
  fn: "功能键",
  unfull: "退出全屏",
  passthrough: "键鼠直通",
  quitNative: "关闭应用",
  pad: "触控板",
  rotate: "旋转",
  more: "更多",
};

const modes = ["normal", "full", "max"];
const allActions = [
  "keyboard",
  "fn",
  "unfull",
  "passthrough",
  "quitNative",
  "pad",
  "rotate",
  "more",
];
if ([320, 360, 390, 412].includes(+params.get("span")))
  $("span").value = params.get("span");
function sample(hole, wide, flipped = false) {
  const state = {
    hole,
    flipped,
    mode: wide ? "landscape" : "portrait",
    full: mode !== "normal",
    gameAvailable: mode === "max",
    span: +$("span").value,
    keyboard: false,
    fn: false,
    pad: false,
  };
  const title = !wide ? "竖屏" : flipped ? "反向横屏" : "正向横屏";
  const layout = renderPhoneTools(state, wide, state.full);
  const html = `<div><div class="caption">${title} · ${layout.count} 键</div><div class="shell ${wide ? "land" : "portrait"} ${flipped ? "reverse" : ""}"><div class="strip" role="group" aria-label="${holeNames[hole]} · ${title}">${layout.html}</div><div class="wall"></div></div></div>`;
  return { ...layout, html };
}
function fitSamples() {
  const first = document.querySelector(".view");
  $("samples").style.setProperty(
    "--s",
    Math.min(
      first.getBoundingClientRect().width / (Number($("span").value) + 10),
      1,
    ),
  );
}
function draw() {
  for (const id of modes) $(id).setAttribute("aria-pressed", mode === id);
  $("samples").style.setProperty("--width", +$("span").value + 10 + "px");
  $("samples").innerHTML = Object.entries(holeNames)
    .map(([hole, label]) => {
      const p = sample(hole, false),
        l = sample(hole, true),
        r = sample(hole, true, true);
      const moved = (layout) => layout.hidden.map(([k]) => names[k]).join("、");
      const msg =
        p.hidden.length || l.hidden.length
          ? `<b>移入「更多」</b><br>${[p.hidden.length ? "竖屏 " + moved(p) : "", l.hidden.length ? "横屏 " + moved(l) : ""].filter(Boolean).join(" · ")}`
          : `<b>所有按钮直接显示</b><br>竖屏 ${p.count} 个 · 横屏 ${l.count} 个`;
      return `<article><div class="subline"><h2>${label}</h2><small>${{ left: "孔心距左 34 px", right: "孔心距右 34 px", center: "短边中点", none: "整排居中" }[hole]}</small></div><div class="view"><div class="model">${p.html}<div class="rails">${l.html}${r.html}</div></div></div><p class="moved" data-keys="${[...p.hidden, ...l.hidden].map(([key]) => key).join(" ")}">${msg}</p></article>`;
    })
    .join("");
  const actions = allActions.filter(
    (k) =>
      !["unfull", "quitNative", "passthrough"].includes(k) ||
      (k === "passthrough" ? mode === "max" : mode !== "normal"),
  );
  const icons = {
    keyboard: "keyboard",
    fn: "fnKeys",
    unfull: "minimize-2",
    passthrough: "passthrough",
    quitNative: "x",
    pad: "touchpad",
    rotate: "rotateTall",
    more: "more-horizontal",
  };
  document.querySelector(".legend").innerHTML = actions
    .map(
      (k) => `<button data-phone="${k}">${I(icons[k], 19)}${names[k]}</button>`,
    )
    .join("");
  if (!actions.includes(selected)) selected = "";
  fitSamples();
  highlight();
}
function highlight() {
  for (const button of document.querySelectorAll("[data-phone]")) {
    const active = button.dataset.phone === selected;
    button.classList.toggle("active", active);
    button.setAttribute("aria-pressed", active);
  }
  for (const n of document.querySelectorAll(".moved"))
    n.classList.toggle(
      "active",
      !!selected && n.dataset.keys.split(" ").includes(selected),
    );
  $("info").textContent = selected
    ? `已标出「${names[selected]}」的位置。空间不足时，请查看各组下方的「更多」说明。`
    : zones
      ? "蓝色为按钮点击区域，橙色虚线为开孔避让区域。竖屏左右各留 6，横屏上下各留 4，单位为逻辑像素。"
      : mode === "max"
        ? "模拟手机桌面运行 Android 全屏应用并接入实体键盘或鼠标。键鼠直通和退出直通共用一个按钮。"
        : "开孔位置以竖屏为准。点击任一图标，对比它在不同方向的位置。";
}
function style() {
  document.documentElement.classList.toggle("dark", dark);
  document.documentElement.classList.toggle("zones", zones);
  $("zones").innerHTML = I("grid-3x3") + "点击区域";
  $("zones").setAttribute("aria-pressed", zones);
  $("theme").innerHTML =
    I(dark ? "sun" : "moon") + `<span>${dark ? "浅色" : "深色"}</span>`;
  $("theme").title = dark ? "切换到浅色" : "切换到深色";
  highlight();
}
for (const id of modes)
  $(id).onclick = () => {
    mode = id;
    draw();
  };
$("span").onchange = draw;
$("theme").onclick = () => {
  dark = !dark;
  style();
};
$("zones").onclick = () => {
  zones = !zones;
  style();
};
document.addEventListener("click", (e) => {
  const b = e.target.closest("[data-phone]");
  if (b) {
    selected = selected === b.dataset.phone ? "" : b.dataset.phone;
    highlight();
  }
});
window.addEventListener("resize", fitSamples);
draw();
style();
