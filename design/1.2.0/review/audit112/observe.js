async page=>{
  const out={}, errors=[];
  page.on("pageerror",e=>errors.push(String(e)));
  page.setDefaultTimeout(2700);
  await page.setViewportSize({width:1816,height:1100});
  const go=async(demo,opts="")=>page.goto("http://127.0.0.1:8473/index.html?theme=light&demo="+demo+opts);
  const a=k=>page.locator('[data-a="'+k+'"]:visible').first().click();
  const tap=k=>page.locator('[data-phone="'+k+'"]:visible').first().click();
  const text=async s=>(await page.locator(s).first().innerText()).replace(/\s+/g," ");
  const capture=async (id,s)=>page.locator(s).first().screenshot({path:"output/playwright/audit112/"+id+".png"});
  const record=async(id,f)=>{try {out[id]=await f()} catch(e) {errors.push(id+" "+String(e).slice(0,200))}};
  await record("rotate",async()=>{
    await go("settings");
    const sel=page.locator('[data-select="rotation"]');
    await sel.selectOption({label:"90°"});
    const result={value:await sel.inputValue(),confirm:await page.locator("#dialog .modal:visible").count()};
    await page.locator('[data-select="ratio"]').selectOption({label:"67%"});
    result.renderConfirm=await text("#dialog");
    await a("cancel");
    await go("settings","&mode=portrait");
    result.onPhone=await sel.count();
    return result;
  });
  await record("phone",async()=>{
    await go("home","&mode=portrait"); await tap("more");
    await capture("more","#phoneShell");return text(".sheet12");
  });
  await record("keyboard",async()=>{
    await go("editKeys");return page.evaluate(()=>[...keyChoices]);
  });
  await record("ime",async()=>{await go("settings");await a("menu:input");return text("#popup")});
  await record("tasks",async()=>{
    await go("tasks");await page.keyboard.press("Escape");
    await page.locator('[data-a="task:files"]').click({button:"right"});
    await capture("tasks","#popup .pop");return text("#popup");
  });
  await record("linuxSize",async()=>{
    await go("linuxApp");await capture("linux","#dialog .modal");return text("#dialog")
  });
  await record("mac",async()=>{
    await go("profiles");await a("macEdit:0");await page.fill("#macUser","");
    await page.fill("#host","mac-audit.invalid");await a("accept");
    const accepted=await page.locator("#dialog .modal:visible").count()===0;
    if(accepted)await a("macEdit:0");
    await capture("mac","#dialog .modal");
    return {accepted,emptyAccount:await page.inputValue("#macUser")==="",credentialOption:await page.locator("#macForget").count()};
  });
  await record("ssh",async()=>{
    await go("sshFailed");await a("pref:retry");await a("removeKey:0");
    const message=await text("#dialog");await capture("ssh","#dialog .modal");await a("accept");
    return {message,after:await text("#win-settings .detail")};
  });
  await record("cast",async()=>{await go("cast");await capture("cast","#phoneShell");return text(".sheet12")});
  await record("notice",async()=>{
    await go("notice");const before=await text("#popup");
    await page.waitForTimeout(1400);return {initial:before,after:await text("#popup")};
  });
  await record("full",async()=>{await go("linuxInput");return page.locator("#stage.full12 button:visible").allTextContents()});
  return {out,errors};
}
