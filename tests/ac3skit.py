# All clips of the test kit, decoded without dither, against their WAV files:
#   python3 tests/ac3skit.py ./ac3sdump-nodither KIT-DIRECTORY
import sys,glob,wave,subprocess,numpy as np
exe,kit=sys.argv[1:3]; bad=0
for f in sorted(glob.glob(kit+'/*/*.ac3')):
    x=np.frombuffer(subprocess.run([exe,f,'-'],capture_output=True).stdout,'<i2').astype(int)
    w=wave.open(f[:-4]+'.nonoise.wav');y=np.frombuffer(w.readframes(w.getnframes()),'<i2').astype(int)
    if len(x)!=len(y): print(f,'LENGTH',len(x),len(y)); bad+=1; continue
    e=abs(x-y); ok=e.max()<=3; bad+=not ok
    print(f.split('/')[-1][:-4].ljust(16),'max',e.max(),' off by 1: %.1f%%  2+: %d'%((e==1).mean()*100,(e>1).sum()),'' if ok else 'FAIL')
print('failed:',bad)
