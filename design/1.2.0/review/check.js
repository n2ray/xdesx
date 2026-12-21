async (page) => {
  const scales = await (async (page) => {
    await page.setViewportSize({ width: 1440, height: 940 });
    const errors = [],
      results = [];
    page.on("pageerror", (e) => errors.push(e.message));
    page.setDefaultTimeout(1900);
    await page.goto("http://127.0.0.1:8473/xdesx.html?theme=light");
    await page.screenshot({ path: "output/playwright/1.2.0/wired.png" });
    const click = async (t) => page.locator(`[data-a="${t}"]`).first().click();
    await page.selectOption("#demo", "ubuntu");
    await click("part:ssh");
    await click("pref:addKey");
    await page.fill(
      "#publicKey",
      "ssh-ed25519 " + "A".repeat(680) + " simulated",
    );
    results.push(
      await page
        .locator("#publicKey")
        .evaluate((el) => [
          el.tagName,
          el.value.length,
          el.scrollWidth === el.clientWidth,
          el.clientHeight,
          el.scrollHeight,
        ]),
      await page.locator("#pasteKey").isVisible(),
    );
    await click("cancel");
    await page.selectOption("#demo", "fixed");
    results.push([
      await page.locator("#popup input[type=range]").count(),
      (await page.locator("#popup").innerText()).includes("固定音量"),
    ]);
    await page.selectOption("#demo", "full");
    await page.locator(`[data-phone="unfull"]`).click();
    for (const size of [9, 7, 1, 8, 2, 3, 10, 5]) {
      await page.goto("http://127.0.0.1:8473/xdesx.html?size=" + size);
      results.push(
        await page
          .locator("#stage")
          .evaluate((el) => [
            el.clientWidth,
            el.clientHeight,
            document.querySelector(".filters").scrollWidth -
              document.querySelector(".filters").clientWidth,
          ]),
      );
    }
    for (const size of [9,7]) {
      await page.goto("http://127.0.0.1:8473/xdesx.html?theme=dark&size="+size);
      await click("cat:其它设备");
      for (const sel of [".filters", "#results .ell"]) {
        if (await page.locator(sel).evaluate(el=>el.scrollWidth>el.clientWidth+1))
          throw Error("Narrow remote launcher overflow: "+sel);
      }
      await click("open:mac");
      if (await page.locator(".macDevices").evaluate(el=>el.scrollWidth>el.clientWidth+1 ||
        getComputedStyle(el.querySelector(".macGuide")).gridTemplateColumns.split(" ").length!==1))
        throw Error("Narrow Mac guide overflow");
      if(size===9) await page.locator("#win-mac").screenshot({path:"output/playwright/1.2.0/mac-compact.png"});
    }
    for (const scale of [1, 1.25, 1.5, 1.75, 2, 2.5, 3]) {
      await page.goto(
        "http://127.0.0.1:8473/xdesx.html?size=5&view=ubuntu&scale=" + scale,
      );
      results.push(
        await page.locator("#stage").evaluate((el) => el.clientWidth),
      );
    }
    if (
      errors.length ||
      !results[0][2] ||
      !results[1] ||
      results[2][0] ||
      !results[2][1] ||
      results.slice(3, 11).some((row) => row[2] > 0) ||
      results.at(-1) !== 1280
    )
      throw Error(JSON.stringify({ results, errors }));
    return { results, errors };
  })(page);
  const flow = await (async (page) => {
    await page.goto("http://127.0.0.1:8473/xdesx.html?theme=dark");
    const errors = [];
    page.on("pageerror", (e) => errors.push(e.message));
    page.setDefaultTimeout(2000);
    const press = async (t) =>
        page.locator(`[data-phone="${t}"]`).first().click(),
      demo = async (t) => page.selectOption("#demo", t),
      pic = async (t, phone = true) =>
        (phone ? page.locator("#phoneShell") : page).screenshot({
          path: `output/playwright/1.2.0/${t}.png`,
        }),
      act = async (t) => page.locator(`[data-a="${t}"]`).first().click(),
      result = [];
    await page.setViewportSize({ width: 1440, height: 940 });
    await demo("typing");
    await press("key:你好");
    await press("key:桌面");
    await press("key:Enter");
    await press("key:x");
    await press("key:d");
    await press("cable");
    await press("keyboard");
    await press("key:e");
    await press("key:s");
    await press("key:x");
    await pic("typing");
    result.push(await page.locator(".notearea").inputValue());
    await press("rotate");
    await press("pad");
    await pic("landscape-pad");
    await press("wired");
    result.push(await page.locator(".notearea").inputValue());
    await demo("activate");
    await press("shizuku");
    await press("deny");
    await press("activate");
    await press("debug");
    await pic("activate");
    await press("grant");
    await demo("drop");
    await press("grant");
    await demo("fault");
    await pic("recovery", false);
    await press("recover");
    await press("more");
    await press("screenInfo");
    await press("xrender");
    await press("doRender");
    await press("more");
    await press("screenInfo");
    if (await page.locator(`[data-phone="xrender"]`).count())
      throw Error("Layer recovery failed");
    await press("close");
    await demo("func");
    await press("more");
    await press("edit");
    await press("shown:0");
    await press("close");
    result.push(await page.locator(".keyline button").first().innerText());
    await demo("mac");
    await press("key:q");
    await press("macFail");
    await press("login");
    await press("macOK");
    await demo("browser");
    await press("watch");
    await press("web");
    await press("allow");
    await press("revoke");
    result.push(await page.locator(".pbody").innerText());
    await press("cable");
    await demo("cast");
    await press("receiver");
    await press("receive");
    await press("close");
    await press("wired");
    await demo("notice");
    await act("fold:wechat");
    await act("readAll");
    await act("clearGroup:wechat");
    await act("cancel");
    if(!(await page.locator("#popup").innerText()).includes("微信"))throw Error("cancel deleted notices");
    await act("clearGroup:wechat");
    await act("accept");
    if((await page.locator("#popup").innerText()).includes("微信"))throw Error("group was not deleted");
    await act("clear");
    await act("accept");
    result.push(await page.locator("#popup").innerText());
    for (const key of [
      "settings",
      "ubuntu",
      "quick",
      "tasks",
      "switcher",
      "res",
      "wallpaper",
      "ready",
    ])
      await demo(key);
    if (
      errors.length ||
      result[0] !== "你好桌面\nxdesx" ||
      result[1] !== result[0] ||
      result[2] !== "Tab" ||
      !result[3].includes("仅查看") ||
      !result[4].includes("暂无通知")
    )
      throw Error(JSON.stringify({ result, errors }));
    return { result, errors };
  })(page);
  const desktop = await (async (page) => {
    await page.goto("http://127.0.0.1:8473/xdesx.html?theme=light");
    const errors = [];
    page.on("pageerror", (e) => errors.push(e.message));
    page.setDefaultTimeout(1800);
    const press = async (t) =>
        page.locator(`[data-phone="${t}"]`).first().click(),
      demo = async (t) => page.selectOption("#demo", t),
      pic = async (t, phone = true) =>
        (phone ? page.locator("#phoneShell") : page).screenshot({
          path: `output/playwright/1.2.0/${t}.png`,
        }),
      act = async (t) => page.locator(`[data-a="${t}"]`).first().click(),
      result = [];
    await page.setViewportSize({ width: 1440, height: 940 });
    await page.locator(`[data-a="open:wechat"]`).click({ button: "right" });
    await act("fav:wechat");
    await act("cat:收藏");
    result.push(await page.locator("#results").innerText());
    await act("open:wechat");
    await act("snapmenu:wechat");
    await act("snap:bottom-right");
    result.push(await page.locator("#win-wechat").boundingBox());
    await act("snapmenu:wechat");
    await act("full");
    await press("unfull");
    await act("task:files");
    await act("switch:files-2");
    result.push(await page.locator("#win-files-2 h2").innerText());
    await demo("oversize");
    await pic("oversize");
    await page.locator(".window .caption button").first().click();
    await act("shiftWindow");
    result.push(await page.locator(".window").first().boundingBox());
    await press("wired");
    await press("more");
    await pic("more");
    await press("audio");
    await press("audioTo:手机扬声器");
    await press("close");
    await act("menu:sound");
    result.push(await page.locator("#popup").innerText());
    for (const [width, height] of [
      [390, 844],
      [844, 390],
      [900, 600],
      [1366, 768],
      [1920, 1080],
    ]) {
      await page.setViewportSize({ width, height });
      await press("portrait");
      await press("keyboard");
      await press("fn");
      let dim = await page
        .locator("#phone")
        .evaluate((el) => [
          el.scrollHeight - el.clientHeight,
          el.scrollWidth - el.clientWidth,
          document.getElementById("lab").scrollWidth - innerWidth,
        ]);
      result.push([width, ...dim]);
      await press("landscape");
      await press("keyboard");
      await press("fn");
      if (width === 844) await pic("compact", false);
      await press("wired");
    }
    if (
      errors.length ||
      !result[0].includes("微信") ||
      result[1].height > 310 ||
      result[2] !== "下载" ||
      result.slice(5).some((row) => row.slice(1).some((n) => n > 0))
    )
      throw Error(JSON.stringify({ result, errors }));
    return { result, errors };
  })(page);
  const input = await (async (page) => {
    await page.setViewportSize({ width: 1440, height: 940 });
    await page.goto("http://127.0.0.1:8473/xdesx.html?theme=light&view=home");
    page.setDefaultTimeout(2000);
    const press = async (t) =>
        page.locator(`[data-phone="${t}"]`).first().click(),
      demo = async (t) => page.selectOption("#demo", t);
    const touch = await page.locator("#touchField").boundingBox(),
      stage = await page.locator("#stage").boundingBox(),
      icon = await page.locator(".word").boundingBox();
    const x = touch.x + touch.width * 0.85,
      y = touch.y + touch.height * 0.6;
    await page.mouse.move(x, y);
    await page.mouse.down();
    await page.mouse.move(
      x +
        ((icon.x + icon.width / 2 - stage.x) / stage.width - 0.65) *
          touch.width,
      y +
        ((icon.y + icon.height / 2 - stage.y) / stage.height - 0.43) *
          touch.width,
      { steps: 5 },
    );
    await page.mouse.up();
    await page.locator("#touchField").click();
    await page.locator("#query").waitFor();
    await demo("typing");
    await page.locator(".notearea").fill("甲乙丙");
    await page
      .locator(".notearea")
      .evaluate((el) => el.setSelectionRange(1, 2));
    await press("cable");
    await press("keyboard");
    await press("key:桌面");
    await press("wired");
    if ((await page.locator(".notearea").inputValue()) !== "甲桌面丙")
      throw Error("Selection lost");
    await demo("full");
    await press("quitNative");
    await press("close");
    await press("unfull");
    await demo("full");
    await press("quitNative");
    await press("quitNow");
    if (await page.locator("#win-wechat").count()) throw Error("Quit failed");
    await demo("activate");
    await press("shizuku");
    await press("grant");
    await demo("mac");
    await press("key:a");
    await page
      .locator("#phoneShell")
      .screenshot({ path: "output/playwright/1.2.0/login.png" });
    await press("macOK");
    await page.locator(`[data-a="full"]`).click();
    await press("unfull");
    return "pad, selection, fullscreen, Mac OK";
  })(page);
  return { scales, flow, desktop, input };
}
