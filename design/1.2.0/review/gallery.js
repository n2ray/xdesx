async page=>{
  const errors=[],checks=[];
  page.on("pageerror",e=>errors.push(e.message));
  page.setDefaultTimeout(2300);
  const check=(test,name)=>{if(!test)throw Error(name);checks.push(name)};
  const shot=async n=>{await page.mouse.move(0,0);await page.screenshot({path:"output/playwright/1.2.0/"+n+".png"})};
  await page.setViewportSize({width:1370,height:855});
  await page.goto("http://127.0.0.1:8473/wallpapers.html");
  await page.waitForSelector("#gallery img");
  await page.evaluate(()=>Promise.all(Array.from(document.images,i=>i.decode())));
  check(await page.locator("#gallery img").count()===2,"fold light and dark");
  await shot("wallpaper-gallery");
  await page.locator("#overlay").click();
  await page.locator(".imageBtn").nth(1).click();
  await shot("wallpaper-focus");
  check(await page.locator("dialog[open] .mockBar").isVisible(),"desktop preview");
  await page.keyboard.press("ArrowRight");
  check((await page.locator("#download").getAttribute("href")).includes("fold-light"),"next via keyboard");
  for(const [layout,ratio] of [["wide",21/9],["phone",9/20],["desktop",16/9]]){
    await page.selectOption("#layout",layout);
    const box=await page.locator("#view .surface").boundingBox();
    check(Math.abs(box.width/box.height-ratio)<0.02,layout+" ratio");
    if(layout==="phone")await shot("wallpaper-phone");
  }
  await page.keyboard.press("Escape");
  await page.locator("#mainTools #tools").waitFor();
  for(const width of [320,390,768,1024,1943]){
    await page.setViewportSize({width,height:844});
    for(const mode of ["phone","desktop","wide"]){
      await page.selectOption("#layout",mode);
      check(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),width+" "+mode);
    }
  }
  await page.locator('#colorDemo [data-color-value="#000000"]').click();
  check(await page.locator("#colorScreen").innerText()==="#000000","gallery color preview");
  await page.setViewportSize({width:1550,height:960});
  await page.goto("http://127.0.0.1:8473/xdesx.html?demo=wallpaper&theme=light");
  const picker=page.locator("#win-settings .solidPicker");
  const hex=picker.locator("input[type=text]"), native=picker.locator("input[type=color]");
  const tone=()=>page.getAttribute("#sky","data-tone");
  const bg=()=>page.locator("#sky").evaluate(el=>getComputedStyle(el).backgroundColor);
  const ink=()=>page.locator("#widgets .weather").evaluate(el=>getComputedStyle(el).color);
  check(await tone()==="day" && await page.locator(".wallset button").count()===3,"Fold follows light system");
  const decoded=()=>page.evaluate(async()=>{
    const el=document.querySelector("#sky"), url=getComputedStyle(el).backgroundImage;
    if (!url.startsWith('url("')) return false;
    const image=new Image();
    image.src=url.slice(5,-2);
    await image.decode();
    return image.naturalWidth===1672 && image.naturalHeight===941;
  });
  check(await decoded(),"packed light wallpaper decodes");
  await shot("wallpaper-settings");
  await page.click('[data-phone="theme"]');
  check(await tone()==="night" && await decoded(),"Fold follows dark system and decodes");
  await page.click('[data-phone="theme"]');
  await picker.locator('[data-color-value="#000000"]').click();
  check(await tone()==="solid" && await bg()==="rgb(0, 0, 0)" && await ink()==="rgb(255, 255, 255)","black desktop and white clock");
  await hex.fill("FAECCD");
  await hex.press("Enter");
  check(await bg()==="rgb(250, 236, 205)" && await ink()==="rgb(0, 0, 0)","custom hex and dark clock");
  await page.reload();
  check(await tone()==="solid" && await hex.inputValue()==="#FAECCD","saved background");
  await hex.fill("nothex");
  await picker.locator("button[type=submit]").click();
  check(await bg()==="rgb(250, 236, 205)","invalid color does not apply");
  await native.fill("#446680");
  check(await hex.inputValue()==="#446680","color picker to text");
  await picker.locator("button[type=submit]").click();
  check(await bg()==="rgb(68, 102, 128)","apply custom color");
  await shot("wallpaper-solid");
  await page.locator("#upload").setInputFiles("xdesx-ui-v5/assets/wallpapers/fold-dark.png");
  await page.locator('#sky[data-tone="custom"]').waitFor();
  check(await page.locator("#sky").evaluate(el=>getComputedStyle(el).backgroundImage.includes("blob:")),"local image");
  await page.click('[data-a="wall:auto"]');
  check(await tone()==="day","restore default");
  check(!errors.length,errors.join(",")||"no page errors");
  return checks;
}
