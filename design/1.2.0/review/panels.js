async (tab) => {
  const ctx=await tab.context().browser().newContext({viewport:{width:1440,height:940}});
  try {
    const page=await ctx.newPage(),errors=[],passes=[];
    page.setDefaultTimeout(2800);
    page.on("pageerror", e=>errors.push(String(e)));
    const expect=(ok,label)=>{if(!ok)throw Error(label);passes.push(label);};
    const open=async query=>page.goto("http://127.0.0.1:8473/index.html?"+query);
    const tool=k=>page.locator('#phoneTools [data-phone="'+k+'"]');
    const capture=async (name,sel="#phoneShell")=>{
      await page.mouse.move(1,1);
      await page.locator(sel).screenshot({path:"output/playwright/panels/"+name+".png"});
    };
    const position=()=>page.evaluate(()=>{
      const r=s=>document.querySelector(s)?.getBoundingClientRect();
      const f=r(".fn12"),t=r("#touchField"),i=r("#inside"),ime=r(".softKeys");
      return {y:f.y,above:Math.abs(i.bottom-f.y)<1&&Math.abs(f.bottom-t.top)<1,
        clear:t.height>0&&(!ime||t.bottom<=ime.y+.2),pad:document.getElementById("touchField").clientHeight};
    });
    for(const mode of ["light","dark"]){
      await open("mode=portrait&view=home&theme="+mode);
      const rotation=await tool("rotate").locator("path").getAttribute("d");
      expect(rotation.startsWith("M12,5.75"),"portrait rotation "+mode);
      expect((await tool("fn").locator("path").getAttribute("d")).includes("M7,16 V8"),"Fn "+mode);
      await tool("fn").click();
      const before=await position();
      expect(before.above&&before.clear,"between desktop and pad "+mode);
      await capture("portrait-fn-"+mode);
      await tool("keyboard").click();
      const after=await position();
      expect(after.above&&after.clear&&Math.abs(before.y-after.y)<.2,"IME stable "+mode+" pad "+after.pad);
      for(const k of ["fn","keyboard"]){
        await tool(k).hover();
        expect(await tool(k).evaluate(b=>b.getAttribute("aria-pressed")==="true"&&getComputedStyle(b).backgroundColor==="rgba(0, 0, 0, 0)"&&getComputedStyle(b).color!==getComputedStyle(b.parentElement).color),"active icon only "+k+" "+mode);
      }
      await capture("portrait-ime-"+mode);
      await tool("keyboard").click();
      await tool("rotate").click();
      expect((await tool("rotate").locator("path").getAttribute("d")).startsWith("M6.75,11"),"landscape rotation "+mode);
      const grip=page.locator(".fnGrip");
      await grip.hover();
      expect(await grip.evaluate(b=>getComputedStyle(b).backgroundColor==="rgba(0, 0, 0, 0)"&&b.clientWidth>=36&&getComputedStyle(b,"::before").borderLeftWidth==="2px"),"integrated grip "+mode);
      expect(await grip.evaluate(b=>b.getBoundingClientRect().top>document.getElementById("bar").getBoundingClientRect().bottom),"clear desktop panel "+mode);
      await capture("fn-overlay-"+mode);
      const x=(await grip.boundingBox()).x;
      await grip.press("ArrowRight");
      expect((await grip.boundingBox()).x>x,"move grip "+mode);
      await grip.dblclick();
      expect(Math.abs((await grip.boundingBox()).x-x)<1,"reset grip "+mode);
      await tool("fn").click();
      if(!await page.locator(".launchFoot").count())await page.locator("#bar .word").click();
      expect(await page.locator(".launchFoot").evaluate(e=>e.querySelector(".device").tagName==="SPAN"&&!e.querySelector(".device").closest("button")&&e.querySelectorAll('[data-a^="settings:"]').length===1),"one settings shortcut "+mode);
      await capture("launcher-"+mode);
      await page.locator('.launchFoot [data-a="settings:display"]').click();
      expect(await page.locator("#win-settings").isVisible(),"settings works "+mode);
      await tool("more").click();
      expect(!await page.locator('.pbody [data-phone="mac"]').count(),"no Mac in More "+mode);
      expect(!/全局设置|切换窗口|显示桌面/.test(await page.locator(".pbody").innerText()),"local actions only "+mode);
      await capture("more-wide-"+mode);
    }
    await open("mode=portrait&hole=right");
    await capture("portrait-right");
    await tool("more").click();await capture("more");
    await open("mode=landscape&demo=full");await capture("wide-full");
    if(errors.length)throw Error(errors.join());
    return passes;
  } finally {await ctx.close()}
}
