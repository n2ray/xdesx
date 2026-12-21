const fs = require("node:fs");
const data = require("./tokens.json");
const entries = Object.entries;
const css = (selector, values) =>
  selector +
  " {\n" +
  entries(values)
    .map(([k, v]) => "  --" + k + ": " + v + ";")
    .join("\n") +
  "\n}\n";
const map = (obj, f) =>
  Object.fromEntries(entries(obj).map(([k, v]) => [k, f(v)]));
const lum = (hex) =>
  hex
    .slice(1)
    .match(/../g)
    .reduce((sum, c, i) => {
      const t = parseInt(c, 16) / 255;
      return (
        sum +
        [0.2126, 0.7152, 0.0722][i] *
          (t <= 0.04045 ? t / 12.92 : ((t + 0.055) / 1.055) ** 2.4)
      );
    }, 0.05);
let result = "/* Generated from design/tokens.json by pack.cjs */\n";
const pairs = {
  fg: ["paper", "bar", "bg", "soft", "hover"],
  sub: ["paper", "bar", "bg", "soft"],
  accent: ["paper", "bar", "bg", "on", "hover"],
  danger: ["paper", "bar"],
  "warn-text": ["paper", "bar", "bg"],
  "ok-text": ["paper", "bar", "bg"],
  white: ["action", "action-hover"],
};
const ratio = (a,b) => Math.max(lum(a)/lum(b),lum(b)/lum(a));
// Retain the signal hue on icons. Generate readable ink separately at build time.
function statusInk(color, surfaces, dark) {
  for (let step=0; step<=100; step++) {
    const ink = "#" + color.slice(1).match(/../g).map(channel=>{
      const start = parseInt(channel,16);
      return Math.round(start+((dark?255:0)-start)*step/100).toString(16).padStart(2,"0");
    }).join("");
    if (surfaces.every(surface=>ratio(ink,surface)>=4.5)) return ink;
  }
  throw Error("No readable status ink for "+color);
}
for (const [theme, palette] of entries(data.themes)) {
  for (const phone of [false, true])
    for (const dark of [0, 1]) {
      const values = map(
        { ...palette, ...(phone ? data.phoneExample : {}) },
        (v) => v[dark],
      );
      const selector =
        ":root" +
        (theme === "simple" ? "" : "[data-skin=" + theme + "]") +
        (phone ? "[data-color=phone]" : "") +
        (dark ? ".dark" : "");
      const surfaces = [values.paper,values.bar,values.bg];
      for (const key of ["warn","ok"]) {
        if (surfaces.some(surface=>ratio(values[key],surface)<3))
          throw Error(selector+" "+key+" symbol contrast below 3");
        values[key+"-text"] = statusInk(values[key],surfaces,dark);
      }
      values["phone-active"] = dark ? data.phoneActiveDark : values.accent;
      if (dark && [values.bar,values.fg].some(c=>ratio(values["phone-active"],c)<3))
        throw Error(selector+" phone toolbar active icon contrast below 3");
      // 232/255 matches the Android floating function bar.
      values["fn-surface"] = values.bar+"e8";
      values["fn-key"] = values.fg+(dark?"26":"14");
      for (const [a, backs] of entries(pairs))
        for (const b of backs) {
          const contrast = ratio(a === "white" ? "#ffffff" : values[a],values[b]);
          if (contrast < 4.5) throw Error([selector, a, b, contrast].join(" "));
        }
      result += css(selector, values);
    }
}
result += css(":root", {
  ...map(data.metrics, (v) => v + "px"),
  ...map(data.component, (v) => "var(--" + v + ")"),
});
fs.writeFileSync(__dirname + "/tokens.css", result);
