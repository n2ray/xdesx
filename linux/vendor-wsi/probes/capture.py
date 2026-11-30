"""Capture a dedicated Aquarium tab on a locally forwarded Chrome CDP endpoint."""
import argparse
import base64
import json
import math
import pathlib
import time
import urllib.request
import websocket

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("port", type=int)
parser.add_argument("output", type=pathlib.Path)
args = parser.parse_args()
with urllib.request.urlopen(f"http://127.0.0.1:{args.port}/json/list", timeout=5) as response:
    tabs = [t for t in json.load(response) if t["type"] == "page" and "/aquarium/aquarium.html" in t["url"]]
if len(tabs) != 1:
    raise SystemExit("Expected exactly one Aquarium tab in the dedicated browser")
ws = websocket.create_connection(tabs[0]["webSocketDebuggerUrl"], suppress_origin=True, timeout=60)
events = []

def call(method, **params):
    ws.send(json.dumps(dict(id=1, method=method, params=params)))
    while True:
        message = json.loads(ws.recv())
        if "error" in message:
            raise RuntimeError(message["error"])
        if message.get("id") == 1:
            return message["result"]
        if message.get("method") == "Tracing.tracingComplete":
            events.append(message["params"])

def evaluate(expression):
    result = call("Runtime.evaluate", expression=expression, returnByValue=True, awaitPromise=True)
    if "exceptionDetails" in result:
        raise RuntimeError(result["exceptionDetails"])
    return result["result"].get("value")

def summary(values):
    v = sorted(values)
    return dict(samples=len(v), p50=v[len(v)//2], p95=v[math.ceil(.95*len(v))-1]) if v else None

inject = pathlib.Path(__file__).with_name("aquarium.js").read_text()
call("Page.enable")
identifier = call("Page.addScriptToEvaluateOnNewDocument", source=inject)["identifier"]
try:
    call("Page.reload")
    time.sleep(10)
    details = evaluate("""(()=>{let c=document.querySelector('canvas'),g1=c.getContext('webgl2')||c.getContext('webgl');
      let e=g1.getExtension('WEBGL_debug_renderer_info');return {renderer:e&&g1.getParameter(e.UNMASKED_RENDERER_WEBGL),
      size:[g1.drawingBufferWidth,g1.drawingBufferHeight],fish:g_fishTable.reduce((s,f)=>s+f.num[g.globals.fishSetting],0),
      viewport:[innerWidth,innerHeight],dpr:devicePixelRatio,visible:!document.hidden}})()""")
    if not evaluate("Boolean(window.xdesxSample)"):
        raise RuntimeError("Aquarium instrumentation did not load")
    if not details["visible"] or details["size"] != [1024,1024] or details["fish"] != 20000:
        raise RuntimeError(details)
    call("Tracing.start", categories="blink.user_timing,devtools.timeline,gpu,viz,cc",
         transferMode="ReturnAsStream", streamFormat="json")
    values = evaluate("""new Promise(ok=>{let ts=[];performance.mark('xdesx-begin');xdesxSample.running=true;
      function tick(t){ts.push(t);if(t-ts[0]<20000)return xdesxSample.raf(tick);
      xdesxSample.running=false;performance.mark('xdesx-end');ok({ts,cpuWall:xdesxSample.cpuWall,
      gpu:xdesxSample.gpu,invalid:xdesxSample.invalid})}xdesxSample.raf(tick)})""")
    call("Tracing.end")
    while not events:
        m = json.loads(ws.recv())
        if m.get("method") == "Tracing.tracingComplete":
            events.append(m["params"])
    handle = events[0]["stream"]
    with args.output.open("wb") as out:
        while True:
            chunk = call("IO.read",handle=handle)
            out.write(base64.b64decode(chunk["data"]) if chunk.get("base64Encoded") else chunk["data"].encode())
            if chunk["eof"]: break
    call("IO.close",handle=handle)
    stamps = values["ts"]
    details.update(frame_ms=summary([b-a for a,b in zip(stamps,stamps[1:])]),
                   sampled_callback_wall_ms=summary(values["cpuWall"]), sampled_gpu_ms=summary(values["gpu"]),
                   disjoint=values["invalid"], fps=(len(stamps)-1)*1000/(stamps[-1]-stamps[0]))
    print(json.dumps(details,indent=2))
finally:
    call("Page.removeScriptToEvaluateOnNewDocument",identifier=identifier)
    call("Page.reload")
    ws.close()
