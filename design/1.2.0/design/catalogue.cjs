// Collect the named controls and fixed paint values directly from the prototype.
module.exports = (read, css) => {
  const commands = new Map();
  const resources = {
    icons: {name:"应用图标", colors:new Map()},
    mock: {name:"设备外框与演示内容", colors:new Map()},
    overlay: {name:"通用叠色与细节", colors:new Map()},
  };
  function addPaint(source, label, bucket) {
    const fixed = resources[bucket].colors;
    for (const [hex] of source.matchAll(/#[a-f\d]{3,8}\b/gi)) {
      if (![4,5,7,9].includes(hex.length)) continue;
      const key = hex.toUpperCase();
      if (!fixed.has(key)) fixed.set(key, label);
    }
  }
  for (const file of ["desktop.css", "dual.css", "design/select.css"]) {
    for (const [,selector,rules] of read(file).matchAll(/([^{}]+)\{([^{}]*)\}/g)) {
      const key = selector.replace(/\/\*[\s\S]*?\*\//g,"").trim().split(",").pop().trim();
      if (file==="design/select.css") {
        addPaint(rules.replaceAll("%23","#"),key.includes(".dark")?"深色下拉箭头":"浅色下拉箭头","overlay");
      } else if (key.startsWith(".appicon")) {
        addPaint(rules,key,"icons");
      } else if (key.startsWith("#sky") || rules.includes("--auto:") || key===".wallview") {
        // Wallpaper presets and their fallbacks belong to the background picker.
        continue;
      } else if (/^(body|:root|#monitor|#phoneShell|#phoneTools|#fakeCursor|#stage\.probe|\.screen|\.terminal)/.test(key)) {
        addPaint(rules,key,"mock");
      } else {
        addPaint(rules,key,"overlay");
      }
    }
  }
  // Dynamic titles (app names, device names, window counts) are illustrated in the grouped samples.
  for (const file of ["desktop.js","dual.js","preferences.js","flows.js","updates.js","elements.js"]) {
    const source = read(file);
    for (const [,type,action,second,third] of source.matchAll(/\b(ib|button|btn|pr|row|toggle|phoneMenu)\(\s*"([^"]+)"\s*,\s*"([^"]+)"\s*(?:,\s*"([^"]+)")?\s*[,)]/g)) {
      const byIcon = ["ib","row","pr","toggle"].includes(type);
      const label = byIcon ? third : second;
      if (!label || /[<>]/.test(label) || action.endsWith(":")) continue;
      const glyph = byIcon ? second : type === "phoneMenu" ? third : "";
      const style = ["btn","button"].includes(type) ? third || (type === "btn" ? "on" : "") : "";
      commands.set([label,glyph,style].join("|"),{action,label,glyph,style});
    }
  }
  addPaint(read("elements.js"),"应用图标","icons");
  const fixed = Object.values(resources).map(({name,colors})=>({name,colors:[...colors]}));
  const brand = Object.fromEntries(["phone", "car", "receiver", "receiver-android"].map(key =>
    [key, "data:image/svg+xml;base64," + Buffer.from(read("assets/brand/"+key+".svg")).toString("base64")]));
  const data = {brand, tokens:JSON.parse(read("design/tokens.json")), fixed, commands:[...commands.values()]};
  const scripts = ["assets/symbols.js","toolbar.js","elements.js","background.js","design/samples.js","design/components.js"];
  return read("design/components.template.html")
    .replace("<!--STYLES-->",()=>"<style>"+css+read("design/select.css")+read("design/components.css")+"</style>")
    .replace("<!--SCRIPTS-->",()=>[
      "<template id='credits'><pre>Lucide, SVG Logos, Simple Icons. Brand marks belong to their owners.\n"+read("assets/LUCIDE-LICENSE.txt")+"</pre></template>",
      "<script>const inventory="+JSON.stringify(data).replaceAll("<","\\u003c")+"</script>",
      ...scripts.map(p=>"<script>"+read(p).replace(/<\/script/gi,"<\\/script")+"</script>"),
    ].join("\n"));
};
