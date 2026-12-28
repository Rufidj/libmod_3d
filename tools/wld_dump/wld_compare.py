import sys
a=open(sys.argv[1]).read().split('\n'); b=open(sys.argv[2]).read().split('\n')
assert len(a)==len(b)
mx={}; struct=0
for x,y in zip(a,b):
    tx,ty=x.split(),y.split()
    if len(tx)!=len(ty) or (tx and tx[0]!=ty[0]): struct+=1; continue
    if not tx: continue
    k=tx[0]
    for i,(p,q) in enumerate(zip(tx[1:],ty[1:])):
        try: d=abs(float(p)-float(q))
        except ValueError:
            if p!=q: struct+=1
            continue
        key=k
        if k=='v': key='v.pos' if i<3 else ('v.normal' if i<6 else 'v.uv')
        if k in('mesh','tex','flags','model','idx') and d: struct+=1
        mx[key]=max(mx.get(key,0),d)
print('estructura distinta:',struct)
for k,v in sorted(mx.items()): print(f'  {k:10s} max dif {v:.3g}')
