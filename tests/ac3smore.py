# What the kit doesn't have: dither, single channels, all rates, bsid, annex D,
# dual mono. Needs the ffmpeg program and numpy.
#   python3 tests/ac3smore.py PROGRAM-DIR SCRATCH-DIR KIT-DIR
import sys,subprocess as sp,numpy as np,glob,os
B,T,K=[a+'/' for a in sys.argv[1:4]]
def run(*a):
    r=sp.run(a,capture_output=True);
    return r
def mine(f,exe='ac3sdump-nodither'):
    r=run(B+exe,f,'-'); return np.frombuffer(r.stdout,'<i2').reshape(-1,2).astype(float),r.stderr.decode().strip()
def ff(f,*a): return np.frombuffer(run('ffmpeg','-v','quiet',*a,'-i',f,'-f','f32le','-').stdout,'<f4').astype(float)*32768
def snr(ref,x): m=min(len(ref),len(x)); return 10*np.log10((ref[:m]**2).mean()/max(((ref[:m]-x[:m])**2).mean(),1e-9))
print('== dither, against ffmpeg (brief: today\'s decoder)')
want=dict(mono_48=22,mono_44=33,stereo_48=25,stereo_44=35,stereo_32=42,stereo_hi=71,f3_48=31,f2r1_48=29,f3r1_48=27,f2r2_48=24,f3r2_48=32,f3r2lfe_48=30,f3r2lfe_44=36,f3r2lfe_lo=33)
for f in sorted(glob.glob(K+'synthetic/*.ac3')):
    n=os.path.basename(f)[:-4]
    if 'mono' in n: r=np.frombuffer(run('ffmpeg','-v','quiet','-i',f,'-af','pan=stereo|c0=c0|c1=c0','-f','s16le','-').stdout,'<i2')
    else: r=np.frombuffer(run('ffmpeg','-v','quiet','-downmix','stereo','-i',f,'-f','s16le','-').stdout,'<i2')
    s=snr(r.reshape(-1,2).astype(float),mine(f,'ac3sdump')[0]); w=want.get(n)
    print('  %-16s %.1f  %s'%(n,s,'%d %s'%(w,'ok' if s>=w-3 else 'FAIL') if w else '(no figure)'))
