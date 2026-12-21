// Simulate the published beta.2 → stable upgrade locally. No network or installer.
const software = {
  stable: "1.1.2", installed: "1.1.2", phase: "idle", auto: true,
  checked: "", progress: 0, timer: null,
};
function updateLabel() {
  const u = software;
  return ({
    checking: "正在检查…", failed: "检查失败", available: "新版本 " + u.stable,
    downloading: "下载中 " + u.progress + "%", ready: "待安装",
  })[u.phase] || u.installed;
}
function updateTail(desktop = false) {
  const fresh = ["available", "ready"].includes(software.phase);
  const value = desktop && updateLabel() === software.installed ? "" : updateLabel();
  return `<span class="releaseValue${fresh ? " fresh" : ""}" data-release-status>${value}</span>${desktop ? "" : I("chevron-right", 16)}`;
}
function updatePage() {
  const u = software, phase = u.phase;
  const [title, action, label] = {
    idle: ["当前版本", "check", "检查更新"],
    checking: ["正在检查更新…"],
    latest: ["已是最新版本", "check", "重新检查"],
    failed: ["暂时无法检查更新", "check", "重试"],
    available: ["发现新版本 " + u.stable, "download", "下载并安装"],
    downloading: ["正在下载 " + u.stable, "cancel", "取消下载"],
    ready: ["已下载 " + u.stable, "confirm", "继续安装"],
  }[phase];
  const hint = phase === "failed" ? "请检查网络连接后重试。" :
    phase === "checking" ? "正在获取正式版信息" :
    ["available", "downloading", "ready"].includes(phase) ?
      "安装将结束当前桌面，请先保存工作。Ubuntu 环境会保留。" :
    u.checked ? "上次检查　" + u.checked : "尚未检查更新";
  const signal = phase === "failed" ? "warn" : phase === "latest" ? "ok" : "";
  return ["软件更新",
    `<div class="pgroup releaseCard">
      <div class="releaseBrand">${mark}<b>xdesx</b><span data-installed>${u.installed}</span></div>
      <div role="status"><strong${signal ? ` class="signal ${signal}"` : ""}>${signal ? signalIcon(signal,20) : ""}${title}</strong><p>${hint}</p></div>
      ${phase === "downloading" ? `<div class="releaseProgress"><progress max="100" value="${u.progress}" aria-label="下载进度"></progress><span>${u.progress}%</span></div>` : ""}
      ${action ? phoneMenu("release:" + action, label, "", "take " + (phase === "downloading" ? "muted" : "on")) : ""}
    </div>
    <div class="pgroup releaseOptions">
      ${pr("releaseNotes", "file-text", "版本说明", "", `<span class="releaseValue">${u.stable}</span>${I("chevron-right",16)}`)}
      <button class="phoneRow" role="switch" aria-checked="${u.auto}" data-phone="release:auto">
        ${I("clock",20)}<span class="fill">每天自动检查<small>仅检查正式版，下载前会询问</small></span>
        <span class="switch ${u.auto ? "yes" : ""}"></span>
      </button>
    </div>`];
}
function releaseAction(action) {
  const u = software;
  if (action === "auto") {
    u.auto = !u.auto;
    const toggle = document.querySelector('[data-phone="release:auto"]');
    toggle.setAttribute("aria-checked", String(u.auto));
    toggle.querySelector(".switch").classList.toggle("yes", u.auto);
    return;
  }
  clearTimeout(u.timer);
  if (action === "check") {
    u.phase = "checking";
    u.timer = setTimeout(() => {
      u.checked = "今天 " + new Date().toTimeString().slice(0,5);
      u.phase = u.installed === u.stable ? "latest" : "available";
      refreshRelease();
    }, 850);
  } else if (action === "download") {
    u.phase = "downloading";
    u.progress = 0;
    u.timer = setTimeout(downloadStep, 320);
  } else if (action === "cancel") {
    u.phase = "available";
    u.progress = 0;
  } else if (action === "confirm") {
    dual.page = "installRelease";
  } else if (action === "install") {
    u.installed = u.stable;
    u.phase = "latest";
    dual.page = "updates";
    say("模拟安装完成，预览窗口已保留");
  }
  refreshRelease();
}
function downloadStep() {
  const u = software;
  if (u.phase !== "downloading") return;
  u.progress += 5;
  if (u.progress === 100) {
    u.phase = "ready";
    if (dual.page === "updates") dual.page = "installRelease";
    refreshRelease();
    return;
  }
  // Update only the progress indicators. Preserve focus and scrolling.
  const bar = document.querySelector(".releaseProgress progress");
  if (bar) {
    bar.value = u.progress;
    bar.nextElementSibling.textContent = u.progress + "%";
  }
  document.querySelectorAll("[data-release-status]").forEach(el => el.textContent = updateLabel());
  u.timer = setTimeout(downloadStep, 320);
}
function refreshRelease() {
  if (["updates", "installRelease", "more"].includes(dual.page)) phoneRender();
  document.querySelectorAll("[data-release-status]").forEach(el => {
    el.textContent = el.closest(".detail") && updateLabel() === software.installed ? "" : updateLabel();
    el.classList.toggle("fresh", ["available", "ready"].includes(software.phase));
  });
  document.querySelectorAll("[data-installed]").forEach(el => el.textContent = software.installed);
}
function resetRelease(k) {
  const u = software;
  clearTimeout(u.timer);
  u.progress = 0;
  u.checked = "";
  u.installed = k === "upgrade" ? "1.1.2-beta.2" : u.stable;
  u.phase = k === "upgrade" ? "available" : k === "checkFailed" ? "failed" : "idle";
}
function releaseDemo(k) {
  resetRelease(k);
  if (external()) {
    scene("settings");
    S.tab = "about";
  } else scene("home");
  dual.page = k === "checkFailed" ? "updates" : "more";
}
