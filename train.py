# Offline development only. Pass two distinct music files for training and held-out testing.
import numpy as np,subprocess,sys
rng=np.random.default_rng(42)
N=1024
window=np.sin(np.pi*np.arange(N)/N)
def features(file):
    audio=np.frombuffer(subprocess.check_output(['ffmpeg','-v','error','-ss','10','-i',file,'-t','90','-ac','2','-ar','48000','-f','f32le','-']),'<f4').reshape(-1,2)
    X=[];Y=[]
    for start in range(0,len(audio)-96000,96000):
        a=audio[start:start+96000].astype(float)
        def spec(a):
            z=np.lib.stride_tricks.sliding_window_view(a,1024,axis=0)[::512]
            return np.sum(abs(np.fft.rfft(z*window,axis=2))**2,axis=1)
        orig=spec(a)
        for _ in range(32):
            n=int(rng.uniform(.035,.31)*48000)
            pos=rng.integers(len(a)-n);t=np.arange(n)/48000
            hz=rng.uniform(4100,14900)
            noise=np.sin(2*np.pi*(hz*t+rng.uniform(-400,400)*t*t))*np.hanning(n)**.55
            a[pos:pos+n]+=noise[:,None]*rng.uniform(.002,.026)*np.array([1,rng.uniform(.5,1)])
        p=spec(a)
        l=np.log(p+1e-10)
        i,j=np.where((p>0.004)&(p>np.roll(p,1,1))&(p>np.roll(p,-1,1)))
        keep=(i>=5)&(j>=86)&(j<=320)
        i,j=i[keep],j[keep]
        center=l[i,j]
        cols=[(center-l[i,j+k])/4 for k in (-8,-4,-2,-1,1,2,4,8)]
        cols += [(center-l[i-k,j])/4 for k in (1,5)]+[(center-l[i,j//2])/4,j/200-1]
        X.append(np.stack(cols,1));Y.append(p[i,j]>orig[i,j]*5)
    return np.vstack(X),np.concatenate(Y).astype(float)
x,y=features(sys.argv[1])
w=rng.normal(size=(12,16))*.25;b=np.zeros(16);v=rng.normal(size=16)*.15;d=0.
def run(x):
    h=np.tanh(x@w+b)
    return h,1/(1+np.exp(-(h@v+d)))
pos=np.where(y==1)[0];neg=np.where(y==0)[0]
for k in range(4200):
    idx=np.r_[rng.choice(pos,64),rng.choice(neg,448)]
    a=x[idx];h,p=run(a)
    err=(p-y[idx])/len(idx)
    dh=err[:,None]*v*(1-h*h)
    w-=.16*(a.T@dh);b-=.16*dh.sum(0);v-=.16*(h.T@err);d-=.16*err.sum()
x,y=features(sys.argv[2]);p=run(x)[1]
for t in [.65,.8,.9]:
    print(t,len(x),sum(y),sum(p>t),y[p>t].mean(),(p[y==1]>t).mean())
with open('Weights.swift','w') as f:
    for name,val in zip(['netW','netB','netV','netD'],[w.T.flatten(),b,v,[d]]):
        f.write('let '+name+': [Float] = ['+','.join('%.8g'%u for u in val)+']\n')
