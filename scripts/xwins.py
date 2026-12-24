import ctypes, ctypes.util, sys
X=ctypes.cdll.LoadLibrary(ctypes.util.find_library('X11'))
X.XOpenDisplay.restype=ctypes.c_void_p; X.XDefaultRootWindow.restype=ctypes.c_ulong
X.XDefaultRootWindow.argtypes=[ctypes.c_void_p]
X.XQueryTree.argtypes=[ctypes.c_void_p,ctypes.c_ulong,ctypes.POINTER(ctypes.c_ulong),ctypes.POINTER(ctypes.c_ulong),ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)),ctypes.POINTER(ctypes.c_uint)]
X.XFetchName.argtypes=[ctypes.c_void_p,ctypes.c_ulong,ctypes.POINTER(ctypes.c_char_p)]
X.XInternAtom.argtypes=[ctypes.c_void_p,ctypes.c_char_p,ctypes.c_int]; X.XInternAtom.restype=ctypes.c_ulong
X.XGetWindowProperty.argtypes=[ctypes.c_void_p,ctypes.c_ulong,ctypes.c_ulong,ctypes.c_long,ctypes.c_long,ctypes.c_int,ctypes.c_ulong,ctypes.POINTER(ctypes.c_ulong),ctypes.POINTER(ctypes.c_int),ctypes.POINTER(ctypes.c_ulong),ctypes.POINTER(ctypes.c_ulong),ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong))]
class WA(ctypes.Structure):
    _fields_=[('x',ctypes.c_int),('y',ctypes.c_int),('w',ctypes.c_int),('h',ctypes.c_int),('bw',ctypes.c_int),('depth',ctypes.c_int),('visual',ctypes.c_void_p),('root',ctypes.c_ulong),('cls',ctypes.c_int),('bg',ctypes.c_int),('bs',ctypes.c_int),('bp',ctypes.c_ulong),('bpx',ctypes.c_ulong),('su',ctypes.c_int),('ou',ctypes.c_int),('cm',ctypes.c_ulong),('ins',ctypes.c_int),('map',ctypes.c_int),('all',ctypes.c_long),('your',ctypes.c_long),('dnp',ctypes.c_long),('ovr',ctypes.c_int),('scr',ctypes.c_void_p)]
X.XGetWindowAttributes.argtypes=[ctypes.c_void_p,ctypes.c_ulong,ctypes.POINTER(WA)]
d=X.XOpenDisplay(None)
if not d: sys.exit('no such display')
root=X.XDefaultRootWindow(d)
game=X.XInternAtom(d,b'STEAM_GAME',0)
def prop(w,a):
    t=ctypes.c_ulong();f=ctypes.c_int();n=ctypes.c_ulong();b=ctypes.c_ulong();p=ctypes.POINTER(ctypes.c_ulong)()
    if X.XGetWindowProperty(d,w,a,0,1,0,0,ctypes.byref(t),ctypes.byref(f),ctypes.byref(n),ctypes.byref(b),ctypes.byref(p))==0 and n.value: return p[0]
r=ctypes.c_ulong();pa=ctypes.c_ulong();ch=ctypes.POINTER(ctypes.c_ulong)();nc=ctypes.c_uint()
X.XQueryTree(d,root,ctypes.byref(r),ctypes.byref(pa),ctypes.byref(ch),ctypes.byref(nc))
for i in range(nc.value):
    w=ch[i]; nm=ctypes.c_char_p(); X.XFetchName(d,w,ctypes.byref(nm)); a=WA(); X.XGetWindowAttributes(d,w,ctypes.byref(a))
    if a.map!=2: continue
    print(f'{w:#x} {a.w}x{a.h} appid={prop(w,game)} name={nm.value}')
