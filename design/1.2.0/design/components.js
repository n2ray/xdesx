const categories = {
  buttons:["按钮与控件","mouse-pointer-2","搜索按钮或操作"],
  colors:["配色","palette","搜索用途或色值"],
  icons:["图标","layout-grid","搜索名称或标识"],
};
const roles = {
  bg:"页面背景",paper:"内容表面",bar:"面板与标题栏",fg:"主要文字",sub:"辅助文字",soft:"次级背景",
  line:"分隔线",hover:"悬停背景",rim:"窗口边框","active-rim":"活动窗口边框",accent:"强调文字",
  on:"选中背景",action:"主操作","action-hover":"主操作悬停",danger:"危险",warn:"警告",ok:"成功",
  "phone-active":"手机工具条激活图标","warn-text":"警告文字","ok-text":"成功文字","fn-surface":"浮动条底色","fn-key":"功能键底色",
  "button-fill":"按钮填充","button-hover":"按钮悬停","selection-text":"选中文字","selection-fill":"选中填充",
  focus:"焦点环","panel-fill":"面板填充","frame-line":"焦点边框",
};
const names = {
  "triangle-alert":"警告","circle-check":"成功",
  search:"搜索",check:"确认",plus:"添加",minus:"最小化",x:"关闭","chevron-down":"下拉菜单","chevron-right":"进入",
  "chevron-up":"向上","chevron-left":"向左","arrow-left":"返回","arrow-right":"前进","more-horizontal":"更多",
  settings:"设置","sliders-horizontal":"控制中心",expand:"全屏",shrink:"退出全屏","minimize-2":"退出全屏",
  copy:"还原 复制",square:"最大化",maximize:"全屏","maximize-2":"放大",wifi:"无线网络","wifi-off":"断开网络",
  bluetooth:"蓝牙","volume-2":"音量","volume-x":"静音","battery-full":"电池","battery-medium":"电量",
  bell:"通知","bell-off":"勿扰",monitor:"显示器",smartphone:"手机",laptop:"笔记本",keyboard:"键盘",
  mouse:"鼠标",touchpad:"触控板","touchpad-off":"直接触摸",passthrough:"键鼠直通",fnKeys:"功能键 Fn",
  rotateWide:"旋转至竖屏",rotateTall:"旋转至横屏",moon:"深色",sun:"浅色",power:"电源",cast:"无线显示",
  wallpaper:"桌面背景",palette:"外观与语言",folder:"文件夹",terminal:"终端",calendar:"日历",clock:"时钟",
  "trash-2":"删除",star:"收藏","layout-grid":"网格",list:"列表","circle-help":"帮助","pencil-line":"编辑",
  "refresh-cw":"检查更新",download:"下载",upload:"上传",eye:"显示","eye-off":"隐藏","screen-share":"屏幕共享",
  "grip-vertical":"抓手",play:"播放",pause:"暂停",pin:"置顶", "pin-off":"取消置顶",clipboard:"剪贴板",
};
function colors(){
  const {tokens,fixed}=inventory;
  const paint = (hex,name,key,signal="") => {
    const label=signal ? `<b class="signal ${signal}">${signalIcon(signal,17)}${name}</b>` : `<b>${esc(name)}</b>`;
    return `<button data-filter="${esc(key)}" data-copy="${hex}" title="${esc(key)}"><span class="swatch" style="background:${hex}"></span>${label}<code>${hex.toUpperCase()}</code><small>${esc(key)}</small></button>`;
  };
  const style=getComputedStyle(root);
  const core=Object.keys(tokens.themes[root.dataset.skin]);
  const derived={...tokens.component,"phone-active":root.classList.contains("dark")?"phone-active":"accent","warn-text":"warn","ok-text":"ok","fn-surface":"bar","fn-key":"fg"};
  const paintRole = (name,ref=name) => paint(style.getPropertyValue("--"+name).trim(),roles[name]||name,"--"+name+(name===ref?"":" ← --"+ref),["warn","ok"].includes(name)?name:"");
  const resources=mapHTML(fixed,({name,colors})=>
    `<details><summary>${esc(name)}<small>${colors.length} 色</small></summary><div class="gridSheet colorSheet">${mapHTML(colors,([hex,key])=>paint(hex,name,key))}</div></details>`);
  return group("roles","主题基础色",mapHTML(core,k=>paintRole(k)),`每套主题配置 ${core.length} 组明暗值 · 点击复制色值`,"gridSheet colorSheet")+
    group("components","组件用色",mapHTML(Object.entries(derived),([k,v])=>paintRole(k,v)),"深色手机工具条使用独立激活色，其余跟随基础色","gridSheet colorSheet")+
    group("paints","非主题用色",resources,"按来源展开，换主题时无需逐项覆盖","sheet resources");
}
function icons(){
  const item = (name,key,body,more="") => `<button data-filter="${esc(more)}" data-copy="${esc(key)}" title="复制 ${esc(key)}"><span class="iconBox">${body}</span>${esc(name)}<small>${esc(key)}</small></button>`;
  const entries = Object.entries(apps);
  const products = [
    ["phone", "Android 主应用", "手机端", "手机 发送端"],
    ["car", "Android Auto", "车机启动器", "汽车 车载"],
    ["web", "Web 接收端", "浏览器与主屏幕", "网页 PWA", "receiver"],
    ["mac", "Mac 接收端", "macOS 程序坞", "电脑 Dock", "receiver"],
    ["receiver-android", "Android 接收端", "自适应图标", "平板 电视"],
  ];
  const product = ([id,name,usage,tags,key=id]) => {
    const src=inventory.brand[key];
    const image=size=>`<img alt="" width="${size}" height="${size}" src="${src}">`;
    return `<a data-filter="${tags}" href="${src}" download="xdesx-${id}.svg" title="下载 ${name} SVG">
      ${image(80)}<b>${name}</b><small>${usage}</small>
      <span class="productSizes">${[16,24,32].map(image).join("")}</span></a>`;
  };
  return group("products","产品图标",mapHTML(products,product),"80 / 16 / 24 / 32 px · 点击下载 SVG","gridSheet productSheet")+
    group("applications","应用图标",mapHTML(entries,([k,[name,kind,glyph]])=>item(name,k,icon(k),kind+" "+glyph)),"点击图标复制标识","gridSheet")+
    group("system","系统与工具条",mapHTML(Object.keys(symbols),k=>item(names[k]||k.replaceAll("-"," "),k,I(k,25))),"包含手机专用图标","gridSheet")+
    group("logos","品牌原图",item("xdesx","mark",mark)+mapHTML(Object.entries(logos),([k,body])=>item(entries.find(([,a])=>a[2]===k)?.[1][0]||k,k,body)),"含备用资源","gridSheet");
}

