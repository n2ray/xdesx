# xdesx 1.1.0-beta.34

## 简体中文

- 网页显示：画面改走 UDP（WebRTC）。丢了包只补发那一小块，后面的画面不用一起等。UDP 连不上或中断时，自动改回原来的方式。
- 没有 HTTPS 时，Chrome 和 Edge 现在也能低延迟显示。
- 网页显示：浏览器支持时使用 H.265，同时提高码率，文字更清楚。网络跟不上时仍会自动降低。
- 网页显示：桌面的比例跟随网页窗口，最高 2560 像素宽或高。窗口更大时按比例放大。
- 「更多 → 网页显示」现在是单独的页面，开关和网址都在里面。
- 修复：码率较高时计算出错，画质可能突然降到最低。

以上修改还需要实机确认。

## English

- Show in a browser: the picture now goes over UDP (WebRTC). A lost packet is repeated on its own and no longer holds up the pictures after it. When UDP does not connect or stops, it returns to the previous way by itself.
- Chrome and Edge now show the desktop with low delay without HTTPS too.
- Show in a browser: H.265 where the browser supports it, and a higher bit rate for clearer text. It still goes down when the network cannot keep up.
- Show in a browser: the desktop takes the shape of the browser's window, up to 2560 pixels wide or high. A larger window enlarges the picture.
- **More → Show in a browser** is now a page of its own with the switch and the addresses.
- Fixed: at higher bit rates a calculation error could drop the picture quality to the lowest level.

These changes still need to be confirmed on a device.
