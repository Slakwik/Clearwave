"""Offline Apollo worker. Input/output are 44.1 kHz interleaved little-endian float32."""
import os,sys,time,resource
os.environ['OMP_NUM_THREADS']='2'
os.environ['VECLIB_MAXIMUM_THREADS']='2'
from pathlib import Path
import numpy as np
import torch
from model import Apollo
torch.set_num_threads(2)
torch.set_num_interop_threads(1)
root=Path(__file__).resolve().parent
def report(p):
    print(p,flush=True)
@torch.inference_mode()
def run(source,target,n,device,delay):
    net=Apollo(44100,20,256,6)
    net.load_state_dict(torch.load(root/'weights.pt',map_location='cpu',weights_only=True)['state_dict'],strict=True)
    net.eval()
    net.net.to(device).half()
    def predict(x):
        a=net.feature_extractor(x)
        feat=net.net(a.to(device).half()).float().cpu()
        spec=[]
        for i,width in enumerate(net.band_width):
            z=net.output[i](feat[:,i]).reshape(n,2,width,-1)
            spec.append(torch.complex(z[:,0],z[:,1]))
        return torch.istft(torch.cat(spec,1),n_fft=882,hop_length=441,window=torch.hann_window(882),length=x.shape[-1]).numpy().T
    song=np.memmap(source,mode='r',dtype='<f4').reshape(-1,n)
    size=441*170
    fade=441*30
    ramp=np.sin(np.linspace(0,np.pi/2,fade,dtype=np.float32))[:,None]**2
    tail=None
    started=time.monotonic()
    peak=0
    with open(target,'wb') as out:
        for i in range(0,len(song),size-fade):
            if os.getppid()==1:raise RuntimeError('Parent exited')
            piece=song[i:i+size]
            pad=size-len(piece)
            audio=np.pad(piece,((0,pad),(0,0)),mode='reflect')
            result=predict(torch.from_numpy(audio.T.copy()).reshape(n,1,size))[:len(piece)]
            if not np.isfinite(result).all() or abs(result).max()>10:raise RuntimeError('Invalid signal')
            if tail is not None:result[:fade]=tail*(1-ramp)+result[:fade]*ramp
            last=i+size>=len(song)
            (result if last else result[:-fade]).tofile(out)
            peak=max(peak,torch.mps.driver_allocated_memory())
            if not last:time.sleep(delay)
            report(min(1,(i+size)/len(song)))
            if last:break
            tail=result[-fade:].copy()
    print('seconds',time.monotonic()-started,'rss',resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,'driver',peak,file=sys.stderr)
if __name__=='__main__':
    run(sys.argv[1],sys.argv[2],int(sys.argv[3]),sys.argv[4],1.65 if "eco" in sys.argv[5:] else 0.10)
