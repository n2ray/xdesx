async tab => {
  const ctx=await tab.context().browser().newContext({hasTouch:true,viewport:{width:1180,height:940}});
  try {
    const page=await ctx.newPage(), errors=[], passed=[];
    page.setDefaultTimeout(2500);
    page.on("pageerror",e=>errors.push(String(e)));
    const check=(v,name)=>{if(!v)throw Error(name+" "+errors.join());passed.push(name)};
    const goto=(mode,theme)=>page.goto("http://127.0.0.1:8473/index.html?demo=editKeys&mode="+mode+"&theme="+theme);
    const shot=async n=>page.locator("#phoneShell").screenshot({path:"output/playwright/fn120/"+n+".png"});
    const touch=await ctx.newCDPSession(page);
    const send=(type,point)=>touch.send("Input.dispatchTouchEvent",{type,touchPoints:point?[point]:[]});
    const tap=id=>page.locator('[data-phone="'+id+'"]:visible').first().tap();
    const at=async (sel,rx=.5,ry=.5)=>{
      const r=await page.locator(sel).first().boundingBox();
      return {x:r.x+r.width*rx,y:r.y+r.height*ry};
    };
    const swipe=async(a,b,held=false,end="touchEnd")=>{
      await send("touchStart",a);
      if(held) await page.waitForTimeout(425);
      for(let i=1;i<=16;i++)await send("touchMove",{x:a.x+(b.x-a.x)*i/16,y:a.y+(b.y-a.y)*i/16});
      await send(end);
      await page.waitForTimeout(90);
    };
    const shown='[data-zone="shown"]', available='[data-zone="available"]';
    for (const [mode,theme] of [["portrait","light"],["landscape","dark"]]){
      await goto(mode,theme);
      await shot("keys-"+mode);
      const old=await page.locator(shown+" button").count();
      const last=await page.locator(available+" button").last().innerText();
      await swipe(await at(available,.5,.89),await at(available,.5,.12));
      check(await page.locator(available).evaluate(g=>g.scrollTop>0),mode+" scroll");
      check(await page.locator(shown+" button").count()===old,mode+" scroll does not move");
      await page.locator(available).evaluate(g=>g.scrollTop=g.scrollHeight);
      await page.waitForTimeout(250);
      await swipe(await at(available+" button:last-child"),await at(shown+" button",.2),true);
      check(await page.locator(shown+" button").first().innerText()===last,mode+" hold and transfer "+last);
      await swipe(await at(shown+" button"),await at(available),true,"touchCancel");
      check(await page.locator(shown+" button").count()===old+1 && !(await page.locator(".keyGhost").count()),mode+" cancel");
      await swipe(await at(shown+" button"),await at(available),true);
      check(await page.locator(shown+" button").count()===old,mode+" transfer back");
    }
    await goto("portrait","dark");
    for(const n of ["远程桌面","文本编辑","我的方案 3"]) {
      await tap("addProfile");await tap("newKeys");
      await page.fill("#keyName",n);await tap("writeName");
    }
    const offset=()=>page.locator(".profileTabs").evaluate(t=>t.scrollLeft);
    check(await offset()>0,"reveal selected profile");
    await swipe(await at(".profileTabs",.1),await at(".profileTabs",.9));
    await page.waitForTimeout(200);
    check(await offset()<3,"scroll profiles");
    await tap("set:0");
    await tap("profileMore");
    await shot("keys-more");
    check(await page.locator('[data-phone=moveLeft]').isDisabled(),"first cannot move left");
    await page.keyboard.press("Escape");
    await tap("addProfile");
    await shot("keys-add");
    await page.keyboard.press("Escape");
    await page.evaluate(()=>localStorage.setItem("xdesx-preview-v5",JSON.stringify({keyProfiles:{keys:"工作",sets:{"工作":["F10","⌃","Copy","<",":","Ctrl C"],"旧方案":["⌘ V"],"空":[]}}})));
    await page.reload();
    check(await page.locator(shown+" button").count()===6,"legacy IDs");
    await tap("close");await tap("fn");
    check(await page.locator('.keyline [data-phone="key::"]').count()===1,"literal colon");
    check(!errors.length,"no page errors");
    return passed;
  } finally {await ctx.close()}
}
