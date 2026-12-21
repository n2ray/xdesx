const holeNames = {
  center: "居中开孔",
  left: "左侧开孔",
  right: "右侧开孔",
  none: "无开孔",
};
// Same keyboard + mouse glyph as the Android control (xu_bar_game).
symbols.passthrough =
  '<svg aria-hidden="true" viewBox="0 0 24 24"><path d="M2,7 H14 Q15,7 15,8 V17 Q15,18 14,18 H2 Q1,18 1,17 V8 Q1,7 2,7 Z M4,10.5 h0.3 M7.8,10.5 h0.3 M11.6,10.5 h0.3 M5,14.5 h6 M17.5,9 A2.75,2.75 0,0 1,23 9 V15.5 A2.75,2.75 0,0 1,17.5 15.5 Z M20.25,8.5 v2" stroke="currentColor" fill="none" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/></svg>';
// Same geometry and orientation mapping as XdesxPhoneControls in 1.1.2.
symbols.fnKeys =
  '<svg aria-hidden="true" viewBox="0 0 24 24"><path d="M5,4 H19 Q21,4 21,6 V18 Q21,20 19,20 H5 Q3,20 3,18 V6 Q3,4 5,4 Z M7,16 V8 H11 M7,12 H10 M13,16 V11 M13,13 C13,10 17,10 17,13 V16" stroke="currentColor" fill="none" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/></svg>';
symbols.rotateWide =
  '<svg aria-hidden="true" viewBox="0 0 25 25"><path d="M6.75,11 H22.75 Q23.75,11 23.75,12 V19 Q23.75,20 22.75,20 H6.75 Q5.75,20 5.75,19 V12 Q5.75,11 6.75,11 Z M1.25,12 A5.5,5.5 0,0 1,6.75,6.5 H9.75 M8.15,4.9 L9.75,6.5 L8.15,8.1" stroke="currentColor" fill="none" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/></svg>';
symbols.rotateTall =
  '<svg aria-hidden="true" viewBox="0 0 25 25"><path d="M12,5.75 H19 Q20,5.75 20,6.75 V22.75 Q20,23.75 19,23.75 H12 Q11,23.75 11,22.75 V6.75 Q11,5.75 12,5.75 Z M12,1.25 A5.5,5.5 0,0 0,6.5,6.75 V9.75 M4.9,8.15 L6.5,9.75 L8.1,8.15" stroke="currentColor" fill="none" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/></svg>';
// Preview geometry is in portrait coordinates. Turning left maps portrait x to height - x.
function renderPhoneTools(p, wide, native) {
  const reverse = wide && p.flipped;
  const actions = [
    ["keyboard", p.keyboard ? "收起键盘" : "键盘", "keyboard", p.keyboard],
    ["fn", "功能键", "fnKeys", p.fn],
    ...(p.full ? [["unfull", "退出全屏", "minimize-2"]] : []),
    ...(p.gameAvailable
      ? [
          [
            "passthrough",
            p.passActive ? "退出直通" : "键鼠直通",
            "passthrough",
            !!p.passActive,
          ],
        ]
      : []),
    ...(native ? [["quitNative", "关闭应用", "x"]] : []),
    ...(p.mode === "landscape"
      ? [
          [
            "pad",
            p.pad ? "直接触摸" : "触控板",
            p.pad ? "touchpad-off" : "touchpad",
            p.pad,
          ],
        ]
      : []),
    ["rotate", wide ? "竖屏" : "横屏", wide ? "rotateWide" : "rotateTall"],
    ["more", "更多", "more-horizontal"],
  ];
  const span = p.span ?? 390,
    margin = 4,
    radius = 8,
    guard = radius + (wide ? 4 : 6);
  const x = { left: 34, center: span / 2, right: span - 34 }[p.hole];
  const center = wide && !reverse ? span - x : x,
    hasHole = x !== undefined;
  const start = hasHole ? center - guard : span - margin,
    end = hasHole ? center + guard : span - margin;
  const a = start - margin,
    b = span - margin - end;
  const capacity = Math.floor(a / 44) + Math.floor(b / 44);
  const hidden = [];
  // Protect exit controls and keep the More button reachable at every supported size.
  for (const key of ["quitNative", "rotate", "fn"]) {
    if (actions.length <= capacity) break;
    const i = actions.findIndex((action) => action[0] === key);
    if (i >= 0) hidden.push(actions.splice(i, 1)[0]);
  }
  const count = actions.length;
  // Keep the 1.1.1 order. Never squeeze an action into a gap too small to tap.
  const before = Math.max(
    count - Math.floor(b / 44),
    Math.min(Math.floor(a / 44), Math.round((count * a) / (a + b))),
  );
  const axis = wide ? "top" : "left",
    extent = wide ? "height" : "width";
  const items = actions
    .map(([key, label, icon, on], index) => {
      const first = index < before,
        slots = first ? before : count - before,
        space = first ? a : b;
      const size = Math.min(wide ? 52 : 56, space / slots);
      const pos =
        (first ? margin : end) +
        (space - size * slots) / 2 +
        (first ? index : index - before) * size;
      return `<button type="button" data-phone="${key}" aria-label="${label}" title="${label}" ${on === undefined ? "" : `aria-pressed="${!!on}"`} class="${on ? "selected12" : ""}" style="${axis}:${pos}px;${extent}:${size}px">${I(icon, 21)}</button>`;
    })
    .join("");
  return {
    count,
    hidden,
    html: `${items}${hasHole ? `<i class="lens" aria-hidden="true" style="${axis}:${center - radius}px"></i>` : ""}`,
  };
}
