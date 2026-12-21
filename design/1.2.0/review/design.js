async (tab) => {
  const ctx=await tab.context().browser().newContext();
  try {return await (async (page) => {
  const errors = [],
    passed = [];
  page.on("pageerror", (e) => errors.push(String(e)));
  const base = "http://127.0.0.1:8473/";
  page.setDefaultTimeout(2600);
  const a = (k) =>
    page
      .locator('[data-a="' + k + '"]:visible')
      .first()
      .click();
  const tap = (k) =>
    page
      .locator('[data-phone="' + k + '"]:visible')
      .first()
      .click();
  const demo = (k) => page.selectOption("#demo", k);
  const start = (k, w = 1600, h = 960) =>
    page
      .setViewportSize({ width: w, height: h })
      .then(() =>
        page.goto(
          base +
            "xdesx.html?demo=" +
            k +
            "&theme=light",
        ),
      );
  const text = (s) => page.locator(s).first().innerText();
  const ok = (v, n) => {
    if (!v) throw Error(n + " " + errors.join());
    passed.push(n);
  };
  const shot = async (name, sel) => {
    await page.mouse.move(1, 1);
    await (sel ? page.locator(sel) : page).screenshot({
      path: "output/playwright/spec/design-" + name + ".png",
    });
  };
  await page.goto(base + "design/index.html");
  for (const w of [360, 465, 768, 1280]) {
    await page.setViewportSize({ width: w, height: 820 });
    ok(
      await page.evaluate(
        () => document.documentElement.scrollWidth <= innerWidth,
      ),
      "guide " + w,
    );
  }
  await shot("guide");
  ok(
    await page.evaluate(() =>
      [...document.images].every((i) => i.naturalWidth > 0),
    ),
    "guide images",
  );
  const paths = await page
    .locator("#paths a")
    .evaluateAll((links) => links.map((a) => a.href));
  for (const url of paths) {
    await page.goto(url);
    const id = url.split("demo=")[1];
    ok(
      (await page.locator('#demo option[value="' + id + '"]').count()) &&
        (await page.locator("#phoneTools button").count()) > 0,
      "guide route " + id,
    );
  }
  await page.goto(base + "design/index.html");
  await page.click("#mode");
  ok(
    (await page.getAttribute("#open", "href")).endsWith("?theme=dark") &&
    !(await page.locator("#skin,#color").count()),
    "guide previews brightness only",
  );
  await start("themes");
  await tap("theme");
  ok(
    await page.locator("html.dark").count() &&
    !(await page.locator('[data-select="skin"],[data-select="color"],[data-select="appearance"],#win-settings .themePair').count()),
    "dark preview without theme preferences",
  );
  await shot("themes", "#win-settings");
  const regular = await page
    .locator(".detail .setting")
    .first()
    .evaluate((el) => el.offsetHeight);
  await page.selectOption('[data-select="density"]', "compact");
  ok(
    (await page
      .locator(".detail .setting")
      .first()
      .evaluate((el) => el.offsetHeight)) < regular,
    "compact desktop",
  );
  await page.selectOption('[data-select="density"]', "standard");
  await page.emulateMedia({ colorScheme: "light" });
  await page.goto(base + "xdesx.html?demo=themes&skin=classic&color=phone");
  ok(
    !(await page.locator("html.dark,html[data-skin=classic],html[data-color=phone]").count()),
    "no preview overrides on reload",
  );
  await page.emulateMedia({ colorScheme: "dark" });
  await page.waitForSelector("html.dark");
  ok(await page.locator("html.dark").count(), "system appearance changes");
  await page.emulateMedia({ colorScheme: null });
  await start("apps");
  await page.uncheck("#follow12");
  await page.fill("#dpi12", "85");
  await a("accept");
  ok((await text(".invalid12")).includes("640"), "dpi invalid");
  await page.fill("#dpi12", "200");
  ok(!(await text(".invalid12")), "clear stale error");
  await page.selectOption("#launch12", { label: "手机比例" });
  await page.press("#percent12", "ArrowRight");
  await shot("properties", "#dialog .modal");
  await a("accept");
  await demo("apps");
  ok(
    (await page.inputValue("#dpi12")) === "200" &&
      (await page.inputValue("#percent12")) === "105",
    "app size",
  );
  await page.fill("#dpi12", "180");
  await a("cancel");
  await demo("apps");
  ok((await page.inputValue("#dpi12")) === "200", "cancel size");
  await a("cancel");
  await demo("linuxApp");
  await page.check("#title12");
  await page.check("#profile12");
  await a("accept");
  await a("compat:gpu");
  await a("compat:check");
  ok((await text(".linux12")).includes("依赖已满足"), "Linux handoff");
  await start("profiles");
  await a("menu:launch");
  await page.fill("#query", "Chrome");
  await page.press("#query", "ArrowDown");
  ok(
    await page.locator("#results button:focus").count(),
    "launcher arrow focus",
  );
  await page.keyboard.press("Escape");
  ok(await page.locator("#bar .word:focus").count(), "escape return");
  await demo("profiles");
  await shot("devices", "#win-mac");
  for (const action of ["confirm:mac", "macEdit:1", "macEdit:0"]) {
    await a(action);
    ok(
      !await page.isChecked("#macFixed") &&
        !await page.locator("#macLog").count() &&
        !(await text("#dialog")).includes("记录性能数据"),
      "Mac defaults and no measurement setting " + action,
    );
    if (action === "macEdit:1") {
      await shot("macEdit", "#dialog .modal");
      await page.check("#macFixed");
    }
    if (action !== "macEdit:0") await a("cancel");
  }
  await page.fill("#macName", "Mac mini");
  await a("accept");
  ok((await text(".invalid12")).includes("名称"), "no duplicate");
  await page.fill("#macName", "工作室");
  await page.check("#macFixed");
  await page.check("#macForget");
  await a("accept");
  await a("macLogin:0");
  await tap("back");
  await tap("manage:1");
  ok(!await page.isChecked("#macFixed") && !await page.locator("#macLog").count(), "cancelled 1080p change stays off on phone");
  await tap("back");
  await tap("manage:0");
  ok(
    (await page.isChecked("#macFixed")) &&
      !(await page.locator("#macForget").count()),
    "device synced",
  );
  await tap("back");
  await tap("host:0");
  await tap("macOK");
  ok((await text("#win-mac")).includes("1920 × 1080"), "saved 1080p applied on next connection");
  await demo("macLost");
  ok((await text(".sheet12")).includes("工作室"), "connection lost");
  await tap("login");
  await tap("macOK");
  await demo("profiles");
  await a("macRemove:0");
  await a("cancel");
  ok((await text("#win-mac .detail")).includes("工作室"), "remove cancelled");
  await a("macRemove:0");
  await a("accept");
  ok(!(await text("#win-mac .detail")).includes("工作室"), "remove active");
  await start("editKeys", 465, 674);
  const zone = k => page.locator('[data-zone="'+k+'"] button');
  const shown = zone("shown"), available = zone("available");
  const order = async () => JSON.stringify(await page.locator(".editKeys").evaluateAll(grids =>
    grids.map(g => Array.from(g.children, b => b.textContent))));
  const drag = async (from, to, end = false) => {
    const s = await from.boundingBox(), t = await to.boundingBox();
    await page.mouse.move(s.x+s.width/2, s.y+s.height/2);
    await page.mouse.down();
    await page.mouse.move(t.x+t.width*(end ? .8 : .2), t.y+t.height/2, {steps:7});
    await page.mouse.up();
  };
  ok(await shown.count()+await available.count()===70,"complete key catalog");
  await drag(shown.first(), shown.nth(1), true);
  ok(await shown.first().innerText()==="Tab","reorder shown");
  await drag(available.first(),available.nth(1),true);
  ok(await available.first().innerText()==="↵","reorder candidates");
  await drag(available.first(),shown.nth(1));
  ok(await shown.nth(1).innerText()==="↵" && await shown.count()===10,"candidate to shown");
  await drag(shown.nth(1),available.nth(2));
  ok(await available.nth(2).innerText()==="↵" && await shown.count()===9,"shown to candidate");
  await available.first().click();
  ok(await shown.last().innerText()==="/","tap to add");
  await shown.last().click();
  ok(await available.last().innerText()==="/","tap to remove");
  const expected = await order();
  await tap("addProfile");
  await tap("copyKeys");
  await page.fill("#keyName","mac");
  await tap("writeName");
  ok((await text(".invalid12")).includes("重复"),"key name conflict");
  await page.fill("#keyName","测试方案");
  await tap("writeName");
  ok(await order()===expected,"copy both grids");
  await tap("profileMore");
  await tap("moveLeft");
  ok(await text('[data-phone="set:2"]')==="测试方案","move profile");
  await tap("profileMore");
  await tap("renameKeys");
  await page.fill("#keyName","绘图");
  await page.press("#keyName","Enter");
  await page.reload();
  ok(await text('[role=tab][aria-selected=true]')==="绘图" && await order()===expected,"automatic save");
  await tap("close");
  await tap("fn");
  ok((await text(".keyline button"))==="Tab","edit keys");
  await tap("more");
  await tap("edit");
  await tap("profileMore");
  await tap("keyDelete");
  await tap("back");
  ok(await text('[role=tab][aria-selected=true]')==="绘图","cancel delete");
  await tap("profileMore");
  await tap("keyDelete");
  await tap("deleteSet");
  ok(await page.locator("[role=tab]").count()===3,"delete profile");
  await tap("addProfile");
  await tap("newKeys");
  await page.fill("#keyName","默认键");
  await tap("writeName");
  ok(await shown.last().innerText()==="↵","create from defaults");
  for(let i=0;i<9;i++) await shown.first().click();
  ok(await shown.count()===0 && await available.count()===70,"allow empty active grid");
  await drag(available.first(),page.locator('[data-zone="shown"]'));
  ok(await shown.count()===1,"drop on empty grid");
  await start("pairing", 465, 674);
  await page.fill("#pairCode", "12");
  await tap("grant");
  ok((await text(".invalid12")).includes("6"), "six digits");
  await page.fill("#pairCode", "102030");
  await page.fill("#portNumber", "65536");
  await tap("grant");
  ok((await text(".invalid12")).includes("65535"), "invalid port");
  await page.fill("#portNumber", "40220");
  await shot("pairing", "#phoneShell");
  await tap("grant");
  await demo("cast");
  await tap("receiver");
  await tap("receiverAddress");
  await tap("useAddress");
  await page.fill("#receiverCode", "01");
  await tap("receive");
  ok((await text(".invalid12")).includes("4"), "four digits");
  await tap("pairFail");
  await tap("receiver");
  await tap("receive");
  ok((await text(".sheet12")).includes("192.0.2.16"), "receiver retry");
  await start("noticeClone");
  await shot("clone", "#popup .pop");
  await a("clearGroup:wechat");
  ok(!await page.locator("#phoneOverlay").isVisible() && (await text("#dialog")).includes("手机上的对应通知"), "clear Android notices on desktop");
  await a("accept");
  ok((await text("#popup")).includes("分身"), "clone preserved");
  await a("clear");
  await a("accept");
  ok(
    (await text("#popup")).includes("保留") &&
      !(await page.locator('[data-a="clear"]').count()),
    "ongoing preserved",
  );
  await demo("headset");
  ok(!(await text("#popup")).includes("Buds Pro"), "headset disconnected");
  await demo("passthrough");
  await tap("passthrough");
  await page.keyboard.press("Control+Alt+g");
  ok(
    await page
      .locator('[data-phone="passthrough"][aria-pressed=false]')
      .count(),
    "passthrough shortcut",
  );
  for (const k of ["linuxInput", "windowInput"]) {
    await start(k);
    await tap("passthrough");
    ok(
      await page
        .locator('[data-phone="passthrough"][aria-pressed=true]')
        .count(),
      "capture " + k,
    );
    await tap("rotate");
    ok(
      !(await page
        .locator('[data-phone="passthrough"][aria-pressed=true]')
        .count()),
      "release " + k,
    );
  }
  await start("tasks");
  await page.keyboard.press("Escape");
  await page.keyboard.down("Alt");
  await page.keyboard.press("Tab");
  ok(
    await page.locator('#popup [data-a^="switch:"]:focus').count(),
    "window switch focus",
  );
  await page.keyboard.up("Alt");
  ok(!(await page.locator("#popup .pop").count()), "window switch release");
  for (const w of [390, 844, 1366]) {
    await start("profiles", w, w === 844 ? 390 : 850);
    await a("macEdit:0");
    ok(
      await page
        .locator(".formBody")
        .evaluate((el) => el.scrollWidth <= el.clientWidth + 1),
      "device form " + w,
    );
    await a("cancel");
  }
  await start("themes");
  await tap("more");
  await shot("pair");
  await tap("theme");
  await shot("pair-dark");
  await tap("theme");
  await demo("funcWide");
  await tap("phone");
  await shot("float", "#phoneShell");
  if (errors.length) throw Error(errors.join());
  return passed;
})(await ctx.newPage())}
  finally {await ctx.close()}
}