let current, timer, observer;
const list = (sel,node=document) => Array.from(node.querySelectorAll(sel));
function notify(text){
  $("message").textContent=text;
  clearTimeout(timer);
  timer=setTimeout(()=>$("message").textContent="",1750);
}
async function copyText(value){
  try { await navigator.clipboard.writeText(value); }
  catch {
    const input=document.createElement("textarea");
    input.style.position="fixed";
    input.value=value;
    const previous=document.activeElement;
    document.body.append(input);
    input.select();
    const copied=document.execCommand("copy");
    input.remove();
    previous?.focus({preventScroll:true});
    if(!copied) return notify(value);
  }
  notify("已复制 "+value);
}
function highlight(){
  const anchors=list("#sections a");
  const active=anchors.filter(a=>$(a.dataset.target).getBoundingClientRect().top<=112).pop() || anchors[0];
  anchors.forEach(a=>a.toggleAttribute("aria-current",a===active));
}
function filter(){
  const text=$("query").value.trim().toLowerCase();
  const links=[];
  for(const section of list("#examples section")){
    const title=section.querySelector("h2").textContent;
    let count=0;
    for(const entry of list("[data-filter]",section)){
      const keywords=[title,entry.dataset.filter,entry.textContent,...list("[aria-label]",entry).map(b=>b.ariaLabel)];
      entry.hidden=!keywords.join(" ").toLowerCase().includes(text);
      if(!entry.hidden) count++;
    }
    const buckets=list("details",section);
    for (const bucket of buckets) {
      const hits=list("[data-filter]:not([hidden])",bucket).length;
      bucket.hidden=!hits;
      bucket.querySelector("small").textContent=hits+" 色";
      if(text) {
        if(!bucket.hasAttribute("data-before-search")) bucket.dataset.beforeSearch=String(bucket.open);
        bucket.open=!!hits;
      } else if(bucket.hasAttribute("data-before-search")) {
        bucket.open=bucket.dataset.beforeSearch==="true";
        delete bucket.dataset.beforeSearch;
      }
    }
    if(buckets.length) count=buckets.filter(b=>!b.hidden).length;
    section.hidden=!count;
    const suffix=buckets.length?" 组":"";
    if(count) links.push(`<a href="#${current}/${section.id}" data-target="${section.id}">${title}<small>${count}${suffix}</small></a>`);
  }
  $("sections").innerHTML=links.join("");
  $("emptyResults").hidden=!!links.length;
  highlight();
}
function render(){
  observer?.disconnect();
  $("examples").innerHTML=({buttons:demos,colors,icons})[current]()+'<div id="emptyResults" hidden>没有匹配项。<button class="on">清空搜索</button></div>';
  if($("phoneTools")){
    const tools=$("phoneTools");
    observer=new ResizeObserver(()=>{
      if(tools.clientWidth) tools.innerHTML=renderPhoneTools({span:tools.clientWidth,hole:"center",keyboard:false,fn:true,gameAvailable:true,mode:"wired"},false,false).html;
    });
    observer.observe(tools);
  }
  filter();
}
function route(){
  const [category,target]=location.hash.slice(1).split("/");
  const next=Object.hasOwn(categories,category)?category:"buttons";
  if(next!==current){
    current=next;
    $("query").value="";
    $("query").placeholder=categories[current][2];
    list("#categories a").forEach(a=>a.toggleAttribute("aria-current",a.hash==="#"+current));
    render();
  }
  if(target && $(target)?.matches("#examples section")) $(target).scrollIntoView();
  else window.scrollTo(0,0);
  highlight();
}
function appearance(){
  const dark=root.classList.contains("dark");
  $("scheme").innerHTML=I(dark?"sun":"moon");
  $("scheme").title=$("scheme").ariaLabel=dark?"预览浅色":"预览深色";
  root.dataset.skin=$("skin").value==="classic"?"classic":"simple";
  root.dataset.color=$("skin").value==="phone"?"phone":"default";
  if(current==="colors") render();
}
$("examples").onclick=e=>{
  const b=e.target.closest("button");
  if(!b || b.closest(".solidPicker")) return;
  if(b.dataset.copy) return copyText(b.dataset.copy);
  if(b.closest("#emptyResults")) { $("query").value=""; filter(); return; }
  const action=b.dataset.a?.split(":")[0];
  if(["part","wall","page","day","view"].includes(action)){
    const cls=({page:"current",day:"primary",view:"selected"})[action]||"on";
    list("button",b.parentElement).forEach(n=>n.classList.toggle(cls,n===b));
    if(action==="wall") {
      b.parentElement.querySelector(".ic")?.remove();
      b.insertAdjacentHTML("beforeend",I("check",17));
      list(".tone[aria-pressed=true]",$("examples")).forEach(n=>n.setAttribute("aria-pressed","false"));
    }
    if(action==="view") $("appSample").className=b===b.parentElement.firstElementChild?"grid":"listmode";
  } else if(action==="cat" || b.classList.contains("task")){
    const cls=b.classList.contains("task")?"focused":"active";
    list("." + cls,b.parentElement).forEach(n=>n.classList.remove(cls));
    b.classList.add(cls);
  } else if(b.closest(".tile")){
    const on=b.parentElement.classList.toggle("active");
    b.querySelector("small").textContent=on?"已开启":"已关闭";
  } else if(b.querySelector(".switch")) b.querySelector(".switch").classList.toggle("yes");
  else if(b.matches("#phoneTools [aria-pressed],.keyline button")){
    b.setAttribute("aria-pressed",b.classList.toggle("selected12"));
  } else notify(b.ariaLabel||b.textContent.trim());
};
bindSolidPicker($("examples"),(color,form)=>{
  const selected=$("examples").querySelector(".wallset .on");
  selected?.classList.remove("on");
  selected?.querySelector(".ic")?.remove();
  form.outerHTML=solidPicker(color,true);
  notify("纯色预览 · "+color.toUpperCase());
});
$("examples").oninput=e=>{if(e.target.type==="range") e.target.nextElementSibling.textContent=e.target.value+"%"};
$("brand").innerHTML=mark;
$("magnifier").innerHTML=I("search",16);
$("categories").innerHTML=mapHTML(Object.entries(categories),([id,[title,glyph]])=>`<a href="#${id}">${I(glyph,18)}${title}</a>`);
$("scheme").onclick=()=>{root.classList.toggle("dark"); appearance()};
$("skin").onchange=appearance;
$("query").oninput=()=>{window.scrollTo(0,0);filter()};
window.addEventListener("hashchange",route);
window.addEventListener("scroll",highlight,{passive:true});
appearance();
route();
