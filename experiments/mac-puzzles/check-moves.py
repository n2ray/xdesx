"""Drive one legal move and Undo through the guest event loop over an adb shell."""
import argparse
import queue
import subprocess
import threading
import time

parser = argparse.ArgumentParser()
parser.add_argument("serial")
parser.add_argument("--remote", default="/data/local/tmp/xdesx-fifteen-test")
args = parser.parse_args()
remote = args.remote
proc = subprocess.Popen(["adb", "-s", args.serial, "shell", "-T",
    remote+"/libpuzzles_host.so", remote+"/Puzzles.app/Contents/MacOS/Puzzles"],
    stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
events = queue.Queue()
def read_output():
    for line in proc.stdout:
        events.put(line.strip())
    events.put(None)
threading.Thread(target=read_output, daemon=True).start()
board = {}
# First frame provides the number positions; a later frame can paint a tile blank.
def read_frame():
    changes=[]
    while True:
        line=events.get(timeout=8)
        if line is None: raise RuntimeError("guest exited")
        fields=line.split()
        if not fields: continue
        if fields[0] in ("frame","present"): return changes
        if fields[0]=="rect":
            _, color,x,y,w,h=fields
            changes.append(("clear",float(x),float(y),float(w),float(h)))
        if fields[0]=="text":
            _,color,x,y,size,label=fields
            if label.isdigit(): changes.append(("text",float(x),float(y),int(label)))
def apply(changes):
    for kind,*values in changes:
        x,y=values[:2]
        if kind=="clear":
            w,h=values[2:]
            for cell in list(board):
                cx,cy=48+48*cell[0],48+48*cell[1]
                if x<=cx<x+w and y<=cy<y+h: del board[cell]
        else:
            cell=(int((x-24)//48),int((y-24)//48))
            board[cell]=values[-1]
def write(cmd):
    proc.stdin.write(cmd+"\n");proc.stdin.flush()
def reach(expected):
    deadline=time.monotonic()+4
    while time.monotonic()<deadline:
        apply(read_frame())
        if board==expected:return
    raise AssertionError((expected,board))
try:
    apply(read_frame())
    initial=board.copy()
    assert sorted(initial.values())==list(range(1,16)), initial
    blank,=set((x,y) for x in range(4) for y in range(4))-initial.keys()
    src=next(k for k in initial if abs(k[0]-blank[0])+abs(k[1]-blank[1])==1)
    moved=initial.copy();moved[blank]=moved.pop(src)
    write(f"click {48+48*src[0]} {48+48*src[1]}")
    reach(moved)
    print("Guest moved",initial[src],"from",src,"to",blank,flush=True)
    time.sleep(.4)
    write("undo")
    reach(initial)
    print("Undo restored all 15 numbered tiles and the empty cell",flush=True)
finally:
    write("quit")
    proc.wait(timeout=4)
