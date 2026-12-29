import sys, os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); from w3mf import write_3mf
import trimesh, numpy as np, os
from trimesh.transformations import rotation_matrix as R
from PIL import Image, ImageDraw
BED=220.0; GAP=8.0
OUT=os.path.abspath("../print_plates"); os.makedirs(OUT,exist_ok=True)
O={'up':np.eye(4),'flip':R(np.pi,[1,0,0]),'+X':R(np.pi/2,[0,1,0]),'-X':R(-np.pi/2,[0,1,0]),'side':R(np.pi/2,[1,0,0])}
def load(n):
    m=trimesh.load(n+".stl"); bs=[b for b in m.split(only_watertight=False) if b.volume>1]
    return trimesh.util.concatenate(bs) if len(bs)>1 else bs[0]
def foot(m):  # contact-ish area: hull of bottom 0.6mm
    z0=m.bounds[0,2]; v=m.vertices[m.vertices[:,2]<z0+0.6][:,:2]
    try: return trimesh.path.polygons.projected  # unused
    except: pass
def bottom_area(m):
    from scipy.spatial import ConvexHull
    z0=m.bounds[0,2]; v=m.vertices[m.vertices[:,2]<z0+1.0][:,:2]
    try: return ConvexHull(v).volume
    except: return 0
def prep(n,o):
    m=load(n)
    if o=='end':  # stand on whichever end is more stable
        c=[]
        for k in ('+X','-X'):
            mm=m.copy(); mm.apply_transform(O[k]); c.append((bottom_area(mm),mm))
        m=max(c,key=lambda t:t[0])[1]
    else: m.apply_transform(O[o])
    # spin about Z to minimise footprint box
    best=None
    for a in np.radians(np.arange(0,180,5)):
        mm=m.copy(); mm.apply_transform(R(a,[0,0,1])); e=mm.extents
        if best is None or e[0]*e[1]<best[0]: best=(e[0]*e[1],mm)
    m=best[1]; m.apply_translation(-m.bounds[0]); return m
def pack(items):
    items=sorted(items,key=lambda t:-t[1].extents[1]); x=y=rowh=0; placed=[]
    for n,m in items:
        w,d=m.extents[:2]
        if w>d and d<=BED: pass
        if x+w>BED-20: x=0; y+=rowh+GAP; rowh=0
        placed.append((n,m,x,y)); x+=w+GAP; rowh=max(rowh,d)
    W=max(p[2]+p[1].extents[0] for p in placed); H=max(p[3]+p[1].extents[1] for p in placed)
    assert W<=BED-20 and H<=BED-20, (W,H)
    ox,oy=(BED-W)/2,(BED-H)/2; out=[]
    for n,m,x,y in placed:
        m=m.copy(); m.apply_translation([x+ox,y+oy,0]); out.append((n,m))
    return out
FINGERS=("index","middle","ring","pinky")
# rings stand on their front face (hinge ears up); links lie on their side
RINGS_AND_LINKS=[(f"{f}_ring","+X") for f in FINGERS]+[(f"{f}_link","side") for f in FINGERS]
PLATES={
 "plate1a_dark_bracer_top":[("bracer_top","+X")],
 "plate1b_dark_bracer_bottom":[("bracer_bottom","end")],
 "plate2_dark_hand_and_fingers":[("hand_shell","up")]+RINGS_AND_LINKS,
 "plate4_dark_rings_and_links":RINGS_AND_LINKS,
 "plate5_gold_link_and_tail_cap":[("pod_tail_cap","-X"),("wrist_link","flip")],
 "plate3_gold_accents":[("pod_backplate","up"),("pod_tail_cap","-X"),("bay_cap","-X"),("wrist_link","flip")]+
   [(f"{f}_yoke","flip") for f in ("index","middle","ring","pinky")],
 # ESP-Mosaico hand top (replaces hand_shell + pod_backplate)
 "plate6_dark_mosaico_hand_shell":[("hand_shell_mosaico","up")],
 "plate7_gold_mosaico_backplate":[("pod_backplate_mosaico","flip")],
}
ONLY=sys.argv[1:]  # optional plate names; default = all plates
assert all(n in PLATES for n in ONLY), f"unknown plate in {ONLY}"
for pn,spec in PLATES.items():
    if ONLY and pn not in ONLY: continue
    placed=pack([(n,prep(n,o)) for n,o in spec])
    sc=trimesh.Scene()
    for n,m in placed: sc.add_geometry(m,node_name=n,geom_name=n)
    write_3mf(f"{OUT}/{pn}.3mf",placed)
    img=Image.new("RGB",(660,660),"white"); d=ImageDraw.Draw(img); s=3
    d.rectangle([0,0,659,659],outline="black")
    for n,m in placed:
        hull=trimesh.convex.convex_hull(m.vertices[:,:2].tolist() and np.c_[m.vertices[:,:2],np.zeros(len(m.vertices))+np.random.rand(len(m.vertices))*1e-3]) if False else None
        from scipy.spatial import ConvexHull
        v=m.vertices[:,:2]; h=v[ConvexHull(v).vertices]
        d.polygon([(px*s,660-py*s) for px,py in h],outline="navy",fill=(200,210,240))
        c=v.mean(0); d.text((c[0]*s-20,660-c[1]*s),n.replace("_","\n",1),fill="black")
    img.save(f"{OUT}/{pn}_preview.png")
    print(pn); [print(f"   {n:15s} h={m.extents[2]:5.1f} bounds_xy={np.round(m.bounds[:,:2].ravel(),1)}") for n,m in placed]
