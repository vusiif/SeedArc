# makes legal but odd archives with Evihcra, extracts each with SeedArc and compares every byte
import ctypes, ctypes.wintypes as w, hashlib, json, os, random, shutil, subprocess, sys, time
from pathlib import Path
B=Path(sys.argv[1]); EV=str(next(B.glob('x/*/Evihcra.exe'))); SA=sys.argv[2]; T=B/'t'
shutil.rmtree(T,ignore_errors=True); I=T/'in'; A=T/'arc'; O=T/'out'
for p in (I,A,O): p.mkdir(parents=True)
class PMC(ctypes.Structure):
    _fields_=[('cb',w.DWORD),('f',w.DWORD)]+[(n,ctypes.c_size_t) for n in ('peak','ws','a','b','c','d','pf','peakpf')]
gm=ctypes.WinDLL('psapi').GetProcessMemoryInfo; gm.argtypes=[w.HANDLE,ctypes.c_void_p,w.DWORD]
def run(a,pw=None,limit=900):
    t=time.time(); p=subprocess.Popen(a,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,creationflags=0x4000,cwd=T)
    try: out,_=p.communicate((pw+'\n').encode() if pw else b'',timeout=limit); rc=p.returncode
    except subprocess.TimeoutExpired: p.kill(); out,_=p.communicate(); rc='TIMEOUT'
    m=PMC(); m.cb=ctypes.sizeof(m); gm(int(p._handle),ctypes.byref(m),m.cb)
    return rc,time.time()-t,m.peakpf/2**20,out.decode('utf-8','replace').strip()
def snap(root):
    r={}
    for d,ds,fs in os.walk(root):
        rel=Path(d).relative_to(root).as_posix()
        if rel!='.': r[rel+'/']=None
        for f in fs: r[((rel+'/') if rel!='.' else '')+f]=hashlib.sha256((Path(d)/f).read_bytes()).hexdigest()
    return r
rnd=random.Random(20261228)
F={'empty.bin':b'','one.bin':b'A','four.txt':(b'seedarc odd archive test. '*200)[:4096],'text.txt':('古怪但合法的包。The quick brown fox. %d\n'*1500%tuple(range(1500))).encode()[:65536],
   'zeros.bin':bytes(131072),'random.bin':rnd.randbytes(65536)}
for n,d in F.items(): (I/n).write_bytes(d)
tr=I/'树 tree'; (tr/'空目录'/'深').mkdir(parents=True); (tr/'子 dir'/'日本語').mkdir(parents=True)
(tr/'子 dir'/'日本語'/'ファイル.txt').write_bytes(F['four.txt']); (tr/'emoji-🌙.bin').write_bytes(rnd.randbytes(3000)); (tr/'空.txt').write_bytes(b'')
many=I/'many'; N=int(sys.argv[3]) if len(sys.argv)>3 else 66000
for k in range(N):
    d=many/f'{k//1000:03}'
    if k%1000==0: d.mkdir(parents=True)
    (d/f'{k:05}').write_bytes(b'' if k%7==0 else str(k).encode())
C=[]
def c(fmt,src,*o,pw=None): C.append((fmt,src,o,pw))
S=['empty.bin','one.bin','four.txt','text.txt','zeros.bin','random.bin']
for s in S:
    for f in ('zip','7z','gzip','xz','bz2'):
        c(f,s); c(f,s,'--pure')
        if s!='empty.bin': c(f,s,'--target','300')
        if f!='bz2' or s in('one.bin','four.txt'): c(f,s,'--maximize')
    c('7z',s,'--codec','lzma2','--maximize'); c('7z',s,'--codec','lzma2','--target','300')
for f in ('zip','7z','tar.gz','tar.xz','tar.bz2'):
    c(f,'树 tree'); c(f,'树 tree','--target','500')
    if f!='tar.bz2': c(f,'树 tree','--maximize')
for s in ('text.txt','树 tree','random.bin'):
    for e in ('aes256','zipcrypto'): c('zip',s,'--encryption',e,'--target','300',pw='odd-pass-1')
    c('7z',s,'--encryption','aes256','--target','300',pw='古怪密码'); c('7z',s,'--encryption','aes256','--maximize',pw='odd-pass-1')
for f in ('zip','7z','tar.gz'): c(f,'many')
EXT={'gzip':'gz'}; want={}; R=[]
for i,(f,s,o,pw) in enumerate(C):
    a=A/f'{i:03}.{EXT.get(f,f)}'; rec=dict(i=i,fmt=f,src=s,opt=' '.join(o)); R.append(rec)
    rc,t,_,out=run([EV,'create',str(I/s),'-o',str(a),'--format',f,'--lang','en',*o]+(['--password-stdin'] if pw else []),pw)
    if rc!=0 or not a.exists(): rec.update(st='not made',msg=out[-160:]); continue
    rec['size']=a.stat().st_size; x=O/str(i)
    rc,rec['ls'],_,lo=run([SA,'list',str(a)]+(['--password-stdin'] if pw else []),pw); rec['list_rc']=rc
    rc,rec['s'],rec['mb'],out=run([SA,'extract',str(a),'-o',str(x)]+(['--password-stdin'] if pw else []),pw)
    if rc!=0: rec.update(st='REFUSED' if rc!='TIMEOUT' else 'TIMEOUT',rc=rc,msg=out[-300:])
    else:
        g=snap(x)
        if s not in want: want[s]=snap(I/s) if (I/s).is_dir() else {s:hashlib.sha256((I/s).read_bytes()).hexdigest()}
        e=want[s]
        if (I/s).is_dir() and s+'/' in g: e={s+'/':None,**{s+'/'+k:v for k,v in e.items()}}
        if len(e)==1 and len(g)==1 and list(e.values())==list(g.values()): rec['st']='ok' if e==g else 'ok (name '+next(iter(g))+')'
        else: rec['st']='ok' if e==g else 'DIFFERS'; 
        if rec['st']=='DIFFERS': rec['msg']=f'missing {sorted(set(e)-set(g))[:4]} extra {sorted(set(g)-set(e))[:4]} changed {[k for k in e if k in g and e[k]!=g[k]][:4]}'
    shutil.rmtree(x,ignore_errors=True)
    if any(n.startswith('.seedarc-') for n in os.listdir(O)): rec['st']+=' LEFTOVER'
(B/'result.json').write_text(json.dumps(R,ensure_ascii=False,indent=0),'utf-8')
from collections import Counter
print(Counter(r['st'].split(' (')[0] for r in R))
for r in R:
    if not r['st'].startswith('ok'): print(r)
print('names',{r['st'] for r in R if r['st'].startswith('ok (')})
print('slowest'); [print(f"{r['s']:.2f}s list {r['ls']:.2f}s {r['mb']:.0f}MB {r['size']} {r['fmt']} {r['src']} {r['opt']}") for r in sorted((r for r in R if 's' in r),key=lambda r:-r['s'])[:14]]
print('most memory'); [print(f"{r['mb']:.0f}MB {r['s']:.2f}s {r['size']} {r['fmt']} {r['src']} {r['opt']}") for r in sorted((r for r in R if 's' in r),key=lambda r:-r['mb'])[:6]]
