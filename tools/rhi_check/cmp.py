import sys,glob
from PIL import Image, ImageChops
import numpy as np
a,b=sys.argv[1],sys.argv[2]
SKIP=int(__import__('os').environ.get('SKIP_TOP','0'))   # SKIP_TOP=170 ignora la franja del cielo (nubes dependientes del reloj)
for k in range(12):
    fa,fb=f"{__import__('os').environ.get('SHOTS_DIR','/tmp/rhi_shots')}/{a}_{k}.bmp",f"{__import__('os').environ.get('SHOTS_DIR','/tmp/rhi_shots')}/{b}_{k}.bmp"
    try: A=np.asarray(Image.open(fa).convert("RGB"),dtype=int);B=np.asarray(Image.open(fb).convert("RGB"),dtype=int)
    except Exception: continue
    d=abs(A-B)[SKIP:]; print(k,A.shape,"mean diff %.4f max %d differing px %d"%(d.mean(),d.max(),(d.sum(2)>0).sum()))
