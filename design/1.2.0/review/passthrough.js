async (page) => {
  await page.setViewportSize({ width: 1520, height: 840 });
  await page.goto("http://127.0.0.1:8473/cutouts.html");
  page.setDefaultTimeout(2200);
  const errors = [],
    counts = [];
  page.on("pageerror", (e) => errors.push(e.message));
  const pic = async (name) =>
    page.screenshot({ path: `output/playwright/1.2.0/${name}.png`, fullPage: true });
  await pic("max-controls");
  await page.click("#zones");
  await pic("max-zones");
  for (const m of ["normal", "full", "max"]) {
    await page.click("#" + m);
    for (const span of [320, 360, 390, 412]) {
      await page.selectOption("#span", String(span));
      const rows = await page.locator(".strip").evaluateAll(
        (bars, mode) =>
          bars.map((bar) => {
            const buttons = [...bar.querySelectorAll("button")],
              wide = !!bar.closest(".land");
            const a = bar.getBoundingClientRect(),
              lens = bar.querySelector(".lens")?.getBoundingClientRect();
            const names = buttons.map((n) => n.dataset.phone);
            if (
              !names.includes("more") ||
              (mode === "max" &&
                !["passthrough", "unfull"].every((n) => names.includes(n)))
            )
              throw Error("lost action");
            let prev;
            for (const n of buttons) {
              const r = n.getBoundingClientRect();
              if (
                Math.min(n.offsetWidth, n.offsetHeight) < 44 ||
                r.top < a.top - 0.1 ||
                r.bottom > a.bottom + 0.1 ||
                r.left < a.left - 0.1 ||
                r.right > a.right + 0.1 ||
                (prev &&
                  (wide ? prev.bottom - r.top : prev.right - r.left) > 0.1) ||
                (lens &&
                  r.left < lens.right &&
                  r.right > lens.left &&
                  r.top < lens.bottom &&
                  r.bottom > lens.top)
              )
                throw Error("layout " + names.join(","));
              prev = r;
            }
            return buttons.length;
          }),
        m,
      );
      if (m === "max") counts.push([span, ...rows]);
      if (rows.length !== 12) throw Error("samples missing");
    }
  }
  await page.setViewportSize({ width: 1366, height: 768 });
  await page.goto(
    "http://127.0.0.1:8473/xdesx.html?demo=passthrough&theme=light",
  );
  const press = async (id) =>
    page.locator(`[data-phone="${id}"]`).first().click();
  const count = () => page.locator("#phoneTools button").count();
  if ((await count()) !== 8) throw Error("not 8 buttons");
  await press("passthrough");
  let active = await page
    .locator("#phoneTools [data-phone=passthrough]")
    .getAttribute("aria-label");
  if (active !== "退出直通") throw Error(active);
  await press("passthrough");
  await page.selectOption("#cutout", "right");
  if ((await count()) !== 7) throw Error("not 7 buttons");
  await press("more");
  await press("quitNative");
  await press("close");
  await press("unfull");
  if ((await count()) !== 5) throw Error("did not exit");
  return { counts, active, errors };
}
