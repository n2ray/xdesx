"""Generate sharp Xcursor assets at the three desktop scales."""
import struct
from PIL import Image, ImageDraw

INK = "#19191b"

def cursor_images(kind):
    entries=[]
    for size in (24,30,32,36,40,42,48,60,72):
        im=Image.new("RGBA",(size*4,size*4))
        draw=ImageDraw.Draw(im)
        k=size/6
        def line(points,color,width):
            draw.line([(round(x*k),round(y*k)) for x,y in points],fill=color,width=max(1,round(width*k)),joint="curve")
        tip=(size//2,size//2)
        if kind=="arrow":
            points=[(1,1),(1,20),(6,15),(10,23),(13,21),(9,14),(16,14),(1,1)]
            draw.polygon([(x*k,y*k) for x,y in points],fill=INK)
            line(points,"white",1.1)
            tip=(round(k/4),round(k/4))
        else:
            axes={"horizontal":(1,0),"vertical":(0,1),"nwse":(.707,.707),"nesw":(.707,-.707)}
            if kind=="text": lines=[[(12,3),(12,21)],[(8,3),(16,3)],[(8,21),(16,21)]]
            else:
                u,v=axes[kind]
                def pt(a,b):return (12+a*u-b*v,12+a*v+b*u)
                lines=[[pt(-9,0),pt(9,0)]]+[[pt(s*5,-4),pt(s*9,0),pt(s*5,4)] for s in (-1,1)]
            for color,width in [("white",3.5),(INK,1.7)]:
                for points in lines: line(points,color,width)
        im=im.resize((size,size),Image.Resampling.LANCZOS)
        pixels=[]
        for r,g,b,a in im.getdata():pixels.append((a<<24)|((r*a//255)<<16)|((g*a//255)<<8)|(b*a//255))
        entries.append((size,struct.pack("<9I",36,0xfffd0002,size,1,size,size,*tip,0)+struct.pack("<"+"I"*len(pixels),*pixels)))
    result=struct.pack("<4I",0x72756358,16,0x10000,len(entries))
    offset=len(result)+12*len(entries)
    for size,data in entries:
        result+=struct.pack("<3I",0xfffd0002,size,offset)
        offset+=len(data)
    return result+b"".join(data for _,data in entries)

def write(z):
    for kind,names in {"arrow":"left_ptr default arrow top_left_arrow","text":"xterm text",
        "horizontal":"xdesx-wm-ew left_side right_side sb_h_double_arrow ew-resize w-resize e-resize",
        "vertical":"xdesx-wm-ns top_side bottom_side sb_v_double_arrow ns-resize n-resize s-resize",
        "nwse":"xdesx-wm-nwse top_left_corner bottom_right_corner nwse-resize nw-resize se-resize",
        "nesw":"xdesx-wm-nesw top_right_corner bottom_left_corner nesw-resize ne-resize sw-resize"}.items():
        data=cursor_images(kind)
        for name in names.split():z.writestr("share/icons/Xdesx/cursors/"+name,data)
