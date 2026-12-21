/* Bundle the preview as a local, dependency-free document. */
const fs = require("node:fs");
process.chdir(__dirname);
const read = (p) => fs.readFileSync(p, "utf8");
require("./design/build.cjs");
const inlineWalls = source => source.replace(
  /url\((assets\/wallpapers\/fold-(?:light|dark)\.webp)\)/g,
  (_, file) => "url(data:image/webp;base64," + fs.readFileSync(file).toString("base64") + ")",
);
const css = inlineWalls([read("design/tokens.css"),read("desktop.css"),read("dual.css")].join("\n"));
const withPicker = (file) => read(file).replace(
  '<link rel="stylesheet" href="design/select.css" />',
  () => "<style>" + read("design/select.css") + "</style>",
);
let page = withPicker("index.html")
  .replace('<link rel="stylesheet" href="design/tokens.css" />', "")
  .replace('<link rel="stylesheet" href="dual.css" />', "")
  .replace(
    /<link rel="stylesheet" href="desktop.css"\s*\/?>/,
    () => "<style>" + css + "</style>",
  )
  .replace(
    /<script src="([^"]+)"><\/script>/g,
    (_, file) =>
      "<script>" +
      read(file).replace(/<\/script/gi, "<\\/script") +
      "</script>",
  );
page = page.replace(
  "</body>",
  () =>
    '<template id="credits"><pre>Lucide, SVG Logos, Simple Icons. Brand marks belong to their owners.\n' +
    read("assets/LUCIDE-LICENSE.txt") +
    "</pre></template></body>",
);
if (
  page.includes('src="assets/') ||
  !page.includes("data:image/webp;base64,") || page.includes("url(assets/wallpapers/")
)
  throw Error("missing asset");
fs.writeFileSync("xdesx.html", page);
if (process.argv.includes("--updates")) {
  fs.writeFileSync("updates.html", page.replace(
    'if (opts.get("demo")) scenario(opts.get("demo"));',
    'scenario(opts.get("demo") || "updates");',
  ));
}

const comparison = inlineWalls(withPicker("compare.template.html"))
  .replace(
    /<script src="([^"]+)"><\/script>/g,
    (_, file) =>
      "<script>" +
      read(file).replace(/<\/script/gi, "<\\/script") +
      "</script>",
  )
  .replace(
    "</body>",
    () =>
      '<template id="credits"><pre>' +
      read("assets/LUCIDE-LICENSE.txt") +
      "</pre></template></body>",
  );
fs.writeFileSync("cutouts.html", comparison);
fs.writeFileSync("components.html", require("./design/catalogue.cjs")(read, css));
