# SPDX-License-Identifier: GPL-3.0-or-later
"""Exploration after review.py: why two side numbers differ, and what the AXIS-001 rows say of small trees."""
import json, runpy, contextlib, io, statistics as st
from pathlib import Path
H=Path(__file__).resolve().parent
with contextlib.redirect_stdout(io.StringIO()): g=runpy.run_path(str(H/'review.py'))
A,T,M,frames,short,size=(g[k] for k in ('A','T','M','frames','short','size'))
print('== share of cases not dominated, by how the two runs are joined and how strict')
small=[m for m in M if m not in('zstd-16','zstd-17','zstd-18','lzma2-4')]
for key,pool,name in(('encode_cpu_s',M,'cpu all'),('encode_s',M,'wall all'),('encode_cpu_s',small,'cpu 8'),('encode_s',small,'wall 8')):
    for jn,j in(('min',min),('mean',st.mean),('max',max)):
        n=0
        for t in T:
            fs={short(m):v for m,v in frames[t].items()}
            for a,b in(('zstd-9','zstd-15'),('zstd-15','lzma2-5')):
                for q in(1,2,3):
                    B=[(i+1)*q//4!=i*q//4 for i in range(len(fs[a]['frames']))]
                    raw=[f['raw'] for f in fs[a]['frames']]
                    w=sum(r for r,u in zip(raw,B) if u)/sum(raw)
                    s=sum((y if u else x)['stored'] for x,y,u in zip(fs[a]['frames'],fs[b]['frames'],B))+max(fs[a]['index_bytes'],fs[b]['index_bytes'])
                    tm=lambda m:j(A[t,m][key])
                    e=(1-w)*tm(a)+w*tm(b)
                    n+=not any(size(t,m)<=s and tm(m)<=e for m in pool)
        print(f'{name:9}{jn:5}{n}/36 = {n/.36:.1f} %')
print('== AXIS-001 rows'); X=[json.loads(l) for l in open(H.parent/'20261223-tier-axis-main-001/data-in1.jsonl',encoding='utf8')]
print(len(X), json.dumps(X[0],ensure_ascii=False)[:900]); 
def axis(f):
    B={}; I={}
    for l in open(H.parent/'20261223-tier-axis-main-001'/f,encoding='utf8'):
        r=json.loads(l)
        if r['kind']=='tree': I[r['tree']]=r
        if r['kind']=='full': B.setdefault((r['tree'],r['point']),[]).append(r)
    return I,B
name={'faster':'zstd-15'}
for f in('raw-in1.jsonl','raw-us2.jsonl'):
    I,B=axis(f); print('==',f,'from zstd-15 to lzma2-5, from zstd-12 to zstd-15: wall, size')
    q=lambda t,p,k:min(r[k] for r in B[t,p])
    for t in sorted(I,key=lambda t:I[t]['bytes']):
        fr=B[t,'faster'][0]['frames']
        print(f"{t:12}{I[t]['bytes']/2**20:6.0f} MiB plain {I[t]['plain_bytes']/I[t]['bytes']:.2f} frames {fr:3}",
          f"| {q(t,'lzma2-5','wall_s')/q(t,'faster','wall_s'):.2f}x {100*(q(t,'lzma2-5','bytes')/q(t,'faster','bytes')-1):+.1f}%",
          f"| {q(t,'faster','wall_s')/q(t,'zstd-12','wall_s'):.2f}x {100*(q(t,'faster','bytes')/q(t,'zstd-12','bytes')-1):+.1f}%")
    if 'in1' in f:
        for t in('cargo','rustup','dup-all'):
            for a,m in(('zstd-9','zstd-9'),('zstd-12','zstd-12'),('faster','zstd-15'),('lzma2-5','lzma2-5')):
                r=A[t,m]; print(' same tree',t,m,'AXIS',q(t,a,'bytes'),'now',r['archive_bytes'],'wall',round(q(t,a,'wall_s'),1),round(min(r['encode_s']),1))