print('== one channel at a time (sine, 640k): gain left, right; wanted')
q=.5**.5;c=.5**.75
L={'mono':['C'],'stereo':['L','R'],'3.0':['L','R','C'],'3.0(back)':['L','R','S'],'4.0':['L','R','C','S'],'quad(side)':['L','R','l','r'],'5.1(side)':['L','R','C','F','l','r']}
bad=0
for rate in (48000,44100,32000):
  for lay,chs in L.items():
    clev=c if 'C' in chs and lay!='mono' else 0; sl=.5*(q if 'S' in chs else 1) if set(chs)&set('Slr') else 0; k=1/(1+clev+sl)
    W={'L':(k,0),'R':(0,k),'C':(1,1) if lay=='mono' else (k*clev,)*2,'S':(k*sl,)*2,'l':(k*sl,0),'r':(0,k*sl),'F':(0,0)}
    for i,ch in enumerate(chs):
        o=T+'one.ac3'; ex='|'.join('0.5*sin(2*PI*%d*t)'%(60 if ch=='F' else 1000) if j==i else '0' for j in range(len(chs)))
        run('ffmpeg','-v','error','-y','-f','lavfi','-i',"aevalsrc=exprs='%s':d=1:s=%d:c=%s"%(ex,rate,lay),'-c:a','ac3','-b:a','640k' if lay!='mono' else '448k','-center_mixlev','0.594604','-surround_mixlev','0.5',o)
        x,_=mine(o); x=x[4000:rate//2]; amp=x.std(0)*2**.5/(0.5*32767)
        ok=abs(amp-np.array(W[ch])).max()<.002; bad+=not ok
        if rate==48000 or not ok: print('  %-10s %s  %.4f %.4f   %.4f %.4f %s'%(lay,ch,*amp,*W[ch],'' if ok else 'FAIL'))
print('  failed (all rates):',bad)
print('== every bit rate and sample rate, stereo noise+tone, against ffmpeg'); lo=[]
for rate in (48000,44100,32000):
    for kb in (32,40,48,56,64,80,96,112,128,160,192,224,256,320,384,448,512,576,640):
        o=T+'r.ac3'; run('ffmpeg','-v','error','-y','-f','lavfi','-i','anoisesrc=d=1:c=brown:a=0.4:r=%d:seed=3'%rate,'-ac','2','-c:a','ac3','-b:a','%dk'%kb,o)
        x,e=mine(o); r=ff(o).reshape(-1,2); m=min(len(x),len(r))
        assert '%d Hz, %d bit/s, 0 bytes'%(rate,kb*1000) in e,(rate,kb,e); assert len(x)==len(r)
        lo.append((round(snr(r,x),1),rate,kb))
print('  57 streams, lowest SNR (dB):',sorted(lo)[:3])
print('== 32 kHz 5.1 with LFE, annex D (bsid 6, own Lo/Ro levels), extra fields')
o=T+'d.ac3'; run('ffmpeg','-v','error','-y','-f','lavfi','-i','anoisesrc=d=2:c=brown:a=0.4:r=32000:seed=1','-f','lavfi','-i','anoisesrc=d=2:c=brown:a=0.4:r=32000:seed=2','-filter_complex',"[0][1]amerge=2,pan=5.1(side)|c0=c0|c1=c1|c2=0.5*c0+0.5*c1|c3=c0|c4=0.7*c1|c5=-0.6*c0",'-c:a','ac3','-b:a','640k','-dmix_mode','loro','-loro_cmixlev','1.0','-loro_surmixlev','0.841','-dheadphone_mode','1','-mixing_level','85','-room_type','1',o)
b=open(o,'rb').read(); x,e=mine(o); r=ff(o).reshape(-1,6)
k=1/(1+c+.5); y=np.stack([k*(r[:,0]+c*r[:,2]+.5*r[:,4]),k*(r[:,1]+c*r[:,2]+.5*r[:,5])],1)
print('  bsid',b[5]>>3,e,'SNR with cmixlev/surmixlev: %.1f dB'%snr(y,x))
print('== bsid 0 to 7 and 9 to 31')
f=K+'synthetic/f3r2lfe_44.ac3'; x0,_=mine(f); res=[]
for n in list(range(0,8))+[9,10,11,16,31]:
    r=run(B+'ac3smake','-b',str(n),f,T+'b.ac3')
    if n<8: x,e=mine(T+'b.ac3'); res.append((n,bool(len(x)==len(x0) and (x==x0).all())))
    else: # the maker can't reread them, but writes them
        x,e=mine(T+'b.ac3'); res.append((n,len(x)))
print('  (bsid, same sound / samples given):',res)
print('== dual mono')
o=T+'s.ac3'; run('ffmpeg','-v','error','-y','-i',K+'synthetic/stereo_hi.nonoise.wav','-c:a','ac3','-b:a','384k','-channel_coupling','0','-stereo_rematrixing','0',o)
r=run(B+'ac3smake','-d',o,T+'dm.ac3'); print('  maker:',r.stderr.decode().strip())
x0,_=mine(o); x,e=mine(T+'dm.ac3'); print('  ',e)
g=x0.copy(); g[:,0]*=.5; g=g.reshape(-1,6,256,2); xx=x.reshape(-1,6,256,2)
for bl in range(6): print('   block',bl,'gain ch1 %.4f ch2 %.4f  max error of ch1 %.1f'%((xx[1:,bl,:,0]*x0.reshape(-1,6,256,2)[1:,bl,:,0]).sum()/(x0.reshape(-1,6,256,2)[1:,bl,:,0]**2).sum(),(xx[1:,bl,:,1]*x0.reshape(-1,6,256,2)[1:,bl,:,1]).sum()/(x0.reshape(-1,6,256,2)[1:,bl,:,1]**2).sum(),abs(xx[1:,bl,:,0]-g[1:,bl,:,0]).max()))
r=ff(T+'dm.ac3').reshape(-1,2); print('   ffmpeg on the same stream: SNR %.1f dB'%snr(r,x))
