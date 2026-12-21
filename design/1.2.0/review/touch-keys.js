async (page) => {
  const ctx = await page
    .context()
    .browser()
    .newContext({ hasTouch: true, viewport: { width: 820, height: 500 } });
  try {
    const p = await ctx.newPage();
    p.setDefaultTimeout(2300);
    await p.goto(
      "http://127.0.0.1:8473/xdesx.html?demo=funcWide&theme=dark&hole=right",
    );
    const c = await ctx.newCDPSession(p);
    const drag = async (selector, dx, dy) => {
      const box = await p.locator(selector).boundingBox();
      for (let i = 0; i < 14; i++) {
        const x = box.x + box.width / 2 + (dx * i) / 13,
          y = box.y + box.height / 2 + (dy * i) / 13;
        await c.send("Input.dispatchTouchEvent", {
          type: i ? "touchMove" : "touchStart",
          touchPoints: [{ x, y }],
        });
      }
      await c.send("Input.dispatchTouchEvent", {
        type: "touchEnd",
        touchPoints: [],
      });
    };
    const measure = () =>
      p
        .locator(".fn12")
        .evaluate((el) => [
          el.offsetLeft,
          el.offsetTop,
          el.querySelector(".keyline").scrollLeft,
          el.querySelectorAll(".selected12").length,
        ]);
    const before = await measure();
    await drag(".fnGrip", -115, 226);
    const moved = await measure();
    await drag(".keyline", -228, 0);
    await p.waitForFunction(() => {
      const a = document.querySelector(".keyline");
      return a.scrollLeft >= a.scrollWidth - a.clientWidth - 1;
    });
    const slid = await measure();
    await p.locator('.keyline [data-phone="key:Shift"]').tap();
    const tapped = await measure();
    await p
      .locator("#phoneShell")
      .screenshot({ path: "output/playwright/1.2.0/fn-slide.png" });
    await p.reload();
    const saved = await measure();
    if (
      before[0] === moved[0] ||
      before[1] === moved[1] ||
      slid[0] !== moved[0] ||
      slid[1] !== moved[1] ||
      slid[3] ||
      tapped[3] !== 1 ||
      tapped[2] !== slid[2] ||
      saved[0] !== moved[0] ||
      saved[1] !== moved[1]
    )
      throw Error(JSON.stringify({ before, moved, slid, tapped, saved }));
    return { before, moved, slid, tapped, saved };
  } finally {
    await ctx.close();
  }
}
