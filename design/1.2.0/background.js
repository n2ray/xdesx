// Wallpaper preferences are separate from the UI palette.
const wallChoices = {
  auto: "跟随系统",
  day: "折光 · 浅色",
  night: "折光 · 深色",
};
const solidPresets = {
  gray: ["浅灰", "#d9d9d7"], mist: ["雾蓝", "#c5d9ec"],
  sand: ["暖砂", "#eadbc6"], sage: ["青瓷", "#a9c7bd"],
  blue: ["海蓝", "#32619b"], teal: ["松石", "#175755"],
  slate: ["石墨", "#283343"], black: ["纯黑", "#000000"],
};
const isSolidColor = value => typeof value === "string" && /^#[0-9a-f]{6}$/i.test(value);
function solidInk(hex) {
  const [r,g,b] = hex.slice(1).match(/../g).map(pair=>{
    const c = parseInt(pair,16)/255;
    return c <= .04045 ? c/12.92 : ((c+.055)/1.055)**2.4;
  });
  return .2126*r + .7152*g + .0722*b > .179 ? "black" : "white";
}
function solidPicker(color, active) {
  const swatches = Object.values(solidPresets).map(([name,value])=>
    `<button type="button" class="tone" data-color-value="${value}" style="background-color:${value};color:${solidInk(value)}" aria-pressed="${active && value===color}" aria-label="${name}" title="${name} · ${value.toUpperCase()}">${I("check",18)}</button>`
  ).join("");
  return `<form class="solidPicker" aria-label="纯色背景">
    <div class="tones">${swatches}</div>
    <div class="customTone">
      <label>自定义颜色<input type="color" aria-label="选择桌面颜色" value="${color}"></label>
      <input type="text" aria-label="十六进制颜色" value="${color.toUpperCase()}" maxlength="7" required pattern="#?[0-9A-Fa-f]{6}" title="请输入六位十六进制色值，例如 #32619B" autocomplete="off" spellcheck="false">
      <button class="on" type="submit">应用纯色</button>
    </div>
  </form>`;
}
function bindSolidPicker(host, apply) {
  host.addEventListener("input", e=>{
    const input=e.target, form=input.closest(".solidPicker");
    if (!form) return;
    const chooser=form.querySelector('input[type=color]'), text=form.querySelector('input[type=text]');
    if (input===chooser) text.value=chooser.value.toUpperCase();
    else if (text.validity.valid) chooser.value="#"+text.value.replace(/^#/,"");
  });
  host.addEventListener("click", e=>{
    const swatch=e.target.closest(".solidPicker .tone");
    if (swatch) apply(swatch.dataset.colorValue,swatch.form);
  });
  host.addEventListener("submit", e=>{
    if (!e.target.matches(".solidPicker")) return;
    e.preventDefault();
    const color="#"+e.target.querySelector('input[type=text]').value.replace(/^#/,"").toLowerCase();
    if (isSolidColor(color)) apply(color,e.target);
  });
}
