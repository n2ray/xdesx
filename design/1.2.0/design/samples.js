const wrap = (cls,html) => `<div class="${cls}">${html}</div>`;
const mapHTML = (items,fn) => items.map(fn).join("");
const sample = (title,html,keywords="") =>
  `<div class="demoRow" data-filter="${esc(keywords)}"><b>${title}</b><div class="sample">${html}</div></div>`;
const group = (id,title,html,hint="",style="sheet") =>
  `<section id="${id}"><div class="groupTitle"><h2>${title}</h2><small>${hint}</small></div><div class="${style}">${html}</div></section>`;
const pressed = (text,state,cls="",attrs="") =>
  `<div class="stateItem"><button class="${cls}" ${attrs}>${text}</button><small>${state}</small></div>`;
const task = (k,n=1) => taskButton(k,n,k==="steam",false);
const tile = (key,title,on) => wrap("tile"+(on?" active":""),button("tile",I(key)+`<span class="fill">${title}<small>${on?"已开启":"已关闭"}</small></span>`));
function demos(){
  const nextPage = I("chevron-right",16);
  const steam = wrap("caption",icon("steam")+'<span class="ell">Steam</span>'+ib("layout","chevron-down","窗口布局",15)+fill+windowControls("steam",false));
  const bar = `<div id="bar">${panelButton("start",mark,"word","启动菜单")}${sep}${task("files",2)}${task("wechat")}${task("term",10)}${task("steam")}${fill}<span class="optionalStatus demoLine">${panelButton("language","中")}${panelIcon("wifi","wifi","无线网络",17)}${panelIcon("volume","volume-2","音量",17)}${panelButton("power",I("battery-full",17)+" 86%")}${sep}</span>${panelIcon("notifications","bell","通知",17,"badge")}${panelButton("date","14:32","time")}${panelIcon("control","sliders-horizontal","控制中心",17)}</div>`;
  const chips = wrap("chipRow",mapHTML(["全部","收藏","Android","Linux",remoteCategory],(text,i)=>panelButton("cat",text,"chip"+(i?"":" active")))+wrap("switcher",panelIcon("view","layout-grid","网格视图",16,"selected")+panelIcon("view","list","列表视图",17)));
  const appSample = '<div class="grid" id="appSample">'+mapHTML(["files","chrome","wechat","photos","calendar","settings"],k=>panelButton("app",icon(k)+'<span class="ell">'+apps[k][0]+'<small>'+apps[k][1]+'</small></span>'))+'</div>';
  const walls = wrap("wallset",mapHTML(Object.entries(wallChoices),([key,text],i)=>button("wall:"+key,'<i style="background-image:var(--'+key+')"></i><span>'+text+'</span>'+(i?"":I("check",17)),i?"":"on")));
  const states = pressed("保存","默认","primary")+pressed("保存","悬停","primary previewHover")+pressed("保存","按下","primary previewPressed")+pressed("保存","键盘焦点","primary previewFocus")+pressed("保存","禁用","primary","disabled")+pressed("已选中","选中","on pill");
  const toolButtons = [["plus","添加"],["pencil-line","编辑"],["copy","复制"],["clipboard","粘贴"],["pin","置顶"],["star","收藏"],["refresh-cw","刷新"],["download","下载"],["trash-2","删除"],["more-horizontal","更多"]];
  const shortcuts = wrap("keyline",mapHTML(defaultKeys,t=>phoneMenu("key:"+t,t)));
  return group("windows","窗口与桌面",
    sample("窗口标题栏",steam,"全屏 最小化 最大化 还原 关闭")+
    sample("顶部面板",bar,"角标 窗口数量 实心点")+sample("启动菜单",chips)+
    sample("布局与全屏",mapHTML([["panel-left","左半屏"],["panel-right","右半屏"],["panel-top","上半屏"],["panel-bottom","下半屏"],["copy","还原"],["expand","全屏"],["minimize-2","退出全屏"]],([i,t])=>ib("layout",i,t))),
    "点击按钮可查看操作名称")+
  group("actions","操作与状态",
    sample("常用操作",button("save","保存","primary")+button("connect","连接","pill on")+button("cancel","取消","pill")+button("add",I("plus",16)+"添加 Mac")+button("remove","删除","danger"))+
    sample("交互状态",states)+sample("图标按钮",mapHTML(toolButtons,([i,t])=>ib(i,i,t)))+
    sample("通知",wrap("notice12",button("notice",'<span><i></i>文件传输完成</span>',"message","未读通知")+fill+'<small>刚刚</small>'+ib("dismiss","x","清除通知",16))+button("clear","全部清除","on")))+
  group("navigation","应用与导航",
    sample("应用入口",appSample,"启动菜单 网格 列表")+
    sample("分页与底栏",wrap("pages",mapHTML([1,2,3],n=>button("page","<i></i>",n===1?"current":"","第 "+n+" 页")))+sep+ib("widgets","blocks","桌面小组件")+ib("settings","settings","全局设置")+ib("confirm:exit","power","结束桌面"))+
    sample("设置标签",wrap("subnav",mapHTML(Object.values(ubuntuParts),(t,i)=>button("part",t,i?"":"on"))))+
    sample("日历日期",wrap("calendar",mapHTML([14,15,16,17,18,19,20],n=>button("day",n,n===17?"primary":""))))+
    sample("桌面背景",walls+button("pick",I("image",16)+"选择本地图片…","primary"))+
    sample("纯色背景",solidPicker(solidPresets.blue[1],false),"取色器 自定义颜色 十六进制"))+
  group("preferences","设置与菜单",
    sample("快捷控制",wrap("quick",tile("bell-off","桌面免打扰",true)+tile("battery-medium","电量百分比",false)))+
    sample("设置列表",wrap("card",row("toggle","panels-top-left","记住窗口布局",'<span class="switch yes"></span>')+row("toggle","monitor","接入外屏时自动启动",'<span class="switch"></span>')+row("folder","folder","共享文件夹",I("chevron-right",16),"/mnt/xdesx")))+
    sample("下拉选择",choose("渲染分辨率",[["1","原生"],[".67","67%"],[".5","50%"]],"1")+choose("界面大小",["自动","小","标准","大"].map(x=>[x,x]),"自动")+choose("旋转",["0°","90°","180°","270°"].map(x=>[x,x]),"0°"))+
    sample("滑动调整",`<label class="row range">${I("volume-2")}<input type="range" aria-label="音量" value="65"><span>65%</span></label>`)+
    sample("表单选项",option12("fixed","固定 1080p",false)+option12("remember","记住此显示器的设置",true))+
    sample("输入与确认",field12("macName","设备名称","Mac mini")+button("cancel","取消")+button("save","保存","primary")))+
  group("mobile","手机与触控板",
    sample("开孔工具条",'<div id="phoneTools" class="tools12"></div>',"键盘 Fn 功能键 键鼠直通 旋转 横屏 更多")+
    sample("横屏功能键",wrap("wide",wrap("fn12",'<button class="fnGrip" aria-label="移动功能键条"></button>'+shortcuts)))+

    sample("更多菜单",wrap("pgroup",
      pr("phoneDesktop","monitor","在手机上使用桌面")+
      pr("screenInfo","monitor","屏幕设置与恢复","",nextPage)+
      pr("edit","fnKeys","编辑功能键","常用",nextPage)+
      pr("audio","volume-2","声音输出","系统默认",nextPage)+
      pr("update","refresh-cw","检查更新","1.1.2",nextPage)))+
    sample("手机操作",phoneMenu("next","下一步","","take primary")+phoneMenu("restore","恢复桌面","","take on")+phoneMenu("end","结束桌面","","take danger"))+
    sample("全部功能键",wrap("keyline allKeys",mapHTML(keyChoices,t=>fnButton(t))))+
    sample("输入法",keyboard12({shift:false})))+
  group("commands","操作索引",mapHTML(inventory.commands,({label,action,glyph,style})=>
    `<div data-filter="${esc(action)}">${button(esc(action),(glyph && symbols[glyph]?I(glyph,17):"")+esc(label),esc(style),label)}</div>`),
    "按原型中的固定操作名称汇总","sheet commandList");
}
