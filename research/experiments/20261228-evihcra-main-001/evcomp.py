# Evihcra archives as material: SeedArc tiers against other compressors, whole output size
import json,os,shutil,subprocess,sys,time
from pathlib import Path
B=Path(sys.argv[1]); SA=sys.argv[2]; EV=str(next(B.glob('x/*/Evihcra.exe'))); demo=next(B.glob('x/*/notes.txt'),None) or next(B.glob('x/*/*/notes.txt'))
T=B/'c'; shutil.rmtree(T,ignore_errors=True); T.mkdir(); src=T/'src'; src.mkdir()
for n in ('notes.txt','table.csv','sample.bin'): shutil.copy(demo.parent/n,src/n)
Path(src/'docs.txt').write_bytes(b''.join(p.read_bytes() for p in sorted(Path(sys.argv[3]).glob('docs/*.md')))[:1<<20])
Z='C:/msys64/ucrt64/bin/zstd.exe'; G='C:/Program Files/Git/mingw64/bin/'
def run(a,**k): 
    t=time.time(); r=subprocess.run(a,stdin=subprocess.DEVNULL,capture_output=True,creationflags=0x4000,**k); return r,time.time()-t
def tools(f):
    r={}
    for tier in ('smallest','smaller','medium','faster','fastest'):
        o=T/'o.sarc'; o.unlink(missing_ok=True); p,t=run([SA,'compress',str(f),'-o',str(o),'--tier',tier,'--jobs','2'])
        ok=p.returncode==0 and run([SA,'verify',str(o)])[0].returncode==0
        r['sarc '+tier]=(o.stat().st_size if ok else 'FAIL '+(p.stderr+p.stdout).decode('utf-8','replace')[-150:],t)
    for n,a in {'zstd -19':[Z,'-19','-c',str(f)],'zstd -22 long':[Z,'--ultra','-22','--long=27','-c',str(f)],'xz -9e':[G+'xz.exe','-9e','-k','-c',str(f)],
                'bzip2 -9':[G+'bzip2.exe','-9','-k','-c',str(f)],'brotli -11':[G+'brotli.exe','-q','11','-w','24','-c',str(f)]}.items():
        try: p,t=run(a); r[n]=(len(p.stdout) if p.returncode==0 else 'FAIL '+p.stderr.decode('utf-8','replace')[-100:],t)
        except OSError as e: r[n]=(str(e),0)
    o=T/'o.7z'; o.unlink(missing_ok=True); p,t=run([SA,'compress',str(f),'-o',str(o),'--tier','smallest','--jobs','2']); r['7z -mx9 (via seedarc)']=(o.stat().st_size if p.returncode==0 else 'FAIL',t)
    return r
cases=[('original',None,n,[]) for n in ('docs.txt','sample.bin')]
for s in ('docs.txt','sample.bin'):
    for f,o in (('zip',['--target','300']),('zip',['--maximize']),('7z',['--codec','lzma2','--target','300']),('7z',['--codec','lzma2','--maximize']),('xz',['--maximize'])):
        cases.append((f+' '+' '.join(o),f,s,o))
cases.append(('zip 300 of all','zip','*',['--target','300']))
R=[]
small=src/'docs64k.txt'; small.write_bytes((src/'docs.txt').read_bytes()[:65536]); ss=src/'sample64k.bin'; ss.write_bytes((src/'sample.bin').read_bytes()[:65536])
for name,f,s,o in cases:
    if f is None: a=src/s
    else:
        i=[src/'notes.txt',src/'table.csv',src/'sample.bin'] if s=='*' else [ {'docs.txt':small,'sample.bin':ss}[s] if '--maximize' in o else src/s]
        a=T/('m.'+f); a.unlink(missing_ok=True); p,_=run([EV,'create',*map(str,i),'-o',str(a),'--format',f,'--lang','en',*o])
        if p.returncode: print('not made',name,p.stdout,p.stderr); continue
        s='+'.join(x.name for x in i)
    r=tools(a); n=a.stat().st_size; orig=n if f is None else sum(x.stat().st_size for x in i)
    R.append(dict(name=name,src=s,orig=orig,size=n,r=r)); print(f'## {name} | {s} | original {orig} | input {n}'); [print(f'   {k:24}{v[0]!s:>12} {(v[0]/n*100 if isinstance(v[0],int) else 0):7.2f}%  {v[1]:.1f}s') for k,v in r.items()]; sys.stdout.flush()
(B/'comp.json').write_text(json.dumps(R),'utf-8')
