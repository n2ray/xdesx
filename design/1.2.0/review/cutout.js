async (page) => {
  await page.setViewportSize({ width: 1240, height: 910 });
  await page.goto("http://127.0.0.1:8473/xdesx.html?theme=light&mode=portrait");
  page.setDefaultTimeout(2200);
  const errors = [],
    results = [];
  page.on("pageerror", (e) => errors.push(e.message));
  const press = async (id) =>
      page.locator(`[data-phone="${id}"]`).first().click(),
    pic = async (name) =>
      page
        .locator("#phoneShell")
        .screenshot({ path: `output/playwright/1.2.0/${name}.png` });
  const measure = async (label) => {
    const r = await page.locator("#phone").evaluate((el) => {
      const get = (s) => el.querySelector(s),
        bar = get("#phoneTools"),
        hole = get(".lens"),
        buttons = [...bar.querySelectorAll("button")],
        wide = el.classList.contains("wide"),
        b = bar.getBoundingClientRect(),
        factor = b.width / bar.offsetWidth;
      const rect = (n) => n.getBoundingClientRect(),
        center = (n) => {
          const box = rect(n);
          return [box.x + box.width / 2, box.y + box.height / 2];
        };
      const gap = hole
        ? Math.min(
            ...buttons.map((n) => {
              const a = rect(n),
                c = rect(hole);
              return (
                Math.max(
                  c.left - a.right,
                  a.left - c.right,
                  c.top - a.bottom,
                  a.top - c.bottom,
                ) / factor
              );
            }),
          )
        : null;
      const hits = buttons.every(
        (n) => document.elementFromPoint(...center(n))?.closest("button") === n,
      );
      const min = Math.min(
        ...buttons.map((n) => Math.min(n.clientWidth, n.clientHeight)),
      );
      const size = (s) => [get(s).offsetWidth, get(s).offsetHeight];
      const overlap = buttons.some(
        (n, i) =>
          i > 0 &&
          (wide
            ? rect(n).top < rect(buttons[i - 1]).bottom - 0.1
            : rect(n).left < rect(buttons[i - 1]).right - 0.1),
      );
      const menu = get("#results");
      return {
        wide,
        gap,
        hits,
        min,
        overlap,
        bar: size("#phoneTools"),
        screen: size("#inside"),
        pad: size("#touchField"),
        padButtons: !!get(".padButtons"),
        overflow:
          el.scrollWidth > el.offsetWidth || el.scrollHeight > el.offsetHeight,
        clipped: menu && menu.scrollHeight - menu.clientHeight,
        side: bar.offsetLeft,
      };
    });
    if (
      r.padButtons ||
      (label.startsWith("external-") && r.pad.join() !== "796,390") ||
      !r.hits ||
      r.min < 44 ||
      r.overlap ||
      r.overflow ||
      r.clipped > 0 ||
      (r.gap !== null && r.gap < (r.wide ? 3.9 : 5.9))
    )
      throw Error(label + JSON.stringify(r));
    if (label.startsWith("portrait") || label.startsWith("keyboard")) {
      if (r.screen.join() !== "390,422" || r.bar.join() !== "390,44")
        throw Error("Unexpected portrait geometry");
    }
    if (
      r.wide &&
      (r.bar.join() !== "48,390" ||
        ((label.startsWith("reverse") ||
          label.startsWith("flip") ||
          label.startsWith("external-reverse")) &&
          r.side !== 796))
    )
      throw Error("Unexpected landscape rail");
    if (label.endsWith("pad") || label === "touch") {
      if (r.pad.join() !== "796,390" || r.screen.join() !== r.pad.join())
        throw Error("Pad shrank the desktop");
    }
    results.push([label, r.screen, r.pad, r.gap]);
  };
  const holes = async (prefix) => {
    for (const h of ["left", "right", "none", "center"]) {
      await page.selectOption("#cutout", h);
      await measure(prefix + h);
    }
  };
  await holes("portrait");
  await pic("portrait");
  await press("keyboard");
  await measure("keyboard");
  await press("fn");
  await measure("keyboard-fn");
  await page.selectOption("#cutout", "left");
  await pic("keys-left");
  await press("landscape");
  await pic("landscape");
  await holes("wide");
  await press("pad");
  await measure("touch");
  await press("flip");
  await measure("flip-pad");
  await pic("pad-right");
  await press("pad");
  await holes("reverse");
  await page.selectOption("#demo", "full");
  await holes("full");
  await press("flip");
  await holes("full-left");
  await press("unfull");
  await press("wired");
  await holes("external");
  await pic("controller");
  await press("rotate");
  await holes("external-wide");
  await pic("controller-wide");
  const field=await page.locator("#touchField").boundingBox();
  const x=field.x+field.width/2, y=field.y+field.height-14;
  await page.mouse.click(x,y,{delay:550});
  await page.locator("#popup .pop").waitFor();
  await page.keyboard.press("Escape");
  await page.locator("#popup .pop").waitFor({state:"hidden"});
  await page.locator("#stage").evaluate(el=>el.addEventListener("click",e=>{
    if(e.button===0) el.dataset.tapReceived="yes";
  },{once:true,capture:true}));
  await page.mouse.click(x,y);
  if(await page.getAttribute("#stage","data-tap-received")!=="yes") throw Error("Bottom strip tap");
  await page.mouse.move(x,y);
  const cursorX=async()=>page.locator("#fakeCursor").evaluate(el=>el.style.left);
  const startX=await cursorX();
  await page.mouse.down();
  await page.mouse.move(x+55,y,{steps:6});
  await page.mouse.up();
  if(startX===await cursorX()) throw Error("Bottom strip did not move pointer");
  await press("flip");
  await holes("external-reverse");
  await press("portrait");
  await page.selectOption("#demo", "full");
  await holes("portrait-full");
  await page.setViewportSize({ width: 465, height: 674 });
  await page.goto(
    "http://127.0.0.1:8473/index.html?theme=light&hole=left&demo=func",
  );
  const checkKeys = async (label) => {
    const row = page.locator("#phoneBody .keyline");
    const portrait = label === "portrait";
    const grip = page.locator(".fnGrip");
    const bar = page.locator(".fn12");
    const before = await bar.boundingBox();
    if (await page.locator(".fnTabs, #pad12 .padSettings").count())
      throw Error("Unexpected touchpad controls");
    if ((await grip.isVisible()) === portrait)
      throw Error("Grip visibility " + label);
    if (portrait) await pic("fn-top");
    if (label === "landscape") await pic("fn-wide");
    await press("keyboard");
    const after = await bar.boundingBox();
    const pad = await page.locator("#touchField").boundingBox();
    const ime = await page.locator("#phoneBody .softKeys").boundingBox();
    if (
      (portrait
        ? Math.abs(before.y - after.y) > 0.1 ||
          after.y + after.height > pad.y + 0.1
        : after.y < pad.y ||
          after.y + after.height > pad.y + pad.height ||
          after.x < pad.x ||
          after.x + after.width > pad.x + pad.width) ||
      pad.height <= 0 ||
      pad.y + pad.height > ime.y + 0.1 ||
      (await row.locator("button").count()) !== 9 ||
      (await row.evaluate((el) => el.scrollWidth <= el.clientWidth))
    )
      throw Error("Function key geometry " + label);
    if (portrait) await pic("fn-ime");
    await press("keyboard");
    const restored = await bar.boundingBox();
    if (Math.abs(restored.y - before.y) > 0.1) throw Error("Lost bar position");
    const r = await row.boundingBox();
    await page.mouse.move(r.x + 0.85 * r.width, r.y + r.height / 2);
    await page.mouse.down();
    await page.mouse.move(r.x + 0.14 * r.width, r.y + r.height / 2, {
      steps: 8,
    });
    await page.mouse.up();
    const moved = await bar.boundingBox();
    if (
      (await row.evaluate(
        (el) => el.scrollLeft < 10 || el.querySelector(".selected12"),
      )) ||
      Math.abs(moved.x - before.x) > 0.1 ||
      Math.abs(moved.y - before.y) > 0.1
    )
      throw Error("Scroll moved the bar or tapped a key");
    await row.evaluate((el) => {
      el.scrollLeft = 0;
    });
  };
  await checkKeys("portrait");
  await page.setViewportSize({ width: 890, height: 552 });
  await press("rotate");
  await page.locator(".fnGrip").dblclick();
  await checkKeys("landscape");
  const grip = page.locator(".fnGrip");
  const pos = await grip.boundingBox();
  await page.mouse.move(pos.x + pos.width / 2, pos.y + pos.height / 2);
  await page.mouse.down();
  await page.mouse.move(pos.x + 180, pos.y + 240, { steps: 10 });
  await page.mouse.up();
  const moved = await grip.boundingBox();
  if (moved.x < pos.x + 120 || moved.y < pos.y + 180)
    throw Error("Grip failed to move bar");
  await pic("fn-dragged");
  await press("keyboard");
  await pic("fn-wide-ime");
  await press("keyboard");
  if (Math.abs((await grip.boundingBox()).y - moved.y) > 1)
    throw Error("Grip position lost after keyboard");
  await press("flip");
  await checkKeys("reverse");
  await grip.dblclick();
  await press("rotate");
  await press("more");
  await press("edit");
  await press("set:1");
  await press("back");
  await press("close");
  if (!(await page.locator(".keyline [data-phone='key:/']").count()))
    throw Error("Profile not applied on back");
  await press("more");
  await press("edit");
  await press("set:2");
  await press("close");
  if ((await page.locator(".keyline button").first().innerText()) !== "⌘")
    throw Error("Profile failed to save");
  const taps = await (async (page) => {
    await page.setViewportSize({ width: 1060, height: 680 });
    await page.goto(
      "http://127.0.0.1:8473/xdesx.html?theme=light&mode=landscape&view=home",
    );
    const tap = async (t) =>
      page.locator(`[data-phone="${t}"]`).first().click({ timeout: 1500 });
    await tap("pad");
    const p = await page.locator("#touchField").boundingBox(),
      x = await page.locator("#bar .word").boundingBox();
    const start = [p.x + p.width * 0.8, p.y + p.height * 0.65];
    await page.mouse.move(...start);
    await page.mouse.down();
    await page.mouse.move(
      start[0] + x.x + x.width / 2 - p.x - 0.65 * p.width,
      start[1] + x.y + x.height / 2 - p.y - 0.43 * p.height,
      { steps: 5 },
    );
    await page.mouse.up();
    await page.locator("#touchField").click();
    const open = await page.locator("#query").isVisible();
    await tap("flip");
    await tap("pad");
    await page.locator("#bar .word").click({ timeout: 1500 });
    let ov = [];
    for (const width of [
      320, 350, 360, 375, 390, 600, 620, 660, 800, 916, 970, 1040, 1051, 1151,
      1190, 1240,
    ]) {
      await page.setViewportSize({ width, height: 700 });
      const o = await page
        .locator("#lab")
        .evaluate((n) => n.scrollWidth - n.clientWidth);
      if (o) ov.push([width, o]);
    }
    return [open, await page.locator("#query").isVisible(), ov];
  })(page);
  if (!taps[0] || taps[1] || taps[2].length) throw Error(JSON.stringify(taps));
  for (const [name,route,width,height] of [
    ["cutouts","cutouts.html?normal",1520,840],
    ["cutouts-full","cutouts.html?full",1520,840],
    ["notice","xdesx.html?demo=notice&theme=light",1440,940],
    ["ubuntu","xdesx.html?demo=ubuntu&theme=dark",1440,940],
    ["narrow","xdesx.html?mode=portrait&demo=settings&theme=light",390,844],
    ["dropdown-narrow","xdesx.html?mode=portrait&demo=settings&theme=light",465,674],
  ]) {
    await page.setViewportSize({width,height});
    await page.goto("http://127.0.0.1:8473/"+route);
    if (name==="dropdown-narrow") await pic(name);
    else await page.screenshot({path:"output/playwright/1.2.0/"+name+".png"});
  }
  if (errors.length) throw Error(errors.join(","));
  return {
    layouts: results.length,
    bottomStrip: ["tap","long press","pointer movement"],
    examples: [
      results[3],
      results[4],
      results[5],
      results[10],
      results[11],
      results[27],
    ],
    minimumGap: Math.min(
      ...results.filter((a) => a[3] !== null).map((a) => a[3]),
    ),
  };
}
